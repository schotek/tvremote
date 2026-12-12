#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include "identity.h"

// An Android TV this computer knows: one found on the network, added by
// address, or paired.
struct Device {
    QString name;
    QString host;
    quint16 port = 6466;
    quint16 pairingPort = 6467;
    // The TV's certificate from pairing, as PEM; empty until paired.
    QByteArray certificate;

    bool paired() const { return !certificate.isEmpty(); }
};

// What is kept between runs, in ~/.config/tvremote: this computer's identity,
// the TVs it has paired with, and which one was used last. The window and
// the command line share it.
class Store {
public:
    // Tests pass a temp directory; TVREMOTE_CONFIG_DIR names another one for
    // a run that should leave this user's TVs alone.
    explicit Store(const QString &directory = {});

    QString directory() const { return m_directory; }

    QList<Device> devices;
    QString last;

    // The device with this name or host, case-insensitively; -1 when there is none.
    int find(const QString &nameOrHost) const;

    bool save(QString *error = nullptr) const;
    // Made on first use, which takes a moment.
    Identity identity(QString *error = nullptr) const;

private:
    QString m_directory;
};
