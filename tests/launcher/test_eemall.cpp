// SPDX-License-Identifier: GPL-3.0-or-later
// The ee'MALL station as the launcher reads it (launcher/eemallstatus.h): hiraku-eamuse
// --eemall-status's JSON (every field, a card not asked, an answer that isn't one), --settings' lines
// (with and without the label column), and card 0 as the station takes it, by the station's own rule
// (runtime/shell/popn9card.h, shared with runtime/pc/core.cpp): no number, not a number, a card pop'n
// music 9 never had, one it has never played, one it played; the newest of the clean game's and a mod
// set's files. Made-up data only.
//   test_eemall DIR   (DIR: a scratch folder, made and emptied)
#include <QCoreApplication>
#include <QDir>
#include <QFile>

#include <chrono>
#include <cstdio>
#include <filesystem>

#include "eemallstatus.h"
#include "shell/popn9card.h"

static int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) g_failed++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
    } while (0)

// a pop'n 9 card file: played (first byte 0x68) or never played (0x28), or cut short
static void card(const QString &path, uint8_t first, int size = 128) {
    QDir().mkpath(QFileInfo(path).path());
    QByteArray b(size, '\0');
    if (size) b[0] = (char)first, b[1] = 0x23, b[2] = 0x41, b[3] = 0x01;
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(b);
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QString dir = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QDir::tempPath() + "/test_eemall";
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);

    // ---- the status
    const QByteArray full = R"({
  "station_mode": true, "station_mode_why": "station_booted", "station_booted": true, "songs_open": false,
  "installed": {"eemall": true, "popn12": true, "popn13": false},
  "shop": {"made": true, "served": true, "songs": 3, "games": ["popn12", "popn13"], "price": 300,
           "made_at": "2026-11-30T16:00:17Z", "summary": "shop.txt", "why_none": null, "detail": null},
  "settings": {"station": -1, "songs_open": 0, "credit_points": 100, "song_price": 300, "restaurant_gift": 1, "restaurant_specials": 3},
  "card": {"valid": true, "known": true, "konami_id": true, "visited": true, "points": 700, "points_waiting": 200,
           "tickets": 3, "last_visit": "2026-11-28", "kept_until": "2027-01-27", "bought": {"D11": 2, "C20": 0},
           "owner_list": 0, "songs": {"popn10": 0, "popn12": 2, "popn13": 1},
           "owned": [{"family": "D11", "item": 1, "station": 11001, "title": "MADE UP SONG ONE"},
                     {"family": "D11", "item": 5, "station": 11005, "title": null}]}
})";
    eemall::Status s = eemall::parse(full);
    CHECK(s.ok && s.stationMode && s.stationModeWhy == "station_booted" && !s.songsOpen);
    CHECK(s.shopMade && s.shopSongs == 3 && s.shopGames == QStringList({"popn12", "popn13"}) && s.price == 300 && s.whyNone.isEmpty());
    CHECK(s.setting("credit_points", 0) == 100 && s.setting("restaurant_specials", 0) == 3 && s.setting("nothing", 7) == 7);
    CHECK(s.hasCard && s.known && s.konamiId && s.visited && s.points == 700 && s.pointsWaiting == 200 && s.tickets == 3);
    CHECK(s.keptUntil == "2027-01-27" && s.songs12 == 2 && s.songs13 == 1 && s.owned == 2 && s.boughtD11 == 2);

    const QByteArray none = R"({"station_mode": false, "station_mode_why": "none", "songs_open": true, "installed": null,
  "shop": {"made": false, "served": false, "songs": null, "games": [], "price": null, "made_at": null,
           "why_none": "no_popn12_13", "detail": null},
  "settings": {"station": -1}})";
    s = eemall::parse(none);
    CHECK(s.ok && !s.stationMode && s.songsOpen && !s.shopMade && s.shopSongs == -1 && s.price == -1 && s.whyNone == "no_popn12_13");
    CHECK(!s.hasCard && s.points == 0);
    // a card the command took as no card (valid false): not one
    s = eemall::parse(R"({"station_mode": false, "shop": {"made": false}, "card": {"valid": false}})");
    CHECK(s.ok && !s.hasCard);
    // not an answer: nothing shown
    CHECK(!eemall::parse("").ok && !eemall::parse("hiraku-eamuse: no").ok && !eemall::parse("[1]").ok && !eemall::parse("{}").ok);

    // ---- the shop at another price than the setting's: a call to make it again, once for each
    s = eemall::parse(full);
    CHECK(eemall::shopPriceCall(s).isEmpty());   // the same price
    s.settings["song_price"] = 25;   // (changed in the web pages, or by hiraku-eamuse --set)
    const QString call = eemall::shopPriceCall(s);
    CHECK(!call.isEmpty());
    CHECK(eemall::shopPriceCall(s) == call);   // the same status again: the same call (not run again)
    s.settings["song_price"] = 40;
    CHECK(!eemall::shopPriceCall(s).isEmpty() && eemall::shopPriceCall(s) != call);   // another price: a new call
    s.settings["song_price"] = 25;
    s.madeAt = "2026-12-01T10:00:00Z";
    CHECK(eemall::shopPriceCall(s) != call);   // the shop made again since, still not at it: a new call
    s.price = 25;
    CHECK(eemall::shopPriceCall(s).isEmpty());   // made at it
    s.settings.remove("song_price");
    CHECK(eemall::shopPriceCall(s).isEmpty());   // an older hiraku-eamuse, no setting said: nothing
    CHECK(eemall::shopPriceCall(eemall::parse(none)).isEmpty());   // no shop: the tool's own rules (--if-stale as the launcher starts)
    s = eemall::parse(full);
    s.settings["song_price"] = 25;
    s.price = -1;   // (a shop whose price isn't said)
    CHECK(eemall::shopPriceCall(s).isEmpty());
    CHECK(eemall::shopPriceCall(eemall::Status{}).isEmpty());   // no answer

    CHECK(eemall::statusArguments("D", "R", "") == QStringList({"--data", "D", "--eemall-status", "--root", "R"}));
    CHECK(eemall::statusArguments("D", "", "E004000000000001") == QStringList({"--data", "D", "--eemall-status", "E004000000000001"}));

    // ---- --settings eemall
    const QByteArray lines = "server\tmessage\t\t\ttext\tOne line\tTitle message\n"
                             "eemall\tstation\t-1\t-1\t-1..1\t1: on\tSongs locked until bought\n"
                             "eemall\tsong_price\t250\t300\t1..99999\tA song's price in points\tA song's price\r\n"
                             "eemall\tcredit_points\t\t100\t0..1000\tPoints a credit earns\n"   // (an older hiraku-eamuse: no label)
                             "eemall\tbroken\t1\t1\tx\thelp\tlabel\n";
    const QList<eemall::Setting> set = eemall::parseSettings(lines);
    CHECK(set.size() == 3);
    if (set.size() == 3) {
        CHECK(set[0].name == "station" && set[0].min == -1 && set[0].max == 1 && set[0].value() == "-1" && set[0].label == "Songs locked until bought");
        CHECK(set[1].name == "song_price" && set[1].value() == "250" && set[1].byDefault == "300" && set[1].label == "A song's price");
        CHECK(set[2].name == "credit_points" && set[2].now.isEmpty() && set[2].value() == "100" && set[2].label == "credit_points");
    }

    // ---- card 0, as the station takes it
    const std::string saves = (dir + "/saves").toStdString();
    const QString number = "E0041F2E3D4C5B6A";   // (made up)
    CHECK(eemall::card("", saves) == eemall::Card::NoNumber);
    CHECK(eemall::card("  ", saves) == eemall::Card::NoNumber);
    CHECK(eemall::card("E004", saves) == eemall::Card::NotANumber);
    CHECK(eemall::card("E0041F2E3D4C5B6Z", saves) == eemall::Card::NotANumber);
    CHECK(eemall::cardNumber(" e0041f2e3d4c5b6a ") == number);
    CHECK(eemall::card(number, saves) == eemall::Card::NeverPlayed);   // pop'n 9 never had it
    CHECK(hk::popn9card::file(saves, number.toStdString()) == saves + "/popn9/cards/" + number.toStdString() + ".bin");
    card(dir + "/saves/popn9/cards/" + number + ".bin", 0x28);
    CHECK(eemall::card(number, saves) == eemall::Card::NeverPlayed);   // registered, never played
    card(dir + "/saves/popn9/cards/" + number + ".bin", 0x68, 100);
    CHECK(eemall::card(number.toLower(), saves) == eemall::Card::NeverPlayed);   // cut short: as the station, none
    card(dir + "/saves/popn9/cards/" + number + ".bin", 0x68);
    CHECK(eemall::card(number.toLower(), saves) == eemall::Card::Ready);
    // a mod set's file written later is the one: never played there, so turned away
    const QString modded = dir + "/saves/popn9+english/cards/" + number + ".bin";
    card(modded, 0x28);
    std::filesystem::last_write_time(modded.toStdString(), std::filesystem::last_write_time((dir + "/saves/popn9/cards/" + number + ".bin").toStdString()) +
                                                               std::chrono::seconds(60));
    CHECK(hk::popn9card::file(saves, number.toStdString()) == modded.toStdString());
    CHECK(eemall::card(number, saves) == eemall::Card::NeverPlayed);
    card(modded, 0x68);
    std::filesystem::last_write_time(modded.toStdString(), std::filesystem::last_write_time((dir + "/saves/popn9/cards/" + number + ".bin").toStdString()) +
                                                               std::chrono::seconds(60));
    CHECK(eemall::card(number, saves) == eemall::Card::Ready);
    // another game's folder of a like name isn't pop'n 9's
    CHECK(hk::popn9card::file(saves + "/none", number.toStdString()) == saves + "/none/popn9/cards/" + number.toStdString() + ".bin");
    std::vector<uint8_t> b;
    CHECK(!hk::popn9card::load(saves + "/none/x.bin", b) && b.empty() && hk::popn9card::state_of(b) == hk::popn9card::State::none);

    QDir(dir).removeRecursively();
    if (g_failed) fprintf(stderr, "test_eemall: %d failed\n", g_failed);
    else printf("test_eemall: ok\n");
    return g_failed ? 1 : 0;
}
