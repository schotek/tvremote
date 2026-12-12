#include "cli.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSocketNotifier>
#include <QSysInfo>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <unistd.h>
#include <functional>

#include "backend.h"
#include "keys.h"
#include "pairing.h"
#include "remoteclient.h"
#include "store.h"

namespace cli {

namespace {

const char *const usage = R"(tvremote - a remote control for Android TV

Usage:
  tvremote [open]                     open the window
  tvremote devices [--json]           list the TVs paired with this computer
  tvremote key <key>... [-d <tv>]     press keys, in order
  tvremote text <text> [-d <tv>]      type into the field that has the TV's keyboard
  tvremote launch <link> [-d <tv>]    open an app link, such as https://www.netflix.com/title
  tvremote pair <host[:port]> [--name <name>]
                                      pair with a TV; asks for the code it shows
  tvremote session [-d <tv>]          stay connected: takes a key per line on stdin
                                      (or "text ...", "launch ...", "device <n>" for
                                      the nth paired TV), and prints the TV's state
                                      as a line of JSON when it changes

  -d, --device <tv>   the TV's name or address; the one used last when left out

Keys:
  %1
  Also Android's own names (KEYCODE_DPAD_UP or dpad_up), a digit or a letter,
  and key codes of two digits or more.
)";

QTextStream &out() {
    static QTextStream stream(stdout);
    return stream;
}

int fail(const QString &reason) {
    QTextStream(stderr) << "tvremote: " << reason << '\n';
    return 1;
}

// Takes "--name value" (or its short form) out of the arguments.
QString option(QStringList *arguments, const QString &name, const QString &shortName = {}) {
    for (int i = 0; i < arguments->size(); ++i) {
        if (arguments->at(i) != name && (shortName.isEmpty() || arguments->at(i) != shortName))
            continue;
        const QString value = arguments->value(i + 1);
        arguments->remove(i, qMin<qsizetype>(2, arguments->size() - i));
        return value;
    }
    return {};
}

QString reason(RemoteClient::Failure failure, const Device &device) {
    switch (failure) {
    case RemoteClient::Failure::Unreachable:
        return device.name + " can't be reached at " + device.host;
    case RemoteClient::Failure::Unpaired:
        return device.name + " no longer accepts this computer; pair again";
    case RemoteClient::Failure::Impostor:
        return "the device at " + device.host + " isn't the " + device.name + " that was paired; pair again";
    case RemoteClient::Failure::Lost:
        break;
    }
    return "the connection to " + device.name + " was lost";
}

// Connects to the TV, hands the ready connection to `act`, lets what it sent
// leave, and hangs up.
int withTv(QCoreApplication &app, QStringList arguments, const std::function<int(RemoteClient &)> &act) {
    const QString wanted = option(&arguments, "--device", "-d");
    Store store;
    if (store.devices.isEmpty())
        return fail("no TV is paired yet; run: tvremote pair <host>");
    int index = wanted.isEmpty() ? store.find(store.last) : store.find(wanted);
    if (index < 0 && wanted.isEmpty())
        index = 0;
    if (index < 0)
        return fail("no TV is called " + wanted);
    const Device device = store.devices[index];
    if (!device.paired())
        return fail(device.name + " isn't paired; run: tvremote pair " + device.host);

    QString error;
    const Identity identity = store.identity(&error);
    if (!identity.isValid())
        return fail(error);

    RemoteClient client;
    QObject::connect(&client, &RemoteClient::closed, &app, [&](RemoteClient::Failure failure) {
        fail(reason(failure, device));
        QCoreApplication::exit(1);
    });
    QObject::connect(&client, &RemoteClient::ready, &app, [&] {
        // What was sent is on its way once the event loop has run a while.
        const int wait = act(client);
        QTimer::singleShot(wait + 300, &app, [&] {
            QObject::disconnect(&client, nullptr, &app, nullptr);
            client.close();
            QCoreApplication::exit(0);
        });
    });
    client.open(device.host, device.port, identity, QSslCertificate(device.certificate, QSsl::Pem));
    return app.exec();
}

int devices(const QStringList &arguments) {
    const Store store;
    if (arguments.contains("--json")) {
        QJsonArray list;
        for (const Device &device : store.devices)
            list.append(QJsonObject{{"name", device.name}, {"host", device.host}, {"port", device.port},
                                    {"paired", device.paired()}, {"last", device.name == store.last}});
        out() << QJsonDocument(list).toJson();
        return 0;
    }
    for (const Device &device : store.devices)
        out() << device.name << '\t' << device.host << '\t' << (device.paired() ? "paired" : "not paired")
              << (device.name == store.last ? "\tlast used" : "") << '\n';
    return 0;
}

int pair(QCoreApplication &app, QStringList arguments) {
    const QString name = option(&arguments, "--name");
    if (arguments.size() != 1)
        return fail("pair takes the TV's address");
    const QUrl url = QUrl::fromUserInput("tv://" + arguments.first());
    if (url.host().isEmpty())
        return fail(arguments.first() + " isn't an address");
    const quint16 port = static_cast<quint16>(url.port(6466));

    Store store;
    QString error;
    const Identity identity = store.identity(&error);
    if (!identity.isValid())
        return fail(error);

    PairingSession session(identity, QSysInfo::machineHostName());
    QSocketNotifier input(fileno(stdin), QSocketNotifier::Read);
    input.setEnabled(false);
    QTextStream in(stdin);

    QObject::connect(&session, &PairingSession::codeNeeded, &app, [&] {
        out() << "Code shown on the TV: " << Qt::flush;
        input.setEnabled(true);
    });
    QObject::connect(&input, &QSocketNotifier::activated, &app, [&] {
        const QString line = in.readLine();
        if (line.isNull()) {
            fail("no code given");
            QCoreApplication::exit(1);
        } else if (session.submitCode(line.trimmed())) {
            input.setEnabled(false);
        } else {
            out() << "That isn't the code on the TV. Code: " << Qt::flush;
        }
    });
    QObject::connect(&session, &PairingSession::failed, &app, [&](PairingSession::Failure failure) {
        fail(failure == PairingSession::Failure::Unreachable ? url.host() + " can't be reached"
                                                             : "the TV ended the pairing");
        QCoreApplication::exit(1);
    });
    QObject::connect(&session, &PairingSession::paired, &app, [&](const QSslCertificate &server) {
        int index = store.find(name.isEmpty() ? url.host() : name);
        if (index < 0)
            index = store.find(url.host());
        if (index < 0) {
            store.devices.append(Device());
            index = static_cast<int>(store.devices.size()) - 1;
            store.devices[index].name = name.isEmpty() ? url.host() : name;
        } else if (!name.isEmpty()) {
            store.devices[index].name = name;
        }
        Device &device = store.devices[index];
        device.host = url.host();
        device.port = port;
        device.pairingPort = static_cast<quint16>(port + 1);
        device.certificate = server.toPem();
        store.last = device.name;
        QString saveError;
        if (!store.save(&saveError)) {
            fail(saveError);
            QCoreApplication::exit(1);
            return;
        }
        out() << "Paired with " << device.name << '\n' << Qt::flush;
        QCoreApplication::exit(0);
    });
    session.start(url.host(), static_cast<quint16>(port + 1));
    return app.exec();
}

// One connection for as long as stdin stays open, so a key goes out the
// moment its line arrives. This is what the bar widget talks to while its
// card is open.
int session(QCoreApplication &app, QStringList arguments) {
    const QString wanted = option(&arguments, "--device", "-d");
    Backend backend;
    int index = -1;
    const QVariantList devices = backend.devices();
    for (int i = 0; i < devices.size() && !wanted.isEmpty(); ++i) {
        const QVariantMap device = devices[i].toMap();
        if (device.value("name").toString().compare(wanted, Qt::CaseInsensitive) == 0 || device.value("host").toString() == wanted)
            index = i;
    }
    if (!wanted.isEmpty() && index < 0)
        return fail("no TV is called " + wanted);

    // The paired TVs, which are the ones a session may switch between: it
    // never puts a pairing code on a screen.
    auto paired = [&backend] {
        QList<int> indexes;
        const QVariantList all = backend.devices();
        for (int i = 0; i < all.size(); ++i)
            if (all[i].toMap().value("paired").toBool())
                indexes << i;
        return indexes;
    };
    auto report = [&backend, paired] {
        QJsonArray names;
        const QVariantList all = backend.devices();
        for (const int i : paired())
            names.append(all[i].toMap().value("name").toString());
        out() << QJsonDocument(QJsonObject{
                                   {"devices", names},
                                   {"device", backend.deviceName()},
                                   {"state", backend.state()},
                                   {"problem", backend.problem()},
                                   {"powered", backend.powered()},
                                   {"app", backend.app()},
                                   {"volume", backend.volume()},
                                   {"volumeMax", backend.volumeMax()},
                                   {"muted", backend.muted()},
                               })
                     .toJson(QJsonDocument::Compact)
              << '\n'
              << Qt::flush;
    };
    QObject::connect(&backend, &Backend::stateChanged, &app, report);
    QObject::connect(&backend, &Backend::statusChanged, &app, report);
    QObject::connect(&backend, &Backend::currentChanged, &app, report);
    QObject::connect(&backend, &Backend::devicesChanged, &app, report);

    // Read straight from the descriptor: several lines can arrive at once,
    // and a buffering reader would hand over the first and sit on the rest.
    QSocketNotifier input(fileno(stdin), QSocketNotifier::Read);
    QByteArray pending;
    QObject::connect(&input, &QSocketNotifier::activated, &app, [&] {
        char chunk[4096];
        const ssize_t count = ::read(fileno(stdin), chunk, sizeof chunk);
        if (count <= 0) {
            input.setEnabled(false);
            QCoreApplication::exit(0);
            return;
        }
        pending.append(chunk, count);
        for (qsizetype end; (end = pending.indexOf('\n')) >= 0; pending.remove(0, end + 1)) {
            const QString command = QString::fromUtf8(pending.left(end)).trimmed();
            if (command.startsWith("text "))
                backend.sendText(command.mid(5));
            else if (command.startsWith("launch "))
                backend.launch(command.mid(7).trimmed());
            else if (command == "reconnect")
                backend.reconnect();
            else if (command.startsWith("device ")) {
                // By its place in the list this session reported.
                bool isNumber = false;
                const int place = command.mid(7).trimmed().toInt(&isNumber);
                const QList<int> indexes = paired();
                if (isNumber && place >= 0 && place < indexes.size())
                    backend.select(indexes[place]);
            }
            else if (!command.isEmpty())
                backend.key(command);
        }
    });

    // Only a paired TV: a session never puts a pairing code on a screen.
    if (index >= 0 && !devices[index].toMap().value("paired").toBool())
        return fail(wanted + " isn't paired; run: tvremote pair " + devices[index].toMap().value("host").toString());
    if (index >= 0)
        backend.select(index);
    else
        backend.start();
    report();
    return app.exec();
}

} // namespace

