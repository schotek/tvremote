#include "pairing.h"

#include <QSslConfiguration>

#include "proto.h"

namespace {

// OuterMessage in the pairing protocol (polo.proto).
enum Outer : quint32 {
    ProtocolVersion = 1,
    Status = 2,
    PairingRequest = 10,
    PairingRequestAck = 11,
    Options = 20,
    Configuration = 30,
    ConfigurationAck = 31,
    Secret = 40,
    SecretAck = 41,
};
constexpr quint64 statusOk = 200;
constexpr quint64 encodingHexadecimal = 3;
constexpr quint64 roleInput = 1;

proto::Writer outer() {
    proto::Writer message;
    message.varint(ProtocolVersion, 2).varint(Status, statusOk);
    return message;
}

// The code is six hexadecimal digits, typed on this side.
proto::Writer encoding() {
    proto::Writer encoding;
    encoding.varint(1, encodingHexadecimal).varint(2, 6);
    return encoding;
}

} // namespace

void prepareTvSocket(QSslSocket *socket, const Identity &identity) {
    QSslConfiguration configuration = socket->sslConfiguration();
    configuration.setLocalCertificate(identity.certificate);
    configuration.setPrivateKey(identity.key);
    // An Android TV's certificate is self-signed, so no authority vouches for
    // it. What is checked instead is that it is the certificate met at pairing.
    configuration.setPeerVerifyMode(QSslSocket::QueryPeer);
    socket->setSslConfiguration(configuration);
}

PairingSession::PairingSession(const Identity &identity, const QString &clientName, QObject *parent)
    : QObject(parent), m_identity(identity), m_clientName(clientName) {
    prepareTvSocket(&m_socket, m_identity);
    connect(&m_socket, &QSslSocket::sslErrors, this, [this] { m_socket.ignoreSslErrors(); });
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(10000);

    connect(&m_socket, &QSslSocket::encrypted, this, [this] {
        m_encrypted = true;
        proto::Writer request;
        request.string(1, "atvremote").string(2, m_clientName);
        send(outer().message(PairingRequest, request).data());
    });
    connect(&m_socket, &QSslSocket::readyRead, this, &PairingSession::read);
    connect(&m_socket, &QSslSocket::errorOccurred, this, &PairingSession::fail);
    connect(&m_socket, &QSslSocket::disconnected, this, &PairingSession::fail);
    connect(&m_timeout, &QTimer::timeout, this, &PairingSession::fail);
}

// The socket hangs up as it is destroyed, and says so; it is closed here,
// while the timer that would stop is still around.
PairingSession::~PairingSession() {
    m_socket.disconnect(this);
    m_socket.abort();
}

void PairingSession::start(const QString &host, quint16 port) {
    m_timeout.start();
    m_socket.connectToHostEncrypted(host, port);
}

bool PairingSession::submitCode(const QString &code) {
    const QByteArray secret = identity::pairingSecret(m_identity.certificate, m_socket.peerCertificate(), code);
    if (secret.isEmpty())
        return false;
    proto::Writer message;
    message.bytes(1, secret);
    send(outer().message(Secret, message).data());
    return true;
}

void PairingSession::send(const QByteArray &message) {
    m_socket.write(proto::frame(message));
    m_timeout.start();
}

void PairingSession::read() {
    m_buffer += m_socket.readAll();
    QByteArray raw;
    while (!m_done) {
        const proto::Frame frame = proto::takeFrame(&m_buffer, &raw);
        if (frame == proto::Frame::Incomplete)
            return;
        proto::Message message;
        if (frame == proto::Frame::Corrupt || !message.parse(raw) || message.varint(Status) != statusOk)
            return fail();

        if (message.has(PairingRequestAck)) {
            proto::Writer options;
            options.message(1, encoding()).varint(3, roleInput);
            send(outer().message(Options, options).data());
        } else if (message.has(Options)) {
            proto::Writer configuration;
            configuration.message(1, encoding()).varint(2, roleInput);
            send(outer().message(Configuration, configuration).data());
        } else if (message.has(ConfigurationAck)) {
            // The code is on the TV's screen now, and a person takes their time.
            m_timeout.stop();
            emit codeNeeded();
        } else if (message.has(SecretAck)) {
            m_done = true;
            m_timeout.stop();
            const QSslCertificate server = m_socket.peerCertificate();
            m_socket.disconnectFromHost();
            emit paired(server);
        } else {
            return fail();
        }
    }
}

void PairingSession::fail() {
    if (m_done)
        return;
    m_done = true;
    m_timeout.stop();
    m_socket.abort();
    emit failed(m_encrypted ? Failure::Rejected : Failure::Unreachable);
}
