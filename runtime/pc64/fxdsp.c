// SPDX-License-Identifier: GPL-3.0-or-later
// The nine DirectSound effects as HIRAKU's own sound code (fxdsp.h). None of it is Microsoft's: each
// effect is made from what its parameters mean (DirectX's documentation of DSFX*), then measured
// against Windows 11's dsdmo.dll (an impulse, a tone and noise hits through each, float stereo at
// 44.1 kHz as the 64-bit PC beatmania IIDX feeds them, the game's own settings where the rig's logs
// gave them; the owner's test VM, 2026-12-05):
// - echo, parametric EQ, gargle: Windows' samples (echo: dry x (1 - mix), echoes x mix with the
//   line's input scaled by sqrt(1 - feedback^2); EQ: a peaking biquad, bandwidth in semitones / 12
//   octaves; gargle: a triangle from 0);
// - distortion and compressor: Windows' own reading of float sound, as 16-bit samples (fx_windows_float):
//   its compressor never acts on it and its distortion is a loud linear low-pass, matched within 3 dB;
// - Waves reverb: its dry/wet balance (equal power: 0.866 dry at -6 dB, none at 0 dB) and its tail's
//   energy and decay as Windows' (within about 2 dB), but not its samples: HIRAKU's own network;
// - chorus, flanger: the same kind of sound (modulated delays with feedback, Windows' levels for an
//   impulse), not the same samples;
// - I3DL2 reverb: HIRAKU's own, from the I3DL2 parameters' meaning alone (Windows 11 builds of 2026
//   have no such effect to compare with): early reflections from the reflections' delay, and from the
//   reverb's delay a feedback delay network of eight lines whose decay is set from DecayTime and
//   DecayHFRatio, its level from Room, Reflections and Reverb.
#include "fxdsp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979f

// ---- the parameters: sizes, defaults, ranges, presets ----
static const size_t g_size[FX_KINDS] = {sizeof(struct fx_gargle), sizeof(struct fx_chorus), sizeof(struct fx_chorus), sizeof(struct fx_echo),
                                        sizeof(struct fx_distortion), sizeof(struct fx_compressor), sizeof(struct fx_parameq),
                                        sizeof(struct fx_i3dl2), sizeof(struct fx_waves)};
static const char *const g_names[FX_KINDS] = {"gargle", "chorus", "flanger", "echo", "distortion", "compressor", "parametric EQ", "I3DL2 reverb", "Waves reverb"};
const char *fx_name(int kind) { return kind >= 0 && kind < FX_KINDS ? g_names[kind] : "?"; }
size_t fx_params_size(int kind) { return kind >= 0 && kind < FX_KINDS ? g_size[kind] : 0; }

