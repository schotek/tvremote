#include "remoteclient.h"

#include "pairing.h"
#include "proto.h"

namespace {

// RemoteMessage in the remote protocol (remotemessage.proto).
enum Remote : quint32 {
    Configure = 1,
    SetActive = 2,
    PingRequest = 8,
    PingResponse = 9,
    KeyInject = 10,
    ImeKeyInject = 20,
    ImeBatchEdit = 21,
    ImeShowRequest = 22,
    Start = 40,
    SetVolumeLevel = 50,
    AppLinkLaunchRequest = 90,
};

// What this side asks of the TV: pings, keys, the input method (which is how
// the TV says which app is in front), power, volume and app links.
constexpr int wantedFeatures = 1 | 2 | 4 | 32 | 64 | 512;

int number(const proto::Message &message, quint32 field) {
    return static_cast<int>(static_cast<qint64>(message.varint(field)));
}

quint64 wire(int value) {
    return static_cast<quint64>(static_cast<qint64>(value));
}

} // namespace

RemoteClient::RemoteClient(QObject *parent) : QObject(parent) {
    m_silence.setSingleShot(true);
    m_silence.setInterval(16000);
    m_readyFallback.setSingleShot(true);
    m_readyFallback.setInterval(2000);

    connect(&m_socket, &QSslSocket::sslErrors, this, [this] { m_socket.ignoreSslErrors(); });
    connect(&m_socket, &QSslSocket::encrypted, this, [this] {
        m_encrypted = true;
        if (!m_expected.isNull() && m_socket.peerCertificate() != m_expected)
            fail(Failure::Impostor);
    });
    connect(&m_socket, &QSslSocket::readyRead, this, &RemoteClient::read);
    connect(&m_socket, &QSslSocket::errorOccurred, this, [this] { fail(reason()); });
    connect(&m_socket, &QSslSocket::disconnected, this, [this] { fail(reason()); });
    connect(&m_silence, &QTimer::timeout, this, [this] { fail(reason()); });
    connect(&m_readyFallback, &QTimer::timeout, this, &RemoteClient::becomeReady);
}

// The socket hangs up as it is destroyed, and says so; by then the timers
// its going would touch are gone, so it is closed while everything is here.
RemoteClient::~RemoteClient() {
    m_socket.disconnect(this);
    m_socket.abort();
}

// A TV that doesn't know this computer's certificate completes or breaks the
// TLS handshake and hangs up without a word, so an end before its first
// message means it wants pairing.
RemoteClient::Failure RemoteClient::reason() const {
    if (m_heard)
        return Failure::Lost;
    if (m_encrypted || m_socket.error() == QAbstractSocket::SslHandshakeFailedError)
        return Failure::Unpaired;
    return Failure::Unreachable;
}

void RemoteClient::open(const QString &host, quint16 port, const Identity &identity, const QSslCertificate &expected) {
    close();
    m_expected = expected;
    m_open = true;
    prepareTvSocket(&m_socket, identity);
    m_silence.start();
    m_socket.connectToHostEncrypted(host, port);
}

void RemoteClient::close() {
    if (!m_open)
        return;
    reset();
    m_socket.abort();
}

void RemoteClient::reset() {
    m_open = false;
    m_encrypted = false;
    m_heard = false;
    m_ready = false;
    m_buffer.clear();
    m_silence.stop();
    m_readyFallback.stop();
    m_hasImeCounter = m_hasImeFieldCounter = false;
    m_imeCounter = m_imeFieldCounter = 0;
}

void RemoteClient::fail(Failure failure) {
    if (!m_open)
        return;
    reset();
    m_socket.abort();
    emit closed(failure);
}

void RemoteClient::becomeReady() {
    m_readyFallback.stop();
    if (!m_open || m_ready)
        return;
    m_ready = true;
    emit ready();
}

void RemoteClient::send(const QByteArray &message) {
    if (m_open && m_encrypted)
        m_socket.write(proto::frame(message));
}

