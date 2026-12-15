// SPDX-License-Identifier: GPL-3.0-or-later
// NET TAISEN rooms (docs/EAMUSE.md, "Rooms"): two or three players on different PCs battle without a
// command line. One launcher hosts: it runs hiraku-eamuse as its child (the games' calls, NET
// TAISEN's lobby and relay) over the data folder of the server inside HIRAKU (<saves>/eamuse), with
// a key made from the room's code (roomcode.h), so only those given the code get in. The others
// join with that code. While in a room, the games whose NET TAISEN goes through that server
// (game.toml's net_battle = "relay") use it: the host's own at 127.0.0.1, a friend's at the room's
// address; every other game keeps its server (Settings', or its own: serverFor below).
//
// A room is the launcher's state for this run only, on top of Settings: hosting or joining never
// changes the saved server (eamuse/url, eamuse/key...), and a launcher started again is in no room
// (the host's server ended with the launcher that ran it, and a room left on would send the games to
// a server that may be gone). What is kept is for next time's dialog: the host's chosen address and
// ports and the room's secret (so a code given to friends stays good), the last code pasted.
//
// The data folder: hiraku-eamuse shares it with the games' own servers and hiraku-server local (the
// e-AMUSEMENT pages), as they already share it: each call holds the folder (FolderStore::hold, a
// lock every process takes) and every file is written whole (runtime/eamuse/store.cpp), so the
// host's cards, players and scores are the usual ones, in the room or not. The friends' players are
// kept there too (the host's PC), not on their own PCs.
//
// The pure parts (the arguments, the session's rule) are Qt Core and Network only:
// tests/launcher/test_room.cpp. Room (the child, the session) is the launcher's.
#pragma once

#include <QObject>
#include <QProcess>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>

#include "roomcode.h"

namespace room {

// What this launcher is in now
struct Session {
    enum Mode { None, Hosting, Joined } mode = None;
    Address where;   // the room as friends reach it (hosting: the address put in the code)
    QString key;     // its server's key: keyOf(where.secret), or as typed by hand on joining
};

// Where this PC's games call the room's server: the host's own at 127.0.0.1, a friend's at the
// room's address ("" in no room)
QString gameUrl(const Session &);
// A game's e-AMUSEMENT server arguments (the Python and PC cores): in a room, for a game that battles
// there, the room's (-url, and -earelay when its relay isn't on 5740; no -smartea: a room that can't
// be reached is said, not hidden behind the server inside HIRAKU); else Settings' (eamuse/url,
// eamuse/smartea), as before. Only reads the settings
QStringList serverArguments(const QSettings &s, const Session &, bool battles);
// ... and the server's key the game is given (HK_EA_KEY: never on its command line): the room's, or
// Settings' when it names a server ("": none)
QString serverKey(const QSettings &s, const Session &, bool battles);
// Whether a game's NET TAISEN goes through hiraku-eamuse's relay: its game.toml net_battle
bool battles(const QString &netBattle);

// One game's own e-AMUSEMENT server (Game > e-AMUSEMENT server…, docs/EAMUSE.md "One game on another
// server"): a game can keep Settings' server (nothing stored), use the server inside HIRAKU even when
// Settings names another, or go to another server, with that server's PCBID and key. Stored in the
// launcher's settings as gameServer/<id>/use ("inside" or "other"), /url, /pcbid, /key, /smartea;
// "As in Settings" removes the group.
struct GameServer {
    enum Use { AsSettings, Inside, Other } use = AsSettings;
    QString url;            // Other: host:port[/path] or http://host:port[/path], as Settings' field takes it
    QString pcbid;          // Other: the cabinet's PCBID for that server ("": none given, the game's own)
    QString key;            // Other: that hiraku-eamuse's key ("": none)
    bool smartea = false;   // Other: the server inside HIRAKU when that one doesn't answer
    bool operator==(const GameServer &) const = default;
};
GameServer gameServer(const QSettings &s, const QString &id);
void setGameServer(QSettings &s, const QString &id, const GameServer &);

// The e-AMUSEMENT server a game's run is given: the one place that decides it (the Python and PC
// cores' arguments, the System 573 network unit's, HK_EA_KEY). Which wins:
//   1. a NET TAISEN room, for a game that battles there, while the launcher is in one (a room is
//      asked for now, and only lasts this run: it beats a game's standing choice);
//   2. the game's own choice (Game > e-AMUSEMENT server…): the server inside HIRAKU, or another one;
//   3. Settings > e-AMUSEMENT (eamuse/url: "" the server inside HIRAKU).
// A PCBID and a key go with the server they were set for: Settings' never go to a game's other
// server (a network would learn another network's cabinet), and a game's never to Settings' server.
// (In a room, Settings' PCBID, as before: the room's server takes any.)
struct Server {
    enum From { Settings, Game, Room } from = Settings;
    QString url;           // "" = the server inside HIRAKU
    QString pcbid;         // -p ("": none)
    QString key;           // HK_EA_KEY ("": none)
    bool smartea = false;  // -smartea (with url only)
    quint16 relayPort = kRelayPort;   // -earelay when not 5740 (a room's)
    // the Python and PC cores' server options (-url, -smartea, -earelay; -p is pcbid, apart)
    QStringList arguments() const;
};
Server serverFor(const QSettings &s, const QString &id, const Session &, bool battles);

// The room's server
struct HostPlan {
    QString program;    // hiraku-eamuse
    QString data;       // the server inside HIRAKU's folder (cfg::eamuseDir)
    QString keyFile;    // the room's key, written by the launcher (never in the data folder)
    quint16 port = kPort, relayPort = kRelayPort;
};
QStringList hostArguments(const HostPlan &);
// The room's key into its file, readable by this user only; false if it couldn't be written
bool writeKeyFile(const QString &file, const QString &key);
// This PC's addresses another PC on its network could reach it at (IPv4, up, not loopback), most
// likely first (a private network's: 192.168, 10, 172.16-31)
QStringList lanAddresses();

// A line hiraku-eamuse --parent printed: the relay's count ("relay: 2 cabinets, 1 waiting in a
// lobby"); false if it isn't one
bool countIn(const QString &line, int *cabinets, int *waiting);

}  // namespace room

