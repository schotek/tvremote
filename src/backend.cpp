#include "backend.h"

#include <QHash>
#include <QSysInfo>
#include <QUrl>

#include "discovery.h"
#include "keys.h"

namespace {

constexpr int maxRetries = 5;

} // namespace

Backend::Backend(const QString &configDirectory, Discovery *discovery, QObject *parent)
    : QObject(parent), m_store(configDirectory), m_discovery(discovery) {
    for (const Device &device : std::as_const(m_store.devices))
        m_entries.append({device, false, true});

    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, &Backend::connectRemote);

    connect(&m_remote, &RemoteClient::ready, this, [this] {
        m_retries = 0;
        setState("connected");
    });
    connect(&m_remote, &RemoteClient::closed, this, &Backend::remoteClosed);
    connect(&m_remote, &RemoteClient::statusChanged, this, &Backend::statusChanged);

    if (m_discovery) {
        connect(m_discovery, &Discovery::found, this, &Backend::found);
        connect(m_discovery, &Discovery::lost, this, &Backend::lost);
    }
}

Backend::~Backend() = default;

void Backend::start() {
    if (m_discovery)
        m_discovery->start();
    // Back to the TV used last, when it is paired: connecting to it is
    // silent, where pairing would put a code on the TV's screen unasked.
    for (int i = 0; i < m_entries.size(); ++i) {
        const Device &device = m_entries[i].device;
        if (device.paired() && (device.name == m_store.last || m_store.devices.size() == 1)) {
            select(i);
            return;
        }
    }
}

QVariantList Backend::devices() const {
    QVariantList list;
    for (const Entry &entry : m_entries) {
        list.append(QVariantMap{
            {"name", entry.device.name},
            {"host", entry.device.host},
            {"paired", entry.device.paired()},
            {"online", entry.online},
        });
    }
    return list;
}

QString Backend::deviceName() const {
    return m_current >= 0 ? m_entries[m_current].device.name : QString();
}

QString Backend::app() const {
    return appName(m_remote.app());
}

// Android only gives the package of the app in front. The common ones get
// their names; the rest are shown as they are.
QString Backend::appName(const QString &package) {
    static const QHash<QString, QString> names{
        {"com.google.android.youtube.tv", "YouTube"},
        {"com.google.android.youtube.tvmusic", "YouTube Music"},
        {"com.google.android.youtube.tvkids", "YouTube Kids"},
        {"com.netflix.ninja", "Netflix"},
        {"com.amazon.amazonvideo.livingroom", "Prime Video"},
        {"com.disney.disneyplus", "Disney+"},
        {"com.hbo.hbonow", "Max"},
        {"com.wbd.stream", "Max"},
        {"com.apple.atve.androidtv.appletv", "Apple TV"},
        {"com.spotify.tv.android", "Spotify"},
        {"com.plexapp.android", "Plex"},
        {"org.xbmc.kodi", "Kodi"},
        {"org.jellyfin.androidtv", "Jellyfin"},
        {"com.nvidia.tegrazone3", "NVIDIA Games"},
        {"com.valvesoftware.steamlink", "Steam Link"},
        {"tv.twitch.android.app", "Twitch"},
        {"org.videolan.vlc", "VLC"},
        {"com.android.tv.settings", "Settings"},
        {"com.android.vending", "Google Play"},
        {"com.google.android.tvlauncher", "Home"},
        {"com.google.android.apps.tv.launcherx", "Home"},
    };
    return names.value(package, package);
}

void Backend::setState(const QString &state, const QString &problem) {
    if (m_state == state && m_problem == problem)
        return;
    m_state = state;
    m_problem = problem;
    emit stateChanged();
}

// Ends whatever is going on with the chosen TV, without a word to the window.
void Backend::stop() {
    m_retry.stop();
    m_retries = 0;
    m_remote.close();
    if (m_pairing) {
        m_pairing->disconnect(this);
        m_pairing.release()->deleteLater();
    }
}

bool Backend::loadIdentity() {
    if (!m_identity.isValid())
        m_identity = m_store.identity();
    if (m_identity.isValid())
        return true;
    setState("disconnected", "identity");
    return false;
}

void Backend::save() {
    m_store.devices.clear();
    for (const Entry &entry : std::as_const(m_entries))
        if (entry.stored)
            m_store.devices.append(entry.device);
    m_store.save();
}

void Backend::select(int index) {
    if (index < 0 || index >= m_entries.size())
        return;
    if (index == m_current && (m_state == "connected" || m_state == "connecting" || m_state == "code"))
        return;
    stop();
    m_current = index;
    emit currentChanged();
    if (m_entries[index].stored) {
        m_store.last = m_entries[index].device.name;
        save();
    }
    reconnect();
}

void Backend::reconnect() {
    if (m_current < 0)
        return;
    stop();
    if (m_entries[m_current].device.paired())
        connectRemote();
    else
        pair();
}

void Backend::connectRemote() {
    if (m_current < 0 || !loadIdentity())
        return;
    const Device &device = m_entries[m_current].device;
    setState("connecting");
    m_remote.open(device.host, device.port, m_identity, QSslCertificate(device.certificate, QSsl::Pem));
}

void Backend::remoteClosed(RemoteClient::Failure failure) {
    emit statusChanged();
    switch (failure) {
    case RemoteClient::Failure::Unpaired:
        setState("disconnected", "unpaired");
        return;
    case RemoteClient::Failure::Impostor:
        setState("disconnected", "impostor");
        return;
    case RemoteClient::Failure::Unreachable:
        // A first attempt that reaches nothing says so at once; while getting
        // a lost connection back, it is one more attempt that didn't.
        if (m_retries == 0) {
            setState("disconnected", "unreachable");
            return;
        }
        break;
    case RemoteClient::Failure::Lost:
        break;
    }
    if (m_retries >= maxRetries) {
        m_retries = 0;
        setState("disconnected", "lost");
        return;
    }
    setState("connecting");
    m_retry.start(1000 << m_retries++);
}

