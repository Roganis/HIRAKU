// SPDX-License-Identifier: GPL-3.0-or-later
// host/directsound.h: the direct path's ring from its thread to the main thread, and its steering.
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

#include "host/directsound.h"

using hk::host::DirectSteer;
using hk::host::SampleRing;

static int g_failed = 0;
#define CHECK(what, ok) \
    do { \
        if (!(ok)) printf("FAILED: %s (line %d)\n", what, __LINE__), g_failed++; \
    } while (0)

int main() {
    {   // in order across the ring's end, and only what fits
        SampleRing r(8);
        float in[2 * 6], out[2 * 8];
        for (int i = 0; i < 12; i++) in[i] = (float)i;
        CHECK("six in", r.push(in, 6) == 6);
        CHECK("four out", r.pop(out, 4) == 4 && out[0] == 0 && out[7] == 7);
        CHECK("six more, across the end", r.push(in, 6) == 6 && r.size() == 8);
        CHECK("full: none more", r.push(in, 1) == 0);
        CHECK("all out", r.pop(out, 8) == 8);
        bool same = out[0] == 8 && out[3] == 11;   // the first push's last two frames
        for (int i = 0; i < 12; i++) same = same && out[4 + i] == (float)i;
        CHECK("in order", same);
        CHECK("empty", r.pop(out, 8) == 0 && r.size() == 0);
    }
    {   // one thread to another: every frame, in order, none twice (blocks of 132, as the loader's)
        SampleRing r(1024);
        const int total = 2'000'000;
        std::thread producer([&] {
            std::vector<float> b(2 * 132);
            for (int at = 0; at < total;) {
                const int n = std::min(132, total - at);
                for (int i = 0; i < n; i++) b[2 * i] = (float)(at + i), b[2 * i + 1] = -(float)(at + i);
                for (int done = 0; done < n;) done += (int)r.push(b.data() + 2 * done, (uint32_t)(n - done));
                at += n;
            }
        });
        std::vector<float> b(2 * 500);
        int expect = 0;
        bool ok = true;
        while (expect < total) {
            const uint32_t n = r.pop(b.data(), 500);
            for (uint32_t i = 0; i < n; i++, expect++)
                ok = ok && b[2 * i] == (float)expect && b[2 * i + 1] == -(float)expect;
        }
        producer.join();
        CHECK("across threads, in order", ok && r.size() == 0);
    }
    {   // the steering: a card 0.2 % fast against the PC's clock, a queue starting at 10 ms: the queue
        // settles at its target and the learnt part takes the difference up
        DirectSteer s;
        s.target_ms = 4;
        double q = 10, ratio = 1;
        const double dt = 1000.0 / 60, card = 1.002;
        for (int k = 0; k < 60 * 120; k++) {
            q += dt - dt * ratio * card;   // the loader's sound in, the card's pull out (faster by the ratio)
            const DirectSteer::Out o = s.step(q);
            CHECK("never reset", !o.reset);
            ratio = o.ratio;
        }
        CHECK("queue at its target", std::fabs(q - 4) < 0.1);
        CHECK("the difference learnt", std::fabs(s.learnt - (1 / card - 1)) < 0.0003);
    }
    {   // far too long: back at once
        DirectSteer s;
        s.target_ms = 4;
        CHECK("far too long", s.step(17).reset);
        CHECK("long, not far too long", !s.step(15).reset);
    }
    if (!g_failed) printf("directsound: all good\n");
    return g_failed ? 1 : 0;
}
