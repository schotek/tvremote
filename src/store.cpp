#include "store.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

Store::Store(const QString &directory)
    : m_directory(!directory.isEmpty()                             ? directory
                  : qEnvironmentVariableIsSet("TVREMOTE_CONFIG_DIR") ? qEnvironmentVariable("TVREMOTE_CONFIG_DIR")
                                                                     : QStandardPaths::writableLocation(
                                                                           QStandardPaths::GenericConfigLocation)
                                                                           + "/tvremote") {
    QFile file(m_directory + "/devices.json");
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    last = root.value("last").toString();
    for (const QJsonValue &value : root.value("devices").toArray()) {
        const QJsonObject entry = value.toObject();
        Device device;
        device.name = entry.value("name").toString();
        device.host = entry.value("host").toString();
        device.port = static_cast<quint16>(entry.value("port").toInt(6466));
        device.pairingPort = static_cast<quint16>(entry.value("pairingPort").toInt(6467));
        device.certificate = entry.value("certificate").toString().toLatin1();
        if (!device.name.isEmpty() && !device.host.isEmpty())
            devices.append(device);
    }
}

int Store::find(const QString &nameOrHost) const {
    for (int i = 0; i < devices.size(); ++i)
        if (devices[i].name.compare(nameOrHost, Qt::CaseInsensitive) == 0
            || devices[i].host.compare(nameOrHost, Qt::CaseInsensitive) == 0)
            return i;
    return -1;
}

bool Store::save(QString *error) const {
    QJsonArray entries;
    for (const Device &device : devices) {
        entries.append(QJsonObject{
            {"name", device.name},
            {"host", device.host},
            {"port", device.port},
            {"pairingPort", device.pairingPort},
            {"certificate", QString::fromLatin1(device.certificate)},
        });
    }
    const QByteArray json = QJsonDocument(QJsonObject{{"last", last}, {"devices", entries}}).toJson();

    QSaveFile file(m_directory + "/devices.json");
    file.setDirectWriteFallback(false);
    if (QDir().mkpath(m_directory) && file.open(QIODevice::WriteOnly) && file.write(json) == json.size() && file.commit())
        return true;
    if (error)
        *error = file.errorString();
    return false;
}

Identity Store::identity(QString *error) const {
    return identity::load(m_directory, error);
}
