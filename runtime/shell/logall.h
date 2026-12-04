// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// HK_LOG_ALL_SLOW=1 (a test switch, docs/PLAY-NOTES.md): a run's log places every hold-up, not only
// its first ones. Without it the log keeps to its usual few: the "slow frame" lines (host/statsview.cpp)
// one in five seconds and forty a run, the PC games' "the game's hold-ups" at exit (pc/core.cpp) the
// first 400 kept and 60 written. A cabinet's lag in a song 8 minutes into a 13-minute run was past
// both (2026-12). With it: every slow frame after the first ten seconds gets its line and every
// hold-up is kept and written, up to kMost of each, so a run that goes wrong can't fill a disk (some
// 20,000 lines of about 250 characters: 5 MB at the most for each).
#include <cstdlib>
#include <cstring>

namespace hk::logall {

constexpr int kMost = 20000;

inline bool on() {
    static const bool v = [] {
        const char *e = std::getenv("HK_LOG_ALL_SLOW");
        return e && std::strcmp(e, "1") == 0;
    }();
    return v;
}

}  // namespace hk::logall