// DSFX_I3DL2_ENVIRONMENT_PRESET_* (dsound.h's I3DL2_ENVIRONMENT_PRESET_* values)
static const struct fx_i3dl2 g_presets[30] = {
    {-1000, -100, 0, 1.49f, 0.83f, -2602, 0.007f, 200, 0.011f, 100, 100, 5000},    {-1000, -100, 0, 1.49f, 0.83f, -2602, 0.007f, 200, 0.011f, 100, 100, 5000},
    {-1000, -6000, 0, 0.17f, 0.10f, -1204, 0.001f, 207, 0.002f, 100, 100, 5000},   {-1000, -454, 0, 0.40f, 0.83f, -1646, 0.002f, 53, 0.003f, 100, 100, 5000},
    {-1000, -1200, 0, 1.49f, 0.54f, -370, 0.007f, 1030, 0.011f, 100, 60, 5000},    {-1000, -6000, 0, 0.50f, 0.10f, -1376, 0.003f, -1104, 0.004f, 100, 100, 5000},
    {-1000, -300, 0, 2.31f, 0.64f, -711, 0.012f, 83, 0.017f, 100, 100, 5000},      {-1000, -476, 0, 4.32f, 0.59f, -789, 0.020f, -289, 0.030f, 100, 100, 5000},
    {-1000, -500, 0, 3.92f, 0.70f, -1230, 0.020f, -2, 0.029f, 100, 100, 5000},     {-1000, 0, 0, 2.91f, 1.30f, -602, 0.015f, -302, 0.022f, 100, 100, 5000},
    {-1000, -698, 0, 7.24f, 0.33f, -1166, 0.020f, 16, 0.030f, 100, 100, 5000},     {-1000, -1000, 0, 10.05f, 0.23f, -602, 0.020f, 198, 0.030f, 100, 100, 5000},
    {-1000, -4000, 0, 0.30f, 0.10f, -1831, 0.002f, -1630, 0.030f, 100, 100, 5000}, {-1000, -300, 0, 1.49f, 0.59f, -1219, 0.007f, 441, 0.011f, 100, 100, 5000},
    {-1000, -237, 0, 2.70f, 0.79f, -1214, 0.013f, 395, 0.020f, 100, 100, 5000},    {-1000, -270, 0, 1.49f, 0.86f, -1204, 0.007f, -4, 0.011f, 100, 100, 5000},
    {-1000, -3300, 0, 1.49f, 0.54f, -2560, 0.162f, -613, 0.088f, 79, 100, 5000},   {-1000, -800, 0, 1.49f, 0.67f, -2273, 0.007f, 2217, 0.011f, 50, 100, 5000},
    {-1000, -2500, 0, 1.49f, 0.21f, -2780, 0.300f, -2014, 0.100f, 27, 100, 5000},  {-1000, -1000, 0, 1.49f, 0.83f, -10000, 0.061f, 500, 0.025f, 100, 100, 5000},
    {-1000, -2000, 0, 1.49f, 0.50f, -2466, 0.179f, -2514, 0.100f, 21, 100, 5000},  {-1000, 0, 0, 1.65f, 1.50f, -1363, 0.008f, -1153, 0.012f, 100, 100, 5000},
    {-1000, -1000, 0, 2.81f, 0.14f, 429, 0.014f, 648, 0.011f, 80, 60, 5000},       {-1000, -4000, 0, 1.49f, 0.10f, -449, 0.007f, 1700, 0.011f, 100, 100, 5000},
    {-1000, -600, 0, 1.10f, 0.83f, -400, 0.005f, 500, 0.010f, 100, 100, 5000},     {-1000, -600, 0, 1.30f, 0.83f, -1000, 0.010f, -200, 0.020f, 100, 100, 5000},
    {-1000, -600, 0, 1.50f, 0.83f, -1600, 0.020f, -1000, 0.040f, 100, 100, 5000},  {-1000, -600, 0, 1.80f, 0.70f, -1300, 0.015f, -800, 0.030f, 100, 100, 5000},
    {-1000, -600, 0, 1.80f, 0.70f, -2000, 0.030f, -1400, 0.060f, 100, 100, 5000},  {-1000, -200, 0, 1.30f, 0.90f, 0, 0.002f, 0, 0.010f, 100, 75, 5000},
};
int fx_i3dl2_preset(unsigned preset, struct fx_i3dl2 *p) {
    if (preset >= 30) return 0;
    *p = g_presets[preset];
    return 1;
}

void fx_defaults(int kind, void *params) {
    switch (kind) {
    case FX_GARGLE: *(struct fx_gargle *)params = (struct fx_gargle){20, 0}; break;
    case FX_CHORUS: *(struct fx_chorus *)params = (struct fx_chorus){50, 10, 25, 1.1f, 1, 16, 3}; break;
    case FX_FLANGER: *(struct fx_chorus *)params = (struct fx_chorus){50, 100, -50, 0.25f, 1, 2, 2}; break;
    case FX_ECHO: *(struct fx_echo *)params = (struct fx_echo){50, 50, 500, 500, 0}; break;
    case FX_DISTORTION: *(struct fx_distortion *)params = (struct fx_distortion){-18, 15, 2400, 2400, 8000}; break;
    case FX_COMPRESSOR: *(struct fx_compressor *)params = (struct fx_compressor){0, 10, 200, -20, 3, 4}; break;
    case FX_PARAMEQ: *(struct fx_parameq *)params = (struct fx_parameq){8000, 12, 0}; break;
    case FX_I3DL2: *(struct fx_i3dl2 *)params = g_presets[0]; break;
    case FX_WAVES: *(struct fx_waves *)params = (struct fx_waves){0, 0, 1000, 0.001f}; break;
    }
}

