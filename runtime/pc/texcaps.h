// SPDX-License-Identifier: GPL-3.0-or-later
// The texture sizes the Direct3D 8 games' graphics card took (beatmania IIDX 9th style to 13
// DistorteD; d3d8.c). Those cabinets' cards made textures in powers of two only (any other size
// under conditions: one level, clamped), and said so in the device's capabilities. The D3DX 8
// library built into the games reads that bit: with it, D3DXCreateTexture rounds each side up (a
// 304x416 movie gets a 512x512 texture); without it, the size asked. The games draw their movies
// with texture coordinates for the rounded texture (304x416: 0..304/512, 0..416/512), so on a card
// of today, which takes any size, the movies showed zoomed in, part of the picture cut off. The
// games are told what the cabinet's card said; a card that asks for powers of two already is told
// what it says.
#ifndef HK_PC_TEXCAPS_H
#define HK_PC_TEXCAPS_H

#include <stdint.h>

#define HK_TEXCAPS_POW2 0x00000002u                 // D3DPTEXTURECAPS_POW2
#define HK_TEXCAPS_NONPOW2CONDITIONAL 0x00000100u   // D3DPTEXTURECAPS_NONPOW2CONDITIONAL

static inline uint32_t hk_cabinet_texture_caps(uint32_t caps) {
    if (caps & HK_TEXCAPS_POW2) return caps;
    return caps | HK_TEXCAPS_POW2 | HK_TEXCAPS_NONPOW2CONDITIONAL;
}

#endif
