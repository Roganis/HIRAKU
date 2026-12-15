// SPDX-License-Identifier: GPL-3.0-or-later
// The game's sound (PLAN.md section 32): WASAPI (the first 64-bit game: shared mode, 10 ms; the 64-bit
// IIDX: exclusive, event-driven, 1.33 ms - Initialize_), followed from CoCreateInstance to its
// IAudioClient. Its sound library resamples to the mix format through Windows' resampler
// DMO, which fails under Wine (dmo resampler_init -22) and stalled its sound after 30 ms; the mix
// format is reported at the game's own 44.1 kHz, so nothing is resampled in the game (Wine
// converts).
// Linked to hiraku-pc, the loader is the sound device, as runtime/pc/dsound.c is for pop'n 15-18:
// Wine's stream is set up but never started, the game's IAudioRenderClient is the loader's, and
// what it writes waits in a buffer (its padding) until the device's clock plays it into the link's
// ring (to_ring), and the game's event says there is room. The game uses only IAudioClient and
// IAudioRenderClient.
#define COBJMACROS
#define CINTERFACE
#include "pc64.h"
#include "../pc/link.h"

#include <initguid.h>
// (Windows Media's and Media Foundation's headers, used by the decode log far below, come before
// audioclient.h: with older mingw headers (Ubuntu 22.04's) ksmedia.h first, then strmif.h and
// ddraw.h, defines TIMECODE_SAMPLE and DDPIXELFORMAT twice; this way round each is defined once)
#include <wmsdkidl.h>
#include <msacm.h>
#include <mfapi.h>
#include <mftransform.h>
#include <mferror.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM   // (older mingw headers: Ubuntu 22.04's)
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

static const GUID float_format = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};   // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT

#define BUF_FRAMES 2048u   // the buffer's most (a power of two)

static struct {
    int on;                          // the link takes the sound
    int started;
    UINT32 size;                     // the buffer's frames, as the game is told
    UINT32 channels, bytes;          // the game's format: its channels, a sample's bytes
    int is_float;
    HANDLE event;                    // the game's (event-driven streams)
    volatile UINT32 written, played; // frames, since the start
    float fifo[2 * BUF_FRAMES];
    BYTE staging[BUF_FRAMES * 8 * 4];
    CRITICAL_SECTION lock;
} g_s;

static IMMDeviceEnumeratorVtbl r_enumerator;
static IMMDeviceVtbl r_device;
static IAudioClientVtbl r_client;

static HRESULT WINAPI GetMixFormat_(IAudioClient *c, WAVEFORMATEX **f) {
    HRESULT h = r_client.GetMixFormat(c, f);
    if (SUCCEEDED(h) && *f) {
        (*f)->nSamplesPerSec = 44100;
        (*f)->nAvgBytesPerSec = 44100 * (*f)->nBlockAlign;
    }
    return h;
}
// The boot probes the device with IsFormatSupported (exclusive mode, no closest-match pointer —
// measured: the game's ten boot probes all ask AUDCLNT_SHAREMODE exclusive) before anything else;
// Windows answers only its own mix format's exact match, and under Wine the PC's device is at
// another rate — but the loader's device runs at HK_PC_AUDIO_RATE and takes these, so when
// hiraku-pc is the link its answer is yes (the same formats Initialize_ accepts)
static int fmt_fits(const WAVEFORMATEX *f, int *is_float) {
    *is_float = f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22)
        *is_float = IsEqualGUID(&((const WAVEFORMATEXTENSIBLE *)f)->SubFormat, &float_format);
    return f->nSamplesPerSec == HK_PC_AUDIO_RATE && f->nChannels >= 1 && f->nChannels <= 8 &&
           ((*is_float && f->wBitsPerSample == 32) || (!*is_float && (f->wBitsPerSample == 16 || f->wBitsPerSample == 32)));
}
static int g_iidx;   // this game's DLL (its boot probes IsFormatSupported; the first pc64 game's
                    // boot does not take that answer, so it keeps the device's own)
static HRESULT WINAPI IsFormatSupported_(IAudioClient *c, AUDCLNT_SHAREMODE m, const WAVEFORMATEX *f, WAVEFORMATEX **closest) {
    if (!f) return r_client.IsFormatSupported(c, m, f, closest);
    int is_float;
    const int fits = fmt_fits(f, &is_float);
    if (g_iidx && fits && !closest && pc64_link() && !getenv("HK_PC64_WINE_SOUND")) {
        pc64_log("sound: IsFormatSupported %s, %u Hz, %u channels, %u bits%s: yes, through hiraku-pc", m ? "exclusive" : "shared",
                 (unsigned)f->nSamplesPerSec, f->nChannels, f->wBitsPerSample, is_float ? " float" : "");
        return S_OK;
    }
    const HRESULT h = r_client.IsFormatSupported(c, m, f, closest);
    pc64_log("sound: IsFormatSupported %s, %u Hz, %u channels, %u bits%s: %08lx", m ? "exclusive" : "shared", (unsigned)f->nSamplesPerSec,
             f->nChannels, f->wBitsPerSample, is_float ? " float" : "", (unsigned long)h);
    return h;
}
// The device's clock (to_ring): its frequency and start, frames played, the event's period
static LARGE_INTEGER g_freq, g_t0;
static uint64_t g_clock;      // frames the device has played
static uint32_t g_period;
static uint32_t g_late;       // times the game hadn't written what the device played
static int g_ex;               // the stand-in an exclusive, event-driven device (Initialize_)
static int g_align_asked;     // ... its block not the asked size: the game told so, and asks again
static uint32_t g_grace;      // ... a block the game has this long after its time (frames) is taken late (to_ring)
static int g_waiting;         // ... and one is being waited for
static uint32_t g_forgiven, g_forgiven_last, g_forgiven_max;   // blocks taken late; how late (frames)
#define HK_PC64_BLOCK_US_DEFAULT 3000
static int g_clock_on;

static void start_mixer(void);
static uint32_t to_ring(void);

static HRESULT WINAPI Initialize_(IAudioClient *c, AUDCLNT_SHAREMODE m, DWORD flags, REFERENCE_TIME d, REFERENCE_TIME p, const WAVEFORMATEX *f,
                                  LPCGUID session) {
    // the game again, after AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED (below): the stand-in's block, as asked
    if (g_align_asked && g_s.on) {
        g_align_asked = 0;
        pc64_log("sound: Initialize again: duration %lld, periodicity %lld (100 ns), the block %u frames", (long long)d, (long long)p, g_s.size);
        return S_OK;
    }
    HRESULT h = r_client.Initialize(c, m, flags, d, p, f, session);
    if (!f) return h;
    // Windows' shared mode takes only the mix format's own rate, and the game asks for the 44.1 kHz
    // GetMixFormat_ reported (a device at 48 kHz: AUDCLNT_E_UNSUPPORTED_FORMAT, the game's sound never
    // started and its sound thread faulted): Windows converts it, as Wine does unasked
    const HRESULT first = h;
    if (FAILED(h) && !m) h = r_client.Initialize(c, m, flags | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, d, p, f, session);
    int is_float;
    const int fits = fmt_fits(f, &is_float);
    const int ours = pc64_link() && fits && !g_s.on && !getenv("HK_PC64_WINE_SOUND");   // (tests: Wine's device)
    if (ours && FAILED(h)) {   // the device never plays the stream: the loader is the device all the same
        pc64_log("sound: the PC's device refused the game's format (%08lx, %08lx): through hiraku-pc all the same", (unsigned long)first,
                 (unsigned long)h);
        h = S_OK;
    }
    if (SUCCEEDED(h) && ours) {
        InitializeCriticalSection(&g_s.lock);
        g_s.on = 1;
        g_s.channels = f->nChannels, g_s.bytes = f->wBitsPerSample / 8, g_s.is_float = is_float;
        // the device's period: 2.5 ms (HK_PC64_PERIOD_US), which the game takes (GetDevicePeriod) and
        // mixes in; its buffer a few periods, which the game fills: the sound's latency
        const char *us = getenv("HK_PC64_PERIOD_US");
        g_period = (uint32_t)((us ? atoi(us) : 2500) * (long long)HK_PC_AUDIO_RATE / 1000000);
        if (g_period < 32) g_period = 32;
        if (g_period > BUF_FRAMES / 4) g_period = BUF_FRAMES / 4;
        // ... the buffer's periods: four, or HK_PC64_BUFFER_PERIODS (2-4). The 64-bit IIDX waits for
        // the buffer to be empty and then fills all of it (measured: 440 frames each fourth period),
        // so the buffer is that game's mixing block, and a keysound starts at the start of the next
        // block or the one after. With two (5 ms) its keysounds reached the buffer 5 ms sooner and
        // spent 2.5 ms less in it, its music sample for sample the same (no stretching, PLAN.md
        // section 32), but the game refills twice as often with the same 2.5 ms to do it in, and was
        // late (a period of silence) about twice as often: 3-61 times a run against 1-12, 53 against
        // 30 on a loaded PC (2026-11-26, the rig). So four stays, two is the player's to try
        const char *bp = getenv("HK_PC64_BUFFER_PERIODS");
        const int periods = bp && atoi(bp) >= 2 && atoi(bp) <= 4 ? atoi(bp) : 4;
        g_s.size = (UINT32)periods * g_period;
        // The 64-bit IIDX opens an exclusive, event-driven stream (its Initialize: duration and
        // periodicity 13333, 1.33 ms) and drives it as such a stream is driven: the buffer is one
        // block, the device plays one while the game writes the next, and the event comes as the
        // device takes a block to play (the padding then 0: the game writes the whole buffer, with a
        // block's time to do it in). So the stand-in is that device: its block the asked size, at
        // least HK_PC64_BLOCK_US, and even, taken whole each block by the PC's clock into the ring
        // (to_ring: the space freed is always the whole block). Measured in the rig (2026-11-26,
        // against the decoded music of runs at the old setting): blocks of an even size (64, 110, 132
        // frames) gave the game's music sample for sample; odd sizes (59 - the asked one -, 63, 221)
        // made the game stretch its mix (its highs changed: 0.5-0.9 of them above 10 kHz). The game
        // late (a block of silence) at 1.45 ms: 7 times a quiet run, 18,793 on a loaded PC; at 2.5 ms:
        // 0-5 and 127; at 3 ms: 0-5 and 8-19; the old four periods of 2.5 ms: 0-1 and 35-39 (as
        // many again at start-up in any mode, 46 once). So 3 ms: the game's keysounds 4.5-7.5 ms from
        // its frame into the ring instead of 7-17 ms (its block was 10 ms), and no more late blocks
        // than before - in the rig: no PC's speakers heard it. HK_PC64_EXCLUSIVE=0: the old four periods
        const char *ex = getenv("HK_PC64_EXCLUSIVE");
        g_ex = g_iidx && m == AUDCLNT_SHAREMODE_EXCLUSIVE && (flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) && !(ex && !strcmp(ex, "0"));
        if (g_ex) {
            const char *bu = getenv("HK_PC64_BLOCK_US");
            const uint32_t floor_frames = (uint32_t)(((bu ? atoi(bu) : HK_PC64_BLOCK_US_DEFAULT) * (long long)HK_PC_AUDIO_RATE + 500000) / 1000000);
            const uint32_t asked = (uint32_t)((d * HK_PC_AUDIO_RATE + 5000000) / 10000000);
            uint32_t n = asked > floor_frames ? asked : floor_frames;
            if (n < 32) n = 32;
            if (n > BUF_FRAMES / 2) n = BUF_FRAMES / 2;
            n += n & 1;   // (even: see above)
            g_period = n, g_s.size = n;
            // a block other than the one asked: as a real device, AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED,
            // and the game (its own path for it: GetBufferSize, then Initialize again with that
            // size's duration) takes it (measured: Initialize again with 24943 for a 110-frame block,
            // its music the same). HK_PC64_ALIGN=0: the game left with the size it asked for
            const char *al = getenv("HK_PC64_ALIGN");
            if (n != asked && !(al && !strcmp(al, "0"))) g_align_asked = 1;
            // A block the game hasn't written at its time: a real device plays what it has (a click).
            // This one waits for it, a block's time at most (HK_PC64_GRACE_US; 0: as a real device),
            // and takes it late: what follows the ring is hiraku-pc's own queue, there for sound that
            // comes unevenly, and the next block is due at its own time all the same. The owner's
            // first run with 3 ms blocks (2026-11-26): "latency feels much better though I noticed
            // more audio breaks", hiraku-pc's own queue never empty in it
            const char *gr = getenv("HK_PC64_GRACE_US");
            g_grace = gr ? (uint32_t)(atoi(gr) * (long long)HK_PC_AUDIO_RATE / 1000000) : n;
            if (g_grace > 4 * n) g_grace = 4 * n;
        }
        pc64_log("sound: Initialize: %s, flags %08lx, duration %lld, periodicity %lld (100 ns): %s, %u frames a block",
                 m ? "exclusive" : "shared", (unsigned long)flags, (long long)d, (long long)p,
                 g_ex ? "the stand-in an exclusive device" : "the stand-in's periods", g_ex ? g_s.size : g_period);
        start_mixer();
        if (g_align_asked) h = AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED;
    }
    pc64_log("sound: %s, %u Hz, %u channels, %u bits%s, %lld ms%s: %s", m ? "exclusive" : "shared", (unsigned)f->nSamplesPerSec, f->nChannels,
             f->wBitsPerSample, is_float ? " float" : "", (long long)(d / 10000), flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK ? ", events" : "",
             g_align_asked ? "its size refused, for the game to ask again" : !SUCCEEDED(h) ? "failed" : g_s.on ? "through hiraku-pc" : "on");
    return h;
}

