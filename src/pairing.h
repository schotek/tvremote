#pragma once

#include <QObject>
#include <QSslCertificate>
#include <QSslSocket>
#include <QTimer>

#include "identity.h"

// Sets a socket up to talk to an Android TV: this computer's identity, and
// no authority asked about the TV's certificate, which is self-signed. The
// socket's owner ignores the errors that brings, and checks the certificate
// against the one remembered from pairing instead.
void prepareTvSocket(QSslSocket *socket, const Identity &identity);

// Pairs this computer with an Android TV: the TV shows a six-digit code, and
// the code typed back proves someone in the room agreed. Afterwards the TV
// accepts this computer's certificate on its remote-control port.
class PairingSession : public QObject {
    Q_OBJECT

public:
    enum class Failure {
        Unreachable, // no connection to the TV at all
        Rejected,    // the TV answered, then refused or went away
    };

    PairingSession(const Identity &identity, const QString &clientName, QObject *parent = nullptr);
    ~PairingSession() override;

    void start(const QString &host, quint16 port);
    // False, with the session still open, when the code can't be the one on
    // the TV's screen: a mistyped code is caught here, not by the TV.
    bool submitCode(const QString &code);

signals:
    // The TV is showing its code.
    void codeNeeded();
    // Paired; the TV's certificate is what the remote connection expects to meet.
    void paired(const QSslCertificate &server);
    void failed(PairingSession::Failure failure);

private:
    void read();
    void send(const QByteArray &message);
    void fail();

    Identity m_identity;
    QString m_clientName;
    QSslSocket m_socket;
    QByteArray m_buffer;
    // Every step but the code is answered by the TV itself, so a silence
    // means it is gone.
    QTimer m_timeout;
    bool m_encrypted = false;
    bool m_done = false;
};
