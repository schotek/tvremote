#include "discovery.h"

#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>

namespace {

const QString service = QStringLiteral("org.freedesktop.Avahi");
const QString browserInterface = QStringLiteral("org.freedesktop.Avahi.ServiceBrowser");
const QString remoteType = QStringLiteral("_androidtvremote2._tcp");
// Avahi's "any interface", and IPv4: a TV is announced once per protocol,
// and one address is enough.
constexpr int anyInterface = -1;
constexpr int ipv4 = 0;

} // namespace

Discovery::Discovery(QObject *parent) : QObject(parent), m_bus(QDBusConnection::systemBus()) {}

Discovery::~Discovery() {
    if (!m_browser.isEmpty())
        m_bus.asyncCall(QDBusMessage::createMethodCall(service, m_browser, browserInterface, "Free"));
}

void Discovery::start() {
    if (!m_bus.isConnected() || !m_browser.isEmpty())
        return;
    // Avahi announces what it already knows the moment the browser exists,
    // before its path is known here, so the signals are followed on any
    // path first. This is the only browser on this connection.
    m_bus.connect(service, QString(), browserInterface, "ItemNew", this, SLOT(itemNew(int, int, QString, QString, QString, uint)));
    m_bus.connect(service, QString(), browserInterface, "ItemRemove", this,
                  SLOT(itemRemove(int, int, QString, QString, QString, uint)));

    QDBusMessage call = QDBusMessage::createMethodCall(service, "/", "org.freedesktop.Avahi.Server", "ServiceBrowserNew");
    call << anyInterface << ipv4 << remoteType << QString() << 0u;
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        watcher->deleteLater();
        const QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        if (!reply.isError())
            m_browser = reply.value().path();
    });
}

void Discovery::itemNew(int interface, int protocol, const QString &name, const QString &type, const QString &domain, uint) {
    if (type != remoteType)
        return;
    QDBusMessage call = QDBusMessage::createMethodCall(service, "/", "org.freedesktop.Avahi.Server", "ResolveService");
    call << interface << protocol << name << type << domain << ipv4 << 0u;
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, name] {
        watcher->deleteLater();
        const QDBusMessage reply = watcher->reply();
        // interface, protocol, name, type, domain, host, protocol, address, port, text, flags
        const QVariantList values = reply.arguments();
        if (reply.type() != QDBusMessage::ReplyMessage || values.size() < 9)
            return;
        const QString address = values[7].toString();
        const quint16 port = static_cast<quint16>(values[8].toUInt());
        if (!address.isEmpty() && port)
            emit found(name, address, port);
    });
}

void Discovery::itemRemove(int, int, const QString &name, const QString &type, const QString &, uint) {
    if (type == remoteType)
        emit lost(name);
}