#define IN(v, lo, hi) ((v) >= (lo) && (v) <= (hi))
int fx_valid(int kind, const void *params) {
    if (!params) return 0;
    switch (kind) {
    case FX_GARGLE: {
        const struct fx_gargle *p = params;
        return IN(p->rate_hz, 1u, 1000u) && p->wave_shape <= 1;
    }
    case FX_CHORUS: case FX_FLANGER: {
        const struct fx_chorus *p = params;
        return IN(p->wet_dry_mix, 0, 100) && IN(p->depth, 0, 100) && IN(p->feedback, -99, 99) && IN(p->frequency, 0, 10) &&
               IN(p->waveform, 0, 1) && IN(p->delay, 0, kind == FX_CHORUS ? 20 : 4) && IN(p->phase, 0, 4);
    }
    case FX_ECHO: {
        const struct fx_echo *p = params;
        return IN(p->wet_dry_mix, 0, 100) && IN(p->feedback, 0, 100) && IN(p->left_delay, 1, 2000) && IN(p->right_delay, 1, 2000) &&
               IN(p->pan_delay, 0, 1);
    }
    case FX_DISTORTION: {
        const struct fx_distortion *p = params;
        return IN(p->gain, -60, 0) && IN(p->edge, 0, 100) && IN(p->post_eq_center, 100, 8000) && IN(p->post_eq_bandwidth, 100, 8000) &&
               IN(p->pre_lowpass_cutoff, 100, 8000);
    }
    case FX_COMPRESSOR: {
        const struct fx_compressor *p = params;
        return IN(p->gain, -60, 60) && IN(p->attack, 0.01f, 500) && IN(p->release, 50, 3000) && IN(p->threshold, -60, 0) &&
               IN(p->ratio, 1, 100) && IN(p->predelay, 0, 4);
    }
    case FX_PARAMEQ: {
        const struct fx_parameq *p = params;
        return IN(p->center, 80, 16000) && IN(p->bandwidth, 1, 36) && IN(p->gain, -15, 15);
    }
    case FX_I3DL2: {
        const struct fx_i3dl2 *p = params;
        return IN(p->room, -10000, 0) && IN(p->room_hf, -10000, 0) && IN(p->rolloff, 0, 10) && IN(p->decay_time, 0.1f, 20) &&
               IN(p->decay_hf_ratio, 0.1f, 2) && IN(p->reflections, -10000, 1000) && IN(p->reflections_delay, 0, 0.3f) &&
               IN(p->reverb, -10000, 2000) && IN(p->reverb_delay, 0, 0.1f) && IN(p->diffusion, 0, 100) && IN(p->density, 0, 100) &&
               IN(p->hf_reference, 20, 20000);
    }
    case FX_WAVES: {
        const struct fx_waves *p = params;
        return IN(p->in_gain, -96, 0) && IN(p->reverb_mix, -96, 0) && IN(p->reverb_time, 0.001f, 3000) && IN(p->hf_rt_ratio, 0.001f, 0.999f);
    }
    }
    return 0;
}

// ---- pieces ----
static inline float flush(float v) { return fabsf(v) < 1e-20f ? 0.0f : v; }   // (no denormals in the tails)

struct line {   // a delay line: a power of two long
    float *b;
    unsigned mask, at;
};
static int line_make(struct line *l, unsigned need) {
    unsigned n = 16;
    while (n < need + 4) n <<= 1;
    l->b = calloc(n, sizeof(float));
    l->mask = n - 1, l->at = 0;
    return l->b != NULL;
}
static inline void line_put(struct line *l, float v) { l->b[l->at++ & l->mask] = flush(v); }
static inline float line_tap(const struct line *l, unsigned d) { return l->b[(l->at - d) & l->mask]; }   // d >= 1: the sample put d ago
static inline float line_frac(const struct line *l, float d) {   // (linear between two)
    if (d < 1) d = 1;
    const unsigned i = (unsigned)d;
    const float f = d - (float)i, a = line_tap(l, i), b = line_tap(l, i + 1);
    return a + (b - a) * f;
}
static void line_clear(struct line *l) {
    if (l->b) memset(l->b, 0, (l->mask + 1) * sizeof(float));
}

