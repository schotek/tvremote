#pragma once

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QObject>
#include <QString>

// Finds the Android TVs on the local network: they announce their remote
// service over mDNS, and Avahi, asked over D-Bus, says when one appears or
// leaves. Nothing is polled. Without Avahi nothing is found, and a TV can
// still be added by address.
class Discovery : public QObject {
    Q_OBJECT

public:
    explicit Discovery(QObject *parent = nullptr);
    ~Discovery() override;

    void start();

signals:
    void found(const QString &name, const QString &host, quint16 port);
    void lost(const QString &name);

private slots:
    void itemNew(int interface, int protocol, const QString &name, const QString &type, const QString &domain, uint flags);
    void itemRemove(int interface, int protocol, const QString &name, const QString &type, const QString &domain, uint flags);

private:
    QDBusConnection m_bus;
    QString m_browser;
};
