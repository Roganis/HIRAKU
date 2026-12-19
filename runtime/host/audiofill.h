// SPDX-License-Identifier: GPL-3.0-or-later
// Display sync's steering of the sound queue (host/window.cpp steer_audio), alone so it can be tested:
// once a frame, with the queue at its least as the last frame's sound came, whether silence goes in at
// once, and the stream's rate from here on.
//
// Under display sync the display's grid paces the game and the sound follows: the queue is held at its
// target where it is lowest, by the stream's rate. A burst that starts late by more than half the
// frame's refreshes (pacing.cpp frame(): 8.3 ms for a 60 Hz game at 120 Hz, half a refresh at the
// game's exact speed) makes the pacing rejoin the grid a whole number of refreshes later: that time is
// lost, not made up, and the queue's least stays lower by it (16.7 ms at 120 Hz) until the steering
// brings it back. A burst less late than that keeps the grid, and the queue's least comes back at the
// next frame by itself. The old rule topped the queue up to its target at once whenever its least was
// under half the target: with a 24 ms target, after each re-sync 13-19 ms of silence went into music
// that had no gap (a player's Windows PC, 2026-12-19: 12 top-ups in 21 minutes, 193 ms in all, the
// device never short). Now silence goes in only where it can't be avoided:
// - the device was short since the frame before (the gap is there already: the queue goes back to its
//   target at once, or the next frames break again),
// - or the least is under the floor, where the next pull is at risk: the device takes whole buffers,
//   and the sound ahead of its next pull is the stream's reading and what the device still holds of
//   the last, between nothing and a buffer: under a buffer the next pull can come short. The margin
//   over it (FLOOR_MARGIN_MS) is for the next burst's own jitter (its budget's spare millisecond) and
//   the frames the stream's resampler holds back,
// - or it is not a stall in a song (QueueSteer::In::fresh: the sound just opened, the first frame after
//   fast-forward or without display sync, the pacing started afresh after a pause of the game's):
//   the old rule there,
// - or late bursts close together: the queue fell under half its target again within CLOSE_STEPS of
//   the fall before. A queue still coming back from the last has no margin for the next: 15 ms late
//   bursts a second apart broke the device 24 times a minute without this (the old rule: never,
//   tests/host/test_audiofill.cpp), so frequent ones get the old rule's margin first; with it the
//   device is short only at the second burst (3 pulls, 8 ms), and the rest are topped up as before. A fall: a spell under half starting, the least dropping again inside one by more than its
//   own jitter (FALL_MS or a buffer), or a top-up for any reason (a train of bursts stays on the old
//   rule). The first fall after a quiet stretch is steered back without silence.
// Under half the target and over the floor, the device not short, the rate takes the queue back, with
// a pull that grows under half the target (STRONG), continuous with the one above it, and the learnt
// part (the two clocks' difference) taught there no more than at half: the rest is time lost, not a
// clock off. A 15 ms late burst, a 24 ms target, a 2.7 ms buffer (tests/host/test_audiofill.cpp): the
// least 8 ms, back over 12 ms in 0.6 s, over 22 ms in 4.2 s, no silence and the device never short.
// Sound that comes by its own clock (window_set_audio_own_clock) is never topped up, and steered as it
// was. HK_AUDIO_FILL=half: the old rule, to compare.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace hk::host {

struct QueueSteer {
    // the next pull at risk under the device's buffer and this
    static constexpr double FLOOR_MARGIN_MS = 2.0;
    // under half the target: this much more pull for each part of the target the queue is under half
    // of it (0.005 e above it): at the floor, a 24 ms target and a 2.7 ms buffer, 1.3 % slower; at an
    // empty queue 2 % (never under the floor without silence, so never that)
    static constexpr double STRONG = 0.03;
    // late bursts close together: a fall this many steps (frames) after the one before is topped up.
    // 5 s at 60 frames a second: the queue back over 22 ms of a 24 ms target after a 15 ms late burst
    // took 4.2 s (the test's), and a fall before that finds it short of its margin
    static constexpr int64_t CLOSE_STEPS = 300;
    // inside a spell, a fall is the least dropping by more than this or a buffer (the reading's own
    // jitter with the device's pulls' phase: up to a buffer)
    static constexpr double FALL_MS = FLOOR_MARGIN_MS;

