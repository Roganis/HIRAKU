// SPDX-License-Identifier: GPL-3.0-or-later
// DirectSound's nine effects (dsdmo.dll's DMOs: gargle, chorus, flanger, echo, distortion,
// compressor, parametric EQ, I3DL2 reverb, Waves reverb) as HIRAKU's stand-ins, with the sound of
// runtime/pc64/fxdsp.c, where the system's own would leave the game's effector silent.
//
// The 64-bit PC beatmania IIDX's sound library makes each effect of its effector with
// CoCreateInstance(CLSCTX_INPROC_SERVER, IID_IUnknown), then asks it for IMediaObject,
// AllocateStreamingResources(), SetInputType(0) and SetOutputType(0) with one audio type
// (MEDIATYPE_Audio, MEDIASUBTYPE_PCM, FORMAT_WaveFormatEx, its mix's WAVEFORMATEX), IMediaObjectInPlace
// and the effect's own interface (IDirectSoundFXEcho8, IDirectSoundFXI3DL2Reverb8...); it then calls
// IMediaObjectInPlace::Process(size, data, 0, 0) on its sound, the effect's SetAllParameters /
// GetAllParameters, and FreeStreamingResources when the effect goes. It doesn't check the
// IMediaObject it asked for: a Windows 11 whose dsdmo.dll registers no I3DL2 reverb
// (CoCreateInstance: REGDB_E_CLASSNOTREG; builds 26300 and 28000, 2026) left it calling through a
// null pointer in dll_entry_init. Wine has all nine classes, but none of them does anything
// (AllocateStreamingResources and Process answer E_NOTIMPL, Wine 11.22): under Wine the game's
// effector was silent whatever it was set to.
//
// Which one the game gets (HK_PC64_REVERB):
//   (unset)       HIRAKU's under Wine and where Windows has no such class; Windows' own otherwise
//   "standin"     HIRAKU's always (tests; comparisons with Windows')
//   "passthrough" HIRAKU's objects with the effect left out (the sound unchanged: the stand-in as it
//                 was before its effects were made)
//   "off"         never HIRAKU's (Windows' or Wine's answer, as it is)
// HK_PC64_REVERB_LOG=1: each object's types, its parameters as the game sets them (the first 300
// calls), and the Process calls' count and time.
//
// The stand-in answers every IMediaObject call as a DMO does (one input and one output stream, PCM
// 8/16-bit or 32-bit float, one or two channels as Windows' effects take, output type = input type,
// in place or by ProcessInput/ProcessOutput), IMediaObjectInPlace (Process, Clone, GetLatency: none)
// and the effect's interface (its parameters checked against their ranges; the I3DL2 reverb's presets
// and quality).
#define COBJMACROS
#include "pc64.h"
#include "fxdsp.h"

#include <dsound.h>
#include <mediaerr.h>
#include <mediaobj.h>
#include <mmreg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// (the parameters' layouts are DirectSound's)
_Static_assert(sizeof(struct fx_gargle) == sizeof(DSFXGargle), "gargle");
_Static_assert(sizeof(struct fx_chorus) == sizeof(DSFXChorus) && sizeof(struct fx_chorus) == sizeof(DSFXFlanger), "chorus");
_Static_assert(sizeof(struct fx_echo) == sizeof(DSFXEcho), "echo");
_Static_assert(sizeof(struct fx_distortion) == sizeof(DSFXDistortion), "distortion");
_Static_assert(sizeof(struct fx_compressor) == sizeof(DSFXCompressor), "compressor");
_Static_assert(sizeof(struct fx_parameq) == sizeof(DSFXParamEq), "parameq");
_Static_assert(sizeof(struct fx_i3dl2) == sizeof(DSFXI3DL2Reverb) && offsetof(struct fx_i3dl2, hf_reference) == offsetof(DSFXI3DL2Reverb, flHFReference), "i3dl2");
_Static_assert(sizeof(struct fx_waves) == sizeof(DSFXWavesReverb), "waves");

