// SPDX-License-Identifier: GPL-3.0-or-later
// DirectSound's I3DL2 reverb effect (GUID_DSFX_STANDARD_I3DL2REVERB, Windows' dsdmo.dll) where this
// Windows has none: HIRAKU's stand-in, the effect itself left out (the sound passes unchanged).
//
// The 64-bit PC beatmania IIDX's sound library (its DmoEffect class) makes this effect with
// CoCreateInstance(CLSCTX_INPROC_SERVER, IID_IUnknown), then asks it for IMediaObject,
// AllocateStreamingResources(), SetInputType(0) and SetOutputType(0) with one audio type
// (MEDIATYPE_Audio, MEDIASUBTYPE_PCM, FORMAT_WaveFormatEx, its mix's WAVEFORMATEX), IMediaObjectInPlace
// and IDirectSoundFXI3DL2Reverb8; it then calls IMediaObjectInPlace::Process(size, data, 0, 0) on its
// sound, IDirectSoundFXI3DL2Reverb8's SetAllParameters / GetAllParameters, and FreeStreamingResources
// when the effect goes. It doesn't check the IMediaObject it asked for: a Windows 11 whose dsdmo.dll
// registers no I3DL2 reverb (CoCreateInstance: REGDB_E_CLASSNOTREG, 2026-11-27 in a fresh VM) left it
// calling through a null pointer in dll_entry_init. Wine's dsdmo has the class, its Process a stub
// that leaves the sound as it is: under Wine the game has always played without this reverb, and the
// stand-in sounds the same.
//
// The stand-in answers every IMediaObject call as a DMO does (one input and one output stream, PCM or
// float types, output type = input type, in-place and ProcessInput/ProcessOutput both passing the
// sound through), IMediaObjectInPlace (Process, Clone, GetLatency) and the I3DL2 interface (the
// parameters checked against their ranges and kept, presets, quality).
//
// HK_PC64_REVERB: "standin" uses it even where Windows has the effect (tests; under Wine), "off"
// never (the game left to Windows' answer). HK_PC64_REVERB_LOG=1: its calls logged (the first few of
// each, then counts at FreeStreamingResources).
#define COBJMACROS
#include "pc64.h"

#include <dsound.h>
#include <mediaerr.h>
#include <mediaobj.h>
#include <mmreg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const GUID g_clsid = {0xEF985E71, 0xD5C7, 0x42D4, {0xBA, 0x4D, 0x2D, 0x07, 0x3E, 0x2E, 0x96, 0xF4}};   // GUID_DSFX_STANDARD_I3DL2REVERB
static const GUID g_iid_fx = {0x4b166a6a, 0x0d66, 0x43f3, {0x80, 0xe3, 0xee, 0x62, 0x80, 0xde, 0xe1, 0xa4}};   // IID_IDirectSoundFXI3DL2Reverb(8)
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

struct standin {
    IMediaObject mo;
    IMediaObjectInPlace ip;
    IDirectSoundFXI3DL2Reverb fx;
    volatile LONG refs;
    CRITICAL_SECTION lock;
    int typed[2];               // input, output type set
    DMO_MEDIA_TYPE type[2];     // (pbFormat: a copy of its own)
    IMediaBuffer *pending;      // ProcessInput's buffer not yet all handed out
    DWORD pending_at;           // ... bytes of it handed out
    DSFXI3DL2Reverb params;
    LONG preset, quality;
};

#define FROM(p, member) ((struct standin *)((char *)(p) - offsetof(struct standin, member)))

// ---- HK_PC64_REVERB_LOG ----
static int log_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("HK_PC64_REVERB_LOG") && *getenv("HK_PC64_REVERB_LOG") == '1';
    return on;
}
enum { C_SETIN, C_SETOUT, C_ALLOC, C_FREE, C_PROCESS, C_PIN, C_POUT, C_SETALL, C_GETALL, C_PRESET, C_QUALITY, C_OTHER, C_COUNT };
static volatile LONG g_calls[C_COUNT];
static const char *const g_call_names[C_COUNT] = {"SetInputType", "SetOutputType", "AllocateStreamingResources", "FreeStreamingResources",
                                                  "Process", "ProcessInput", "ProcessOutput", "SetAllParameters", "GetAllParameters",
                                                  "SetPreset", "SetQuality", "others"};
static int first(int c) { return InterlockedIncrement(&g_calls[c]) <= 4 && log_on(); }