// --- the loader as the device (g_s.on)
static HRESULT WINAPI GetBufferSize_(IAudioClient *c, UINT32 *n) {
    if (!g_s.on) return r_client.GetBufferSize(c, n);
    if (!n) return E_POINTER;
    *n = g_s.size;
    return S_OK;
}
static HRESULT WINAPI GetCurrentPadding_(IAudioClient *c, UINT32 *n) {
    if (!g_s.on) return r_client.GetCurrentPadding(c, n);
    if (!n) return E_POINTER;
    *n = g_s.written - g_s.played;
    return S_OK;
}
// The device's period: HK_PC64_PERIOD_US (tests), else the game's own (10 ms)
static HRESULT WINAPI GetDevicePeriod_(IAudioClient *c, REFERENCE_TIME *def, REFERENCE_TIME *min) {
    if (!g_s.on) return r_client.GetDevicePeriod(c, def, min);
    const REFERENCE_TIME p = (REFERENCE_TIME)g_period * 10000000 / HK_PC_AUDIO_RATE;
    if (def) *def = p;
    if (min) *min = p;
    pc64_log("sound: GetDevicePeriod: %lld ms", (long long)(p / 10000));
    return S_OK;
}
// What the PC's own device says of its latency (Wine's, never started here): logged, to see whether
// the game asks and what it would make of the answer
static HRESULT WINAPI GetStreamLatency_(IAudioClient *c, REFERENCE_TIME *t) {
    static int said;
    if (g_s.on && t) {   // the stand-in's own: a block (not Wine's device's, which never plays)
        *t = (REFERENCE_TIME)g_s.size * 10000000 / HK_PC_AUDIO_RATE;
        if (said < 4) said++, pc64_log("sound: GetStreamLatency: the stand-in's, %lld us", (long long)(*t / 10));
        return S_OK;
    }
    const HRESULT h = r_client.GetStreamLatency(c, t);
    if (said < 4) said++, pc64_log("sound: GetStreamLatency: %08lx, %lld us", (unsigned long)h, t ? (long long)(*t / 10) : -1LL);
    return h;
}
// (logging: the interfaces the game asks the client for, the first few)
static HRESULT WINAPI QueryInterface_(IAudioClient *c, REFIID iid, void **out) {
    const HRESULT h = r_client.QueryInterface(c, iid, out);
    static int said;
    if (said < 8) said++, pc64_log("sound: IAudioClient QueryInterface {%08lx-%04x}: %08lx", (unsigned long)iid->Data1, iid->Data2, (unsigned long)h);
    return h;
}
static HRESULT WINAPI SetEventHandle_(IAudioClient *c, HANDLE e) {
    if (!g_s.on) return r_client.SetEventHandle(c, e);
    g_s.event = e;
    pc64_log("sound: SetEventHandle %p", e);
    return S_OK;
}
static HRESULT WINAPI Start_(IAudioClient *c) {
    if (!g_s.on) return r_client.Start(c);
    if (g_s.started) return AUDCLNT_E_NOT_STOPPED;
    EnterCriticalSection(&g_s.lock);
    g_s.started = 1;
    if (!g_clock_on) {
        QueryPerformanceFrequency(&g_freq);
        QueryPerformanceCounter(&g_t0);
        g_clock_on = 1;
    }
    LeaveCriticalSection(&g_s.lock);
    struct hk_pc_link *l = pc64_link();
    if (!l->sound_on) {
        l->sound_on = 1;
        pc64_log("sound: started, through hiraku-pc (%u frames' buffer)", g_s.size);
    }
    if (g_s.event) SetEvent(g_s.event);
    return S_OK;
}
static HRESULT WINAPI Stop_(IAudioClient *c) {
    if (!g_s.on) return r_client.Stop(c);
    const int was = g_s.started;
    g_s.started = 0;
    return was ? S_OK : S_FALSE;
}
static HRESULT WINAPI Reset_(IAudioClient *c) {
    if (!g_s.on) return r_client.Reset(c);
    if (g_s.started) return AUDCLNT_E_NOT_STOPPED;
    EnterCriticalSection(&g_s.lock);
    g_s.played = g_s.written;
    LeaveCriticalSection(&g_s.lock);
    return S_OK;
}

// The game's render client: GetBuffer gives it the staging area, ReleaseBuffer puts it into the buffer
static HRESULT WINAPI rc_QueryInterface(IAudioRenderClient *r, REFIID iid, void **out) {
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IAudioRenderClient)) {
        *out = r;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI rc_AddRef(IAudioRenderClient *r) { return (void)r, 2; }
static ULONG WINAPI rc_Release(IAudioRenderClient *r) { return (void)r, 1; }
static UINT32 g_asked;

// HK_PC64_LAT_SOUND=FILE (a test switch): where each sample went when, as records of four 32-bit
// words: 1, hiraku-pc's time (us), frames written after the game's write; 2, time, frames played
// after a period, the ring's frames made after it
static void lat_rec(uint32_t kind, uint32_t a, uint32_t b) {
    static FILE *f;
    static int tried;
    if (!tried) {
        tried = 1;
        const char *p = getenv("HK_PC64_LAT_SOUND");
        if (p) f = fopen(p, "wb");
    }
    if (!f) return;
    const uint32_t r[4] = {kind, pc64_lat_host_us(), a, b};
    fwrite(r, 4, 4, f);
}
static HRESULT WINAPI rc_GetBuffer(IAudioRenderClient *r, UINT32 n, BYTE **data) {
    (void)r;
    if (!data) return E_POINTER;
    if (n > g_s.size - (g_s.written - g_s.played)) return AUDCLNT_E_BUFFER_TOO_LARGE;
    g_asked = n;
    *data = g_s.staging;
    return S_OK;
}
static float sample(const BYTE *p) {
    if (g_s.is_float) return *(const float *)p;
    if (g_s.bytes == 2) return *(const int16_t *)p / 32768.0f;
    return (float)(*(const int32_t *)p / 2147483648.0);
}
static HRESULT WINAPI rc_ReleaseBuffer(IAudioRenderClient *r, UINT32 n, DWORD flags) {
    (void)r;
    if (n > g_asked) return AUDCLNT_E_INVALID_SIZE;
    EnterCriticalSection(&g_s.lock);
    const UINT32 frame = g_s.channels * g_s.bytes;
    for (UINT32 i = 0; i < n; i++) {
        float *o = g_s.fifo + 2 * ((g_s.written + i) & (BUF_FRAMES - 1));
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
            o[0] = o[1] = 0.0f;
            continue;
        }
        const BYTE *in = g_s.staging + i * frame;
        o[0] = sample(in);
        o[1] = g_s.channels > 1 ? sample(in + g_s.bytes) : o[0];
    }
    if (getenv("HK_PC64_SOUND_DUMP")) {   // tests: what the game writes, as float stereo, to that file
        static FILE *dump;
        if (!dump) dump = fopen(getenv("HK_PC64_SOUND_DUMP"), "wb");
        for (UINT32 i = 0; dump && i < n; i++) fwrite(g_s.fifo + 2 * ((g_s.written + i) & (BUF_FRAMES - 1)), sizeof(float), 2, dump);
    }
    g_s.written += n;
    lat_rec(1, g_s.written, 0);
    if (g_waiting) to_ring();   // (the exclusive device was waiting for this block: taken now)
    LeaveCriticalSection(&g_s.lock);
    g_asked = 0;
    if (getenv("HK_PC64_SOUND_LOG")) {   // tests: what the game writes, every 5 seconds
        static float peak;
        static UINT32 said;
        for (UINT32 i = 0; i < n; i++) {
            const float *o = g_s.fifo + 2 * ((g_s.written - n + i) & (BUF_FRAMES - 1));
            if (o[0] > peak || -o[0] > peak) peak = o[0] > 0 ? o[0] : -o[0];
        }
        if (g_s.written - said >= 5 * HK_PC_AUDIO_RATE) {
            struct hk_pc_link *l = pc64_link();
            pc64_log("sound: written %u, played %u, peak %.3f; ring made %u, taken %u; the game late %u times", g_s.written, g_s.played,
                     (double)peak, l->audio_made, l->audio_taken, g_late);
            said = g_s.written, peak = 0;
        }
        // ... and each of the game's channels' peak over 10 s, as it is received here (before the
        // fold: channel 0 goes left and channel 1 right, at unity gain, the rest are dropped)
        static float ch_peak[8];
        static UINT32 ch_said;
        static int fold_said;
        if (!fold_said) {
            fold_said = 1;
            pc64_log("sound: the fold: of the game's %u channel(s), channel 0 to the left, channel 1 to the right, unity gain; the others dropped", g_s.channels);
        }
        const int ch = g_s.channels < 8 ? (int)g_s.channels : 8;
        // tests only: per 10 s, for channels 2-7 also their correlation with channels 0 and 1
        // (normalised, -1..1) and their level relative to them — copies of the front pair read
        // r~1, channels with their own content do not
        static double acc_n, acc_sum[8], acc_sq[8], acc_c0[8], acc_c1[8];
        if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT))
            for (UINT32 i = 0; i < n; i++) {
                const BYTE *in = g_s.staging + i * frame;
                float v[8];
                for (int c = 0; c < ch; c++) {
                    v[c] = sample(in + c * g_s.bytes);
                    const float a = v[c] > 0 ? v[c] : -v[c];
                    if (a > ch_peak[c]) ch_peak[c] = a;
                    acc_sum[c] += v[c], acc_sq[c] += (double)v[c] * v[c];
                    if (c >= 2) acc_c0[c] += (double)v[c] * v[0], acc_c1[c] += (double)v[c] * v[1];
                }
                acc_n += 1;
            }
        if (g_s.written - ch_said >= 10 * (UINT32)HK_PC_AUDIO_RATE) {
            char line[160], *p = line;
            int left = (int)sizeof line;
            for (int c = 0; c < ch; c++) {
                const int w = snprintf(p, (size_t)left, " c%d %.3f", c, (double)ch_peak[c]);
                p += w, left -= w;
                ch_peak[c] = 0;
            }
            pc64_log("sound: channel peaks over 10 s:%s", line);
            char cline[256], *q = cline;
            int cleft = (int)sizeof cline;
            for (int c = 2; c < ch; c++) {
                const double vc = acc_n * acc_sq[c] - acc_sum[c] * acc_sum[c];
                const double v0 = acc_n * acc_sq[0] - acc_sum[0] * acc_sum[0];
                const double v1 = acc_n * acc_sq[1] - acc_sum[1] * acc_sum[1];
                const double r0 = vc > 0 && v0 > 0 ? (acc_n * acc_c0[c] - acc_sum[c] * acc_sum[0]) / sqrt(vc * v0) : 0;
                const double r1 = vc > 0 && v1 > 0 ? (acc_n * acc_c1[c] - acc_sum[c] * acc_sum[1]) / sqrt(vc * v1) : 0;
                const double rms_c = sqrt(acc_sq[c] / acc_n), rms_0 = sqrt(acc_sq[0] / acc_n), rms_1 = sqrt(acc_sq[1] / acc_n);
                const int w = snprintf(q, (size_t)cleft, " c%d r0 %.2f r1 %.2f x0 %.2f x1 %.2f", c, r0, r1,
                                       rms_0 > 0 ? rms_c / rms_0 : 0, rms_1 > 0 ? rms_c / rms_1 : 0);
                q += w, cleft -= w;
                acc_sum[c] = acc_sq[c] = acc_c0[c] = acc_c1[c] = 0;
            }
            acc_sum[0] = acc_sq[0] = acc_sum[1] = acc_sq[1] = acc_n = 0;
            pc64_log("sound: channels 2+ vs 0/1 over 10 s:%s", cline);
            ch_said = g_s.written;
        }
    }
    return S_OK;
}
static IAudioRenderClientVtbl g_rc_vtbl = {rc_QueryInterface, rc_AddRef, rc_Release, rc_GetBuffer, rc_ReleaseBuffer};
static IAudioRenderClient g_rc = {&g_rc_vtbl};

