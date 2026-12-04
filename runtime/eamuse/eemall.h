// SPDX-License-Identifier: GPL-3.0-or-later
// The ee'MALL station's state read from a data folder without serving it (server_eemall.cpp): station
// mode, the shop, the settings and a card's points and songs, for hiraku-eamuse --eemall-status (the
// launcher) and hiraku-server's pages (GET /api/v1/cards/CARD/eemall). Nothing here writes.
#pragma once

#include <string>

#include "eamuse/store.h"

namespace hk::ea {

// The ee'MALL songs pop'n music 12 and 13 hold on their disks (items 1-87 of pop'n 11's numbering,
// each game's own check): what songs_open gives them
constexpr long EEMALL_OPEN_ITEMS = 87;

// Songs locked until bought (the station's setting "station"; -1: once a station has booted against
// this folder, or the shop's catalogue is in `shop`, the folder tools/eemall_catalogue.py writes)
bool eemall_station_mode(const Store &, const std::string &shop);
// pop'n music 12 and 13 given every ee'MALL song, bought or not (the station's setting "songs_open")
bool eemall_songs_open(const Store &);

// What to read: the shop's folder (<data>/eemall-shop; "" none), HIRAKU's folder whose dumps/<id>/
// machine.txt say which games are installed ("": not said), and a card (null: none asked)
struct EemallAsk {
    std::string shop;
    std::string root;
    const std::string *card = nullptr;
};
// One JSON object (docs/EAMUSE3.md, "ee'MALL": "The station's status"). The card's number is never in it
std::string eemall_status_json(const Store &, const EemallAsk &);
// A card number fit to look up (letters and digits, as the games write them): upper-cased; "": not one
std::string eemall_card(const std::string &);

}  // namespace hk::ea
