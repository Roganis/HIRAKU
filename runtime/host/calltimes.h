// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// How long a kind of call took, run-long, in a fixed space: calls, the total, the longest, and a
// histogram of the times on a log scale (4 steps an octave, from 1 us: each step ~19 % wider than the
// one before), from which a percentile is read to within its step. Adding a call is a few additions,
// no allocation: mods' scripts' callbacks (host/modscript.cpp), each timed by prof::ticks().
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace hk {

struct CallTimes {
    static constexpr int STEPS = 4;                     // a bucket's width: 2^(1/4)
    static constexpr int NB = 2 + 24 * STEPS;           // [0] under 1 us, then 1 us to 2^24 us (16.8 s), the last all over
    uint64_t calls = 0;
    double total_ns = 0, max_ns = 0;
    uint32_t hist[NB] = {};

    // the bucket of a time in ns
    static int bucket(double ns) {
        if (!(ns >= 1000.0)) return 0;
        const int b = 1 + (int)std::floor(std::log2(ns / 1000.0) * STEPS);
        return std::min(b, NB - 1);
    }
    // ... and the time its bucket ends at (ns): what a percentile in it is said as ("under")
    static double bucket_end(int b) { return b <= 0 ? 1000.0 : 1000.0 * std::exp2((double)b / STEPS); }

    void add(double ns) {
        calls++;
        total_ns += ns;
        max_ns = std::max(max_ns, ns);
        hist[bucket(ns)]++;
    }
    double mean_ns() const { return calls ? total_ns / (double)calls : 0.0; }
    // the q-th part of the calls (0.99: p99) took at most this, to within a bucket (never over the longest)
    double percentile_ns(double q) const {
        if (!calls) return 0;
        const uint64_t want = (uint64_t)std::ceil(q * (double)calls);
        uint64_t n = 0;
        for (int b = 0; b < NB; b++)
            if ((n += hist[b]) >= want) return std::min(bucket_end(b), max_ns);
        return max_ns;
    }
};

}  // namespace hk
