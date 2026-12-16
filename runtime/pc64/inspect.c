// Diagnostic logging of one run, each behind its own environment switch, all off by default (the
// hold-ups' below too: HK_PC64_HOLDUP_MS or HK_LOG_ALL_SLOW=1), and with a switch off nothing is
// hooked (the run is as without this file; tests):
//   HK_PC64_WIN_LOG=1    who ends the run — PostQuitMessage, ExitProcess, FreeLibraryAndExitThread,
//                       DestroyWindow, each with the caller as module+offset — and the messages the
//                       game's windows receive (WM_CLOSE, WM_DESTROY, WM_QUIT, WM_ACTIVATEAPP,
//                       WM_KILLFOCUS, with wParam), plus WM_QUIT as PeekMessage/PostThreadMessage
//                       give it
//   HK_PC64_THREAD_LOG=1 the threads started (CreateThread: the start routine as module+offset)
//                       and ended (their exit code), and ExitThread's caller and code
//   HK_PC64_DISP_LOG=1   the monitors and display devices the game enumerates (EnumDisplayDevices,
//                       EnumDisplayMonitors, EnumDisplaySettings) and what it is told of them
//                       (the Direct3D side is logged in display.c)
//   HK_PC64_NAME_LOG=1   avs2-core's string compare (ordinal 229), as the game and its AFP modules call
//                       it: calls a second, the busiest call sites (module+offset) and a sample of the
//                       strings compared, every 5 seconds (the music select's names looked up by
//                       the hundred thousand a frame, 2026-11-23)
//   HK_PC64_PROFILE=FILE:HZ:LO:HI  the main thread's call chains, sampled HZ times a second of wall
//                       time while the main screen's pictures are LO..HI, into FILE (below)
#include "pc64.h"
#include "../pc/link.h"
#include "gowait.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int on(const char *name) {
    const char *v = getenv(name);
    return v && *v && *v != '0';
}
static int g_win, g_thread, g_disp;

// an address as module+offset, on its own line
static void where(const char *lead, const void *at) {
    HMODULE m = NULL;
    char path[MAX_PATH] = "?";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, at, &m);
    if (m) GetModuleFileNameA(m, path, sizeof path);
    const char *b = strrchr(path, '\\');
    pc64_log("%s%s+%llx", lead, b ? b + 1 : path, (unsigned long long)((const char *)at - (const char *)m));
}
// the hook's caller (the game's call site)
static void caller(void) {
    void *frames[2];
    if (CaptureStackBackTrace(2, 2, frames, NULL)) where("  called by ", frames[0]);
}

// hook a module's import quietly (a diagnostic: a module that doesn't import it is just not
// logged — and must not clear the real target another module's hook found)
#define HOOKQ(m, dll, name, fn, keep) do { void *o_ = pc64_import(m, dll, name, (void *)(fn)); \
    if (o_ && keep) *(void **)(keep) = o_; } while (0)

// --- HK_PC64_WIN_LOG: who ends the run, and the messages the game's windows receive
static void(WINAPI *r_ExitProcess)(UINT);
static void(WINAPI *r_FreeLibraryAndExitThread)(HMODULE, UINT);
static void(WINAPI *r_ExitThread)(DWORD);
static void WINAPI ExitProcess_(UINT code) {
    pc64_log("win: ExitProcess(%lu)", (unsigned long)code);
    caller();
    pc64_frame_log_exit();   // HK_PC64_FRAME_LOG: the exit line and thread table before the process goes
    r_ExitProcess(code);
}
static void WINAPI FreeLibraryAndExitThread_(HMODULE m, UINT code) {
    pc64_log("win: FreeLibraryAndExitThread(%p, %lu)", (void *)m, (unsigned long)code);
    caller();
    r_FreeLibraryAndExitThread(m, code);
}
static void WINAPI ExitThread_(DWORD code) {
    pc64_log("thread: ExitThread(%lu)", (unsigned long)code);
    caller();
    r_ExitThread(code);
}
static BOOL(WINAPI *r_PostQuitMessage)(int);
static void WINAPI PostQuitMessage_(int code) {
    pc64_log("win: PostQuitMessage(%d)", code);
    caller();
    r_PostQuitMessage(code);
}
static BOOL(WINAPI *r_PostThreadMessageA)(DWORD, UINT, WPARAM, LPARAM);
static BOOL WINAPI PostThreadMessageA_(DWORD tid, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_QUIT) {
        pc64_log("win: PostThreadMessage WM_QUIT to thread %lu", (unsigned long)tid);
        caller();
    }
    return r_PostThreadMessageA(tid, msg, wp, lp);
}
static BOOL(WINAPI *r_DestroyWindow)(HWND);
static BOOL WINAPI DestroyWindow_(HWND w) {
    char title[64] = "";
    GetWindowTextA(w, title, sizeof title);
    pc64_log("win: DestroyWindow(%p \"%s\")", (void *)w, title);
    caller();
    return r_DestroyWindow(w);
}
static BOOL(WINAPI *r_PeekMessageA)(LPMSG, HWND, UINT, UINT, UINT);
static BOOL WINAPI PeekMessageA_(LPMSG m, HWND w, UINT fmin, UINT fmax, UINT rem) {
    const BOOL r = r_PeekMessageA(m, w, fmin, fmax, rem);
    if (r && m && m->message == WM_QUIT) pc64_log("win: PeekMessage -> WM_QUIT wParam %llx", (unsigned long long)m->wParam);
    return r;
}

// the game's window procedures, wrapped to log the messages that matter
static struct { char cls[64]; WNDPROC orig; } g_classes[32];
static int g_ncls;
static LRESULT CALLBACK wndproc_(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    char cls[64] = "";
    GetClassNameA(w, cls, sizeof cls);
    WNDPROC orig = NULL;
    for (int i = 0; i < g_ncls; i++)
        if (!strcmp(g_classes[i].cls, cls)) orig = g_classes[i].orig;
    if (!orig) orig = DefWindowProcA;
    if (msg == WM_CLOSE || msg == WM_DESTROY || msg == WM_QUIT || msg == WM_ACTIVATEAPP || msg == WM_KILLFOCUS) {
        char title[64] = "";
        GetWindowTextA(w, title, sizeof title);
        pc64_log("win: msg %04x on window %p of class \"%s\" (\"%s\") wParam %llx lParam %llx", msg, (void *)w, cls, title,
                 (unsigned long long)wp, (unsigned long long)lp);
    }
    return CallWindowProcA(orig, w, msg, wp, lp);
}
static ATOM(WINAPI *r_RegisterClassExA)(const WNDCLASSEXA *);
static ATOM WINAPI RegisterClassExA_(const WNDCLASSEXA *wc) {
    if (wc && wc->lpfnWndProc && wc->lpszClassName && g_ncls < (int)(sizeof g_classes / sizeof g_classes[0])) {
        WNDCLASSEXA copy = *wc;
        snprintf(g_classes[g_ncls].cls, sizeof g_classes[0].cls, "%s", wc->lpszClassName);
        g_classes[g_ncls].orig = wc->lpfnWndProc;
        g_ncls++;
        copy.lpfnWndProc = wndproc_;
        pc64_log("win: class \"%s\" registered; its window proc wrapped for the message log", wc->lpszClassName);
        return r_RegisterClassExA(&copy);
    }
    return r_RegisterClassExA(wc);
}
static ATOM(WINAPI *r_RegisterClassA)(const WNDCLASSA *);
static ATOM WINAPI RegisterClassA_(const WNDCLASSA *wc) {
    if (wc && wc->lpfnWndProc && wc->lpszClassName && g_ncls < (int)(sizeof g_classes / sizeof g_classes[0])) {
        WNDCLASSA copy = *wc;
        snprintf(g_classes[g_ncls].cls, sizeof g_classes[0].cls, "%s", wc->lpszClassName);
        g_classes[g_ncls].orig = wc->lpfnWndProc;
        g_ncls++;
        copy.lpfnWndProc = wndproc_;
        return r_RegisterClassA(&copy);
    }
    return r_RegisterClassA(wc);
}