bool handles(int argc, char *argv[]) {
    if (argc < 2)
        return false;
    static const QStringList commands{"devices", "key", "text", "launch", "pair", "session", "--help", "-h", "--version", "-v"};
    return commands.contains(QString::fromLocal8Bit(argv[1]));
}

int run(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    app.setApplicationName("tvremote");
    QStringList arguments = app.arguments().mid(1);
    const QString command = arguments.takeFirst();

    if (command == "--help" || command == "-h") {
        out() << QString::fromLatin1(usage).arg(keys::names().join(' '));
        return 0;
    }
    if (command == "--version" || command == "-v") {
        out() << "tvremote " << TVREMOTE_VERSION << '\n';
        return 0;
    }
    if (command == "devices")
        return devices(arguments);
    if (command == "pair")
        return pair(app, arguments);
    if (command == "session")
        return session(app, arguments);

    if (command == "key") {
        const QString device = option(&arguments, "--device", "-d");
        if (arguments.isEmpty())
            return fail("key takes at least one key; see tvremote --help");
        QList<int> codes;
        for (const QString &name : std::as_const(arguments)) {
            const int code = keys::code(name);
            if (code < 0)
                return fail(name + " isn't a key; see tvremote --help");
            codes << code;
        }
        if (!device.isEmpty())
            arguments << "--device" << device;
        return withTv(app, arguments, [&](RemoteClient &client) {
            // A moment between keys, so the TV takes them one at a time.
            for (int i = 0; i < codes.size(); ++i)
                QTimer::singleShot(i * 150, &client, [&client, code = codes[i]] { client.sendKey(code); });
            return static_cast<int>(codes.size() - 1) * 150;
        });
    }

    const QString device = option(&arguments, "--device", "-d");
    if (arguments.size() != 1)
        return fail(command + " takes one argument; see tvremote --help");
    const QString argument = arguments.first();
    if (!device.isEmpty())
        arguments << "--device" << device;
    return withTv(app, arguments, [&](RemoteClient &client) {
        if (command == "text")
            client.sendText(argument);
        else
            client.launch(argument);
        return 0;
    });
}

} // namespace cli
