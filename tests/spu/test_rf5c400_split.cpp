// SPDX-License-Identifier: GPL-3.0-or-later
// The RF5C400's render_split (runtime/dev/rf5c400.h: the voices in two parts, for the sound's
// per-part volume in spu.cpp): two chips given the same register writes over a made-up wave
// memory, one rendered plain, the other split by a mask. The two parts summed are the plain render
// to float rounding (the sums are taken in another order: checked to 1e-6 of full scale); a mask of
// none or of every voice is the plain render exactly; each voice's state advances once (the chips
// stay together over many blocks, through key-ons, releases and loops); voice() reads the addresses.
//
//   test_rf5c400_split      exit 0 when all hold
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

#include "dev/rf5c400.h"

namespace {

int failed = 0;
void check(bool ok, const std::string &what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what.c_str());
    failed += !ok;
}

std::vector<uint16_t> g_wave(0x40000);

void attach(hk::Rf5c400 &c) {
    c.read_word = [](uint32_t w) { return g_wave[w % g_wave.size()]; };
    c.write_word = [](uint32_t w, uint16_t v) { g_wave[w % g_wave.size()] = v; };
}

// a voice's registers (made-up values): start/end/loop in words, the rest as the chip has them
void voice(hk::Rf5c400 &c, int ch, uint32_t start, uint32_t end, uint32_t loop, uint16_t freq, uint16_t pan, uint16_t fx,
           uint16_t vol, uint16_t attack, uint16_t decay, uint16_t release) {
    const uint32_t o = 0x400 + 32 * (uint32_t)ch;
    c.write(o + 0x00, (uint16_t)((start >> 8) & 0xff00));
    c.write(o + 0x01, (uint16_t)start);
    c.write(o + 0x02, freq);
    c.write(o + 0x03, (uint16_t)end);
    c.write(o + 0x04, (uint16_t)(((loop >> 8) & 0xff00) | ((end >> 16) & 0xff)));
    c.write(o + 0x05, (uint16_t)loop);
    c.write(o + 0x06, pan);
    c.write(o + 0x07, fx);
    c.write(o + 0x08, vol);
    c.write(o + 0x09, attack);
    c.write(o + 0x0c, decay);
    c.write(o + 0x0e, release);
}

}  // namespace

int main() {
    uint32_t x = 12345;   // made-up samples (sign-magnitude words, any bits)
    for (uint16_t &w : g_wave) x = x * 1103515245u + 12345u, w = (uint16_t)(x >> 8);

    hk::Rf5c400 plain, split, none, all;
    hk::Rf5c400 *chips[] = {&plain, &split, &none, &all};
    for (hk::Rf5c400 *c : chips) attach(*c);

    // writes to all four alike: a stream-like pair (loop longer than the voice), one-shot samples (loop 7),
    // a looped one, 8-bit types, effect sends, envelopes
    auto setup = [&](hk::Rf5c400 &c, int step) {
        if (step == 0) {
            voice(c, 30, 0x8000, 0xffff, 0x9ffffe, 0x7000, 0x4700, 0xe0e0, 0x0002, 0x0100, 0x0100, 0x0100);
            voice(c, 31, 0x8001, 0xffff, 0x9ffffe, 0x7000, 0x0047, 0xe0e0, 0x0002, 0x0100, 0x0100, 0x0100);
            voice(c, 9, 0x1000, 0x2fff, 7, 0x5000, 0x0808, 0x2020, 0x000f, 0x0100, 0x0100, 0x0100);
            voice(c, 10, 0x3000, 0x37ff, 0x700, 0x3e34, 0x1000, 0x0010, 0x0040, 0x2000, 0x3000, 0x2000);
            voice(c, 11, 0x20000, 0x2ffff, 7, 0x355c, 0x0808, 0xe0e0, 0x4005, 0x0100, 0x0100, 0x0100);   // (8-bit low)
            for (int ch : {30, 31, 9, 10, 11}) c.write(1, (uint16_t)(0x60 | ch));
        } else if (step == 1) {
            c.write(1, 0x40 | 10);   // a release
            voice(c, 12, 0x5000, 0x5fff, 7, 0x6000, 0x0000, 0x4747, 0x8010, 0x0100, 0x0100, 0x0100);   // (8-bit high)
            c.write(1, 0x60 | 12);
        } else if (step == 2) {
            c.write(1, 0x60 | 9);    // a key-on again over a sounding voice
            c.write(1, 0x00 | 11);   // a stop
        }
    };
    const uint32_t mask = 1u << 30 | 1u << 31 | 1u << 12;   // (made-up parts: three voices against the rest)
    const int N = 1000;
    std::vector<float> a(4 * N), r(4 * N), m(4 * N), nr(4 * N), nm(4 * N), ar(4 * N), am(4 * N);
    double worst = 0, peak = 0;
    bool none_exact = true, all_exact = true;
    for (int block = 0; block < 60; block++) {
        if (block == 0 || block == 20 || block == 40)
            for (hk::Rf5c400 *c : chips) setup(*c, block / 20);
        const int n = 1 + (block * 37) % N;   // blocks of many sizes
        plain.render(a.data(), n);
        split.render_split(r.data(), m.data(), n, mask);
        none.render_split(nr.data(), nm.data(), n, 0);
        all.render_split(ar.data(), am.data(), n, 0xffffffffu);
        for (int k = 0; k < 4 * n; k++) {
            worst = std::max(worst, std::fabs((double)a[k] - ((double)r[k] + (double)m[k])));
            peak = std::max(peak, (double)std::fabs(a[k]));
            none_exact &= nr[k] == a[k] && nm[k] == 0.0f;
            all_exact &= am[k] == a[k] && ar[k] == 0.0f;
        }
    }
    // the split chips are still where the plain one is: one more block alike
    plain.render(a.data(), N);
    split.render_split(r.data(), m.data(), N, mask);
    bool together = true, masked_sounds = false;
    for (int k = 0; k < 4 * N; k++) {
        together &= std::fabs((double)a[k] - ((double)r[k] + (double)m[k])) <= 1e-6;
        masked_sounds |= m[k] != 0.0f;
    }

    check(peak > 0.05, "the made-up voices sound (peak " + std::to_string(peak) + ")");
    check(worst <= 1e-6, "rest + masked = the plain render to 1e-6 (largest difference " + std::to_string(worst * 1e9) + "e-9" + ")");
    check(none_exact, "a mask of no voice: rest is the plain render exactly, masked silent");
    check(all_exact, "a mask of every voice: masked is the plain render exactly, rest silent");
    check(together && masked_sounds, "after 60 blocks the split chip is where the plain one is (each voice's state advanced once)");

    const hk::Rf5c400::Voice v = plain.voice(30), w = plain.voice(9);
    check(v.start == 0x8000 && v.end == 0xffff && v.loop == 0x9ffffe && w.start == 0x1000 && w.end == 0x2fff && w.loop == 7,
          "voice(): start, end and loop as written");
    printf("%s\n", failed ? "FAILED" : "all ok");
    return failed ? 1 : 0;
}
