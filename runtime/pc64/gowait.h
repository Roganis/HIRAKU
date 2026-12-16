// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit loader's wait for hiraku-pc's go, measured (link.c, link.h v21): how long after the go
// was given the loader saw it, on hiraku-pc's clock. On Windows hiraku-pc's steady clock is the
// performance counter's (libstdc++'s clock_gettime(CLOCK_MONOTONIC), winpthreads': the counter's
// seconds and their part), so the loader turns its own counter into the same microseconds. Under
// Wine hiraku-pc is a Linux program on CLOCK_MONOTONIC and Wine's counter isn't that clock: the
// first go tells which it is, and when the two are apart the least difference seen stands for their
// offset (a go seen at once). Pure, so it's tested on the build machine (tests/pc/test_gowait.c).
#pragma once
#include <stdint.h>
#include <stdlib.h>

// A performance counter reading `q` (frequency `f`) as hiraku-pc's link times: microseconds, the low 32 bits
static inline uint32_t pc64_qpc_us(int64_t q, int64_t f) {
    return f > 0 ? (uint32_t)((uint64_t)(q / f) * 1000000u + (uint64_t)(q % f) * 1000000u / (uint64_t)f) : 0;
}

enum { PC64_CLOCK_UNKNOWN = 0, PC64_CLOCK_SAME = 1, PC64_CLOCK_APART = 2 };
struct pc64_go_clock {
    int mode;      // PC64_CLOCK_*
    int32_t off;   // (APART) the least of (go seen, the loader's clock) - (go given, hiraku-pc's) so far
    int32_t first; // the first go's difference (the log says it)
};

// How long after the later of the go given (`go`, hiraku-pc's microseconds: link go_host_us) and the
// wait's start (`begun`) the loader saw it (`seen`; both the loader's: pc64_qpc_us), in microseconds,
// never below 0. The first call decides whether the clocks are one (the first go seen within -2 ms
// to 1 s of its giving)
static inline uint32_t pc64_go_late(struct pc64_go_clock *c, uint32_t seen, uint32_t begun, uint32_t go) {
    const int32_t d = (int32_t)(seen - go);
    if (c->mode == PC64_CLOCK_UNKNOWN) {
        c->mode = d >= -2000 && d <= 1000000 ? PC64_CLOCK_SAME : PC64_CLOCK_APART;
        c->off = c->first = d;
    } else if (c->mode == PC64_CLOCK_APART && d < c->off) {
        c->off = d;
    }
    const uint32_t off = c->mode == PC64_CLOCK_SAME ? 0 : (uint32_t)c->off;
    const uint32_t b = begun - off, s = seen - off;   // (on hiraku-pc's clock)
    const uint32_t from = (int32_t)(b - go) > 0 ? b : go;
    const int32_t late = (int32_t)(s - from);
    return late > 0 ? (uint32_t)late : 0;
}

// HK_PC64_GO_SPIN_MS: milliseconds of polling before the event wait, 0-8
static inline int pc64_go_spin_ms(const char *v) {
    const int n = v && *v ? atoi(v) : 0;
    return n < 0 ? 0 : n > 8 ? 8 : n;
}

// The lines' limit (HK_LOG_ALL_SLOW=1: hiraku-pc's switch for a long session)
static inline unsigned pc64_late_lines_max(const char *all) { return all && *all == '1' ? 20000u : 300u; }

// A diagnostic's threshold in ms, 0: off (the hold-ups' HK_PC64_HOLDUP_MS, the slow frames'
// HK_PC64_SLOW_MS: `v`). Off by default; its own switch's number when set (0 or less: off), else
// `dflt` with HK_LOG_ALL_SLOW=1 (`all`)
static inline double pc64_diag_ms(const char *v, const char *all, double dflt) {
    if (v && *v) {
        const double n = atof(v);
        return n > 0 ? n : 0;
    }
    return all && *all == '1' ? dflt : 0;
}

// The time from one to the next, in the bins hiraku-pc's exit line uses (runtime/pc/core.cpp gap_bin)
enum { PC64_GAP_BINS = 12 };
static inline int pc64_gap_bin(double s) {
    static const double edge[PC64_GAP_BINS - 1] = {1, 2, 2.5, 3, 3.5, 5, 5.5, 6, 8, 10, 20};
    int i = 0;
    while (i < PC64_GAP_BINS - 1 && s >= edge[i]) i++;
    return i;
}
static const char *const pc64_gap_names[PC64_GAP_BINS] = {"<1", "1-2", "2-2.5", "2.5-3", "3-3.5", "3.5-5",
                                                          "5-5.5", "5.5-6", "6-8", "8-10", "10-20", "20+"};
