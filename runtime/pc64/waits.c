// SPDX-License-Identifier: GPL-3.0-or-later
// The game's own frame limiter switched off (SleepEx_ below), and HK_PC64_FRAME_LOG's wait
// accounting (tests, off by default — with the switch off only the limiter's SleepEx is hooked):
// the time the game's MAIN thread spends per frame inside the waits it calls from the
// game's own DLL — Sleep, SleepEx, WaitForSingleObject(Ex), WaitForMultipleObjects(Ex),
// MsgWaitForMultipleObjects(Ex), hooked at the game's import table only, so every call seen here
// comes from the game's code. Per 1200-frame window (link.c calls pc64_waits_window) the three
// call sites (caller RVA) with the most total time are logged. The device's WaitForVBlank and
// GetRasterStatus are timed in display.c (pc64_note_devwait).
#include "pc64.h"

#include <stdlib.h>
#include <string.h>

static int g_on;
static int g_frame_on;        // the waits counted a frame at a time (pc64_waits_frame): the frame log, or HK_PC64_SLOW_WAITS=1
static DWORD g_main;          // the game's main thread (the one that runs dll_entry_main)
static HMODULE g_game;        // the game's module, for the caller's RVA

#define MAXSITES 32
static struct { uint32_t rva; uint64_t sum_us; unsigned n; const char *name; } g_sites[MAXSITES];
static int g_nsites;

static uint32_t g_f_sum, g_f_n, g_f_top_rva, g_f_top_us;
static const char *g_f_top;
static void note(const char *name, uint32_t rva, uint32_t us) {
    g_f_sum += us, g_f_n++;
    if (us > g_f_top_us) g_f_top_us = us, g_f_top_rva = rva, g_f_top = name;
    if (!g_on) return;
    for (int i = 0; i < g_nsites; i++)
        if (g_sites[i].rva == rva && g_sites[i].name == name) { g_sites[i].sum_us += us; g_sites[i].n++; return; }
    if (g_nsites < MAXSITES) {
        g_sites[g_nsites].rva = rva;
        g_sites[g_nsites].sum_us = us;
        g_sites[g_nsites].n = 1;
        g_sites[g_nsites].name = name;
        g_nsites++;
    }
}
// one wrapper shape: time the real call when it is the game's main thread calling from the game
static DWORD(WINAPI *r_WaitForSingleObject)(HANDLE, DWORD);
static DWORD(WINAPI *r_WaitForSingleObjectEx)(HANDLE, DWORD, BOOL);
static DWORD(WINAPI *r_WaitForMultipleObjects)(DWORD, const HANDLE *, BOOL, DWORD);
static DWORD(WINAPI *r_WaitForMultipleObjectsEx)(DWORD, const HANDLE *, BOOL, DWORD, BOOL);
static DWORD(WINAPI *r_MsgWaitForMultipleObjects)(DWORD, const HANDLE *, BOOL, DWORD, DWORD);
static DWORD(WINAPI *r_MsgWaitForMultipleObjectsEx)(DWORD, const HANDLE *, BOOL, DWORD, DWORD, DWORD);
#define WAITHOOK(ret, name, proto, args, callargs) \
    static ret WINAPI name##_ proto { \
        if (!g_frame_on || GetCurrentThreadId() != g_main) return r_##name callargs; \
        LARGE_INTEGER q0, q1, fq; \
        if (!QueryPerformanceCounter(&q0)) return r_##name callargs; \
        const void *ret_addr = __builtin_return_address(0); \
        ret r = r_##name callargs; \
        if (QueryPerformanceCounter(&q1) && QueryPerformanceFrequency(&fq)) \
            note(#name, (uint32_t)((const char *)ret_addr - (const char *)g_game), \
                 (uint32_t)((q1.QuadPart - q0.QuadPart) * 1000000 / fq.QuadPart)); \
        return r; \
    }

