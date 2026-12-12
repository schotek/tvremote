#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QProcess>
#include <QSignalSpy>
#include <QtTest>

#include "backend.h"
#include "discovery.h"
#include "faketv.h"
#include "identity.h"
#include "keys.h"
#include "pairing.h"
#include "proto.h"
#include "remoteclient.h"
#include "store.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// Types a text into whatever has the window's keyboard.
void type(QWindow *window, const QString &text) {
    for (const QChar c : text)
        QTest::keyClick(window, c.toLatin1());
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class TvRemoteTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void protoRoundTrips() {
        proto::Writer inner, outer;
        inner.varint(1, 300).string(2, "héllo");
        outer.varint(1, 2).message(10, inner).varint(7, static_cast<quint64>(-1)).message(31, proto::Writer());

        proto::Message message;
        QVERIFY(message.parse(outer.data()));
        QCOMPARE(message.varint(1), quint64(2));
        QCOMPARE(message.message(10).varint(1), quint64(300));
        QCOMPARE(message.message(10).string(2), QString("héllo"));
        QCOMPARE(static_cast<int>(static_cast<qint64>(message.varint(7))), -1);
        // An empty nested message is present, which is all an ack says.
        QVERIFY(message.has(31));
        QVERIFY(!message.has(30));
        QCOMPARE(message.varint(99, 5), quint64(5));

        QVERIFY(!message.parse(QByteArray::fromHex("0a05aa")));
        QVERIFY(!message.parse(QByteArray::fromHex("08")));
    }

    void framesArriveInPieces() {
        const QByteArray first = proto::frame(QByteArray(300, 'a')), second = proto::frame("b");
        const QByteArray stream = first + second;
        QByteArray buffer, message;
        QList<QByteArray> taken;
        // A byte at a time, so every frame is cut everywhere, its length included.
        for (const char byte : stream) {
            buffer.append(byte);
            while (proto::takeFrame(&buffer, &message) == proto::Frame::Complete)
                taken << message;
        }
        QCOMPARE(taken, (QList<QByteArray>{QByteArray(300, 'a'), "b"}));
        QVERIFY(buffer.isEmpty());

        buffer = QByteArray(11, '\xff');
        QCOMPARE(proto::takeFrame(&buffer, &message), proto::Frame::Corrupt);
    }

    void keysHaveNames() {
        QCOMPARE(keys::code("up"), 19);
        QCOMPARE(keys::code("Home"), 3);
        QCOMPARE(keys::code("KEYCODE_DPAD_CENTER"), 23);
        QCOMPARE(keys::code("media_play_pause"), 85);
        QCOMPARE(keys::code("5"), 12);
        QCOMPARE(keys::code("a"), 29);
        QCOMPARE(keys::code("164"), 164);
        QCOMPARE(keys::code("nonsense"), -1);
        QVERIFY(keys::names().contains("power"));
        QVERIFY(!keys::names().contains("dpad_up"));
    }

    void identityIsMadeOnceAndKept() {
        QTemporaryDir dir;
        const QString folder = dir.path() + "/config";
        const Identity made = identity::load(folder);
        QVERIFY(made.isValid());
        // The private key is for this user alone.
        QCOMPARE(QFile::permissions(folder + "/key.pem") & (QFile::ReadGroup | QFile::ReadOther | QFile::WriteGroup | QFile::WriteOther),
                 QFile::Permissions());
        const Identity again = identity::load(folder);
        QCOMPARE(again.certificate, made.certificate);
        QCOMPARE(again.key, made.key);

        QByteArray modulus, exponent;
        QVERIFY(identity::rsaPublicNumbers(made.certificate, &modulus, &exponent));
        QCOMPARE(modulus.size(), 256);
        QCOMPARE(exponent, QByteArray::fromHex("010001"));
    }

    void identityThatCannotBeReadIsNotReplaced() {
        // Replacing it would silently unpair every TV.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/cert.pem", "not a certificate"));
        QVERIFY(write(dir.path() + "/key.pem", "not a key"));
        QString error;
        QVERIFY(!identity::load(dir.path(), &error).isValid());
        QVERIFY(!error.isEmpty());
        QCOMPARE(lines(dir.path() + "/cert.pem"), 0);
    }

    void pairingSecretChecksTheCode() {
        const Identity client = identity::generate("client");
        FakeTv tv;
        const QString code = tv.codeFor(client.certificate);
        QVERIFY(identity::isPairingCode(code));
        QCOMPARE(identity::pairingSecret(client.certificate, tv.certificate(), code).size(), 32);
        QCOMPARE(identity::pairingSecret(client.certificate, tv.certificate(), code.toUpper()).size(), 32);
        // Another first digit can't be what the TV shows.
        const QString wrong = (code[0] == '0' ? QString("1") : QString("0")) + code.mid(1);
        QVERIFY(identity::pairingSecret(client.certificate, tv.certificate(), wrong).isEmpty());
        QVERIFY(!identity::isPairingCode("12345"));
        QVERIFY(!identity::isPairingCode("12345g"));
    }

    void storeKeepsDevices() {
        QTemporaryDir dir;
        {
            Store store(dir.path() + "/config");
            QVERIFY(store.devices.isEmpty());
            Device device;
            device.name = "Living Room";
            device.host = "192.0.2.7";
            device.certificate = "-----BEGIN CERTIFICATE-----\nabc\n-----END CERTIFICATE-----\n";
            store.devices << device;
            store.last = "Living Room";
            QVERIFY(store.save());
        }
        const Store store(dir.path() + "/config");
        QCOMPARE(store.devices.size(), 1);
        QCOMPARE(store.devices[0].host, QString("192.0.2.7"));
        QCOMPARE(store.devices[0].port, quint16(6466));
        QCOMPARE(store.devices[0].pairingPort, quint16(6467));
        QVERIFY(store.devices[0].paired());
        QCOMPARE(store.last, QString("Living Room"));
        QCOMPARE(store.find("living room"), 0);
        QCOMPARE(store.find("192.0.2.7"), 0);
        QCOMPARE(store.find("Kitchen"), -1);
    }

    void pairingAsksForTheCodeOnTheTv() {
        FakeTv tv;
        const Identity client = identity::generate("client");
        PairingSession session(client, "Test Computer");
        QSignalSpy codeNeeded(&session, &PairingSession::codeNeeded);
        QSignalSpy paired(&session, &PairingSession::paired);
        QSignalSpy failed(&session, &PairingSession::failed);
        session.start("127.0.0.1", tv.pairingPort());
        QTRY_COMPARE(codeNeeded.count(), 1);
        QVERIFY(tv.codeShown);
        QCOMPARE(tv.clientName, QString("Test Computer"));

        // A mistyped code is caught here, and the session goes on.
        QVERIFY(!session.submitCode("zzzzzz"));
        QVERIFY(session.submitCode(tv.codeFor(client.certificate)));
        QTRY_COMPARE(paired.count(), 1);
        QCOMPARE(paired[0][0].value<QSslCertificate>(), tv.certificate());
        QCOMPARE(failed.count(), 0);
    }

    void pairingSaysWhenNothingAnswers() {
        // A port nothing listens on.
        QTcpServer placeholder;
        QVERIFY(placeholder.listen(QHostAddress::LocalHost));
        const quint16 port = placeholder.serverPort();
        placeholder.close();

        PairingSession session(identity::generate("client"), "Test Computer");
        QSignalSpy failed(&session, &PairingSession::failed);
        session.start("127.0.0.1", port);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed[0][0].value<PairingSession::Failure>(), PairingSession::Failure::Unreachable);
    }

    void remoteControlsAPairedTv() {
        FakeTv tv;
        const Identity client = identity::generate("client");
        tv.trust(client.certificate);

        RemoteClient remote;
        QSignalSpy ready(&remote, &RemoteClient::ready);
        QSignalSpy closed(&remote, &RemoteClient::closed);
        remote.open("127.0.0.1", tv.remotePort(), client, tv.certificate());
        QTRY_COMPARE(ready.count(), 1);
        QVERIFY(remote.isReady());
        QTRY_COMPARE(remote.app(), QString("com.netflix.ninja"));
        QVERIFY(remote.powered());
        QCOMPARE(remote.volume(), 10);
        QCOMPARE(remote.volumeMax(), 25);
        QVERIFY(!remote.muted());
        QCOMPARE(remote.model(), QString("Fake TV"));

        remote.sendKey(keys::code("up"));
        remote.sendKey(keys::code("ok"), RemoteClient::StartLong);
        remote.sendText("hello tv");
        remote.launch("https://www.netflix.com/title/1");
        QTRY_COMPARE(tv.links, QStringList{"https://www.netflix.com/title/1"});
        QCOMPARE(tv.keys, (QList<QPair<int, int>>{{19, 3}, {23, 1}}));
        QCOMPARE(tv.texts, QStringList{"hello tv"});
        // The text names the field that has the keyboard, as the TV told it.
        QCOMPARE(tv.textCounters, (QList<QPair<int, int>>{{3, 7}}));
        QCOMPARE(closed.count(), 0);

        tv.dropConnections();
        QTRY_COMPARE(closed.count(), 1);
        QCOMPARE(closed[0][0].value<RemoteClient::Failure>(), RemoteClient::Failure::Lost);
        QVERIFY(!remote.isReady());
    }

    void remoteSaysWhyItCannotConnect() {
        FakeTv tv;
        const Identity client = identity::generate("client");

        // The TV was never paired with this certificate.
        RemoteClient remote;
        QSignalSpy closed(&remote, &RemoteClient::closed);
        remote.open("127.0.0.1", tv.remotePort(), client, tv.certificate());
        QTRY_COMPARE(closed.count(), 1);
        QCOMPARE(closed[0][0].value<RemoteClient::Failure>(), RemoteClient::Failure::Unpaired);

        // Something else answers at the TV's address.
        tv.trust(client.certificate);
        remote.open("127.0.0.1", tv.remotePort(), client, identity::generate("another tv").certificate);
        QTRY_COMPARE(closed.count(), 2);
        QCOMPARE(closed[1][0].value<RemoteClient::Failure>(), RemoteClient::Failure::Impostor);

        // Nothing answers.
        QTcpServer placeholder;
        QVERIFY(placeholder.listen(QHostAddress::LocalHost));
        const quint16 port = placeholder.serverPort();
        placeholder.close();
        remote.open("127.0.0.1", port, client, tv.certificate());
        QTRY_COMPARE(closed.count(), 3);
        QCOMPARE(closed[2][0].value<RemoteClient::Failure>(), RemoteClient::Failure::Unreachable);
    }

    void backendPairsConnectsAndRemembers() {
        QTemporaryDir dir;
        FakeTv tv;
        {
            Backend backend(dir.path());
            QCOMPARE(backend.state(), QString("none"));
            QVERIFY(!backend.key("up"));

            // A TV added by address isn't paired, so choosing it pairs.
            QVERIFY(backend.addDevice("127.0.0.1", tv.remotePort(), tv.pairingPort()));
            QCOMPARE(backend.current(), 0);
            QTRY_COMPARE(backend.state(), QString("code"));
            QVERIFY(!backend.submitCode("000000") || tv.codeFor(Store(dir.path()).identity().certificate) == "000000");
            QCOMPARE(backend.state(), QString("code"));
            QVERIFY(backend.submitCode(tv.codeFor(Store(dir.path()).identity().certificate)));
            QTRY_COMPARE(backend.state(), QString("connected"));
            QVERIFY(backend.connected());
            QVERIFY(backend.devices()[0].toMap().value("paired").toBool());
            QTRY_COMPARE(backend.app(), QString("Netflix"));
            QCOMPARE(backend.volume(), 10);

            QVERIFY(backend.key("home"));
            QVERIFY(!backend.key("nonsense"));
            backend.sendText("abc");
            QTRY_COMPARE(tv.texts, QStringList{"abc"});
            QCOMPARE(tv.keys, (QList<QPair<int, int>>{{3, 3}}));
        }

        // The next run goes back to it without a word from anyone.
        Backend backend(dir.path());
        QCOMPARE(backend.devices().size(), 1);
        backend.start();
        QTRY_COMPARE(backend.state(), QString("connected"));
        QCOMPARE(backend.deviceName(), QString("127.0.0.1"));

        backend.forget(0);
        QCOMPARE(backend.state(), QString("none"));
        QCOMPARE(backend.current(), -1);
        QVERIFY(backend.devices().isEmpty());
        QVERIFY(Store(dir.path()).devices.isEmpty());
    }

    void backendGetsALostConnectionBack() {
        QTemporaryDir dir;
        FakeTv tv;
        tv.trust(Store(dir.path()).identity().certificate);
        Device device;
        device.name = "Den";
        device.host = "127.0.0.1";
        device.port = tv.remotePort();
        device.certificate = tv.certificate().toPem();
        Store store(dir.path());
        store.devices << device;
        QVERIFY(store.save());

        Backend backend(dir.path());
        backend.start();
        QTRY_COMPARE(backend.state(), QString("connected"));
        tv.dropConnections();
        QTRY_COMPARE(backend.state(), QString("connecting"));
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QString("connected"), 8000);
        QCOMPARE(tv.remoteConnections, 2);

        // A TV that forgot this computer says so, and isn't knocked on again.
        tv.forgetClients();
        tv.dropConnections();
        QTRY_COMPARE_WITH_TIMEOUT(backend.state(), QString("disconnected"), 8000);
        QCOMPARE(backend.problem(), QString("unpaired"));
    }

    void backendFollowsTheNetwork() {
        QTemporaryDir dir;
        Device device;
        device.name = "Den";
        device.host = "192.0.2.10";
        device.certificate = "paired";
        Store store(dir.path());
        store.devices << device;
        QVERIFY(store.save());

        // Never started, so it only carries the announcements made here.
        Discovery discovery;
        Backend backend(dir.path(), &discovery);
        QSignalSpy changed(&backend, &Backend::devicesChanged);

        // A paired TV that moved keeps its pairing under the new address.
        emit discovery.found("Den", "192.0.2.44", 6466);
        QCOMPARE(backend.devices().size(), 1);
        QCOMPARE(backend.devices()[0].toMap().value("host").toString(), QString("192.0.2.44"));
        QVERIFY(backend.devices()[0].toMap().value("online").toBool());
        QCOMPARE(Store(dir.path()).devices[0].host, QString("192.0.2.44"));

        // A TV that is only announced comes and goes with its announcement.
        emit discovery.found("Kitchen", "192.0.2.50", 6466);
        QCOMPARE(backend.devices().size(), 2);
        QVERIFY(!backend.devices()[1].toMap().value("paired").toBool());
        QCOMPARE(Store(dir.path()).devices.size(), 1);
        emit discovery.lost("Kitchen");
        QCOMPARE(backend.devices().size(), 1);
        emit discovery.lost("Den");
        QCOMPARE(backend.devices().size(), 1);
        QVERIFY(!backend.devices()[0].toMap().value("online").toBool());
        QVERIFY(changed.count() >= 4);
    }

    void backendParsesAddresses() {
        QTemporaryDir dir;
        Backend backend(dir.path());
        QVERIFY(!backend.addDevice("   "));
        QVERIFY(backend.devices().isEmpty());
        QCOMPARE(Backend::appName("com.netflix.ninja"), QString("Netflix"));
        QCOMPARE(Backend::appName("com.example.unknown"), QString("com.example.unknown"));
    }

    void commandLinePressesKeys() {
        QTemporaryDir dir;
        FakeTv tv;
        tv.trust(Store(dir.path()).identity().certificate);
        Device device;
        device.name = "Den";
        device.host = "127.0.0.1";
        device.port = tv.remotePort();
        device.certificate = tv.certificate().toPem();
        Store store(dir.path());
        store.devices << device;
        QVERIFY(store.save());

        const QString binary = QCoreApplication::applicationDirPath() + "/tvremote";
        QVERIFY2(QFileInfo::exists(binary), "the app is built beside the tests");
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("TVREMOTE_CONFIG_DIR", dir.path());
        // No display, as from a script or a key binding.
        environment.remove("WAYLAND_DISPLAY");
        environment.remove("DISPLAY");
        environment.remove("QT_QPA_PLATFORM");

        auto run = [&](const QStringList &arguments, QByteArray *output = nullptr) {
            QProcess process;
            process.setProcessEnvironment(environment);
            process.start(binary, arguments);
            bool finished = false;
            // The fake TV lives in this process, so its event loop has to run.
            connect(&process, &QProcess::finished, &process, [&] { finished = true; });
            if (!QTest::qWaitFor([&] { return finished; }, 20000))
                return -1;
            if (output)
                *output = process.readAllStandardOutput() + process.readAllStandardError();
            return process.exitCode();
        };

        QByteArray output;
        QCOMPARE(run({"devices"}, &output), 0);
        QVERIFY(output.contains("Den\t127.0.0.1\tpaired"));
        QCOMPARE(run({"key", "up", "ok", "-d", "den"}), 0);
        QCOMPARE(tv.keys, (QList<QPair<int, int>>{{19, 3}, {23, 3}}));
        QCOMPARE(run({"launch", "https://example.com/watch"}), 0);
        QCOMPARE(tv.links, QStringList{"https://example.com/watch"});

        // A session stays connected, takes a key per line, and says what the
        // TV is doing; closing its stdin ends it.
        {
            QProcess session;
            session.setProcessEnvironment(environment);
            session.start(binary, {"session"});
            QByteArray said;
            auto saw = [&](const QByteArray &text) {
                return QTest::qWaitFor([&] {
                    said += session.readAllStandardOutput();
                    return said.contains(text);
                }, 10000);
            };
            QVERIFY(saw("\"state\":\"connected\""));
            QVERIFY(saw("\"app\":\"Netflix\""));
            QVERIFY(said.contains("\"device\":\"Den\""));
            QVERIFY(said.contains("\"devices\":[\"Den\"]"));
            session.write("home\nvolup\ntext hello\n");
            QTRY_COMPARE(tv.texts, QStringList{"hello"});
            QCOMPARE(tv.keys.mid(2), (QList<QPair<int, int>>{{3, 3}, {24, 3}}));
            session.closeWriteChannel();
            bool finished = false;
            connect(&session, &QProcess::finished, &session, [&] { finished = true; });
            QVERIFY(session.state() == QProcess::NotRunning || QTest::qWaitFor([&] { return finished; }, 10000));
            QCOMPARE(session.exitCode(), 0);
        }

        QCOMPARE(run({"key", "nonsense"}, &output), 1);
        QVERIFY(output.contains("isn't a key"));
        QCOMPARE(run({"key", "up", "-d", "Kitchen"}, &output), 1);
        QVERIFY(output.contains("no TV is called Kitchen"));
        tv.forgetClients();
        QCOMPARE(run({"key", "up"}, &output), 1);
        QVERIFY(output.contains("pair again"));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowIsTheRemote() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakeTv tv;
        // Never started, so it only carries the announcements made here.
        Discovery discovery;
        Backend backend(dir.path() + "/config", &discovery);
        // Set to a folder, the test leaves pictures of the window there, for the README.
        const QString shots = qEnvironmentVariable("TVREMOTE_TEST_SCREENSHOTS");
        auto shoot = [&](QQuickWindow *window, const QString &name) {
            if (shots.isEmpty())
                return;
            QTest::qWait(500);
            window->grabWindow().save(shots + "/" + name + ".png");
        };

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // With no TV there is nothing to press, and the window says what to do.
        auto *status = item(window->contentItem(), "status");
        auto *pad = item(window->contentItem(), "pad");
        QVERIFY(status && pad);
        QCOMPARE(status->property("text").toString(), QString("Looking for TVs on the network…"));
        QVERIFY(!pad->property("enabled").toBool());
        QTest::keyClick(window, Qt::Key_Up);
        QVERIFY(tv.keys.isEmpty());

        // N adds a TV by address; the TV then shows a code, and the window asks for it.
        auto *addDialog = window->findChild<QObject *>("addDialog");
        auto *codeDialog = window->findChild<QObject *>("codeDialog");
        QVERIFY(addDialog && codeDialog);
        QTest::keyClick(window, Qt::Key_N);
        QTRY_VERIFY(addDialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!addDialog->property("visible").toBool());
        QVERIFY(backend.addDevice("127.0.0.1", tv.remotePort(), tv.pairingPort()));
        QTRY_VERIFY(codeDialog->property("opened").toBool());
        QCOMPARE(status->property("text").toString(), QString("Waiting for the code shown on the TV"));

        // The network then says what the TV at that address is called, and
        // announces another one, which is listed without being paired.
        emit discovery.found("Living Room", "127.0.0.1", tv.remotePort());
        emit discovery.found("Bedroom", "192.0.2.21", 6466);
        auto *deviceName = item(window->contentItem(), "deviceName");
        QVERIFY(deviceName);
        QCOMPARE(deviceName->property("text").toString(), QString("Living Room"));
        QCOMPARE(backend.devices().size(), 2);
        shoot(window, "pairing");

        // A wrong code is said to be wrong, and can be typed again.
        const QString code = tv.codeFor(Store(dir.path() + "/config").identity().certificate);
        const QString wrong = (code[0] == '0' ? QString("1") : QString("0")) + code.mid(1);
        auto *codeField = window->findChild<QQuickItem *>("codeField");
        auto *mismatch = window->findChild<QQuickItem *>("codeMismatch");
        QVERIFY(codeField && mismatch);
        QTRY_VERIFY(codeField->hasActiveFocus());
        type(window, wrong);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(mismatch->isVisible());
        QVERIFY(codeDialog->property("opened").toBool());
        // The wrong code is selected, so typing replaces it.
        type(window, code);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.state(), QString("connected"));
        QTRY_VERIFY(!codeDialog->property("visible").toBool());
        // Typing the code pressed nothing on the TV.
        QVERIFY(tv.keys.isEmpty());

        // Connected: the window says what the TV is doing, and keys reach it.
        QTRY_COMPARE(status->property("text").toString(), QString("Netflix  ·  Volume 10"));
        QVERIFY(pad->property("enabled").toBool());
        QTest::keyClick(window, Qt::Key_Up);
        QTest::keyClick(window, Qt::Key_Return);
        QTest::keyClick(window, Qt::Key_Backspace);
        QTest::keyClick(window, Qt::Key_H);
        QTest::keyClick(window, Qt::Key_Space);
        QTest::keyClick(window, Qt::Key_Plus);
        QTest::keyClick(window, Qt::Key_0);
        const QList<QPair<int, int>> typed{{19, 3}, {23, 3}, {4, 3}, {3, 3}, {85, 3}, {24, 3}, {164, 3}};
        QTRY_COMPARE(tv.keys, typed);

        // So do the buttons.
        auto *down = item(window->contentItem(), "key-down");
        auto *home = item(window->contentItem(), "key-home");
        QVERIFY(down && home);
        for (QQuickItem *button : {down, home})
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
        QTRY_COMPARE(tv.keys.size(), typed.size() + 2);
        QCOMPARE(tv.keys.mid(typed.size()), (QList<QPair<int, int>>{{20, 3}, {3, 3}}));

        // T types into the TV's field, and what is typed there is not keys.
        auto *textDialog = window->findChild<QObject *>("textDialog");
        auto *textField = window->findChild<QQuickItem *>("textField");
        QTest::keyClick(window, Qt::Key_T);
        QTRY_VERIFY(textField->hasActiveFocus());
        type(window, "home movies");
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(tv.texts, QStringList{"home movies"});
        QTRY_VERIFY(!textDialog->property("visible").toBool());
        QCOMPARE(tv.keys.size(), typed.size() + 2);

        shoot(window, "remote");

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        shoot(window, "shortcuts");
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        QCOMPARE(tv.keys.size(), typed.size() + 2);

        // Delete forgets the TV, after asking.
        auto *forgetDialog = window->findChild<QObject *>("forgetDialog");
        auto *forgetConfirm = window->findChild<QQuickItem *>("forgetConfirm");
        QTest::keyClick(window, Qt::Key_Delete);
        QTRY_VERIFY(forgetDialog->property("opened").toBool());
        QCOMPARE(backend.devices().size(), 2);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          forgetConfirm->mapToScene(QPointF(forgetConfirm->width() / 2, forgetConfirm->height() / 2)).toPoint());
        // It stays listed while the network announces it, no longer paired.
        QTRY_VERIFY(!backend.devices()[0].toMap().value("paired").toBool());
        QCOMPARE(backend.state(), QString("none"));
        QTRY_VERIFY(!forgetDialog->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(TvRemoteTests)
#include "tvremote_tests.moc"