// --- HK_PC64_THREAD_LOG: the threads started and ended
typedef DWORD(WINAPI *thread_fn)(void *);
struct tramp { thread_fn fn; void *arg; };
static DWORD WINAPI thread_tramp_(void *p) {
    struct tramp *t = p;
    const DWORD id = GetCurrentThreadId();
    pc64_log("thread: started, id %lu, routine:", (unsigned long)id);
    where("  ", t->fn);
    const DWORD r = t->fn(t->arg);
    pc64_log("thread: ended, id %lu, exit code %lu", (unsigned long)id, (unsigned long)r);
    free(t);
    return r;
}
static HANDLE(WINAPI *r_CreateThread)(LPSECURITY_ATTRIBUTES, SIZE_T, thread_fn, void *, DWORD, LPDWORD);
static HANDLE WINAPI CreateThread_(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, thread_fn fn, void *arg, DWORD flags, LPDWORD id) {
    if (fn) {
        struct tramp *t = malloc(sizeof *t);
        t->fn = fn, t->arg = arg;
        return r_CreateThread(sa, stack, thread_tramp_, t, flags, id);
    }
    return r_CreateThread(sa, stack, fn, arg, flags, id);
}

// --- HK_PC64_DISP_LOG: the monitors and display devices as the game enumerates them
static BOOL(WINAPI *r_EnumDisplayDevicesA)(LPCSTR, DWORD, DISPLAY_DEVICEA *, DWORD);
static BOOL WINAPI EnumDisplayDevicesA_(LPCSTR dev, DWORD i, DISPLAY_DEVICEA *dd, DWORD flags) {
    const BOOL r = r_EnumDisplayDevicesA(dev, i, dd, flags);
    if (r) pc64_log("disp: display device %lu \"%s\" \"%s\" flags %lx", (unsigned long)i, dd->DeviceName, dd->DeviceString,
                    (unsigned long)dd->StateFlags);
    else pc64_log("disp: display device %lu of \"%s\": none", (unsigned long)i, dev ? dev : "(all)");
    return r;
}
static MONITORENUMPROC g_mon_cb;
static BOOL CALLBACK mon_cb_(HMONITOR m, HDC dc, LPRECT r, LPARAM lp) {
    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (GetMonitorInfoA(m, &mi))
        pc64_log("disp: monitor %ld,%ld %ldx%ld%s", mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top, (mi.dwFlags & MONITORINFOF_PRIMARY) ? " (primary)" : "");
    return g_mon_cb ? g_mon_cb(m, dc, r, lp) : TRUE;
}
static BOOL(WINAPI *r_EnumDisplayMonitors)(HDC, LPCRECT, MONITORENUMPROC, LPARAM);
static BOOL WINAPI EnumDisplayMonitors_(HDC dc, LPCRECT clip, MONITORENUMPROC cb, LPARAM lp) {
    if (cb) {
        g_mon_cb = cb;
        const BOOL r = r_EnumDisplayMonitors(dc, clip, mon_cb_, lp);
        g_mon_cb = NULL;
        return r;
    }
    return r_EnumDisplayMonitors(dc, clip, cb, lp);
}
static LONG(WINAPI *r_EnumDisplaySettingsA)(LPCSTR, DWORD, DEVMODEA *);
static LONG WINAPI EnumDisplaySettingsA_(LPCSTR dev, DWORD mode, DEVMODEA *dm) {
    const LONG r = r_EnumDisplaySettingsA(dev, mode, dm);
    if (r && g_disp)
        pc64_log("disp: mode %lu of \"%s\": %ux%u at %u Hz, %u bpp", (unsigned long)mode, dev ? dev : "(primary)",
                 (unsigned)dm->dmPelsWidth, (unsigned)dm->dmPelsHeight, (unsigned)dm->dmDisplayFrequency, (unsigned)dm->dmBitsPerPel);
    return r;
}

// --- HK_PC64_NAME_LOG: the string compare's calls, by call site, with a sample of what they compare
typedef int (*cmp_t)(const char *, const char *);
static cmp_t r_cmp;
#define NL_SITES 256
#define NL_PAIRS 512
static struct { const void *at; unsigned long long n; } g_nl_site[NL_SITES];
static struct { const void *at; char a[48], b[48]; unsigned n; unsigned h; } g_nl_pair[NL_PAIRS];
static unsigned long long g_nl_calls, g_nl_from;
static ULONGLONG g_nl_t0;
static unsigned nl_hash(const char *s, unsigned h) {
    for (int i = 0; s && s[i] && i < 47; i++) h = h * 31 + (unsigned char)s[i];
    return h;
}
static void nl_report(ULONGLONG now) {
    const double sec = (now - g_nl_t0) / 1000.0;
    pc64_log("names: %.0f compares a second", (g_nl_calls - g_nl_from) / sec);
    for (int k = 0; k < 10; k++) {   // the busiest sites, taken out one by one
        int best = -1;
        for (int i = 0; i < NL_SITES; i++)
            if (g_nl_site[i].n && (best < 0 || g_nl_site[i].n > g_nl_site[best].n)) best = i;
        if (best < 0) break;
        char lead[64];
        snprintf(lead, sizeof lead, "names:   %.0f/s at ", g_nl_site[best].n / sec);
        where(lead, g_nl_site[best].at);
        g_nl_site[best].n = 0;
    }
    for (int k = 0; k < 16; k++) {   // ... and the strings most often compared (1 call in 64 kept)
        int best = -1;
        for (int i = 0; i < NL_PAIRS; i++)
            if (g_nl_pair[i].n && (best < 0 || g_nl_pair[i].n > g_nl_pair[best].n)) best = i;
        if (best < 0) break;
        char lead[200];
        snprintf(lead, sizeof lead, "names:   ~%.0f/s \"%s\" vs \"%s\" at ", 64.0 * g_nl_pair[best].n / sec, g_nl_pair[best].a,
                 g_nl_pair[best].b);
        where(lead, g_nl_pair[best].at);
        g_nl_pair[best].n = 0;
    }
    memset(g_nl_site, 0, sizeof g_nl_site), memset(g_nl_pair, 0, sizeof g_nl_pair);
    g_nl_from = g_nl_calls, g_nl_t0 = now;
}
static int cmp_(const char *a, const char *b) {
    const void *at = __builtin_return_address(0);
    const unsigned long long n = ++g_nl_calls;
    unsigned i = (unsigned)((uintptr_t)at >> 1) % NL_SITES;
    for (unsigned k = 0; k < NL_SITES; k++, i = (i + 1) % NL_SITES)
        if (!g_nl_site[i].at || g_nl_site[i].at == at) {
            g_nl_site[i].at = at, g_nl_site[i].n++;
            break;
        }
    if ((n & 63) == 0 && a && b) {
        const unsigned h = nl_hash(b, nl_hash(a, (unsigned)(uintptr_t)at));
        unsigned j = h % NL_PAIRS;
        for (unsigned k = 0; k < 16; k++, j = (j + 1) % NL_PAIRS) {
            if (!g_nl_pair[j].n) {
                g_nl_pair[j].at = at, g_nl_pair[j].h = h, g_nl_pair[j].n = 1;
                snprintf(g_nl_pair[j].a, sizeof g_nl_pair[j].a, "%s", a);
                snprintf(g_nl_pair[j].b, sizeof g_nl_pair[j].b, "%s", b);
                break;
            }
            if (g_nl_pair[j].h == h) {
                g_nl_pair[j].n++;
                break;
            }
        }
    }
    if ((n & 0xffff) == 0) {
        const ULONGLONG now = GetTickCount64();
        if (!g_nl_t0) g_nl_t0 = now;
        else if (now - g_nl_t0 >= 5000) nl_report(now);
    }
    return r_cmp(a, b);
}