// each effect's class and interface, in fxdsp.h's order
static const struct { GUID clsid, iid; } g_fx[FX_KINDS] = {
    {{0xDAFD8210, 0x5711, 0x4B91, {0x9F, 0xE3, 0xF7, 0x5B, 0x7A, 0xE2, 0x79, 0xBF}}, {0xd616f352, 0xd622, 0x11ce, {0xaa, 0xc5, 0x00, 0x20, 0xaf, 0x0b, 0x99, 0xa3}}},
    {{0xEFE6629C, 0x81F7, 0x4281, {0xBD, 0x91, 0xC9, 0xD6, 0x04, 0xA9, 0x5A, 0xF6}}, {0x880842e3, 0x145f, 0x43e6, {0xa9, 0x34, 0xa7, 0x18, 0x06, 0xe5, 0x05, 0x47}}},
    {{0xEFCA3D92, 0xDFD8, 0x4672, {0xA6, 0x03, 0x74, 0x20, 0x89, 0x4B, 0xAD, 0x98}}, {0x903e9878, 0x2c92, 0x4072, {0x9b, 0x2c, 0xea, 0x68, 0xf5, 0x39, 0x67, 0x83}}},
    {{0xEF3E932C, 0xD40B, 0x4F51, {0x8C, 0xCF, 0x3F, 0x98, 0xF1, 0xB2, 0x9D, 0x5D}}, {0x8bd28edf, 0x50db, 0x4e92, {0xa2, 0xbd, 0x44, 0x54, 0x88, 0xd1, 0xed, 0x42}}},
    {{0xEF114C90, 0xCD1D, 0x484E, {0x96, 0xE5, 0x09, 0xCF, 0xAF, 0x91, 0x2A, 0x21}}, {0x8ecf4326, 0x455f, 0x4d8b, {0xbd, 0xa9, 0x8d, 0x5d, 0x3e, 0x9e, 0x3e, 0x0b}}},
    {{0xEF011F79, 0x4000, 0x406D, {0x87, 0xAF, 0xBF, 0xFB, 0x3F, 0xC3, 0x9D, 0x57}}, {0x4bbd1154, 0x62f6, 0x4e2c, {0xa1, 0x5c, 0xd3, 0xb6, 0xc4, 0x17, 0xf7, 0xa0}}},
    {{0x120CED89, 0x3BF4, 0x4173, {0xA1, 0x32, 0x3C, 0xB4, 0x06, 0xCF, 0x32, 0x31}}, {0xc03ca9fe, 0xfe90, 0x4204, {0x80, 0x78, 0x82, 0x33, 0x4c, 0xd1, 0x77, 0xda}}},
    {{0xEF985E71, 0xD5C7, 0x42D4, {0xBA, 0x4D, 0x2D, 0x07, 0x3E, 0x2E, 0x96, 0xF4}}, {0x4b166a6a, 0x0d66, 0x43f3, {0x80, 0xe3, 0xee, 0x62, 0x80, 0xde, 0xe1, 0xa4}}},
    {{0x87FC0268, 0x9A55, 0x4360, {0x95, 0xAA, 0x00, 0x4A, 0x1D, 0x9D, 0xE2, 0x6C}}, {0x46858c3a, 0x0dc6, 0x45e3, {0xb7, 0x60, 0xd4, 0xee, 0xf1, 0x6c, 0xb3, 0x25}}},
};
static const GUID g_iid_mo = {0xd8ad0f58, 0x5494, 0x4102, {0x97, 0xc5, 0xec, 0x79, 0x8e, 0x59, 0xbc, 0xf4}};   // IID_IMediaObject
static const GUID g_iid_ip = {0x651b9ad0, 0x0fc7, 0x4aa9, {0x95, 0x38, 0xd8, 0x99, 0x31, 0x01, 0x07, 0x41}};   // IID_IMediaObjectInPlace
static const GUID g_iid_unk = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID g_audio = {0x73647561, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};   // MEDIATYPE_Audio
static const GUID g_pcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};     // MEDIASUBTYPE_PCM
static const GUID g_float = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};   // MEDIASUBTYPE_IEEE_FLOAT
static const GUID g_wfx = {0x05589f81, 0xc356, 0x11ce, {0xbf, 0x01, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a}};     // FORMAT_WaveFormatEx

// (DMO stream flags mingw's mediaobj.h lacks: Microsoft's values)
#ifndef DMO_INPUT_STREAMF_WHOLE_SAMPLES
#define DMO_INPUT_STREAMF_WHOLE_SAMPLES 0x1
#define DMO_INPUT_STREAMF_FIXED_SAMPLE_SIZE 0x4
#define DMO_OUTPUT_STREAMF_WHOLE_SAMPLES 0x1
#define DMO_OUTPUT_STREAMF_FIXED_SAMPLE_SIZE 0x4
#endif

// The effects' own interfaces: IUnknown's three, SetAllParameters, GetAllParameters (and the I3DL2
// reverb's SetPreset, GetPreset, SetQuality, GetQuality): one table serves them all
struct fx_iface;
typedef struct {
    HRESULT(WINAPI *QueryInterface)(struct fx_iface *, REFIID, void **);
    ULONG(WINAPI *AddRef)(struct fx_iface *);
    ULONG(WINAPI *Release)(struct fx_iface *);
    HRESULT(WINAPI *SetAllParameters)(struct fx_iface *, const void *);
    HRESULT(WINAPI *GetAllParameters)(struct fx_iface *, void *);
    HRESULT(WINAPI *SetPreset)(struct fx_iface *, DWORD);
    HRESULT(WINAPI *GetPreset)(struct fx_iface *, DWORD *);
    HRESULT(WINAPI *SetQuality)(struct fx_iface *, LONG);
    HRESULT(WINAPI *GetQuality)(struct fx_iface *, LONG *);
} fx_vtbl;
struct fx_iface { const fx_vtbl *lpVtbl; };

struct standin {
    IMediaObject mo;
    IMediaObjectInPlace ip;
    struct fx_iface fx;
    int kind;
    int pass;                   // HK_PC64_REVERB=passthrough: the effect left out
    volatile LONG refs;
    CRITICAL_SECTION lock;
    int typed[2];               // input, output type set
    DMO_MEDIA_TYPE type[2];     // (pbFormat: a copy of its own)
    IMediaBuffer *pending;      // ProcessInput's buffer not yet all handed out
    DWORD pending_at;           // ... bytes of it handed out
    union { struct fx_i3dl2 i3dl2; unsigned char any[64]; } params;
    unsigned char said[64];     // (the parameters last logged)
    int said_any;
    LONG preset, quality;
    struct fx *dsp;             // the sound (made once the types say its channels and rate)
    float *scratch;             // PCM's samples as floats
    size_t scratch_n;
    unsigned id;                // (the log's name for it)
};

#define FROM(p, member) ((struct standin *)((char *)(p) - offsetof(struct standin, member)))

