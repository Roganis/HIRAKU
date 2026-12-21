// SPDX-License-Identifier: GPL-3.0-or-later
// The SWP30's LFO block (the XT446's vibrato), HIRAKU's way and MAME's, with no ROM
// (Xt446::lfo_selftest; third_party/mame/README.md, HK_SWP30_LFO): HIRAKU's pitch LFO swings as
// far below the note as above it and MAME's three times as far above, by the same amount from end
// to end; a step with the register's bit 13 turns eight times as fast HIRAKU's way and as the
// plain step MAME's.
#include <cstdio>
#include <string>

#include "dev/xt446.h"

int main() {
    const std::string r = hk::Xt446::lfo_selftest();
    if (!r.empty()) {
        printf("test_swp30_lfo: FAILED: %s\n", r.c_str());
        return 1;
    }
    printf("test_swp30_lfo: the pitch LFO swings around the note, MAME's way sharp; bit 13 is the fast range\n");
    return 0;
}
