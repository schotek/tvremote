#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>

#include <memory>

#include "identity.h"
#include "pairing.h"
#include "remoteclient.h"
#include "store.h"

class Discovery;

// The app's state: the Android TVs it knows, which one it is talking to, how
// that is going, and what the TV reports about itself.
class Backend : public QObject {
    Q_OBJECT
    // One map per TV: name, host, paired, online (announced on the network).
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    // The chosen TV's place in devices; -1 when none is chosen.
    Q_PROPERTY(int current READ current NOTIFY currentChanged)
    Q_PROPERTY(QString deviceName READ deviceName NOTIFY currentChanged)
    // "none", "connecting", "code" (the TV shows a pairing code),
    // "connected" or "disconnected".
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    // Why it is disconnected: "unreachable", "unpaired", "impostor", "lost",
    // "pairing" or "identity"; empty otherwise. The window words it, so it
    // follows the language.
    Q_PROPERTY(QString problem READ problem NOTIFY stateChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    Q_PROPERTY(bool powered READ powered NOTIFY statusChanged)
    Q_PROPERTY(int volume READ volume NOTIFY statusChanged)
    Q_PROPERTY(int volumeMax READ volumeMax NOTIFY statusChanged)
    Q_PROPERTY(bool muted READ muted NOTIFY statusChanged)
    // The app in front on the TV, by a readable name where one is known.
    Q_PROPERTY(QString app READ app NOTIFY statusChanged)

public:
    // Tests pass a temp directory and no discovery.
    explicit Backend(const QString &configDirectory = {}, Discovery *discovery = nullptr, QObject *parent = nullptr);
    ~Backend() override;

    // Follows the network, and goes back to the TV used last.
    void start();

    QVariantList devices() const;
    int current() const { return m_current; }
    QString deviceName() const;
    QString state() const { return m_state; }
    QString problem() const { return m_problem; }
    bool connected() const { return m_state == "connected"; }
    bool powered() const { return m_remote.powered(); }
    int volume() const { return m_remote.volume(); }
    int volumeMax() const { return m_remote.volumeMax(); }
    bool muted() const { return m_remote.muted(); }
    QString app() const;

    // Chooses a TV: connects to a paired one, and starts pairing otherwise.
    Q_INVOKABLE void select(int index);
    Q_INVOKABLE void pair();
    // False when the code can't be the one on the TV's screen.
    Q_INVOKABLE bool submitCode(const QString &code);
    Q_INVOKABLE void cancelPairing();
    Q_INVOKABLE void reconnect();
    // False when the name is no key, or no TV is connected.
    Q_INVOKABLE bool key(const QString &name);
    Q_INVOKABLE void sendText(const QString &text);
    Q_INVOKABLE void launch(const QString &appLink);
    // Adds a TV by "host" or "host:port" and chooses it. False for no address.
    Q_INVOKABLE bool addDevice(const QString &address);
    bool addDevice(const QString &host, quint16 port, quint16 pairingPort);
    // Forgets a TV's pairing; it stays listed while the network announces it.
    Q_INVOKABLE void forget(int index);

    static QString appName(const QString &package);

signals:
    void devicesChanged();
    void currentChanged();
    void stateChanged();
    void statusChanged();

private:
    struct Entry {
        Device device;
        bool online = false;
        // Kept in the store: paired, or added by address.
        bool stored = false;
    };

    void found(const QString &name, const QString &host, quint16 port);
    void lost(const QString &name);
    void setState(const QString &state, const QString &problem = {});
    void stop();
    void connectRemote();
    void remoteClosed(RemoteClient::Failure failure);
    bool loadIdentity();
    void save();

    Store m_store;
    Discovery *m_discovery;
    QList<Entry> m_entries;
    int m_current = -1;
    QString m_state = "none";
    QString m_problem;
    Identity m_identity;
    RemoteClient m_remote;
    std::unique_ptr<PairingSession> m_pairing;
    // After a working connection ends, a few attempts to get it back, further
    // apart each time. Bounded, so a TV that is gone isn't knocked on forever.
    QTimer m_retry;
    int m_retries = 0;
};
