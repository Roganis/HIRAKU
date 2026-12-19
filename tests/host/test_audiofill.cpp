// SPDX-License-Identifier: GPL-3.0-or-later
// host/audiofill.h: display sync's steering of the sound queue, against a simulated queue - a game at
// 60 frames a second on a 120 Hz display (2 refreshes a frame), each frame's sound made in a burst of
// 3 ms in eight chunks, a device taking 128-frame buffers at 48 kHz, the grid rejoined as pacing.cpp's
// frame() rejoins it after a burst that starts late by more than half the frame's refreshes.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "host/audiofill.h"

using hk::host::QueueSteer;

static int g_failed = 0;
#define CHECK(what, ok) \
    do { \
        if (!(ok)) printf("FAILED: %s (line %d)\n", what, __LINE__), g_failed++; \
    } while (0)

struct Sim {
    // the machine
    static constexpr int RATE = 48000, PERIOD = 800, REFRESH = 400, WORK = 144, CHUNKS = 8, SETTLE = 12000;
    int device = 128;               // the device's buffer (frames)
    double target_ms = 24;
    QueueSteer::Rule rule = QueueSteer::Rule::needed;
    bool own_clock = false;
    std::function<int(int)> late;   // frame -> how late its burst starts (frames at 48 kHz)
    std::function<double(int)> lost;   // frame -> sound taken out of the queue at its start (ms; a test's shortcut)
    // what it gives
    struct Fill {
        int frame;
        double low_ms, silence_ms;
        uint64_t shorts;
        QueueSteer::Why why;
    };
    std::vector<Fill> fills;
    std::vector<double> lows;   // each frame's least reading (ms), -1: none
    uint64_t shorts = 0, shorts_after_settle = 0;
    std::vector<int> short_frames;   // the frame each short pull after the settling came in
    double silence_ms = 0;
    QueueSteer steer;

    void run(int frames) {
        steer.rule = rule;
        double q = 0;   // the stream's queue, frames
        double ratio = 1;
        long g = PERIOD;   // the next burst's start on the grid
        uint64_t shorts_seen = 0;
        int low = -1;
        long next_pull = device;
        for (int n = 0; n < frames; n++) {
            const int l = late ? late(n) : 0;
            const long start = g + l;
            // the device's pulls up to the burst's start
            auto pulls_to = [&](long t) {
                while (next_pull <= t) {
                    const double want = device * ratio;
                    if (q < want) {
                        shorts++;
                        if (next_pull >= SETTLE) shorts_after_settle++, short_frames.push_back(n);
                        q = 0;
                    } else {
                        q -= want;
                    }
                    next_pull += device;
                }
            };
            pulls_to(start);
            if (lost) q = std::max(0.0, q - lost(n) * RATE / 1000.0);
            // steer_audio, with the frame before's least
            QueueSteer::In in;
            in.low_ms = (low >= 0 ? low : q) * 1000.0 / RATE;
            in.target_ms = target_ms, in.device_ms = device * 1000.0 / RATE;
            in.shorts = shorts - shorts_seen, shorts_seen = shorts;
            in.fresh = start < SETTLE;   // (window.cpp: the sound just opened)
            in.own_clock = own_clock;
            lows.push_back(low >= 0 ? low * 1000.0 / RATE : -1);
            const QueueSteer::Out o = steer.step(in);
            if (o.silence_ms > 0) {
                q += o.silence_ms * RATE / 1000.0;
                silence_ms += o.silence_ms;
                fills.push_back({n, in.low_ms, o.silence_ms, in.shorts, o.why});
            }
            if (o.reset) q = target_ms * RATE / 1000.0;
            ratio = o.ratio;
            low = -1;
            // the burst: eight chunks over its work, the queue read before each
            for (int c = 0; c < CHUNKS; c++) {
                const long t = start + (long)c * WORK / CHUNKS;
                pulls_to(t);
                const int now = (int)q;
                low = low < 0 ? now : std::min(low, now);
                q += PERIOD / CHUNKS;
            }
            // presented: a burst later than half the frame's refreshes (and the budget's spare
            // millisecond) rejoins the grid, the time it lost by whole refreshes
            g += PERIOD;
            if (l - RATE / 1000 > PERIOD / 2) g += (long)std::ceil((double)l / REFRESH) * REFRESH;
        }
    }
    // the first frame from `from` on whose least reading is at least `ms`
    int first_at(int from, double ms) const {
        for (int n = from; n < (int)lows.size(); n++)
            if (lows[n] >= ms) return n;
        return -1;
    }
    int fills_after(int frame) const {
        int k = 0;
        for (const Fill &f : fills) k += f.frame >= frame;
        return k;
    }
};