// HK_PC64_SOUND_DUMP without hiraku-pc (tests): what the game writes to Wine's own device
static IAudioRenderClientVtbl r_wine_rc;
static BYTE *g_wine_data;
static HRESULT WINAPI wine_GetBuffer(IAudioRenderClient *r, UINT32 n, BYTE **data) {
    const HRESULT h = r_wine_rc.GetBuffer(r, n, data);
    g_wine_data = SUCCEEDED(h) && data ? *data : NULL;
    return h;
}
static HRESULT WINAPI wine_ReleaseBuffer(IAudioRenderClient *r, UINT32 n, DWORD flags) {
    static FILE *dump;
    if (!dump) dump = fopen(getenv("HK_PC64_SOUND_DUMP"), "wb");
    if (dump && g_wine_data && !(flags & AUDCLNT_BUFFERFLAGS_SILENT)) fwrite(g_wine_data, 8, n, dump);   // float stereo
    return r_wine_rc.ReleaseBuffer(r, n, flags);
}

static HRESULT WINAPI GetService_(IAudioClient *c, REFIID iid, void **out) {
    if (g_s.on && IsEqualIID(iid, &IID_IAudioRenderClient)) {
        if (!out) return E_POINTER;
        *out = &g_rc;
        return S_OK;
    }
    const HRESULT h = r_client.GetService(c, iid, out);
    static int said;   // (logging: any other service the game asks for: its clock would be Wine's device's)
    if (said < 8) said++, pc64_log("sound: GetService {%08lx-%04x}: %08lx", (unsigned long)iid->Data1, iid->Data2, (unsigned long)h);
    if (SUCCEEDED(h) && out && *out && IsEqualIID(iid, &IID_IAudioRenderClient) && getenv("HK_PC64_SOUND_DUMP") && !r_wine_rc.GetBuffer) {
        IAudioRenderClientVtbl *v = ((IAudioRenderClient *)*out)->lpVtbl;
        r_wine_rc = *v;
        pc64_patch(&v->GetBuffer, wine_GetBuffer);
        pc64_patch(&v->ReleaseBuffer, wine_ReleaseBuffer);
    }
    return h;
}

// The device's clock: the PC's (QueryPerformanceCounter), 44.1 kHz from the stream's first Start,
// played a period at a time (the game's 10 ms): each period's frames go from the buffer into the
// link's ring, where hiraku-pc takes them, and the game's event says there is room, as a real
// device's. Whole periods matter: the game mixes in periods and stretches its mix to the space it
// is given, so space freed in other amounts (a frame's sound as hiraku-pc asked for it, or a
// millisecond's) made it resample its music all the time, its high notes a fizzle (a song through
// the game compared with the decoded .2dx, PLAN.md section 32). The device plays silence where the game is late,
// or stopped; frames the ring has no room for (hiraku-pc not taking them) are played and lost.

static uint32_t to_ring(void) {
    if (!g_clock_on) return 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    // whole periods, as a real device plays (WASAPI's shared mode: the game's 10 ms, 441 frames):
    // the game fills what each frees, and space of another size it fills by stretching its mix
    const uint64_t clock = (uint64_t)(now.QuadPart - g_t0.QuadPart) * HK_PC_AUDIO_RATE / (uint64_t)g_freq.QuadPart;
    uint64_t due = clock;
    due -= due % g_period;
    if (due <= g_clock) return 0;
    uint32_t n = due - g_clock > 8 * g_period ? 8 * g_period : (uint32_t)(due - g_clock);
    // the exclusive device: a block at a time, and one the game hasn't written yet is waited for
    // (g_grace, Initialize_), then taken as it comes (rc_ReleaseBuffer calls here) or given up
    if (g_ex && g_s.started) {
        const uint64_t late = clock - g_clock - g_period;   // since this block's time
        n = g_period;
        if (g_s.written - g_s.played < n) {
            if (late < g_grace) {
                g_waiting = 1;
                return 0;
            }
        } else if (g_waiting) {
            g_forgiven++, g_forgiven_last = (uint32_t)late;
            if (late > g_forgiven_max) g_forgiven_max = (uint32_t)late;
        }
        g_waiting = 0;
    }
    struct hk_pc_link *l = pc64_link();
    float *ring = (float *)((char *)l + HK_PC_AUDIO);
    const uint32_t made = l->audio_made, taken = l->audio_taken, room = HK_PC_AUDIO_FRAMES - (made - taken);
    const uint32_t have = g_s.written - g_s.played, from_game = !g_s.started ? 0 : n < have ? n : have;
    const uint32_t kept = n < room ? n : room;
    for (uint32_t i = 0; i < kept; i++) {
        const uint32_t at = (made + i) & (HK_PC_AUDIO_FRAMES - 1);
        if (i < from_game) {
            const float *f = g_s.fifo + 2 * ((g_s.played + i) & (BUF_FRAMES - 1));
            ring[2 * at] = f[0], ring[2 * at + 1] = f[1];
        } else {
            ring[2 * at] = ring[2 * at + 1] = 0.0f;
        }
    }
    if (g_s.started && from_game < n) g_late++;   // the game late: silence played
    g_s.played += from_game;
    g_clock += n;
    MemoryBarrier();
    l->audio_made = made + kept;
    lat_rec(2, g_s.played, made + kept);
    if (g_s.started && g_s.event) SetEvent(g_s.event);   // a period played: room in the buffer
    return n;
}

// The game late with its blocks, in the log: a line when the counts have moved, every 10 s at most
static void say_late(void) {
    static uint32_t late, forgiven;
    static DWORD at;
    if (g_late == late && g_forgiven == forgiven) return;
    const DWORD now = GetTickCount();
    if (at && now - at < 10000) return;
    at = now;
    pc64_log("sound: the game late with a block %u times so far (silence played: a break), %u more taken late (+%u; the last %.1f ms late, "
             "the latest %.1f ms)", g_late, g_forgiven, g_forgiven - forgiven, g_forgiven_last * 1000.0 / HK_PC_AUDIO_RATE,
             g_forgiven_max * 1000.0 / HK_PC_AUDIO_RATE);
    late = g_late, forgiven = g_forgiven;
}

// The device, from the stream's first Start
static DWORD WINAPI mixer(void *unused) {
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    for (;;) {
        EnterCriticalSection(&g_s.lock);
        to_ring();
        LeaveCriticalSection(&g_s.lock);
        say_late();
        pc64_nap();
    }
    return 0;
}
static void start_mixer(void) { CreateThread(NULL, 0, mixer, NULL, 0, NULL); }

static void hook_device(IMMDevice *d);
static HRESULT WINAPI Activate_(IMMDevice *d, REFIID iid, DWORD ctx, PROPVARIANT *p, void **out) {
    HRESULT h = r_device.Activate(d, iid, ctx, p, out);
    if (SUCCEEDED(h) && IsEqualIID(iid, &IID_IAudioClient) && !r_client.Initialize) {
        IAudioClientVtbl *v = ((IAudioClient *)*out)->lpVtbl;
        r_client = *v;
        pc64_patch(&v->GetMixFormat, GetMixFormat_);
        pc64_patch(&v->IsFormatSupported, IsFormatSupported_);
        pc64_patch(&v->Initialize, Initialize_);
        pc64_patch(&v->GetBufferSize, GetBufferSize_);
        pc64_patch(&v->GetCurrentPadding, GetCurrentPadding_);
        pc64_patch(&v->GetStreamLatency, GetStreamLatency_);
        pc64_patch(&v->SetEventHandle, SetEventHandle_);
        pc64_patch(&v->GetDevicePeriod, GetDevicePeriod_);
        pc64_patch(&v->Start, Start_);
        pc64_patch(&v->Stop, Stop_);
        pc64_patch(&v->Reset, Reset_);
        pc64_patch(&v->GetService, GetService_);
        pc64_patch(&v->QueryInterface, QueryInterface_);
    }
    return h;
}
static void hook_device(IMMDevice *d) {
    if (r_device.Activate) return;
    IMMDeviceVtbl *v = d->lpVtbl;
    r_device = *v;
    pc64_patch(&v->Activate, Activate_);
}
static HRESULT WINAPI GetDefaultAudioEndpoint_(IMMDeviceEnumerator *e, EDataFlow f, ERole r, IMMDevice **out) {
    HRESULT h = r_enumerator.GetDefaultAudioEndpoint(e, f, r, out);
    if (SUCCEEDED(h)) hook_device(*out);
    return h;
}
static HRESULT WINAPI GetDevice_(IMMDeviceEnumerator *e, LPCWSTR id, IMMDevice **out) {
    HRESULT h = r_enumerator.GetDevice(e, id, out);
    if (SUCCEEDED(h)) hook_device(*out);
    return h;
}
void pc64_decode_log_install(HMODULE game);
static HRESULT(WINAPI *r_CoCreateInstance)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);
static HRESULT WINAPI CoCreateInstance_(REFCLSID c, LPUNKNOWN outer, DWORD ctx, REFIID iid, LPVOID *out) {
    // DirectSound's effects: HIRAKU's under Wine and where Windows has none (reverb.c)
    HRESULT h = pc64_dsfx_clsid(c) ? pc64_dsfx_create(r_CoCreateInstance, c, outer, ctx, iid, out) : r_CoCreateInstance(c, outer, ctx, iid, out);
    if (getenv("HK_PC64_SOUND_LOG"))
        pc64_log("CoCreateInstance {%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}: %08lx", (unsigned long)c->Data1, c->Data2, c->Data3,
                 c->Data4[0], c->Data4[1], c->Data4[2], c->Data4[3], c->Data4[4], c->Data4[5], c->Data4[6], c->Data4[7], (unsigned long)h);
    if (SUCCEEDED(h) && IsEqualCLSID(c, &CLSID_MMDeviceEnumerator) && !r_enumerator.GetDefaultAudioEndpoint) {
        IMMDeviceEnumeratorVtbl *v = ((IMMDeviceEnumerator *)*out)->lpVtbl;
        r_enumerator = *v;
        pc64_patch(&v->GetDefaultAudioEndpoint, GetDefaultAudioEndpoint_);
        pc64_patch(&v->GetDevice, GetDevice_);
    }
    return h;
}

