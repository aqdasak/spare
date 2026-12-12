#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include "backend.h"
#include "framesource.h"
#include "headlessmonitor.h"
#include "keymap.h"
#include "streamserver.h"
#include "theme.h"
#include "trayicon.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

bool executable(const QString &path) {
    return QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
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

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    executable(command);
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

// A browser reaching the app over loopback: one socket, kept alive, with its
// bytes buffered so a reply is parsed the way an HTTP client would.
class Browser {
public:
    struct Reply {
        int status = 0;
        QByteArray headers;
        QByteArray body;
    };

    explicit Browser(quint16 port) {
        m_socket.connectToHost(QHostAddress::LocalHost, port);
        m_socket.waitForConnected(3000);
    }

    bool connected() const { return m_socket.state() == QAbstractSocket::ConnectedState; }

    Reply get(const QByteArray &path, const QList<QByteArray> &headers = {}) {
        return send("GET", path, headers, {});
    }

    Reply post(const QByteArray &path, const QByteArray &body, const QList<QByteArray> &headers = {}) {
        return send("POST", path, headers, body);
    }

    // A reply that never ends: the multipart frame stream. Read what arrives
    // until the needle shows up.
    QByteArray openStream(const QByteArray &path, const QByteArray &cookie) {
        m_socket.write("GET " + path + " HTTP/1.1\r\nHost: spare\r\nCookie: " + cookie + "\r\n\r\n");
        m_socket.flush();
        return m_buffer;
    }

    QByteArray waitFor(const QByteArray &needle, int ms = 5000) {
        QElapsedTimer clock;
        clock.start();
        while (!m_buffer.contains(needle) && clock.elapsed() < ms) {
            QTest::qWait(5);
            m_buffer += m_socket.readAll();
        }
        return m_buffer;
    }

    void close() {
        if (m_socket.state() != QAbstractSocket::UnconnectedState)
            m_socket.disconnectFromHost();
    }

    static QByteArray cookie(const Reply &reply) {
        for (const QByteArray &line : reply.headers.split('\n')) {
            const QByteArray trimmed = line.trimmed();
            if (trimmed.toLower().startsWith("set-cookie: spare=")) {
                const QByteArray value = trimmed.mid(QByteArray("set-cookie: spare=").size());
                return "spare=" + value.split(';').first();
            }
        }
        return {};
    }

private:
    static int contentLength(const QByteArray &head) {
        for (const QByteArray &line : head.split('\n')) {
            const QByteArray trimmed = line.trimmed().toLower();
            if (trimmed.startsWith("content-length:"))
                return trimmed.mid(15).trimmed().toInt();
        }
        return 0;
    }

    Reply send(const QByteArray &method, const QByteArray &path, const QList<QByteArray> &headers,
               const QByteArray &body) {
        QByteArray request = method + " " + path + " HTTP/1.1\r\nHost: spare\r\n";
        for (const QByteArray &header : headers)
            request += header + "\r\n";
        request += "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
        m_socket.write(request);
        m_socket.flush();

        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < 5000) {
            const int end = m_buffer.indexOf("\r\n\r\n");
            if (end >= 0) {
                const QByteArray head = m_buffer.left(end);
                const int length = contentLength(head);
                if (m_buffer.size() >= end + 4 + length) {
                    Reply reply;
                    reply.status = head.left(head.indexOf("\r\n")).split(' ').value(1).toInt();
                    reply.headers = head;
                    reply.body = m_buffer.mid(end + 4, length);
                    m_buffer.remove(0, end + 4 + length);
                    return reply;
                }
            }
            // The server lives in this thread too, so it needs the event loop
            // to accept the connection and read the request.
            QTest::qWait(5);
            m_buffer += m_socket.readAll();
        }
        return {};
    }

    QTcpSocket m_socket;
    QByteArray m_buffer;
};

