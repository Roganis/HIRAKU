// SPDX-License-Identifier: GPL-3.0-or-later
// The sub screen's window on one monitor (runtime/pc64/winplace.h): beside HIRAKU's window, never
// over it; the VM's case (HIRAKU's window 656x519 at 312,105 on a 1280x800 work area) and others
#include "winplace.h"

#include <stdio.h>

static int checks, failed;
#define CHECK(c)                                                                     \
    do {                                                                             \
        checks++;                                                                    \
        if (!(c)) failed++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
    } while (0)
static int overlap(struct pc64_rect a, struct pc64_rect b) { return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom; }
static int inside(struct pc64_rect a, struct pc64_rect wa) { return a.left >= wa.left && a.top >= wa.top && a.right <= wa.right && a.bottom <= wa.bottom; }

int main(void) {
    const int fw = 16, fh = 39;   // (a Windows 11 frame)
    struct pc64_rect at;
    // the VM: 1280x800 (work area 1280x752), HIRAKU's window at 312,105 656x519
    struct pc64_rect wa = {0, 0, 1280, 752}, h = {312, 105, 968, 624};
    CHECK(!pc64_sub_beside(wa, h, 1280, 720, fw, fh, &at));   // no side has 320 pixels: behind it then
    // a 1920x1080 desktop, HIRAKU's window 1280x720 in the left: to its right
    wa = (struct pc64_rect){0, 0, 1920, 1040}, h = (struct pc64_rect){0, 0, 1296, 759};
    CHECK(pc64_sub_beside(wa, h, 1280, 720, fw, fh, &at));
    CHECK(!overlap(at, h) && inside(at, wa) && at.left == h.right && at.top == h.top);
    CHECK((at.right - at.left - fw) * 720 == (at.bottom - at.top - fh) * 1280 || (at.right - at.left - fw) - (at.bottom - at.top - fh) * 1280 / 720 <= 1);
    CHECK(at.right - at.left - fw >= 320);
    // centred on a wide screen: the wider side
    wa = (struct pc64_rect){0, 0, 2560, 1400}, h = (struct pc64_rect){400, 300, 1696, 1059};
    CHECK(pc64_sub_beside(wa, h, 1280, 720, fw, fh, &at) && !overlap(at, h) && inside(at, wa) && at.left >= h.right);
    // a window filling the screen: none
    h = (struct pc64_rect){0, 0, 2560, 1400};
    CHECK(!pc64_sub_beside(wa, h, 1280, 720, fw, fh, &at));
    // room only below
    wa = (struct pc64_rect){0, 0, 1600, 1200}, h = (struct pc64_rect){0, 0, 1600, 600};
    CHECK(pc64_sub_beside(wa, h, 1280, 800, fw, fh, &at) && !overlap(at, h) && inside(at, wa) && at.top == h.bottom);
    // a second monitor's coordinates (negative): beside, inside
    wa = (struct pc64_rect){-1920, 0, 0, 1040}, h = (struct pc64_rect){-1920, 100, -1000, 700};
    CHECK(pc64_sub_beside(wa, h, 1280, 720, fw, fh, &at) && !overlap(at, h) && inside(at, wa));
    printf("test_winplace: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
