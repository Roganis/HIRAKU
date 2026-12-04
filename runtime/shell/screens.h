// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Which screen a game is on (docs/MODS.md, "Which screen the game is on"), as its games/<id>/game.toml
// declares it: each [[screen]] a name and a condition on a word of the game's memory, looked at once
// a frame; the first whose condition holds is the screen (none: no screen known). The mods' scripts
// read it (w.screen, g.screen; host/modscript.h) and get the overlay areas declared for it
// (shell/overlayarea.h `screen =`). Read by the shell, never by the game: it changes nothing.
//
//     [[screen]]
//     name = "song"          # letters, digits, _ and - ("song", "select", "result", "title"...)
//     address = 0x8012abcd   # the word's address, as the program has it (Core::mem; the PC games:
//                            #   in the program's own image, copied out of the game's process each picture)
//     size = 1               # 1, 2 or 4 bytes (default 4), in the machine's own byte order
//     value = 3              # it holds this; or values = [3, 4]; or min = / max = (either may go)
//     # mask = 0xff          # (optional) only these bits of it
//     # changing = true      # instead of a value: it changed within the last 8 frames (a song's clock)
//
// Several tables may have one name (either holding makes it that screen). A screen stays the same
// until another result has held for kSettle frames running, so a word passing through a value on its
// way doesn't flicker it.
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace hk::screens {

constexpr size_t kMost = 16;      // [[screen]] tables, at most
constexpr int kSettle = 3;        // frames a new result holds before it is the screen
constexpr int kChangingFrames = 8;

struct Screen {
    std::string name;
    uint32_t address = 0;
    int size = 4;
    uint32_t mask = 0xffffffffu;
    std::vector<uint32_t> values;   // any of them (none: min/max, or changing)
    bool has_min = false, has_max = false;
    uint32_t min = 0, max = 0;
    bool changing = false;
};

// A name for a screen or an area's screen: letters, digits, _ and -, 1-32 of them
inline bool name_ok(const std::string &n) {
    if (n.empty() || n.size() > 32) return false;
    for (char c : n)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

// The [[screen]] tables of a game.toml's text; false with err ("game.toml:LINE: why")
inline bool parse(const std::string &text, std::vector<Screen> &out, std::string &err) {
    out.clear();
    bool in = false;
    int head = 0;
    bool has_address = false;
    auto done = [&]() {
        if (!in) return true;
        Screen &s = out.back();
        auto fail = [&](const std::string &why) {
            err = "game.toml:" + std::to_string(head) + ": [[screen]] " + why;
            return false;
        };
        if (s.name.empty()) return fail("needs a name");
        if (!has_address) return fail("needs an address (the word of the game's memory it looks at)");
        const int kinds = !s.values.empty() + (s.has_min || s.has_max) + s.changing;
        if (kinds != 1) return fail("needs one of: value (or values), min/max, changing = true");
        if (s.size < 4) {
            const uint32_t top = s.size == 1 ? 0xffu : 0xffffu;
            for (uint32_t v : s.values)
                if (v > top) return fail("has a value larger than its size holds");
        }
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
            in = line == "[[screen]]";
            if (in) {
                if (out.size() == kMost) {
                    err = "game.toml:" + std::to_string(n) + ": more than " + std::to_string(kMost) + " [[screen]]s";
                    return false;
                }
                out.emplace_back();
                head = n, has_address = false;
            }
            continue;
        }
        if (!in) continue;
        auto fail = [&](const std::string &why) {
            err = "game.toml:" + std::to_string(n) + ": [[screen]]: " + why;
            return false;
        };
        const size_t eq = line.find('=');
        if (eq == std::string::npos) return fail("expected key = value");
        std::string key = line.substr(0, eq), val = line.substr(eq + 1);
        key.erase(key.find_last_not_of(" \t") + 1);
        val.erase(0, val.find_first_not_of(" \t"));
        Screen &s = out.back();
        auto number = [&](const std::string &v, uint32_t &r) {
            char *e = nullptr;
            const unsigned long long x = std::strtoull(v.c_str(), &e, 0);
            if (v.empty() || *e || v[0] == '-' || x > 0xffffffffull) return false;
            r = (uint32_t)x;
            return true;
        };
        uint32_t v = 0;
        if (key == "name") {
            if (val.size() < 2 || val.front() != '"' || val.back() != '"' || !name_ok(val.substr(1, val.size() - 2)))
                return fail("'name' is a name in quotes: letters, digits, _ and - (\"song\")");
            s.name = val.substr(1, val.size() - 2);
        } else if (key == "address") {
            if (!number(val, s.address)) return fail("'address' is a number (0x hex)");
            has_address = true;
        } else if (key == "size") {
            if (!number(val, v) || (v != 1 && v != 2 && v != 4)) return fail("'size' is 1, 2 or 4 (bytes)");
            s.size = (int)v;
        } else if (key == "mask") {
            if (!number(val, s.mask) || !s.mask) return fail("'mask' is a number, not 0");
        } else if (key == "value") {
            if (!number(val, v)) return fail("'value' is a number, 0 and up");
            s.values.push_back(v);
        } else if (key == "values") {
            if (val.size() < 2 || val.front() != '[' || val.back() != ']') return fail("'values' is a list on one line: [1, 2]");
            std::string list = val.substr(1, val.size() - 2);
            for (size_t p = 0; p <= list.size();) {
                size_t c = list.find(',', p);
                if (c == std::string::npos) c = list.size();
                std::string item = list.substr(p, c - p);
                item.erase(0, item.find_first_not_of(" \t"));
                item.erase(item.find_last_not_of(" \t") + 1);
                if (!item.empty()) {
                    if (!number(item, v)) return fail("'values' is a list of numbers: [1, 2]");
                    s.values.push_back(v);
                }
                p = c + 1;
            }
            if (s.values.empty()) return fail("'values' lists one number or more");
        } else if (key == "min") {
            if (!number(val, s.min)) return fail("'min' is a number, 0 and up");
            s.has_min = true;
        } else if (key == "max") {
            if (!number(val, s.max)) return fail("'max' is a number, 0 and up");
            s.has_max = true;
        } else if (key == "changing") {
            if (val != "true") return fail("'changing' is true (or left out)");
            s.changing = true;
        } else {
            return fail("unknown key '" + key + "' (name, address, size, value, values, min, max, mask, changing)");
        }
    }
    return done();
}

// The words the screens look at (the PC games' process copies them out each picture)
inline std::vector<uint32_t> words(const std::vector<Screen> &screens) {
    std::vector<uint32_t> w;
    for (const Screen &s : screens) {
        bool have = false;
        for (uint32_t x : w) have |= x == s.address;
        if (!have) w.push_back(s.address);
    }
    return w;
}

// The screens declared now, for the core that hands words to its game's process (hiraku-pc)
inline std::vector<Screen> &declared() {
    static std::vector<Screen> s;
    return s;
}

// Following the screen from frame to frame
class Follow {
public:
    void set(const std::vector<Screen> &s) {
        screens_ = s;
        last_.assign(s.size(), 0);
        seen_.assign(s.size(), false);
        since_.assign(s.size(), 1 << 30);
        now_ = cand_ = -1, held_ = 0;
    }
    bool any() const { return !screens_.empty(); }
    // Once a frame: read(address, size, value) the word (false: not there now); the screen's name
    // now ("" none)
    const std::string &step(const std::function<bool(uint32_t, int, uint32_t &)> &read) {
        int found = -1;
        for (size_t i = 0; i < screens_.size(); i++) {
            const Screen &s = screens_[i];
            uint32_t v = 0;
            if (!read(s.address, s.size, v)) {
                seen_[i] = false;
                continue;
            }
            v &= s.mask;
            bool holds = false;
            if (s.changing) {
                if (seen_[i] && v != last_[i]) since_[i] = 0;
                else if (since_[i] < (1 << 30)) since_[i]++;
                holds = since_[i] < kChangingFrames;
            } else if (!s.values.empty()) {
                for (uint32_t x : s.values) holds |= v == x;
            } else {
                holds = (!s.has_min || v >= s.min) && (!s.has_max || v <= s.max);
            }
            last_[i] = v, seen_[i] = true;
            if (holds && found < 0) found = (int)i;
        }
        // (by name: two tables of one name are one screen)
        const int key = found < 0 ? -1 : first_of(screens_[(size_t)found].name);
        if (key == now_) {
            cand_ = now_, held_ = 0;
        } else if (key == cand_) {
            if (++held_ >= kSettle - 1) now_ = key, held_ = 0;
        } else {
            cand_ = key, held_ = 0;
        }
        return name();
    }
    const std::string &name() const {
        static const std::string none;
        return now_ < 0 ? none : screens_[(size_t)now_].name;
    }

private:
    int first_of(const std::string &n) const {
        for (size_t i = 0; i < screens_.size(); i++)
            if (screens_[i].name == n) return (int)i;
        return -1;
    }
    std::vector<Screen> screens_;
    std::vector<uint32_t> last_;
    std::vector<bool> seen_;
    std::vector<int> since_;
    int now_ = -1, cand_ = -1, held_ = 0;
};

}  // namespace hk::screens