// --- HK_PC64_PROFILE=FILE:HZ:LO:HI — the main thread sampled HZ times a second of wall time while
// the main screen's picture count is LO..HI: each sample is the thread stopped, its call chain
// walked by the modules' own unwind tables (no locks taken while it is stopped: the tables are
// found once, before sampling), and written as "f<picture> <address> <caller> <caller's caller>..."
// (hexadecimal, absolute), then the loaded modules as "m <base> <size> <path>". A wall-time
// profile: a sample in a wait shows the wait and who waits.
#include <tlhelp32.h>
#define PF_MODS 160
#define PF_DEPTH 24
static struct { uintptr_t base, end; const RUNTIME_FUNCTION *fn; DWORD n; } g_pf_mod[PF_MODS];
static int g_pf_nmod;
static HANDLE g_pf_main;
static char g_pf_path[MAX_PATH];
static unsigned g_pf_hz = 500, g_pf_lo, g_pf_hi = 0xffffffffu;

static void pf_modules(FILE *out) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    MODULEENTRY32 me;
    me.dwSize = sizeof me;
    g_pf_nmod = 0;
    for (BOOL ok = s != INVALID_HANDLE_VALUE && Module32First(s, &me); ok; ok = Module32Next(s, &me)) {
        const uint8_t *b = me.modBaseAddr;
        if (out) fprintf(out, "m %llx %lx %s\n", (unsigned long long)(uintptr_t)b, (unsigned long)me.modBaseSize, me.szExePath);
        const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew);
        const IMAGE_DATA_DIRECTORY *d = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
        if (g_pf_nmod < PF_MODS && d->VirtualAddress && d->Size) {
            g_pf_mod[g_pf_nmod].base = (uintptr_t)b;
            g_pf_mod[g_pf_nmod].end = (uintptr_t)b + me.modBaseSize;
            g_pf_mod[g_pf_nmod].fn = (const RUNTIME_FUNCTION *)(b + d->VirtualAddress);
            g_pf_mod[g_pf_nmod].n = d->Size / sizeof(RUNTIME_FUNCTION);
            g_pf_nmod++;
        }
    }
    if (s != INVALID_HANDLE_VALUE) CloseHandle(s);
}
static const RUNTIME_FUNCTION *pf_lookup(uintptr_t pc, uintptr_t *base) {
    for (int i = 0; i < g_pf_nmod; i++) {
        if (pc < g_pf_mod[i].base || pc >= g_pf_mod[i].end) continue;
        const DWORD rva = (DWORD)(pc - g_pf_mod[i].base);
        DWORD lo = 0, hi = g_pf_mod[i].n;
        *base = g_pf_mod[i].base;
        while (lo < hi) {
            const DWORD mid = (lo + hi) / 2;
            const RUNTIME_FUNCTION *f = &g_pf_mod[i].fn[mid];
            if (rva < f->BeginAddress) hi = mid;
            else if (rva >= f->EndAddress) lo = mid + 1;
            else return f;
        }
        return NULL;
    }
    *base = 0;
    return NULL;
}
static int pf_in_module(uintptr_t pc) {
    for (int i = 0; i < g_pf_nmod; i++)
        if (pc >= g_pf_mod[i].base && pc < g_pf_mod[i].end) return 1;
    return 0;
}
static DWORD WINAPI pf_thread(void *arg) {
    (void)arg;
    while (pc64_frames < g_pf_lo) Sleep(50);
    FILE *out = fopen(g_pf_path, "w");
    if (!out) { pc64_log("inspect: HK_PC64_PROFILE: can't write %s", g_pf_path); return 0; }
    pf_modules(out);
    pc64_log("inspect: HK_PC64_PROFILE: sampling from picture %u (%d modules with unwind tables)", pc64_frames, g_pf_nmod);
    unsigned long long n = 0;
    const DWORD gap = g_pf_hz >= 1000 ? 1 : 1000 / g_pf_hz;   // (Wine's Sleep keeps to the millisecond)
    while (pc64_frames < g_pf_hi) {
        Sleep(gap);
        uintptr_t chain[PF_DEPTH];
        int depth = 0;
        const unsigned f = pc64_frames;
        if (SuspendThread(g_pf_main) == (DWORD)-1) break;
        CONTEXT c;
        memset(&c, 0, sizeof c);
        c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        if (GetThreadContext(g_pf_main, &c)) {
            for (; depth < PF_DEPTH && c.Rip; depth++) {
                chain[depth] = (uintptr_t)c.Rip;
                uintptr_t base;
                const RUNTIME_FUNCTION *fe = pf_lookup((uintptr_t)c.Rip, &base);
                if (fe) {
                    void *hd;
                    ULONG64 est;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, (PRUNTIME_FUNCTION)fe, &c, &hd, &est, NULL);
                } else if (depth == 0 || pf_in_module((uintptr_t)c.Rip)) {   // a leaf without a table entry
                    c.Rip = *(const ULONG64 *)c.Rsp;
                    c.Rsp += 8;
                } else
                    break;   // outside every module: the walk can't go on
                if (c.Rsp & 7) break;
            }
        }
        ResumeThread(g_pf_main);
        fprintf(out, "f%u", f);
        for (int i = 0; i < depth; i++) fprintf(out, " %llx", (unsigned long long)chain[i]);
        fputc('\n', out);
        n++;
    }
    pf_modules(out);
    fclose(out);
    pc64_log("inspect: HK_PC64_PROFILE: %llu samples to picture %u", n, pc64_frames);
    return 0;
}
static void pf_install(void) {
    const char *s = getenv("HK_PC64_PROFILE");
    if (!s || strlen(s) < 3) return;
    const char *c1 = strchr(s + 2, ':');   // (a drive letter's colon is not a separator)
    snprintf(g_pf_path, sizeof g_pf_path, "%.*s", c1 ? (int)(c1 - s) : (int)strlen(s), s);
    if (c1) {
        g_pf_hz = (unsigned)atoi(c1 + 1);
        const char *c2 = strchr(c1 + 1, ':');
        if (c2) {
            g_pf_lo = (unsigned)atol(c2 + 1);
            const char *c3 = strchr(c2 + 1, ':');
            if (c3) g_pf_hi = (unsigned)atol(c3 + 1);
        }
    }
    if (!g_pf_hz) g_pf_hz = 500;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_pf_main,
                    THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
    CloseHandle(CreateThread(NULL, 0, pf_thread, NULL, 0, NULL));
    pc64_log("inspect: HK_PC64_PROFILE on: %s, %u a second, pictures %u..%u", g_pf_path, g_pf_hz, g_pf_lo, g_pf_hi);
}

// --- The game's hold-ups: off by default (HK_PC64_HOLDUP_MS=N: on, the shortest one logged in ms, 20
// at least; HK_LOG_ALL_SLOW=1: on from 80 ms unless HK_PC64_HOLDUP_MS says otherwise, =0 keeps it
// off). Where the game's main thread was while it made no picture. A thread of the loader's looks at
// the main screen's picture count every 4 ms and does nothing else while pictures come; once
// none has come for 16 ms it stops the main thread for the moment of a stack walk, every 4 ms (as the
// profile above: the modules' own unwind tables, each module checked as still mapped and the stack as
// the thread's own before it is read; nothing allocated, logged or locked while the thread is stopped).
// When the next picture comes, a hold-up of N ms or more gets its lines in pc.log: how long, at which
// second of hiraku-pc's run (HK_PC_RUN_MS: its clock when it started the loader) and picture, the
// game's scene, what the samples were (running the game's code, in a wait or a sleep, in a file call,
// in another system call; Direct3D's or HIRAKU's own code on the stack), the three commonest places
// (the stopped function, then three callers; system DLLs by their exports' names) and the game DLL's
// commonest call sites. At most HU_LINES lines a run; each line says how long the main thread was
// stopped for its samples, and the exit line the sampler's whole cost.
#include <psapi.h>
#define HU_MODS 256
#define HU_DEPTH 16
#define HU_SAMPLES 1024
#define HU_KEYS 64
#define HU_LINES 400
struct hu_mod { uintptr_t base, end; const RUNTIME_FUNCTION *fn; DWORD nfn; char name[40]; int kind; };
enum { HU_OTHER, HU_SYSTEM, HU_D3D, HU_HIRAKU, HU_GAME };
static struct hu_mod g_hu_mod[HU_MODS];
static int g_hu_nmod;
static HANDLE g_hu_main;
static HMODULE g_hu_game;   // the game's DLL
static uintptr_t g_hu_stack_lo, g_hu_stack_hi;
static unsigned g_hu_min_ms;   // (0: not watched, the default)
static unsigned g_hu_every_ms = 4;   // a sample every (Windows 4 ms; under Wine, where a stop costs a millisecond or more, 20,
                                     // from 40 ms on rather than 16)