struct biquad { float b0, b1, b2, a1, a2, z1[2], z2[2]; };   // transposed direct form II, per channel
static inline float bq(struct biquad *q, int c, float x) {
    const float y = q->b0 * x + q->z1[c];
    q->z1[c] = flush(q->b1 * x - q->a1 * y + q->z2[c]);
    q->z2[c] = flush(q->b2 * x - q->a2 * y);
    return y;
}
static void bq_set(struct biquad *q, double b0, double b1, double b2, double a0, double a1, double a2) {
    q->b0 = (float)(b0 / a0), q->b1 = (float)(b1 / a0), q->b2 = (float)(b2 / a0), q->a1 = (float)(a1 / a0), q->a2 = (float)(a2 / a0);
}
static void bq_peak(struct biquad *q, double rate, double f, double octaves, double db) {   // (RBJ's cookbook)
    const double A = pow(10, db / 40), w = 2 * 3.14159265358979 * f / rate, s = sin(w), al = s * sinh(log(2) / 2 * octaves * w / s);
    bq_set(q, 1 + al * A, -2 * cos(w), 1 - al * A, 1 + al / A, -2 * cos(w), 1 - al / A);
}
static void bq_low(struct biquad *q, double rate, double f, double Q) {   // low-pass
    if (f > rate * 0.45) f = rate * 0.45;
    const double w = 2 * 3.14159265358979 * f / rate, al = sin(w) / (2 * Q), c = cos(w);
    bq_set(q, (1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
}

// A one-pole low-pass (y = x (1 - a) + y a: unity at 0 Hz) whose gain at F is R (R < 1); a = 0 for R >= 1
static float lowpass_for(double rate, double f, double r) {
    if (r >= 1) return 0;
    if (r < 1e-4) r = 1e-4;
    double c = cos(2 * 3.14159265358979 * f / rate);
    if (c > 0.9999) c = 0.9999;
    if (c < -1) c = -1;
    // (1 - a)^2 = r^2 (1 - 2 a c + a^2)
    const double r2 = r * r, A = 1 - r2, B = -2 * (1 - r2 * c), D = B * B - 4 * A * A;
    double a = D > 0 ? (-B - sqrt(D)) / (2 * A) : 0;
    if (a < 0) a = 0;
    if (a > 0.95) a = 0.95;   // (never darker: a line's sound would be gone in a few loops)
    return (float)a;
}

// ---- the late reverb: eight delay lines through a Householder matrix (both reverbs) ----
#define LINES 8
static const float g_line_ms[LINES] = {43.1f, 47.9f, 53.3f, 59.1f, 61.7f, 67.3f, 71.9f, 79.1f};
#define DIFFUSERS 3
static const float g_diff_ms[2][DIFFUSERS] = {{4.71f, 3.13f, 1.73f}, {5.03f, 3.37f, 1.91f}};
struct late {
    struct line l[LINES], ap[2][DIFFUSERS];
    unsigned len[LINES], ap_len[2][DIFFUSERS];
    float g[LINES], a[LINES], y[LINES];   // each line's loop gain, its low-pass and that one's state
    float ap_g, scale;
};
static int late_make(struct late *t, int rate) {
    for (int i = 0; i < LINES; i++)
        if (!line_make(&t->l[i], (unsigned)(g_line_ms[i] * rate / 1000) + 2)) return 0;
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < DIFFUSERS; i++) {
            t->ap_len[c][i] = (unsigned)(g_diff_ms[c][i] * rate / 1000);
            if (!t->ap_len[c][i]) t->ap_len[c][i] = 1;
            if (!line_make(&t->ap[c][i], t->ap_len[c][i] + 1)) return 0;
        }
    return 1;
}
static void late_free(struct late *t) {
    for (int i = 0; i < LINES; i++) free(t->l[i].b);
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < DIFFUSERS; i++) free(t->ap[c][i].b);
}
static void late_clear(struct late *t) {
    for (int i = 0; i < LINES; i++) line_clear(&t->l[i]), t->y[i] = 0;
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < DIFFUSERS; i++) line_clear(&t->ap[c][i]);
}
// T60 decay seconds at low frequencies, HF_T60 at HF_HZ; density 0-1 (the lines' lengths); diffusion
// 0-1; LEVEL the late sound's energy against its input's
static void late_set(struct late *t, int rate, float t60, float hf_t60, float hf_hz, float density, float diffusion, float level) {
    double sum = 0;
    for (int i = 0; i < LINES; i++) {
        unsigned n = (unsigned)(g_line_ms[i] * (0.45f + 0.55f * density) * rate / 1000);
        if (n < 2) n = 2;
        t->len[i] = n;
        const double sec = (double)n / rate;
        t->g[i] = (float)pow(10, -3 * sec / t60);
        t->a[i] = lowpass_for(rate, hf_hz, pow(10, -3 * sec / hf_t60) / t->g[i]);
        // the tail's energy for white sound in: each frequency's passes summed, 1 / (1 - g^2 |H|^2),
        // averaged over the band (the line's low-pass H; 64 frequencies)
        const double g2 = (double)t->g[i] * t->g[i], a = t->a[i];
        for (int j = 0; j < 64; j++) {
            const double w = 3.14159265358979 * (j + 0.5) / 64, h2 = (1 - a) * (1 - a) / (1 - 2 * a * cos(w) + a * a);
            sum += g2 * h2 / (1 - g2 * h2) / 64;   // (passes 1, 2...: the first read is already one loop down)
        }
    }
    t->ap_g = 0.62f * diffusion;
    // scaled so the whole tail's energy is the input's x level^2 (3/8: each output reads four of the
    // eight lines at 0.5, measured with the network as it is: tests/pc/test_fxdsp.c)
    t->scale = (float)(level / sqrt(0.375 * sum / LINES));
}
static inline float diffuse(struct late *t, int c, float x) {   // Schroeder all-passes: no change in energy
    for (int i = 0; i < DIFFUSERS; i++) {
        struct line *l = &t->ap[c][i];
        const float d = line_tap(l, t->ap_len[c][i]), v = x + t->ap_g * d;
        line_put(l, v);
        x = d - t->ap_g * v;
    }
    return x;
}
// one frame: inputs l, r in; the late sound out
static inline void late_run(struct late *t, float l, float r, float *ol, float *orr) {
    float o[LINES], s = 0;
    for (int i = 0; i < LINES; i++) {
        float v = line_tap(&t->l[i], t->len[i]) * t->g[i];
        v = t->y[i] = flush(v + (t->y[i] - v) * t->a[i]);   // (the line's high frequencies decay faster)
        o[i] = v, s += v;
    }
    s *= 2.0f / LINES;
    for (int i = 0; i < LINES; i++) line_put(&t->l[i], o[i] - s + ((i & 1) ? r : l) * 0.5f);
    *ol = (o[0] - o[2] + o[4] - o[6]) * 0.5f * t->scale;
    *orr = (o[1] - o[3] + o[5] - o[7]) * 0.5f * t->scale;
}