// ---- HK_PC64_REVERB_LOG ----
static int log_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("HK_PC64_REVERB_LOG") && *getenv("HK_PC64_REVERB_LOG") == '1';
    return on;
}
static volatile LONG g_ids, g_lines, g_process[FX_KINDS];
static volatile LONG64 g_process_ns[FX_KINDS], g_process_max_ns[FX_KINDS], g_frames[FX_KINDS];
static int say(void) { return log_on() && InterlockedIncrement(&g_lines) <= 3000; }
static void describe(int kind, const void *v, char *out, size_t n) {
    switch (kind) {
    case FX_GARGLE: { const struct fx_gargle *p = v; snprintf(out, n, "rate %lu Hz, wave %lu", (unsigned long)p->rate_hz, (unsigned long)p->wave_shape); break; }
    case FX_CHORUS: case FX_FLANGER: {
        const struct fx_chorus *p = v;
        snprintf(out, n, "wet %.1f, depth %.1f, feedback %.1f, frequency %.2f Hz, waveform %ld, delay %.2f ms, phase %ld", (double)p->wet_dry_mix,
                 (double)p->depth, (double)p->feedback, (double)p->frequency, (long)p->waveform, (double)p->delay, (long)p->phase);
        break;
    }
    case FX_ECHO: { const struct fx_echo *p = v; snprintf(out, n, "wet %.1f, feedback %.1f, delays %.1f/%.1f ms, pan %ld", (double)p->wet_dry_mix, (double)p->feedback, (double)p->left_delay, (double)p->right_delay, (long)p->pan_delay); break; }
    case FX_DISTORTION: { const struct fx_distortion *p = v; snprintf(out, n, "gain %.1f dB, edge %.1f, post EQ %.0f Hz / %.0f Hz, low-pass %.0f Hz", (double)p->gain, (double)p->edge, (double)p->post_eq_center, (double)p->post_eq_bandwidth, (double)p->pre_lowpass_cutoff); break; }
    case FX_COMPRESSOR: { const struct fx_compressor *p = v; snprintf(out, n, "gain %.1f dB, attack %.2f ms, release %.0f ms, threshold %.1f dB, ratio %.1f, predelay %.1f ms", (double)p->gain, (double)p->attack, (double)p->release, (double)p->threshold, (double)p->ratio, (double)p->predelay); break; }
    case FX_PARAMEQ: { const struct fx_parameq *p = v; snprintf(out, n, "centre %.0f Hz, bandwidth %.1f semitones, gain %.2f dB", (double)p->center, (double)p->bandwidth, (double)p->gain); break; }
    case FX_I3DL2: {
        const struct fx_i3dl2 *p = v;
        snprintf(out, n, "room %ld, roomHF %ld, rolloff %.2f, decay %.2f s, decayHF %.2f, reflections %ld, reflections delay %.3f s, reverb %ld, "
                 "reverb delay %.3f s, diffusion %.0f, density %.0f, HF reference %.0f Hz", (long)p->room, (long)p->room_hf, (double)p->rolloff,
                 (double)p->decay_time, (double)p->decay_hf_ratio, (long)p->reflections, (double)p->reflections_delay, (long)p->reverb,
                 (double)p->reverb_delay, (double)p->diffusion, (double)p->density, (double)p->hf_reference);
        break;
    }
    case FX_WAVES: { const struct fx_waves *p = v; snprintf(out, n, "in gain %.1f dB, mix %.1f dB, time %.0f ms, HF ratio %.3f", (double)p->in_gain, (double)p->reverb_mix, (double)p->reverb_time, (double)p->hf_rt_ratio); break; }
    default: snprintf(out, n, "?");
    }
}
static void log_process_totals(void) {
    char text[900] = "";
    for (int k = 0; k < FX_KINDS; k++) {
        if (!g_process[k]) continue;
        const size_t l = strlen(text);
        snprintf(text + l, sizeof text - l, "%s%s %ld (%.1f us mean, %.1f us most, %.0f frames each)", l ? "; " : "", fx_name(k), (long)g_process[k],
                 g_process_ns[k] / 1000.0 / g_process[k], g_process_max_ns[k] / 1000.0, (double)g_frames[k] / g_process[k]);
    }
    pc64_log("sound effects: picture %u: Process calls so far: %s", pc64_frames, *text ? text : "none");
}

