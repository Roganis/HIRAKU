// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher's e-AMUSEMENT pages (launcher/webpages.h) with the real hiraku-server: started over a
// data folder made here, its one-time address read, the same program asked again (another address),
// told a game runs (the pages' GET /me says so), stopped by its stdin closing; a program that isn't
// there said so. Nothing opens a browser: the address is fetched here over a socket. Then the
// launcher's side (webpagesui.cpp) with settings and saves in folders made here (XDG_CONFIG_HOME,
// XDG_DATA_HOME): where it finds the program, the pages and the data folder, what it says is missing,
// the note beside the button, and the menu's open() with HK_WEBPAGES_PRINT=1 (the address printed).
//
//   test_webpages HIRAKU-SERVER WEB-DIR SCRATCH-DIR      exit 0 when all hold
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QTcpSocket>
#include <QUrl>

#include <cstdio>

#include "webpages.h"

static int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) g_failed++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
        else fprintf(stderr, "ok    %s\n", #x); \
    } while (0)

// address() and the events until it answers
static void ask(const webpages::Where &w, QString &url, QString &error) {
    bool done = false;
    url.clear(), error.clear();
    WebPages::instance().address(w, [&](const QString &u, const QString &e) { url = u, error = e, done = true; });
    QElapsedTimer t;
    t.start();
    while (!done && t.elapsed() < 20000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
}

// One HTTP/1.0 GET to 127.0.0.1:port: the whole answer (status line, headers, body)
static QByteArray get(int port, const QByteArray &path, const QByteArray &cookie = {}) {
    QTcpSocket s;
    s.connectToHost("127.0.0.1", (quint16)port);
    if (!s.waitForConnected(5000)) return {};
    QByteArray req = "GET " + path + " HTTP/1.0\r\nHost: 127.0.0.1:" + QByteArray::number(port) + "\r\n";
    if (!cookie.isEmpty()) req += "Cookie: " + cookie + "\r\n";
    s.write(req + "\r\n");
    QByteArray all;
    while (s.waitForReadyRead(5000)) all += s.readAll();
    return all + s.readAll();
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    const QString top = QString::fromLocal8Bit(argv[3]);
    QDir(top).removeRecursively();
    QDir().mkpath(top + "/config/hiraku");
    QDir().mkpath(top + "/share");
    // (never the player's own settings or saves, never a screen, never a browser)
    qputenv("XDG_CONFIG_HOME", (top + "/config").toLocal8Bit());
    qputenv("XDG_DATA_HOME", (top + "/share").toLocal8Bit());
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("HK_WEBPAGES_PRINT", "1");
    QApplication app(argc, argv);
    const QString server = QString::fromLocal8Bit(argv[1]), web = QString::fromLocal8Bit(argv[2]);
    const QString data = top + "/eamuse";

    // the arguments, and an address in a line
    const webpages::Where w{server, web, data};
    CHECK(webpages::arguments(w) == (QStringList{"local", "--data", data, "--parent", "--web", web}));
    CHECK(webpages::addressIn("hiraku-server: the e-AMUSEMENT pages for this PC: http://127.0.0.1:5/signin?t=ab\r") == "http://127.0.0.1:5/signin?t=ab");
    CHECK(webpages::addressIn("hiraku-server: no address").isEmpty());

    // a program that isn't there: said, nothing waits
    QString url, error;
    ask({top + "/no-such-program", web, data}, url, error);
    CHECK(url.isEmpty() && error.contains("could not be started"));

    // started: a one-time address on this PC
    ask(w, url, error);
    const QRegularExpression shape("^http://127\\.0\\.0\\.1:(\\d+)/signin\\?t=[0-9a-f]{64}$");
    const auto m = shape.match(url);
    CHECK(m.hasMatch() && error.isEmpty());
    const int port = m.captured(1).toInt();
    const qint64 pid = WebPages::instance().processId();
    CHECK(pid > 0);

    // asked again: the same program, another address
    QString again;
    ask(w, again, error);
    CHECK(shape.match(again).hasMatch() && again != url && WebPages::instance().processId() == pid);

    // the address signs in once (a cookie, then on to the pages); a game running is the pages' to know
    const QByteArray signin = get(port, QUrl(url).path(QUrl::FullyEncoded).toUtf8() + "?" + QUrl(url).query(QUrl::FullyEncoded).toUtf8());
    CHECK(signin.startsWith("HTTP/1.1 303") || signin.startsWith("HTTP/1.0 303"));
    const QRegularExpression cookieShape("Set-Cookie: (hk_local=[^;\\r\\n]+)");
    const auto c = cookieShape.match(QString::fromLatin1(signin));
    CHECK(c.hasMatch());
    const QByteArray cookie = c.captured(1).toLatin1();
    CHECK(get(port, QUrl(url).path().toUtf8() + "?" + QUrl(url).query().toUtf8()).contains(" 403 "));   // (once)
    CHECK(get(port, "/api/v1/me", cookie).contains("\"game_running\":false"));
    WebPages::instance().setGameRunning(true);
    QElapsedTimer t;
    t.start();
    bool told = false;
    while (!told && t.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        told = get(port, "/api/v1/me", cookie).contains("\"game_running\":true");
    }
    CHECK(told);
    CHECK(get(port, "/api/v1/me").contains(" 401 "));   // (no cookie: nothing)

    // stopped: its stdin closed, it ends; the data folder holds none of the pages' own files
    WebPages::instance().stop();
    CHECK(!WebPages::instance().running());
    CHECK(get(port, "/api/v1/health").isEmpty());
    CHECK(QFileInfo::exists(top + "/eamuse-pages/local.db"));
    const QStringList inData = QDir(data).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
    CHECK(inData.isEmpty());

    // started again after a stop: a new program
    ask(w, url, error);
    CHECK(shape.match(url).hasMatch() && WebPages::instance().processId() != pid);
    WebPages::instance().stop();
    CHECK(!WebPages::instance().running());

    // --- the launcher's side: hiraku-server in the folder Settings names for the programs, the
    // checkout's web/ (HIRAKU_ROOT), the data folder in the saves made here
    {
        QSettings ini(top + "/config/hiraku/launcher.ini", QSettings::IniFormat);
        ini.setValue("paths/bin", QFileInfo(server).absolutePath());
    }
    qputenv("HIRAKU_ROOT", QFileInfo(web).absolutePath().toLocal8Bit());
    const webpages::Where found = webpages::where();
    CHECK(QFileInfo(found.server) == QFileInfo(server));
    CHECK(QFileInfo(found.web) == QFileInfo(web));
    CHECK(found.data == top + "/share/hiraku/eamuse");
    CHECK(webpages::missing(found).isEmpty());
    CHECK(webpages::missing({top + "/none/hiraku-server", "", found.data}).contains("none/hiraku-server"));
    CHECK(webpages::missing({top + "/none/hiraku-server", "", found.data}).contains("index.html"));
    CHECK(!webpages::note("", false).contains("%"));
    CHECK(webpages::note("http://192.168.1.10:8083/", false).contains("http://192.168.1.10:8083/"));
    CHECK(webpages::note("", true).contains("save folder"));
    CHECK(webpages::note("a<b", false).contains("a&lt;b"));
    // open(), as the menu and the button do: the address printed (HK_WEBPAGES_PRINT), no browser
    const QString printed = top + "/printed.txt";
    fflush(stdout);
    if (!freopen(printed.toLocal8Bit().constData(), "w", stdout)) return 2;
    webpages::open(nullptr);
    t.restart();
    QString said;
    while (t.elapsed() < 20000 && !said.contains("http://")) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        fflush(stdout);
        QFile f(printed);
        if (f.open(QIODevice::ReadOnly)) said = QString::fromUtf8(f.readAll());
    }
    CHECK(QRegularExpression("^web pages: http://127\\.0\\.0\\.1:\\d+/signin\\?t=[0-9a-f]{64}\n$").match(said).hasMatch());
    CHECK(WebPages::instance().running() && QDir(found.data).exists() && QFileInfo::exists(top + "/share/hiraku/eamuse-pages/local.db"));
    WebPages::instance().stop();
    CHECK(!WebPages::instance().running());

    fprintf(stderr, "%s\n", g_failed ? "FAILED" : "all hold");
    return g_failed ? 1 : 0;
}