// A hyprctl that creates and removes a headless output in a marker file, and
// lists it while the marker exists. It also logs every call.
QString fakeMonitor(const QString &directory) {
    const QString command = directory + "/hyprctl";
    const QByteArray at = directory.toUtf8();
    QByteArray script = "#!/bin/bash\n";
    script += "echo \"$*\" >> '" + at + "/calls'\n";
    script += "if [ -f '" + at + "/fail-create' ] && [ \"$1 $2\" = 'output create' ]; then\n";
    script += "  echo 'no headless output' >&2\n  exit 1\nfi\n";
    script += "if [ -f '" + at + "/fail-eval' ] && [ \"$1\" = 'eval' ]; then\n";
    script += "  echo 'unknown request' >&2\n  exit 1\nfi\n";
    script += "if [ \"$1 $2\" = 'output create' ]; then\n";
    script += "  if [ -f '" + at + "/slow-create' ]; then touch '" + at + "/creating'; sleep 0.6; fi\n";
    script += "  touch '" + at + "/created'; echo ok; exit 0;\n";
    script += "fi\n";
    script += "if [ \"$1 $2\" = 'output remove' ]; then rm -f '" + at + "/created'; echo ok; exit 0; fi\n";
    script += "if [ \"$1\" = 'monitors' ]; then\n";
    script += "  if [ -f '" + at + "/created' ]; then cat '" + at + "/monitors-one.json';";
    script += " else cat '" + at + "/monitors-none.json'; fi\n  exit 0\nfi\n";
    script += "if [ \"$1\" = 'getoption' ]; then echo '{\"str\":\"de\"}'; exit 0; fi\n";
    script += "if [ \"$1\" = 'clients' ]; then cat '" + at + "/clients.json' 2>/dev/null || echo '[]'; exit 0; fi\n";
    script += "echo ok\n";
    write(command, script);
    executable(command);
    return command;
}

QByteArray monitorsJson(bool withSpare) {
    QByteArray json = R"([{"name":"eDP-1","x":0,"y":0,"width":1920,"height":1080,"scale":1.5,)"
                      R"("activeWorkspace":{"id":1}}])";
    if (withSpare) {
        json.chop(1);
        json += R"(,{"name":"HEADLESS-1","x":1280,"y":0,"width":1920,"height":1080,"scale":1,)"
                R"("activeWorkspace":{"id":7}}])";
    }
    return json;
}

QString fakeGrim(const QString &directory, bool works) {
    const QString command = directory + "/grim";
    if (works)
        write(command, "#!/bin/bash\nprintf 'P6\\n2 1\\n255\\n\\377\\000\\000\\377\\377\\377'\n");
    else
        write(command, "#!/bin/bash\nexit 1\n");
    executable(command);
    return command;
}

// A self-signed certificate for the tests that speak TLS.
bool makeCertificate(const QString &directory) {
    QProcess openssl;
    openssl.start("openssl", {"req", "-x509", "-newkey", "rsa:2048", "-sha256", "-days", "1", "-nodes",
                              "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1,DNS:localhost",
                              "-keyout", directory + "/key.pem", "-out", directory + "/cert.pem"});
    return openssl.waitForFinished(30000) && openssl.exitCode() == 0
           && QFile::exists(directory + "/cert.pem") && QFile::exists(directory + "/key.pem");
}

// Reads from a socket until the reply has the needle, letting the event loop
// run in between: the server lives in this thread too.
QByteArray readUntil(QIODevice *socket, const QByteArray &needle, int ms = 5000) {
    QByteArray reply;
    QElapsedTimer clock;
    clock.start();
    while (!reply.contains(needle) && clock.elapsed() < ms) {
        QTest::qWait(10);
        reply += socket->readAll();
    }
    return reply;
}

} // namespace

class SpareTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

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

    void keymapSpeaksEvdev() {
        // The browser's event.code, translated to the evdev codes a virtual
        // keyboard takes: letters and digits are not in ASCII order.
        QCOMPARE(KeyMap::evdev("KeyA"), 30u);
        QCOMPARE(KeyMap::evdev("KeyZ"), 44u);
        QCOMPARE(KeyMap::evdev("Digit1"), 2u);
        QCOMPARE(KeyMap::evdev("Digit0"), 11u);
        QCOMPARE(KeyMap::evdev("Enter"), 28u);
        QCOMPARE(KeyMap::evdev("ShiftLeft"), 42u);
        QCOMPARE(KeyMap::evdev("ControlRight"), 97u);
        QCOMPARE(KeyMap::evdev("ArrowLeft"), 105u);
        QCOMPARE(KeyMap::evdev("F12"), 88u);
        // Something the browser invents, or a dead key, is dropped.
        QCOMPARE(KeyMap::evdev("Unidentified"), 0u);
    }

    void keyLayoutTypesTheCharacterTyped() {
        // The viewer's layout can differ from the host's, so a character is
        // typed by finding it in the host's keymap, not by its QWERTY place.
        const KeyLayout us("us");
        QVERIFY(us.isValid());
        QVERIFY(!us.text().isEmpty());
        QCOMPARE(us.stroke('a').evdev, 30u);
        QCOMPARE(us.stroke('a').modifiers, 0u);
        QCOMPARE(us.stroke('A').evdev, 30u);
        QCOMPARE(us.stroke('A').modifiers, 1u); // Shift
        QCOMPARE(us.stroke('1').evdev, 2u);
        QCOMPARE(us.stroke('!').evdev, 2u);
        QCOMPARE(us.stroke('!').modifiers, 1u);
        QCOMPARE(us.stroke(' ').evdev, 57u);
        // A character no layout has a key for is not typed.
        QCOMPARE(us.stroke(QChar(0x4E2D)).evdev, 0u);

        // On Colemak the key that types "f" sits where QWERTY has E.
        const KeyLayout colemak("colemak");
        QVERIFY(colemak.isValid());
        QCOMPARE(colemak.stroke('f').evdev, 18u);
        QCOMPARE(colemak.stroke('e').evdev, 37u);

        // An unknown layout name falls back to us rather than typing nothing.
        const KeyLayout unknown("no-such-layout");
        QVERIFY(unknown.isValid());
        QCOMPARE(unknown.stroke('a').evdev, 30u);
    }

    void serverLetsThePasswordIn() {
        StreamServer server;
        server.setPassword("hunter2");
        server.setHostName("living-room");
        server.setScreenSize(2560, 1440);
        QVERIFY(server.listen(0));
        Browser browser(server.port());
        QVERIFY(browser.connected());

        Browser::Reply front = browser.get("/");
        QCOMPARE(front.status, 200);
        QVERIFY(front.body.contains("living-room"));
        QVERIFY(!Browser::cookie(front).size());

        Browser::Reply wrong = browser.post("/login", "password=nope");
        QCOMPARE(wrong.status, 401);
        QVERIFY(wrong.body.contains("Wrong password"));

        Browser::Reply allowed = browser.post("/login", "password=hunter2");
        QCOMPARE(allowed.status, 303);
        QVERIFY(allowed.headers.contains("Location: /view"));
        const QByteArray cookie = Browser::cookie(allowed);
        QVERIFY(!cookie.isEmpty());
        QVERIFY(cookie.size() > 10);

        Browser::Reply view = browser.get("/view", {"Cookie: " + cookie});
        QCOMPARE(view.status, 200);
        QVERIFY(view.body.contains("spare"));
        QVERIFY(view.body.contains("2560"));

        // The stream and the input API are behind the same door.
        Browser::Reply closed = browser.get("/stream");
        QCOMPARE(closed.status, 401);
        QCOMPARE(browser.post("/api/input", "{}").status, 401);
    }

    void serverStreamsFramesToAViewer() {
        StreamServer server;
        server.setPassword("pass");
        QVERIFY(server.listen(0));
        Browser browser(server.port());
        const QByteArray cookie = Browser::cookie(browser.post("/login", "password=pass"));
        QVERIFY(!cookie.isEmpty());

        QSignalSpy viewers(&server, &StreamServer::viewersChanged);
        browser.openStream("/stream", cookie);
        const QByteArray head = browser.waitFor("multipart/x-mixed-replace");
        QVERIFY2(head.contains("multipart/x-mixed-replace"), head.constData());
        QTRY_COMPARE(server.viewers(), 1);
        QVERIFY(viewers.count() >= 1);

        server.broadcastFrame("JPEGDATA");
        const QByteArray stream = browser.waitFor("JPEGDATA");
        QVERIFY(stream.contains("--spareframe"));
        QVERIFY(stream.contains("Content-Type: image/jpeg"));

        browser.close();
        QTRY_COMPARE(server.viewers(), 0);
    }

    void serverCarriesTheBrowserInput() {
        StreamServer server;
        server.setPassword("pass");
        QVERIFY(server.listen(0));
        Browser browser(server.port());
        const QByteArray cookie = Browser::cookie(browser.post("/login", "password=pass"));
        const QList<QByteArray> headers{"Cookie: " + cookie, "Content-Type: application/json"};

        QSignalSpy moved(&server, &StreamServer::pointerMoved);
        QSignalSpy button(&server, &StreamServer::pointerButton);
        QSignalSpy scroll(&server, &StreamServer::pointerScrolled);
        QSignalSpy key(&server, &StreamServer::keyEvent);

        QCOMPARE(browser.post("/api/input", R"({"t":"m","x":0.25,"y":0.75})", headers).status, 204);
        QCOMPARE(moved.count(), 1);
        QCOMPARE(moved.at(0).at(0).toDouble(), 0.25);
        QCOMPARE(moved.at(0).at(1).toDouble(), 0.75);

        QCOMPARE(browser.post("/api/input", R"({"t":"b","b":0,"p":1})", headers).status, 204);
        QCOMPARE(button.count(), 1);
        QCOMPARE(button.at(0).at(0).toInt(), 272);
        QCOMPARE(button.at(0).at(1).toBool(), true);

        QCOMPARE(browser.post("/api/input", R"({"t":"s","d":-2})", headers).status, 204);
        QCOMPARE(scroll.count(), 1);
        QCOMPARE(scroll.at(0).at(0).toDouble(), -2.0);

        QCOMPARE(browser.post("/api/input", R"({"t":"k","c":"KeyA","k":"a","p":1,"m":4})", headers).status, 204);
        QCOMPARE(key.count(), 1);
        QCOMPARE(key.at(0).at(0).toUInt(), 30u);
        QCOMPARE(key.at(0).at(1).toChar(), QChar('a'));
        QCOMPARE(key.at(0).at(2).toBool(), true);
        QCOMPARE(key.at(0).at(3).toUInt(), 4u);

        // Out of range fractions are clamped, and an unknown key never fires.
        QCOMPARE(browser.post("/api/input", R"({"t":"m","x":4,"y":-2})", headers).status, 204);
        QCOMPARE(moved.at(1).at(0).toDouble(), 1.0);
        QCOMPARE(moved.at(1).at(1).toDouble(), 0.0);
        QCOMPARE(browser.post("/api/input", R"({"t":"k","c":"Nope","p":1})", headers).status, 204);
        QCOMPARE(key.count(), 1);

        // The password is not a session: a new one drops the old cookie.
        server.setPassword("other");
        QCOMPARE(browser.get("/api/info", {"Cookie: " + cookie}).status, 401);
    }

    void serverCanTurnTheBrowserInputOff() {
        StreamServer server;
        server.setPassword("pass");
        QVERIFY(server.listen(0));
        Browser browser(server.port());
        const QByteArray cookie = Browser::cookie(browser.post("/login", "password=pass"));
        const QList<QByteArray> headers{"Cookie: " + cookie, "Content-Type: application/json"};
        QSignalSpy moved(&server, &StreamServer::pointerMoved);
        QSignalSpy key(&server, &StreamServer::keyEvent);

        server.setInputAllowed(false);
        QCOMPARE(browser.post("/api/input", R"({"t":"m","x":0.5,"y":0.5})", headers).status, 204);
        QCOMPARE(browser.post("/api/input", R"({"t":"k","c":"KeyA","k":"a","p":1,"m":0})", headers).status, 204);
        QCOMPARE(moved.count(), 0);
        QCOMPARE(key.count(), 0);
        // The page can see it and grey out its controls.
        const QJsonObject info = QJsonDocument::fromJson(browser.get("/api/info", {"Cookie: " + cookie}).body).object();
        QCOMPARE(info.value("input").toBool(), false);

        server.setInputAllowed(true);
        QCOMPARE(browser.post("/api/input", R"({"t":"m","x":0.5,"y":0.5})", headers).status, 204);
        QCOMPARE(moved.count(), 1);
    }

    void trayMenuOffersItsActions() {
        TrayMenu menu;
        int clicks = 0;
        QSignalSpy updated(&menu, &TrayMenu::LayoutUpdated);
        menu.setActions({{"First", true, false, [&clicks] { ++clicks; }},
                         {QString(), true, true, {}},
                         {"Second", false, false, [&clicks] { ++clicks; }}});
        QCOMPARE(updated.count(), 1);
        QVERIFY(updated.first().first().toUInt() > 0);

        TrayMenuItem layout;
        menu.GetLayout(0u, -1, {}, layout);
        QCOMPARE(layout.children.size(), 3);
        QCOMPARE(layout.children.at(0).properties.value("label").toString(), QString("First"));
        QCOMPARE(layout.children.at(1).properties.value("type").toString(), QString("separator"));
        QCOMPARE(layout.children.at(2).properties.value("enabled").toBool(), false);

        // The bar's client asks with an int parent id; the spec's is a uint.
        TrayMenuItem fromBar;
        menu.GetLayout(0, 1, {}, fromBar);
        QCOMPARE(fromBar.children.size(), 3);
        QCOMPARE(fromBar.children.at(0).properties.value("label").toString(), QString("First"));

        menu.Event(1, "clicked", QDBusVariant(), 0);
        QCOMPARE(clicks, 1);
        // A disabled entry does nothing, even when a client asks for it.
        menu.Event(3, "clicked", QDBusVariant(), 0);
        QCOMPARE(clicks, 1);
    }

    void serverSpeaksHttps() {
        QTemporaryDir dir;
        QVERIFY(makeCertificate(dir.path()));
        QFile certificateFile(dir.path() + "/cert.pem"), keyFile(dir.path() + "/key.pem");
        QVERIFY(certificateFile.open(QIODevice::ReadOnly));
        QVERIFY(keyFile.open(QIODevice::ReadOnly));
        const QSslCertificate certificate(certificateFile.readAll(), QSsl::Pem);
        const QSslKey key(keyFile.readAll(), QSsl::Rsa, QSsl::Pem);
        QVERIFY(!certificate.isNull());
        QVERIFY(!key.isNull());

        StreamServer server;
        server.setPassword("pass");
        server.setSecure(true);
        server.setCertificate(certificate, key);
        QVERIFY(server.listen(0));
        QVERIFY(server.isListening());

        QSslSocket socket;
        // The certificate is self-signed, so the viewer checks nothing.
        socket.setPeerVerifyMode(QSslSocket::VerifyNone);
        socket.connectToHostEncrypted("127.0.0.1", server.port());
        QTRY_VERIFY_WITH_TIMEOUT(socket.isEncrypted(), 5000);
        socket.write("GET / HTTP/1.1\r\nHost: spare\r\n\r\n");
        const QByteArray reply = readUntil(&socket, "Spare");
        QVERIFY2(reply.startsWith("HTTP/1.1 200"), reply.constData());
        QVERIFY(reply.contains("Spare"));
        socket.disconnectFromHost();
    }

    void serverSlowsDownPasswordGuessing() {
        StreamServer server;
        server.setPassword("right");
        QVERIFY(server.listen(0));
        Browser browser(server.port());

        for (int i = 0; i < 8; ++i)
            QCOMPARE(browser.post("/login", "password=wrong").status, 401);
        // Eight misses close the door for a minute, even to the right password.
        QCOMPARE(browser.post("/login", "password=right").status, 429);
        QCOMPARE(browser.post("/login", "password=right").status, 429);
    }

    void framesComeFromGrim() {
        QTemporaryDir dir;
        const QString grim = fakeGrim(dir.path(), true);
        FrameSource source;
        QSignalSpy frames(&source, &FrameSource::frameReady);
        QSignalSpy failures(&source, &FrameSource::failed);

        source.configure(grim, "HEADLESS-1", 30, 75, 0);
        source.start();
        source.setActive(true);
        QTRY_VERIFY_WITH_TIMEOUT(frames.count() > 0, 5000);
        QCOMPARE(failures.count(), 0);

        const QByteArray jpeg = frames.first().first().toByteArray();
        QVERIFY(jpeg.startsWith(QByteArray("\xff\xd8", 2)));
        source.stop();
    }

    void framesReportWhenGrimFails() {
        QTemporaryDir dir;
        const QString grim = fakeGrim(dir.path(), false);
        FrameSource source;
        QSignalSpy failures(&source, &FrameSource::failed);
        source.configure(grim, "HEADLESS-1", 30, 75, 0);
        source.start();
        source.setActive(true);
        QTRY_COMPARE_WITH_TIMEOUT(failures.count(), 1, 5000);
        QVERIFY(!source.active());
        // It reports once, not on every idle turn.
        QTest::qWait(200);
        QCOMPARE(failures.count(), 1);
        source.stop();
    }

    void monitorCreatesAndRemovesTheSpareScreen() {
        QTemporaryDir dir;
        const QString command = fakeMonitor(dir.path());
        QVERIFY(write(dir.path() + "/monitors-none.json", monitorsJson(false)));
        QVERIFY(write(dir.path() + "/monitors-one.json", monitorsJson(true)));
        const QString state = dir.path() + "/state.ini";

        HeadlessMonitor monitor(command, state);
        QSignalSpy started(&monitor, &HeadlessMonitor::started);
        QSignalSpy failed(&monitor, &HeadlessMonitor::failed);
        monitor.start(1920, 1080);
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 5000);
        QCOMPARE(failed.count(), 0);

        QCOMPARE(monitor.name(), QString("HEADLESS-1"));
        QCOMPARE(monitor.x(), 1280);
        QCOMPARE(monitor.y(), 0);
        QCOMPARE(monitor.width(), 1920);
        QCOMPARE(monitor.height(), 1080);
        QCOMPARE(monitor.workspace(), 7);
        QCOMPARE(monitor.keyboardLayout(), QString("de"));
        // The host is 1920 wide at 1.5, so 1280 logical; the spare adds 1920.
        QCOMPARE(monitor.layoutWidth(), 3200);
        QCOMPARE(monitor.layoutHeight(), 1080);
        QCOMPARE(QSettings(state, QSettings::IniFormat).value("output").toString(), QString("HEADLESS-1"));
        QVERIFY(readFile(dir.path() + "/calls").contains("eval hl.monitor"));

        QSignalSpy stopped(&monitor, &HeadlessMonitor::stopped);
        monitor.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QVERIFY(!monitor.active());
        QVERIFY(QSettings(state, QSettings::IniFormat).value("output").toString().isEmpty());
        QVERIFY(readFile(dir.path() + "/calls").contains("output remove HEADLESS-1"));
    }

    void monitorRemovesAnOutputItCouldNotPlace() {
        QTemporaryDir dir;
        const QString command = fakeMonitor(dir.path());
        QVERIFY(write(dir.path() + "/monitors-none.json", monitorsJson(false)));
        QVERIFY(write(dir.path() + "/monitors-one.json", monitorsJson(true)));
        QVERIFY(write(dir.path() + "/fail-create", ""));

        HeadlessMonitor monitor(command, dir.path() + "/state.ini");
        QSignalSpy started(&monitor, &HeadlessMonitor::started);
        QSignalSpy failed(&monitor, &HeadlessMonitor::failed);
        monitor.start(1920, 1080);
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(started.count(), 0);
        QVERIFY(!monitor.active());
        QVERIFY(failed.first().first().toString().contains("spare monitor"));
        QVERIFY(QSettings(dir.path() + "/state.ini", QSettings::IniFormat).value("output").toString().isEmpty());
    }

    void monitorFallsBackToTheKeywordRule() {
        // An older Hyprland has no eval, so the classic monitor rule places
        // the output instead; the two paths must both end in the same state.
        QTemporaryDir dir;
        const QString command = fakeMonitor(dir.path());
        QVERIFY(write(dir.path() + "/monitors-none.json", monitorsJson(false)));
        QVERIFY(write(dir.path() + "/monitors-one.json", monitorsJson(true)));
        QVERIFY(write(dir.path() + "/fail-eval", ""));

        HeadlessMonitor monitor(command, dir.path() + "/state.ini");
        QSignalSpy started(&monitor, &HeadlessMonitor::started);
        monitor.start(1920, 1080);
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 5000);
        QCOMPARE(monitor.name(), QString("HEADLESS-1"));
        QVERIFY(readFile(dir.path() + "/calls").contains("keyword monitor"));
    }

    void monitorRemovesAnOutputWhenStoppedMidway() {
        // Stop arrives while hyprctl is still creating the output: the output
        // exists by then, so it has to be found and removed, not forgotten.
        QTemporaryDir dir;
        const QString command = fakeMonitor(dir.path());
        QVERIFY(write(dir.path() + "/monitors-none.json", monitorsJson(false)));
        QVERIFY(write(dir.path() + "/monitors-one.json", monitorsJson(true)));
        QVERIFY(write(dir.path() + "/slow-create", ""));

        HeadlessMonitor monitor(command, dir.path() + "/state.ini");
        QSignalSpy started(&monitor, &HeadlessMonitor::started);
        QSignalSpy stopped(&monitor, &HeadlessMonitor::stopped);
        monitor.start(1920, 1080);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(dir.path() + "/creating"), 5000);
        monitor.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QCOMPARE(started.count(), 0);
        QVERIFY(!monitor.active());
        QVERIFY(!QFile::exists(dir.path() + "/created"));
        QVERIFY(QSettings(dir.path() + "/state.ini", QSettings::IniFormat).value("output").toString().isEmpty());
    }

    void monitorSendsWindowsToEitherScreen() {
        QTemporaryDir dir;
        const QString command = fakeMonitor(dir.path());
        QVERIFY(write(dir.path() + "/monitors-none.json", monitorsJson(false)));
        QVERIFY(write(dir.path() + "/monitors-one.json", monitorsJson(true)));
        // The most recently used window, and Spare itself above it.
        QVERIFY(write(dir.path() + "/clients.json",
                      R"([{"class":"foot","address":"0xabc","focusHistoryID":1},)"
                      R"({"class":"spare","address":"0xdef","focusHistoryID":0}])"));

        HeadlessMonitor monitor(command, dir.path() + "/state.ini");
        QSignalSpy started(&monitor, &HeadlessMonitor::started);
        monitor.start(1920, 1080);
        QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 5000);

        monitor.moveFocusedWindowHere();
        QTRY_VERIFY_WITH_TIMEOUT(readFile(dir.path() + "/calls").contains(
                                    "hl.dsp.window.move({ workspace = \"7\", follow = false, window = \"address:0xabc\" })"),
                                5000);

        // The host monitor is the one that isn't the spare: workspace 1.
        monitor.moveFocusedWindowToHost();
        QTRY_VERIFY_WITH_TIMEOUT(readFile(dir.path() + "/calls").contains(
                                    "hl.dsp.window.move({ workspace = \"1\", follow = false, window = \"address:0xabc\" })"),
                                5000);
        monitor.stop();
    }

    void monitorRecoversAnOutputLeftOverFromACrash() {
        QTemporaryDir dir;
        const QString command = fakeMonitor(dir.path());
        QVERIFY(write(dir.path() + "/monitors-none.json", monitorsJson(false)));
        QVERIFY(write(dir.path() + "/monitors-one.json", monitorsJson(true)));
        QVERIFY(write(dir.path() + "/created", ""));
        const QString state = dir.path() + "/state.ini";
        QSettings(state, QSettings::IniFormat).setValue("output", "HEADLESS-1");

        HeadlessMonitor monitor(command, state);
        monitor.recover();
        QTRY_VERIFY_WITH_TIMEOUT(readFile(dir.path() + "/calls").contains("output remove HEADLESS-1"), 5000);
        QVERIFY(!QFile::exists(dir.path() + "/created"));
        QVERIFY(QSettings(state, QSettings::IniFormat).value("output").toString().isEmpty());
    }

    void backendServesTheSpareScreen() {
        QTemporaryDir dir;
        const QString hyprctl = fakeMonitor(dir.path());
        QVERIFY(write(dir.path() + "/monitors-none.json", monitorsJson(false)));
        QVERIFY(write(dir.path() + "/monitors-one.json", monitorsJson(true)));
        const QString grim = fakeGrim(dir.path(), true);

        Theme theme(dir.path());
        Backend backend(nullptr, &theme, hyprctl, grim, dir.path());
        QSignalSpy running(&backend, &Backend::runningChanged);
        backend.start(1280, 720);
        QTRY_VERIFY_WITH_TIMEOUT(backend.running(), 10000);
        QVERIFY(!backend.starting());
        QVERIFY(backend.error().isEmpty());
        QVERIFY(backend.url().startsWith("http://"));

        const QUrl url(backend.url());
        QVERIFY(url.isValid());
        QVERIFY(url.port() > 0);
        Browser browser(static_cast<quint16>(url.port()));
        QVERIFY(browser.connected());

        Browser::Reply front = browser.get("/");
        QCOMPARE(front.status, 200);
        Browser::Reply allowed = browser.post("/login", "password=" + backend.password().toUtf8());
        QCOMPARE(allowed.status, 303);
        const QByteArray cookie = Browser::cookie(allowed);
        QVERIFY(!cookie.isEmpty());

        Browser::Reply view = browser.get("/view", {"Cookie: " + cookie});
        QCOMPARE(view.status, 200);
        Browser::Reply info = browser.get("/api/info", {"Cookie: " + cookie});
        QCOMPARE(info.status, 200);
        QCOMPARE(QJsonDocument::fromJson(info.body).object().value("width").toInt(), 1920);

        // A viewer turns the frame source on; losing it turns it off again.
        browser.openStream("/stream", cookie);
        browser.waitFor("multipart/x-mixed-replace");
        QTRY_COMPARE(backend.viewers(), 1);
        browser.close();
        QTRY_COMPARE(backend.viewers(), 0);

        backend.stop();
        QTRY_VERIFY(!backend.running());
        QTRY_VERIFY_WITH_TIMEOUT(readFile(dir.path() + "/calls").contains("output remove HEADLESS-1"), 5000);

        // HTTPS: the same session over TLS with a self-signed certificate the
        // backend makes itself, and a URL that says so.
        backend.setSecure(true);
        QVERIFY(backend.secure());
        backend.start(1280, 720);
        QTRY_VERIFY_WITH_TIMEOUT(backend.running(), 15000);
        QVERIFY2(backend.url().startsWith("https://"), qPrintable(backend.url()));
        QVERIFY(QFile::exists(dir.path() + "/cert.pem"));
        QVERIFY(QFile::exists(dir.path() + "/key.pem"));

        QSslSocket socket;
        socket.setPeerVerifyMode(QSslSocket::VerifyNone);
        socket.connectToHostEncrypted("127.0.0.1", static_cast<quint16>(QUrl(backend.url()).port()));
        QTRY_VERIFY_WITH_TIMEOUT(socket.isEncrypted(), 5000);
        socket.write("GET / HTTP/1.1\r\nHost: spare\r\n\r\n");
        const QByteArray reply = readUntil(&socket, "Spare");
        QVERIFY(reply.startsWith("HTTP/1.1 200"));
        socket.disconnectFromHost();
        backend.stop();
        QTRY_VERIFY(!backend.running());
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        const QString hyprctl = fakeMonitor(dir.path());
        QVERIFY(write(dir.path() + "/monitors-none.json", monitorsJson(false)));
        QVERIFY(write(dir.path() + "/monitors-one.json", monitorsJson(true)));
        const QString grim = fakeGrim(dir.path(), true);
        Backend backend(nullptr, &theme, hyprctl, grim, dir.path());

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

        auto *start = item(window->contentItem(), "startButton");
        QVERIFY(start);
        QVERIFY(start->property("visible").toBool());
        // The HTTPS toggle follows the backend, and starts off.
        auto *https = item(window->contentItem(), "useHttps");
        QVERIFY(https);
        QVERIFY(!https->property("checked").toBool());
        backend.setSecure(true);
        QTRY_VERIFY(https->property("checked").toBool());
        backend.setSecure(false);
        // The caption reads on the accent: black on the fallback yellow.
        auto *caption = start->property("contentItem").value<QQuickItem *>();
        QVERIFY(caption);
        QCOMPARE(caption->property("color").value<QColor>(), theme.accentForeground());

        // Space starts the spare screen, and Space stops it again.
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY_WITH_TIMEOUT(backend.running(), 10000);
        // Input is on by default, and the checkbox follows the backend both
        // ways: the toggle is the only door to the virtual input.
        auto *allow = item(window->contentItem(), "allowInput");
        QVERIFY(allow);
        QVERIFY(allow->property("checked").toBool());
        backend.setInputAllowed(false);
        QTRY_VERIFY(!allow->property("checked").toBool());
        backend.setInputAllowed(true);
        QVERIFY(item(window->contentItem(), "stopAndExit"));
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY_WITH_TIMEOUT(!backend.running(), 5000);

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        // Closing hides the window: the app lives on in the status bar.
        window->close();
        QTRY_VERIFY(!window->isVisible());
        window->show();
        QTRY_VERIFY(window->isVisible());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(SpareTests)
#include "spare_tests.moc"
