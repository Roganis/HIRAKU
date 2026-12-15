// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The mods' level adjustment and the game's mix as measured, between the mods' scripts
// (host/modscript.h: hk.volume, hk.level; docs/MODS.md, "The game's volume") and the window's
// volume stage (host/window.cpp), which plays the sound to the device:
//
// - adjust(): the mods' adjustments summed, in dB, held to kMin..kMax; the window ramps its gain to
//   it over kRampMs, so a change never clicks. It multiplies the sound with the player's own volume
//   (--volume) and the game's level (shell/level.h), before the clamp to full scale: like them, it
//   isn't in --wav, --digest, the regress runs or the recorder (host/record.h), which take the
//   core's sound before the window.
// - set_part(), part(): the same for a part of the game's sound (music, se), applied by the core
//   in its own mix (see below)
// - the meter: the game's mix as it comes to the volume stage, before any volume (its peak, the
//   sum of its squares, its samples), and the samples the clamp held at full scale after it; read
//   and reset by take().
//
// Header-only, the state in inline variables: the scripts' thread and the window's (one or two)
// share it.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace hk::mixlevel {

constexpr double kMin = -24, kMax = 6;   // dB, a mod's and the sum's
constexpr double kRampMs = 30;           // a change of the adjustment, as a linear ramp of its gain

inline std::atomic<double> g_adjust{0};
inline void set_adjust(double db) { g_adjust.store(std::clamp(db, kMin, kMax), std::memory_order_relaxed); }
inline double adjust() { return g_adjust.load(std::memory_order_relaxed); }

// The parts of the game's sound (hk.volume(db, "music"/"se")): the mods' adjustment of each, summed
// and held to kMin..kMax like the whole's. Written by the scripts; read by a core that can tell its
// sound's parts apart (Core::mod_capabilities' "volume-parts": the Firebeat sound board, spu.cpp),
// which applies them in its own mix, each through a Ramp, at its next block. Unlike the whole's, a
// part's adjustment is in the core's sound: in --wav, --digest, the recorder and the meter below.
enum Part { Music = 0, Se = 1, kParts = 2 };
inline const char *const kPartNames[kParts] = {"music", "se"};
inline std::atomic<double> g_part_adjust[kParts] = {0.0, 0.0};
inline void set_part(Part p, double db) { g_part_adjust[p].store(std::clamp(db, kMin, kMax), std::memory_order_relaxed); }
inline double part(Part p) { return g_part_adjust[p].load(std::memory_order_relaxed); }

// The adjustment's gain as the window applies it, a stereo frame at a time: to a new one in a
// straight line over kRampMs (no step larger than the change over the ramp's frames)
struct Ramp {
    float gain = 1.0f, target = 1.0f, step = 0.0f;
    int left = 0;
    double db = 0;
    // at a block's start: the adjustment now (a change starts a ramp from where the gain is)
    void to(double new_db, int rate) {
        if (new_db == db) return;
        db = new_db;
        target = (float)std::pow(10.0, db / 20.0);
        const int n = std::max(1, (int)(rate * kRampMs / 1000.0));
        step = (target - gain) / (float)n;
        left = n;
    }
    float next() {   // a frame's gain
        if (left > 0 && --left == 0) gain = target;
        else if (left > 0) gain += step;
        return gain;
    }
};

struct Measure {
    double peak = 0;         // the largest |sample| (full scale 1.0), before any volume
    double sum_squares = 0;
    uint64_t samples = 0;    // (each channel's a sample)
    uint64_t clipped = 0;    // samples held at full scale after the volumes
};
inline std::mutex g_meter_lock;
inline Measure g_meter;
inline std::atomic<bool> g_metering{false};   // a script reads the meter: the window measures (else it doesn't)

// The window's, once a block
inline void add(const Measure &m) {
    std::lock_guard<std::mutex> lock(g_meter_lock);
    g_meter.peak = std::max(g_meter.peak, m.peak);
    g_meter.sum_squares += m.sum_squares;
    g_meter.samples += m.samples;
    g_meter.clipped += m.clipped;
}
// The scripts': what came since the last take, and from now on afresh
inline Measure take() {
    std::lock_guard<std::mutex> lock(g_meter_lock);
    Measure m = g_meter;
    g_meter = Measure{};
    return m;
}

}  // namespace hk::mixlevel
