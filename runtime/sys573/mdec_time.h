// SPDX-License-Identifier: GPL-3.0-or-later
// How long the PlayStation's MDEC takes to hand a decoded picture out: the time its output DMA
// (channel 1) lasts, in the DMA's 33.8688 MHz clocks. Used by MAME's MDEC and DMA (the HIRAKU
// edits in third_party/mame/hiraku-edits.py: mdec_cpp, dma_cpp) on System 573 and Twinkle.
//
// MAME ends every MDEC-out DMA 26,000 clocks after it starts (0.77 ms), whatever its size. The
// MDEC was designed to decode 9,000 macroblocks a second (a 320x240 picture is 300 of them: 30
// pictures a second at most). A 573 game's opening movie, decoded in slices of 15 macroblocks,
// then takes 15 ms of MDEC a picture in MAME against 33 ms at the design rate, and the game
// (which shows a picture once one is decoded) runs it at 20 pictures a second, not 15: the
// movie ends seconds before its CD music. Default: the design rate; rate 0 (--mame-mdec) is
// MAME's fixed time. The rate is the documented design figure, not measured on a cabinet.
#pragma once
#include <cstdint>

namespace hk::mdec {

constexpr uint32_t MAME_OUT_CLOCKS = 26000;   // MAME's fixed MDEC-out DMA time
constexpr uint32_t DESIGN_RATE = 9000;        // macroblocks (16x16 pixels, six 8x8 blocks) a second
constexpr double DMA_HZ = 33868800.0;         // the DMA timer's clock (psxdma_device::dma_start_timer)

// The decode command's output depth (bits 27-28): 0 4-bit and 1 8-bit give 8x8 monochrome
// blocks, 2 24-bit and 3 15-bit 16x16 colour macroblocks. Words out per unit:
constexpr uint32_t unit_words(uint32_t depth) {
    constexpr uint32_t words[4] = {8, 16, 192, 128};
    return words[depth & 3];
}
// ... and its 8x8 blocks (a monochrome block one, a macroblock six: the time is by blocks)
constexpr uint32_t unit_blocks(uint32_t depth) { return (depth & 3) < 2 ? 1 : 6; }

// The output DMA's time for `words` words at `depth`, at `rate` macroblocks a second (0: MAME's)
constexpr uint32_t out_clocks(uint32_t words, uint32_t depth, uint32_t rate) {
    if (rate == 0) return MAME_OUT_CLOCKS;
    const double blocks = double(words) / unit_words(depth) * unit_blocks(depth);
    const double clocks = blocks * DMA_HZ / (6.0 * rate);
    return clocks < 1 ? 1 : uint32_t(clocks + 0.5);
}

}  // namespace hk::mdec