// The launcher's room: the session, and the server when hosting (one for the launcher)
class Room : public QObject {
    Q_OBJECT
public:
    static Room &instance();
    ~Room() override;

    const room::Session &session() const { return m_session; }
    bool in() const { return m_session.mode != room::Session::None; }
    // Hosting: starts the server; done("") once it listens (the games' port and the relay's), or why
    // not, in a sentence (the room then isn't open)
    void host(const room::HostPlan &, const room::Address &shown, std::function<void(const QString &why)> done);
    // Joined: from now on the games that battle use that room, behind `key` (its code's, or typed)
    void join(const room::Address &, const QString &key);
    // Out of the room: the server ended (hosting), or the saved setting back (joined)
    void leave();
    // The relay's cabinets and those waiting in a lobby, as the server last said (hosting); -1: not said yet
    int cabinets() const { return m_cabinets; }
    int waiting() const { return m_waiting; }
    // the last thing to tell the host: the server's last refusal ("a connection from ... (the relay)
    // without the key", as it said it), or that the room's server stopped
    QString notice() const { return m_notice; }
    // whether the last room ended by itself (its server stopped), not left: notice() says why
    bool lost() const { return m_lost; }
    qint64 serverPid() const { return m_proc.state() == QProcess::NotRunning ? 0 : m_proc.processId(); }

signals:
    void changed();   // the session, the count, or the server gone

private:
    Room();
    void said();
    void fail(const QString &why);
    void stopServer();

    room::Session m_session;
    QProcess m_proc;
    QByteArray m_out;
    QString m_err;
    QTimer m_timeout, m_relayWait;
    std::function<void(const QString &)> m_done;
    room::Session m_pending;
    bool m_stopping = false, m_sawServer = false, m_lost = false;
    int m_cabinets = -1, m_waiting = -1;
    QString m_notice;
};

// Join's check that the room answers: a TCP connection to the games' port and to the relay's, each
// within `seconds`, on Qt's own event loop (the name looked up on its lookup thread): the window
// stays live. done once, "" or why not
class RoomReach : public QObject {
    Q_OBJECT
public:
    RoomReach(const room::Address &, int seconds, std::function<void(const QString &why)> done, QObject *parent = nullptr);

private:
    void next();
    room::Address m_where;
    int m_seconds;
    int m_step = 0;
    std::function<void(const QString &)> m_done;
};
