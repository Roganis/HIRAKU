// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Named words of a game's memory its games/<id>/game.toml lets the mods' scripts read (docs/MODS.md,
// "Words a game shows its mods"): read-only, by name, with no hook or memory capability (a mod for
// every game reads them too). Well-known names, which mods may count on meaning the same in every
// game that has them:
//
//     song         the number of the song being played (the game's own numbering)
//     cursor_song  the number of the song under the music select's cursor
//
// A game may declare any other name of its own (letters, digits, _ and -).
//
//     [[word]]
//     name = "song"
//     address = 0x8012abcd   # as the program has it (the PC games: in the program's image, copied out
//                            #   of the game's process each picture, as [[screen]]'s)
//     size = 2               # 1, 2 or 4 bytes (default 4), in the machine's own byte order
//     # mask = 0x0fff        # (optional) only these bits
//     # max = 255            # (optional) a value above it isn't one (the word holds something else
//                            #   for a moment): read as none (nil)
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "shell/screens.h"

namespace hk::gamewords {

constexpr size_t kMost = 16;

struct Word {
    std::string name;
    uint32_t address = 0;
    int size = 4;
    uint32_t mask = 0xffffffffu;
    uint32_t max = 0xffffffffu;   // a value above: none
};

// The [[word]] tables of a game.toml's text; false with err ("game.toml:LINE: why")
inline bool parse(const std::string &text, std::vector<Word> &out, std::string &err) {
    out.clear();
    bool in = false, has_address = false;
    int head = 0;
    auto done = [&]() {
        if (!in) return true;
        auto fail = [&](const std::string &why) {
            err = "game.toml:" + std::to_string(head) + ": [[word]] " + why;
            return false;
        };
        if (out.back().name.empty()) return fail("needs a name");
        if (!has_address) return fail("needs an address (the word of the game's memory)");
        for (size_t i = 0; i + 1 < out.size(); i++)
            if (out[i].name == out.back().name) return fail("'" + out.back().name + "' is declared twice");
        return true;
    };
    size_t at = 0;
    for (int n = 1; at < text.size(); n++) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        bool str = false;
        for (size_t i = 0; i < line.size(); i++) {   // (a comment, outside a string)
            if (line[i] == '"') str = !str;
            else if (line[i] == '#' && !str) {
                line.erase(i);
                break;
            }
        }
        const size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a == std::string::npos) continue;
        line = line.substr(a, b - a + 1);
        if (line[0] == '[') {
            if (!done()) return false;
            in = line == "[[word]]";
            if (in) {
                if (out.size() == kMost) {
                    err = "game.toml:" + std::to_string(n) + ": more than " + std::to_string(kMost) + " [[word]]s";
                    return false;
                }
                out.emplace_back();
                head = n, has_address = false;
            }
            continue;
        }
        if (!in) continue;
        auto fail = [&](const std::string &why) {
            err = "game.toml:" + std::to_string(n) + ": [[word]]: " + why;
            return false;
        };
        const size_t eq = line.find('=');
        if (eq == std::string::npos) return fail("expected key = value");
        std::string key = line.substr(0, eq), val = line.substr(eq + 1);
        key.erase(key.find_last_not_of(" \t") + 1);
        val.erase(0, val.find_first_not_of(" \t"));
        Word &w = out.back();
        auto number = [&](const std::string &v, uint32_t &r) {
            char *e = nullptr;
            const unsigned long long x = std::strtoull(v.c_str(), &e, 0);
            if (v.empty() || *e || v[0] == '-' || x > 0xffffffffull) return false;
            r = (uint32_t)x;
            return true;
        };
        uint32_t v = 0;
        if (key == "name") {
            if (val.size() < 2 || val.front() != '"' || val.back() != '"' || !screens::name_ok(val.substr(1, val.size() - 2)))
                return fail("'name' is a name in quotes: letters, digits, _ and - (\"song\")");
            w.name = val.substr(1, val.size() - 2);
        } else if (key == "address") {
            if (!number(val, w.address)) return fail("'address' is a number (0x hex)");
            has_address = true;
        } else if (key == "size") {
            if (!number(val, v) || (v != 1 && v != 2 && v != 4)) return fail("'size' is 1, 2 or 4 (bytes)");
            w.size = (int)v;
        } else if (key == "mask") {
            if (!number(val, w.mask) || !w.mask) return fail("'mask' is a number, not 0");
        } else if (key == "max") {
            if (!number(val, w.max)) return fail("'max' is a number, 0 and up");
        } else {
            return fail("unknown key '" + key + "' (name, address, size, mask, max)");
        }
    }
    return done();
}

// The words declared now (the shell's: hiraku-pc hands their addresses to the game's process)
inline std::vector<Word> &declared() {
    static std::vector<Word> w;
    return w;
}

}  // namespace hk::gamewords
