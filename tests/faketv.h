#pragma once

#include <QCryptographicHash>
#include <QList>
#include <QObject>
#include <QPair>
#include <QSslConfiguration>
#include <QSslServer>
#include <QSslSocket>

#include "identity.h"
#include "proto.h"

// An Android TV for the tests: the pairing and the remote services on two
// local ports, speaking the protocol as a real one does, and keeping what it
// was sent.
class FakeTv : public QObject {
    Q_OBJECT

public:
    explicit FakeTv(QObject *parent = nullptr) : QObject(parent), m_identity(identity::generate("fake tv")) {
        QSslConfiguration configuration = QSslConfiguration::defaultConfiguration();
        configuration.setLocalCertificate(m_identity.certificate);
        configuration.setPrivateKey(m_identity.key);
        // Clients show a self-signed certificate; which ones may stay is
        // decided below, as a TV does.
        configuration.setPeerVerifyMode(QSslSocket::QueryPeer);
        for (QSslServer *server : {&m_pairing, &m_remote}) {
            server->setSslConfiguration(configuration);
            connect(server, &QSslServer::sslErrors, this, [](QSslSocket *socket) { socket->ignoreSslErrors(); });
            server->listen(QHostAddress::LocalHost);
        }
        connect(&m_pairing, &QSslServer::pendingConnectionAvailable, this, [this] {
            while (auto *socket = qobject_cast<QSslSocket *>(m_pairing.nextPendingConnection()))
                connect(socket, &QSslSocket::readyRead, this, [this, socket] { pairingRead(socket); });
        });
        connect(&m_remote, &QSslServer::pendingConnectionAvailable, this, [this] {
            while (auto *socket = qobject_cast<QSslSocket *>(m_remote.nextPendingConnection()))
                remoteConnected(socket);
        });
    }

    // Sockets say they hung up as they are destroyed, after the lists that
    // would hear it are gone.
    ~FakeTv() override {
        for (QSslServer *server : {&m_pairing, &m_remote})
            for (QSslSocket *socket : server->findChildren<QSslSocket *>())
                socket->disconnect(this);
    }

    quint16 pairingPort() const { return m_pairing.serverPort(); }
    quint16 remotePort() const { return m_remote.serverPort(); }
    QSslCertificate certificate() const { return m_identity.certificate; }

    // The code on this TV's screen for a client: its last four digits are
    // fixed, and the first two follow from both certificates.
    QString codeFor(const QSslCertificate &client) const { return QString::fromLatin1(secretFor(client).left(1).toHex()) + "c0de"; }

    void trust(const QSslCertificate &client) { m_trusted << client; }
    void forgetClients() { m_trusted.clear(); }
    // Hangs up on everyone, as a TV does when it restarts.
    void dropConnections() {
        for (QSslSocket *socket : std::as_const(m_clients))
            socket->abort();
        m_clients.clear();
    }

    QList<QPair<int, int>> keys;
    QStringList texts;
    // The field counters each text arrived with.
    QList<QPair<int, int>> textCounters;
    QStringList links;
    QString clientName;
    bool codeShown = false;
    int remoteConnections = 0;

private:
    QByteArray secretFor(const QSslCertificate &client) const {
        QByteArray clientModulus, clientExponent, modulus, exponent;
        identity::rsaPublicNumbers(client, &clientModulus, &clientExponent);
        identity::rsaPublicNumbers(m_identity.certificate, &modulus, &exponent);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(clientModulus);
        hash.addData(clientExponent);
        hash.addData(modulus);
        hash.addData(exponent);
        hash.addData(QByteArray::fromHex("c0de"));
        return hash.result();
    }

    static proto::Writer outer(quint64 status = 200) {
        proto::Writer message;
        message.varint(1, 2).varint(2, status);
        return message;
    }