static int64_t g_hu_fhz, g_hu_t0;   // QPC frequency; the loader's start (QPC)
static long long g_hu_run_ms = -1;  // hiraku-pc's clock when it started the loader (HK_PC_RUN_MS)
// one hold-up's samples
static uintptr_t g_hu_chain[HU_SAMPLES][HU_DEPTH];
static uint8_t g_hu_depth[HU_SAMPLES];
static unsigned g_hu_n, g_hu_seen;   // samples kept, taken
// the run's totals
static unsigned long long g_hu_samples, g_hu_stop_ticks, g_hu_stop_worst, g_hu_holdups, g_hu_logged, g_hu_unlogged;
static unsigned g_hu_lines, g_hu_max_lines = HU_LINES;   // (HK_LOG_ALL_SLOW=1, hiraku-pc's switch for a long session: 20,000)
static unsigned long long g_hu_part[4];   // the samples' parts: stopping, the context, the walk, starting again

// HIRAKU's own functions a sample may be in, named (pc64_holdup_part: the hooks' files register theirs)
static struct { const void *fn; const char *name; uintptr_t begin; } g_hu_parts[32];
static int g_hu_nparts;
void pc64_holdup_part(const void *fn, const char *name) {
    if (fn && g_hu_nparts < 31) g_hu_parts[g_hu_nparts].fn = fn, g_hu_parts[g_hu_nparts++].name = name;
}
static int hu_kind(const char *name) {
    static const char *const sys[] = {"ntdll.dll", "kernel32.dll", "kernelbase.dll", "win32u.dll", "user32.dll", "gdi32.dll", "ucrtbase.dll",
                                      "msvcrt.dll", "msvcp140.dll", "vcruntime140.dll", "msvcr100.dll", "ws2_32.dll", "advapi32.dll", "combase.dll",
                                      "ole32.dll", "rpcrt4.dll", "sechost.dll", "msvcp_win.dll", "winmm.dll", "mf.dll", "mfplat.dll",
                                      "mfreadwrite.dll", "mfcore.dll", "msmpeg2adec.dll", "msauddecmft.dll", "winegstreamer.dll", "dsound.dll",
                                      "mmdevapi.dll", "audioses.dll"};
    static const char *const d3d[] = {"d3d9.dll", "d3d9on12.dll", "d3d11.dll", "dxgi.dll", "d3dx9_43.dll", "nvd3dum.dll", "nvd3dumx.dll",
                                      "nvwgf2umx.dll", "aticfx64.dll", "atiumd64.dll", "atidxx64.dll", "igdumdim64.dll", "igd9dxva64.dll",
                                      "wined3d.dll", "winevulkan.dll", "vulkan-1.dll", "nvoglv64.dll"};
    for (size_t i = 0; i < sizeof d3d / sizeof *d3d; i++)
        if (!_stricmp(name, d3d[i])) return HU_D3D;
    for (size_t i = 0; i < sizeof sys / sizeof *sys; i++)
        if (!_stricmp(name, sys[i])) return HU_SYSTEM;
    if (!_stricmp(name, "hiraku-pc64.exe")) return HU_HIRAKU;
    if (!_strnicmp(name, "api-ms-win", 10)) return HU_SYSTEM;
    return HU_OTHER;
}
// the process's modules (enumerated from the process's own lists: no loader lock), each with its
// unwind table; never while the main thread is stopped
static void hu_modules(void) {
    HMODULE ms[HU_MODS];
    DWORD need = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), ms, sizeof ms, &need)) return;
    int k = 0;
    for (DWORD i = 0; i < need / sizeof(HMODULE) && k < HU_MODS; i++) {
        MODULEINFO mi;
        if (!K32GetModuleInformation(GetCurrentProcess(), ms[i], &mi, sizeof mi)) continue;
        const BYTE *b = mi.lpBaseOfDll;
        struct hu_mod *m = &g_hu_mod[k];
        m->base = (uintptr_t)b, m->end = (uintptr_t)b + mi.SizeOfImage, m->fn = NULL, m->nfn = 0;
        if (!K32GetModuleBaseNameA(GetCurrentProcess(), ms[i], m->name, sizeof m->name)) snprintf(m->name, sizeof m->name, "?");
        m->kind = ms[i] == g_hu_game ? HU_GAME : hu_kind(m->name);
        if (pc64_readable(b, 0x400)) {
            const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew);
            const IMAGE_DATA_DIRECTORY *d = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
            if (d->VirtualAddress && d->Size) m->fn = (const RUNTIME_FUNCTION *)(b + d->VirtualAddress), m->nfn = d->Size / sizeof(RUNTIME_FUNCTION);
        }
        k++;
    }
    g_hu_nmod = k;
}
static struct hu_mod *hu_mod_of(uintptr_t pc) {
    for (int i = 0; i < g_hu_nmod; i++)
        if (pc >= g_hu_mod[i].base && pc < g_hu_mod[i].end) return &g_hu_mod[i];
    return NULL;
}
static const RUNTIME_FUNCTION *hu_fn(const struct hu_mod *m, uintptr_t pc) {
    const DWORD rva = (DWORD)(pc - m->base);
    DWORD lo = 0, hi = m->nfn;
    while (lo < hi) {
        const DWORD mid = (lo + hi) / 2;
        const RUNTIME_FUNCTION *f = &m->fn[mid];
        if (rva < f->BeginAddress) hi = mid;
        else if (rva >= f->EndAddress) lo = mid + 1;
        else return f;
    }
    return NULL;
}
// still the image it was when listed (a module unloaded since must not be read)
static int hu_mapped(const struct hu_mod *m) {
    MEMORY_BASIC_INFORMATION mb;
    return VirtualQuery((const void *)m->base, &mb, sizeof mb) && mb.State == MEM_COMMIT && mb.Type == MEM_IMAGE &&
           (uintptr_t)mb.AllocationBase == m->base;
}
// (g_hu_sp0: the stopped thread's own stack pointer in this sample. Nothing of a walk is below it, and
// below it the stack may be its guard page or not there yet: never read)
static uintptr_t g_hu_sp0;
static int hu_on_stack(uintptr_t sp) { return sp >= g_hu_stack_lo && sp >= g_hu_sp0 && sp + 8 <= g_hu_stack_hi && !(sp & 7); }
// The x64 unwind of one frame, by the function's unwind codes, every read checked first: the stack's
// within the main thread's stack, the code's and the tables' within the module's image (Windows' and
// Wine's RtlVirtualUnwind read where a register points; a wrong register in a stopped thread faulted
// under Wine, which would end the game: 2026-12-05). r: the 16 integer registers in the x64 order
// (CONTEXT's Rax..R15), rip. 0: the walk can't go on.
static int hu_stk(uint64_t a) { return a >= g_hu_stack_lo && a >= g_hu_sp0 && a + 8 <= g_hu_stack_hi; }
static int hu_img(const struct hu_mod *m, uint64_t a, size_t n) { return a >= m->base && a + n <= m->end; }
static int hu_unwind(const struct hu_mod *m, const RUNTIME_FUNCTION *fe, uint64_t r[16], uint64_t *rip) {
    // an epilogue being run (add rsp,N; pops; ret): its rest done here
    const BYTE *p = (const BYTE *)*rip;
    uint64_t sp = r[4];
    int pops = 0, epi = 0;
    if (hu_img(m, *rip, 16)) {
        int i = 0;
        if (p[0] == 0x48 && p[1] == 0x83 && p[2] == 0xc4) sp += p[3], i = 4;
        else if (p[0] == 0x48 && p[1] == 0x81 && p[2] == 0xc4) sp += *(const uint32_t *)(p + 3), i = 7;
        uint64_t rr[16];
        memcpy(rr, r, sizeof rr);
        for (; i < 15; pops++) {
            if (p[i] >= 0x58 && p[i] <= 0x5f) {
                if (!hu_stk(sp)) return 0;
                rr[p[i] - 0x58] = *(const uint64_t *)sp, sp += 8, i++;
            } else if (p[i] == 0x41 && p[i + 1] >= 0x58 && p[i + 1] <= 0x5f) {
                if (!hu_stk(sp)) return 0;
                rr[8 + p[i + 1] - 0x58] = *(const uint64_t *)sp, sp += 8, i += 2;
            } else {
                epi = p[i] == 0xc3 || (p[i] == 0xf3 && p[i + 1] == 0xc3);
                break;
            }
        }
        if (epi) {
            if (!hu_stk(sp)) return 0;
            memcpy(r, rr, sizeof rr);
            *rip = *(const uint64_t *)sp, r[4] = sp + 8;
            return 1;
        }
    }
    (void)pops;
    const uint64_t off = *rip - (m->base + fe->BeginAddress);
    int primary = 1;
    for (int chain = 0; chain < 8; chain++) {
        const uint64_t ui = m->base + fe->UnwindData;
        if (!hu_img(m, ui, 4)) return 0;
        const BYTE *u = (const BYTE *)ui;
        const unsigned flags = u[0] >> 3, prolog = u[1], count = u[2], freg = u[3] & 15, foff = u[3] >> 4;
        if (!hu_img(m, ui + 4, 2u * ((count + 1) & ~1u) + sizeof(RUNTIME_FUNCTION))) return 0;
        const uint16_t *code = (const uint16_t *)(u + 4);
        for (unsigned k = 0; k < count;) {
            const unsigned at = code[k] & 0xff, op = (code[k] >> 8) & 15, info = code[k] >> 12;
            const int done = !primary || off >= prolog || off >= at;   // (an op of the prologue not yet run: skipped)
            unsigned slots = 1;
            switch (op) {
            case 0:   // push a register
                if (done) { if (!hu_stk(r[4])) return 0; r[info] = *(const uint64_t *)r[4], r[4] += 8; }
                break;
            case 1:   // a large allocation
                slots = info ? 3 : 2;
                if (k + slots > count) return 0;
                if (done) r[4] += info ? *(const uint32_t *)&code[k + 1] : (uint64_t)code[k + 1] * 8;
                break;
            case 2:   // a small allocation
                if (done) r[4] += info * 8 + 8;
                break;
            case 3:   // the frame register set
                if (done) r[4] = r[freg] - foff * 16;
                break;
            case 4:   // a register saved in the frame
                slots = 2;
                if (k + slots > count) return 0;
                if (done) { const uint64_t a = r[4] + (uint64_t)code[k + 1] * 8; if (!hu_stk(a)) return 0; r[info] = *(const uint64_t *)a; }
                break;
            case 5:   // ... farther
                slots = 3;
                if (k + slots > count) return 0;
                if (done) { const uint64_t a = r[4] + *(const uint32_t *)&code[k + 1]; if (!hu_stk(a)) return 0; r[info] = *(const uint64_t *)a; }
                break;
            case 6: slots = 2; break;   // (version 2's epilogue codes)
            case 7: slots = 3; break;
            case 8: slots = 2; break;   // an XMM register saved
            case 9: slots = 3; break;
            case 10: {   // a machine frame (an interrupt's): its rip and rsp
                const uint64_t a = r[4] + (info ? 8 : 0);
                if (!hu_stk(a) || !hu_stk(a + 24)) return 0;
                *rip = *(const uint64_t *)a, r[4] = *(const uint64_t *)(a + 24);
                return 1;
            }
            default: return 0;
            }
            k += slots;
        }
        if (!(flags & UNW_FLAG_CHAININFO)) break;
        fe = (const RUNTIME_FUNCTION *)(code + ((count + 1) & ~1u));
        primary = 0;
    }
    if (!hu_stk(r[4])) return 0;
    *rip = *(const uint64_t *)r[4], r[4] += 8;
    return 1;
}
// one sample: the main thread stopped, its chain walked, started again. Returns the depth
static int hu_sample(uintptr_t *chain) {
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    if (SuspendThread(g_hu_main) == (DWORD)-1) return 0;
    LARGE_INTEGER s1, s2, s3;
    QueryPerformanceCounter(&s1);
    int depth = 0;
    CONTEXT c;
    memset(&c, 0, sizeof c);
    c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    const BOOL got = GetThreadContext(g_hu_main, &c);
    QueryPerformanceCounter(&s2);
    if (got) {
        g_hu_sp0 = (uintptr_t)c.Rsp;
        unsigned checked = 0;   // modules found mapped in this sample (by index, the first 32)
        for (; depth < HU_DEPTH && c.Rip; depth++) {
            chain[depth] = (uintptr_t)c.Rip;
            struct hu_mod *m = hu_mod_of((uintptr_t)c.Rip);
            const int mi = m ? (int)(m - g_hu_mod) : -1;
            if (m && m->kind == HU_OTHER && !(mi < 32 && (checked >> mi & 1))) {   // (the system's, the game's, ours: never unloaded)
                if (!hu_mapped(m)) { depth++; break; }
                if (mi < 32) checked |= 1u << mi;
            }
            const RUNTIME_FUNCTION *fe = m && m->fn ? hu_fn(m, (uintptr_t)c.Rip) : NULL;
            if (!hu_on_stack((uintptr_t)c.Rsp)) { depth++; break; }
            if (fe) {
                uint64_t rip = c.Rip;
                if (!hu_unwind(m, fe, (uint64_t *)&c.Rax, &rip)) { depth++; break; }
                c.Rip = rip;
            } else if (depth == 0 || m) {   // a leaf without a table entry: its return address on top
                c.Rip = *(const ULONG64 *)c.Rsp;
                c.Rsp += 8;
            } else {
                depth++;
                break;   // outside every module: the walk can't go on
            }
        }
    }
    QueryPerformanceCounter(&s3);
    ResumeThread(g_hu_main);
    QueryPerformanceCounter(&b);
    g_hu_part[0] += (unsigned long long)(s1.QuadPart - a.QuadPart), g_hu_part[1] += (unsigned long long)(s2.QuadPart - s1.QuadPart);
    g_hu_part[2] += (unsigned long long)(s3.QuadPart - s2.QuadPart), g_hu_part[3] += (unsigned long long)(b.QuadPart - s3.QuadPart);
    const unsigned long long t = (unsigned long long)(b.QuadPart - a.QuadPart);
    g_hu_stop_ticks += t;
    if (t > g_hu_stop_worst) g_hu_stop_worst = t;
    g_hu_samples++;
    return depth;
}
// an address as module+offset, or a system DLL's export+offset (its nearest export below)
static void hu_name(uintptr_t pc, char *out, size_t size) {
    const struct hu_mod *m = hu_mod_of(pc);
    if (!m) { snprintf(out, size, "%llx", (unsigned long long)pc); return; }
    if (m->kind == HU_SYSTEM || m->kind == HU_D3D) {
        const BYTE *b = (const BYTE *)m->base;
        const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew);
        const IMAGE_DATA_DIRECTORY *d = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (d->VirtualAddress && d->Size) {
            const IMAGE_EXPORT_DIRECTORY *e = (const IMAGE_EXPORT_DIRECTORY *)(b + d->VirtualAddress);
            const DWORD *fns = (const DWORD *)(b + e->AddressOfFunctions), *names = (const DWORD *)(b + e->AddressOfNames);
            const WORD *ords = (const WORD *)(b + e->AddressOfNameOrdinals);
            const DWORD rva = (DWORD)(pc - m->base);
            DWORD best = 0;
            const char *bn = NULL;
            for (DWORD i = 0; i < e->NumberOfNames; i++) {
                const DWORD f = fns[ords[i]];
                if (f <= rva && f >= best && !(f >= d->VirtualAddress && f < d->VirtualAddress + d->Size)) best = f, bn = (const char *)(b + names[i]);
            }
            if (bn && rva - best < 0x400) {   // (farther: a function the table doesn't name)
                snprintf(out, size, "%.*s!%s+%lx", (int)(strlen(m->name) > 4 ? strlen(m->name) - 4 : strlen(m->name)), m->name, bn,
                         (unsigned long)(rva - best));
                return;
            }
        }
    }
    snprintf(out, size, "%s+%llx", m->name, (unsigned long long)(pc - m->base));
}
// a sample's class: 0 running, 1 waiting, 2 file call, 3 other system call; and what is on the stack
static int hu_class(const uintptr_t *ch, int depth, int *d3d, int *hiraku) {
    *d3d = *hiraku = 0;
    for (int i = 0; i < depth; i++) {   // (up to the game's own frame: HIRAKU's start is at every stack's foot)
        const struct hu_mod *m = hu_mod_of(ch[i]);
        if (m && m->kind == HU_GAME) break;
        if (m && m->kind == HU_D3D) *d3d = 1;
        if (m && m->kind == HU_HIRAKU) *hiraku = 1;
    }
    if (!depth) return 0;
    char n[96];
    hu_name(ch[0], n, sizeof n);
    const char *f = strchr(n, '!');
    if (!f || (strncmp(n, "ntdll", 5) && strncmp(n, "win32u", 6))) return 0;
    f++;
    if (!strncmp(f, "Zw", 2)) f += 2;
    else if (!strncmp(f, "Nt", 2)) f += 2;
    else return 0;
    static const char *const waits[] = {"WaitFor", "DelayExecution", "RemoveIoCompletion", "UserMsgWaitFor", "SignalAndWait", "YieldExecution",
                                        "WaitForAlertByThreadId", "AlertThreadByThreadId", "UserWaitMessage", "GdiDdDDIWaitFor"};
    static const char *const files[] = {"CreateFile", "OpenFile", "ReadFile", "WriteFile", "QueryAttributesFile", "QueryFullAttributesFile",
                                        "QueryInformationFile", "QueryDirectoryFile", "QueryVolumeInformationFile", "SetInformationFile",
                                        "FsControlFile", "DeviceIoControlFile", "FlushBuffersFile", "Close", "CreateSection", "MapViewOfSection",
                                        "UnmapViewOfSection", "ReadFileScatter", "LockFile", "UnlockFile"};
    for (size_t i = 0; i < sizeof waits / sizeof *waits; i++)
        if (!strncmp(f, waits[i], strlen(waits[i]))) return 1;
    for (size_t i = 0; i < sizeof files / sizeof *files; i++)
        if (!strncmp(f, files[i], strlen(files[i])) && (f[strlen(files[i])] == '+' || f[strlen(files[i])] == 'E')) return 2;
    return 3;
}
static double hu_ms(int64_t ticks) { return g_hu_fhz ? ticks * 1000.0 / g_hu_fhz : 0; }
static void hu_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void hu_line(const char *fmt, ...) {
    char s[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(s, sizeof s, fmt, a);
    va_end(a);
    pc64_log("%s", s);
    g_hu_lines++;
}
// The second of hiraku-pc's run a hold-up began at: from the process's start and HK_PC_RUN_MS (within
// the process's start-up, ~1 s under Wine), or exactly from the last go hiraku-pc gave before it
// (the link's go_host_us, its clock's microseconds, against HK_PC_RUN_US, the run's start on that
// clock: both 32 bits, the wraps of 71 minutes told apart by the first)
static long long g_hu_run_us = -1;
static double hu_run_second(int64_t from, uint32_t go_host) {
    const double coarse = hu_ms(from - g_hu_t0) / 1000.0 + (g_hu_run_ms >= 0 ? g_hu_run_ms / 1000.0 : 0);
    if (g_hu_run_us < 0 || !go_host || g_hu_run_ms < 0) return coarse;
    const double wrap = 4294967296.0 / 1e6, fine = (uint32_t)(go_host - (uint32_t)g_hu_run_us) / 1e6;
    const double k = (double)(long long)((coarse - fine) / wrap + 0.5);
    return fine + k * wrap;
}
// ... for link.c's late waits' lines: the second of a go given at go_host (with the hold-ups' watch off,
// the default: from HK_PC_RUN_US alone, its wraps not told apart; -1: not known)
double pc64_run_second(uint32_t go_host) {
    LARGE_INTEGER q;
    if (g_hu_fhz && QueryPerformanceCounter(&q)) return hu_run_second(q.QuadPart, go_host);
    static long long run_us = -2;
    if (run_us == -2) {
        const char *ru = getenv("HK_PC_RUN_US");
        run_us = ru && *ru ? atoll(ru) : -1;
    }
    return run_us >= 0 && go_host ? (uint32_t)(go_host - (uint32_t)run_us) / 1e6 : -1;
}
// a hold-up of `ticks` ended at picture `pic` (started at `from`, the last go then at go_host): its lines
static void hu_report(int64_t from, int64_t ticks, unsigned pic, double stopped_ms, uint32_t go_host) {
    g_hu_logged++;
    const double ms = hu_ms(ticks), at = hu_run_second(from, go_host);
    unsigned cls[4] = {0}, d3d = 0, hk = 0, part_n[32] = {0};
    for (int q = 0; q < g_hu_nparts; q++)   // (the parts' function starts, by the unwind table)
        if (!g_hu_parts[q].begin) {
            const struct hu_mod *g = hu_mod_of((uintptr_t)g_hu_parts[q].fn);
            const RUNTIME_FUNCTION *fe = g && g->fn ? hu_fn(g, (uintptr_t)g_hu_parts[q].fn) : NULL;
            if (fe) g_hu_parts[q].begin = g->base + fe->BeginAddress;
        }
    struct { uintptr_t k[4]; unsigned n; } keys[HU_KEYS];
    struct { uintptr_t at; unsigned n; } sites[HU_KEYS];
    int nk = 0, ns = 0;
    for (unsigned s = 0; s < g_hu_n; s++) {
        const uintptr_t *ch = g_hu_chain[s];
        const int depth = g_hu_depth[s];
        int dd, hh;
        cls[hu_class(ch, depth, &dd, &hh)]++;
        d3d += dd, hk += hh;
        if (hh) {   // which of HIRAKU's parts: the first named one on the stack, above the game's frame
            int part = -1;
            for (int j = 0; j < depth && part < 0; j++) {
                const struct hu_mod *g = hu_mod_of(ch[j]);
                if (g && g->kind == HU_GAME) break;
                if (!g || g->kind != HU_HIRAKU || !g->fn) continue;
                const RUNTIME_FUNCTION *fe = hu_fn(g, ch[j]);
                for (int q = 0; fe && q < g_hu_nparts; q++)
                    if (g_hu_parts[q].begin == g->base + fe->BeginAddress) part = q;
            }
            part_n[part < 0 ? 31 : part]++;
        }
        uintptr_t k[4] = {0};   // the stopped function's start, then three callers
        for (int i = 0; i < 4 && i < depth; i++) k[i] = ch[i];
        const struct hu_mod *m = depth ? hu_mod_of(ch[0]) : NULL;   // (a module that may have gone since: looked at first)
        const RUNTIME_FUNCTION *fe = m && m->fn && (m->kind != HU_OTHER || hu_mapped(m)) ? hu_fn(m, ch[0]) : NULL;
        if (fe) k[0] = m->base + fe->BeginAddress;
        int i = 0;
        while (i < nk && memcmp(keys[i].k, k, sizeof k)) i++;
        if (i < nk) keys[i].n++;
        else if (nk < HU_KEYS) memcpy(keys[nk].k, k, sizeof k), keys[nk++].n = 1;
        for (int j = 0; j < depth; j++) {   // the game DLL's frame nearest the stopped address
            const struct hu_mod *g = hu_mod_of(ch[j]);
            if (!g || g->kind != HU_GAME) continue;
            int q = 0;
            while (q < ns && sites[q].at != ch[j]) q++;
            if (q < ns) sites[q].n++;
            else if (ns < HU_KEYS) sites[ns].at = ch[j], sites[ns++].n = 1;
            break;
        }
    }
    const double n = g_hu_n ? g_hu_n : 1;
    char parts[300] = "";
    size_t pl = 0;
    for (int q = 0; q < 32 && hk; q++) {
        if (!part_n[q]) continue;
        const char *name = q == 31 ? "elsewhere" : g_hu_parts[q].name;
        int dup = 0;   // (parts of one name counted once: their sum)
        for (int r = 0; r < q && q != 31; r++)
            if (part_n[r] && g_hu_parts[r].name == name) dup = 1;
        if (dup) continue;
        unsigned sum = part_n[q];
        for (int r = q + 1; r < 31; r++)
            if (g_hu_parts[r].name == name) sum += part_n[r];
        pl += (size_t)snprintf(parts + pl, sizeof parts - pl, "%s%s %.0f %%", pl ? ", " : " (", name, 100 * sum / n);
        if (pl >= sizeof parts) break;
    }
    if (pl && pl < sizeof parts - 2) strcat(parts, ")");
    char when[48] = "";
    if (g_hu_run_ms < 0) snprintf(when, sizeof when, " of the loader's run");
    if (!g_hu_seen) {   // (the looks ended for this hold-up or the run: its length alone)
        hu_line("hold-up: %.0f ms from %.1f s%s (picture %u, scene %d): not looked at", ms, at, when, pic, pc64_scene);
        return;
    }
    hu_line("hold-up: %.0f ms from %.1f s%s (picture %u, scene %d): %u samples (the main thread stopped %.1f ms for them, %.0f us each): running %.0f %%, "
            "waiting %.0f %%, in file calls %.0f %%, in other system calls %.0f %%; Direct3D on the stack %.0f %%, HIRAKU's code %.0f %%%s",
            ms, at, when, pic, pc64_scene, g_hu_seen, stopped_ms, g_hu_seen ? stopped_ms * 1000.0 / g_hu_seen : 0.0, 100 * cls[0] / n, 100 * cls[1] / n, 100 * cls[2] / n, 100 * cls[3] / n,
            100 * d3d / n, 100 * hk / n, parts);
    for (int r = 0; r < 3; r++) {
        int best = -1;
        for (int i = 0; i < nk; i++)
            if (keys[i].n && (best < 0 || keys[i].n > keys[best].n)) best = i;
        if (best < 0) break;
        char p[4][96];
        for (int i = 0; i < 4; i++) {
            if (keys[best].k[i]) hu_name(keys[best].k[i], p[i], sizeof p[i]);
            else p[i][0] = 0;
        }
        hu_line("hold-up:   %3.0f %% %s%s%s%s%s%s%s", 100 * keys[best].n / n, p[0], p[1][0] ? " < " : "", p[1], p[2][0] ? " < " : "", p[2],
                p[3][0] ? " < " : "", p[3]);
        keys[best].n = 0;
    }
    char line[600] = "";
    size_t len = 0;
    for (int r = 0; r < 4; r++) {
        int best = -1;
        for (int i = 0; i < ns; i++)
            if (sites[i].n && (best < 0 || sites[i].n > sites[best].n)) best = i;
        if (best < 0) break;
        char p[96];
        hu_name(sites[best].at, p, sizeof p);
        len += (size_t)snprintf(line + len, sizeof line - len, "%s%s %.0f %%", r ? ", " : "", p, 100 * sites[best].n / n);
        sites[best].n = 0;
        if (len >= sizeof line) break;
    }
    if (line[0]) hu_line("hold-up:   the game's calls: %s", line);
}
static void hu_exit_line(void) {
    if (!g_hu_main) return;
    pc64_log("hold-ups: %llu of %u ms or more seen, %llu logged%s; the sampler: %llu samples, the main thread stopped %.3f ms in all, %.1f us each, "
             "the longest %.1f us (stopping %.1f, its context %.1f, the walk %.1f, starting again %.1f us each)",
             g_hu_holdups, g_hu_min_ms, g_hu_logged, g_hu_unlogged ? " (the rest past the lines' limit)" : "", g_hu_samples, hu_ms((int64_t)g_hu_stop_ticks),
             g_hu_samples ? hu_ms((int64_t)g_hu_stop_ticks) * 1000.0 / g_hu_samples : 0.0, hu_ms((int64_t)g_hu_stop_worst) * 1000.0,
             g_hu_samples ? hu_ms((int64_t)g_hu_part[0]) * 1000.0 / g_hu_samples : 0.0, g_hu_samples ? hu_ms((int64_t)g_hu_part[1]) * 1000.0 / g_hu_samples : 0.0,
             g_hu_samples ? hu_ms((int64_t)g_hu_part[2]) * 1000.0 / g_hu_samples : 0.0, g_hu_samples ? hu_ms((int64_t)g_hu_part[3]) * 1000.0 / g_hu_samples : 0.0);
}
static DWORD WINAPI hu_thread(void *arg) {
    (void)arg;
    // (time-critical: never preempted while the main thread is stopped; it sleeps all but microseconds)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    hu_modules();
    unsigned seen = pc64_frames;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    int64_t last = q.QuadPart, mods_at = q.QuadPart;
    const int64_t start = g_hu_fhz * (pc64_under_wine() ? 40 : 16) / 1000;   // (under Wine a look costs a millisecond or two: not in a moment's hold-up)
    int in = 0, rest = 0, strikes = 0, off = 0;
    unsigned long long stop0 = 0, worst_strike = 0;
    // A look that stopped the main thread long (Windows: 20 ms, Wine: 250 ms; a test VM starting up
    // gave 0.1-0.5 s at times, where 50 us is the rule) ends that hold-up's looks; the third such
    // look after the first minute of pictures ends them for the run, said in the log: the sampler
    // must never be a hold-up itself
    const unsigned long long strike_ticks = (unsigned long long)(g_hu_fhz * (pc64_under_wine() ? 250 : 20) / 1000);
    struct hk_pc_link *l = pc64_link();
    uint32_t go_host = 0;
    for (;;) {
        Sleep(in ? g_hu_every_ms : 4);
        const unsigned f = pc64_frames;
        QueryPerformanceCounter(&q);
        const int64_t now = q.QuadPart;
        if (f != seen) {
            if (in) {
                const int64_t len = now - last;
                if (len >= g_hu_fhz * (int64_t)g_hu_min_ms / 1000 && seen) {
                    g_hu_holdups++;
                    if (g_hu_lines + 5 <= g_hu_max_lines) hu_report(last, len, f, hu_ms((int64_t)(g_hu_stop_ticks - stop0)), go_host);
                    else g_hu_unlogged++;
                    if (g_hu_holdups % 10 == 0) hu_exit_line();   // (the run may be ended without an exit)
                }
            }
            seen = f, last = now, in = 0, rest = 0;
            continue;
        }
        if (!seen || now - last < start) continue;
        if (!in) {   // a hold-up begins: the modules listed again if it's been a while
            in = 1, g_hu_n = g_hu_seen = 0, stop0 = g_hu_stop_ticks;
            go_host = l ? l->go_host_us : 0;   // (hiraku-pc's go for the frame being held up)
            if (now - mods_at > g_hu_fhz * 5) hu_modules(), mods_at = now;
        }
        if (rest || off) continue;
        uintptr_t chain[HU_DEPTH];
        const unsigned long long before = g_hu_stop_ticks;
        const int d = hu_sample(chain);
        g_hu_seen++;
        if (g_hu_stop_ticks - before > strike_ticks) {
            rest = 1;
            if (pc64_frames > 7200) strikes++;   // (the start-up's own crowd of threads: that hold-up's looks only)
            if (g_hu_stop_ticks - before > worst_strike) worst_strike = g_hu_stop_ticks - before;
            if (strikes == 3) {
                off = 1;
                pc64_log("hold-ups: no more looks at the main thread this run: three of them stopped it %u ms or more (the longest %.1f ms); "
                         "the hold-ups' lengths are still logged", pc64_under_wine() ? 250 : 20, hu_ms((int64_t)worst_strike));
            }
        }
        if (g_hu_n < HU_SAMPLES) {
            memcpy(g_hu_chain[g_hu_n], chain, sizeof chain);
            g_hu_depth[g_hu_n++] = (uint8_t)d;
        }
    }
    return 0;
}
static void hu_install(HMODULE game) {
    g_hu_game = game;
    pc64_holdup_part((const void *)pc64_link_picture, "its wait for hiraku-pc's go");
    const char *all = getenv("HK_LOG_ALL_SLOW");
    g_hu_min_ms = (unsigned)pc64_diag_ms(getenv("HK_PC64_HOLDUP_MS"), all, 80);
    if (!g_hu_min_ms) { pc64_log("hold-ups: not watched (HK_LOG_ALL_SLOW=1 or HK_PC64_HOLDUP_MS=80: on)"); return; }
    if (g_hu_min_ms < 20) g_hu_min_ms = 20;
    if (all && *all == '1') g_hu_max_lines = 20000;
    const char *ev = getenv("HK_PC64_HOLDUP_EVERY_MS");
    g_hu_every_ms = ev && atoi(ev) > 0 ? (unsigned)atoi(ev) : pc64_under_wine() ? 20 : 4;
    const char *r = getenv("HK_PC_RUN_MS"), *ru = getenv("HK_PC_RUN_US");
    if (r && *r) g_hu_run_ms = atoll(r);
    if (ru && *ru) g_hu_run_us = atoll(ru);
    LARGE_INTEGER f, q;
    if (!QueryPerformanceFrequency(&f) || !QueryPerformanceCounter(&q)) return;
    g_hu_fhz = f.QuadPart, g_hu_t0 = q.QuadPart;
    FILETIME c, e, k, u, now;   // (the clock from the process's start, as HK_PC_RUN_MS was taken then)
    GetSystemTimeAsFileTime(&now);
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) {
        const long long since = (long long)((((uint64_t)now.dwHighDateTime << 32 | now.dwLowDateTime) -
                                             ((uint64_t)c.dwHighDateTime << 32 | c.dwLowDateTime)) / 10000);
        if (since > 0 && since < 3600000) g_hu_t0 -= since * g_hu_fhz / 1000;
    }
    const NT_TIB *tib = (const NT_TIB *)NtCurrentTeb();
    MEMORY_BASIC_INFORMATION mb;
    g_hu_stack_hi = (uintptr_t)tib->StackBase;
    g_hu_stack_lo = VirtualQuery(tib->StackLimit, &mb, sizeof mb) ? (uintptr_t)mb.AllocationBase : (uintptr_t)tib->StackLimit;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_hu_main,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0))
        return;
    atexit(hu_exit_line);
    CloseHandle(CreateThread(NULL, 0, hu_thread, NULL, 0, NULL));
    pc64_log("hold-ups: the main thread's hold-ups of %u ms or more logged with where it was, a sample every %u ms (HK_PC64_HOLDUP_MS=0: off)%s",
             g_hu_min_ms, g_hu_every_ms,
             g_hu_run_ms >= 0 ? "" : "; no HK_PC_RUN_MS: seconds of the loader's own run");
}