// ---- the types ----
// the format's samples are floats: its tag says so (or an extensible format's sub-format); the type's
// subtype doesn't (the game gives MEDIASUBTYPE_PCM with its float mix's format)
static int is_float_format(const DMO_MEDIA_TYPE *t) {
    const WAVEFORMATEX *w = (const WAVEFORMATEX *)t->pbFormat;
    if (w->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return 1;
    if (w->wFormatTag == WAVE_FORMAT_EXTENSIBLE && t->cbFormat >= sizeof(WAVEFORMATEXTENSIBLE))
        return ((const WAVEFORMATEXTENSIBLE *)w)->SubFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT;
    return 0;
}
static int valid_type(const DMO_MEDIA_TYPE *t) {
    if (!t || memcmp(&t->majortype, &g_audio, sizeof(GUID)) || memcmp(&t->formattype, &g_wfx, sizeof(GUID))) return 0;
    if (memcmp(&t->subtype, &g_float, sizeof(GUID)) && memcmp(&t->subtype, &g_pcm, sizeof(GUID))) return 0;
    if (!t->pbFormat || t->cbFormat < sizeof(WAVEFORMATEX)) return 0;
    const WAVEFORMATEX *w = (const WAVEFORMATEX *)t->pbFormat;
    const int bits = w->wBitsPerSample;
    if (w->nChannels < 1 || w->nChannels > 2 || w->nSamplesPerSec < 8000 || w->nSamplesPerSec > 192000) return 0;   // (Windows' effects: mono or stereo)
    if (is_float_format(t) ? bits != 32 : bits != 8 && bits != 16) return 0;
    if (w->nBlockAlign != w->nChannels * bits / 8) return 0;
    if (w->wFormatTag != WAVE_FORMAT_PCM && w->wFormatTag != WAVE_FORMAT_IEEE_FLOAT && w->wFormatTag != WAVE_FORMAT_EXTENSIBLE) return 0;
    return 1;
}
static void free_type(DMO_MEDIA_TYPE *t) {
    if (t->pbFormat) CoTaskMemFree(t->pbFormat);
    if (t->pUnk) IUnknown_Release(t->pUnk);
    memset(t, 0, sizeof *t);
}
static HRESULT copy_type(DMO_MEDIA_TYPE *to, const DMO_MEDIA_TYPE *from) {
    *to = *from;
    to->pUnk = NULL;
    to->pbFormat = NULL;
    if (from->cbFormat) {
        if (!(to->pbFormat = CoTaskMemAlloc(from->cbFormat))) return E_OUTOFMEMORY;
        memcpy(to->pbFormat, from->pbFormat, from->cbFormat);
    }
    return S_OK;
}
static const WAVEFORMATEX *format(struct standin *s) { return s->typed[0] ? (const WAVEFORMATEX *)s->type[0].pbFormat : NULL; }
static DWORD block(struct standin *s) { return s->typed[0] ? format(s)->nBlockAlign : 0; }

// ---- the sound itself (the lock held) ----
static void process_bytes(struct standin *s, BYTE *data, DWORD size) {
    const WAVEFORMATEX *w = format(s);
    if (s->pass || !w || !size) return;
    if (!s->dsp) {
        if (!(s->dsp = fx_new(s->kind, w->nChannels, (int)w->nSamplesPerSec))) return;
        fx_set(s->dsp, &s->params);
        fx_windows_float(s->dsp, w->wBitsPerSample == 32);   // (as Windows' own read float sound)
    }
    const unsigned frames = size / w->nBlockAlign, n = frames * w->nChannels;
    LARGE_INTEGER a, b, f;
    QueryPerformanceCounter(&a);
    if (w->wBitsPerSample == 32) fx_process(s->dsp, (float *)data, frames);   // (valid_type: 32 bits are floats)
    else if (!fx_is_dry(s->dsp)) {
        if (s->scratch_n < n) {
            free(s->scratch);
            s->scratch_n = 0;
            if (!(s->scratch = malloc(n * sizeof(float)))) return;
            s->scratch_n = n;
        }
        if (w->wBitsPerSample == 16) {
            const int16_t *p = (const int16_t *)data;
            for (unsigned i = 0; i < n; i++) s->scratch[i] = p[i] * (1.0f / 32768);
        } else
            for (unsigned i = 0; i < n; i++) s->scratch[i] = (data[i] - 128) * (1.0f / 128);
        fx_process(s->dsp, s->scratch, frames);
        if (w->wBitsPerSample == 16) {
            int16_t *p = (int16_t *)data;
            for (unsigned i = 0; i < n; i++) {
                const float v = s->scratch[i] * 32768;
                p[i] = (int16_t)(v >= 32767 ? 32767 : v <= -32768 ? -32768 : v);
            }
        } else
            for (unsigned i = 0; i < n; i++) {
                const float v = s->scratch[i] * 128 + 128;
                data[i] = (BYTE)(v >= 255 ? 255 : v <= 0 ? 0 : v);
            }
    }
    QueryPerformanceCounter(&b);
    QueryPerformanceFrequency(&f);
    const LONG64 ns = (b.QuadPart - a.QuadPart) * 1000000000LL / f.QuadPart;
    const LONG c = InterlockedIncrement(&g_process[s->kind]);
    InterlockedAdd64(&g_process_ns[s->kind], ns);
    InterlockedAdd64(&g_frames[s->kind], frames);
    if (ns > g_process_max_ns[s->kind]) g_process_max_ns[s->kind] = ns;   // (a log's figure: a race costs nothing)
    static volatile LONG logged_at = -1;   // (and every 600 pictures: which effects run when)
    const LONG at = (LONG)(pc64_frames / 600);
    if (log_on() && (c == 1 || InterlockedExchange(&logged_at, at) != at)) log_process_totals();
}

// ---- IUnknown, for the three ----
static HRESULT query(struct standin *s, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &g_iid_unk) || IsEqualGUID(iid, &g_iid_mo)) *out = &s->mo;
    else if (IsEqualGUID(iid, &g_iid_ip)) *out = &s->ip;
    else if (IsEqualGUID(iid, &g_fx[s->kind].iid)) *out = &s->fx;
    else {
        if (log_on())
            pc64_log("sound effects: %s #%u asked for {%08lx-%04x-%04x-...}: not one of its interfaces", fx_name(s->kind), s->id,
                     (unsigned long)iid->Data1, iid->Data2, iid->Data3);
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&s->refs);
    return S_OK;
}
static ULONG add_ref(struct standin *s) { return (ULONG)InterlockedIncrement(&s->refs); }
static ULONG release(struct standin *s) {
    const LONG n = InterlockedDecrement(&s->refs);
    if (!n) {
        free_type(&s->type[0]);
        free_type(&s->type[1]);
        if (s->pending) IMediaBuffer_Release(s->pending);
        fx_free(s->dsp);
        free(s->scratch);
        DeleteCriticalSection(&s->lock);
        free(s);
    }
    return (ULONG)n;
}

