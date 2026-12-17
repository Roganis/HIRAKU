// SPDX-License-Identifier: GPL-3.0-or-later
// NET TAISEN rooms, the launcher's side (launcher/roomcode.h, launcher/room.h):
//   - the room's code: round trips (IPv4, IPv6, a host name; the room's own ports and others), the
//     letters (groups of four, none that look alike, small letters and spaces taken), and what isn't
//     one said as such (nothing, junk, too short, a letter wrong, a newer version, bytes that make no
//     room); the key made from it
//   - the arguments: the room's server's (hiraku-eamuse), and a game's server in a room or not
//   - the session's rule: a room never touches Settings' saved server (the file the same, byte for
//     byte), and out of the room the games get Settings' again
//   - the declaration: games/*/game.toml's net_battle = "relay" is pop'n music 12 to 18's
//   - the real hiraku-eamuse as the room's child (ports here's own, never the defaults): opened, its
//     count read, Join's check of it, closed with its stdin; a port taken (the relay's, the games'):
//     said, at once, no room
//
//   test_room HIRAKU-EAMUSE GAMES-DIR SCRATCH-DIR [PORT]     exit 0 when all hold (PORT, and PORT+1..3:
//                                                           free TCP ports for the server; none given:
//                                                           four found free below 32768, see freePorts)
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <functional>

#include "room.h"
#include "roomcode.h"

static int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) g_failed++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
        else fprintf(stderr, "ok    %s\n", #x); \
    } while (0)

using room::Address;
using room::Problem;

static Address made(const QString &host, quint16 port = room::kPort, quint16 relay = room::kRelayPort) {
    return Address{host, port, relay, QByteArray::fromHex("8899aabbccddeeff")};
}

static Address back(const QString &code, Problem *p = nullptr) {
    Address a;
    const Problem got = room::decode(code, &a);
    if (p) *p = got;
    return a;
}

// a code made by hand: the bytes, their CRC, the letters
static QString byHand(QByteArray b) {
    const quint16 crc = qChecksum(b);
    b.append((char)(crc >> 8));
    b.append((char)(crc & 255));
    return room::grouped(room::spelled(b));
}