// ---- the effects ----
struct fx {
    int kind, ch, rate;
    union {
        struct fx_gargle gargle;
        struct fx_chorus chorus;
        struct fx_echo echo;
        struct fx_distortion distortion;
        struct fx_compressor compressor;
        struct fx_parameq parameq;
        struct fx_i3dl2 i3dl2;
        struct fx_waves waves;
    } p;
    double phase;              // gargle, chorus, flanger: the wave's, 0-1
    struct line l[2];          // chorus/flanger/echo: per channel; I3DL2: the input's
    struct biquad q[2];        // EQ; distortion: the low-pass before, the band after
    float env;                 // compressor
    float k[8];                // the coefficients each effect works from (fx_set)
    float hp[2];               // a one-pole's state per channel (I3DL2: room HF; distortion)
    float float_scale;         // fx_windows_float: 32768 (Windows' compressor and distortion's reading of float sound), or 1
    unsigned taps[2][6];       // I3DL2: the early reflections (frames back + 1), the late sound's start
    float tap_g[6];
    unsigned late_at;
    struct late *late;
    int dry;
};

struct fx *fx_new(int kind, int channels, int rate) {
    if (kind < 0 || kind >= FX_KINDS || channels < 1 || channels > 2 || rate < 8000 || rate > 192000) return NULL;
    struct fx *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->kind = kind, f->ch = channels, f->rate = rate, f->float_scale = 1;
    int ok = 1;
    for (int c = 0; c < channels && ok; c++) {
        if (kind == FX_CHORUS || kind == FX_FLANGER) ok = line_make(&f->l[c], (unsigned)(0.045f * rate));
        else if (kind == FX_ECHO) ok = line_make(&f->l[c], (unsigned)(2.001f * rate));
        else if (kind == FX_I3DL2) ok = line_make(&f->l[c], (unsigned)(0.45f * rate));
    }
    if (ok && (kind == FX_I3DL2 || kind == FX_WAVES)) ok = (f->late = calloc(1, sizeof *f->late)) && late_make(f->late, rate);
    if (!ok) {
        fx_free(f);
        return NULL;
    }
    unsigned char d[sizeof f->p];
    fx_defaults(kind, d);
    fx_set(f, d);
    return f;
}
void fx_free(struct fx *f) {
    if (!f) return;
    for (int c = 0; c < 2; c++) free(f->l[c].b);
    if (f->late) late_free(f->late), free(f->late);
    free(f);
}
void fx_reset(struct fx *f) {
    for (int c = 0; c < 2; c++) {
        line_clear(&f->l[c]);
        f->q[c].z1[0] = f->q[c].z1[1] = f->q[c].z2[0] = f->q[c].z2[1] = 0;
        f->hp[c] = 0;
    }
    if (f->late) late_clear(f->late);
    f->env = 0, f->phase = 0;
}
void fx_get(const struct fx *f, void *params) { memcpy(params, &f->p, g_size[f->kind]); }
int fx_is_dry(const struct fx *f) { return f->dry; }
void fx_windows_float(struct fx *f, int on) {
    f->float_scale = on ? 32768.0f : 1.0f;
    unsigned char p[sizeof f->p];
    memcpy(p, &f->p, sizeof p);
    fx_set(f, p);   // (the coefficients again)
}