    void pairingRead(QSslSocket *socket) {
        QByteArray buffer = socket->property("buffer").toByteArray() + socket->readAll();
        QByteArray raw;
        while (proto::takeFrame(&buffer, &raw) == proto::Frame::Complete) {
            proto::Message message;
            if (!message.parse(raw))
                continue;
            proto::Writer reply;
            if (message.has(10)) {
                clientName = message.message(10).string(2);
                reply = outer().message(11, proto::Writer().string(1, "fake tv"));
            } else if (message.has(20)) {
                proto::Writer encoding, options;
                encoding.varint(1, 3).varint(2, 6);
                options.message(1, encoding).message(2, encoding).varint(3, 2);
                reply = outer().message(20, options);
            } else if (message.has(30)) {
                codeShown = true;
                reply = outer().message(31, proto::Writer());
            } else if (message.has(40)) {
                const QByteArray expected = secretFor(socket->peerCertificate());
                if (message.message(40).bytes(1) == expected) {
                    m_trusted << socket->peerCertificate();
                    reply = outer().message(41, proto::Writer().bytes(1, expected));
                } else {
                    reply = outer(402);
                }
            } else {
                reply = outer(400);
            }
            socket->write(proto::frame(reply.data()));
        }
        socket->setProperty("buffer", buffer);
    }

    void send(QSslSocket *socket, const proto::Writer &message) { socket->write(proto::frame(message.data())); }

    void remoteConnected(QSslSocket *socket) {
        // A TV hangs up on a certificate it wasn't paired with.
        if (!m_trusted.contains(socket->peerCertificate())) {
            socket->abort();
            socket->deleteLater();
            return;
        }
        ++remoteConnections;
        m_clients << socket;
        connect(socket, &QSslSocket::disconnected, this, [this, socket] { m_clients.removeAll(socket); });
        connect(socket, &QSslSocket::readyRead, this, [this, socket] { remoteRead(socket); });
        proto::Writer device, configure;
        device.string(1, "Fake TV").string(2, "Tests").varint(3, 1).string(4, "11").string(5, "com.google.android.tv.remote.service").string(6, "5.2");
        configure.varint(1, 639).message(2, device);
        send(socket, proto::Writer().message(1, configure));
    }

    void remoteRead(QSslSocket *socket) {
        QByteArray buffer = socket->property("buffer").toByteArray() + socket->readAll();
        QByteArray raw;
        while (proto::takeFrame(&buffer, &raw) == proto::Frame::Complete) {
            proto::Message message;
            if (!message.parse(raw))
                continue;
            if (message.has(1)) {
                send(socket, proto::Writer().message(2, proto::Writer().varint(1, 639)));
            } else if (message.has(2)) {
                // Awake, at volume 10 of 25, with Netflix in front and a
                // text field that has the keyboard.
                proto::Writer app, field, inject, volume;
                app.varint(1, 3).string(12, "com.netflix.ninja");
                field.varint(1, 7);
                inject.message(1, app).message(2, field);
                volume.varint(6, 25).varint(7, 10).varint(8, 0);
                send(socket, proto::Writer().message(40, proto::Writer().varint(1, 1)));
                send(socket, proto::Writer().message(50, volume));
                send(socket, proto::Writer().message(20, inject));
            } else if (message.has(10)) {
                const proto::Message key = message.message(10);
                keys << qMakePair(static_cast<int>(key.varint(1)), static_cast<int>(key.varint(2)));
            } else if (message.has(21)) {
                const proto::Message batch = message.message(21);
                texts << batch.message(3).message(2).string(3);
                textCounters << qMakePair(static_cast<int>(batch.varint(1)), static_cast<int>(batch.varint(2)));
            } else if (message.has(90)) {
                links << message.message(90).string(1);
            }
        }
        socket->setProperty("buffer", buffer);
    }

    Identity m_identity;
    QSslServer m_pairing;
    QSslServer m_remote;
    QList<QSslCertificate> m_trusted;
    QList<QSslSocket *> m_clients;
};
