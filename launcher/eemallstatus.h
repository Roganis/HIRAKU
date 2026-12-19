// SPDX-License-Identifier: GPL-3.0-or-later
// The ee'MALL station's state as the launcher reads it (Qt Core only: tests/launcher/test_eemall.cpp):
// hiraku-eamuse --eemall-status's JSON (docs/EAMUSE3.md, "The station's status"), --settings eemall's
// lines, and card 0 as the station will take it (shell/popn9card.h, the station's own rule).
// launcher/eemall.h shows them.
#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <string>

namespace eemall {

// The games the station has to do with: the station, and pop'n music 9 to 14
bool concerns(const QString &game);

// hiraku-eamuse --eemall-status, read. ok false: no answer (the program missing or failing: the
// launcher then shows nothing of it)
struct Status {
    bool ok = false;
    bool stationMode = false;     // songs locked until bought, points from credits
    QString stationModeWhy;       // setting, off_by_setting, station_booted, shop, none
    bool songsOpen = false;       // the setting songs_open: all 87 open
    bool shopMade = false;
    int shopSongs = -1;           // -1: not said
    QStringList shopGames;        // the games its songs come from (popn12, popn13)
    int price = -1;
    QString madeAt, whyNone, detail;   // why_none: no_station, no_popn12_13, no_songs_read, failed, not_made
    QMap<QString, int> settings;  // station, songs_open, credit_points, song_price, restaurant_gift, restaurant_specials
    // the card asked for (card 0's number)
    bool hasCard = false;         // a card was asked and answered for
    bool known = false, konamiId = false, visited = false;
    int points = 0, pointsWaiting = 0, tickets = 0;
    QString lastVisit, keptUntil;
    int songs10 = 0, songs12 = 0, songs13 = 0;   // what pop'n 10, 12 and 13 are given now for the card
    int owned = 0;                // songs the card holds from the station
    int boughtD11 = 0;            // ... of pop'n 11's numbering, which pop'n 12 and 13 read
    int setting(const QString &name, int otherwise) const { return settings.value(name, otherwise); }
};
Status parse(const QByteArray &json);

// The shop at another price than the setting's (song_price): a call to make it again
// (tools/eemall_catalogue.py --if-stale, which has the last word: a shop made by hand before --price
// became the setting is left as it is, and a run that failed isn't run again for the same price).
// "": none (no answer, no shop, the same price); else what was seen, as a key: the launcher runs the
// tool once for a key, never again for the same one (no run after run when the tool can't make it)
QString shopPriceCall(const Status &);

// hiraku-eamuse's arguments for it: the e-AMUSEMENT data folder, HIRAKU's folder, card ("": none)
QStringList statusArguments(const QString &data, const QString &root, const QString &card);

// Card 0 as the station will take it
enum class Card {
    NoNumber,      // none set (Settings > e-AMUSEMENT): the station is given a card never played
    NotANumber,    // not 16 letters and digits: the same
    NeverPlayed,   // pop'n music 9 has never played it (or never had it): turned away
    Ready,         // pop'n 9 has played it: the station takes it
};
// number: Settings' card 0; saves: the saves' folder the station reads pop'n 9's cards from (shell/userdir.h)
Card card(const QString &number, const std::string &saves);
// ... a number fit to ask the status for ("": none)
QString cardNumber(const QString &number);

// One of --settings eemall's lines (tab-separated: game, name, value, default, range, what it does, label)
struct Setting {
    QString name, now, byDefault, help, label;
    bool number = true;
    long min = 0, max = 0;
    QString value() const { return now.isEmpty() ? byDefault : now; }   // (empty: the default)
};
QList<Setting> parseSettings(const QByteArray &out, const QString &game = "eemall");

}  // namespace eemall
