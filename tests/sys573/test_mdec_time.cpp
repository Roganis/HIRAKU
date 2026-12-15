// SPDX-License-Identifier: GPL-3.0-or-later
// The MDEC's output time (runtime/sys573/mdec_time.h): MAME's fixed 26,000 clocks at rate 0, and
// at a rate, a transfer's time by its macroblocks (16x16 colour, six 8x8 blocks) or monochrome
// blocks (one), worked out here from the design rate's own numbers.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "sys573/mdec_time.h"

using namespace hk::mdec;

namespace {

int g_bad = 0;

void expect(const char *what, uint32_t got, uint32_t want) {
    if (got != want) {
        fprintf(stderr, "%s: %u clocks, expected %u\n", what, got, want);
        g_bad++;
    }
}

// the clocks for `blocks` 8x8 blocks at `rate` macroblocks a second, rounded to the nearest
uint32_t by_blocks(double blocks, double rate) { return (uint32_t)std::lround(blocks * 33868800.0 / (6.0 * rate)); }

}  // namespace

int main() {
    // MAME's (rate 0): the same for any size and depth
    for (uint32_t depth = 0; depth < 4; depth++)
        for (uint32_t words : {0u, 8u, 128u, 1920u, 2880u, 65536u})
            expect("MAME's time", out_clocks(words, depth, 0), MAME_OUT_CLOCKS);
    expect("MAME's constant", MAME_OUT_CLOCKS, 26000);

    // one macroblock at the design rate: 33,868,800 / 9,000 = 3,763.2 clocks
    expect("one 15-bit macroblock", out_clocks(128, 3, DESIGN_RATE), 3763);
    expect("one 24-bit macroblock", out_clocks(192, 2, DESIGN_RATE), 3763);
    // a 16-pixel column of a 320x240 picture (15 macroblocks), as DDR's movies hand it out
    expect("15 macroblocks, 15-bit", out_clocks(15 * 128, 3, DESIGN_RATE), 56448);
    expect("15 macroblocks, 24-bit", out_clocks(15 * 192, 2, DESIGN_RATE), 56448);
    // a whole 320x240 picture's 300 macroblocks: 1/30 s
    expect("a 320x240 picture", out_clocks(300 * 128, 3, DESIGN_RATE), 1128960);
    // monochrome: an 8x8 block is a sixth of a macroblock's time (4-bit 8 words, 8-bit 16)
    expect("one 4-bit block", out_clocks(8, 0, DESIGN_RATE), 627);
    expect("one 8-bit block", out_clocks(16, 1, DESIGN_RATE), 627);
    expect("six 8-bit blocks", out_clocks(96, 1, DESIGN_RATE), 3763);
    // other rates, against the arithmetic done here
    for (uint32_t rate : {1000u, 9000u, 12600u, 20000u}) {
        expect("120 15-bit macroblocks", out_clocks(120 * 128, 3, rate), by_blocks(120 * 6, rate));
        expect("40 24-bit macroblocks", out_clocks(40 * 192, 2, rate), by_blocks(40 * 6, rate));
        expect("100 4-bit blocks", out_clocks(800, 0, rate), by_blocks(100, rate));
    }
    // the depth comes from bits 27-28 alone; part of a unit counts as its part; nothing still takes a clock
    expect("depth bits masked", out_clocks(128, 3 + 4, DESIGN_RATE), 3763);
    expect("half a macroblock", out_clocks(64, 3, DESIGN_RATE), 1882);
    expect("no words", out_clocks(0, 3, DESIGN_RATE), 1);

    if (g_bad) return 1;
    printf("mdec_time: ok\n");
    return 0;
}
