// SPDX-License-Identifier: GPL-3.0-or-later
// The DirectSound effects' sound as HIRAKU makes it for the 64-bit PC games (runtime/pc64/fxdsp.h),
// natively: the I3DL2 reverb's tail decays as DecayTime says (an impulse in, the slope of its
// backward-integrated energy), silence in gives silence out, full-scale noise gives no NaN and no
// runaway level, the dry sound goes through bit for bit at the lowest effect level and from the first
// sample (no delay), the same in pieces as in one go; the Waves reverb's time likewise, its tail's
// energy the same at any time; the echo and the parametric EQ give Windows' own samples, the
// compressor and the distortion Windows' reading of float sound (measured on Windows 11's dsdmo.dll);
// every effect at its defaults and every I3DL2 preset stays finite. Prints the cost per 3 ms block.
#include "fxdsp.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int checks, failed;
#define CHECK(c)                                                                \
    do {                                                                        \
        checks++;                                                               \
        if (!(c)) failed++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
    } while (0)

#define RATE 44100
#define BLOCK 132   // (3 ms: the game's blocks)

static void run(struct fx *f, float *x, unsigned frames, unsigned block) {
    for (unsigned i = 0; i < frames; i += block) fx_process(f, x + (size_t)i * 2, i + block > frames ? frames - i : block);
}
static unsigned rnd = 12345;
static float noise(void) {
    rnd = rnd * 1103515245u + 12345u;
    return (float)((rnd >> 8) & 0xffff) / 32768.0f - 1.0f;
}

// The T60 an impulse response shows: Schroeder's backward integral of the wet part, its fall from
// -5 dB to -25 dB, extended to 60 dB
static double t60_of(const float *x, unsigned frames, unsigned from) {
    double *e = calloc(frames, sizeof(double)), sum = 0;
    for (unsigned i = frames; i-- > from;) {
        const double v = (double)x[i * 2] * x[i * 2] + (double)x[i * 2 + 1] * x[i * 2 + 1];
        sum += v, e[i] = sum;
    }
    const double total = e[from];
    unsigned a = 0, b = 0;
    for (unsigned i = from; i < frames; i++) {
        const double db = 10 * log10(e[i] / total + 1e-30);
        if (!a && db <= -5) a = i;
        if (!b && db <= -25) { b = i; break; }
    }
    free(e);
    return a && b ? 3.0 * (b - a) / RATE : -1;
}

static void decay_case(float decay) {
    const unsigned n = (unsigned)(RATE * (decay * 1.6f + 0.5f));
    float *x = calloc((size_t)n * 2, sizeof(float));
    struct fx *f = fx_new(FX_I3DL2, 2, RATE);
    struct fx_i3dl2 p;
    fx_defaults(FX_I3DL2, &p);
    p.decay_time = decay, p.decay_hf_ratio = 1, p.room_hf = 0;   // (one decay at all frequencies)
    CHECK(fx_valid(FX_I3DL2, &p));
    fx_set(f, &p);
    x[0] = x[1] = 1;
    run(f, x, n, BLOCK);
    x[0] -= 1, x[1] -= 1;   // the wet sound alone
    const double t = t60_of(x, n, 0);
    printf("I3DL2 DecayTime %.2f s: the tail's T60 %.2f s\n", (double)decay, t);
    CHECK(t > decay * 0.85 && t < decay * 1.15);
    fx_free(f);
    free(x);
}

