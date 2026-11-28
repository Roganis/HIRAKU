// SPDX-License-Identifier: GPL-3.0-or-later
// Smooth motion in songs only (runtime/shell/smoothgate.h) and the word condition it shares with a
// mod's [[rate]] (runtime/shell/wordcond.h), on made-up memory: on after the word changed on two
// frames in a row, off after two still ones, while_equal off at once; a game.toml's [smooth] read.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "shell/smoothgate.h"

namespace {

int failures = 0;
void check(bool ok, const char *what) {
    if (!ok) failures++, std::printf("FAIL: %s\n", what);
}

// the game's memory: a word at 0x100 (the counter), one at 0x200 (a phase)
uint32_t g_counter = 0, g_phase = 0;
bool g_readable = true;
const uint8_t *read(uint32_t a) {
    if (!g_readable) return nullptr;
    if (a == 0x100) return reinterpret_cast<const uint8_t *>(&g_counter);
    if (a == 0x200) return reinterpret_cast<const uint8_t *>(&g_phase);
    return nullptr;
}

// the word's values frame by frame: whether the condition held after each
std::vector<int> run(hk::WordCondition c, const std::vector<uint32_t> &values, const std::vector<uint32_t> &phases = {}) {
    std::vector<int> on;
    bool now = false;
    for (size_t i = 0; i < values.size(); i++) {
        g_counter = values[i];
        g_phase = i < phases.size() ? phases[i] : 0;
        bool known;
        now = c.step(now, read, known);
        on.push_back(now);
    }
    return on;
}

}  // namespace

