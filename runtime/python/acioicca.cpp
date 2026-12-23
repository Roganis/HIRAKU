// SPDX-License-Identifier: GPL-3.0-or-later
// GuitarFreaks and DrumMania V3's IC card readers on Konami Python 2 (acioicca.h).
#include "python/acioicca.h"

#include <cstddef>
#include <cstdlib>
#include <cstring>

namespace hk::py {

namespace {

// The 10-key's bits (icca.h), by the PS/2 scan code of the key HIRAKU binds (core.cpp's
// KEYPAD_SCAN): Enter is the blank key, '.' the 00 key.
int key_bit(uint8_t scan) {
    switch (scan) {
    case 0x5a: return 0;    // blank
    case 0x7a: return 1;    // 3
    case 0x74: return 2;    // 6
    case 0x7d: return 3;    // 9
    case 0x70: return 8;    // 0
    case 0x69: return 9;    // 1
    case 0x6b: return 10;   // 4
    case 0x6c: return 11;   // 7
    case 0x71: return 12;   // 00
    case 0x72: return 13;   // 2
    case 0x73: return 14;   // 5
    case 0x75: return 15;   // 8
    default: return -1;
    }
}

}  // namespace

AcioCardUnits::AcioCardUnits(const std::vector<std::string> &card_ids) {
    for (const std::string &card_id : card_ids) {
        Unit u;
        for (size_t i = 0; i < u.id.size() && 2 * i + 1 < card_id.size(); i++)
            u.id[i] = (uint8_t)std::strtoul(card_id.substr(2 * i, 2).c_str(), nullptr, 16);
        units_.push_back(u);
    }
}

std::vector<uint8_t> AcioCardUnits::status(const Unit &u, bool read) {
    std::vector<uint8_t> s(0x18, 0);
    s[0] = read && !u.inside ? 4 : 2;
    s[1] = (uint8_t)((u.offered || u.given_back ? 0x10 : 0) | (u.inside ? 0x30 : 0));
    if (u.inside)
        for (size_t i = 0; i < u.id.size(); i++) s[2 + i] = u.id[i];
    // The 10-key held. NOT what V3 reads: it never asks 01 10 and takes its keys from this state,
    // but not at these two bytes (a PIN typed here isn't seen; the place is still to be found)
    s[14] = (uint8_t)(u.keys & 0xff);
    s[15] = (uint8_t)(u.keys >> 8);
    return s;
}

void AcioCardUnits::slot(Unit &u, uint8_t mode) {
    u.open = mode == 0x11;
    if (mode == 0x12 && u.inside) {   // eject: out at the slot until the player takes it
        u.inside = false;
        u.offered = false;
        u.given_back = true;
    }
    if (u.open && u.offered) u.inside = true;
}

bool AcioCardUnits::write(const uint8_t *data, uint32_t size, std::vector<uint8_t> &reply) {
    in_.insert(in_.end(), data, data + size);
    for (;;) {
        // sync: aa bytes with no packet after them come back as they are
        size_t aa = 0;
        while (aa < in_.size() && in_[aa] == 0xaa) aa++;
        if (aa == in_.size()) {
            reply.insert(reply.end(), aa, 0xaa);
            in_.clear();
            return true;
        }
        if (aa == 0) { in_.pop_front(); continue; }   // (not a packet's start)
        if (aa > 1) reply.insert(reply.end(), aa - 1, 0xaa);
        in_.erase(in_.begin(), in_.begin() + (std::ptrdiff_t)(aa - 1));
        // one packet, unescaped: aa NODE HI LO SEQ LEN payload SUM
        std::vector<uint8_t> p = {0xaa};
        size_t at = 1;
        bool whole = false;
        while (at < in_.size()) {
            uint8_t b = in_[at++];
            if (b == 0xff) {
                if (at >= in_.size()) break;
                b = (uint8_t)~in_[at++];
            }
            p.push_back(b);
            if (p.size() >= 6 && p.size() == 7u + p[5]) { whole = true; break; }
        }
        if (!whole) return true;   // the rest comes with the next write
        in_.erase(in_.begin(), in_.begin() + (std::ptrdiff_t)at);
        uint8_t sum = 0;
        for (size_t i = 1; i + 1 < p.size(); i++) sum = (uint8_t)(sum + p[i]);
        if (sum == p.back()) packet(p, reply);
    }
}

void AcioCardUnits::packet(const std::vector<uint8_t> &p, std::vector<uint8_t> &reply) {
    const uint8_t node = p[1], len = p[5];
    const uint16_t cmd = (uint16_t)(p[2] << 8 | p[3]);
    std::vector<uint8_t> payload;
    if (cmd == 0x0001) {   // the nodes numbered: how many there are
        payload = {(uint8_t)units_.size()};
    } else {
        if (node == 0 || node > units_.size()) return;   // no such reader: no answer
        Unit &u = units_[node - 1u];
        switch (cmd) {
        case 0x0002: {   // version: kind 3 (a card reader), 1.6.0, "ICCA", the firmware's date and time
            payload.assign(0x2c, 0);
            payload[0] = 3;
            payload[5] = 1, payload[6] = 6, payload[7] = 0;
            memcpy(&payload[8], "ICCA", 4);
            memcpy(&payload[12], "Oct 26 2005", 11);
            memcpy(&payload[28], "13:55:03", 8);
            break;
        }
        case 0x0003: payload = {0}; break;                                   // start
        case 0x0080: break;                                                  // keep alive: an empty answer
        case 0x0134: payload = status(u, false); break;                      // state
        case 0x0135: slot(u, len >= 2 ? p[7] : 0); payload = status(u, false); break;   // 18, the mode
        case 0x0131:                                                         // take the card in and read it (V3's)
        case 0x0139: payload = status(u, true); break;                       // read the card
        case 0x0110: payload = {0, 0, (uint8_t)(u.keys & 0xff), (uint8_t)(u.keys >> 8)}; break;
        default: payload = {0}; break;                                       // 01 00, 01 30: start-up
        }
    }
    std::vector<uint8_t> body = {(uint8_t)(node | 0x80), p[2], p[3], p[4], (uint8_t)payload.size()};
    body.insert(body.end(), payload.begin(), payload.end());
    uint8_t sum = 0;
    for (uint8_t b : body) sum = (uint8_t)(sum + b);
    body.push_back(sum);
    reply.push_back(0xaa);
    for (uint8_t b : body) {
        if (b == 0xaa || b == 0xff) {
            reply.push_back(0xff);
            reply.push_back((uint8_t)~b);
        } else {
            reply.push_back(b);
        }
    }
}

void AcioCardUnits::card_button(int player) {
    if (player < 0 || player >= (int)units_.size()) return;
    Unit &u = units_[(size_t)player];
    if (u.inside) return;   // the reader holds it until the game gives it back
    if (u.given_back) { u.given_back = false; return; }
    u.offered = !u.offered;
    if (u.offered && u.open) u.inside = true;
}

void AcioCardUnits::key(int player, uint8_t scan, bool down) {
    const int bit = key_bit(scan);
    if (bit < 0 || player < 0 || player >= (int)units_.size()) return;
    Unit &u = units_[(size_t)player];
    if (down) u.keys |= (uint16_t)(1u << bit);
    else u.keys &= (uint16_t)~(1u << bit);
}

bool AcioCardUnits::card_offered(int player) const {
    return player >= 0 && player < (int)units_.size() && (units_[(size_t)player].offered || units_[(size_t)player].inside);
}

std::string AcioCardUnits::state() const {
    std::string s;
    for (size_t k = 0; k < units_.size(); k++) {
        const Unit &u = units_[k];
        const char *what = u.inside ? "card in the reader" : u.given_back ? "card given back at the slot" : u.offered ? "card at the slot" : nullptr;
        if (!what) continue;
        if (!s.empty()) s += ", ";
        s += units_.size() > 1 ? "P" + std::to_string(k + 1) + " " + what : std::string(what);
    }
    return s;
}

}  // namespace hk::py