static void codes() {
    // round trips
    for (const Address &a : {made("192.168.1.20"), made("10.0.0.5", 8080, 9000), made("203.0.113.7", room::kPort, 5800),
                             made("2001:db8::5"), made("2001:db8:1:2:3:4:5:6", 40000), made("my-pc.example.net"),
                             made("router-7.dyn.example.org", 5741, 5742), made("x")}) {
        const QString code = room::encode(a);
        Problem p = Problem::Malformed;
        const Address b = back(code, &p);
        fprintf(stderr, "      %s -> %s\n", qPrintable(room::plainAddress(a)), qPrintable(code));
        CHECK(!code.isEmpty() && p == Problem::None && b == a);
    }
    // names: in small letters, the root's dot left out
    CHECK(back(room::encode(made("My-PC.Example.NET."))).host == "my-pc.example.net");
    // the room's own ports cost nothing: an IPv4 room is 26 letters, in seven groups
    const QString code = room::encode(made("192.168.1.20"));
    CHECK(code.size() == 26 + 6 && code.count('-') == 6);
    CHECK(room::encode(made("192.168.1.20", 5000)).size() > code.size());
    static const QRegularExpression groups(R"(^([2-9A-HJ-NP-Z]{4}-)*[2-9A-HJ-NP-Z]{1,4}$)");
    for (const Address &a : {made("192.168.1.20"), made("2001:db8::5"), made("my-pc.example.net")}) {
        const QString c = room::encode(a);
        CHECK(groups.match(c).hasMatch());
        CHECK(!c.contains('0') && !c.contains('O') && !c.contains('1') && !c.contains('I') && !c.contains('l'));
    }
    // as pasted: small letters, spaces, no dashes, a dash of another kind, a new line
    CHECK(back(code.toLower()) == made("192.168.1.20"));
    CHECK(back("  " + QString(code).replace('-', ' ') + "\n") == made("192.168.1.20"));
    CHECK(back(QString(code).remove('-')) == made("192.168.1.20"));
    CHECK(back(QString(code).replace('-', QChar(0x2013))) == made("192.168.1.20"));
    // not a code
    Problem p;
    back("", &p);
    CHECK(p == Problem::Empty);
    back(" - - ", &p);
    CHECK(p == Problem::Empty);
    back("hello, world", &p);
    CHECK(p == Problem::Letters);
    back("0O1I-2345", &p);
    CHECK(p == Problem::Letters);
    back(QString::fromUtf8("ＡＢＣＤ"), &p);   // (letters outside ASCII)
    CHECK(p == Problem::Letters);
    back("ABCD", &p);
    CHECK(p == Problem::Short);
    // a letter wrong, one missing, one more, two swapped: the CRC says so
    auto changed = [&](int at, QChar to) { QString c = code; c[at] = to; return c; };
    back(changed(3, code[3] == 'Z' ? 'Y' : 'Z'), &p);
    CHECK(p == Problem::Checksum);
    back(changed(code.size() - 3, code[code.size() - 3] == 'Z' ? 'Y' : 'Z'), &p);
    CHECK(p == Problem::Checksum);
    back(QString(code).remove(10, 1), &p);
    CHECK(p == Problem::Checksum);
    back(code + "QQ", &p);
    CHECK(p == Problem::Checksum);
    {
        QString c = code;
        std::swap(c[0], c[1]);
        if (c != code) {
            back(c, &p);
            CHECK(p == Problem::Checksum);
        }
    }
    // made by hand: a newer version; the right CRC round bytes that make no room
    const QByteArray secret = QByteArray::fromHex("8899aabbccddeeff");
    QByteArray v1("\x01\x00\xc0\xa8\x01\x14", 6);
    CHECK(back(byHand(v1 + secret)) == made("192.168.1.20"));
    QByteArray v2 = v1;
    v2[0] = 2;
    back(byHand(v2 + secret), &p);
    CHECK(p == Problem::Version);
    back(byHand(v1 + secret.left(7)), &p);   // the secret cut short
    CHECK(p == Problem::Malformed);
    back(byHand(v1 + secret + "\x01"), &p);   // a byte too many
    CHECK(p == Problem::Malformed);
    QByteArray kind3 = v1;
    kind3[1] = 3;   // no such address kind
    back(byHand(kind3 + secret), &p);
    CHECK(p == Problem::Malformed);
    QByteArray flags = v1;
    flags[1] = 0x10;   // a flag no version 1 has
    back(byHand(flags + secret), &p);
    CHECK(p == Problem::Malformed);
    back(byHand(QByteArray("\x01\x02\x03-x.", 6) + secret), &p);   // a "name" that isn't one
    CHECK(p == Problem::Malformed);
    back(byHand(QByteArray("\x01\x04\xc0\xa8\x01\x14\x00\x00", 8) + secret), &p);   // port 0
    CHECK(p == Problem::Malformed);
    // what has no code
    CHECK(room::encode(made("")).isEmpty());
    CHECK(room::encode(made("300.1.1.1")).isEmpty());
    CHECK(room::encode(made("fe80::1%eth0")).isEmpty());
    CHECK(room::encode(made("-bad-.example")).isEmpty());
    CHECK(room::encode(made("1.2.3")).isEmpty());
    CHECK(room::encode(made(QString(101, 'a'))).isEmpty());
    CHECK(room::encode(Address{"192.168.1.20", room::kPort, room::kRelayPort, QByteArray(7, 'x')}).isEmpty());
    CHECK(room::encode(made("192.168.1.20", 0)).isEmpty());
    // kinds, the plain address
    CHECK(room::kindOf("192.168.1.20") == room::Kind::IPv4);
    CHECK(room::kindOf("::1") == room::Kind::IPv6);
    CHECK(room::kindOf("localhost") == room::Kind::Name);
    CHECK(room::kindOf("a b") == room::Kind::Bad);
    CHECK(room::plainAddress(made("2001:db8::5")) == "[2001:db8::5]:5739");
    CHECK(room::plainAddress(made("my-pc.example.net", 8080)) == "my-pc.example.net:8080");
    // the key: from the secret, the same each time, long enough for the server (keyed.h: 12 at least)
    const QString key = room::keyOf(secret);
    CHECK(key.startsWith("room-") && key.size() == 5 + 13 && key == room::keyOf(secret) && key != room::keyOf(QByteArray(8, 0)));
    CHECK(room::newSecret().size() == room::kSecretBytes && room::newSecret() != room::newSecret());
}

