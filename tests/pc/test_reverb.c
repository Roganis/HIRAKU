// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit loader's stand-ins for DirectSound's effects (runtime/pc64/reverb.c), as the 64-bit PC
// beatmania IIDX and a DMO host call them: made where Windows has no such class or under Wine (and
// Windows' own object passed on where it has); its interfaces and their identity; the streaming
// resources asked for before the types; the types (accepted, refused, output = input); with
// HK_PC64_REVERB=passthrough in-place processing leaving the sound as it is, ProcessInput/
// ProcessOutput handing the same bytes out over two output buffers; the parameters' ranges; Clone;
// then each of the nine effects made and heard: an echo where it should be, the I3DL2 reverb's tail
// (float and 16-bit). The sound itself is tests/pc/test_fxdsp.c's. Built for Windows and run under
// Wine by tests/pc/test_reverb.sh.
#define COBJMACROS
#include <windows.h>
#include <dsound.h>
#include <mediaerr.h>
#include <mediaobj.h>
#include <mmreg.h>
#include <math.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef HRESULT(WINAPI *pc64_cocreate_fn)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);
int pc64_dsfx_clsid(REFCLSID c);
HRESULT pc64_dsfx_create(pc64_cocreate_fn real, REFCLSID c, LPUNKNOWN outer, DWORD ctx, REFIID iid, void **out);
static int g_wine;
int pc64_under_wine(void) { return g_wine; }
volatile unsigned pc64_frames;   // (the loader's picture count, in reverb.c's log lines)

static int checks, failed, logged;
void pc64_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    printf("log: "), vprintf(fmt, a), printf("\n");
    va_end(a);
    logged++;
}
#define CHECK(c)                                                                    \
    do {                                                                            \
        checks++;                                                                   \
        if (!(c)) failed++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
    } while (0)

