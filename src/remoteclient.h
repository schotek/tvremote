#pragma once

#include <QObject>
#include <QSslCertificate>
#include <QSslSocket>
#include <QTimer>

#include "identity.h"

// The remote-control connection to a paired Android TV: sends key presses,
// text and app links, and follows what the TV reports about itself.
class RemoteClient : public QObject {
    Q_OBJECT

public:
    enum class Failure {
        Unreachable, // no connection to the TV at all
        Unpaired,    // the TV doesn't accept this computer's certificate
        Impostor,    // the device answering isn't the one that was paired
        Lost,        // a working connection ended
    };
    enum Direction { StartLong = 1, EndLong = 2, Short = 3 };

    explicit RemoteClient(QObject *parent = nullptr);
    ~RemoteClient() override;

    // The expected certificate is the one the TV showed at pairing.
    void open(const QString &host, quint16 port, const Identity &identity, const QSslCertificate &expected);
    void close();
    bool isReady() const { return m_ready; }

    void sendKey(int keyCode, Direction direction = Short);
    void sendText(const QString &text);
    void launch(const QString &appLink);

    bool powered() const { return m_powered; }
    int volume() const { return m_volume; }
    int volumeMax() const { return m_volumeMax; }
    bool muted() const { return m_muted; }
    QString app() const { return m_app; }
    QString model() const { return m_model; }
    QString vendor() const { return m_vendor; }

signals:
    // The TV takes commands from here on.
    void ready();
    void closed(RemoteClient::Failure failure);
    // Something the TV reports about itself changed.
    void statusChanged();

private:
    void read();
    void send(const QByteArray &message);
    void becomeReady();
    Failure reason() const;
    void fail(Failure failure);
    void reset();

    QSslSocket m_socket;
    QSslCertificate m_expected;
    QByteArray m_buffer;
    // The TV pings every five seconds, so a long silence means it is gone
    // even when the network hasn't noticed.
    QTimer m_silence;
    // Some TVs never announce that they have started; commands work anyway.
    QTimer m_readyFallback;
    bool m_open = false;
    bool m_encrypted = false;
    bool m_heard = false;
    bool m_ready = false;
    int m_features = 0;
    int m_imeCounter = 0;
    int m_imeFieldCounter = 0;
    bool m_hasImeCounter = false;
    bool m_hasImeFieldCounter = false;

    bool m_powered = false;
    int m_volume = 0;
    int m_volumeMax = 0;
    bool m_muted = false;
    QString m_app;
    QString m_model;
    QString m_vendor;
};