void pc64_inspect_install(HMODULE game) {
    pf_install();
    hu_install(game);
    g_win = on("HK_PC64_WIN_LOG");
    g_thread = on("HK_PC64_THREAD_LOG");
    g_disp = on("HK_PC64_DISP_LOG");
    const int g_frame = on("HK_PC64_FRAME_LOG");   // only ExitProcess is hooked for it (link.c's exit table)
    if (!g_win && !g_thread && !g_disp && !g_frame && !on("HK_PC64_NAME_LOG")) return;
    HMODULE avs = GetModuleHandleA("avs2-core.dll");
    HMODULE mods[2] = { game, avs };
    for (int i = 0; i < 2; i++) {
        HMODULE m = mods[i];
        if (!m) continue;
        if (g_win) {
            HOOKQ(m, "user32.dll", "PostQuitMessage", PostQuitMessage_, &r_PostQuitMessage);
            HOOKQ(m, "user32.dll", "PostThreadMessageA", PostThreadMessageA_, &r_PostThreadMessageA);
            HOOKQ(m, "user32.dll", "DestroyWindow", DestroyWindow_, &r_DestroyWindow);
            HOOKQ(m, "user32.dll", "PeekMessageA", PeekMessageA_, &r_PeekMessageA);
            HOOKQ(m, "user32.dll", "RegisterClassExA", RegisterClassExA_, &r_RegisterClassExA);
            HOOKQ(m, "user32.dll", "RegisterClassA", RegisterClassA_, &r_RegisterClassA);
            HOOKQ(m, "kernel32.dll", "ExitProcess", ExitProcess_, &r_ExitProcess);
            HOOKQ(m, "kernel32.dll", "FreeLibraryAndExitThread", FreeLibraryAndExitThread_, &r_FreeLibraryAndExitThread);
        }
        if (g_frame)
            HOOKQ(m, "kernel32.dll", "ExitProcess", ExitProcess_, &r_ExitProcess);
        if (g_thread) {
            HOOKQ(m, "kernel32.dll", "CreateThread", CreateThread_, &r_CreateThread);
            HOOKQ(m, "kernel32.dll", "ExitThread", ExitThread_, &r_ExitThread);
        }
        if (g_disp) {
            HOOKQ(m, "user32.dll", "EnumDisplayDevicesA", EnumDisplayDevicesA_, &r_EnumDisplayDevicesA);
            HOOKQ(m, "user32.dll", "EnumDisplayMonitors", EnumDisplayMonitors_, &r_EnumDisplayMonitors);
            HOOKQ(m, "user32.dll", "EnumDisplaySettingsA", EnumDisplaySettingsA_, &r_EnumDisplaySettingsA);
        }
    }
    if (on("HK_PC64_NAME_LOG")) {   // (its own: the modules that import the compare)
        const char *names[] = { NULL, "afp-core.dll", "afp-utils.dll", "afp-utils2.dll" };
        int n = 0;
        for (int i = 0; i < 4; i++) {
            HMODULE m = i ? GetModuleHandleA(names[i]) : game;
            void *o = m ? pc64_import_ordinal(m, "avs2-core.dll", 229, (void *)cmp_) : NULL;
            if (o) r_cmp = (cmp_t)o, n++;
        }
        pc64_log("inspect: HK_PC64_NAME_LOG on (%d modules' string compares)", n);
    }
    if (g_win) pc64_log("inspect: HK_PC64_WIN_LOG on");
    if (g_thread) pc64_log("inspect: HK_PC64_THREAD_LOG on");
    if (g_disp) pc64_log("inspect: HK_PC64_DISP_LOG on (the Direct3D side in display.c)");
}
