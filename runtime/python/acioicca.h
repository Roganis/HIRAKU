// SPDX-License-Identifier: GPL-3.0-or-later
// GuitarFreaks and DrumMania V3's e-AMUSEMENT PASS readers on Konami Python 2: Konami's slotted IC
// card readers ("ICCA") with their 10-keys, one a player, chained on the P2IO board's serial port 0
// as ACIO nodes (DrumMania: one; GuitarFreaks: two). V and V2 have the magnetic card units there
// (gfdmcard.h); pop'n music 14 has one such reader on Python 1's board, spoken to without the
// bus's start-up (icca.h: the reader's own commands and its state are that file's).
//
//   game:   aa aa aa ...                          sync: the bytes come back
//           aa NODE HI LO SEQ LEN [payload] SUM   command HI LO for a node (00: the bus, before the
//                                                 nodes have their numbers); SUM = 8-bit sum of
//                                                 NODE..payload
//   reader: aa NODE|80 HI LO SEQ LEN [payload] SUM
//
// The line is full duplex (no echo). After a packet's aa, an aa or ff byte goes as ff and the byte
// inverted. The bus's commands: 00 01 the nodes numbered (one byte: how many answered), 00 02 a
// node's version (0x2c bytes: its kind, its version, "ICCA", a date and a time), 00 03 start,
// 00 80 keep alive. A reader's are icca.h's, and 01 31 (one byte 18), sent when the state shows a
// card inside: answered with the state and the card's id, as 01 39 (one byte 00: sent four times,
// then the card given back).
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "python/cardreader.h"

namespace hk::py {

class AcioCardUnits final : public CardReader {
public:
    // card_ids: each reader's card, its 16 hex digits (E004...); a reader per id
    explicit AcioCardUnits(const std::vector<std::string> &card_ids);

    bool write(const uint8_t *data, uint32_t size, std::vector<uint8_t> &reply) override;
    bool echoes() const override { return false; }
    // (player 1's reader; a player's own: the two below)
    void card_button() override { card_button(0); }
    void key(uint8_t scan, bool down) override { key(0, scan, down); }
    void card_button(int player);
    void key(int player, uint8_t scan, bool down);
    int players() const { return (int)units_.size(); }
    bool card_offered() const override { return !units_.empty() && (units_[0].offered || units_[0].inside); }
    bool card_inside() const override { return !units_.empty() && units_[0].inside; }
    bool card_offered(int player) const;
    std::string state() const override;

private:
    struct Unit {
        std::array<uint8_t, 8> id{};
        bool offered = false;      // the player holds the card at the slot
        bool inside = false;       // the reader has taken it in
        bool given_back = false;   // ejected: out at the slot, for the player to take
        bool open = false;         // the game has opened the slot
        uint16_t keys = 0;         // the 10-key held (icca.h's bits)
    };
    void packet(const std::vector<uint8_t> &p, std::vector<uint8_t> &reply);
    static std::vector<uint8_t> status(const Unit &u, bool read);
    static void slot(Unit &u, uint8_t mode);

    std::vector<Unit> units_;
    std::deque<uint8_t> in_;
};

}  // namespace hk::py