static void arguments(const QString &top) {
    // the room's server
    const room::HostPlan plan{"/x/hiraku-eamuse", "/saves/eamuse", "/config/room/key.txt", room::kPort, room::kRelayPort};
    CHECK(room::hostArguments(plan) ==
          (QStringList{"--port", "5739", "--data", "/saves/eamuse", "--key-file", "/config/room/key.txt", "--shop-lan", "--all-cabinets", "--quiet", "--parent"}));
    room::HostPlan other = plan;
    other.port = 6000, other.relayPort = 6001;
    CHECK(room::hostArguments(other) == (QStringList{"--port", "6000", "--data", "/saves/eamuse", "--key-file", "/config/room/key.txt",
                                                     "--shop-lan", "--all-cabinets", "--quiet", "--parent", "--relay-port", "6001"}));
    CHECK(room::battles("relay") && !room::battles("") && !room::battles("lan"));
    int c = -1, w = -1;
    CHECK(room::countIn("hiraku-eamuse: relay: 2 cabinets, 1 waiting in a lobby", &c, &w) && c == 2 && w == 1);
    CHECK(room::countIn("hiraku-eamuse: relay: 1 cabinet, 0 waiting in a lobby", &c, &w) && c == 1 && w == 0);
    CHECK(!room::countIn("hiraku-eamuse: e-AMUSE3 on 0.0.0.0:5739", &c, &w));

    // a game's server: Settings' saved one, a room's on top of it
    const QString ini = top + "/launcher.ini";
    {
        QSettings s(ini, QSettings::IniFormat);
        s.setValue("eamuse/url", "saved.example:8080");
        s.setValue("eamuse/smartea", true);
        s.setValue("eamuse/key", "saved-key-abcdefgh");
        s.sync();
    }
    QFile f(ini);
    CHECK(f.open(QIODevice::ReadOnly));
    const QByteArray before = f.readAll();
    f.close();
    QSettings s(ini, QSettings::IniFormat);
    const QStringList saved{"-url", "saved.example:8080", "-smartea"};
    room::Session none;
    CHECK(room::serverArguments(s, none, true) == saved);
    CHECK(room::serverKey(s, none, true) == "saved-key-abcdefgh");
    room::Session joined{room::Session::Joined, made("192.168.1.20"), room::keyOf(made("x").secret)};
    CHECK(room::serverArguments(s, joined, true) == (QStringList{"-url", "192.168.1.20:5739"}));
    CHECK(room::serverKey(s, joined, true) == room::keyOf(made("x").secret));
    CHECK(room::serverArguments(s, joined, false) == saved);   // a game that doesn't battle: Settings'
    CHECK(room::serverKey(s, joined, false) == "saved-key-abcdefgh");
    joined.where = made("my-pc.example.net", 6000, 6001);
    CHECK(room::serverArguments(s, joined, true) == (QStringList{"-url", "my-pc.example.net:6000", "-earelay", "6001"}));
    room::Session hosting{room::Session::Hosting, made("203.0.113.7", 6000), "room-typedbyhand"};
    CHECK(room::serverArguments(s, hosting, true) == (QStringList{"-url", "127.0.0.1:6000"}));   // the host's own games: here
    CHECK(room::serverKey(s, hosting, true) == "room-typedbyhand");
    CHECK(room::gameUrl(hosting) == "127.0.0.1:6000" && room::gameUrl(none).isEmpty());
    // ... and out of the room: Settings' again, which no room changed
    CHECK(room::serverArguments(s, room::Session{}, true) == saved);
    s.sync();
    CHECK(f.open(QIODevice::ReadOnly));
    CHECK(f.readAll() == before);
    f.close();
    CHECK(s.value("eamuse/url").toString() == "saved.example:8080" && s.value("eamuse/key").toString() == "saved-key-abcdefgh");
    // nothing saved: no -url, no key (the server inside HIRAKU), as before rooms
    QSettings empty(top + "/empty.ini", QSettings::IniFormat);
    CHECK(room::serverArguments(empty, none, true).isEmpty() && room::serverKey(empty, none, true).isEmpty());
    // a key without a server isn't given (as the launcher did before)
    empty.setValue("eamuse/key", "saved-key-abcdefgh");
    CHECK(room::serverKey(empty, none, true).isEmpty());
    // the key file: written, private, read by the server's way (the first line not a comment)
    const QString keyFile = top + "/config/room/key.txt";
    CHECK(room::writeKeyFile(keyFile, "room-abcdefghjkmnp"));
    QFile k(keyFile);
    CHECK(k.open(QIODevice::ReadOnly) && QString::fromLatin1(k.readAll()).split('\n').filter(QRegularExpression("^[^#]")).value(0) == "room-abcdefghjkmnp");
#ifndef Q_OS_WIN
    CHECK(k.permissions() == (QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadUser | QFileDevice::WriteUser));
#endif
}

