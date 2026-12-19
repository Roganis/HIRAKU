// SPDX-License-Identifier: GPL-3.0-or-later
// The Direct3D 8 games' texture capabilities as the cabinet's card said (runtime/pc/texcaps.h): a
// card that takes any size is told to round to powers of two (other sizes allowed under conditions),
// one that already asks for powers of two is told what it says, and every other bit is kept
#include "texcaps.h"

#include <stdio.h>

static int checks, failed;
#define CHECK(x)                                                                \
    do {                                                                        \
        checks++;                                                               \
        if (!(x)) failed++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
    } while (0)

// what the games' D3DX 8 makes of a side with these capabilities: rounded up when the POW2 bit is set
static uint32_t d3dx_side(uint32_t caps, uint32_t n) {
    if (!(caps & HK_TEXCAPS_POW2)) return n;
    uint32_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

int main(void) {
    const uint32_t any_size = 0x1ec85;   // a card of today under Wine: neither bit
    const uint32_t c = hk_cabinet_texture_caps(any_size);
    CHECK(c == (any_size | HK_TEXCAPS_POW2 | HK_TEXCAPS_NONPOW2CONDITIONAL));
    CHECK((c & ~(HK_TEXCAPS_POW2 | HK_TEXCAPS_NONPOW2CONDITIONAL)) == any_size);
    // the movie's texture: 304x416 asked, 512x512 made (the size the games' coordinates are for)
    CHECK(d3dx_side(any_size, 304) == 304 && d3dx_side(c, 304) == 512 && d3dx_side(c, 416) == 512);
    CHECK(d3dx_side(c, 256) == 256 && d3dx_side(c, 1) == 1);
    // a card that asks for powers of two already: as it says, with or without the conditional bit
    CHECK(hk_cabinet_texture_caps(0x1ec87) == 0x1ec87);
    CHECK(hk_cabinet_texture_caps(0x1ed87) == 0x1ed87);
    CHECK(hk_cabinet_texture_caps(HK_TEXCAPS_POW2) == HK_TEXCAPS_POW2);
    // the conditional bit alone (no rule without POW2): POW2 added
    CHECK(hk_cabinet_texture_caps(HK_TEXCAPS_NONPOW2CONDITIONAL) == (HK_TEXCAPS_POW2 | HK_TEXCAPS_NONPOW2CONDITIONAL));
    CHECK(hk_cabinet_texture_caps(0) == (HK_TEXCAPS_POW2 | HK_TEXCAPS_NONPOW2CONDITIONAL));
    // the same answer asked twice (both ways in: Direct3D's and the device's)
    CHECK(hk_cabinet_texture_caps(c) == c);
    printf("test_texcaps: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