// ---- the types ----
static int valid_type(const DMO_MEDIA_TYPE *t) {
    if (!t || memcmp(&t->majortype, &g_audio, sizeof(GUID)) || memcmp(&t->formattype, &g_wfx, sizeof(GUID))) return 0;
    if (memcmp(&t->subtype, &g_pcm, sizeof(GUID)) && memcmp(&t->subtype, &g_float, sizeof(GUID))) return 0;
    if (!t->pbFormat || t->cbFormat < sizeof(WAVEFORMATEX)) return 0;
    const WAVEFORMATEX *w = (const WAVEFORMATEX *)t->pbFormat;
    const int bits = w->wBitsPerSample;
    if (!w->nChannels || w->nChannels > 32 || !w->nSamplesPerSec) return 0;
    if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return 0;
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
static DWORD block(struct standin *s) { return s->typed[0] ? ((const WAVEFORMATEX *)s->type[0].pbFormat)->nBlockAlign : 0; }

// ---- IUnknown, for the three ----
static HRESULT query(struct standin *s, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &g_iid_unk) || IsEqualGUID(iid, &g_iid_mo)) *out = &s->mo;
    else if (IsEqualGUID(iid, &g_iid_ip)) *out = &s->ip;
    else if (IsEqualGUID(iid, &g_iid_fx)) *out = &s->fx;
    else {
        if (log_on())
            pc64_log("reverb stand-in: asked for {%08lx-%04x-%04x-...}: not one of its interfaces", (unsigned long)iid->Data1, iid->Data2, iid->Data3);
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
    if (first(out ? C_SETOUT : C_SETIN)) {
        const WAVEFORMATEX *w = t && t->pbFormat && t->cbFormat >= sizeof(WAVEFORMATEX) ? (const WAVEFORMATEX *)t->pbFormat : NULL;
        pc64_log("reverb stand-in: %s(flags %lx): subtype {%08lx-...}, format tag %#x, %u channels, %lu Hz, %u bits, block %u, cbFormat %lu",
                 out ? "SetOutputType" : "SetInputType", (unsigned long)flags, t ? (unsigned long)t->subtype.Data1 : 0ul,
                 w ? w->wFormatTag : 0, w ? w->nChannels : 0, w ? (unsigned long)w->nSamplesPerSec : 0ul, w ? w->wBitsPerSample : 0,
                 w ? w->nBlockAlign : 0, t ? (unsigned long)t->cbFormat : 0ul);
    }
    HRESULT r = S_OK;
    EnterCriticalSection(&s->lock);
    if (flags & DMO_SET_TYPEF_CLEAR) {
        if (!(flags & DMO_SET_TYPEF_TEST_ONLY)) free_type(&s->type[out]), s->typed[out] = 0;
    } else if (!t) r = E_POINTER;
    else if (!valid_type(t)) r = DMO_E_TYPE_NOT_ACCEPTED;
    else if (s->typed[!out] && (s->type[!out].cbFormat != t->cbFormat || memcmp(&s->type[!out].subtype, &t->subtype, sizeof(GUID)) ||
                                memcmp(s->type[!out].pbFormat, t->pbFormat, t->cbFormat)))
        r = DMO_E_TYPE_NOT_ACCEPTED;   // (the output is the input's type: the sound passes as it is)
    else if (!(flags & DMO_SET_TYPEF_TEST_ONLY)) {
        free_type(&s->type[out]);
        r = copy_type(&s->type[out], t);
        s->typed[out] = SUCCEEDED(r);
    }
    LeaveCriticalSection(&s->lock);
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
    const HRESULT r = s->typed[out] ? copy_type(t, &s->type[out]) : DMO_E_TYPE_NOT_SET;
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
    first(C_OTHER);
    EnterCriticalSection(&s->lock);
    if (s->pending) IMediaBuffer_Release(s->pending), s->pending = NULL;
    LeaveCriticalSection(&s->lock);
    return S_OK;
}
static HRESULT WINAPI mo_Discontinuity(IMediaObject *i, DWORD index) {
    (void)i;
    first(C_OTHER);
    return index ? DMO_E_INVALIDSTREAMINDEX : S_OK;
}
// (nothing to allocate: answered whether the types are set or not, as the game asks before setting them)
static HRESULT WINAPI mo_AllocateStreamingResources(IMediaObject *i) {
    (void)i;
    if (first(C_ALLOC)) pc64_log("reverb stand-in: AllocateStreamingResources");
    return S_OK;
}
static HRESULT WINAPI mo_FreeStreamingResources(IMediaObject *i) {
    (void)i;
    if (first(C_FREE)) {
        char text[512] = "";
        for (int c = 0; c < C_COUNT; c++) {
            const size_t l = strlen(text);
            snprintf(text + l, sizeof text - l, "%s%s %ld", l ? ", " : "", g_call_names[c], (long)g_calls[c]);
        }
        pc64_log("reverb stand-in: FreeStreamingResources; calls so far: %s", text);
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
    if (first(C_PIN)) pc64_log("reverb stand-in: ProcessInput(flags %lx)", (unsigned long)flags);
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
// the input buffer's sound into the output's, as much as it holds, whole blocks (the rest next time)
static HRESULT WINAPI mo_ProcessOutput(IMediaObject *i, DWORD flags, DWORD count, DMO_OUTPUT_DATA_BUFFER *out, DWORD *status) {
    struct standin *s = FROM(i, mo);
    (void)flags;
    if (first(C_POUT)) pc64_log("reverb stand-in: ProcessOutput(flags %lx, %lu buffers)", (unsigned long)flags, (unsigned long)count);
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
static struct standin *make(void);
static HRESULT WINAPI ip_QueryInterface(IMediaObjectInPlace *i, REFIID iid, void **out) { return query(FROM(i, ip), iid, out); }
static ULONG WINAPI ip_AddRef(IMediaObjectInPlace *i) { return add_ref(FROM(i, ip)); }
static ULONG WINAPI ip_Release(IMediaObjectInPlace *i) { return release(FROM(i, ip)); }
// the sound left as it is (the effect left out)
static HRESULT WINAPI ip_Process(IMediaObjectInPlace *i, ULONG size, BYTE *data, REFERENCE_TIME start, DWORD flags) {
    struct standin *s = FROM(i, ip);
    (void)start;
    if (first(C_PROCESS)) pc64_log("reverb stand-in: Process(%lu bytes, flags %lx)", (unsigned long)size, (unsigned long)flags);
    if (!data && size) return E_POINTER;
    if (!s->typed[0] || !s->typed[1]) return DMO_E_TYPE_NOT_SET;
    return S_OK;
}
static HRESULT WINAPI ip_Clone(IMediaObjectInPlace *i, IMediaObjectInPlace **out) {
    struct standin *s = FROM(i, ip), *c;
    if (!out) return E_POINTER;
    if (!(c = make())) return E_OUTOFMEMORY;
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

// ---- IDirectSoundFXI3DL2Reverb(8) ----
static HRESULT WINAPI fx_QueryInterface(IDirectSoundFXI3DL2Reverb *i, REFIID iid, void **out) { return query(FROM(i, fx), iid, out); }
static ULONG WINAPI fx_AddRef(IDirectSoundFXI3DL2Reverb *i) { return add_ref(FROM(i, fx)); }
static ULONG WINAPI fx_Release(IDirectSoundFXI3DL2Reverb *i) { return release(FROM(i, fx)); }
static const DSFXI3DL2Reverb g_defaults = {
    DSFX_I3DL2REVERB_ROOM_DEFAULT,        DSFX_I3DL2REVERB_ROOMHF_DEFAULT,          DSFX_I3DL2REVERB_ROOMROLLOFFFACTOR_DEFAULT,
    DSFX_I3DL2REVERB_DECAYTIME_DEFAULT,   DSFX_I3DL2REVERB_DECAYHFRATIO_DEFAULT,    DSFX_I3DL2REVERB_REFLECTIONS_DEFAULT,
    DSFX_I3DL2REVERB_REFLECTIONSDELAY_DEFAULT, DSFX_I3DL2REVERB_REVERB_DEFAULT,     DSFX_I3DL2REVERB_REVERBDELAY_DEFAULT,
    DSFX_I3DL2REVERB_DIFFUSION_DEFAULT,   DSFX_I3DL2REVERB_DENSITY_DEFAULT,         DSFX_I3DL2REVERB_HFREFERENCE_DEFAULT};
#define IN_RANGE(v, what) ((v) >= DSFX_I3DL2REVERB_##what##_MIN && (v) <= DSFX_I3DL2REVERB_##what##_MAX)
static HRESULT WINAPI fx_SetAllParameters(IDirectSoundFXI3DL2Reverb *i, const DSFXI3DL2Reverb *p) {
    struct standin *s = FROM(i, fx);
    if (!p) return E_POINTER;
    if (first(C_SETALL))
        pc64_log("reverb stand-in: SetAllParameters(room %ld, roomHF %ld, rolloff %.2f, decay %.2f s, decayHF %.2f, reflections %ld, "
                 "reflections delay %.3f s, reverb %ld, reverb delay %.3f s, diffusion %.0f, density %.0f, HF reference %.0f Hz)",
                 (long)p->lRoom, (long)p->lRoomHF, (double)p->flRoomRolloffFactor, (double)p->flDecayTime, (double)p->flDecayHFRatio,
                 (long)p->lReflections, (double)p->flReflectionsDelay, (long)p->lReverb, (double)p->flReverbDelay, (double)p->flDiffusion,
                 (double)p->flDensity, (double)p->flHFReference);
    if (!IN_RANGE(p->lRoom, ROOM) || !IN_RANGE(p->lRoomHF, ROOMHF) || !IN_RANGE(p->flRoomRolloffFactor, ROOMROLLOFFFACTOR) || !IN_RANGE(p->flDecayTime, DECAYTIME) ||
        !IN_RANGE(p->flDecayHFRatio, DECAYHFRATIO) || !IN_RANGE(p->lReflections, REFLECTIONS) || !IN_RANGE(p->flReflectionsDelay, REFLECTIONSDELAY) ||
        !IN_RANGE(p->lReverb, REVERB) || !IN_RANGE(p->flReverbDelay, REVERBDELAY) || !IN_RANGE(p->flDiffusion, DIFFUSION) || !IN_RANGE(p->flDensity, DENSITY) ||
        !IN_RANGE(p->flHFReference, HFREFERENCE))
        return E_INVALIDARG;
    EnterCriticalSection(&s->lock);
    s->params = *p;
    LeaveCriticalSection(&s->lock);
    return S_OK;
}
static HRESULT WINAPI fx_GetAllParameters(IDirectSoundFXI3DL2Reverb *i, DSFXI3DL2Reverb *p) {
    struct standin *s = FROM(i, fx);
    first(C_GETALL);
    if (!p) return E_POINTER;
    EnterCriticalSection(&s->lock);
    *p = s->params;
    LeaveCriticalSection(&s->lock);
    return S_OK;
}
// the environment presets (DSFX_I3DL2_ENVIRONMENT_PRESET_*, 0..29): kept; the default's values set
// (the others' values aren't in this stand-in: the effect is left out anyway)
static HRESULT WINAPI fx_SetPreset(IDirectSoundFXI3DL2Reverb *i, DWORD preset) {
    struct standin *s = FROM(i, fx);
    if (first(C_PRESET)) pc64_log("reverb stand-in: SetPreset(%lu)", (unsigned long)preset);
    if (preset > 29) return E_INVALIDARG;
    EnterCriticalSection(&s->lock);
    s->preset = (LONG)preset;
    if (!preset) s->params = g_defaults;
    LeaveCriticalSection(&s->lock);
    return S_OK;
}
static HRESULT WINAPI fx_GetPreset(IDirectSoundFXI3DL2Reverb *i, DWORD *preset) {
    if (!preset) return E_POINTER;
    *preset = (DWORD)FROM(i, fx)->preset;
    return S_OK;
}
static HRESULT WINAPI fx_SetQuality(IDirectSoundFXI3DL2Reverb *i, LONG quality) {
    if (first(C_QUALITY)) pc64_log("reverb stand-in: SetQuality(%ld)", (long)quality);
    if (!IN_RANGE(quality, QUALITY)) return E_INVALIDARG;
    FROM(i, fx)->quality = quality;
    return S_OK;
}
static HRESULT WINAPI fx_GetQuality(IDirectSoundFXI3DL2Reverb *i, LONG *quality) {
    if (!quality) return E_POINTER;
    *quality = FROM(i, fx)->quality;
    return S_OK;
}
static IDirectSoundFXI3DL2ReverbVtbl g_fx = {fx_QueryInterface, fx_AddRef,   fx_Release,     fx_SetAllParameters, fx_GetAllParameters,
                                             fx_SetPreset,      fx_GetPreset, fx_SetQuality, fx_GetQuality};

static struct standin *make(void) {
    struct standin *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->mo.lpVtbl = &g_mo;
    s->ip.lpVtbl = &g_ip;
    s->fx.lpVtbl = &g_fx;
    s->refs = 1;
    InitializeCriticalSection(&s->lock);
    s->params = g_defaults;
    s->quality = DSFX_I3DL2REVERB_QUALITY_DEFAULT;
    return s;
}

int pc64_reverb_clsid(REFCLSID c) { return IsEqualGUID(c, &g_clsid); }

// The game's CoCreateInstance of the effect (sound.c): Windows' answer, or the stand-in where Windows
// has no such class (or HK_PC64_REVERB=standin)
HRESULT pc64_reverb_create(pc64_cocreate_fn real, REFCLSID c, LPUNKNOWN outer, DWORD ctx, REFIID iid, void **out) {
    const char *mode = getenv("HK_PC64_REVERB");
    const int forced = mode && !strcmp(mode, "standin"), never = mode && !strcmp(mode, "off");
    HRESULT h = forced ? REGDB_E_CLASSNOTREG : real(c, outer, ctx, iid, out);
    if (outer) return h;   // (an aggregate: never asked so; left to Windows)
    if (h != REGDB_E_CLASSNOTREG || never || !out) return h;
    struct standin *s = make();
    if (!s) return E_OUTOFMEMORY;
    h = query(s, iid, out);
    release(s);
    static volatile LONG said;
    if (InterlockedExchange(&said, 1) == 0) {
        if (forced) pc64_log("sound: the I3DL2 reverb effect: HIRAKU's stand-in, as HK_PC64_REVERB=standin asks (the effect left out)");
        else pc64_log("sound: Windows has no I3DL2 reverb effect here: HIRAKU's stand-in (the effect left out)");
    }
    return h;
}
