// SPDX-License-Identifier: GPL-3.0-or-later
// pop'n music 9's magnetic cards as the ee'MALL station takes them: one rule for the station's card
// slot (runtime/pc/core.cpp, c33_card) and for the launcher, which tells the player before a visit
// whether the station will take card 0 (launcher/eemall.cpp).
//
// The station's card is pop'n music 9's card of the same number, as pop'n 9 left it in its save
// folder: <saves>/popn9/cards/NUMBER.bin, or <saves>/popn9+<mods>/cards/NUMBER.bin when pop'n 9 is
// played with mods. A card has 128 bytes; a new one starts 28 23 41 01 ("C00 NEW CARD"), and a card
// pop'n 9 has played has 0x40 more in its first byte (python/cardunit.h). The station turns away a
// card never played, and a number pop'n 9 has no file for is given to it as such a card.
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace hk::popn9card {

constexpr size_t SIZE = 128;

// pop'n music 9's file of card `number` in the saves' folder `saves`: the one written last among its
// save folders (the clean game's and each set of mods': a card registered in a game with mods is a
// never-played one in the clean game's folder). None there: the clean game's path, which isn't there
inline std::string file(const std::string &saves, const std::string &number) {
    std::string best;
    std::filesystem::file_time_type when{};
    std::error_code ec;
    for (const auto &d : std::filesystem::directory_iterator(saves, ec)) {
        const std::string name = d.path().filename().string();
        if (name != "popn9" && name.rfind("popn9+", 0) != 0) continue;
        const std::filesystem::path at = d.path() / "cards" / (number + ".bin");
        std::error_code e2;
        const auto t = std::filesystem::last_write_time(at, e2);
        if (e2 || (!best.empty() && t <= when)) continue;
        best = at.generic_string(), when = t;
    }
    return best.empty() ? saves + "/popn9/cards/" + number + ".bin" : best;
}

// The card's 128 bytes from `path`; false (card emptied): no such file, or a short one
inline bool load(const std::string &path, std::vector<uint8_t> &card) {
    card.clear();
    if (FILE *f = fopen(path.c_str(), "rb")) {
        card.resize(SIZE);
        if (fread(card.data(), 1, SIZE, f) != SIZE) card.clear();
        fclose(f);
    }
    return !card.empty();
}

enum class State {
    none,           // pop'n music 9 has no card of that number: the station is given a card never played
    never_played,   // pop'n 9 has it, never played (a new card's header)
    played,         // a card the station takes
};

inline State state_of(const std::vector<uint8_t> &card) {
    if (card.size() != SIZE) return State::none;
    return (card[0] & 0x40) ? State::played : State::never_played;
}

// What the station will make of card `number` (16 characters, as -card0 gives it) now
inline State state(const std::string &saves, const std::string &number) {
    std::vector<uint8_t> card;
    load(file(saves, number), card);
    return state_of(card);
}

}  // namespace hk::popn9card
