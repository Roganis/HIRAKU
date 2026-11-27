// SPDX-License-Identifier: GPL-3.0-or-later
// The pieces of the sound's direct path (host/window.cpp audio_direct), alone so they can be tested.
//
// A core whose sound comes by a clock of its own (the 64-bit loader's sound device, runtime/pc/core.cpp)
// may hand it to the sound device from a thread of its own as each block comes, instead of once a
// frame from the picture's thread: the block no longer waits for the picture's work and its present
// (4.2 ms apart on a 240 Hz display, 8-30 ms when presenting was slow), and the queue in front of the
// device can be kept shorter. The picture's thread still gets every sample, in order, for what only it
// may do (a recording, --wav, the digest): SampleRing carries them from the one thread to the other.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

namespace hk::host {

// Stereo float frames from one thread to one other, in order: a ring of a power of two frames that
// never blocks either. push takes what fits (the rest is the caller's to count as lost)
class SampleRing {
public:
    explicit SampleRing(uint32_t frames_pow2) : buf_(2 * (size_t)frames_pow2), mask_(frames_pow2 - 1) {}
    uint32_t capacity() const { return mask_ + 1; }
    uint32_t size() const { return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire); }
    // the producer's
    uint32_t push(const float *lr, uint32_t frames) {
        const uint32_t head = head_.load(std::memory_order_relaxed), tail = tail_.load(std::memory_order_acquire);
        const uint32_t n = std::min(frames, capacity() - (head - tail));
        for (uint32_t done = 0; done < n;) {
            const uint32_t i = (head + done) & mask_, k = std::min(n - done, capacity() - i);
            memcpy(&buf_[2 * (size_t)i], lr + 2 * (size_t)done, 2 * sizeof(float) * k);
            done += k;
        }
        head_.store(head + n, std::memory_order_release);
        return n;
    }
    // the consumer's: at most `most` frames into `out`
    uint32_t pop(float *out, uint32_t most) {
        const uint32_t tail = tail_.load(std::memory_order_relaxed), head = head_.load(std::memory_order_acquire);
        const uint32_t n = std::min(most, head - tail);
        for (uint32_t done = 0; done < n;) {
            const uint32_t i = (tail + done) & mask_, k = std::min(n - done, capacity() - i);
            memcpy(out + 2 * (size_t)done, &buf_[2 * (size_t)i], 2 * sizeof(float) * k);
            done += k;
        }
        tail_.store(tail + n, std::memory_order_release);
        return n;
    }

private:
    std::vector<float> buf_;
    uint32_t mask_;
    alignas(64) std::atomic<uint32_t> head_{0};
    alignas(64) std::atomic<uint32_t> tail_{0};
};

// The direct path's steering of the sound stream's rate: the queue at its lowest (as a block comes,
// before it is put) held at a target, the form of window.cpp's steer_audio - a part in proportion and
// a part learnt over seconds for the two clocks' difference (here the PC's, by which the loader makes
// its blocks, against the sound card's crystal), the queue far too long put back at once, and never a
// top-up with silence (window.h window_set_audio_own_clock: the top-ups were the audible breaks).
// step() once a 60th of a second, with that time's lowest queue.
// "Far too long" is nearer here than steer_audio's (3 x target + 50 ms): this sound comes evenly, by
// the PC's clock, so a queue well over its target is a hold-up's sound come all at once (the loader
// makes up the blocks its clock passed), not jitter to keep. In the rig (2026-11-27, target 4 ms) the
// lowest queue of a 60th was 4.40 ms at the median and 4.65 at the 90th percentile, but after a hold-up
// 51 ms, 46, 37, 30, 19, 10: six seconds at the steering's most (0.5 %), every keysound that much
// later, and the learnt part wound up to its limit on the way
struct DirectSteer {
    double target_ms = 4;
    double learnt = 0;   // the learnt part, as a fraction of the rate
    struct Out {
        double ratio;   // the stream's frequency ratio from here on
        bool reset;     // far too long: the queue to be emptied and given target_ms of silence
    };
    double far_ms() const { return target_ms * 2 + 8; }
    Out step(double low_ms) {
        bool reset = false;
        if (low_ms > far_ms()) reset = true, low_ms = target_ms;
        const double e = std::clamp((low_ms - target_ms) / target_ms, -1.0, 1.0);
        learnt = std::clamp(learnt + 0.00002 * e, -0.005, 0.005);   // 0.12 % a second at e = 1, as steer_audio's at 60 Hz
        return {1.0 + 0.005 * e + learnt, reset};
    }
};

}  // namespace hk::host