static void(WINAPI *r_Sleep)(DWORD);
static void WINAPI Sleep_(DWORD ms) {
    if (!g_frame_on) { r_Sleep(ms); return; }
    LARGE_INTEGER q0, q1, fq;
    const void *ra = __builtin_return_address(0);
    if (GetCurrentThreadId() != g_main || !QueryPerformanceCounter(&q0)) { r_Sleep(ms); return; }
    r_Sleep(ms);
    if (QueryPerformanceCounter(&q1) && QueryPerformanceFrequency(&fq))
        note("Sleep", (uint32_t)((const char *)ra - (const char *)g_game),
             (uint32_t)((q1.QuadPart - q0.QuadPart) * 1000000 / fq.QuadPart));
}
// The game's own frame limiter (a 64-bit PC IIDX). Before each Present its main loop sleeps what is
// left of 1000/rate ms, less one:  comisd; jbe +13; cvttsd2si rcx,xmm3; xor edx,edx; call [SleepEx].
// HIRAKU paces the game at its Present already (the link's frame_go), and the two together make
// every frame take a little over its time: with display sync each one then misses its refresh
// (three refreshes a picture at 240 Hz: 80 pictures a second). The sleep called from that shape
// returns at once; the game then waits for its next frame at Present, like the other PC games.
// HK_PC64_OWN_LIMITER=1 keeps the game's sleep (to compare).
static int g_keep_limiter;
static int limiter_call(const unsigned char *ra) {
    static const unsigned char shape[] = {0x76, 0x0d, 0xf2, 0x48, 0x0f, 0x2c, 0xcb, 0x33, 0xd2, 0xff, 0x15};
    static const unsigned char *known;
    if (ra == known) return 1;
    if (known || memcmp(ra - 15, shape, sizeof shape) != 0) return 0;
    known = ra;
    pc64_log("the game's own frame limiter (its sleep before each picture, game+%lx): off, HIRAKU paces the game (HK_PC64_OWN_LIMITER=1 keeps it)",
             (unsigned long)(ra - 6 - (const unsigned char *)g_game));
    return 1;
}
static DWORD(WINAPI *r_SleepEx)(DWORD, BOOL);
static DWORD WINAPI SleepEx_(DWORD ms, BOOL alert) {
    const void *ra = __builtin_return_address(0);
    if (!g_keep_limiter && limiter_call(ra)) return 0;
    if (!g_frame_on) return r_SleepEx(ms, alert);
    LARGE_INTEGER q0, q1, fq;
    if (GetCurrentThreadId() != g_main || !QueryPerformanceCounter(&q0)) return r_SleepEx(ms, alert);
    DWORD r = r_SleepEx(ms, alert);
    if (QueryPerformanceCounter(&q1) && QueryPerformanceFrequency(&fq))
        note("SleepEx", (uint32_t)((const char *)ra - (const char *)g_game),
             (uint32_t)((q1.QuadPart - q0.QuadPart) * 1000000 / fq.QuadPart));
    return r;
}
WAITHOOK(DWORD, WaitForSingleObject, (HANDLE h, DWORD ms), (h, ms), (h, ms))
WAITHOOK(DWORD, WaitForSingleObjectEx, (HANDLE h, DWORD ms, BOOL a), (h, ms, a), (h, ms, a))
WAITHOOK(DWORD, WaitForMultipleObjects, (DWORD n, const HANDLE *h, BOOL w, DWORD ms), (n, h, w, ms), (n, h, w, ms))
WAITHOOK(DWORD, WaitForMultipleObjectsEx, (DWORD n, const HANDLE *h, BOOL w, DWORD ms, BOOL a), (n, h, w, ms, a), (n, h, w, ms, a))
WAITHOOK(DWORD, MsgWaitForMultipleObjects, (DWORD n, const HANDLE *h, BOOL w, DWORD ms, DWORD m), (n, h, w, ms, m), (n, h, w, ms, m))
WAITHOOK(DWORD, MsgWaitForMultipleObjectsEx, (DWORD n, const HANDLE *h, BOOL w, DWORD ms, DWORD m, DWORD f), (n, h, w, ms, m, f), (n, h, w, ms, m, f))

void pc64_waits_window(void) {   // link.c's per-1200-frame window: the top three wait sites
    if (!g_on) return;
    for (int i = 0; i < g_nsites; i++)   // sort by total time, descending (small n)
        for (int j = i + 1; j < g_nsites; j++)
            if (g_sites[j].sum_us > g_sites[i].sum_us) {
                typeof(g_sites[0]) t = g_sites[i]; g_sites[i] = g_sites[j]; g_sites[j] = t;
            }
    for (int i = 0; i < g_nsites && i < 3; i++)
        pc64_log("frame log: wait site %s game+%lx: total %.3f ms in %u calls (mean %.1f us)",
                 g_sites[i].name, (unsigned long)g_sites[i].rva, g_sites[i].sum_us / 1000.0, g_sites[i].n,
                 g_sites[i].n ? g_sites[i].sum_us / (double)g_sites[i].n : 0.0);
    g_nsites = 0;
}

