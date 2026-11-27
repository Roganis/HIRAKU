// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit loader's I3DL2 reverb stand-in (runtime/pc64/reverb.c), as the 64-bit PC beatmania IIDX
// and a DMO host call it: made where Windows has no such class (and Windows' own object passed on
// where it has); its interfaces and their identity; the streaming resources asked for before the
// types; the types (accepted, refused, output = input); in-place processing leaving the sound as it
// is; ProcessInput/ProcessOutput handing the same bytes out over two output buffers; the parameters'
// ranges; Clone. Built for Windows and run under Wine by tests/pc/test_reverb.sh.
#define COBJMACROS
#include <windows.h>
#include <dsound.h>
#include <mediaerr.h>
#include <mediaobj.h>
#include <mmreg.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef HRESULT(WINAPI *pc64_cocreate_fn)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);
int pc64_reverb_clsid(REFCLSID c);
HRESULT pc64_reverb_create(pc64_cocreate_fn real, REFCLSID c, LPUNKNOWN outer, DWORD ctx, REFIID iid, void **out);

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
    CHECK(pc64_reverb_clsid(&clsid) && !pc64_reverb_clsid(&iid_fx));
    // Windows' own object where it has the class
    IUnknown *u = NULL;
    CHECK(pc64_reverb_create(registered, &clsid, NULL, CLSCTX_INPROC_SERVER, &iid_unk, (void **)&u) == S_OK && u == g_windows_object);
    // the stand-in where it hasn't, said once
    u = NULL;
    real_calls = logged = 0;
    CHECK(pc64_reverb_create(not_registered, &clsid, NULL, CLSCTX_INPROC_SERVER, &iid_unk, (void **)&u) == S_OK && u);
    CHECK(real_calls == 1 && logged == 1);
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

    // the game's order: resources first, then the types (its mix: 8 channels, 44.1 kHz, 32-bit float)
    CHECK(IMediaObject_AllocateStreamingResources(mo) == S_OK);
    DWORD ins = 0, outs = 0;
    CHECK(IMediaObject_GetStreamCount(mo, &ins, &outs) == S_OK && ins == 1 && outs == 1);
    WAVEFORMATEX w = {WAVE_FORMAT_IEEE_FLOAT, 8, 44100, 44100 * 32, 32, 32, 0};
    DMO_MEDIA_TYPE t = {audio, pcm, TRUE, FALSE, 4, wfx_format, NULL, sizeof w, (BYTE *)&w};
    BYTE frame[32];
    BYTE *data = frame;
    CHECK(IMediaObjectInPlace_Process(ip, 32, data, 0, 0) == (HRESULT)DMO_E_TYPE_NOT_SET);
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
    other.nSamplesPerSec = 48000, other.nAvgBytesPerSec = 48000 * 32;
    DMO_MEDIA_TYPE to = t;
    to.pbFormat = (BYTE *)&other;
    CHECK(IMediaObject_SetOutputType(mo, 0, &to, 0) == (HRESULT)DMO_E_TYPE_NOT_ACCEPTED);   // the output is the input's type
    CHECK(IMediaObject_SetOutputType(mo, 0, &t, 0) == S_OK);
    CHECK(IMediaObject_GetOutputCurrentType(mo, 0, &cur) == S_OK && cur.cbFormat == sizeof w && !memcmp(cur.pbFormat, &w, sizeof w));
    CoTaskMemFree(cur.pbFormat);
    DWORD size = 0, look = 9, align = 0;
    CHECK(IMediaObject_GetInputSizeInfo(mo, 0, &size, &look, &align) == S_OK && size == 32 && look == 0 && align == 1);

    // in place: the sound as it was
    static float sound[1000 * 8], copy[1000 * 8];
    for (int i = 0; i < 1000 * 8; i++) sound[i] = copy[i] = (float)((i * 7919) % 2001 - 1000) / 1000.0f;
    CHECK(IMediaObjectInPlace_Process(ip, sizeof sound, (BYTE *)sound, 0, 0) == S_OK);
    CHECK(!memcmp(sound, copy, sizeof sound));
    REFERENCE_TIME lat = 5;
    CHECK(IMediaObjectInPlace_GetLatency(ip, &lat) == S_OK && lat == 0);

    // out of place: 1000 frames in, 600 then 400 out, the same bytes
    static float out_a[1000 * 8], out_b[1000 * 8];
    struct buf in = {{&b_vtbl}, 1, (BYTE *)sound, sizeof sound, sizeof sound};
    struct buf oa = {{&b_vtbl}, 1, (BYTE *)out_a, 0, 600 * 32}, ob = {{&b_vtbl}, 1, (BYTE *)out_b, 0, sizeof out_b};
    DWORD flags = 0, status = 9;
    CHECK(IMediaObject_GetInputStatus(mo, 0, &flags) == S_OK && flags == DMO_INPUT_STATUSF_ACCEPT_DATA);
    CHECK(IMediaObject_ProcessInput(mo, 0, &in.b, 0, 0, 0) == S_OK && in.refs == 2);
    CHECK(IMediaObject_ProcessInput(mo, 0, &in.b, 0, 0, 0) == (HRESULT)DMO_E_NOTACCEPTING);
    DMO_OUTPUT_DATA_BUFFER o = {&oa.b, 0, 0, 0};
    CHECK(IMediaObject_ProcessOutput(mo, 0, 1, &o, &status) == S_OK && oa.length == 600 * 32);
    CHECK(o.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE);
    o.pBuffer = &ob.b;
    CHECK(IMediaObject_ProcessOutput(mo, 0, 1, &o, &status) == S_OK && ob.length == 400 * 32);
    CHECK(!(o.dwStatus & DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE) && in.refs == 1);   // (the input given back)
    CHECK(!memcmp(out_a, copy, 600 * 32) && !memcmp(out_b, copy + 600 * 8, 400 * 32));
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
    printf("test_reverb: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