static float db(float v) { return powf(10, v / 20); }

void fx_set(struct fx *f, const void *params) {
    memcpy(&f->p, params, g_size[f->kind]);
    const float r = (float)f->rate;
    const int was_dry = f->dry;
    f->dry = 0;
    switch (f->kind) {
    case FX_CHORUS: case FX_FLANGER:
        f->k[0] = f->p.chorus.wet_dry_mix / 100, f->k[1] = f->p.chorus.feedback / 100, f->k[2] = f->p.chorus.delay * r / 1000;
        f->k[3] = f->p.chorus.depth / 100, f->k[4] = (float)(f->p.chorus.phase - 2) * 0.25f;   // the right channel's wave ahead by
        break;
    case FX_ECHO: {
        const float fb = f->p.echo.feedback / 100;
        f->k[0] = f->p.echo.wet_dry_mix / 100, f->k[1] = fb, f->k[2] = sqrtf(fmaxf(0, 1 - fb * fb));
        f->k[3] = f->p.echo.left_delay * r / 1000, f->k[4] = f->p.echo.right_delay * r / 1000;
        break;
    }
    case FX_DISTORTION: {
        // Windows 11's, measured at its defaults (edge 15) and the game's (edge 6), float sound: a linear
        // low-pass (-3 dB near 1.1 kHz, -9 dB at 2.4 kHz, -26 at 5 kHz, -38 at 8 kHz; fitted here within
        // 3 dB from 300 Hz to 12 kHz by a one-pole at 1.4 kHz and a Q 0.5 low-pass at 3 kHz, scaled
        // with the post EQ's centre) and a gain of 1.49 dB an edge unit plus Gain + 16.45 dB (+7.4 dB at
        // edge 6, +20.8 at 15): its waveshaper's knee is at 16-bit full scale, which float sound never
        // reaches. With 16-bit sound the knee is at full scale (soft, not measured against Windows).
        const struct fx_distortion *p = &f->p.distortion;
        const float scale = p->post_eq_center / 2400;
        f->k[2] = lowpass_for(r, 1400 * scale, 0.70710678);
        bq_low(&f->q[0], r, 3000 * scale, 0.5);
        f->k[0] = db(1.49f * p->edge + p->gain + 16.45f);
        f->k[1] = f->float_scale;
        break;
    }
    case FX_COMPRESSOR: {
        const struct fx_compressor *p = &f->p.compressor;
        f->k[0] = expf(-1000.0f / (p->attack * r)), f->k[1] = expf(-1000.0f / (p->release * r));
        // (Windows 11's, measured: float sound read as 16-bit samples, so a float signal is ~90 dB
        // under any threshold and nothing is compressed; 16-bit sound compressed as asked)
        f->k[2] = p->threshold + 20 * log10f(f->float_scale), f->k[3] = 1 - 1 / p->ratio, f->k[4] = p->gain;
        break;
    }
    case FX_PARAMEQ:
        bq_peak(&f->q[0], r, fminf(f->p.parameq.center, r * 0.45f), f->p.parameq.bandwidth / 12, f->p.parameq.gain);
        f->dry = f->p.parameq.gain == 0;
        break;
    case FX_WAVES: {
        const struct fx_waves *p = &f->p.waves;
        const float wet = p->reverb_mix <= -96 ? 0 : db(p->reverb_mix);
        f->k[0] = db(p->in_gain), f->k[1] = wet, f->k[2] = sqrtf(1 - wet * wet);   // (equal power, as Windows': 0.866 dry at -6 dB, none at 0 dB)
        const float t60 = fmaxf(p->reverb_time / 1000, 0.01f);
        late_set(f->late, f->rate, t60, t60 * (0.3f + 0.7f * p->hf_rt_ratio), 12000, 1, 0.8f, 1.25f);
        f->dry = wet == 0;
        break;
    }
    case FX_I3DL2: {
        const struct fx_i3dl2 *p = &f->p.i3dl2;
        // (Room is the master level, Reflections and Reverb are relative to it: Room at its lowest, or a
        // sum at -100 dB or below, is none at all)
        const int off = p->room <= -10000;
        const float er = off || p->room + p->reflections <= -10000 ? 0 : fminf(db((float)(p->room + p->reflections) / 100), 1.0f);
        const float lr = off || p->room + p->reverb <= -10000 ? 0 : fminf(db((float)(p->room + p->reverb) / 100), 1.0f);
        // the early reflections: six taps a channel from the reflections' delay on, their energy er^2
        static const float ms[2][6] = {{0, 3.1f, 7.9f, 11.3f, 17.9f, 23.3f}, {1.7f, 5.3f, 9.6f, 14.2f, 19.1f, 26.9f}};
        static const float gains[6] = {0.84f, -0.71f, 0.60f, -0.50f, 0.42f, -0.35f};
        float e = 0;
        for (int i = 0; i < 6; i++) e += gains[i] * gains[i];
        for (int i = 0; i < 6; i++) f->tap_g[i] = gains[i] / sqrtf(e) * er;
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < 6; i++) {
                f->taps[c][i] = (unsigned)((p->reflections_delay + ms[c][i] / 1000) * r) + 1;   // (read after this frame's put)
            }
        f->late_at = (unsigned)((p->reflections_delay + p->reverb_delay) * r) + 1;
        f->k[0] = lowpass_for(r, p->hf_reference, db((float)p->room_hf / 100));   // room HF: the reverb's input low-passed
        late_set(f->late, f->rate, p->decay_time, p->decay_time * fminf(p->decay_hf_ratio, 1.0f), p->hf_reference, p->density / 100,
                 p->diffusion / 100, lr);
        f->dry = er == 0 && lr == 0;
        break;
    }
    }
    if (f->dry && !was_dry) fx_reset(f);
}