int main() {
    hk::WordCondition c;
    c.address = 0x100;
    // still, then counting (on from its second change), held (off after two still), counting again
    check(run(c, {0, 0, 0, 1, 2, 3, 4, 4, 4, 4, 5, 6}) == std::vector<int>{0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 1},
          "on after two changing frames, off after two still");
    // one change alone (a load) doesn't count
    check(run(c, {0, 7, 7, 7, 7}) == std::vector<int>{0, 0, 0, 0, 0}, "a single change isn't a song");
    // one still frame inside a song keeps it on
    check(run(c, {0, 1, 2, 2, 3, 4}) == std::vector<int>{0, 0, 1, 1, 1, 1}, "one still frame doesn't end it");

    // while_equal: only while the phase holds the value, off at once when it doesn't (and on again
    // at once when it does, the word still changing)
    hk::WordCondition e = c;
    e.gated = true, e.gate = 0x200, e.value = 4;
    check(run(e, {0, 1, 2, 3, 4, 5, 6}, {4, 4, 4, 4, 3, 4, 4}) == std::vector<int>{0, 0, 1, 1, 0, 1, 1}, "while_equal");
    check(run(e, {0, 1, 2, 3, 4}, {3, 3, 3, 3, 3}) == std::vector<int>{0, 0, 0, 0, 0}, "while_equal never holding");

    // a word that can't be read: nothing counted, the state given back
    {
        hk::WordCondition u = c;
        bool known = true;
        g_readable = false;
        check(u.step(true, read, known) && !known, "unreadable: kept, not known");
        g_readable = true;
    }

    // game.toml's [smooth]
    {
        hk::WordCondition p;
        bool has = true;
        std::string err;
        check(hk::smoothgate::parse("id = \"x\"\n[program]\nload = 0x80000000\n", p, has, err) && !has, "no [smooth]: none");
        check(hk::smoothgate::parse("[smooth]\n# a comment\nwhile_changing = 0x80107f30   # the counter\n[board]\nx = 1\n", p, has, err) &&
                  has && p.address == 0x80107f30 && !p.gated,
              "[smooth] while_changing");
        check(hk::smoothgate::parse("[smooth]\nwhile_changing = 256\nwhile_equal = 0x200\nvalue = 4\n", p, has, err) && p.address == 256 &&
                  p.gated && p.gate == 0x200 && p.value == 4,
              "[smooth] while_equal and value");
        check(!hk::smoothgate::parse("[smooth]\nwhile_equal = 0x200\nvalue = 4\n", p, has, err), "while_changing is needed");
        check(!hk::smoothgate::parse("[smooth]\nwhile_changing = 1\nwhile_equal = 2\n", p, has, err), "while_equal needs value");
        check(!hk::smoothgate::parse("[smooth]\nwhile_changin = 1\n", p, has, err), "an unknown key");
        check(!hk::smoothgate::parse("[smooth]\nwhile_changing = \"0x10\"\n", p, has, err), "not a number");
    }

    // the gate: open on every frame without a condition; with one, as the condition, frames counted
    {
        hk::smoothgate::State &s = hk::smoothgate::state();
        check(hk::smoothgate::open(), "no condition: open");
        s.has = true;
        s.cond = c;
        std::vector<int> open;
        for (uint32_t v : {0u, 0u, 1u, 2u, 3u, 3u, 3u}) {
            g_counter = v;
            hk::smoothgate::frame(read, false);
            open.push_back(hk::smoothgate::open());
        }
        hk::smoothgate::frame(read, true);   // a repeated frame isn't counted
        check(open == std::vector<int>{0, 0, 0, 1, 1, 1, 0}, "the gate follows the condition");
        check(s.frames == 7 && s.open_frames == 3, "frames counted");
    }

    // a big-endian machine (DJ Main, Firebeat): while_equal's value is the word as the machine reads it
    {
        hk::smoothgate::State &s = hk::smoothgate::state();
        s = hk::smoothgate::State{};
        s.has = true, s.big_endian = true;
        s.cond.address = 0x100, s.cond.gated = true, s.cond.gate = 0x200, s.cond.value = 1;
        std::vector<int> open;
        const uint32_t be1 = 0x01000000u;   // bytes 00 00 00 01 on a little-endian host
        for (int i = 0; i < 6; i++) {
            g_counter = (uint32_t)i;
            g_phase = i < 4 ? be1 : 1u;      // the last two: 01 00 00 00, the machine's 0x01000000
            hk::smoothgate::frame(read, false);
            open.push_back(hk::smoothgate::open());
        }
        check(open == std::vector<int>{0, 0, 1, 1, 0, 0}, "big-endian while_equal");
        s = hk::smoothgate::State{};
    }

    // the log's lines: each opening and closing with its frame and the word's value, the first 40
    // only, a line once when the word can't be read; the exit line's counts
    {
        hk::smoothgate::State &s = hk::smoothgate::state();
        s = hk::smoothgate::State{};
        s.has = true, s.cond.address = 0x100;
        static std::vector<std::string> said;
        said.clear();
        s.say = [](const char *line) { said.push_back(line); };
        uint64_t f = 100;
        g_readable = true;
        for (int round = 0; round < 30; round++) {   // 30 songs: 60 transitions
            for (int i = 0; i < 4; i++) g_counter = (uint32_t)(round * 10 + i), hk::smoothgate::frame(read, false, f++);
            for (int i = 0; i < 3; i++) hk::smoothgate::frame(read, false, f++);
        }
        check(said.size() == 40, "40 lines of openings and closings, no more");
        check(said[0].find("opens at frame 102") != std::string::npos && said[0].find("0x00000100 = 2)") != std::string::npos,
              "an opening: its frame and the word's value");
        check(said[1].find("closes at frame 105") != std::string::npos, "a closing: its frame");
        check(said[39].find("no more of these lines") != std::string::npos, "the 40th says no more come");
        check(s.opened == 30 && s.closed == 30, "every opening and closing counted");
        g_readable = false;
        for (int i = 0; i < 5; i++) hk::smoothgate::frame(read, false, f++);
        g_readable = true;
        check(said.size() == 41 && said[40].find("can't be read") != std::string::npos && s.unknown_frames == 5,
              "an unreadable word: counted, its one line not held back by the 40");
        const std::string r = hk::smoothgate::report();
        check(r.find("opened 30 times, closed 30") != std::string::npos && r.find("couldn't be read on 5 frames") != std::string::npos,
              "the exit line's counts");
        check(r.find("the word changed on 119 of 215 ") != std::string::npos, "the frames the word changed on (3 in the first song, 4 in each after)");
        s = hk::smoothgate::State{};
        said.clear();
        s.has = true, s.cond.address = 0x100;
        s.say = [](const char *line) { said.push_back(line); };
        g_readable = false;
        hk::smoothgate::frame(read, false, 7);
        hk::smoothgate::frame(read, false, 8);
        g_readable = true;
        check(said.size() == 1 && said[0].find("can't be read (frame 7)") != std::string::npos, "the unreadable word: one line, the first time");
        s = hk::smoothgate::State{};
    }

    // or_changing: a second word, each on and off by the rule by itself, the gate open while either is
    {
        hk::WordCondition a, b;
        bool two = false, has = false;
        std::string err;
        check(hk::smoothgate::parse("[smooth]\nwhile_changing = 0x100\nor_changing = 0x300\n", a, b, two, has, err) && has && two &&
                  a.address == 0x100 && b.address == 0x300 && !b.gated,
              "or_changing read");
        check(hk::smoothgate::parse("[smooth]\nwhile_changing = 0x100\nor_changing = 0x300\nwhile_equal = 0x200\nvalue = 4\n", a, b, two, has,
                                    err) && b.gated && b.gate == 0x200 && b.value == 4,
              "while_equal gates the second word too");
        check(hk::smoothgate::parse("[smooth]\nwhile_changing = 0x100\n", a, b, two, has, err) && !two, "one word: no second");
        check(!hk::smoothgate::parse("[smooth]\nor_changing = 0x300\n", a, b, two, has, err), "or_changing alone: while_changing needed");
        check(!hk::smoothgate::parse("[smooth]\nwhile_changing = 1\nor_changing = x\n", a, b, two, has, err) &&
                  err.find("'or_changing' is a number") != std::string::npos,
              "or_changing not a number");
        check(!hk::smoothgate::parse("[smooth]\nwhile_changing = 1\nor_chang = 2\n", a, b, two, has, err) &&
                  err.find("or_changing") != std::string::npos,
              "an unknown key: the keys listed, or_changing among them");
        hk::WordCondition one;
        check(!hk::smoothgate::parse("[smooth]\nwhile_changing = 1\nor_changing = 2\n", one, has, err), "the one-word reader refuses a second");

        hk::smoothgate::State &s = hk::smoothgate::state();
        s = hk::smoothgate::State{};
        s.has = true;
        hk::smoothgate::parse("[smooth]\nwhile_changing = 0x100\nor_changing = 0x200\n", s.cond, s.cond2, s.two, has, err);
        static std::vector<std::string> said;
        said.clear();
        s.say = [](const char *line) { said.push_back(line); };
        g_readable = true;
        std::vector<int> open;
        uint64_t f = 0;
        // the second word alone moves (a song the first doesn't follow), then both, then the first alone, then neither
        const uint32_t first[] = {0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 7, 7, 7};
        const uint32_t second[] = {0, 1, 2, 3, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 6};
        for (int i = 0; i < 15; i++) {
            g_counter = first[i], g_phase = second[i];
            hk::smoothgate::frame(read, false, f++);
            open.push_back(hk::smoothgate::open());
        }
        check(open == std::vector<int>{0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0}, "either word opens; closed only when neither holds");
        check(s.opened == 1 && s.closed == 1, "one opening, one closing");
        check(said.size() == 2 && said[0].find("opens at frame 2 (by the word at 0x00000200 = 2)") != std::string::npos,
              "the opening line names the word that opened it");
        check(said.size() == 2 && said[1].find("closes at frame 13 (the words at 0x00000100 = 7, 0x00000200 = 6)") != std::string::npos,
              "the closing line gives both words");
        const std::string r = hk::smoothgate::report();
        check(r.find("the word at 0x00000100 changed on 7 of 15") != std::string::npos && r.find("the word at 0x00000200 changed on 6 (last 6)") != std::string::npos,
              "the exit line: each word's frames changed");
        s = hk::smoothgate::State{};
        g_phase = 0;
    }

    // outside songs: locked to the display where that changes the game's speed 0.5 % or less, else
    // kept at its exact speed (no step in the music's speed at a song's ends)
    {
        using hk::smoothgate::exact_outside_songs;
        using hk::smoothgate::lock_change;
        const double bm3 = 1 / 59.94, popn = 1 / 58.49, djmain = 1 / 57.996;
        for (double hz : {60.0, 120.0, 240.0}) {
            check(!exact_outside_songs(bm3, 1 / hz), "beatmania III (59.94 Hz) locked at 60/120/240 Hz");
            check(std::fabs(lock_change(bm3, 1 / hz) - 0.001) < 0.0002, "beatmania III: +0.1 %");
            check(exact_outside_songs(popn, 1 / hz), "Firebeat pop'n (58.49 Hz) kept exact at 60/120/240 Hz");
            check(std::fabs(lock_change(popn, 1 / hz) - 0.0258) < 0.0005, "Firebeat pop'n: +2.6 %");
            check(exact_outside_songs(djmain, 1 / hz), "DJ Main (58.00 Hz) kept exact");
        }
        check(exact_outside_songs(bm3, 1 / 144.0), "59.94 Hz at 144 Hz (2 refreshes: +20 %) kept exact");
        check(!exact_outside_songs(1 / 60.0, 1 / 60.0) && lock_change(1 / 60.0, 1 / 60.0) == 0, "the display's own rate");
        check(exact_outside_songs(1 / 59.6, 1 / 60.0) && !exact_outside_songs(1 / 59.8, 1 / 60.0), "the 0.5 % line");
        check(lock_change(bm3, 0) == 0 && lock_change(0, 1 / 60.0) == 0, "unknown rates: no change");
    }

    if (failures) return 1;
    std::printf("smoothgate: ok\n");
    return 0;
}
