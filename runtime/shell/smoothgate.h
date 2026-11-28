// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Smooth motion in songs only (--smooth-motion songs, the default; docs/SMOOTH.md): a game whose
// game.toml has a [smooth] table says by a word of its memory when a song is being played, the
// condition of a mod's [[rate]] (shell/wordcond.h):
//
//   [smooth]
//   while_changing = 0x80107f30   # the stage's frame counter: +1 a frame while a song plays
//   # or_changing = 0x...         # (optional) or while this word changes, by the same rule: a stage
//   #                             # the first word doesn't follow (each word on and off by itself;
//   #                             # the gate open while either is on)
//   # while_equal = 0x...         # and (optional) while this word holds `value` (both words)
//   # value = 4
//
// While it doesn't hold, the in-between pictures aren't asked for and display pacing runs as
// without smooth motion (or keeps the game's exact speed: exact_outside_songs below); the core is still asked for one in-between picture a frame (not shown), so
// what it pairs from frame to frame is kept, and when the gate opens its in-between pictures are
// those smooth motion everywhere would make. A game without the
// table, or --smooth-motion everywhere: open on every frame, as before.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "wordcond.h"

namespace hk::smoothgate {

struct State {
    bool has = false;   // a condition: the game's [smooth], and songs only asked for
    WordCondition cond;
    bool on = false;
    // or_changing: the second word, its own condition and counts (two: there is one)
    bool two = false, on1 = false, on2 = false;
    WordCondition cond2;
    uint64_t changed2 = 0, unknown2 = 0;
    uint32_t value2 = 0;
    bool big_endian = false;   // the machine's memory big-endian (DJ Main, Firebeat): while_equal's value read so
    uint64_t frames = 0, open_frames = 0;   // looked at; of them open
    // what the log tells of it (lines(), report()): its openings and closings, the first MOST_SAID of
    // them a line each as they come; the frames the word changed on, and those it couldn't be read on
    static constexpr int MOST_SAID = 40;
    uint64_t opened = 0, closed = 0, changed_frames = 0, unknown_frames = 0;
    int said = 0;
    bool said_unknown = false;
    uint32_t value = 0;                   // the word's value as last read
    void (*say)(const char *line) = nullptr;   // where its lines go (none: not said; main.cpp's: the log)
};
inline State &state() {
    static State s;
    return s;
}
// whether smooth motion's in-between pictures are wanted on this frame
inline bool open() { return !state().has || state().on; }

// Outside a song, how display pacing goes (host/pacing.cpp). Display sync locks the game to a whole
// number of the display's refreshes a frame, its speed (and its sound's pitch) changed by the frame's
// period over theirs; smooth motion runs it at its exact speed. Where locking would change the speed
// by more than this, the screens outside a song keep the exact speed too, each refresh showing the
// latest real frame (no in-between pictures): no step in the music's speed at a song's start and end
// (Firebeat pop'n music's 58.49 Hz: 2.6 % at 60, 120 or 240 Hz; DJ Main's 58.00 Hz: 3.4 %, more
// than display sync takes at all). At or under it the game is locked (beatmania III's 59.94 Hz: 0.1 %)
constexpr double MOST_LOCK_CHANGE = 0.005;
// The change in speed locking would make, a game's frame of `period` s on a display refreshing every
// `refresh` s: the frame's period over its whole refreshes', less 1 (+0.026: 2.6 % faster)
inline double lock_change(double period, double refresh) {
    if (period <= 0 || refresh <= 0) return 0;
    const double k = std::max(1.0, std::round(period / refresh));
    return period / (k * refresh) - 1.0;
}
inline bool exact_outside_songs(double period, double refresh) {
    return std::fabs(lock_change(period, refresh)) > MOST_LOCK_CHANGE;
}

// A game.toml's [smooth] table into `c`: false with `err` when it's there but can't be used;
// `has` whether it's there
inline bool parse(const std::string &text, WordCondition &c, WordCondition &c2, bool &two, bool &has, std::string &err) {
    has = two = false;
    c = c2 = WordCondition{};
    bool in = false, changing = false, equal = false, value = false;
    size_t at = 0;
    for (int n = 1; at < text.size(); n++) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (const size_t h = line.find('#'); h != std::string::npos) line.erase(h);
        const size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a == std::string::npos) continue;
        line = line.substr(a, b - a + 1);
        if (line[0] == '[') {
            in = line == "[smooth]";
            has |= in;
            continue;
        }
        if (!in) continue;
        const size_t eq = line.find('=');
        auto fail = [&](const std::string &why) {
            err = "game.toml:" + std::to_string(n) + ": [smooth]: " + why;
            return false;
        };
        if (eq == std::string::npos) return fail("expected key = number");
        std::string key = line.substr(0, eq), val = line.substr(eq + 1);
        key.erase(key.find_last_not_of(" \t") + 1);
        val.erase(0, val.find_first_not_of(" \t"));
        char *e = nullptr;
        const unsigned long long v = std::strtoull(val.c_str(), &e, 0);
        if (val.empty() || *e || v > 0xffffffffull) return fail("'" + key + "' is a number (decimal or 0x hex)");
        if (key == "while_changing") c.address = (uint32_t)v, changing = true;
        else if (key == "or_changing") c2.address = (uint32_t)v, two = true;
        else if (key == "while_equal") c.gate = (uint32_t)v, equal = true;
        else if (key == "value") c.value = (uint32_t)v, value = true;
        else return fail("unknown key '" + key + "' (while_changing, or_changing, while_equal, value)");
    }
    if (!has) return true;
    if (!changing) {
        err = "game.toml: [smooth] needs while_changing";
        return false;
    }
    if (equal != value) {
        err = "game.toml: [smooth]: while_equal and value go together";
        return false;
    }
    c.gated = equal;
    if (two) c2.gated = c.gated, c2.gate = c.gate, c2.value = c.value;   // (while_equal: for both words)
    return true;
}
// ... a game.toml that has one word only (or_changing an error)
inline bool parse(const std::string &text, WordCondition &c, bool &has, std::string &err) {
    WordCondition c2;
    bool two;
    if (!parse(text, c, c2, two, has, err)) return false;
    if (two) err = "game.toml: [smooth]: or_changing isn't taken here";
    return !two;
}