void Backend::pair() {
    if (m_current < 0)
        return;
    stop();
    if (!loadIdentity())
        return;
    const Device &device = m_entries[m_current].device;
    setState("connecting");

    m_pairing = std::make_unique<PairingSession>(m_identity, QSysInfo::machineHostName());
    connect(m_pairing.get(), &PairingSession::codeNeeded, this, [this] { setState("code"); });
    connect(m_pairing.get(), &PairingSession::failed, this, [this](PairingSession::Failure failure) {
        m_pairing.release()->deleteLater();
        setState("disconnected", failure == PairingSession::Failure::Unreachable ? "unreachable" : "pairing");
    });
    connect(m_pairing.get(), &PairingSession::paired, this, [this](const QSslCertificate &server) {
        m_pairing.release()->deleteLater();
        Entry &entry = m_entries[m_current];
        entry.device.certificate = server.toPem();
        entry.stored = true;
        m_store.last = entry.device.name;
        save();
        emit devicesChanged();
        connectRemote();
    });
    m_pairing->start(device.host, device.pairingPort);
}

bool Backend::submitCode(const QString &code) {
    if (!m_pairing || m_state != "code")
        return false;
    if (!m_pairing->submitCode(code.trimmed()))
        return false;
    setState("connecting");
    return true;
}

void Backend::cancelPairing() {
    if (!m_pairing)
        return;
    stop();
    setState("disconnected", "unpaired");
}

bool Backend::key(const QString &name) {
    const int code = keys::code(name);
    if (code < 0 || !connected())
        return false;
    m_remote.sendKey(code);
    return true;
}

void Backend::sendText(const QString &text) {
    if (connected())
        m_remote.sendText(text);
}

void Backend::launch(const QString &appLink) {
    if (connected())
        m_remote.launch(appLink);
}

bool Backend::addDevice(const QString &address) {
    // A URL parser takes care of "host", "host:port" and "[v6]:port" alike.
    const QUrl url = QUrl::fromUserInput("tv://" + address.trimmed());
    if (address.trimmed().isEmpty() || url.host().isEmpty())
        return false;
    const quint16 port = static_cast<quint16>(url.port(6466));
    return addDevice(url.host(), port, static_cast<quint16>(port + 1));
}

bool Backend::addDevice(const QString &host, quint16 port, quint16 pairingPort) {
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].device.host == host && m_entries[i].device.port == port) {
            select(i);
            return true;
        }
    }
    Entry entry;
    entry.device.name = host;
    entry.device.host = host;
    entry.device.port = port;
    entry.device.pairingPort = pairingPort;
    entry.stored = true;
    m_entries.append(entry);
    emit devicesChanged();
    select(static_cast<int>(m_entries.size()) - 1);
    return true;
}

void Backend::forget(int index) {
    if (index < 0 || index >= m_entries.size())
        return;
    if (index == m_current) {
        stop();
        m_current = -1;
        emit currentChanged();
        setState("none");
        emit statusChanged();
    }
    Entry &entry = m_entries[index];
    if (entry.online) {
        entry.device.certificate.clear();
        entry.stored = false;
    } else {
        m_entries.removeAt(index);
        if (m_current > index) {
            --m_current;
            emit currentChanged();
        }
    }
    save();
    emit devicesChanged();
}

void Backend::found(const QString &name, const QString &host, quint16 port) {
    // A TV known by name that moved to another address, or one added by
    // address that now has a name; a new one otherwise.
    Entry *known = nullptr;
    for (Entry &entry : m_entries)
        if (entry.device.name == name)
            known = &entry;
    if (!known)
        for (Entry &entry : m_entries)
            if (entry.device.host == host && entry.device.port == port)
                known = &entry;
    if (!known) {
        Entry entry;
        entry.device.name = name;
        entry.device.host = host;
        entry.device.port = port;
        entry.device.pairingPort = static_cast<quint16>(port + 1);
        entry.online = true;
        m_entries.append(entry);
        emit devicesChanged();
        return;
    }

    const bool renamed = known->device.name != name;
    const bool moved = known->device.host != host || known->device.port != port;
    if (renamed && m_store.last == known->device.name)
        m_store.last = name;
    known->device.name = name;
    if (moved) {
        known->device.host = host;
        known->device.port = port;
        known->device.pairingPort = static_cast<quint16>(port + 1);
    }
    known->online = true;
    if ((renamed || moved) && known->stored)
        save();
    emit devicesChanged();
    if (renamed)
        emit currentChanged();
    // The chosen TV turned up at a new address while it couldn't be reached.
    if (moved && m_current >= 0 && known == &m_entries[m_current] && m_state == "disconnected" && known->device.paired())
        reconnect();
}

void Backend::lost(const QString &name) {
    for (int i = 0; i < m_entries.size(); ++i) {
        Entry &entry = m_entries[i];
        if (entry.device.name != name)
            continue;
        entry.online = false;
        // A TV that was only ever announced leaves the list with its
        // announcement, unless it is the one being talked to.
        if (!entry.stored && i != m_current) {
            m_entries.removeAt(i);
            if (m_current > i) {
                --m_current;
                emit currentChanged();
            }
        }
        emit devicesChanged();
        return;
    }
}