// ---- IMediaObject ----
static HRESULT WINAPI mo_QueryInterface(IMediaObject *i, REFIID iid, void **out) { return query(FROM(i, mo), iid, out); }
static ULONG WINAPI mo_AddRef(IMediaObject *i) { return add_ref(FROM(i, mo)); }
static ULONG WINAPI mo_Release(IMediaObject *i) { return release(FROM(i, mo)); }
static HRESULT WINAPI mo_GetStreamCount(IMediaObject *i, DWORD *in, DWORD *out) {
    (void)i;
    if (!in || !out) return E_POINTER;
    *in = *out = 1;
    return S_OK;
}
static HRESULT WINAPI mo_GetInputStreamInfo(IMediaObject *i, DWORD index, DWORD *flags) {
    (void)i;
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    if (!flags) return E_POINTER;
    *flags = DMO_INPUT_STREAMF_WHOLE_SAMPLES | DMO_INPUT_STREAMF_FIXED_SAMPLE_SIZE;
    return S_OK;
}
static HRESULT WINAPI mo_GetOutputStreamInfo(IMediaObject *i, DWORD index, DWORD *flags) {
    (void)i;
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    if (!flags) return E_POINTER;
    *flags = DMO_OUTPUT_STREAMF_WHOLE_SAMPLES | DMO_OUTPUT_STREAMF_FIXED_SAMPLE_SIZE;
    return S_OK;
}
// the types it takes: PCM, then float (partial: no format); an output's is the input's when set
static HRESULT get_type(struct standin *s, int out, DWORD index, DWORD n, DMO_MEDIA_TYPE *t) {
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    HRESULT r = S_OK;
    EnterCriticalSection(&s->lock);
    if (out && s->typed[0]) {
        if (n) r = DMO_E_NO_MORE_ITEMS;
        else if (t) r = copy_type(t, &s->type[0]);
    } else if (n > 1) r = DMO_E_NO_MORE_ITEMS;
    else if (t) {
        memset(t, 0, sizeof *t);
        t->majortype = g_audio;
        t->subtype = n ? g_float : g_pcm;
    }
    LeaveCriticalSection(&s->lock);
    return r;
}
static HRESULT WINAPI mo_GetInputType(IMediaObject *i, DWORD index, DWORD n, DMO_MEDIA_TYPE *t) { return get_type(FROM(i, mo), 0, index, n, t); }
static HRESULT WINAPI mo_GetOutputType(IMediaObject *i, DWORD index, DWORD n, DMO_MEDIA_TYPE *t) { return get_type(FROM(i, mo), 1, index, n, t); }
static HRESULT set_type(struct standin *s, int out, DWORD index, const DMO_MEDIA_TYPE *t, DWORD flags) {
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    HRESULT r = S_OK;
    EnterCriticalSection(&s->lock);
    if (flags & DMO_SET_TYPEF_CLEAR) {
        if (!(flags & DMO_SET_TYPEF_TEST_ONLY)) free_type(&s->type[out]), s->typed[out] = 0;
    } else if (!t) r = E_POINTER;
    else if (!valid_type(t)) r = DMO_E_TYPE_NOT_ACCEPTED;
    else if (s->typed[!out] && (s->type[!out].cbFormat != t->cbFormat || memcmp(&s->type[!out].subtype, &t->subtype, sizeof(GUID)) ||
                                memcmp(s->type[!out].pbFormat, t->pbFormat, t->cbFormat)))
        r = DMO_E_TYPE_NOT_ACCEPTED;   // (the output is the input's type)
    else if (!(flags & DMO_SET_TYPEF_TEST_ONLY)) {
        free_type(&s->type[out]);
        r = copy_type(&s->type[out], t);
        s->typed[out] = SUCCEEDED(r);
        if (!out) fx_free(s->dsp), s->dsp = NULL;   // (made again for this format)
    }
    LeaveCriticalSection(&s->lock);
    if (say()) {
        const WAVEFORMATEX *w = t && t->pbFormat && t->cbFormat >= sizeof(WAVEFORMATEX) ? (const WAVEFORMATEX *)t->pbFormat : NULL;
        pc64_log("sound effects: %s #%u %s(flags %lx): subtype {%08lx-...}, format tag %#x, %u channels, %lu Hz, %u bits: %08lx", fx_name(s->kind),
                 s->id, out ? "SetOutputType" : "SetInputType", (unsigned long)flags, t ? (unsigned long)t->subtype.Data1 : 0ul, w ? w->wFormatTag : 0,
                 w ? w->nChannels : 0, w ? (unsigned long)w->nSamplesPerSec : 0ul, w ? w->wBitsPerSample : 0, (unsigned long)r);
    }
    return r;
}
static HRESULT WINAPI mo_SetInputType(IMediaObject *i, DWORD index, const DMO_MEDIA_TYPE *t, DWORD flags) {
    return set_type(FROM(i, mo), 0, index, t, flags);
}
static HRESULT WINAPI mo_SetOutputType(IMediaObject *i, DWORD index, const DMO_MEDIA_TYPE *t, DWORD flags) {
    return set_type(FROM(i, mo), 1, index, t, flags);
}
static HRESULT current(struct standin *s, int out, DWORD index, DMO_MEDIA_TYPE *t) {
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    if (!t) return E_POINTER;
    EnterCriticalSection(&s->lock);
    const HRESULT r = s->typed[out] ? copy_type(t, &s->type[out]) : (HRESULT)DMO_E_TYPE_NOT_SET;
    LeaveCriticalSection(&s->lock);
    return r;
}
static HRESULT WINAPI mo_GetInputCurrentType(IMediaObject *i, DWORD index, DMO_MEDIA_TYPE *t) { return current(FROM(i, mo), 0, index, t); }
static HRESULT WINAPI mo_GetOutputCurrentType(IMediaObject *i, DWORD index, DMO_MEDIA_TYPE *t) { return current(FROM(i, mo), 1, index, t); }
static HRESULT WINAPI mo_GetInputSizeInfo(IMediaObject *i, DWORD index, DWORD *size, DWORD *lookahead, DWORD *align) {
    struct standin *s = FROM(i, mo);
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    if (!size || !lookahead || !align) return E_POINTER;
    if (!s->typed[0]) return DMO_E_TYPE_NOT_SET;
    *size = block(s), *lookahead = 0, *align = 1;
    return S_OK;
}
static HRESULT WINAPI mo_GetOutputSizeInfo(IMediaObject *i, DWORD index, DWORD *size, DWORD *align) {
    struct standin *s = FROM(i, mo);
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    if (!size || !align) return E_POINTER;
    if (!s->typed[1]) return DMO_E_TYPE_NOT_SET;
    *size = block(s), *align = 1;
    return S_OK;
}
static HRESULT WINAPI mo_GetInputMaxLatency(IMediaObject *i, DWORD index, REFERENCE_TIME *latency) {
    (void)i;
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    if (!latency) return E_POINTER;
    *latency = 0;   // (no look-ahead: each block comes out as it goes in)
    return S_OK;
}
static HRESULT WINAPI mo_SetInputMaxLatency(IMediaObject *i, DWORD index, REFERENCE_TIME latency) {
    (void)i, (void)latency;
    return index ? DMO_E_INVALIDSTREAMINDEX : E_NOTIMPL;
}
static HRESULT WINAPI mo_Flush(IMediaObject *i) {
    struct standin *s = FROM(i, mo);
    EnterCriticalSection(&s->lock);
    if (s->pending) IMediaBuffer_Release(s->pending), s->pending = NULL;
    if (s->dsp) fx_reset(s->dsp);
    LeaveCriticalSection(&s->lock);
    return S_OK;
}
static HRESULT WINAPI mo_Discontinuity(IMediaObject *i, DWORD index) {
    (void)i;
    return index ? DMO_E_INVALIDSTREAMINDEX : S_OK;
}
// (nothing to allocate: answered whether the types are set or not, as the game asks before setting them)
static HRESULT WINAPI mo_AllocateStreamingResources(IMediaObject *i) {
    (void)i;
    return S_OK;
}
static HRESULT WINAPI mo_FreeStreamingResources(IMediaObject *i) {
    struct standin *s = FROM(i, mo);
    EnterCriticalSection(&s->lock);
    if (s->dsp) fx_reset(s->dsp);
    LeaveCriticalSection(&s->lock);
    if (log_on()) {
        pc64_log("sound effects: %s #%u FreeStreamingResources", fx_name(s->kind), s->id);
        log_process_totals();
    }
    return S_OK;
}
static HRESULT WINAPI mo_GetInputStatus(IMediaObject *i, DWORD index, DWORD *flags) {
    struct standin *s = FROM(i, mo);
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    if (!flags) return E_POINTER;
    EnterCriticalSection(&s->lock);
    *flags = s->pending ? 0 : DMO_INPUT_STATUSF_ACCEPT_DATA;
    LeaveCriticalSection(&s->lock);
    return S_OK;
}
static HRESULT WINAPI mo_ProcessInput(IMediaObject *i, DWORD index, IMediaBuffer *buffer, DWORD flags, REFERENCE_TIME start, REFERENCE_TIME length) {
    struct standin *s = FROM(i, mo);
    (void)flags, (void)start, (void)length;
    if (index) return DMO_E_INVALIDSTREAMINDEX;
    if (!buffer) return E_POINTER;
    HRESULT r = S_OK;
    EnterCriticalSection(&s->lock);
    if (!s->typed[0] || !s->typed[1]) r = DMO_E_TYPE_NOT_SET;
    else if (s->pending) r = DMO_E_NOTACCEPTING;
    else {
        IMediaBuffer_AddRef(buffer);
        s->pending = buffer;
        s->pending_at = 0;
    }
    LeaveCriticalSection(&s->lock);
    return r;
}
// the input buffer's sound through the effect into the output's, as much as it holds, whole blocks
// (the rest next time)
static HRESULT WINAPI mo_ProcessOutput(IMediaObject *i, DWORD flags, DWORD count, DMO_OUTPUT_DATA_BUFFER *out, DWORD *status) {
    struct standin *s = FROM(i, mo);
    (void)flags;
    if (!out || !status) return E_POINTER;
    if (count != 1) return E_INVALIDARG;
    *status = 0;
    out[0].dwStatus = 0;
    EnterCriticalSection(&s->lock);
    HRESULT r = S_FALSE;
    if (!s->typed[0] || !s->typed[1]) r = DMO_E_TYPE_NOT_SET;
    else if (s->pending && out[0].pBuffer) {
        BYTE *from = NULL, *to = NULL;
        DWORD have = 0, used = 0, room = 0;
        r = IMediaBuffer_GetBufferAndLength(s->pending, &from, &have);
        if (SUCCEEDED(r)) r = IMediaBuffer_GetBufferAndLength(out[0].pBuffer, &to, &used);
        if (SUCCEEDED(r)) r = IMediaBuffer_GetMaxLength(out[0].pBuffer, &room);
        if (SUCCEEDED(r)) {
            const DWORD b = block(s) ? block(s) : 1, left = have > s->pending_at ? have - s->pending_at : 0;
            DWORD n = room > used ? room - used : 0;
            if (n > left) n = left;
            n -= n % b;
            memmove(to + used, from + s->pending_at, n);
            process_bytes(s, to + used, n);
            s->pending_at += n;
            r = IMediaBuffer_SetLength(out[0].pBuffer, used + n);
            if (SUCCEEDED(r)) {
                if (s->pending_at + b > have) IMediaBuffer_Release(s->pending), s->pending = NULL;   // all of it out
                else out[0].dwStatus |= DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE;
                out[0].dwStatus |= DMO_OUTPUT_DATA_BUFFERF_SYNCPOINT;
                r = n ? S_OK : S_FALSE;
            }
        }
    }
    LeaveCriticalSection(&s->lock);
    return r;
}
static HRESULT WINAPI mo_Lock(IMediaObject *i, LONG lock) {
    struct standin *s = FROM(i, mo);
    if (lock) EnterCriticalSection(&s->lock);
    else LeaveCriticalSection(&s->lock);
    return S_OK;
}
static IMediaObjectVtbl g_mo = {mo_QueryInterface, mo_AddRef, mo_Release, mo_GetStreamCount, mo_GetInputStreamInfo, mo_GetOutputStreamInfo,
                                mo_GetInputType, mo_GetOutputType, mo_SetInputType, mo_SetOutputType, mo_GetInputCurrentType,
                                mo_GetOutputCurrentType, mo_GetInputSizeInfo, mo_GetOutputSizeInfo, mo_GetInputMaxLatency,
                                mo_SetInputMaxLatency, mo_Flush, mo_Discontinuity, mo_AllocateStreamingResources,
                                mo_FreeStreamingResources, mo_GetInputStatus, mo_ProcessInput, mo_ProcessOutput, mo_Lock};