// An earlier version of the 64-bit PC IIDX has no SOUND_OUTPUT_DEVICE switch (main.c): it chooses its
// sound device by the cabinet's output mode, ASIO (the cabinet's own sound card) in modes 2 and 3 (both
// cabinets'), WASAPI otherwise, and with no ASIO driver its start-up ends ("Audio device is not
// available", dll_entry_main 0). That choice, found by its shape ("call cfg; cmp dword [rax+8],3; je;
// call cfg; cmp dword [rax+8],2; mov ebx,edi; jne +5; mov ebx,1"), is made WASAPI's, the device this
// loader answers, as the later version's switch does. A program without it (the later version) is left
// as it is. HK_PC64_SOUND_BY_MODE=1: the game's own choice
static void sound_by_mode(HMODULE game) {
    const char *keep = getenv("HK_PC64_SOUND_BY_MODE");
    if (keep && *keep == '1') return;
    static const BYTE shape[] = {0x83, 0x78, 0x08, 0x03, 0x74, 0, 0xe8, 0, 0, 0, 0, 0x83, 0x78, 0x08, 0x02, 0, 0,
                                 0x75, 0x05, 0xbb, 0x01, 0x00, 0x00, 0x00};
    static const BYTE any[sizeof shape] = {[5] = 1, [7] = 1, [8] = 1, [9] = 1, [10] = 1, [15] = 1, [16] = 1};
    BYTE *base = (BYTE *)game;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    BYTE *at = NULL;
    int found = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (!(s->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        for (BYTE *p = base + s->VirtualAddress, *end = p + s->Misc.VirtualSize; p + sizeof shape <= end; p++) {
            size_t j = 0;
            while (j < sizeof shape && (any[j] || p[j] == shape[j])) j++;
            if (j == sizeof shape) at = p, found++;
        }
    }
    if (!found) return;   // (the later version: its switch)
    if (found != 1) {
        pc64_log("sound: the device's choice by the cabinet's mode found %d times: left as it is", found);
        return;
    }
    BYTE *imm = at + 20;   // mov ebx, 1 (ASIO) -> mov ebx, 0 (WASAPI)
    DWORD old;
    VirtualProtect(imm, 4, PAGE_EXECUTE_READWRITE, &old);
    imm[0] = 0;
    VirtualProtect(imm, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), imm, 4);
    pc64_log("sound: the game chooses its device by the cabinet's mode (game+%llx): WASAPI's in every mode, the device answered here "
             "(HK_PC64_SOUND_BY_MODE=1: its own choice)", (unsigned long long)(at - base));
}

void pc64_sound_install(HMODULE game) {
    g_iidx = pc64_game_is_iidx();
    if (g_iidx) sound_by_mode(game);
    r_CoCreateInstance = pc64_import(game, "ole32.dll", "CoCreateInstance", (void *)CoCreateInstance_);
    if (!r_CoCreateInstance) pc64_log("the game doesn't import CoCreateInstance: its sound as it is");
    pc64_decode_log_install(game);
}

void pc64_sound_pos(unsigned *written, unsigned *played) {   // for link.c's HK_PC64_SYNC_LOG line
    EnterCriticalSection(&g_s.lock);
    if (written) *written = g_s.written;
    if (played) *played = g_s.played;
    LeaveCriticalSection(&g_s.lock);
}

// ---- HK_PC64_DECODE_LOG=1 (tests, off by default): the game's sound decoding, followed ----
// The 64-bit IIDX reads its keysounds and songs (WMA in ASF) through Media Foundation's source
// reader (MFCreateSourceReaderFromByteStream, below) and its other sounds (MS-ADPCM) through
// msacm32. Logged: each source reader's making, type, first samples and end (ms of the PC's clock),
// the zero bytes before its first sound; WMVCore's reader, MFTEnumEx's transforms and
// acmStreamConvert likewise (the game uses none of WMVCore's reader in a song, 2026-11-27).