    enum class Rule { needed, half };   // half: HK_AUDIO_FILL=half, the old rule
    enum class Why {
        none,
        fresh,          // not a stall in a song: the old rule
        device_short,   // the device was short since the frame before
        floor,          // under the floor
        half,           // the old rule (HK_AUDIO_FILL=half): under half the target
        close,          // late bursts close together: a fall within CLOSE_STEPS of the one before
    };
    static const char *why_text(Why w) {
        switch (w) {
        case Why::fresh: return "not a stall in a song (starting, after fast-forward or a pause): under half its target";
        case Why::device_short: return "the device was short since the frame before";
        case Why::floor: return "under the floor, where the next pull is at risk";
        case Why::half: return "the old rule (HK_AUDIO_FILL=half): under half its target";
        case Why::close: return "late bursts close together: under half its target again within 5 s of the fall before";
        default: return "none";
        }
    }
    static Rule rule_from_env() {
        const char *s = getenv("HK_AUDIO_FILL");
        return s && strcmp(s, "half") == 0 ? Rule::half : Rule::needed;
    }
    // the floor: a buffer and the margin. A device whose buffer isn't known: half the target (the old rule)
    static double floor_ms(double device_ms, double target_ms) {
        return device_ms > 0 ? device_ms + FLOOR_MARGIN_MS : target_ms / 2;
    }

    Rule rule = Rule::needed;
    double learnt = 0;          // the learnt part, as a fraction of the rate
    bool spell = false;         // under half the target and steered without silence, and not back over it yet
    uint64_t steered_back = 0;  // such spells (the exit report's)
    int64_t steps = 0, last_fall = -1'000'000;   // step() calls, and the last fall's (late bursts close together)
    double prev_low = 0;                          // the step before's least

    struct In {
        double low_ms;      // the queue at its least as the last frame's sound came
        double target_ms;
        double device_ms;   // the device's buffer (0: not known)
        uint64_t shorts;    // the device's short pulls since the frame before
        bool fresh;         // not a stall in a song
        bool own_clock;     // sound by its own clock: never topped up
    };
    struct Out {
        double silence_ms;   // to put in at once (0: none)
        Why why;
        bool reset;          // far too long: the queue to be emptied and given target_ms of silence
        double q_ms;         // the queue as steered (the target after silence)
        double ratio;        // the stream's rate from here on, times the game's speed
    };
    Out step(const In &in) {
        Out o{0, Why::none, false, in.low_ms, 1.0};
        const double half = in.target_ms / 2;
        const bool strong = rule == Rule::needed && !in.own_clock;
        steps++;
        if (in.low_ms < half && !in.own_clock) {
            if (rule == Rule::half) o.why = Why::half;
            else if (in.fresh) o.why = Why::fresh;
            else if (in.shorts) o.why = Why::device_short;
            else if (in.low_ms < floor_ms(in.device_ms, in.target_ms)) o.why = Why::floor;
            if (rule == Rule::needed) {   // (the old rule keeps none of this)
                const bool fall = o.why != Why::none || !spell || in.low_ms < prev_low - std::max(in.device_ms, FALL_MS);
                if (fall && o.why == Why::none && steps - last_fall <= CLOSE_STEPS) o.why = Why::close;
                if (fall) last_fall = steps;
            }
            if (o.why != Why::none) {   // to the target at once, not over seconds
                o.silence_ms = in.target_ms - in.low_ms;
                o.q_ms = in.target_ms;
                spell = false;
            } else if (!spell) {
                spell = true, steered_back++;
            }
        } else if (in.low_ms >= half + std::max(in.device_ms, FLOOR_MARGIN_MS)) {
            spell = false;   // (over half by the reading's own jitter, a buffer: one spell, not each crossing)
        }
        prev_low = in.low_ms;
        if (o.q_ms > in.target_ms * 3 + 50) o.reset = true, o.q_ms = in.target_ms;   // far too long (the steering takes minutes)
        const double e = std::clamp((o.q_ms - in.target_ms) / in.target_ms, -1.0, 1.0);
        // (a frame at a time: 0.12 % a second at e = 1, at 60 Hz)
        // (under half, the learnt part taught as at half: the rest is time lost, not the clocks' difference)
        learnt = std::clamp(learnt + 0.00002 * (strong ? std::max(e, -0.5) : e), -0.005, 0.005);
        double pull = 0.005 * e;
        if (strong && e < -0.5) pull += STRONG * (e + 0.5);
        o.ratio = 1.0 + pull + learnt;
        return o;
    }
};

}  // namespace hk::host