static const GUID clsid = {0xEF985E71, 0xD5C7, 0x42D4, {0xBA, 0x4D, 0x2D, 0x07, 0x3E, 0x2E, 0x96, 0xF4}};
static const GUID iid_fx = {0x4b166a6a, 0x0d66, 0x43f3, {0x80, 0xe3, 0xee, 0x62, 0x80, 0xde, 0xe1, 0xa4}};
static const GUID iid_mo = {0xd8ad0f58, 0x5494, 0x4102, {0x97, 0xc5, 0xec, 0x79, 0x8e, 0x59, 0xbc, 0xf4}};
static const GUID iid_ip = {0x651b9ad0, 0x0fc7, 0x4aa9, {0x95, 0x38, 0xd8, 0x99, 0x31, 0x01, 0x07, 0x41}};
static const GUID iid_unk = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID audio = {0x73647561, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID pcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID wfx_format = {0x05589f81, 0xc356, 0x11ce, {0xbf, 0x01, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a}};

static const struct { GUID clsid, iid; } kinds[9] = {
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

static int real_calls;
static HRESULT WINAPI not_registered(REFCLSID c, LPUNKNOWN o, DWORD x, REFIID i, LPVOID *out) {
    (void)c, (void)o, (void)x, (void)i;
    real_calls++;
    *out = NULL;
    return REGDB_E_CLASSNOTREG;
}
static IUnknown *g_windows_object = (IUnknown *)(ULONG_PTR)0x1234;
static HRESULT WINAPI registered(REFCLSID c, LPUNKNOWN o, DWORD x, REFIID i, LPVOID *out) {
    (void)c, (void)o, (void)x, (void)i;
    real_calls++;
    *out = g_windows_object;
    return S_OK;
}

// A plain IMediaBuffer over a byte array
struct buf {
    IMediaBuffer b;
    LONG refs;
    BYTE *data;
    DWORD length, max;
};
#define BUF(p) ((struct buf *)(p))
static HRESULT WINAPI b_QI(IMediaBuffer *i, REFIID iid, void **out) {
    (void)iid;
    *out = i;
    BUF(i)->refs++;
    return S_OK;
}
static ULONG WINAPI b_AddRef(IMediaBuffer *i) { return (ULONG)++BUF(i)->refs; }
static ULONG WINAPI b_Release(IMediaBuffer *i) { return (ULONG)--BUF(i)->refs; }
static HRESULT WINAPI b_SetLength(IMediaBuffer *i, DWORD n) {
    if (n > BUF(i)->max) return E_INVALIDARG;
    BUF(i)->length = n;
    return S_OK;
}
static HRESULT WINAPI b_GetMaxLength(IMediaBuffer *i, DWORD *n) {
    *n = BUF(i)->max;
    return S_OK;
}
static HRESULT WINAPI b_GetBufferAndLength(IMediaBuffer *i, BYTE **p, DWORD *n) {
    if (p) *p = BUF(i)->data;
    if (n) *n = BUF(i)->length;
    return S_OK;
}
static IMediaBufferVtbl b_vtbl = {b_QI, b_AddRef, b_Release, b_SetLength, b_GetMaxLength, b_GetBufferAndLength};

int main(void) {
    CoInitialize(NULL);
    CHECK(pc64_dsfx_clsid(&clsid) && !pc64_dsfx_clsid(&iid_fx));
    // Windows' own object where it has the class
    IUnknown *u = NULL;
    CHECK(pc64_dsfx_create(registered, &clsid, NULL, CLSCTX_INPROC_SERVER, &iid_unk, (void **)&u) == S_OK && u == g_windows_object);
    // the stand-in where it hasn't, said once; the effect left out first (HK_PC64_REVERB=passthrough)
    u = NULL;
    real_calls = logged = 0;
    CHECK(pc64_dsfx_create(not_registered, &clsid, NULL, CLSCTX_INPROC_SERVER, &iid_unk, (void **)&u) == S_OK && u);
    CHECK(real_calls == 1 && logged == 1);
    IUnknown_Release(u);
    _putenv("HK_PC64_REVERB=passthrough");
    u = NULL;
    real_calls = logged = 0;
    CHECK(pc64_dsfx_create(not_registered, &clsid, NULL, CLSCTX_INPROC_SERVER, &iid_unk, (void **)&u) == S_OK && u);
    CHECK(real_calls == 0 && logged == 0);   // (not asked of Windows; said once a run)
    IMediaObject *mo = NULL;
    IMediaObjectInPlace *ip = NULL;
    IDirectSoundFXI3DL2Reverb *fx = NULL;
    IUnknown *again = NULL;
    CHECK(IUnknown_QueryInterface(u, &iid_mo, (void **)&mo) == S_OK && mo);
    CHECK(IUnknown_QueryInterface(u, &iid_ip, (void **)&ip) == S_OK && ip);
    CHECK(IUnknown_QueryInterface(u, &iid_fx, (void **)&fx) == S_OK && fx);
    CHECK(IDirectSoundFXI3DL2Reverb_QueryInterface(fx, &iid_unk, (void **)&again) == S_OK && again == u);   // one identity
    IUnknown_Release(again);
    void *none = (void *)1;
    CHECK(IUnknown_QueryInterface(u, &wfx_format, &none) == E_NOINTERFACE && !none);

    // the game's order: resources first, then the types (its mix: 2 channels, 44.1 kHz, 32-bit float)
    CHECK(IMediaObject_AllocateStreamingResources(mo) == S_OK);
    DWORD ins = 0, outs = 0;
    CHECK(IMediaObject_GetStreamCount(mo, &ins, &outs) == S_OK && ins == 1 && outs == 1);
    WAVEFORMATEX w = {WAVE_FORMAT_IEEE_FLOAT, 2, 44100, 44100 * 8, 8, 32, 0};
    DMO_MEDIA_TYPE t = {audio, pcm, TRUE, FALSE, 4, wfx_format, NULL, sizeof w, (BYTE *)&w};   // (the game's: PCM's subtype, a float format)
    BYTE frame[32];
    BYTE *data = frame;
    CHECK(IMediaObjectInPlace_Process(ip, 8, data, 0, 0) == (HRESULT)DMO_E_TYPE_NOT_SET);
    WAVEFORMATEX eight = {WAVE_FORMAT_IEEE_FLOAT, 8, 44100, 44100 * 32, 32, 32, 0};   // (Windows' effects take one or two channels)
    DMO_MEDIA_TYPE t8 = t;
    t8.pbFormat = (BYTE *)&eight;
    CHECK(IMediaObject_SetInputType(mo, 0, &t8, 0) == (HRESULT)DMO_E_TYPE_NOT_ACCEPTED);
    WAVEFORMATEX bad = w;
    bad.nBlockAlign = 7;
    DMO_MEDIA_TYPE tb = t;
    tb.pbFormat = (BYTE *)&bad;
    CHECK(IMediaObject_SetInputType(mo, 0, &tb, 0) == (HRESULT)DMO_E_TYPE_NOT_ACCEPTED);
    CHECK(IMediaObject_SetInputType(mo, 1, &t, 0) == (HRESULT)DMO_E_INVALIDSTREAMINDEX);
    CHECK(IMediaObject_SetInputType(mo, 0, &t, DMO_SET_TYPEF_TEST_ONLY) == S_OK);
    DMO_MEDIA_TYPE cur;
    CHECK(IMediaObject_GetInputCurrentType(mo, 0, &cur) == (HRESULT)DMO_E_TYPE_NOT_SET);   // (a test sets nothing)
    CHECK(IMediaObject_SetInputType(mo, 0, &t, 0) == S_OK);
    WAVEFORMATEX other = w;
    other.nSamplesPerSec = 48000, other.nAvgBytesPerSec = 48000 * 8;
    DMO_MEDIA_TYPE to = t;
    to.pbFormat = (BYTE *)&other;
    CHECK(IMediaObject_SetOutputType(mo, 0, &to, 0) == (HRESULT)DMO_E_TYPE_NOT_ACCEPTED);   // the output is the input's type
    CHECK(IMediaObject_SetOutputType(mo, 0, &t, 0) == S_OK);
    CHECK(IMediaObject_GetOutputCurrentType(mo, 0, &cur) == S_OK && cur.cbFormat == sizeof w && !memcmp(cur.pbFormat, &w, sizeof w));
    CoTaskMemFree(cur.pbFormat);
    DWORD size = 0, look = 9, align = 0;
    CHECK(IMediaObject_GetInputSizeInfo(mo, 0, &size, &look, &align) == S_OK && size == 8 && look == 0 && align == 1);

    // in place: the sound as it was
    static float sound[1000 * 2], copy[1000 * 2];
    for (int i = 0; i < 1000 * 2; i++) sound[i] = copy[i] = (float)((i * 7919) % 2001 - 1000) / 1000.0f;
    CHECK(IMediaObjectInPlace_Process(ip, sizeof sound, (BYTE *)sound, 0, 0) == S_OK);
    CHECK(!memcmp(sound, copy, sizeof sound));
    REFERENCE_TIME lat = 5;
    CHECK(IMediaObjectInPlace_GetLatency(ip, &lat) == S_OK && lat == 0);

    // out of place: 1000 frames in, 600 then 400 out, the same bytes
    static float out_a[1000 * 2], out_b[1000 * 2];
    struct buf in = {{&b_vtbl}, 1, (BYTE *)sound, sizeof sound, sizeof sound};
    struct buf oa = {{&b_vtbl}, 1, (BYTE *)out_a, 0, 600 * 8}, ob = {{&b_vtbl}, 1, (BYTE *)out_b, 0, sizeof out_b};
    DWORD flags = 0, status = 9;
    CHECK(IMediaObject_GetInputStatus(mo, 0, &flags) == S_OK && flags == DMO_INPUT_STATUSF_ACCEPT_DATA);
    CHECK(IMediaObject_ProcessInput(mo, 0, &in.b, 0, 0, 0) == S_OK && in.refs == 2);
    CHECK(IMediaObject_ProcessInput(mo, 0, &in.b, 0, 0, 0) == (HRESULT)DMO_E_NOTACCEPTING);
    DMO_OUTPUT_DATA_BUFFER o = {&oa.b, 0, 0, 0};
    CHECK(IMediaObject_ProcessOutput(mo, 0, 1, &o, &status) == S_OK && oa.length == 600 * 8);
    CHECK(o.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE);
    o.pBuffer = &ob.b;
    CHECK(IMediaObject_ProcessOutput(mo, 0, 1, &o, &status) == S_OK && ob.length == 400 * 8);
    CHECK(!(o.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE) && in.refs == 1);   // (the input given back)
    CHECK(!memcmp(out_a, copy, 600 * 8) && !memcmp(out_b, copy + 600 * 2, 400 * 8));
    CHECK(IMediaObject_ProcessOutput(mo, 0, 1, &o, &status) == S_FALSE);
    CHECK(IMediaObject_GetInputStatus(mo, 0, &flags) == S_OK && flags == DMO_INPUT_STATUSF_ACCEPT_DATA);
    CHECK(IMediaObject_ProcessInput(mo, 0, &in.b, 0, 0, 0) == S_OK && IMediaObject_Flush(mo) == S_OK && in.refs == 1);

    // the parameters: their ranges, kept
    DSFXI3DL2Reverb p;
    CHECK(IDirectSoundFXI3DL2Reverb_GetAllParameters(fx, &p) == S_OK && p.lRoom == DSFX_I3DL2REVERB_ROOM_DEFAULT &&
          p.flDecayTime == DSFX_I3DL2REVERB_DECAYTIME_DEFAULT);
    p.lRoom = -500, p.flDecayTime = 3.5f, p.flHFReference = 6000.0f;
    CHECK(IDirectSoundFXI3DL2Reverb_SetAllParameters(fx, &p) == S_OK);
    DSFXI3DL2Reverb q = p;
    q.flDecayTime = 25.0f;
    CHECK(IDirectSoundFXI3DL2Reverb_SetAllParameters(fx, &q) == E_INVALIDARG);
    memset(&q, 0, sizeof q);
    CHECK(IDirectSoundFXI3DL2Reverb_GetAllParameters(fx, &q) == S_OK && !memcmp(&q, &p, sizeof p));
    LONG quality = -1;
    CHECK(fx->lpVtbl->SetQuality(fx, 4) == E_INVALIDARG && fx->lpVtbl->SetQuality(fx, 3) == S_OK);
    CHECK(fx->lpVtbl->GetQuality(fx, &quality) == S_OK && quality == 3);
    DWORD preset = 99;
    CHECK(IDirectSoundFXI3DL2Reverb_SetPreset(fx, 30) == E_INVALIDARG && IDirectSoundFXI3DL2Reverb_SetPreset(fx, 5) == S_OK);
    CHECK(IDirectSoundFXI3DL2Reverb_GetPreset(fx, &preset) == S_OK && preset == 5);

    // a clone: the same types and parameters, an object of its own
    IMediaObjectInPlace *ip2 = NULL;
    IMediaObject *mo2 = NULL;
    CHECK(IMediaObjectInPlace_Clone(ip, &ip2) == S_OK && ip2 && ip2 != ip);
    CHECK(IMediaObjectInPlace_QueryInterface(ip2, &iid_mo, (void **)&mo2) == S_OK);
    CHECK(IMediaObject_GetInputCurrentType(mo2, 0, &cur) == S_OK && !memcmp(cur.pbFormat, &w, sizeof w));
    CoTaskMemFree(cur.pbFormat);
    CHECK(IMediaObjectInPlace_Process(ip2, sizeof sound, (BYTE *)sound, 0, 0) == S_OK && !memcmp(sound, copy, sizeof sound));
    CHECK(IMediaObject_Release(mo2) == 1 && IMediaObjectInPlace_Release(ip2) == 0);

    CHECK(IMediaObject_FreeStreamingResources(mo) == S_OK);
    IDirectSoundFXI3DL2Reverb_Release(fx);
    IMediaObjectInPlace_Release(ip);
    IMediaObject_Release(mo);
    CHECK(IUnknown_Release(u) == 0);
    _putenv("HK_PC64_REVERB=");

    // the nine effects, made under Wine although Wine registers each (its own do nothing)
    g_wine = 1;
    for (int k = 0; k < 9; k++) {
        real_calls = 0;
        IUnknown *e = NULL;
        void *own = NULL;
        CHECK(pc64_dsfx_clsid(&kinds[k].clsid));
        CHECK(pc64_dsfx_create(registered, &kinds[k].clsid, NULL, CLSCTX_INPROC_SERVER, &iid_unk, (void **)&e) == S_OK && e && e != g_windows_object);
        CHECK(real_calls == 0 && IUnknown_QueryInterface(e, &kinds[k].iid, &own) == S_OK && own);
        if (own) IUnknown_Release((IUnknown *)own);
        if (e) IUnknown_Release(e);
    }
    g_wine = 0;
    // an echo (its defaults: 500 ms, mix 50 %, feedback 50 %) at 500 ms in float, Windows' levels
    {
        IUnknown *e = NULL;
        IMediaObject *m = NULL;
        IMediaObjectInPlace *p = NULL;
        CHECK(pc64_dsfx_create(not_registered, &kinds[3].clsid, NULL, CLSCTX_INPROC_SERVER, &iid_unk, (void **)&e) == S_OK && e);
        IUnknown_QueryInterface(e, &iid_mo, (void **)&m);
        IUnknown_QueryInterface(e, &iid_ip, (void **)&p);
        CHECK(IMediaObject_SetInputType(m, 0, &t, 0) == S_OK && IMediaObject_SetOutputType(m, 0, &t, 0) == S_OK);
        static float echo[30000 * 2];
        memset(echo, 0, sizeof echo);
        echo[0] = echo[1] = 0.5f;
        for (int i = 0; i < 30000; i += 132) IMediaObjectInPlace_Process(p, (ULONG)((i + 132 > 30000 ? 30000 - i : 132) * 8), (BYTE *)(echo + i * 2), 0, 0);
        CHECK(echo[0] == 0.25f && fabsf(echo[22050 * 2] - 0.2165f) < 0.001f && fabsf(echo[22050 * 2 + 1] - 0.2165f) < 0.001f && echo[100 * 2] == 0);
        IMediaObjectInPlace_Release(p), IMediaObject_Release(m), IUnknown_Release(e);
    }
    // the I3DL2 reverb in 16-bit PCM: the dry sound at once, a tail after it
    {
        IUnknown *e = NULL;
        IMediaObject *m = NULL;
        IMediaObjectInPlace *p = NULL;
        CHECK(pc64_dsfx_create(not_registered, &clsid, NULL, CLSCTX_INPROC_SERVER, &iid_unk, (void **)&e) == S_OK && e);
        IUnknown_QueryInterface(e, &iid_mo, (void **)&m);
        IUnknown_QueryInterface(e, &iid_ip, (void **)&p);
        WAVEFORMATEX w16 = {WAVE_FORMAT_PCM, 2, 44100, 44100 * 4, 4, 16, 0};
        DMO_MEDIA_TYPE t16 = {audio, pcm, TRUE, FALSE, 4, wfx_format, NULL, sizeof w16, (BYTE *)&w16};
        CHECK(IMediaObject_SetInputType(m, 0, &t16, 0) == S_OK && IMediaObject_SetOutputType(m, 0, &t16, 0) == S_OK);
        static short pcm16[44100 * 2];
        memset(pcm16, 0, sizeof pcm16);
        pcm16[0] = pcm16[1] = 16000;
        for (int i = 0; i < 44100; i += 132) IMediaObjectInPlace_Process(p, (ULONG)((i + 132 > 44100 ? 44100 - i : 132) * 4), (BYTE *)(pcm16 + i * 2), 0, 0);
        double tail = 0;
        for (int i = 2 * 441; i < 2 * 44100; i++) tail += (double)pcm16[i] * pcm16[i];
        CHECK(pcm16[0] == 16000 && tail > 1e7);
        IMediaObjectInPlace_Release(p), IMediaObject_Release(m), IUnknown_Release(e);
    }
    printf("test_reverb: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