static double dl_ms(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

#define DL_MAX 8192
static struct dl_rd {
    void *cb;                         // the game's callback object
    void *reader;                     // the reader it was opened with
    double open_ms, opened_ms, start_ms, first_ms, last_ms;
    QWORD start_at, first_time, first_dur, next_time;
    unsigned id, samples, bytes, lead, block, gaps;
    int sounded, ended;
} g_dl[DL_MAX];
static unsigned g_dl_n, g_dl_ids;
static CRITICAL_SECTION g_dl_lock;
static int g_dl_on;

static struct dl_rd *dl_find(void *cb, int make) {
    for (unsigned i = g_dl_n; i-- > 0;)
        if (g_dl[i].cb == cb) return &g_dl[i];
    if (!make) return NULL;
    struct dl_rd *r = g_dl_n < DL_MAX ? &g_dl[g_dl_n++] : &g_dl[g_dl_ids % DL_MAX];
    memset(r, 0, sizeof *r);
    r->cb = cb;
    r->id = ++g_dl_ids;
    return r;
}

static IWMReaderVtbl r_wmr;
#define DL_CBV 8
static struct { IWMReaderCallbackVtbl *v; IWMReaderCallbackVtbl orig; } g_cbv[DL_CBV];
static unsigned g_cbv_n;
static IWMReaderCallbackVtbl *dl_orig(IWMReaderCallback *c) {
    for (unsigned i = 0; i < g_cbv_n; i++)
        if (g_cbv[i].v == c->lpVtbl) return &g_cbv[i].orig;
    return NULL;
}

static void dl_end_line(struct dl_rd *r, const char *why) {
    pc64_log("decode: reader %u %s: open->opened %.1f, start->first sample %.1f, open->end %.1f ms; %u samples, %u bytes, "
             "first at %.2f ms (%.2f long), %u zero frames before sound, %u time gaps",
             r->id, why, r->opened_ms - r->open_ms, r->first_ms ? r->first_ms - r->start_ms : -1.0, r->last_ms - r->open_ms,
             r->samples, r->bytes, r->first_time / 1e4, r->first_dur / 1e4, r->lead, r->gaps);
}

static HRESULT WINAPI dl_OnStatus(IWMReaderCallback *c, WMT_STATUS st, HRESULT hr, WMT_ATTR_DATATYPE t, BYTE *v, void *ctx) {
    IWMReaderCallbackVtbl *o = dl_orig(c);
    double now = dl_ms();
    EnterCriticalSection(&g_dl_lock);
    struct dl_rd *r = dl_find(c, 0);
    if (r) {
        if (st == WMT_OPENED) r->opened_ms = now;
        if (st == WMT_EOF && !r->ended) { r->ended = 1; r->last_ms = now; if (r->id <= 40 || r->lead || r->first_time) dl_end_line(r, "EOF"); }
        if (r->id <= 6) pc64_log("decode: reader %u status %d hr %08lx at %.1f ms", r->id, (int)st, (unsigned long)hr, now - r->open_ms);
    }
    LeaveCriticalSection(&g_dl_lock);
    return o->OnStatus(c, st, hr, t, v, ctx);
}

static HRESULT WINAPI dl_OnSample(IWMReaderCallback *c, DWORD out, QWORD time, QWORD dur, DWORD flags, INSSBuffer *s, void *ctx) {
    IWMReaderCallbackVtbl *o = dl_orig(c);
    double now = dl_ms();
    BYTE *p = NULL;
    DWORD len = 0;
    if (s) INSSBuffer_GetBufferAndLength(s, &p, &len);
    EnterCriticalSection(&g_dl_lock);
    struct dl_rd *r = dl_find(c, 1);
    if (!r->samples) { r->first_ms = now; r->first_time = time; r->first_dur = dur; r->block = r->block ? r->block : 4; }
    else if (time != r->next_time) r->gaps++;
    r->next_time = time + dur;
    if (!r->sounded && p) {
        DWORD i = 0;
        while (i + 1 < len && !p[i] && !p[i + 1]) i += 2;   // 16-bit samples
        if (i + 1 < len) r->sounded = 1;
        r->lead += i / r->block;
    }
    if (r->id <= 6) pc64_log("decode: reader %u sample %u: out %lu time %.2f ms dur %.2f ms flags %lx %lu bytes, at %.1f ms after start",
                                 r->id, r->samples, (unsigned long)out, time / 1e4, dur / 1e4, (unsigned long)flags, (unsigned long)len, now - r->start_ms);
    r->samples++;
    r->bytes += len;
    r->last_ms = now;
    LeaveCriticalSection(&g_dl_lock);
    return o->OnSample(c, out, time, dur, flags, s, ctx);
}

static void dl_hook_callback(IWMReaderCallback *c) {
    if (!c || dl_orig(c) || g_cbv_n >= DL_CBV) return;
    g_cbv[g_cbv_n].v = c->lpVtbl;
    g_cbv[g_cbv_n].orig = *c->lpVtbl;
    g_cbv_n++;
    pc64_patch(&c->lpVtbl->OnStatus, (void *)dl_OnStatus);
    pc64_patch(&c->lpVtbl->OnSample, (void *)dl_OnSample);
    pc64_log("decode: a callback class %p hooked", (void *)c->lpVtbl);
}

static HRESULT WINAPI dl_QueryInterface(IWMReader *w, REFIID iid, void **out) {
    HRESULT h = r_wmr.QueryInterface(w, iid, out);
    static int n;
    if (n++ < 40) pc64_log("decode: reader QueryInterface {%08lx-%04x-%04x}: %08lx", (unsigned long)iid->Data1, iid->Data2, iid->Data3, (unsigned long)h);
    return h;
}
static HRESULT WINAPI dl_Open(IWMReader *w, const WCHAR *url, IWMReaderCallback *c, void *ctx) {
    dl_hook_callback(c);
    EnterCriticalSection(&g_dl_lock);
    struct dl_rd *r = dl_find(c, 1);
    if (r->samples || r->open_ms) { void *cb = r->cb; memset(r, 0, sizeof *r); r->cb = cb; r->id = ++g_dl_ids; }
    r->open_ms = dl_ms();
    r->reader = w;
    unsigned id = r->id;
    LeaveCriticalSection(&g_dl_lock);
    if (id <= 6) pc64_log("decode: reader %u Open %ls ctx %p", id, url ? url : L"(null)", ctx);
    return r_wmr.Open(w, url, c, ctx);
}
static HRESULT WINAPI dl_Start(IWMReader *w, QWORD at, QWORD dur, float rate, void *ctx) {
    static int n;
    if (n++ < 20) pc64_log("decode: Start at %.2f ms, duration %.2f ms, rate %.2f, ctx %p", at / 1e4, dur / 1e4, rate, ctx);
    double now = dl_ms();
    EnterCriticalSection(&g_dl_lock);
    for (unsigned i = g_dl_n; i-- > 0;)
        if (g_dl[i].reader == w) { g_dl[i].start_ms = now; g_dl[i].start_at = at; break; }
    LeaveCriticalSection(&g_dl_lock);
    return r_wmr.Start(w, at, dur, rate, ctx);
}

static HRESULT(WINAPI *r_WMCreateReader)(IUnknown *, DWORD, IWMReader **);
static HRESULT WINAPI dl_WMCreateReader(IUnknown *cert, DWORD rights, IWMReader **out) {
    HRESULT h = r_WMCreateReader(cert, rights, out);
    static int n;
    if (n++ < 6) pc64_log("decode: WMCreateReader rights %lx: %08lx", (unsigned long)rights, (unsigned long)h);
    if (SUCCEEDED(h) && *out && !r_wmr.Open) {
        IWMReaderVtbl *v = (*out)->lpVtbl;
        r_wmr = *v;
        pc64_patch(&v->QueryInterface, (void *)dl_QueryInterface);
        pc64_patch(&v->Open, (void *)dl_Open);
        pc64_patch(&v->Start, (void *)dl_Start);
    }
    return h;
}

static MMRESULT(WINAPI *r_acmStreamConvert)(HACMSTREAM, LPACMSTREAMHEADER, DWORD);
static MMRESULT WINAPI dl_acmStreamConvert(HACMSTREAM s, LPACMSTREAMHEADER hd, DWORD fl) {
    MMRESULT m = r_acmStreamConvert(s, hd, fl);
    static int n;
    if (n < 60) {
        n++;
        DWORD i = 0;
        while (i + 1 < hd->cbDstLengthUsed && !hd->pbDst[i] && !hd->pbDst[i + 1]) i += 2;
        pc64_log("decode: acmStreamConvert %p flags %lx: %lu -> %lu bytes (of %lu / %lu), %lu zero bytes first, at %.1f ms", (void *)s, (unsigned long)fl,
                 (unsigned long)hd->cbSrcLengthUsed, (unsigned long)hd->cbDstLengthUsed, (unsigned long)hd->cbSrcLength,
                 (unsigned long)hd->cbDstLength, (unsigned long)i, dl_ms());
    }
    return m;
}


// ... and the Media Foundation transforms the game enumerates itself (MFTEnumEx, IMFActivate)
static IMFTransformVtbl r_mft;
static IMFActivateVtbl r_act;
#define DL_MFT 256
static struct dl_mft { IMFTransform *t; unsigned id, in, outs, frames, drains, flushes; double first_in, first_out; DWORD block; } g_mft[DL_MFT];
static unsigned g_mft_n;
static struct dl_mft *mft_find(IMFTransform *t) {
    for (unsigned i = 0; i < g_mft_n; i++) if (g_mft[i].t == t) return &g_mft[i];
    return NULL;
}
static void dl_guid(const char *what, const GUID *g) {
    pc64_log("decode: %s {%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", what, (unsigned long)g->Data1, g->Data2, g->Data3,
             g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
}
static void dl_type(struct dl_mft *m, const char *what, IMFMediaType *ty) {
    GUID sub = {0};
    UINT32 rate = 0, ch = 0, bits = 0, align = 0;
    if (ty) {
        IMFMediaType_GetGUID(ty, &MF_MT_SUBTYPE, &sub);
        IMFMediaType_GetUINT32(ty, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        IMFMediaType_GetUINT32(ty, &MF_MT_AUDIO_NUM_CHANNELS, &ch);
        IMFMediaType_GetUINT32(ty, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
        IMFMediaType_GetUINT32(ty, &MF_MT_AUDIO_BLOCK_ALIGNMENT, &align);
    }
    if (m->id <= 4) pc64_log("decode: transform %u %s: subtype %08lx, %u Hz, %u ch, %u bits, align %u", m->id, what, (unsigned long)sub.Data1, rate, ch, bits, align);
}
static HRESULT WINAPI dl_SetInputType(IMFTransform *t, DWORD id, IMFMediaType *ty, DWORD fl) {
    HRESULT h = r_mft.SetInputType(t, id, ty, fl);
    struct dl_mft *m = mft_find(t);
    if (m && !(fl & MFT_SET_TYPE_TEST_ONLY)) dl_type(m, "input", ty);
    return h;
}
static HRESULT WINAPI dl_SetOutputType(IMFTransform *t, DWORD id, IMFMediaType *ty, DWORD fl) {
    HRESULT h = r_mft.SetOutputType(t, id, ty, fl);
    struct dl_mft *m = mft_find(t);
    if (m && !(fl & MFT_SET_TYPE_TEST_ONLY)) { dl_type(m, "output", ty); if (ty) IMFMediaType_GetUINT32(ty, &MF_MT_AUDIO_BLOCK_ALIGNMENT, (UINT32 *)&m->block); }
    return h;
}
static HRESULT WINAPI dl_ProcessMessage(IMFTransform *t, MFT_MESSAGE_TYPE msg, ULONG_PTR p) {
    struct dl_mft *m = mft_find(t);
    if (m) {
        if (msg == MFT_MESSAGE_COMMAND_DRAIN) m->drains++;
        if (msg == MFT_MESSAGE_COMMAND_FLUSH) m->flushes++;
        if (m->id <= 4) pc64_log("decode: transform %u message %x (in %u, out %u, %u frames) at %.1f ms", m->id, (unsigned)msg, m->in, m->outs, m->frames, dl_ms());
    }
    return r_mft.ProcessMessage(t, msg, p);
}
static HRESULT WINAPI dl_ProcessInput(IMFTransform *t, DWORD id, IMFSample *s, DWORD fl) {
    HRESULT h = r_mft.ProcessInput(t, id, s, fl);
    struct dl_mft *m = mft_find(t);
    if (m) {
        DWORD len = 0;
        IMFSample_GetTotalLength(s, &len);
        LONGLONG tm = -1;
        IMFSample_GetSampleTime(s, &tm);
        if (!m->in) m->first_in = dl_ms();
        if (m->id <= 4 && m->in < 6) pc64_log("decode: transform %u input %u: %lu bytes, time %.2f ms: %08lx", m->id, m->in, (unsigned long)len, tm / 1e4, (unsigned long)h);
        m->in++;
    }
    return h;
}
static HRESULT WINAPI dl_ProcessOutput(IMFTransform *t, DWORD fl, DWORD n, MFT_OUTPUT_DATA_BUFFER *b, DWORD *st) {
    HRESULT h = r_mft.ProcessOutput(t, fl, n, b, st);
    struct dl_mft *m = mft_find(t);
    if (m && SUCCEEDED(h) && n && b[0].pSample) {
        IMFMediaBuffer *mb = NULL;
        DWORD len = 0, lead = 0;
        BYTE *d;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(b[0].pSample, &mb))) {
            if (SUCCEEDED(IMFMediaBuffer_Lock(mb, &d, NULL, &len))) {
                while (lead + 1 < len && !d[lead] && !d[lead + 1]) lead += 2;
                IMFMediaBuffer_Unlock(mb);
            }
            IMFMediaBuffer_Release(mb);
        }
        LONGLONG tm = -1, du = -1;
        IMFSample_GetSampleTime(b[0].pSample, &tm);
        IMFSample_GetSampleDuration(b[0].pSample, &du);
        if (!m->outs) m->first_out = dl_ms();
        unsigned fr = m->block ? len / m->block : len / 4;
        if (m->id <= 4 && m->outs < 6)
            pc64_log("decode: transform %u output %u: %lu bytes (%u frames), time %.2f ms dur %.2f ms, %lu zero bytes first, peak-free? at %.1f ms",
                     m->id, m->outs, (unsigned long)len, fr, tm / 1e4, du / 1e4, (unsigned long)lead, dl_ms());
        m->outs++;
        m->frames += fr;
    }
    return h;
}
static ULONG WINAPI dl_mft_Release(IMFTransform *t) {
    struct dl_mft *m = mft_find(t);
    ULONG r = r_mft.Release(t);
    if (m && !r) {
        if (m->id <= 40 || m->id % 100 == 0)
            pc64_log("decode: transform %u released: %u inputs, %u outputs, %u frames, %u drains, %u flushes, first input at %.1f, first output %.1f ms later",
                     m->id, m->in, m->outs, m->frames, m->drains, m->flushes, m->first_in, m->first_out - m->first_in);
        m->t = NULL;
    }
    return r;
}
static unsigned g_mft_ids;
static HRESULT WINAPI dl_ActivateObject(IMFActivate *a, REFIID iid, void **out) {
    HRESULT h = r_act.ActivateObject(a, iid, out);
    if (SUCCEEDED(h) && IsEqualIID(iid, &IID_IMFTransform) && *out) {
        IMFTransform *t = *out;
        if (!r_mft.ProcessOutput) {
            IMFTransformVtbl *v = t->lpVtbl;
            r_mft = *v;
            pc64_patch(&v->SetInputType, (void *)dl_SetInputType);
            pc64_patch(&v->SetOutputType, (void *)dl_SetOutputType);
            pc64_patch(&v->ProcessMessage, (void *)dl_ProcessMessage);
            pc64_patch(&v->ProcessInput, (void *)dl_ProcessInput);
            pc64_patch(&v->ProcessOutput, (void *)dl_ProcessOutput);
            pc64_patch(&v->Release, (void *)dl_mft_Release);
        }
        if (t->lpVtbl->ProcessOutput == (void *)dl_ProcessOutput) {
            struct dl_mft *m = NULL;
            for (unsigned i = 0; i < g_mft_n; i++) if (!g_mft[i].t) { m = &g_mft[i]; break; }
            if (!m && g_mft_n < DL_MFT) m = &g_mft[g_mft_n++];
            if (m) { memset(m, 0, sizeof *m); m->t = t; m->id = ++g_mft_ids; }
            if (g_mft_ids <= 4 || g_mft_ids % 100 == 0) pc64_log("decode: transform %u activated at %.1f ms", g_mft_ids, dl_ms());
        } else pc64_log("decode: another transform class activated (not followed)");
    } else if (SUCCEEDED(h)) dl_guid("ActivateObject (not a transform)", iid);
    return h;
}
static HRESULT(WINAPI *r_MFTEnumEx)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO *, const MFT_REGISTER_TYPE_INFO *, IMFActivate ***, UINT32 *);
static HRESULT WINAPI dl_MFTEnumEx(GUID cat, UINT32 fl, const MFT_REGISTER_TYPE_INFO *in, const MFT_REGISTER_TYPE_INFO *out, IMFActivate ***a, UINT32 *n) {
    HRESULT h = r_MFTEnumEx(cat, fl, in, out, a, n);
    static int calls;
    if (calls++ < 8) {
        dl_guid("MFTEnumEx category", &cat);
        if (in) dl_guid("  input subtype", &in->guidSubtype);
        if (out) dl_guid("  output subtype", &out->guidSubtype);
        pc64_log("decode:   flags %x: %08lx, %u found", fl, (unsigned long)h, SUCCEEDED(h) && n ? *n : 0);
    }
    if (SUCCEEDED(h) && n && *n && !r_act.ActivateObject) {
        IMFActivateVtbl *v = (*a)[0]->lpVtbl;
        r_act = *v;
        pc64_patch(&v->ActivateObject, (void *)dl_ActivateObject);
    }
    return h;
}

// ---- The game's WMA keysounds, decoded as Windows does (HK_PC64_WMA_FIX=0: Wine's own) ----
// The 64-bit IIDX reads each keysound (WMA v2 in ASF, from its .s3p archives) through an
// IMFSourceReader on a byte stream. Under Wine the WMA decoder (GStreamer's libavcodec) hands out
// two frames (2 x 2048 samples at 44.1 kHz, 92.9 ms) before the sound - near-silent from a fresh
// decoder, and in the source reader the end of what its preroll decoded - and never the last
// frame, which the stream's duration also cuts; Windows' reader starts at the sound's first sample
// and gives it whole (measured 2026-11-27: the same files, Windows 11 against Wine 11.22,
// sample-exact but for +-1). So every keysound sounded 93 ms late. Here the bytes are taken
// before Wine's reader gets them, demultiplexed (one WMA stream) and decoded by Wine's own WMA
// decoder transform: its first two frames dropped, and the last frame - which it keeps until a
// flush - fetched by flushing and giving it the last block again (the frames it held come out
// first). Wine's reader stays for everything else; its ReadSample is answered from that PCM.
static const GUID g_asf_header = {0x75B22630, 0x668E, 0x11CF, {0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62, 0xCE, 0x6C}};
static const GUID g_asf_data = {0x75B22636, 0x668E, 0x11CF, {0xA6, 0xD9, 0x00, 0xAA, 0x00, 0x62, 0xCE, 0x6C}};
static const GUID g_asf_file = {0x8CABDCA1, 0xA947, 0x11CF, {0x8E, 0xE4, 0x00, 0xC0, 0x0C, 0x20, 0x53, 0x65}};
static const GUID g_asf_stream = {0xB7DC0791, 0xA9B7, 0x11CF, {0x8E, 0xE6, 0x00, 0xC0, 0x0C, 0x20, 0x53, 0x65}};
static const GUID g_wma_decoder = {0x2eeb4adf, 0x4578, 0x4d10, {0xbc, 0xa7, 0xbb, 0x95, 0x5f, 0x56, 0x32, 0x0a}};   // CLSID_CWMADecMediaObject

static struct {
    HRESULT(WINAPI *create_sample)(IMFSample **);
    HRESULT(WINAPI *create_buffer)(DWORD, IMFMediaBuffer **);
    HRESULT(WINAPI *create_type)(IMFMediaType **);
    HRESULT(WINAPI *type_from_wave)(IMFMediaType *, const WAVEFORMATEX *, UINT32);
} g_mf;
static int mf_load(void) {
    static int done, ok;
    if (done) return ok;
    done = 1;
    HMODULE m = LoadLibraryA("mfplat.dll");
    if (!m) return 0;
    g_mf.create_sample = (void *)GetProcAddress(m, "MFCreateSample");
    g_mf.create_buffer = (void *)GetProcAddress(m, "MFCreateMemoryBuffer");
    g_mf.create_type = (void *)GetProcAddress(m, "MFCreateMediaType");
    g_mf.type_from_wave = (void *)GetProcAddress(m, "MFInitMediaTypeFromWaveFormatEx");
    ok = g_mf.create_sample && g_mf.create_buffer && g_mf.create_type && g_mf.type_from_wave;
    return ok;
}

static uint32_t asf_field(const BYTE **p, const BYTE *end, int type, int *bad) {
    static const int size[4] = {0, 1, 2, 4};
    if (*p + size[type] > end) { *bad = 1; return 0; }
    uint32_t v = type == 1 ? **p : type == 2 ? *(const uint16_t *)*p : type == 3 ? *(const uint32_t *)*p : 0;
    *p += size[type];
    return v;
}

struct wma_src {            // one ASF file's WMA stream, demultiplexed
    const WAVEFORMATEX *wf;  // (in the file's bytes)
    BYTE *data;              // its media objects in order
    size_t len;
};
// NULL when it is anything but a plain one-stream WMA v2 file this knows how to read
static const char *asf_demux(const BYTE *f, size_t n, struct wma_src *w) {
    memset(w, 0, sizeof *w);
    if (n < 30 + 50 || memcmp(f, &g_asf_header, 16)) return "not ASF";
    uint64_t hsize = *(const uint64_t *)(f + 16);
    if (hsize > n - 50) return "short header";
    const BYTE *p = f + 30, *hend = f + hsize, *end = f + n;
    uint32_t psize = 0;
    int streams = 0, number = 0, span = 1;
    while (p + 24 <= hend) {
        uint64_t os = *(const uint64_t *)(p + 16);
        if (os < 24 || os > (uint64_t)(hend - p)) return "bad header object";
        if (!memcmp(p, &g_asf_file, 16) && os >= 24 + 80) {
            uint32_t mn = *(const uint32_t *)(p + 24 + 68), mx = *(const uint32_t *)(p + 24 + 72);   // min, max data packet size
            if (mn != mx) return "packets of varying size";
            psize = mx;
        }
        if (!memcmp(p, &g_asf_stream, 16) && os >= 24 + 54) {
            uint32_t tl = *(const uint32_t *)(p + 24 + 40), el = *(const uint32_t *)(p + 24 + 44);
            if (24 + 54 + (uint64_t)tl + el > os || tl < sizeof(WAVEFORMATEX)) return "bad stream object";
            streams++;
            number = *(const uint16_t *)(p + 24 + 48) & 0x7f;
            w->wf = (const WAVEFORMATEX *)(p + 24 + 54);
            if (el) span = p[24 + 54 + tl];
        }
        p += os;
    }
    if (streams != 1 || !w->wf) return "not one stream";
    if (w->wf->wFormatTag != 0x161) return "not WMA v2";
    if (span > 1) return "audio spread";
    if (!psize || p + 50 > end || memcmp(p, &g_asf_data, 16)) return "no data object";
    uint64_t packets = *(const uint64_t *)(p + 40);
    const BYTE *pk = p + 50;
    size_t cap = 0;
    for (uint64_t i = 0; i < packets; i++, pk += psize) {
        if (pk + psize > end) return "short data";
        const BYTE *q = pk, *pe = pk + psize;
        int bad = 0;
        if (*q & 0x80) {
            if (*q & 0x60) return "error correction data";
            q += 1 + (*q & 0x0f);
        }
        if (q + 2 > pe) return "bad packet";
        BYTE lt = *q++, pf = *q++;
        asf_field(&q, pe, (lt >> 5) & 3, &bad);
        asf_field(&q, pe, (lt >> 1) & 3, &bad);
        uint32_t pad = asf_field(&q, pe, (lt >> 3) & 3, &bad);
        q += 6;   // send time, duration
        int multi = lt & 1, nump = 1, plt = 0;
        if (multi) { if (q >= pe) return "bad packet"; nump = *q & 0x3f; plt = (*q >> 6) & 3; q++; }
        for (int j = 0; j < nump; j++) {
            if (q >= pe) return "bad payload";
            int sn = *q++ & 0x7f;
            asf_field(&q, pe, (pf >> 4) & 3, &bad);
            asf_field(&q, pe, (pf >> 2) & 3, &bad);
            uint32_t rl = asf_field(&q, pe, pf & 3, &bad);
            if (rl == 1) { bad = 1; break; }   // compressed payloads (not met in these files)
            q += rl;
            uint32_t len = multi ? asf_field(&q, pe, plt, &bad) : (uint32_t)(pe - pad - q);
            if (bad || q > pe || len > (size_t)(pe - q)) { bad = 1; break; }
            if (sn == number) {
                if (w->len + len > cap) {
                    cap = (w->len + len) * 2;
                    BYTE *d = realloc(w->data, cap);
                    if (!d) { bad = 1; break; }
                    w->data = d;
                }
                memcpy(w->data + w->len, q, len);
                w->len += len;
            }
            q += len;
        }
        if (bad) { free(w->data); w->data = NULL; return "payloads it doesn't read"; }
    }
    if (!w->len || !w->wf->nBlockAlign || w->len % w->wf->nBlockAlign) { free(w->data); w->data = NULL; return "data not whole blocks"; }
    return NULL;
}

// its blocks through the decoder, the output appended to *out (size *n, room *cap); -1: failed
static int wma_feed(IMFTransform *t, const BYTE *blk, DWORD len, DWORD room, BYTE **out, size_t *n, size_t *cap) {
    if (blk) {
        IMFMediaBuffer *mb;
        IMFSample *s;
        BYTE *d;
        if (FAILED(g_mf.create_buffer(len, &mb))) return -1;
        IMFMediaBuffer_Lock(mb, &d, NULL, NULL);
        memcpy(d, blk, len);
        IMFMediaBuffer_Unlock(mb);
        IMFMediaBuffer_SetCurrentLength(mb, len);
        if (FAILED(g_mf.create_sample(&s))) { IMFMediaBuffer_Release(mb); return -1; }
        IMFSample_AddBuffer(s, mb);
        HRESULT h = IMFTransform_ProcessInput(t, 0, s, 0);
        IMFSample_Release(s);
        IMFMediaBuffer_Release(mb);
        if (FAILED(h)) return -1;
    }
    for (;;) {
        IMFMediaBuffer *mb;
        IMFSample *s;
        if (FAILED(g_mf.create_buffer(room, &mb))) return -1;
        if (FAILED(g_mf.create_sample(&s))) { IMFMediaBuffer_Release(mb); return -1; }
        IMFSample_AddBuffer(s, mb);
        MFT_OUTPUT_DATA_BUFFER ob = {0, s, 0, NULL};
        DWORD st = 0;
        HRESULT h = IMFTransform_ProcessOutput(t, 0, 1, &ob, &st);
        if (ob.pEvents) IMFCollection_Release(ob.pEvents);
        if (SUCCEEDED(h)) {
            BYTE *d;
            DWORD got = 0;
            IMFMediaBuffer_Lock(mb, &d, NULL, &got);
            if (*n + got > *cap) {
                size_t c = (*n + got) * 2;
                BYTE *x = realloc(*out, c);
                if (!x) { IMFMediaBuffer_Unlock(mb); IMFSample_Release(s); IMFMediaBuffer_Release(mb); return -1; }
                *out = x;
                *cap = c;
            }
            memcpy(*out + *n, d, got);
            *n += got;
            IMFMediaBuffer_Unlock(mb);
        }
        IMFSample_Release(s);
        IMFMediaBuffer_Release(mb);
        if (h == MF_E_TRANSFORM_NEED_MORE_INPUT) return 0;
        if (FAILED(h)) return -1;
    }
}

// The whole sound as Windows' reader gives it, in the output type OT (PCM or float at the file's
// own rate and channels); NULL and WHY when it can't be
static BYTE *wma_decode(const BYTE *f, size_t n, IMFMediaType *ot, size_t *bytes, UINT32 *frame_bytes, const char **why, int *short_end) {
    *short_end = 0;
    struct wma_src w;
    *bytes = 0;
    if ((*why = asf_demux(f, n, &w))) return NULL;
    const WAVEFORMATEX *wf = w.wf;
    // the decoder's frame (FFmpeg's wma frame_len_bits for v2): 2048 above 22.05 kHz; only
    // 44.1 kHz is measured against Windows
    if (wf->nSamplesPerSec <= 22050 || wf->nSamplesPerSec > 48000) { free(w.data); *why = "a rate not measured"; return NULL; }
    const UINT32 L = 2048;
    IMFTransform *t = NULL;
    IMFMediaType *it = NULL;
    BYTE *out = NULL, *held = NULL;
    size_t on = 0, ocap = 0, hn = 0, hcap = 0;
    UINT32 fb = 0, rate = 0, ch = 0;
    *why = "the decoder";
    if (!mf_load() || FAILED(CoCreateInstance(&g_wma_decoder, NULL, CLSCTX_INPROC_SERVER, &IID_IMFTransform, (void **)&t))) goto fail;
    if (FAILED(g_mf.create_type(&it)) || FAILED(g_mf.type_from_wave(it, wf, sizeof *wf + wf->cbSize)) || FAILED(IMFTransform_SetInputType(t, 0, it, 0))) goto fail;
    *why = "its output type";
    IMFMediaType_GetUINT32(ot, &MF_MT_AUDIO_BLOCK_ALIGNMENT, &fb);
    IMFMediaType_GetUINT32(ot, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
    IMFMediaType_GetUINT32(ot, &MF_MT_AUDIO_NUM_CHANNELS, &ch);
    if (!fb || rate != wf->nSamplesPerSec || ch != wf->nChannels || FAILED(IMFTransform_SetOutputType(t, 0, ot, 0))) goto fail;
    *why = "decoding";
    const DWORD room = 16 * L * fb, B = wf->nBlockAlign;
    for (size_t at = 0; at < w.len; at += B)
        if (wma_feed(t, w.data + at, B, room, &out, &on, &ocap) < 0) goto fail;
    // the frame it holds: flushed, then the last block again - its first frame out is the held one
    // (sample-exact against Windows). When that block alone gives nothing (its first frame begins in
    // the block before: 3 of one song's 119 sounds, 2026-11-27) the decoder's held frame can't be had
    // exactly - two blocks again, a drain, the first block after it: all 11-76 % off Windows' - so
    // the sound ends one frame (46 ms) early, faded over its last 128 frames unless it ends near
    // silence already: nothing plays that shouldn't, and its start is exact
    if (FAILED(IMFTransform_ProcessMessage(t, MFT_MESSAGE_COMMAND_FLUSH, 0))) goto fail;
    if (wma_feed(t, w.data + w.len - B, B, room, &held, &hn, &hcap) < 0) goto fail;
    static __thread char why_buf[160];
    snprintf(why_buf, sizeof why_buf, "fewer frames than expected: %zu blocks, %zu frames from the decoder", w.len / B, on / fb);
    *why = why_buf;
    if (on < 2 * (size_t)L * fb) goto fail;
    memmove(out, out + 2 * (size_t)L * fb, on - 2 * (size_t)L * fb);
    on -= 2 * (size_t)L * fb;
    if (hn >= (size_t)L * fb) {
        if (on + (size_t)L * fb > ocap) { BYTE *x = realloc(out, on + (size_t)L * fb); if (!x) goto fail; out = x; }
        memcpy(out + on, held, (size_t)L * fb);
        on += (size_t)L * fb;
        *short_end = 0;
    } else {
        GUID sub = {0};
        UINT32 bits = 0;
        IMFMediaType_GetGUID(ot, &MF_MT_SUBTYPE, &sub);
        IMFMediaType_GetUINT32(ot, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
        const int f32 = IsEqualGUID(&sub, &MFAudioFormat_Float) && bits == 32, s16 = IsEqualGUID(&sub, &MFAudioFormat_PCM) && bits == 16;
        const size_t frames = on / fb, nsamp = fb / (bits / 8 ? bits / 8 : 1);
        double peak = 0;   // the last 32 frames' peak, full scale 1
        for (size_t i = frames > 32 ? frames - 32 : 0; i < frames; i++)
            for (size_t c = 0; c < nsamp; c++) {
                double v = f32 ? fabs(((float *)out)[i * nsamp + c]) : s16 ? abs(((int16_t *)out)[i * nsamp + c]) / 32768.0 : 0;
                if (v > peak) peak = v;
            }
        *short_end = 1;
        if ((f32 || s16) && peak > 0.001 && frames >= 128) {   // above -60 dBFS: a linear fade to zero
            for (size_t i = frames - 128; i < frames; i++) {
                const double g = (double)(frames - 1 - i) / 128.0;
                for (size_t c = 0; c < nsamp; c++) {
                    if (f32) ((float *)out)[i * nsamp + c] *= (float)g;
                    else ((int16_t *)out)[i * nsamp + c] = (int16_t)lrint(((int16_t *)out)[i * nsamp + c] * g);
                }
            }
            *short_end = 2;
        }
    }
    *bytes = on;
    *frame_bytes = fb;
    *why = NULL;
fail:
    free(held);
    free(w.data);
    if (it) IMFMediaType_Release(it);
    if (t) IMFTransform_Release(t);
    if (*why) { free(out); return NULL; }
    return out;
}
static IMFSourceReaderVtbl r_srd;
static unsigned g_wma_whole, g_wma_short, g_wma_wine;   // this load's sounds: decoded here whole / short, left to Wine
static double g_wma_last_made;
static int g_wma_fix;   // HK_PC64_WMA_FIX (on unless =0)
#define DL_SR 4096
static struct dl_sr {
    IMFSourceReader *r;
    unsigned id, reads, samples, bytes, lead, sounded, eos, gaps;
    double made, first_read, last_read;
    LONGLONG first_ts, next_ts;
    BYTE *file;            // the ASF file's bytes, until the first read decodes them
    size_t file_len;
    BYTE *pcm;             // the sound as Windows' reader gives it (NULL: Wine's own reader answers)
    size_t pcm_len, at;    // bytes; where the next read starts
    UINT32 fb, rate;       // a frame's bytes, the rate
    const char *why;       // why not (the first read's answer)
} g_sr[DL_SR];
static unsigned g_sr_n, g_sr_ids;
static struct dl_sr *sr_find(IMFSourceReader *r) {
    for (unsigned i = g_sr_n; i-- > 0;) if (g_sr[i].r == r) return &g_sr[i];
    return NULL;
}
static void sr_lock(void) { EnterCriticalSection(&g_dl_lock); }
static void sr_unlock(void) { LeaveCriticalSection(&g_dl_lock); }

static HRESULT WINAPI dl_sr_SetCurrentMediaType(IMFSourceReader *r, DWORD st, DWORD *res, IMFMediaType *ty) {
    HRESULT h = r_srd.SetCurrentMediaType(r, st, res, ty);
    sr_lock();
    struct dl_sr *m = sr_find(r);
    unsigned id = m ? m->id : 0;
    sr_unlock();
    if (g_dl_on && id && id <= 4) {
        GUID sub = {0}, maj = {0};
        UINT32 rate = 0, ch = 0, bits = 0, align = 0;
        IMFMediaType_GetGUID(ty, &MF_MT_MAJOR_TYPE, &maj);
        IMFMediaType_GetGUID(ty, &MF_MT_SUBTYPE, &sub);
        IMFMediaType_GetUINT32(ty, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        IMFMediaType_GetUINT32(ty, &MF_MT_AUDIO_NUM_CHANNELS, &ch);
        IMFMediaType_GetUINT32(ty, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
        IMFMediaType_GetUINT32(ty, &MF_MT_AUDIO_BLOCK_ALIGNMENT, &align);
        pc64_log("decode: source reader %u SetCurrentMediaType stream %lx: major %08lx subtype %08lx, %u Hz, %u ch, %u bits, align %u: %08lx",
                 id, (unsigned long)st, (unsigned long)maj.Data1, (unsigned long)sub.Data1, rate, ch, bits, align, (unsigned long)h);
    }
    return h;
}
static HRESULT WINAPI dl_sr_SetCurrentPosition(IMFSourceReader *r, REFGUID fmt, REFPROPVARIANT pos) {
    HRESULT h = r_srd.SetCurrentPosition(r, fmt, pos);
    sr_lock();
    struct dl_sr *m = sr_find(r);
    if (m && g_dl_on && m->id <= 40) pc64_log("decode: source reader %u SetCurrentPosition vt %u %.2f ms", m->id, pos->vt, pos->vt == VT_I8 ? pos->hVal.QuadPart / 1e4 : -1.0);
    if (m && m->pcm && SUCCEEDED(h) && pos->vt == VT_I8) {
        unsigned long long f = pos->hVal.QuadPart < 0 ? 0 : (unsigned long long)pos->hVal.QuadPart * m->rate / 10000000ull;
        m->at = f * m->fb < m->pcm_len ? f * m->fb : m->pcm_len;
    }
    sr_unlock();
    return h;
}
#define SR_FIRST_AUDIO 0xFFFFFFFDu
#define SR_ANY 0xFFFFFFFEu
// the first audio read: the file decoded here (outside the lock: the decoder takes its time)
static void sr_decode(IMFSourceReader *r, struct dl_sr *m) {
    BYTE *file = m->file;
    size_t len = m->file_len;
    m->file = NULL;
    sr_unlock();
    IMFMediaType *ot = NULL;
    const char *why = "no current type";
    size_t n = 0;
    UINT32 fb = 0, rate = 0;
    BYTE *pcm = NULL;
    int short_end = 0;
    if (SUCCEEDED(r_srd.GetCurrentMediaType(r, SR_FIRST_AUDIO, &ot))) {
        pcm = wma_decode(file, len, ot, &n, &fb, &why, &short_end);
        IMFMediaType_GetUINT32(ot, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        IMFMediaType_Release(ot);
    }
    free(file);
    const char *dir = getenv("HK_PC64_WMA_DUMP");
    if (dir && pcm && m->id <= 400) {
        char p[MAX_PATH];
        snprintf(p, sizeof p, "%s\\r%04u.pcm", dir, m->id);
        FILE *f = fopen(p, "wb");
        if (f) { fwrite(pcm, 1, n, f); fclose(f); }
    }
    sr_lock();
    m->pcm = pcm;
    m->pcm_len = n;
    m->fb = fb;
    m->rate = rate;
    m->at = 0;
    m->why = why;
    if (!pcm) g_wma_wine++;
    else if (short_end) g_wma_short++;
    else g_wma_whole++;
    static unsigned told, told_short;
    if (!pcm && told++ < 20) pc64_log("sound: a keysound left to Wine's WMA reader (%s)", why);
    if (pcm && short_end && told_short++ < 20)
        pc64_log("sound: a keysound's last frame not available from Wine's decoder: ends 46 ms early (%zu frames; %s)", n / fb,
                 short_end == 2 ? "its last 128 frames faded" : "it ends near silence: not faded");
}
static void wma_summary(void) {   // (under the lock)
    if (g_wma_whole + g_wma_short + g_wma_wine)
        pc64_log("sound: %u keysounds decoded here (%u whole, %u without their last frame), %u left to Wine's WMA reader",
                 g_wma_whole + g_wma_short, g_wma_whole, g_wma_short, g_wma_wine);
    g_wma_whole = g_wma_short = g_wma_wine = 0;
}
static void wma_summary_at_exit(void) {
    sr_lock();
    wma_summary();
    sr_unlock();
}
// a read answered from the PCM: 4096 frames a sample, timed from its start, the end as Windows'
static HRESULT sr_serve(struct dl_sr *m, DWORD *ai, DWORD *flags, LONGLONG *ts, IMFSample **s) {
    if (ai) *ai = 0;
    if (s) *s = NULL;
    const size_t left = m->pcm_len - m->at;
    const LONGLONG when = (LONGLONG)((unsigned long long)(m->at / m->fb) * 10000000ull / m->rate);
    if (!left) {
        if (flags) *flags = MF_SOURCE_READERF_ENDOFSTREAM;
        if (ts) *ts = when;
        return S_OK;
    }
    if (!s) return E_POINTER;
    const size_t take = left < (size_t)4096 * m->fb ? left : (size_t)4096 * m->fb;
    IMFMediaBuffer *mb;
    IMFSample *x;
    BYTE *d;
    if (FAILED(g_mf.create_buffer((DWORD)take, &mb))) return E_OUTOFMEMORY;
    if (FAILED(g_mf.create_sample(&x))) { IMFMediaBuffer_Release(mb); return E_OUTOFMEMORY; }
    IMFMediaBuffer_Lock(mb, &d, NULL, NULL);
    memcpy(d, m->pcm + m->at, take);
    IMFMediaBuffer_Unlock(mb);
    IMFMediaBuffer_SetCurrentLength(mb, (DWORD)take);
    IMFSample_AddBuffer(x, mb);
    IMFMediaBuffer_Release(mb);
    m->at += take;
    const LONGLONG end = (LONGLONG)((unsigned long long)(m->at / m->fb) * 10000000ull / m->rate);
    IMFSample_SetSampleTime(x, when);
    IMFSample_SetSampleDuration(x, end - when);
    if (flags) *flags = 0;
    if (ts) *ts = when;
    *s = x;
    return S_OK;
}
static HRESULT WINAPI dl_sr_ReadSample(IMFSourceReader *r, DWORD st, DWORD fl, DWORD *ai, DWORD *flags, LONGLONG *ts, IMFSample **s) {
    HRESULT h;
    sr_lock();
    struct dl_sr *m = sr_find(r);
    const int audio = st == SR_FIRST_AUDIO || st == SR_ANY || st == 0;
    if (m && m->file && audio && !(fl & MF_SOURCE_READER_CONTROLF_DRAIN)) sr_decode(r, m);
    if (m && m->pcm && audio) {
        h = sr_serve(m, ai, flags, ts, s);
        sr_unlock();
    } else {
        sr_unlock();
        h = r_srd.ReadSample(r, st, fl, ai, flags, ts, s);
        sr_lock();
        m = sr_find(r);
    }
    double now = dl_ms();
    if (m && g_dl_on) {
        if (!m->reads) m->first_read = now;
        m->last_read = now;
        m->reads++;
        if (flags && (*flags & MF_SOURCE_READERF_ENDOFSTREAM)) m->eos++;
        if (SUCCEEDED(h) && s && *s) {
            IMFMediaBuffer *mb = NULL;
            DWORD len = 0;
            BYTE *d;
            LONGLONG du = 0;
            IMFSample_GetSampleDuration(*s, &du);
            if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(*s, &mb))) {
                if (SUCCEEDED(IMFMediaBuffer_Lock(mb, &d, NULL, &len))) {
                    if (!m->sounded) { DWORD i = 0; while (i + 1 < len && !d[i] && !d[i + 1]) i += 2; if (i + 1 < len) m->sounded = 1; m->lead += i; }
                    IMFMediaBuffer_Unlock(mb);
                }
                IMFMediaBuffer_Release(mb);
            }
            if (!m->samples) m->first_ts = ts ? *ts : -1;
            else if (ts && *ts != m->next_ts) m->gaps++;
            if (ts) m->next_ts = *ts + du;
            if (m->id <= 4 && m->samples < 4)
                pc64_log("decode: source reader %u sample %u: time %.3f ms dur %.3f ms, %lu bytes, flags %lx, %.1f ms after its making%s",
                         m->id, m->samples, ts ? *ts / 1e4 : -1.0, du / 1e4, (unsigned long)len, flags ? (unsigned long)*flags : 0ul, now - m->made,
                         m->pcm ? " (decoded here)" : "");
            m->samples++;
            m->bytes += len;
        }
    }
    sr_unlock();
    return h;
}
static ULONG WINAPI dl_sr_Release(IMFSourceReader *r) {
    ULONG c = r_srd.Release(r);
    if (c) return c;
    sr_lock();
    struct dl_sr *m = sr_find(r);
    if (m) {
        if (g_dl_on && (m->id <= 60 || m->id % 200 == 0))
            pc64_log("decode: source reader %u released: %u reads, %u samples, %u bytes, first time %.2f ms, %u time gaps, %u zero bytes before sound, eos %u; "
                     "made -> first read %.1f, -> last read %.1f, -> release %.1f ms; %s%s",
                     m->id, m->reads, m->samples, m->bytes, m->first_ts / 1e4, m->gaps, m->lead, m->eos, m->first_read - m->made, m->last_read - m->made,
                     dl_ms() - m->made, m->pcm ? "decoded here" : "Wine's reader", m->why ? m->why : "");
        free(m->file);
        free(m->pcm);
        memset(m, 0, sizeof *m);
    }
    sr_unlock();
    return c;
}
// HK_PC64_WMA_DUMP=FOLDER (tests): each reader's file and the PCM decoded here, as rNNNN.asf / rNNNN.pcm
static void sr_dump(unsigned id, const BYTE *file, size_t len) {
    const char *dir = getenv("HK_PC64_WMA_DUMP");
    if (!dir || id > 400) return;
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\r%04u.asf", dir, id);
    FILE *f = fopen(p, "wb");
    if (f) { fwrite(file, 1, len, f); fclose(f); }
}
static HRESULT(WINAPI *r_MFCreateSourceReaderFromByteStream)(IMFByteStream *, IMFAttributes *, IMFSourceReader **);
static HRESULT WINAPI dl_MFCreateSourceReaderFromByteStream(IMFByteStream *bs, IMFAttributes *attr, IMFSourceReader **out) {
    double t = dl_ms();
    IUnknown *cb = NULL;
    int async = attr && SUCCEEDED(IMFAttributes_GetUnknown(attr, &MF_SOURCE_READER_ASYNC_CALLBACK, &IID_IUnknown, (void **)&cb));
    if (cb) IUnknown_Release(cb);
    // the bytes, before Wine's reader reads them (its position put back)
    QWORD len = 0, was = 0;
    BYTE *file = NULL;
    ULONG got = 0;
    if (g_wma_fix && !async && bs && SUCCEEDED(IMFByteStream_GetLength(bs, &len)) && len >= 128 && len < (64u << 20) &&
        SUCCEEDED(IMFByteStream_GetCurrentPosition(bs, &was)) && (file = malloc(len))) {
        ULONG more = 0;   // (an ASF file's first 16 bytes first: nothing else is read whole)
        if (FAILED(IMFByteStream_SetCurrentPosition(bs, 0)) || FAILED(IMFByteStream_Read(bs, file, 16, &got)) || got != 16 ||
            memcmp(file, &g_asf_header, 16) || FAILED(IMFByteStream_Read(bs, file + 16, (ULONG)len - 16, &more)) || got + more != len) {
            free(file);
            file = NULL;
        }
        IMFByteStream_SetCurrentPosition(bs, was);
    }
    HRESULT h = r_MFCreateSourceReaderFromByteStream(bs, attr, out);
    if (SUCCEEDED(h) && *out) {
        if (!r_srd.ReadSample) {
            IMFSourceReaderVtbl *v = (*out)->lpVtbl;
            r_srd = *v;
            pc64_patch(&v->SetCurrentMediaType, (void *)dl_sr_SetCurrentMediaType);
            pc64_patch(&v->SetCurrentPosition, (void *)dl_sr_SetCurrentPosition);
            pc64_patch(&v->ReadSample, (void *)dl_sr_ReadSample);
            pc64_patch(&v->Release, (void *)dl_sr_Release);
        }
        sr_lock();
        const double now = dl_ms();   // a song's load: its readers come together; the last load's count first
        if (g_wma_last_made && now - g_wma_last_made > 2000) wma_summary();
        g_wma_last_made = now;
        struct dl_sr *m = NULL;
        for (unsigned i = 0; i < g_sr_n; i++) if (!g_sr[i].r) { m = &g_sr[i]; break; }
        if (!m && g_sr_n < DL_SR) m = &g_sr[g_sr_n++];
        if (m) {
            memset(m, 0, sizeof *m);
            m->r = *out;
            m->id = ++g_sr_ids;
            m->made = dl_ms();
            m->file = file;
            m->file_len = (size_t)len;
            file = NULL;
        }
        unsigned id = m ? m->id : 0;
        if (m && m->file) sr_dump(id, m->file, m->file_len);
        sr_unlock();
        if (g_dl_on && (id <= 6 || id % 200 == 0))
            pc64_log("decode: source reader %u made in %.1f ms (%llu bytes%s) at %.1f ms, thread %lu", id, dl_ms() - t, (unsigned long long)len, async ? ", asynchronous" : "", t,
                     GetCurrentThreadId());
    } else if (g_dl_on) pc64_log("decode: MFCreateSourceReaderFromByteStream %08lx", (unsigned long)h);
    free(file);
    return h;
}

void pc64_decode_log_install(HMODULE game) {
    static int done;
    if (done) return;
    done = 1;
    InitializeCriticalSection(&g_dl_lock);
    // Wine's WMA decoder only: on Windows the reader starts at the sound's first sample, and
    // dropping 4096 frames there would cut every keysound's start. HK_PC64_WMA_FIX=0: off;
    // =1: on under Wine (as by default), ignored on Windows
    const char *fix = getenv("HK_PC64_WMA_FIX");
    const int wine = pc64_under_wine();
    g_wma_fix = pc64_game_is_iidx() && wine && !(fix && *fix == '0');
    if (pc64_game_is_iidx() && !wine)
        pc64_log("sound: keysounds through Windows' own WMA reader: the Wine decode fix is not needed on Windows%s",
                 fix && *fix == '1' ? " (HK_PC64_WMA_FIX=1 ignored: it would cut their starts here)" : "");
    g_dl_on = getenv("HK_PC64_DECODE_LOG") != NULL;
    if (g_wma_fix || g_dl_on)
        r_MFCreateSourceReaderFromByteStream = pc64_import(game, "MFReadWrite.dll", "MFCreateSourceReaderFromByteStream", (void *)dl_MFCreateSourceReaderFromByteStream);
    if (g_wma_fix) atexit(wma_summary_at_exit);
    if (g_wma_fix) pc64_log("sound: keysounds decoded as Windows does, under Wine: %s (HK_PC64_WMA_FIX=0: Wine's WMA reader)", r_MFCreateSourceReaderFromByteStream ? "on" : "the import isn't there");
    if (!g_dl_on) return;
    r_WMCreateReader = pc64_import(game, "WMVCore.DLL", "WMCreateReader", (void *)dl_WMCreateReader);
    r_acmStreamConvert = pc64_import(game, "MSACM32.dll", "acmStreamConvert", (void *)dl_acmStreamConvert);
    r_MFTEnumEx = pc64_import(game, "MFPlat.DLL", "MFTEnumEx", (void *)dl_MFTEnumEx);
    pc64_log("decode: MFTEnumEx %s, MFCreateSourceReaderFromByteStream %s", r_MFTEnumEx ? "followed" : "not imported", r_MFCreateSourceReaderFromByteStream ? "followed" : "not imported");
    pc64_log("decode: HK_PC64_DECODE_LOG: WMCreateReader %s, acmStreamConvert %s", r_WMCreateReader ? "followed" : "not imported",
             r_acmStreamConvert ? "followed" : "not imported");
}