static inline float wave(int sine, double phase) {   // -1..1
    if (sine) return sinf(2 * PI * (float)phase);
    const float x = (float)(phase - floor(phase));
    return x < 0.5f ? 4 * x - 1 : 3 - 4 * x;
}

void fx_process(struct fx *f, float *x, unsigned frames) {
    const int ch = f->ch;
    const float r = (float)f->rate;
    if (f->dry) return;   // (the sound as it is)
    switch (f->kind) {
    case FX_GARGLE: {
        const double step = (double)f->p.gargle.rate_hz / r;
        for (unsigned n = 0; n < frames; n++) {
            const float p = (float)f->phase;
            const float m = f->p.gargle.wave_shape ? (p < 0.5f ? 0.0f : 1.0f) : (p < 0.5f ? 2 * p : 2 - 2 * p);
            for (int c = 0; c < ch; c++) x[n * ch + c] *= m;
            if ((f->phase += step) >= 1) f->phase -= 1;
        }
        break;
    }
    case FX_CHORUS: case FX_FLANGER: {
        const float mix = f->k[0], fb = f->k[1], base = f->k[2], depth = f->k[3];
        const int sine = f->p.chorus.waveform == 1;
        const double step = f->p.chorus.frequency / r;
        for (unsigned n = 0; n < frames; n++) {
            for (int c = 0; c < ch; c++) {
                const float lfo = wave(sine, f->phase + (c ? f->k[4] : 0) + 1);
                const float w = line_frac(&f->l[c], base * (1 + depth * lfo) + 1);
                const float in = x[n * ch + c];
                line_put(&f->l[c], in + fb * w);
                x[n * ch + c] = in * (1 - mix) + w * mix;
            }
            if ((f->phase += step) >= 1) f->phase -= 1;
        }
        break;
    }
    case FX_ECHO: {
        const float mix = f->k[0], fb = f->k[1], g = f->k[2];
        const float d[2] = {f->k[3], f->k[4]};
        const int pan = f->p.echo.pan_delay && ch == 2;
        for (unsigned n = 0; n < frames; n++) {
            float w[2] = {0, 0};
            for (int c = 0; c < ch; c++) w[c] = line_frac(&f->l[c], d[c]);
            for (int c = 0; c < ch; c++) {
                const float in = x[n * ch + c];
                line_put(&f->l[c], g * in + fb * w[pan ? 1 - c : c]);
                x[n * ch + c] = in * (1 - mix) + w[c] * mix;
            }
        }
        break;
    }
    case FX_DISTORTION: {
        const float gain = f->k[0], knee = f->k[1], a = f->k[2];
        for (unsigned n = 0; n < frames; n++)
            for (int c = 0; c < ch; c++) {
                const float in = x[n * ch + c];
                float v = f->hp[c] = flush(in + (f->hp[c] - in) * a);
                v *= gain;
                v = v / (1 + fabsf(v) / knee);   // (the shaper: soft above its knee)
                x[n * ch + c] = bq(&f->q[0], c, v);
            }
        break;
    }
    case FX_COMPRESSOR: {
        const float att = f->k[0], rel = f->k[1], thr = f->k[2], slope = f->k[3], gain = f->k[4];
        for (unsigned n = 0; n < frames; n++) {
            float peak = 0;
            for (int c = 0; c < ch; c++) peak = fmaxf(peak, fabsf(x[n * ch + c]));
            const float k = peak > f->env ? att : rel;
            f->env = flush(peak + (f->env - peak) * k);
            float lvl = f->env > 1e-6f ? 20 * log10f(f->env) : -120;
            const float over = lvl - thr;
            const float g = db(gain - (over > 0 ? over * slope : 0));
            for (int c = 0; c < ch; c++) x[n * ch + c] *= g;
        }
        break;
    }
    case FX_PARAMEQ:
        for (unsigned n = 0; n < frames; n++)
            for (int c = 0; c < ch; c++) x[n * ch + c] = bq(&f->q[0], c, x[n * ch + c]);
        break;
    case FX_WAVES: {
        const float in_g = f->k[0], wet = f->k[1], dry = f->k[2];
        for (unsigned n = 0; n < frames; n++) {
            const float l = x[n * ch], rr = ch == 2 ? x[n * ch + 1] : l;
            float ol, orr;
            late_run(f->late, diffuse(f->late, 0, l * in_g), diffuse(f->late, 1, rr * in_g), &ol, &orr);
            x[n * ch] = l * dry + ol * wet;
            if (ch == 2) x[n * ch + 1] = rr * dry + orr * wet;
        }
        break;
    }
    case FX_I3DL2: {
        const float a = f->k[0];
        for (unsigned n = 0; n < frames; n++) {
            float in[2], early[2] = {0, 0}, late_in[2] = {0, 0};
            for (int c = 0; c < 2; c++) {
                const int k = c < ch ? c : 0;
                in[c] = x[n * ch + k];
            }
            for (int c = 0; c < ch; c++) {   // the wet sound's input: its high frequencies at room HF
                const float v = f->hp[c] = flush(in[c] + (f->hp[c] - in[c]) * a);
                line_put(&f->l[c], v);
                float e = 0;
                for (int i = 0; i < 6; i++) e += line_tap(&f->l[c], f->taps[c][i]) * f->tap_g[i];
                early[c] = e;
                late_in[c] = line_tap(&f->l[c], f->late_at);
            }
            if (ch == 1) early[1] = early[0], late_in[1] = late_in[0];
            float ol, orr;
            late_run(f->late, diffuse(f->late, 0, late_in[0]), diffuse(f->late, 1, late_in[1]), &ol, &orr);
            x[n * ch] = in[0] + early[0] + ol;
            if (ch == 2) x[n * ch + 1] = in[1] + early[1] + orr;
        }
        break;
    }
    }
}