static void declarations(const QString &games) {
    QStringList relay;
    QDirIterator it(games, {"game.toml"}, QDir::Files, QDirIterator::Subdirectories);
    static const QRegularExpression decl(R"(^net_battle\s*=\s*"relay")", QRegularExpression::MultilineOption);
    while (it.hasNext()) {
        const QString path = it.next();
        QFile f(path);
        if (f.open(QIODevice::ReadOnly) && decl.match(QString::fromUtf8(f.readAll())).hasMatch()) relay << QFileInfo(path).dir().dirName();
    }
    relay.sort();
    fprintf(stderr, "      net_battle = \"relay\": %s\n", qPrintable(relay.join(' ')));
    CHECK(relay == (QStringList{"popn12", "popn13", "popn14", "popn15", "popn16", "popn17", "popn18"}));
    // ... and the in-shop battle through a room's shop LAN: pop'n 15's, seen in play
    QStringList shop;
    QDirIterator again(games, {"game.toml"}, QDir::Files, QDirIterator::Subdirectories);
    static const QRegularExpression shopDecl(R"(^shop_battle\s*=\s*"relay")", QRegularExpression::MultilineOption);
    while (again.hasNext()) {
        const QString path = again.next();
        QFile f(path);
        if (f.open(QIODevice::ReadOnly) && shopDecl.match(QString::fromUtf8(f.readAll())).hasMatch()) shop << QFileInfo(path).dir().dirName();
    }
    CHECK(shop == QStringList{"popn15"});
}

static bool waitFor(const std::function<bool()> &done, int ms) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    return done();
}