static void put_env(const char *kv) {   // (a copy kept: putenv keeps the pointer)
    static std::vector<std::string> kept;
    kept.emplace_back(kv);
    putenv(kept.back().data());
}

static constexpr int AT = 600;   // the late burst's frame: 10 s in, the queue settled

int main() {
    {   // (a) start-up: an empty queue filled at the first frame (the old rule there), then never short
        Sim s;
        s.run(1200);
        CHECK("start: one top-up", s.fills.size() == 1 && s.fills[0].frame == 0 && s.fills[0].why == QueueSteer::Why::fresh);
        printf("start: %llu short pulls before the first frame, the least at the end %.2f ms, steered back %llu\n",
               (unsigned long long)s.shorts, s.lows.back(), (unsigned long long)s.steer.steered_back);
        CHECK("start: never short after the first frame", s.shorts_after_settle == 0);
        double mean = 0;   // (each frame's least varies by up to a buffer with the device's pulls' phase)
        for (int n = 1140; n < 1200; n++) mean += s.lows[n] / 60;
        CHECK("start: settled at the target", std::fabs(mean - 24) < 1);
    }
    {   // (a) after fast-forward, the queue at 8 ms (under half, over the floor): the old rule, filled
        QueueSteer st;
        const QueueSteer::Out o = st.step({8, 24, 128 * 1000.0 / 48000, 0, true, false});
        CHECK("fresh: filled", o.silence_ms == 16 && o.why == QueueSteer::Why::fresh);
        const QueueSteer::Out c = st.step({8, 24, 128 * 1000.0 / 48000, 0, false, false});
        CHECK("under half again at once after a top-up: close together", c.silence_ms == 16 && c.why == QueueSteer::Why::close);
        QueueSteer quiet;   // (no fall before)
        const QueueSteer::Out p = quiet.step({8, 24, 128 * 1000.0 / 48000, 0, false, false});
        CHECK("not fresh: no silence", p.silence_ms == 0 && quiet.steered_back == 1 && p.ratio < 1 - 0.005 * 0.5);
    }
    {   // a burst 8 ms late: the grid holds, the least back at the next frame by itself, either rule
        for (QueueSteer::Rule r : {QueueSteer::Rule::needed, QueueSteer::Rule::half}) {
            Sim s;
            s.rule = r;
            s.late = [](int n) { return n == AT ? 8 * 48 : 0; };
            s.run(AT + 120);
            CHECK("8 ms late: no silence", s.fills_after(1) == 0 && s.shorts_after_settle == 0);
            CHECK("8 ms late: the least lower by it once", s.lows[AT + 1] < 17 && s.lows[AT + 1] > 15 && s.lows[AT + 2] > 23.5);
        }
    }
    {   // (b) 15 ms late, a 24 ms target: the grid rejoined two refreshes on (16.7 ms lost); no silence,
        // the device never short, the queue back by the rate
        Sim s;
        s.late = [](int n) { return n == AT ? 15 * 48 : 0; };
        s.run(AT + 1800);
        const int half = s.first_at(AT + 2, 12), near = s.first_at(AT + 2, 22), at = s.first_at(AT + 2, 23.5);
        printf("15 ms late: least %.2f ms, then %.2f; back over 12 ms in %.2f s, 22 ms in %.2f s, 23.5 ms in %.2f s\n",
               s.lows[AT + 1], s.lows[AT + 2], (half - AT) / 60.0, (near - AT) / 60.0, (at - AT) / 60.0);
        CHECK("15 ms late: no silence", s.fills_after(1) == 0);
        CHECK("15 ms late: never short", s.shorts_after_settle == 0);
        double most = 0;
        for (int n = AT + 2; n < (int)s.lows.size(); n++) most = std::max(most, s.lows[n]);
        printf("15 ms late: steered back %llu; the least at most %.2f ms after (the learnt part's overshoot), learnt %+.4f %% at the end\n",
               (unsigned long long)s.steer.steered_back, most, s.steer.learnt * 100);
        CHECK("15 ms late: overshoot under a third of the target", most < 32);
        CHECK("15 ms late: steered back once", s.steer.steered_back == 1);
        CHECK("15 ms late: over 12 ms within 1.2 s", half > 0 && half - AT <= 72);
        CHECK("15 ms late: over 22 ms within 12 s", near > 0 && near - AT <= 720);
        Sim old;
        old.rule = QueueSteer::Rule::half;
        old.late = s.late;
        old.run(AT + 1800);
        CHECK("15 ms late, the old rule: one top-up of 13-19 ms", old.fills_after(1) == 1 && old.fills.back().silence_ms > 13 &&
                                                                   old.fills.back().silence_ms < 19 && old.fills.back().why == QueueSteer::Why::half);
        printf("15 ms late, the old rule: %.1f ms of silence\n", old.fills.back().silence_ms);
    }
    {   // ... with a device that takes 10 ms at a time (480 frames): its floor is 12 ms, and the queue's
        // least after the re-sync under it, so topped up (a reading 7 ms over a 10 ms buffer may be all
        // that is left for the next pull)
        Sim s;
        s.device = 480;
        s.late = [](int n) { return n == AT ? 15 * 48 : 0; };
        s.run(AT + 600);
        printf("15 ms late, a 10 ms buffer: %d top-up(s), %.1f ms, %llu short pulls\n", s.fills_after(1),
               s.fills.empty() ? 0.0 : s.fills.back().silence_ms, (unsigned long long)s.shorts_after_settle);
        CHECK("10 ms buffer: topped up at the floor", s.fills_after(1) == 1 && s.fills.back().why == QueueSteer::Why::floor);
    }
    {   // the recovery from 6 ms (18 ms of the queue lost at once)
        Sim s;
        s.lost = [](int n) { return n == AT ? 18.0 : 0.0; };
        s.run(AT + 1800);
        const int half = s.first_at(AT + 1, 12), near = s.first_at(AT + 1, 22), at = s.first_at(AT + 1, 23.5);
        printf("from 6 ms: least %.2f ms; over 12 ms in %.2f s, 22 ms in %.2f s, 23.5 ms in %.2f s\n", s.lows[AT + 1],
               (half - AT) / 60.0, (near - AT) / 60.0, (at - AT) / 60.0);
        CHECK("from 6 ms: no silence, never short", s.fills_after(1) == 0 && s.shorts_after_settle == 0);
        CHECK("from 6 ms: over 12 ms within 1.5 s", half > 0 && half - AT <= 90);
        CHECK("from 6 ms: over 22 ms within 12 s", near > 0 && near - AT <= 720);
    }
    {   // (c) a 40 ms stall: the device short, one top-up (and the same with the old rule)
        for (QueueSteer::Rule r : {QueueSteer::Rule::needed, QueueSteer::Rule::half}) {
            Sim s;
            s.rule = r;
            s.late = [](int n) { return n == AT ? 40 * 48 : 0; };
            s.run(AT + 600);
            CHECK("40 ms: the device short", s.shorts_after_settle > 0);
            CHECK("40 ms: one top-up", s.fills_after(1) == 1);
            if (r == QueueSteer::Rule::needed)
                CHECK("40 ms: for the short pulls", s.fills.back().why == QueueSteer::Why::device_short && s.fills.back().shorts > 0);
            CHECK("40 ms: back at the target", std::fabs(s.lows.back() - 24) < 1);
        }
    }
    {   // (d) 15 ms late bursts 1, 2, 3, 6 and 10 s apart, a minute from the first: closer than a recovery
        // time (QueueSteer::CLOSE_STEPS, 5 s) the first is steered back and the rest topped up (late bursts
        // close together), so the device is short only at the second; further apart, no silence and
        // never short. Each, the new rule against the old
        printf("15 ms late bursts, a minute: apart | top-ups, silence, short pulls | the old rule\n");
        for (int every : {60, 120, 180, 360, 600}) {
            Sim s, old;
            s.late = old.late = [every](int n) { return n >= AT && (n - AT) % every == 0 ? 15 * 48 : 0; };
            old.rule = QueueSteer::Rule::half;
            s.run(AT + 60 * 60);
            old.run(AT + 60 * 60);
            bool why = true;
            for (const Sim::Fill &f : s.fills)
                if (f.frame >= 1)
                    why = why && (f.why == QueueSteer::Why::floor || f.why == QueueSteer::Why::device_short || f.why == QueueSteer::Why::close);
            printf("  %2d s | %2d, %4.0f ms, %3llu | %2d, %4.0f ms, %llu\n", every / 60, s.fills_after(1),
                   s.silence_ms - s.fills[0].silence_ms, (unsigned long long)s.shorts_after_settle, old.fills_after(1),
                   old.silence_ms - old.fills[0].silence_ms, (unsigned long long)old.shorts_after_settle);
            CHECK("repeated: silence only at the floor, after short pulls or close together", why);
            CHECK("repeated: no more silence than the old rule", s.silence_ms <= old.silence_ms + 1e-9);
            if (every <= QueueSteer::CLOSE_STEPS) {
                bool second = true;   // (the second burst's frame, or the frame it re-synced into)
                for (int f : s.short_frames) second = second && (f == AT + every || f == AT + every + 1);
                CHECK("close together: short only at the second burst, at most three pulls (8 ms)", second && s.shorts_after_settle <= 3);
            }
            else CHECK("apart: no silence, never short", s.fills_after(1) == 0 && s.shorts_after_settle == 0);
        }
    }
    {   // (e) the old rule (HK_AUDIO_FILL=half) is the old code: under half, the target at once, whatever
        // the device did; the rate's pull and the learnt part as before
        QueueSteer st;
        st.rule = QueueSteer::Rule::half;
        const QueueSteer::Out o = st.step({10, 24, 2.7, 0, false, false});
        CHECK("old rule: topped up", o.silence_ms == 14 && o.why == QueueSteer::Why::half && o.q_ms == 24 && o.ratio == 1.0);
        const QueueSteer::Out p = st.step({12, 24, 2.7, 0, false, false});
        CHECK("old rule: half not topped up", p.silence_ms == 0 && std::fabs(p.ratio - (1 - 0.0025 - 0.00001)) < 1e-12);
        const QueueSteer::Out r = st.step({200, 24, 2.7, 0, false, false});
        CHECK("old rule: far too long put back", r.reset && r.q_ms == 24);
        put_env("HK_AUDIO_FILL=half");
        CHECK("HK_AUDIO_FILL=half", QueueSteer::rule_from_env() == QueueSteer::Rule::half);
        put_env("HK_AUDIO_FILL=");
        CHECK("HK_AUDIO_FILL unset", QueueSteer::rule_from_env() == QueueSteer::Rule::needed);
    }
    {   // the pull under half the target: continuous at half, bounded at the floor
        QueueSteer a, b, c;
        const double at_half = a.step({12, 24, 2.7, 0, false, false}).ratio, under = b.step({11.999, 24, 2.7, 0, false, false}).ratio;
        const double at_floor = c.step({4.7, 24, 2.7, 0, false, false}).ratio;
        printf("the pull: at half %.4f %%, at the floor (4.7 ms of 24) %.4f %%\n", (at_half - 1) * 100, (at_floor - 1) * 100);
        CHECK("pull: continuous at half", std::fabs(at_half - under) < 1e-5);
        CHECK("pull: at the floor 1-2 % slower", at_floor < 0.99 && at_floor > 0.98);
    }
    {   // (f) sound by its own clock: never topped up, even after a 40 ms stall, and steered as before
        Sim s;
        s.own_clock = true;
        s.late = [](int n) { return n == AT ? 40 * 48 : 0; };
        s.run(AT + 600);
        CHECK("own clock: never topped up", s.fills.empty());
        QueueSteer st;
        const QueueSteer::Out o = st.step({2, 24, 2.7, 3, false, true});
        CHECK("own clock: the old pull", o.silence_ms == 0 && std::fabs(o.ratio - (1 + 0.005 * (2 - 24) / 24 + 0.00002 * (2 - 24) / 24)) < 1e-12 &&
                                             st.steered_back == 0);
    }
    {   // a device whose buffer isn't known: the floor is half the target (the old rule's)
        QueueSteer st;
        CHECK("unknown buffer: floor at half", QueueSteer::floor_ms(0, 24) == 12 && st.step({11, 24, 0, 0, false, false}).why == QueueSteer::Why::floor);
    }
    if (g_failed) return 1;
    printf("ok\n");
    return 0;
}
