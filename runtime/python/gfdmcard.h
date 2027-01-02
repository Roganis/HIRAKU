// SPDX-License-Identifier: GPL-3.0-or-later
// GuitarFreaks and DrumMania V's e-AMUSEMENT card units on Konami Python 2: the same magnetic card
// reader/writer and 10-key per player as the 573 games' (runtime/sys573/cardunit.h, the game's
// EXTIO: ExtIOBoardInit, MagCardAcs, KeyboardAcs), here on the P2IO board's serial port 0 (the
// game's SCI writes and reads), so byte-wise instead of bit-wise. The protocol is the 573 unit's
// (after windyfairy's k573acio/k573cardunit): a sync aa aa aa 55 and then aa aa 00 00, both
// echoed; then ACIO packets aa CMD NODE SUB LEN data SUM (CMD aa for the bus: node count, version,
// start; 00 for a reader: status 12, slot 14/15, write 16, read 18, the 10-key 26), each echoed
// before its answer (the line is half duplex), the answer's CMD 01.
//
// A card is a file of 128 bytes (a blank card when there is none): the save folder's card1.bin
// (player 2's unit, on the GuitarFreaks cabinet: card2.bin). The units are the bus's nodes 1 and 2.
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "python/cardreader.h"

namespace hk::py {

class GfdmCardUnit final : public CardReader {
public:
    // files: each unit's card file ("" keeps no card); a unit per file
    explicit GfdmCardUnit(const std::vector<std::string> &files);

    bool write(const uint8_t *data, uint32_t size, std::vector<uint8_t> &reply) override;
    bool echoes() const override { return true; }
    // (player 1's unit; a player's own: the two below)
    void card_button() override { card_button(0); }
    void key(uint8_t scan, bool down) override { key(0, scan, down); }
    void card_button(int player);
    void key(int player, uint8_t scan, bool down);
    bool card_offered() const override { return units_[0].inserted; }
    std::string state() const override;

private:
    struct Unit {
        std::string file;
        uint8_t data[128] = {};
        bool inserted = false;
        uint32_t keys = 0, last_keys = 0;   // the 10-key held, by KEYS' order
    };
    void packet(std::vector<uint8_t> &reply);
    static void save(const Unit &u);

    std::vector<Unit> units_;
    std::deque<uint8_t> in_;
    int sync_ = 0;
};

}  // namespace hk::py
