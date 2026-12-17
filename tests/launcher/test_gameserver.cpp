// SPDX-License-Identifier: GPL-3.0-or-later
// One game's own e-AMUSEMENT server, the launcher's side (launcher/room.h: GameServer, serverFor):
//   - what is stored, and "As in Settings" leaving nothing
//   - which server a game gets: a NET TAISEN room (for a game that battles there) over the game's
//     own over Settings'; every other game keeps Settings'
//   - the PCBID and the key go with the server they were set for (Settings' never to a game's other
//     server, a game's never to Settings')
//   - the arguments (-url, -smartea, -earelay) and the old serverArguments / serverKey the same
//   Made-up servers only (documentation addresses).
//
//   test_gameserver SCRATCH-DIR     exit 0 when all hold
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSettings>

#include <cstdio>

#include "room.h"

static int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) g_failed++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
        else fprintf(stderr, "ok    %s\n", #x); \
    } while (0)

using room::GameServer;
using room::Server;
using room::Session;

static const QString kSettingsPcbid = "0123456789ABCDEF0123", kGamePcbid = "FEDCBA98765432100000";

static Session aRoom() {
    Session r;
    r.mode = Session::Joined;
    r.where = room::Address{"192.0.2.30", room::kPort, 5800, QByteArray::fromHex("0011223344556677")};
    r.key = "room-key";
    return r;
}