static void server(const QString &program, const QString &top, quint16 port) {
    const room::HostPlan plan{program, top + "/saves/eamuse", top + "/config/room/key.txt", port, (quint16)(port + 1)};
    QDir().mkpath(plan.data);
    const Address shown = made("192.168.1.20", port, port + 1);
    Room &r = Room::instance();
    int changes = 0;
    QObject::connect(&r, &Room::changed, [&] { changes++; });
    bool done = false;
    QString why = "(none)";
    r.host(plan, shown, [&](const QString &w) { done = true, why = w; });
    CHECK(waitFor([&] { return done; }, 15000));
    if (!why.isEmpty()) fprintf(stderr, "      not hosted: %s\n", qPrintable(why));
    CHECK(why.isEmpty());
    CHECK(r.session().mode == room::Session::Hosting && r.session().where == shown && r.session().key == room::keyOf(shown.secret));
    CHECK(r.serverPid() > 0);
    CHECK(waitFor([&] { return r.cabinets() == 0 && r.waiting() == 0; }, 3000));
    // Join's check: both ports answer
    QString reached = "(none)";
    new RoomReach(made("127.0.0.1", port, port + 1), 5, [&](const QString &w) { reached = w; });
    CHECK(waitFor([&] { return reached != "(none)"; }, 8000) && reached.isEmpty());
    // a connection without the key: refused, and said
    {
        QTcpSocket t;
        t.connectToHost("127.0.0.1", port + 1);
        CHECK(t.waitForConnected(3000));
        t.write(QByteArray(64, 'x'));
        t.waitForBytesWritten(1000);
        waitFor([&] { return !r.notice().isEmpty(); }, 4000);
    }
    fprintf(stderr, "      notice: %s\n", qPrintable(r.notice()));
    CHECK(r.notice().contains("without the key"));
    // a second room on the same ports: the port is taken, said, no room
    Room::instance().leave();
    CHECK(r.session().mode == room::Session::None && r.serverPid() == 0);
    QTcpServer taken;
    CHECK(taken.listen(QHostAddress::Any, port + 2));
    done = false;
    const room::HostPlan clash{program, plan.data, plan.keyFile, port, (quint16)(port + 2)};
    r.host(clash, made("192.168.1.20", port, port + 2), [&](const QString &w) { done = true, why = w; });
    CHECK(waitFor([&] { return done; }, 15000));
    fprintf(stderr, "      taken: %s\n", qPrintable(why));
    CHECK(!why.isEmpty() && why.contains(QString::number(port + 2)) && r.session().mode == room::Session::None && r.serverPid() == 0);
    // ... the games' port taken (the relay's free, port + 1): said as soon as the server ends, its
    // stdin still open, not at the 15 s timeout
    done = false, why = "(none)";
    const room::HostPlan clashGames{program, plan.data, plan.keyFile, (quint16)(port + 2), (quint16)(port + 1)};
    QElapsedTimer answered;
    answered.start();
    r.host(clashGames, made("192.168.1.20", port + 2, port + 1), [&](const QString &w) { done = true, why = w; });
    CHECK(waitFor([&] { return done; }, 15000));
    const qint64 ms = answered.elapsed();
    fprintf(stderr, "      taken: %s (%lld ms)\n", qPrintable(why), (long long)ms);
    CHECK(ms < 5000);
    CHECK(why.contains("couldn't listen on TCP port " + QString::number(port + 2)));
    CHECK(!why.isEmpty() && why.contains(QString::number(port + 2)) && r.session().mode == room::Session::None && r.serverPid() == 0);
    // Join's check of a room that isn't there
    reached = "(none)";
    new RoomReach(made("127.0.0.1", port + 3, port + 1), 5, [&](const QString &w) { reached = w; });
    CHECK(waitFor([&] { return reached != "(none)"; }, 8000) && reached.contains(QString::number(port + 3)));
    // a room whose server stops by itself (killed here): out of the room, and said
    done = false, why = "(none)";
    r.host(plan, shown, [&](const QString &w) { done = true, why = w; });
    const bool again = waitFor([&] { return done; }, 15000);
    if (!why.isEmpty()) fprintf(stderr, "      not hosted again: %s\n", qPrintable(why));
    CHECK(again && why.isEmpty() && r.in());
#ifndef Q_OS_WIN
    if (const qint64 pid = r.serverPid(); pid > 0) kill((pid_t)pid, SIGKILL);
    CHECK(waitFor([&] { return !r.in(); }, 5000));
    fprintf(stderr, "      lost: %s\n", qPrintable(r.notice()));
    CHECK(r.lost() && !r.notice().isEmpty() && r.serverPid() == 0);
#else
    r.leave();
#endif
    // joined: a session, no program
    r.join(made("192.0.2.10"), "room-abcdefghjkmnp");
    CHECK(!r.lost());
    CHECK(r.session().mode == room::Session::Joined && r.serverPid() == 0);
    r.leave();
    CHECK(!r.in() && changes >= 4);
}

// four TCP ports in a row nothing listens on (the games', the relay's, one held here for the clashes,
// one left unanswered), as hiraku-eamuse takes them (IPv4, every address). below 32768: outside the
// ports Linux (32768-60999) and Windows (49152-65535) give outgoing connections, so no connection of
// another program's can hold one; from the process id, so two runs side by side start apart; four
// taken or refused: the next four. 0 if none are
static quint16 freePorts() {
    constexpr int kFirst = 20000, kSets = 2000;   // (20000-27999)
    const int start = (int)(QCoreApplication::applicationPid() % kSets);
    for (int i = 0; i < kSets; i++) {
        const int base = kFirst + (start + i) % kSets * 4;
        bool all = true;
        for (int k = 0; k < 4 && all; k++) {
            QTcpServer probe;
            all = probe.listen(QHostAddress::AnyIPv4, (quint16)(base + k));
        }
        if (all) return (quint16)base;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    QCoreApplication app(argc, argv);
    const QString program = QString::fromLocal8Bit(argv[1]), games = QString::fromLocal8Bit(argv[2]), top = QString::fromLocal8Bit(argv[3]);
    const quint16 port = argc > 4 ? (quint16)atoi(argv[4]) : freePorts();
    if (port == 0) {
        fprintf(stderr, "FAIL no four free TCP ports\n");
        return 1;
    }
    fprintf(stderr, "      ports %d to %d\n", port, port + 3);
    QDir(top).removeRecursively();
    QDir().mkpath(top);
    codes();
    arguments(top);
    declarations(games);
    server(program, top, port);
    fprintf(stderr, g_failed ? "%d FAILED\n" : "all ok\n", g_failed);
    return g_failed ? 1 : 0;
}
