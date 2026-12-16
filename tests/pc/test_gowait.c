// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit loader's wait for the go, measured (runtime/pc64/gowait.h): the performance counter as
// hiraku-pc's microseconds, the lateness on one clock and on two clocks apart (the least difference
// taken as their offset), the later of the go given and the wait begun, the 32-bit wrap, the spin
// switch's limits and the spacing's bins
#include "gowait.h"

#include <stdio.h>

static int checks, failed;
#define CHECK(x)                                                                \
    do {                                                                        \
        checks++;                                                               \
        if (!(x)) failed++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
    } while (0)

int main(void) {
    // the counter's microseconds as winpthreads' clock_gettime gives them (10 MHz, and an odd one)
    CHECK(pc64_qpc_us(10000000, 10000000) == 1000000u);
    CHECK(pc64_qpc_us(10000015, 10000000) == 1000001u);
    CHECK(pc64_qpc_us(3579545LL * 7 + 3579, 3579545) == 7000999u);
    CHECK(pc64_qpc_us(5, 0) == 0);
    const int64_t big = (int64_t)10000000 * 86400 * 30;   // 30 days: no overflow, the low 32 bits
    CHECK(pc64_qpc_us(big, 10000000) == (uint32_t)(86400ull * 30 * 1000000));

    // one clock: the go given at 1,000,000, the wait begun before it, seen 12 ms later
    struct pc64_go_clock c = {0};
    CHECK(pc64_go_late(&c, 1012000, 995000, 1000000) == 12000);
    CHECK(c.mode == PC64_CLOCK_SAME);
    // the go given before the wait began: counted from the wait's start
    CHECK(pc64_go_late(&c, 2003000, 2001000, 1990000) == 2000);
    // seen "before" it was given (a microsecond's rounding): 0
    CHECK(pc64_go_late(&c, 2999999, 2990000, 3000000) == 0);
    // across the 32-bit wrap
    CHECK(pc64_go_late(&c, 0x00001000u, 0xfffff000u, 0xfffffc18u) == 0x1000u + 0x3e8u);

    // two clocks apart (Wine: 5 s), the first go seen at once: its difference the offset
    struct pc64_go_clock w = {0};
    const uint32_t off = 5000000;
    CHECK(pc64_go_late(&w, 1000300 + off, 990000 + off, 1000000) == 0);
    CHECK(w.mode == PC64_CLOCK_APART && w.first == 5000300);
    CHECK(pc64_go_late(&w, 2000100 + off, 1990000 + off, 2000000) == 0);   // (a lesser difference: the offset now)
    CHECK(w.off == 5000100);
    CHECK(pc64_go_late(&w, 3020100 + off, 2990000 + off, 3000000) == 20000);
    // an offset the other way (the loader's clock behind)
    struct pc64_go_clock b = {0};
    CHECK(pc64_go_late(&b, 1000000 - 7000000u, 990000 - 7000000u, 1000000) == 0);
    CHECK(b.mode == PC64_CLOCK_APART);
    CHECK(pc64_go_late(&b, 2015000 - 7000000u, 1990000 - 7000000u, 2000000) == 15000);

    // HK_PC64_GO_SPIN_MS
    CHECK(pc64_go_spin_ms(NULL) == 0);
    CHECK(pc64_go_spin_ms("") == 0);
    CHECK(pc64_go_spin_ms("3") == 3);
    CHECK(pc64_go_spin_ms("20") == 8);
    CHECK(pc64_go_spin_ms("-1") == 0);
    // the lines' limit
    CHECK(pc64_late_lines_max(NULL) == 300);
    CHECK(pc64_late_lines_max("1") == 20000);
    // the diagnostics' thresholds: off by default, on by their own switch or HK_LOG_ALL_SLOW=1
    CHECK(pc64_diag_ms(NULL, NULL, 80) == 0);
    CHECK(pc64_diag_ms("", "", 80) == 0);
    CHECK(pc64_diag_ms(NULL, "0", 80) == 0);
    CHECK(pc64_diag_ms(NULL, "1", 80) == 80);
    CHECK(pc64_diag_ms(NULL, "1", 8) == 8);
    CHECK(pc64_diag_ms("", "1", 8) == 8);   // (an empty switch: as not set)
    CHECK(pc64_diag_ms("120", NULL, 80) == 120);
    CHECK(pc64_diag_ms("8", NULL, 8) == 8);
    CHECK(pc64_diag_ms("0.5", NULL, 8) == 0.5);
    CHECK(pc64_diag_ms("30", "1", 80) == 30);   // (the switch's own number first)
    CHECK(pc64_diag_ms("0", "1", 80) == 0);     // (=0 keeps it off)
    CHECK(pc64_diag_ms("-5", "1", 8) == 0);
    CHECK(pc64_diag_ms("x", NULL, 80) == 0);
    // the spacing's bins (hiraku-pc's)
    CHECK(pc64_gap_bin(0.5) == 0);
    CHECK(pc64_gap_bin(2.8) == 3);
    CHECK(pc64_gap_bin(5.6) == 7);
    CHECK(pc64_gap_bin(25) == PC64_GAP_BINS - 1);
    CHECK(pc64_gap_names[3][0] == '2');

    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