static void checks(const QString &dir) {
    QDir().mkpath(dir);
    const QString file = dir + "/launcher.ini";
    QFile::remove(file);
    QSettings s(file, QSettings::IniFormat);
    const Session none;

    // nothing set anywhere: the server inside HIRAKU, no options
    {
        const Server v = room::serverFor(s, "popn15", none, false);
        CHECK(v.from == Server::Settings && v.url.isEmpty() && v.pcbid.isEmpty() && v.key.isEmpty());
        CHECK(v.arguments().isEmpty());
        CHECK(room::gameServer(s, "popn15").use == GameServer::AsSettings);
    }

    // Settings names a server, with a PCBID, a key and -smartea
    s.setValue("eamuse/url", " my-server.example.net:8083 ");
    s.setValue("eamuse/pcbid", kSettingsPcbid);
    s.setValue("eamuse/key", "settings-key");
    s.setValue("eamuse/smartea", true);
    {
        const Server v = room::serverFor(s, "popn15", none, false);
        CHECK(v.from == Server::Settings && v.url == "my-server.example.net:8083");
        CHECK(v.arguments() == QStringList({"-url", "my-server.example.net:8083", "-smartea"}));
        CHECK(v.pcbid == kSettingsPcbid && v.key == "settings-key");
        // the old functions: the same
        CHECK(room::serverArguments(s, none, false) == v.arguments());
        CHECK(room::serverKey(s, none, false) == "settings-key");
    }

    // one game on another server: its own address, PCBID, key; no -smartea unless asked
    GameServer own;
    own.use = GameServer::Other;
    own.url = " http://192.0.2.10:8083/core ";
    own.pcbid = kGamePcbid;
    own.key = "game-key";
    room::setGameServer(s, "iidx64", own);
    s.sync();
    {
        const GameServer back = room::gameServer(s, "iidx64");
        CHECK(back.use == GameServer::Other && back.url == "http://192.0.2.10:8083/core" && back.pcbid == kGamePcbid && back.key == "game-key" &&
              !back.smartea);
        const Server v = room::serverFor(s, "iidx64", none, false);
        CHECK(v.from == Server::Game);
        CHECK(v.arguments() == QStringList({"-url", "http://192.0.2.10:8083/core"}));
        CHECK(v.pcbid == kGamePcbid && v.key == "game-key");
        // ... and every other game keeps Settings'
        const Server other = room::serverFor(s, "popn15", none, false);
        CHECK(other.from == Server::Settings && other.url == "my-server.example.net:8083" && other.pcbid == kSettingsPcbid && other.key == "settings-key");
    }
    // without a PCBID or key of its own: none given (never Settings')
    own.pcbid.clear();
    own.key.clear();
    own.smartea = true;
    room::setGameServer(s, "iidx64", own);
    {
        const Server v = room::serverFor(s, "iidx64", none, false);
        CHECK(v.pcbid.isEmpty() && v.key.isEmpty());
        CHECK(v.arguments() == QStringList({"-url", "http://192.0.2.10:8083/core", "-smartea"}));
        CHECK(!s.contains("gameServer/iidx64/pcbid") && !s.contains("gameServer/iidx64/key"));   // (nothing empty stored)
    }

    // one game on the server inside HIRAKU while Settings names another: no -url, no PCBID or key
    room::setGameServer(s, "popn16", {GameServer::Inside, {}, {}, {}, false});
    {
        const Server v = room::serverFor(s, "popn16", none, false);
        CHECK(v.from == Server::Game && v.url.isEmpty() && v.arguments().isEmpty() && v.pcbid.isEmpty() && v.key.isEmpty());
        CHECK(s.value("gameServer/popn16/use").toString() == "inside" && !s.contains("gameServer/popn16/url"));
    }
    // ... and with Settings' server the inside one too, Settings' PCBID goes along (as before)
    s.remove("eamuse/url");
    {
        const Server v = room::serverFor(s, "popn16", none, false);
        CHECK(v.url.isEmpty() && v.pcbid == kSettingsPcbid && v.key.isEmpty());
        // Settings' key without a server: given to none (as before)
        CHECK(room::serverFor(s, "popn15", none, false).key.isEmpty());
    }
    s.setValue("eamuse/url", "my-server.example.net:8083");

    // a NET TAISEN room wins for a game that battles there, its own server or not
    const Session r = aRoom();
    {
        const Server v = room::serverFor(s, "iidx64", r, true);
        CHECK(v.from == Server::Room && v.url == "192.0.2.30:5739" && v.key == "room-key");
        CHECK(v.arguments() == QStringList({"-url", "192.0.2.30:5739", "-earelay", "5800"}));   // (no -smartea in a room)
        CHECK(room::serverFor(s, "popn16", r, true).from == Server::Room);
        // ... not for a game that doesn't: its own, or Settings'
        CHECK(room::serverFor(s, "iidx64", r, false).from == Server::Game);
        CHECK(room::serverFor(s, "iidx64", r, false).url == "http://192.0.2.10:8083/core");
        CHECK(room::serverFor(s, "popn15", r, false).url == "my-server.example.net:8083");
        CHECK(room::serverArguments(s, r, true) == room::serverFor(s, "popn15", r, true).arguments());
        CHECK(room::serverKey(s, r, true) == "room-key");
    }

    // "Another server" without an address: as in Settings (nothing stored)
    room::setGameServer(s, "popn17", {GameServer::Other, "   ", kGamePcbid, "k", true});
    CHECK(!s.contains("gameServer/popn17/use") && room::gameServer(s, "popn17").use == GameServer::AsSettings);
    // a hand-written group whose "other" has no url: as in Settings
    s.setValue("gameServer/popn18/use", "other");
    CHECK(room::gameServer(s, "popn18").use == GameServer::AsSettings);

    // back to "As in Settings": the game's group gone, the others' kept
    room::setGameServer(s, "iidx64", GameServer{});
    s.sync();
    CHECK(s.childGroups().contains("gameServer"));
    {
        QStringList left;
        for (const QString &k : s.allKeys())
            if (k.startsWith("gameServer/iidx64")) left << k;
        CHECK(left.isEmpty());
        CHECK(room::serverFor(s, "iidx64", none, false).from == Server::Settings);
        CHECK(s.value("gameServer/popn16/use").toString() == "inside");
    }
    // an empty id (the old functions'): never a game's
    CHECK(room::gameServer(s, "").use == GameServer::AsSettings);
    s.sync();
    CHECK(s.status() == QSettings::NoError);
}

int main(int argc, char **argv) {
    {
        QCoreApplication app(argc, argv);
        checks(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QDir::tempPath() + "/hk-test-gameserver");
    }
    // (the settings and the application gone before the last line: a run that stops after it is held
    // up outside the test, in the process's end or, under Wine, by one of Wine's own processes started
    // during the run, which keeps its output open and ctest waits for that)
    fprintf(stderr, g_failed ? "%d failed\n" : "all hold\n", g_failed);
    return g_failed ? 1 : 0;
}