int pc64_waits_frame(uint32_t *sum_us, uint32_t *n, uint32_t *top_rva, const char **top_name, uint32_t *top_us) {
    if (!g_frame_on) return 0;
    *sum_us = g_f_sum, *n = g_f_n, *top_rva = g_f_top_rva, *top_name = g_f_top, *top_us = g_f_top_us;
    g_f_sum = g_f_n = g_f_top_rva = g_f_top_us = 0, g_f_top = NULL;
    return 1;
}

// The scheduling's state (always, for the late waits of link.c): the process's priority class, its
// affinity and the system's, the processors, priority boost; the drawing thread's priority (the
// relative one, its base and now), its affinity, its ideal processor, its boost. A pc.log line at the
// start and whenever any of it changed (its priority now aside: boosts move it), looked at once a
// second from the frame path (link.c late_waits_flush), the first 100 changes
typedef LONG(NTAPI *t_nqit)(HANDLE, LONG, void *, ULONG, ULONG *);
struct thread_basic {   // NtQueryInformationThread's ThreadBasicInformation (0)
    LONG exit_status;
    void *teb;
    struct { HANDLE process, thread; } cid;
    ULONG_PTR affinity;
    LONG priority, base_priority;
};
static const char *class_name(DWORD c) {
    switch (c) {
    case IDLE_PRIORITY_CLASS: return "idle";
    case BELOW_NORMAL_PRIORITY_CLASS: return "below normal";
    case NORMAL_PRIORITY_CLASS: return "normal";
    case ABOVE_NORMAL_PRIORITY_CLASS: return "above normal";
    case HIGH_PRIORITY_CLASS: return "high";
    case REALTIME_PRIORITY_CLASS: return "realtime";
    default: return "?";
    }
}
void pc64_sched_look(int force) {
    static DWORD at;
    static int looked;
    static unsigned said;
    const DWORD now = GetTickCount();
    if (!force && looked && now - at < 1000) return;
    at = now, looked = 1;
    struct state {
        DWORD cls, tid, ideal_group, ideal_number, processors;
        DWORD_PTR pmask, smask;
        ULONG_PTR tmask;
        LONG base;
        int rel;
        BOOL pboost_off, tboost_off;
    } cur;
    static struct state last;
    memset(&cur, 0, sizeof cur);   // (compared whole)
    HANDLE p = GetCurrentProcess(), t = GetCurrentThread();
    cur.cls = GetPriorityClass(p);
    GetProcessAffinityMask(p, &cur.pmask, &cur.smask);
    GetProcessPriorityBoost(p, &cur.pboost_off);
    cur.processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    cur.tid = GetCurrentThreadId();
    cur.rel = GetThreadPriority(t);
    GetThreadPriorityBoost(t, &cur.tboost_off);
    PROCESSOR_NUMBER pn;
    if (GetThreadIdealProcessorEx(t, &pn)) cur.ideal_group = pn.Group, cur.ideal_number = pn.Number;
    else cur.ideal_group = cur.ideal_number = 0xffff;
    static t_nqit nqit;
    if (!nqit) nqit = (t_nqit)(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    struct thread_basic tb;
    LONG prio_now = -1;
    memset(&tb, 0, sizeof tb);
    if (nqit && nqit(t, 0, &tb, sizeof tb, NULL) >= 0) cur.tmask = tb.affinity, cur.base = tb.base_priority, prio_now = tb.priority;
    if (said && !memcmp(&cur, &last, sizeof cur)) return;
    if (said >= 100) return;
    last = cur;
    pc64_log("scheduling%s: the process's priority class %s (%#lx), its affinity %llx of the system's %llx, %lu processors, its priority boost %s; "
             "the drawing thread %lu: priority %d (base %ld, now %ld), affinity %llx, ideal processor %lu:%lu, its priority boost %s",
             said ? " changed" : "", class_name(cur.cls), (unsigned long)cur.cls, (unsigned long long)cur.pmask, (unsigned long long)cur.smask,
             (unsigned long)cur.processors, cur.pboost_off ? "off" : "on", (unsigned long)cur.tid, cur.rel, (long)cur.base, (long)prio_now,
             (unsigned long long)cur.tmask, (unsigned long)cur.ideal_group, (unsigned long)cur.ideal_number, cur.tboost_off ? "off" : "on");
    said++;
}

// The game's own calls that move its threads between processors or change their priority, from the
// game's DLL and AVS2's core (and the game's other modules that import them), passed on unchanged:
// the first 40 of each in pc.log - the calling thread, the thread or process named, the arguments,
// the result and the caller (module+offset). The multimedia class scheduler's calls (avrt.dll) too
enum { SC_THREAD_AFFINITY, SC_PROCESS_AFFINITY, SC_THREAD_PRIORITY, SC_PRIORITY_CLASS, SC_IDEAL, SC_IDEAL_EX, SC_THREAD_BOOST,
       SC_PROCESS_BOOST, SC_MM_A, SC_MM_W, SC_MM_PRIORITY, SC_MM_REVERT, SC_KINDS };
static volatile LONG g_sc_n[SC_KINDS];
static int sc_said(int k) { return InterlockedIncrement(&g_sc_n[k]) <= 40; }
static void sc_caller(const void *ra, char *out, size_t n) {
    HMODULE m = NULL;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const char *)ra, &m) && m)
        GetModuleFileNameA(m, path, sizeof path);
    const char *b = strrchr(path, '\\');
    snprintf(out, n, "%s+%llx", b ? b + 1 : path, (unsigned long long)((const char *)ra - (const char *)m));
}
static DWORD sc_thread(HANDLE h) { return h == GetCurrentThread() ? GetCurrentThreadId() : GetThreadId(h); }
#define SC_LINE(k, ra, fmt, ...) do { char w_[MAX_PATH + 24]; sc_caller(ra, w_, sizeof w_); \
        pc64_log("the game's scheduling: thread %lu " fmt " (from %s)", (unsigned long)GetCurrentThreadId(), __VA_ARGS__, w_); } while (0)

