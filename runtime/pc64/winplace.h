// SPDX-License-Identifier: GPL-3.0-or-later
// Where the sub screen's window goes on a PC with one monitor (display.c place_sub): beside HIRAKU's
// window where the work area has room (right, left, below, above: the side that gives the largest
// picture, at least 320 pixels wide), never over it. Pure, tested on the build machine
// (tests/pc/test_winplace.c).
#pragma once

struct pc64_rect { long left, top, right, bottom; };

// WA the work area, H HIRAKU's window, PW x PH the picture's size, FW/FH the frame's extra width and
// height: the window's rectangle in *AT, frame included; 0 when no side has room
static inline int pc64_sub_beside(struct pc64_rect wa, struct pc64_rect h, int pw, int ph, int fw, int fh, struct pc64_rect *at) {
    const struct pc64_rect room[4] = {{h.right, wa.top, wa.right, wa.bottom}, {wa.left, wa.top, h.left, wa.bottom},
                                      {wa.left, h.bottom, wa.right, wa.bottom}, {wa.left, wa.top, wa.right, h.top}};
    int best = -1;
    long bw = 0, bh = 0;
    for (int i = 0; i < 4; i++) {
        long cw = room[i].right - room[i].left - fw, ch = room[i].bottom - room[i].top - fh;
        if (cw <= 0 || ch <= 0) continue;
        if (cw > pw) cw = pw;
        if (ch > ph) ch = ph;
        if (cw * ph > ch * pw) cw = ch * pw / ph;   // the picture's shape
        else ch = cw * ph / pw;
        if (cw >= 320 && cw > bw) best = i, bw = cw, bh = ch;
    }
    if (best < 0) return 0;
    const long w = bw + fw, hh = bh + fh;
    const struct pc64_rect r = room[best];
    // against HIRAKU's window, lined up with its top (or left) edge
    long x = best == 0 ? r.left : best == 1 ? r.right - w : (h.left < wa.left ? wa.left : h.left);
    long y = best >= 2 ? (best == 2 ? r.top : r.bottom - hh) : (h.top < wa.top ? wa.top : h.top);
    if (x + w > wa.right) x = wa.right - w;
    if (y + hh > wa.bottom) y = wa.bottom - hh;
    at->left = x, at->top = y, at->right = x + w, at->bottom = y + hh;
    return 1;
}