// Once a frame, before it runs: read(address) the game's word (Core::mem). A repeated frame (the
// core showing one again) isn't counted
template <class Read> void frame(Read read, bool repeated, uint64_t number = 0) {
    State &s = state();
    if (repeated) return;
    s.frames++;
    if (s.has) {
        bool known, known2 = true;
        const bool was = s.on, was1 = s.on1, was2 = s.on2;
        const uint32_t before = s.cond.last, before2 = s.cond2.last;
        if (!s.two) s.on1 = s.on;   // (the state's `on` set alone: the one word's)
        if (s.big_endian) {   // the words as numbers in the machine's order (`value = 1` is 1)
            uint8_t w[2][4];
            int n = 0;
            auto swapped = [&](uint32_t a) -> const uint8_t * {
                const uint8_t *m = read(a);
                if (!m) return nullptr;
                uint8_t *o = w[n++ & 1];
                for (int k = 0; k < 4; k++) o[k] = m[3 - k];
                return o;
            };
            s.on1 = s.cond.step(s.on1, swapped, known);
            if (s.two) s.on2 = s.cond2.step(s.on2, swapped, known2);
        } else {
            s.on1 = s.cond.step(s.on1, read, known);
            if (s.two) s.on2 = s.cond2.step(s.on2, read, known2);
        }
        s.on = s.on1 || (s.two && s.on2);
        char line[240];
        if (s.two) {
            if (!known2) {
                s.unknown2++;
                if (!s.said_unknown && s.say) {
                    snprintf(line, sizeof line, "smooth motion in songs: the word at 0x%08x can't be read (frame %llu): it stays as it is "
                             "while it can't", s.cond2.address, (unsigned long long)number);
                    s.say(line);
                }
                s.said_unknown = true;
            } else {
                s.value2 = s.cond2.last;
                if (s.frames > 1 && s.cond2.last != before2) s.changed2++;
            }
        }
        if (!known) {
            s.unknown_frames++;
            if (!s.said_unknown && s.say) {
                snprintf(line, sizeof line, "smooth motion in songs: the word at 0x%08x can't be read (frame %llu): the gate stays as it is "
                         "while it can't", s.cond.address, (unsigned long long)number);
                s.say(line);
            }
            s.said_unknown = true;
        } else {
            s.value = s.cond.last;
            if (s.frames > 1 && s.cond.last != before) s.changed_frames++;
        }
        if (s.on != was) {
            (s.on ? s.opened : s.closed)++;
            if (s.said < State::MOST_SAID && s.say) {
                // (opening: the word that opened it, both when both did; closing: each word's value)
                char words[120];
                const bool by1 = !s.two || (s.on1 && !was1), by2 = s.two && s.on2 && !was2;
                if (!s.two) snprintf(words, sizeof words, "the word at 0x%08x = %u", s.cond.address, (unsigned)s.value);
                else if (s.on && by1 != by2) snprintf(words, sizeof words, "by the word at 0x%08x = %u", by1 ? s.cond.address : s.cond2.address,
                                                      (unsigned)(by1 ? s.value : s.value2));
                else snprintf(words, sizeof words, "%sthe words at 0x%08x = %u, 0x%08x = %u", s.on ? "by " : "", s.cond.address, (unsigned)s.value,
                              s.cond2.address, (unsigned)s.value2);
                snprintf(line, sizeof line, "smooth motion in songs: %s at frame %llu (%s)%s", s.on ? "opens" : "closes", (unsigned long long)number,
                         words, ++s.said == State::MOST_SAID ? "; no more of these lines, a count at exit" : "");
                s.say(line);
            }
        }
    }
    if (open()) s.open_frames++;
}

// The exit line's account of the gate: "opened 3 times, closed 3; the word changed on 5012 of 10704
// frames looked at (last 0)", and the frames it couldn't be read on
inline std::string report() {
    const State &s = state();
    char b[300];
    char word[40] = "the word";
    if (s.two) snprintf(word, sizeof word, "the word at 0x%08x", s.cond.address);
    snprintf(b, sizeof b, "opened %llu time%s, closed %llu; %s changed on %llu of %llu frames looked at (last %u)",
             (unsigned long long)s.opened, s.opened == 1 ? "" : "s", (unsigned long long)s.closed, word, (unsigned long long)s.changed_frames,
             (unsigned long long)s.frames, (unsigned)s.value);
    std::string out = b;
    if (s.unknown_frames) out += "; couldn't be read on " + std::to_string(s.unknown_frames) + " frames";
    if (s.two) {
        snprintf(b, sizeof b, "; the word at 0x%08x changed on %llu (last %u)", s.cond2.address, (unsigned long long)s.changed2, (unsigned)s.value2);
        out += b;
        if (s.unknown2) out += ", couldn't be read on " + std::to_string(s.unknown2) + " frames";
    }
    return out;
}

}  // namespace hk::smoothgate