// ---- IMediaObjectInPlace ----
static struct standin *make(int kind, int pass);
static HRESULT WINAPI ip_QueryInterface(IMediaObjectInPlace *i, REFIID iid, void **out) { return query(FROM(i, ip), iid, out); }
static ULONG WINAPI ip_AddRef(IMediaObjectInPlace *i) { return add_ref(FROM(i, ip)); }
static ULONG WINAPI ip_Release(IMediaObjectInPlace *i) { return release(FROM(i, ip)); }
static HRESULT WINAPI ip_Process(IMediaObjectInPlace *i, ULONG size, BYTE *data, REFERENCE_TIME start, DWORD flags) {
    struct standin *s = FROM(i, ip);
    (void)start, (void)flags;
    if (!data && size) return E_POINTER;
    EnterCriticalSection(&s->lock);
    const HRESULT r = s->typed[0] && s->typed[1] ? S_OK : DMO_E_TYPE_NOT_SET;
    if (r == S_OK) process_bytes(s, data, size - size % block(s));
    LeaveCriticalSection(&s->lock);
    return r;
}
static HRESULT WINAPI ip_Clone(IMediaObjectInPlace *i, IMediaObjectInPlace **out) {
    struct standin *s = FROM(i, ip), *c;
    if (!out) return E_POINTER;
    if (!(c = make(s->kind, s->pass))) return E_OUTOFMEMORY;
    EnterCriticalSection(&s->lock);
    for (int k = 0; k < 2; k++)
        if (s->typed[k]) c->typed[k] = SUCCEEDED(copy_type(&c->type[k], &s->type[k]));
    c->params = s->params, c->preset = s->preset, c->quality = s->quality;
    LeaveCriticalSection(&s->lock);
    *out = &c->ip;
    return S_OK;
}
static HRESULT WINAPI ip_GetLatency(IMediaObjectInPlace *i, REFERENCE_TIME *latency) {
    (void)i;
    if (!latency) return E_POINTER;
    *latency = 0;
    return S_OK;
}
static IMediaObjectInPlaceVtbl g_ip = {ip_QueryInterface, ip_AddRef, ip_Release, ip_Process, ip_Clone, ip_GetLatency};