void RemoteClient::sendKey(int keyCode, Direction direction) {
    proto::Writer key;
    key.varint(1, wire(keyCode)).varint(2, direction);
    send(proto::Writer().message(KeyInject, key).data());
}

// The text goes in at the cursor of the field that has the TV's keyboard,
// and the cursor is left after it. The two counters name that field; the TV
// sends them when a field takes focus, and ignores an edit that carries
// stale ones.
void RemoteClient::sendText(const QString &text) {
    if (text.isEmpty())
        return;
    const quint64 length = static_cast<quint64>(text.size());
    proto::Writer object, edit, batch;
    object.varint(1, length).varint(2, length).string(3, text);
    edit.varint(1, 1).message(2, object);
    batch.varint(1, wire(m_imeCounter)).varint(2, wire(m_imeFieldCounter)).message(3, edit);
    send(proto::Writer().message(ImeBatchEdit, batch).data());
}

void RemoteClient::launch(const QString &appLink) {
    proto::Writer request;
    request.string(1, appLink);
    send(proto::Writer().message(AppLinkLaunchRequest, request).data());
}

void RemoteClient::read() {
    m_buffer += m_socket.readAll();
    QByteArray raw;
    while (m_open) {
        const proto::Frame frame = proto::takeFrame(&m_buffer, &raw);
        if (frame == proto::Frame::Incomplete)
            return;
        if (frame == proto::Frame::Corrupt)
            return fail(Failure::Lost);
        proto::Message message;
        if (!message.parse(raw))
            continue;
        m_heard = true;
        m_silence.start();

        if (message.has(Configure)) {
            const proto::Message configure = message.message(Configure);
            const proto::Message device = configure.message(2);
            m_model = device.string(1);
            m_vendor = device.string(2);
            m_features = wantedFeatures & number(configure, 1);
            proto::Writer info, reply;
            info.varint(3, 1).string(4, "1").string(5, "atvremote").string(6, "1.0.0");
            reply.varint(1, wire(m_features)).message(2, info);
            send(proto::Writer().message(Configure, reply).data());
            emit statusChanged();
        } else if (message.has(SetActive)) {
            proto::Writer active;
            active.varint(1, wire(m_features));
            send(proto::Writer().message(SetActive, active).data());
            if (!m_ready)
                m_readyFallback.start();
        } else if (message.has(PingRequest)) {
            proto::Writer pong;
            pong.varint(1, message.message(PingRequest).varint(1));
            send(proto::Writer().message(PingResponse, pong).data());
        } else if (message.has(ImeKeyInject)) {
            const proto::Message inject = message.message(ImeKeyInject);
            const proto::Message app = inject.message(1);
            m_app = app.string(12);
            m_imeCounter = number(app, 1);
            m_imeFieldCounter = number(inject.message(2), 1);
            m_hasImeCounter = m_imeCounter != 0;
            m_hasImeFieldCounter = m_imeFieldCounter != 0;
            emit statusChanged();
        } else if (message.has(ImeShowRequest)) {
            const proto::Message request = message.message(ImeShowRequest);
            if (request.has(2)) {
                m_imeFieldCounter = number(request.message(2), 1);
                m_hasImeFieldCounter = true;
            }
        } else if (message.has(ImeBatchEdit)) {
            const proto::Message edit = message.message(ImeBatchEdit);
            if (!m_hasImeCounter)
                m_imeCounter = number(edit, 1);
            if (!m_hasImeFieldCounter)
                m_imeFieldCounter = number(edit, 2);
        } else if (message.has(SetVolumeLevel)) {
            const proto::Message level = message.message(SetVolumeLevel);
            m_volumeMax = number(level, 6);
            m_volume = number(level, 7);
            m_muted = level.varint(8) != 0;
            emit statusChanged();
        } else if (message.has(Start)) {
            m_powered = message.message(Start).varint(1) != 0;
            emit statusChanged();
            becomeReady();
        }
    }
}
