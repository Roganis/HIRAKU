// SPDX-License-Identifier: GPL-3.0-or-later
// The nine DirectSound effects (Windows' dsdmo.dll: gargle, chorus, flanger, echo, distortion,
// compressor, parametric EQ, I3DL2 reverb, Waves reverb) as HIRAKU's own sound code, for the
// stand-in DMOs of runtime/pc64/reverb.c. Plain C with no Windows header: the unit test
// (tests/pc/test_fxdsp.c) builds it natively.
//
// Each effect's parameters are its DirectSound structure's (DSFXEcho, DSFXI3DL2Reverb...: the same
// layout, the same units), checked against their ranges by fx_valid. Sound is processed in place,
// interleaved 32-bit float, one or two channels (Windows' effects take no more), at any rate. Each
// effect's wet sound is added to the dry with no delay on the dry part.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum fx_kind { FX_GARGLE, FX_CHORUS, FX_FLANGER, FX_ECHO, FX_DISTORTION, FX_COMPRESSOR, FX_PARAMEQ, FX_I3DL2, FX_WAVES, FX_KINDS };

struct fx_gargle { uint32_t rate_hz, wave_shape; };   // DSFXGargle (wave: 0 triangle, 1 square)
struct fx_chorus { float wet_dry_mix, depth, feedback, frequency; int32_t waveform; float delay; int32_t phase; };   // DSFXChorus, DSFXFlanger
struct fx_echo { float wet_dry_mix, feedback, left_delay, right_delay; int32_t pan_delay; };   // DSFXEcho
struct fx_distortion { float gain, edge, post_eq_center, post_eq_bandwidth, pre_lowpass_cutoff; };   // DSFXDistortion
struct fx_compressor { float gain, attack, release, threshold, ratio, predelay; };   // DSFXCompressor
struct fx_parameq { float center, bandwidth, gain; };   // DSFXParamEq
struct fx_i3dl2 {   // DSFXI3DL2Reverb
    int32_t room, room_hf;
    float rolloff, decay_time, decay_hf_ratio;
    int32_t reflections;
    float reflections_delay;
    int32_t reverb;
    float reverb_delay, diffusion, density, hf_reference;
};
struct fx_waves { float in_gain, reverb_mix, reverb_time, hf_rt_ratio; };   // DSFXWavesReverb

struct fx;
const char *fx_name(int kind);
size_t fx_params_size(int kind);
void fx_defaults(int kind, void *params);              // Windows' documented defaults
int fx_valid(int kind, const void *params);            // every value within its range
int fx_i3dl2_preset(unsigned preset, struct fx_i3dl2 *p);   // DSFX_I3DL2_ENVIRONMENT_PRESET_* (0-29): 1, or 0 for none

// A new effect for CHANNELS (1 or 2) at RATE, with its defaults (NULL: no memory, or a bad format)
struct fx *fx_new(int kind, int channels, int rate);
void fx_free(struct fx *f);
void fx_set(struct fx *f, const void *params);         // (valid ones: fx_valid first)
void fx_get(const struct fx *f, void *params);
void fx_reset(struct fx *f);                           // its tails and phases back to silence
void fx_process(struct fx *f, float *sound, unsigned frames);
// Waves' reverb and the I3DL2's room levels: this effect adds nothing to the sound now (its wet
// level is at its lowest) - the dry sound then goes through as it is, bit for bit
int fx_is_dry(const struct fx *f);
// The sound is 32-bit float, as the game's is: the compressor and the distortion then do what
// Windows' do with float sound (measured on Windows 11: they read float samples as 16-bit ones, so
// the compressor never acts and the distortion is a loud linear low-pass); off (the default) for
// sound at full scale 1 from 16-bit samples
void fx_windows_float(struct fx *f, int on);

#ifdef __cplusplus
}
#endif