// ---- the effect's own interface ----
static HRESULT WINAPI fx_QueryInterface(struct fx_iface *i, REFIID iid, void **out) { return query(FROM(i, fx), iid, out); }
static ULONG WINAPI fx_AddRef(struct fx_iface *i) { return add_ref(FROM(i, fx)); }
static ULONG WINAPI fx_Release(struct fx_iface *i) { return release(FROM(i, fx)); }
static void put_params(struct standin *s, const void *p) {   // (the lock held)
    memcpy(&s->params, p, fx_params_size(s->kind));
    if (s->dsp) fx_set(s->dsp, &s->params);
}
static HRESULT WINAPI fx_SetAllParameters(struct fx_iface *i, const void *p) {
    struct standin *s = FROM(i, fx);
    if (!p) return E_POINTER;
    const int ok = fx_valid(s->kind, p);
    const size_t n = fx_params_size(s->kind);
    if (log_on() && (!s->said_any || memcmp(s->said, p, n)) && say()) {   // (each object's changes; the main picture's count)
        char text[400];
        describe(s->kind, p, text, sizeof text);
        memcpy(s->said, p, n), s->said_any = 1;
        pc64_log("sound effects: picture %u: %s #%u SetAllParameters(%s)%s", pc64_frames, fx_name(s->kind), s->id, text, ok ? "" : ": out of range, refused");
    }
    if (!ok) return E_INVALIDARG;
    EnterCriticalSection(&s->lock);
    put_params(s, p);
    LeaveCriticalSection(&s->lock);
    return S_OK;
}
static HRESULT WINAPI fx_GetAllParameters(struct fx_iface *i, void *p) {
    struct standin *s = FROM(i, fx);
    if (!p) return E_POINTER;
    EnterCriticalSection(&s->lock);
    memcpy(p, &s->params, fx_params_size(s->kind));
    LeaveCriticalSection(&s->lock);
    return S_OK;
}
// (the I3DL2 reverb's alone)
static HRESULT WINAPI fx_SetPreset(struct fx_iface *i, DWORD preset) {
    struct standin *s = FROM(i, fx);
    struct fx_i3dl2 p;
    if (say()) pc64_log("sound effects: %s #%u SetPreset(%lu)", fx_name(s->kind), s->id, (unsigned long)preset);
    if (!fx_i3dl2_preset(preset, &p)) return E_INVALIDARG;
    EnterCriticalSection(&s->lock);
    s->preset = (LONG)preset;
    put_params(s, &p);
    LeaveCriticalSection(&s->lock);
    return S_OK;
}
static HRESULT WINAPI fx_GetPreset(struct fx_iface *i, DWORD *preset) {
    if (!preset) return E_POINTER;
    *preset = (DWORD)FROM(i, fx)->preset;
    return S_OK;
}
static HRESULT WINAPI fx_SetQuality(struct fx_iface *i, LONG quality) {   // (kept; HIRAKU's reverb has one quality)
    struct standin *s = FROM(i, fx);
    if (say()) pc64_log("sound effects: %s #%u SetQuality(%ld)", fx_name(s->kind), s->id, (long)quality);
    if (quality < DSFX_I3DL2REVERB_QUALITY_MIN || quality > DSFX_I3DL2REVERB_QUALITY_MAX) return E_INVALIDARG;
    s->quality = quality;
    return S_OK;
}
static HRESULT WINAPI fx_GetQuality(struct fx_iface *i, LONG *quality) {
    if (!quality) return E_POINTER;
    *quality = FROM(i, fx)->quality;
    return S_OK;
}
static const fx_vtbl g_fxv = {fx_QueryInterface, fx_AddRef, fx_Release, fx_SetAllParameters, fx_GetAllParameters,
                              fx_SetPreset, fx_GetPreset, fx_SetQuality, fx_GetQuality};