int main(void) {
    // the I3DL2 reverb's decay
    decay_case(0.5f);
    decay_case(1.49f);
    decay_case(4.0f);

    // silence in, silence out; no delay on the dry sound; the wet part comes after the reflections' delay
    {
        float x[4410 * 2] = {0};
        struct fx *f = fx_new(FX_I3DL2, 2, RATE);
        run(f, x, 4410, BLOCK);
        int silent = 1;
        for (int i = 0; i < 4410 * 2; i++) silent &= x[i] == 0;
        CHECK(silent);
        struct fx_i3dl2 p;
        fx_get(f, &p);
        memset(x, 0, sizeof x);
        x[0] = 0.5f, x[1] = -0.25f;
        run(f, x, 4410, BLOCK);
        CHECK(x[0] == 0.5f && x[1] == -0.25f);   // (nothing of the wet sound before the reflections' delay)
        const unsigned first = (unsigned)(p.reflections_delay * RATE);
        double before = 0, after = 0;
        for (unsigned i = 1; i < first; i++) before += fabsf(x[i * 2]) + fabsf(x[i * 2 + 1]);
        for (unsigned i = first; i < 4410; i++) after += fabsf(x[i * 2]) + fabsf(x[i * 2 + 1]);
        printf("wet sound before the reflections' delay (%u frames) %g, after %g\n", first, before, after);
        CHECK(before == 0 && after > 0.01);
        fx_free(f);
    }

    // full-scale noise for 10 s through the default, the longest and the loudest settings: finite,
    // and no more than a few times full scale (float: nothing clipped here)
    {
        const unsigned n = RATE * 10;
        float *x = malloc((size_t)n * 2 * sizeof(float));
        struct fx_i3dl2 loud = {0, 0, 0, 20, 2, 1000, 0.3f, 2000, 0.1f, 100, 100, 20000};
        CHECK(fx_valid(FX_I3DL2, &loud));
        for (int k = 0; k < 2; k++) {
            struct fx *f = fx_new(FX_I3DL2, 2, RATE);
            if (k) fx_set(f, &loud);
            for (unsigned i = 0; i < n * 2; i++) x[i] = noise() > 0 ? 1.0f : -1.0f;
            run(f, x, n, BLOCK);
            float peak = 0;
            int finite = 1;
            for (unsigned i = 0; i < n * 2; i++) finite &= isfinite(x[i]), peak = fmaxf(peak, fabsf(x[i]));
            printf("I3DL2 %s, full-scale noise: peak %.2f\n", k ? "loudest" : "default", (double)peak);
            CHECK(finite && peak < (k ? 16.0f : 4.0f));
            fx_free(f);
        }
        free(x);
    }

    // the lowest effect level (Room -10000 mB): the dry sound bit for bit
    {
        float x[8820 * 2], y[8820 * 2];
        for (int i = 0; i < 8820 * 2; i++) x[i] = y[i] = noise();
        struct fx *f = fx_new(FX_I3DL2, 2, RATE);
        struct fx_i3dl2 p;
        fx_defaults(FX_I3DL2, &p);
        p.room = -10000;
        fx_set(f, &p);
        CHECK(fx_is_dry(f));
        run(f, x, 8820, BLOCK);
        CHECK(!memcmp(x, y, sizeof x));
        fx_free(f);
        // ... and the Waves reverb's lowest mix
        struct fx_waves w = {0, -96, 1000, 0.5f};
        f = fx_new(FX_WAVES, 2, RATE);
        fx_set(f, &w);
        run(f, x, 8820, BLOCK);
        CHECK(fx_is_dry(f) && !memcmp(x, y, sizeof x));
        fx_free(f);
    }

    // in pieces as in one go (the tail carries over from block to block)
    {
        static float a[22050 * 2], b[22050 * 2];
        for (int i = 0; i < 22050 * 2; i++) a[i] = b[i] = i < 4000 ? noise() : 0;
        struct fx *f = fx_new(FX_I3DL2, 2, RATE), *g = fx_new(FX_I3DL2, 2, RATE);
        run(f, a, 22050, 22050);
        run(g, b, 22050, 7);
        CHECK(!memcmp(a, b, sizeof a));
        fx_free(f), fx_free(g);
    }

    // the Waves reverb's time
    {
        const unsigned n = RATE * 3;
        float *x = calloc((size_t)n * 2, sizeof(float));
        struct fx *f = fx_new(FX_WAVES, 2, RATE);
        struct fx_waves w = {0, 0, 1500, 0.999f};
        fx_set(f, &w);
        x[0] = x[1] = 1;
        run(f, x, n, BLOCK);
        const double t = t60_of(x, n, 0);
        printf("Waves ReverbTime 1500 ms: the tail's T60 %.2f s\n", t);
        CHECK(t > 1.5 * 0.8 && t < 1.5 * 1.2);
        fx_free(f), free(x);
    }

    // the reverbs' tails hold the same energy whatever their time (Windows' Waves reverb does too)
    {
        double e[2];
        const float times[2] = {300, 2000};
        for (int k = 0; k < 2; k++) {
            const unsigned n = RATE * 4;
            float *x = calloc((size_t)n * 2, sizeof(float));
            struct fx *f = fx_new(FX_WAVES, 2, RATE);
            struct fx_waves w = {0, 0, times[k], 0.001f};
            fx_set(f, &w);
            x[0] = x[1] = 0.5f;
            run(f, x, n, BLOCK);
            e[k] = 0;
            for (unsigned i = 2 * 441; i < n * 2; i++) e[k] += (double)x[i] * x[i];
            fx_free(f), free(x);
        }
        printf("Waves reverb: an impulse's tail at 300 ms %.3f, at 2000 ms %.3f\n", e[0], e[1]);
        CHECK(fabs(10 * log10(e[0] / e[1])) < 1.0);
    }
    // float sound as Windows' compressor and distortion take it (measured on Windows 11): the compressor
    // leaves a full-scale tone alone; the game's distortion (edge 6) is a linear low-pass, +7.4 dB at
    // 100 Hz, -18.6 dB at 5 kHz
    {
        static const float freqs[3] = {100, 5000, 440};
        double gain[3];
        for (int k = 0; k < 3; k++) {
            const unsigned n = RATE;
            float *x = malloc((size_t)n * 2 * sizeof(float));
            const float amp = k == 2 ? 0.9f : 0.1f;
            for (unsigned i = 0; i < n; i++) x[i * 2] = x[i * 2 + 1] = amp * sinf(2 * 3.14159265f * freqs[k] * i / RATE);
            struct fx *f = fx_new(k == 2 ? FX_COMPRESSOR : FX_DISTORTION, 2, RATE);
            if (k < 2) {
                struct fx_distortion d = {-18, 6, 2400, 2400, 8000};
                fx_set(f, &d);
            } else {
                struct fx_compressor c = {0, 1, 100, -40, 20, 0};
                fx_set(f, &c);
            }
            fx_windows_float(f, 1);
            run(f, x, n, BLOCK);
            double e = 0;
            for (unsigned i = n / 2; i < n; i++) e += (double)x[i * 2] * x[i * 2];
            gain[k] = 10 * log10(e / (n / 2) / (amp * amp / 2));
            fx_free(f), free(x);
        }
        printf("float sound: distortion %.1f dB at 100 Hz, %.1f dB at 5 kHz; compressor %.2f dB\n", gain[0], gain[1], gain[2]);
        CHECK(fabs(gain[0] - 7.4) < 1 && fabs(gain[1] + 18.6) < 3.5 && fabs(gain[2]) < 0.05);
    }

    // the echo as Windows makes it (500 ms, mix and feedback 50 %): 0.25 dry, 0.2165 at 500 ms, 0.108 at 1 s
    {
        const unsigned n = RATE + 100;
        float *x = calloc((size_t)n * 2, sizeof(float));
        struct fx *f = fx_new(FX_ECHO, 2, RATE);
        x[0] = x[1] = 0.5f;
        run(f, x, n, BLOCK);
        CHECK(x[0] == 0.25f && fabsf(x[22050 * 2] - 0.21651f) < 1e-4f && fabsf(x[44100 * 2 + 1] - 0.10825f) < 1e-4f && x[100] == 0);
        fx_free(f), free(x);
    }
    // the parametric EQ as Windows makes it (440 Hz, 12 semitones, +15 dB): its first samples
    {
        float x[16 * 2] = {0.5f, 0.5f};
        struct fx *f = fx_new(FX_PARAMEQ, 2, RATE);
        struct fx_parameq p = {440, 12, 15};
        fx_set(f, &p);
        run(f, x, 16, BLOCK);
        CHECK(fabsf(x[0] - 0.5214f) < 1e-3f && fabsf(x[2] - 0.0423f) < 1e-3f && fabsf(x[4] - 0.0413f) < 1e-3f);
        fx_free(f);
    }

    // every effect at its defaults, mono and stereo, and every I3DL2 preset: finite; the cost per block
    for (int k = 0; k < FX_KINDS; k++)
        for (int ch = 1; ch <= 2; ch++) {
            const unsigned n = RATE * 2;
            float *x = malloc((size_t)n * ch * sizeof(float));
            for (unsigned i = 0; i < n * ch; i++) x[i] = noise() * 0.5f;
            struct fx *f = fx_new(k, ch, RATE);
            CHECK(f != NULL);
            if (!f) continue;
            const clock_t t0 = clock();
            for (unsigned i = 0; i < n; i += BLOCK) fx_process(f, x + (size_t)i * ch, i + BLOCK > n ? n - i : BLOCK);
            const double us = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 / (n / BLOCK);
            int finite = 1;
            for (unsigned i = 0; i < n * ch; i++) finite &= isfinite(x[i]) && fabsf(x[i]) < 8;
            CHECK(finite);
            if (ch == 2) printf("%-14s %.2f us a %u-frame block\n", fx_name(k), us, BLOCK);
            fx_free(f), free(x);
        }
    for (unsigned preset = 0; preset < 30; preset++) {
        struct fx_i3dl2 p;
        CHECK(fx_i3dl2_preset(preset, &p));   // (not all within SetAllParameters' ranges: CITY's Reverb is 2217)
        struct fx *f = fx_new(FX_I3DL2, 2, RATE);
        fx_set(f, &p);
        static float x[RATE * 2];
        for (unsigned i = 0; i < RATE * 2; i++) x[i] = i < 2000 ? noise() : 0;
        run(f, x, RATE, BLOCK);
        int finite = 1;
        for (unsigned i = 0; i < RATE * 2; i++) finite &= isfinite(x[i]) && fabsf(x[i]) < 8;
        CHECK(finite);
        fx_free(f);
    }
    struct fx_i3dl2 none;
    CHECK(!fx_i3dl2_preset(30, &none));
    CHECK(!fx_new(FX_I3DL2, 8, RATE));   // (one or two channels, as Windows' effects)

    printf("test_fxdsp: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
