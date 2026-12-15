// SPDX-License-Identifier: GPL-3.0-or-later
// The 16-segment ticker's text out of the BI2A board's outputs (runtime/pc64/ticker.h: the 64-bit PC
// beatmania IIDX in the older cabinet's mode): the 9 bytes at 0x17-0x1f as they are, nothing from a
// packet too short to hold them, the lamps' bytes around them left out; and the log's form of it
#include "ticker.h"

#include <stdio.h>

static int checks, failed;
#define CHECK(x)                                                                \
    do {                                                                        \
        checks++;                                                               \
        if (!(x)) failed++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
    } while (0)

int main(void) {
    uint8_t o[0x30];
    for (int i = 0; i < 0x30; i++) o[i] = 0x80;   // every lamp lit around it
    memcpy(o + 0x17, "TICKER 33", 9);
    char t[PC64_TICKER_LEN] = {0};
    CHECK(pc64_ticker_from_outputs(o, sizeof o, t) && !memcmp(t, "TICKER 33", 9));
    // the bytes as they are: lower case, a NUL inside, beyond ASCII
    const uint8_t odd[9] = {'a', 'b', 0, ' ', 0x7f, 0x80, 0xff, '"', '\\'};
    memcpy(o + 0x17, odd, 9);
    CHECK(pc64_ticker_from_outputs(o, sizeof o, t) && !memcmp(t, odd, 9));
    char s[4 * PC64_TICKER_LEN + 1];
    pc64_ticker_said(t, s);
    CHECK(!strcmp(s, "ab\\x00 \\x7f\\x80\\xff\\x22\\x5c"));
    memcpy(o + 0x17, "WELCOME  ", 9);
    pc64_ticker_from_outputs(o, sizeof o, t);
    pc64_ticker_said(t, s);
    CHECK(!strcmp(s, "WELCOME  "));
    // just long enough (0x20 bytes), and one short: nothing taken
    memcpy(t, "UNCHANGED", 9);
    CHECK(!pc64_ticker_from_outputs(o, 0x1f, t) && !memcmp(t, "UNCHANGED", 9));
    CHECK(!pc64_ticker_from_outputs(NULL, 0x30, t));
    CHECK(pc64_ticker_from_outputs(o, 0x20, t) && !memcmp(t, "WELCOME  ", 9));
    printf("test_ticker: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