static struct standin *make(int kind, int pass) {
    struct standin *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->mo.lpVtbl = &g_mo;
    s->ip.lpVtbl = &g_ip;
    s->fx.lpVtbl = &g_fxv;
    s->kind = kind, s->pass = pass;
    s->refs = 1;
    s->id = (unsigned)InterlockedIncrement(&g_ids);
    InitializeCriticalSection(&s->lock);
    fx_defaults(kind, &s->params);
    s->quality = DSFX_I3DL2REVERB_QUALITY_DEFAULT;
    return s;
}

static int kind_of(REFCLSID c) {
    for (int k = 0; k < FX_KINDS; k++)
        if (IsEqualGUID(c, &g_fx[k].clsid)) return k;
    return -1;
}
int pc64_dsfx_clsid(REFCLSID c) { return kind_of(c) >= 0; }

// The game's CoCreateInstance of an effect (sound.c): see the top for whose
HRESULT pc64_dsfx_create(pc64_cocreate_fn real, REFCLSID c, LPUNKNOWN outer, DWORD ctx, REFIID iid, void **out) {
    const int kind = kind_of(c);
    const char *mode = getenv("HK_PC64_REVERB");
    const int forced = mode && !strcmp(mode, "standin"), pass = mode && !strcmp(mode, "passthrough"), never = mode && !strcmp(mode, "off");
    const int wine = !never && !forced && !pass && pc64_under_wine();
    if (kind < 0 || outer || never) return real(c, outer, ctx, iid, out);   // (an aggregate: never asked so; left to Windows)
    HRESULT h = forced || pass || wine ? REGDB_E_CLASSNOTREG : real(c, outer, ctx, iid, out);
    if (h != REGDB_E_CLASSNOTREG || !out) {
        if (log_on()) pc64_log("sound effects: the %s: Windows' own (%08lx)", fx_name(kind), (unsigned long)h);
        return h;
    }
    struct standin *s = make(kind, pass);
    if (!s) return E_OUTOFMEMORY;
    h = query(s, iid, out);
    release(s);
    static volatile LONG said[FX_KINDS];
    if (InterlockedExchange(&said[kind], 1) == 0)
        pc64_log("sound: the DirectSound %s effect: HIRAKU's%s", fx_name(kind),
                 pass ? ", the effect left out (HK_PC64_REVERB=passthrough)"
                 : forced ? " (HK_PC64_REVERB=standin)"
                 : wine ? " (Wine's own does nothing)"
                        : " (Windows has no such effect here)");
    return h;
}