static DWORD_PTR(WINAPI *r_SetThreadAffinityMask)(HANDLE, DWORD_PTR);
static DWORD_PTR WINAPI SetThreadAffinityMask_(HANDLE h, DWORD_PTR mask) {
    const void *ra = __builtin_return_address(0);
    const DWORD_PTR r = r_SetThreadAffinityMask(h, mask);
    if (sc_said(SC_THREAD_AFFINITY)) SC_LINE(SC_THREAD_AFFINITY, ra, "SetThreadAffinityMask(thread %lu, %llx) = %llx", (unsigned long)sc_thread(h),
                                             (unsigned long long)mask, (unsigned long long)r);
    return r;
}
static BOOL(WINAPI *r_SetProcessAffinityMask)(HANDLE, DWORD_PTR);
static BOOL WINAPI SetProcessAffinityMask_(HANDLE h, DWORD_PTR mask) {
    const void *ra = __builtin_return_address(0);
    const BOOL r = r_SetProcessAffinityMask(h, mask);
    if (sc_said(SC_PROCESS_AFFINITY)) SC_LINE(SC_PROCESS_AFFINITY, ra, "SetProcessAffinityMask(process %lu, %llx) = %d", (unsigned long)GetProcessId(h),
                                              (unsigned long long)mask, (int)r);
    return r;
}
static BOOL(WINAPI *r_SetThreadPriority)(HANDLE, int);
static BOOL WINAPI SetThreadPriority_(HANDLE h, int prio) {
    const void *ra = __builtin_return_address(0);
    const BOOL r = r_SetThreadPriority(h, prio);
    if (sc_said(SC_THREAD_PRIORITY)) SC_LINE(SC_THREAD_PRIORITY, ra, "SetThreadPriority(thread %lu, %d) = %d", (unsigned long)sc_thread(h), prio, (int)r);
    return r;
}
static BOOL(WINAPI *r_SetPriorityClass)(HANDLE, DWORD);
static BOOL WINAPI SetPriorityClass_(HANDLE h, DWORD cls) {
    const void *ra = __builtin_return_address(0);
    const BOOL r = r_SetPriorityClass(h, cls);
    if (sc_said(SC_PRIORITY_CLASS)) SC_LINE(SC_PRIORITY_CLASS, ra, "SetPriorityClass(process %lu, %s %#lx) = %d", (unsigned long)GetProcessId(h),
                                            class_name(cls), (unsigned long)cls, (int)r);
    return r;
}
static DWORD(WINAPI *r_SetThreadIdealProcessor)(HANDLE, DWORD);
static DWORD WINAPI SetThreadIdealProcessor_(HANDLE h, DWORD n) {
    const void *ra = __builtin_return_address(0);
    const DWORD r = r_SetThreadIdealProcessor(h, n);
    if (sc_said(SC_IDEAL)) SC_LINE(SC_IDEAL, ra, "SetThreadIdealProcessor(thread %lu, %lu) = %ld", (unsigned long)sc_thread(h), (unsigned long)n, (long)r);
    return r;
}
static BOOL(WINAPI *r_SetThreadIdealProcessorEx)(HANDLE, PPROCESSOR_NUMBER, PPROCESSOR_NUMBER);
static BOOL WINAPI SetThreadIdealProcessorEx_(HANDLE h, PPROCESSOR_NUMBER n, PPROCESSOR_NUMBER old) {
    const void *ra = __builtin_return_address(0);
    const BOOL r = r_SetThreadIdealProcessorEx(h, n, old);
    if (sc_said(SC_IDEAL_EX)) SC_LINE(SC_IDEAL_EX, ra, "SetThreadIdealProcessorEx(thread %lu, %u:%u) = %d", (unsigned long)sc_thread(h),
                                      n ? (unsigned)n->Group : 0u, n ? (unsigned)n->Number : 0u, (int)r);
    return r;
}
static BOOL(WINAPI *r_SetThreadPriorityBoost)(HANDLE, BOOL);
static BOOL WINAPI SetThreadPriorityBoost_(HANDLE h, BOOL off) {
    const void *ra = __builtin_return_address(0);
    const BOOL r = r_SetThreadPriorityBoost(h, off);
    if (sc_said(SC_THREAD_BOOST)) SC_LINE(SC_THREAD_BOOST, ra, "SetThreadPriorityBoost(thread %lu, boost %s) = %d", (unsigned long)sc_thread(h),
                                          off ? "off" : "on", (int)r);
    return r;
}
static BOOL(WINAPI *r_SetProcessPriorityBoost)(HANDLE, BOOL);
static BOOL WINAPI SetProcessPriorityBoost_(HANDLE h, BOOL off) {
    const void *ra = __builtin_return_address(0);
    const BOOL r = r_SetProcessPriorityBoost(h, off);
    if (sc_said(SC_PROCESS_BOOST)) SC_LINE(SC_PROCESS_BOOST, ra, "SetProcessPriorityBoost(process %lu, boost %s) = %d", (unsigned long)GetProcessId(h),
                                           off ? "off" : "on", (int)r);
    return r;
}
static HANDLE(WINAPI *r_AvSetMmThreadCharacteristicsA)(LPCSTR, LPDWORD);
static HANDLE WINAPI AvSetMmThreadCharacteristicsA_(LPCSTR task, LPDWORD index) {
    const void *ra = __builtin_return_address(0);
    const HANDLE r = r_AvSetMmThreadCharacteristicsA(task, index);
    if (sc_said(SC_MM_A)) SC_LINE(SC_MM_A, ra, "AvSetMmThreadCharacteristicsA(\"%.40s\") = %p (error %lu)", task ? task : "", (void *)r,
                                  r ? 0ul : (unsigned long)GetLastError());
    return r;
}
static HANDLE(WINAPI *r_AvSetMmThreadCharacteristicsW)(LPCWSTR, LPDWORD);
static HANDLE WINAPI AvSetMmThreadCharacteristicsW_(LPCWSTR task, LPDWORD index) {
    const void *ra = __builtin_return_address(0);
    const HANDLE r = r_AvSetMmThreadCharacteristicsW(task, index);
    if (sc_said(SC_MM_W)) {
        const DWORD e = r ? 0 : GetLastError();
        char t[48] = "";
        if (task) WideCharToMultiByte(CP_UTF8, 0, task, -1, t, sizeof t - 1, NULL, NULL);
        SC_LINE(SC_MM_W, ra, "AvSetMmThreadCharacteristicsW(\"%s\") = %p (error %lu)", t, (void *)r, (unsigned long)e);
    }
    return r;
}
static BOOL(WINAPI *r_AvSetMmThreadPriority)(HANDLE, int);
static BOOL WINAPI AvSetMmThreadPriority_(HANDLE h, int prio) {
    const void *ra = __builtin_return_address(0);
    const BOOL r = r_AvSetMmThreadPriority(h, prio);
    if (sc_said(SC_MM_PRIORITY)) SC_LINE(SC_MM_PRIORITY, ra, "AvSetMmThreadPriority(%p, %d) = %d", (void *)h, prio, (int)r);
    return r;
}
static BOOL(WINAPI *r_AvRevertMmThreadCharacteristics)(HANDLE);
static BOOL WINAPI AvRevertMmThreadCharacteristics_(HANDLE h) {
    const void *ra = __builtin_return_address(0);
    const BOOL r = r_AvRevertMmThreadCharacteristics(h);
    if (sc_said(SC_MM_REVERT)) SC_LINE(SC_MM_REVERT, ra, "AvRevertMmThreadCharacteristics(%p) = %d", (void *)h, (int)r);
    return r;
}
static void sched_install(HMODULE game) {
    const char *mods[] = {NULL, "avs2-core.dll", "avs2-ea3.dll", "libacc.dll", "libaio.dll", "afp-core.dll"};
    int hooked = 0;
    for (size_t i = 0; i < sizeof mods / sizeof mods[0]; i++) {
        HMODULE m = i ? GetModuleHandleA(mods[i]) : game;
        if (!m) continue;
#define SCHOOK(dll, name) do { HMODULE d_ = GetModuleHandleA(dll); /* (the real one first: a call racing the patch has it) */ \
        if (!r_##name && d_) *(void **)&r_##name = (void *)GetProcAddress(d_, #name); \
        void *o_ = r_##name ? pc64_import(m, dll, #name, (void *)name##_) : NULL; \
        if (o_) *(void **)&r_##name = o_, hooked++; } while (0)
        SCHOOK("kernel32.dll", SetThreadAffinityMask);
        SCHOOK("kernel32.dll", SetProcessAffinityMask);
        SCHOOK("kernel32.dll", SetThreadPriority);
        SCHOOK("kernel32.dll", SetPriorityClass);
        SCHOOK("kernel32.dll", SetThreadIdealProcessor);
        SCHOOK("kernel32.dll", SetThreadIdealProcessorEx);
        SCHOOK("kernel32.dll", SetThreadPriorityBoost);
        SCHOOK("kernel32.dll", SetProcessPriorityBoost);
        SCHOOK("avrt.dll", AvSetMmThreadCharacteristicsA);
        SCHOOK("avrt.dll", AvSetMmThreadCharacteristicsW);
        SCHOOK("avrt.dll", AvSetMmThreadPriority);
        SCHOOK("avrt.dll", AvRevertMmThreadCharacteristics);
#undef SCHOOK
    }
    pc64_log("the game's scheduling: %d of its imports that set threads' processors and priorities watched (passed on unchanged), the first 40 "
             "calls of each logged", hooked);
}

void pc64_waits_install(HMODULE game) {
    sched_install(game);
    pc64_sched_look(1);   // (the start's line)
    const char *v = getenv("HK_PC64_FRAME_LOG");
    const char *k = getenv("HK_PC64_OWN_LIMITER");
    const char *sw = getenv("HK_PC64_SLOW_WAITS");
    g_on = v && *v == '1';
    g_frame_on = g_on || (sw && *sw == '1');
    g_keep_limiter = k && *k == '1';
    g_game = game;
    g_main = GetCurrentThreadId();
#define HOOKW(name) do { void *o = pc64_import(game, "kernel32.dll", #name, (void *)name##_); \
        if (o) *(void **)&r_##name = o; else pc64_log("waits: the game doesn't import %s", #name); } while (0)
    if (!g_frame_on) {   // the frame limiter's sleep only (a 64-bit PC IIDX); the other waits stay unhooked
        if (pc64_game_is_iidx() && !g_keep_limiter) HOOKW(SleepEx);
        return;
    }
    HOOKW(Sleep); HOOKW(SleepEx);
    HOOKW(WaitForSingleObject); HOOKW(WaitForSingleObjectEx);
    HOOKW(WaitForMultipleObjects); HOOKW(WaitForMultipleObjectsEx);
    HOOKW(MsgWaitForMultipleObjects); HOOKW(MsgWaitForMultipleObjectsEx);
    pc64_log("waits: %s wait hooks installed on the game's imports (main thread only)", g_on ? "HK_PC64_FRAME_LOG's" : "HK_PC64_SLOW_WAITS's");
}
