// SPDX-License-Identifier: GPL-3.0-or-later
// The supported games (games/*/game.toml) and how far each is from playable.
#pragma once

#include <QColor>
#include <QCoreApplication>
#include <QIcon>
#include <QList>
#include <QString>

struct Game {
    Q_DECLARE_TR_FUNCTIONS(Game)   // its texts' context in the catalogues (launcher/language.h)
public:
    QString id, title, family, mame;
    QString latin;                       // title_latin: the title spelt in ASCII, where it isn't (the game menu's font)
    QString core;                        // firebeat (default), djmain, sys573
    QString year, maker;                 // from the manifest's first comment line
    double titleSeconds = 0;             // title_seconds: the machine's seconds to its title screen (the game menu's picture)
    QString firstBoot;                   // what a new cabinet needs in test mode
    bool installCassette = false;        // System 573: first boots with an install cassette (ddr3mj)
    bool memoryCards = false;            // System 573: the memory card reader ([board] memory_card_reader)
    double installSeconds = 0;           // fast start-up on a start that installs (game.toml install_seconds)
    bool hidden = false;                 // the AVS2 PC games ([pc] loader = "pc64", "pc32"): listed once unlocked
    QString loader;                      // [pc] loader: "pc64", "pc32", or none
    bool python2 = false;                // Konami Python 2 ([python] board = "python2"): added from its .py2
    // net_battle: how its battles between cabinets meet, "relay" for NET TAISEN through hiraku-eamuse's
    // lobby and relay (pop'n music 12-18): such a game uses a NET TAISEN room's server (launcher/room.h)
    QString netBattle;
    // shop_battle: "relay" when its in-shop battles (the cabinets of one shop finding each other by
    // their LAN's broadcasts) work between a room's cabinets too (hiraku-eamuse --shop-lan)
    QString shopBattle;
    // Unavailable: a package (no source beside it) without a binary for the game: Firebeat and
    // Konami Python games in a release (PLAN.md section 28)
    enum Status { Ready, NotBuilt, NotInstalled, Unavailable } status = NotInstalled;
    QString exe;                         // hiraku-<id>: in binDir, or build/cmake; else the core's
    bool coreBinary = false;             // exe is the core's own (hiraku-sys573, ...): it takes --game <id>
    QString statusText() const;
    QString howTo() const;               // what to do to make it Ready
};

QList<Game> scanGames();
QIcon familyIcon(const QString &family);
QColor familyColour(const QString &family);   // its badge's colour (the cards' stand-in pictures)

// Where a game sits in the launcher's list: its series (pop'n music), then the system it runs on
// (DJ Main, Firebeat, Konami Python...); the orders are the series' and the systems' own, by date
struct Shelf {
    QString series, system;
    int seriesOrder = 0, systemOrder = 0;
};
Shelf shelf(const Game &g);
