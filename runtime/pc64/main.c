// SPDX-License-Identifier: GPL-3.0-or-later
// hiraku-pc64's start: the cabinet's bootstrap, as spice2x does it (avs/core.cpp, avs/ea3.cpp):
// AVS2's boot with prop/avs-config.xml, the defaults copied into /dev/nvram, the game's DLL
// loaded and hooked, dll_entry_init with the soft ID, ea3_boot with prop/ea3-config.xml, then
// dll_entry_main, which runs the game.
//
//   hiraku-pc64.exe CONTENTS [GAME.dll]     CONTENTS: the game's folder (modules/, prop/, data)
//
// HK_PC64_DATA_ROOT: the folder whose data the game uses (its data mounts and the reads that fall back
// to the game's folder), when it isn't CONTENTS: an older version's program folder (modules/, prop/)
// on a later installed version's contents folder. Without it, CONTENTS holds both
// HK_PC64_EA: e-AMUSEMENT's services URL (http://a.b.c.d:port/), in place of ea3-config's (or
// HK_PC_EA's a.b.c.d:port, hiraku-pc's server)
// HK_PC64_LOG: the loader's log file (else stderr); AVS2's own log goes to the same place
// HK_PC64_SAVE: the folder the game runs in (its settings, backup data, logs), the game's own
// folder only read; without it the game runs in its own folder
#include "pc64.h"
#include "../shell/wintimer.h"
#include "../pc/dllcheck.h"

#include <stdlib.h>
#include <string.h>

// AVS2 2.17 (the game's avs2-core.dll and avs2-ea3.dll), by their exports' names (spice2x's
// IMPORT_AVS21730 table: the same names in 2.17.4)
typedef void *prop_t;
typedef void *node_t;
typedef int (*avs_reader_t)(uint32_t, void *, size_t);
static int (*avs_boot)(node_t config, void *heap, size_t size, void *reserved, void *log, HANDLE file);
static prop_t (*property_create)(int flags, void *buffer, uint32_t size);
static int (*property_insert_read)(prop_t, node_t, avs_reader_t, uint32_t);
static int (*property_read_query_memsize)(avs_reader_t, uint32_t, DWORD *, DWORD *);
static node_t (*property_search)(prop_t, node_t, const char *path);
static node_t (*property_node_create)(prop_t, node_t, int type, const char *path, ...);
static int (*property_node_remove)(node_t);
static int (*property_node_refer)(prop_t, node_t, const char *path, int type, void *out, uint32_t size);
static int (*std_setenv)(const char *, const char *);
static int (*avs_fs_copy)(const char *, const char *);
static int (*avs_fs_lstat)(const char *, void *);
static int (*ea3_boot)(node_t);
#define NODE_S32 6
#define NODE_STR 11
#define NODE_BOOL 52

volatile int pc64_scene = -1;

// Which game this run starts, decided once from the game DLL's file name (a 64-bit PC IIDX's is
// bm2dx.dll); asked through pc64_game_is_iidx (pc64.h)
static int g_iidx_game;
int pc64_game_is_iidx(void) { return g_iidx_game; }

static FILE *g_reading;
static int read_file(uint32_t context, void *to, size_t n) {
    (void)context;
    return (int)fread(to, 1, n, g_reading);
}

// AVS2's log: the loader's, and the game's scenes from it (the tests' script waits for them).
// The "boot_status" line marks the boot's ea3 phase; the start-up monitor check runs after it, so
// it starts the check's span (link.c paces the span no faster than the 1/120 s grid). The title's
// first "CMovieManager" line is always after the check on any boot and ends the span.
static BOOL avs_log(const char *buf, DWORD size, HANDLE file) {
    (void)file;
    for (DWORD i = 0; i + 20 < size; i++)
        if (!memcmp(buf + i, "CSequence::Attach: ", 19)) pc64_scene = atoi(buf + i + 19);
    if (pc64_game_is_iidx())
        for (DWORD i = 0; i + 11 <= size; i++) {
            if (!memcmp(buf + i, "boot_status", 10)) pc64_span_start();
            else if (!memcmp(buf + i, "CMovieManager", 12)) pc64_span_end();
        }
    FILE *f = pc64_log_file();
    fwrite(buf, 1, size, f);
    fflush(f);
    return TRUE;
}


// ---- The game DLL's own C runtime loading its helper DLLs (HK_PC64_CRT_LOADS=0: as it is) ----
// The 64-bit IIDX's DLL carries a static UCRT, which finds some functions (CompareStringEx, ...) by
// loading api-ms-win-* sets on first use: LoadLibraryExW(name, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32
// or 0), then GetProcAddress - and does it holding one of its own locks. A thread that starts
// meanwhile runs the DLL's DLL_THREAD_ATTACH (the UCRT's thread data) under the loader's lock and
// waits for that same lock; under Wine LoadLibraryExW and GetProcAddress take the loader's lock even
// for a module already loaded (Windows takes only its module table's), so the two threads wait on
// each other for ever. Found 2026-11-27: the hang watch's stacks (main: bm2dx+ba2d54 ->
// LoadLibraryExW("api-ms-win-core-string-l1-1-0"), the other: its THREAD_ATTACH at
// EnterCriticalSection(bm2dx+b2a7210)), 9 of 10 boots stuck in dll_entry_init that day. Here those
// sets are loaded once before the game starts and the DLL's own LoadLibraryExW / GetProcAddress /
// FreeLibrary answer them from that table and the module's export table, with no loader call;
// anything else goes to the real call (and is logged while dll_entry_init runs).
static const char *const crt_sets[] = {
    "api-ms-win-appmodel-runtime-l1-1-1", "api-ms-win-appmodel-runtime-l1-1-2", "api-ms-win-core-datetime-l1-1-1",
    "api-ms-win-core-fibers-l1-1-1", "api-ms-win-core-file-l2-1-1", "api-ms-win-core-localization-l1-2-1",
    "api-ms-win-core-localization-obsolete-l1-2-0", "api-ms-win-core-processthreads-l1-1-2", "api-ms-win-core-string-l1-1-0",
    "api-ms-win-core-synch-l1-2-0", "api-ms-win-core-sysinfo-l1-2-1", "api-ms-win-core-winrt-l1-1-0",
    "api-ms-win-core-xstate-l2-1-0", "api-ms-win-security-systemfunctions-l1-1-0", "kernel32", "kernelbase", "advapi32", "ntdll",
};
#define CRT_SETS (sizeof crt_sets / sizeof *crt_sets)
static HMODULE g_crt_kept[CRT_SETS];
static int g_crt_on, g_crt_span, g_crt_checked[CRT_SETS];
static HMODULE(WINAPI *r_LoadLibraryExW)(LPCWSTR, HANDLE, DWORD);
static FARPROC(WINAPI *r_GetProcAddress)(HMODULE, LPCSTR);
static BOOL(WINAPI *r_FreeLibrary)(HMODULE);
static struct { HMODULE m; char name[64]; FARPROC p; } g_crt_answers[64];
static volatile LONG g_crt_nanswers;

static int crt_set(LPCWSTR w) {   // its index in crt_sets (case aside, ".dll" or not), or -1
    char a[80];
    size_t n = 0;
    if (!w) return -1;
    for (; w[n] && n < sizeof a - 1; n++) {
        if (w[n] > 0x7f) return -1;
        a[n] = (char)tolower((unsigned char)w[n]);
    }
    if (w[n]) return -1;
    a[n] = 0;
    if (n > 4 && !strcmp(a + n - 4, ".dll")) a[n - 4] = 0;
    for (size_t i = 0; i < CRT_SETS; i++)
        if (!strcmp(a, crt_sets[i])) return (int)i;
    return -1;
}
static int crt_kept(HMODULE m) {
    if (!m) return 0;
    for (size_t i = 0; i < CRT_SETS; i++)
        if (g_crt_kept[i] == m) return 1;
    return 0;
}
static void crt_fell(const char *what, const char *name) {   // a call that still went to the loader, during dll_entry_init
    static char said[32][64];
    static int n;
    if (!g_crt_span || n >= 32) return;
    for (int i = 0; i < n; i++)
        if (!strcmp(said[i], name)) return;
    snprintf(said[n++], sizeof said[0], "%s", name);
    pc64_log("crt loads: %s(%s) went to Wine's loader during dll_entry_init", what, name);
}
static HMODULE WINAPI crt_LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags) {
    int i = crt_set(name);
    if (g_crt_on && i >= 0 && g_crt_kept[i] && !file && (flags == 0 || flags == LOAD_LIBRARY_SEARCH_SYSTEM32)) return g_crt_kept[i];
    if (g_crt_span) {
        char a[64];
        snprintf(a, sizeof a, "%ls", name ? name : L"(null)");
        crt_fell("LoadLibraryExW", a);
    }
    return r_LoadLibraryExW(name, file, flags);
}
// NAME in module M's export table (by name, binary search); a forwarder followed only into a module
// of the table ("kernelbase.CompareStringEx"); NULL for any other forwarder or a miss
static FARPROC crt_export(HMODULE m, const char *name, int depth) {
    BYTE *b = (BYTE *)m;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!d.VirtualAddress) return NULL;
    IMAGE_EXPORT_DIRECTORY *e = (IMAGE_EXPORT_DIRECTORY *)(b + d.VirtualAddress);
    DWORD *names = (DWORD *)(b + e->AddressOfNames), *funcs = (DWORD *)(b + e->AddressOfFunctions);
    WORD *ords = (WORD *)(b + e->AddressOfNameOrdinals);
    long lo = 0, hi = (long)e->NumberOfNames - 1;
    while (lo <= hi) {
        long mid = (lo + hi) / 2;
        int c = strcmp(name, (char *)(b + names[mid]));
        if (!c) {
            if (ords[mid] >= e->NumberOfFunctions) return NULL;
            DWORD rva = funcs[ords[mid]];
            if (!rva) return NULL;
            if (rva >= d.VirtualAddress && rva < d.VirtualAddress + d.Size) {   // a forwarder: "MODULE.Name"
                const char *f = (const char *)(b + rva), *dot = strchr(f, '.');
                WCHAR w[80];
                if (depth > 2 || !dot || dot[1] == '#' || dot - f >= 70) return NULL;
                for (int i = 0; i < dot - f; i++) w[i] = (WCHAR)(unsigned char)f[i];
                w[dot - f] = 0;
                int k = crt_set(w);
                return k >= 0 && g_crt_kept[k] ? crt_export(g_crt_kept[k], dot + 1, depth + 1) : NULL;
            }
            return (FARPROC)(b + rva);
        }
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return NULL;
}
static FARPROC WINAPI crt_GetProcAddress(HMODULE m, LPCSTR name) {
    if (g_crt_on && crt_kept(m) && (ULONG_PTR)name > 0xffff) {
        FARPROC p = crt_export(m, name, 0);
        if (p) {
            LONG k = InterlockedIncrement(&g_crt_nanswers) - 1;
            if (k < 64) { g_crt_answers[k].m = m; snprintf(g_crt_answers[k].name, sizeof g_crt_answers[k].name, "%s", name); g_crt_answers[k].p = p; }
            return p;
        }
    }
    if (g_crt_span) crt_fell("GetProcAddress", (ULONG_PTR)name > 0xffff ? name : "(an ordinal)");
    return r_GetProcAddress(m, name);
}
static BOOL WINAPI crt_FreeLibrary(HMODULE m) {
    if (g_crt_on && crt_kept(m)) return TRUE;   // (the loader keeps its one reference)
    return r_FreeLibrary(m);
}
static void crt_loads_install(HMODULE game) {
    const char *off = getenv("HK_PC64_CRT_LOADS");
    // Wine only by default (Windows' loader doesn't take its lock for a module already loaded, so
    // the lazy loads are safe there); HK_PC64_CRT_LOADS=0: off, =1: on even on Windows (a test)
    if (!pc64_game_is_iidx() || (off && *off == '0')) return;
    if (!pc64_under_wine() && !(off && *off == '1')) {
        pc64_log("crt loads: the game DLL's C runtime loads as it is: not needed on Windows (HK_PC64_CRT_LOADS=1: the guard all the same)");
        return;
    }
    int kept = 0;
    for (size_t i = 0; i < CRT_SETS; i++) {
        WCHAR w[64];
        swprintf(w, 64, L"%hs", crt_sets[i]);
        g_crt_kept[i] = LoadLibraryExW(w, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        kept += g_crt_kept[i] != NULL;
    }
    r_LoadLibraryExW = pc64_import(game, "KERNEL32.dll", "LoadLibraryExW", (void *)crt_LoadLibraryExW);
    r_GetProcAddress = pc64_import(game, "KERNEL32.dll", "GetProcAddress", (void *)crt_GetProcAddress);
    r_FreeLibrary = pc64_import(game, "KERNEL32.dll", "FreeLibrary", (void *)crt_FreeLibrary);
    // (what the game's other import of GetProcAddress went to before: keystub.c may have pointed it already)
    if (!r_LoadLibraryExW || !r_GetProcAddress || !r_FreeLibrary)
        pc64_log("crt loads: the game's DLL doesn't import LoadLibraryExW/GetProcAddress/FreeLibrary as expected (%p %p %p)",
                 (void *)r_LoadLibraryExW, (void *)r_GetProcAddress, (void *)r_FreeLibrary);
    if (!r_LoadLibraryExW) r_LoadLibraryExW = LoadLibraryExW;
    if (!r_GetProcAddress) r_GetProcAddress = GetProcAddress;
    if (!r_FreeLibrary) r_FreeLibrary = FreeLibrary;
    g_crt_on = 1;
    pc64_log("crt loads: the game DLL's C runtime answered %d helper sets without Wine's loader lock (HK_PC64_CRT_LOADS=0: off)", kept);
}
// after dll_entry_init: the kept handles and the export answers checked against the real calls
static void crt_loads_check(void) {
    if (!g_crt_on) return;
    int bad = 0, n = 0;
    for (size_t i = 0; i < CRT_SETS; i++) {
        if (!g_crt_kept[i] || g_crt_checked[i]) continue;
        WCHAR w[64];
        swprintf(w, 64, L"%hs", crt_sets[i]);
        HMODULE m = r_LoadLibraryExW(w, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m != g_crt_kept[i]) { pc64_log("crt loads: %s: kept %p, the real call %p", crt_sets[i], (void *)g_crt_kept[i], (void *)m); bad++; }
        if (m) r_FreeLibrary(m);
        g_crt_checked[i] = 1;
    }
    LONG k = g_crt_nanswers < 64 ? g_crt_nanswers : 64;
    for (LONG i = 0; i < k; i++, n++) {
        FARPROC p = r_GetProcAddress(g_crt_answers[i].m, g_crt_answers[i].name);
        if (p != g_crt_answers[i].p) { pc64_log("crt loads: %s: answered %p, the real call %p", g_crt_answers[i].name, (void *)g_crt_answers[i].p, (void *)p); bad++; }
    }
    pc64_log("crt loads: %ld functions answered in dll_entry_init, %d checked against the real calls: %s", (long)g_crt_nanswers, n, bad ? "DIFFERENT" : "the same");
}

static void *need(HMODULE m, const char *what, const char *name) {
    void *p = (void *)GetProcAddress(m, name);
    if (!p) {
        pc64_log("%s has no %s: not the AVS2 this loader knows (2.17)", what, name);
        ExitProcess(2);
    }
    return p;
}

static prop_t read_property(FILE *in, const char *what, size_t extra) {
    g_reading = in;
    int size = property_read_query_memsize(read_file, 0, NULL, NULL);
    if (size <= 0) {
        pc64_log("%s: not a property (%d)", what, size);
        ExitProcess(2);
    }
    size += (int)extra;   // room for the nodes the loader adds: AVS2 doesn't grow a property
    rewind(in);
    prop_t p = property_create(23, malloc((size_t)size), (uint32_t)size);
    if (!p || !property_insert_read(p, NULL, read_file, 0)) {
        pc64_log("%s: can't read it", what);
        ExitProcess(2);
    }
    return p;
}

static prop_t read_property_file(const char *path, size_t extra) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        pc64_log("no %s", path);
        ExitProcess(2);
    }
    prop_t p = read_property(f, path, extra);
    fclose(f);
    return p;
}

static void drop(prop_t p, node_t n, const char *path) {
    node_t x = property_search(p, n, path);
    if (x) property_node_remove(x);
}

static void text(prop_t p, const char *path, char *out, size_t n) {
    out[0] = 0;
    property_node_refer(p, NULL, path, NODE_STR, out, (uint32_t)n);
}

// avs-config's mount table (fs/mounttable/vfs#N: dst, src) as a cabinet's drive may have it: the
// cabinet's own folders (/dev/raw, /dev/nvram) at the absolute path of its contents folder
// ("X:/.../contents/dev/raw": an older version's prop seen so) instead of relative to AVS2's root.
// Such a source is made relative ("dev/raw"), so the cabinet's folders are the save folder's, as the
// relative ones are; other sources (".", "e:/", the network's) are left as they are
#define NODE_ATTR 46
static void local_mounts(prop_t config) {
    for (int i = 0; i < 32; i++) {
        char path[64], src[MAX_PATH], dst[64];
        snprintf(path, sizeof path, "/config/fs/mounttable/vfs#%d", i);
        node_t vfs = property_search(config, NULL, path);
        if (!vfs) break;
        src[0] = dst[0] = 0;
        if (property_node_refer(config, vfs, "src@", NODE_ATTR, src, sizeof src) < 0 || !src[0]) continue;
        property_node_refer(config, vfs, "dst@", NODE_ATTR, dst, sizeof dst);
        const int absolute = isalpha((unsigned char)src[0]) && src[1] == ':';
        const char *in = NULL;
        for (const char *p = src; absolute && *p; p++)
            if (!_strnicmp(p, "contents", 8) && (p == src || p[-1] == '/' || p[-1] == '\\') && (p[8] == '/' || p[8] == '\\'))
                in = p + 9;
        if (!in || !*in) continue;
        char rel[MAX_PATH];
        snprintf(rel, sizeof rel, "%s", in);
        drop(config, vfs, "src@");
        property_node_create(config, vfs, NODE_ATTR, "src@", rel);
        pc64_log("avs-config: %s mounted from the cabinet's contents folder's %s, here the save folder's", dst[0] ? dst : "a folder", rel);
    }
}

// Two files with the same bytes
static int same_file(const char *a, const char *b) {
    WIN32_FILE_ATTRIBUTE_DATA x, y;
    if (!GetFileAttributesExA(a, GetFileExInfoStandard, &x) || !GetFileAttributesExA(b, GetFileExInfoStandard, &y)) return 0;
    if (x.nFileSizeLow != y.nFileSizeLow || x.nFileSizeHigh != y.nFileSizeHigh) return 0;
    FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
    int same = fa && fb;
    static char ba[1 << 14], bb[1 << 14];
    while (same) {
        const size_t na = fread(ba, 1, sizeof ba, fa), nb = fread(bb, 1, sizeof bb, fb);
        same = na == nb && !memcmp(ba, bb, na);
        if (!na) break;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return same;
}

// FOLDER (prop/) from the game's folder into the save folder: files it hasn't yet, and again each
// file whose bytes differ from the game's (a data update's ea3-config, another PCB ID, a cabinet's
// own settings put in the game's folder). Nothing writes in the save folder's prop/ after the copy:
// the game reads it, AVS2 copies prop/defaults into dev/nvram once (where the cabinet's settings are
// kept), and this loader changes ea3-config's services and IDs in memory only (2026-11-27: every
// file of two long-played save folders still had the game folder's bytes and dates). A file there
// that isn't in the game's folder stays. The files refreshed are added to `said` ("a, b")
static void copy_tree(const char *from_root, const char *folder, char *said, size_t said_size) {
    char pattern[MAX_PATH * 2];
    snprintf(pattern, sizeof pattern, "%s\\%s\\*", from_root, folder);
    CreateDirectoryA(folder, NULL);
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA(pattern, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(f.cFileName, ".") || !strcmp(f.cFileName, "..")) continue;
        char rel[MAX_PATH], from[MAX_PATH * 2];
        snprintf(rel, sizeof rel, "%s\\%s", folder, f.cFileName);
        snprintf(from, sizeof from, "%s\\%s", from_root, rel);
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            copy_tree(from_root, rel, said, said_size);
            continue;
        }
        const int there = GetFileAttributesA(rel) != INVALID_FILE_ATTRIBUTES;
        if (there && same_file(from, rel)) continue;
        if (there) SetFileAttributesA(rel, FILE_ATTRIBUTE_NORMAL);   // (a copy of a read-only file is read-only)
        if (!CopyFileA(from, rel, FALSE)) pc64_log("can't copy %s into the save folder (%lu)", from, GetLastError());
        else if (there) {
            const size_t l = strlen(said);
            snprintf(said + l, said_size - l, "%s%s", l ? ", " : "", rel);
        }
    } while (FindNextFileA(h, &f));
    FindClose(h);
}

// The loader's own folder (HIRAKU's DLLs beside it come before the game's modules\)
static void loader_folder(char *out, size_t n) {
    GetModuleFileNameA(NULL, out, (DWORD)n);
    char *slash = strrchr(out, '\\');
    if (slash) *slash = 0;
}

// A DLL Windows wouldn't load (its error just taken): when for a library it can't find (126), which
// ones, for which of the game's modules, and what installs them (runtime/pc/dllcheck.h)
static void say_missing(const char *dll, DWORD error, const char *modules) {
    if (error != ERROR_MOD_NOT_FOUND) return;
    char own[MAX_PATH], text[2048];
    loader_folder(own, sizeof own);
    const char *dirs[2] = {own, modules};
    if (hk_dll_missing_here(dirs, 2, dll, text, sizeof text)) pc64_log("%s", text);
}

// The game's DLL as a report needs it: where it is found, its size and a short hash
static void say_game_dll(const char *dll, const char *modules) {
    char own[MAX_PATH], path[MAX_PATH * 2], hex[17];
    unsigned long long size = 0;
    loader_folder(own, sizeof own);
    const char *dirs[2] = {own, modules};
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof path, "%s\\%s", dirs[i], dll);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
        if (hk_file_id(path, &size, hex)) pc64_log("%s: %llu bytes, SHA-1 %s...", dll, size, hex);
        return;
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: hiraku-pc64 CONTENTS [GAME.dll]\n");
        return 2;
    }
    // The timer at its finest from the start, and kept though the game's main window is hidden
    // (shell/wintimer.h): the sound's device clock and the wait between frames (pc64_nap) would
    // else end on 15.6 ms ticks until the game asked for finer itself
    const int full = hk_win_full_speed();
    const unsigned long timer = hk_win_timer(5000);
    pc64_log("the timer: %.1f ms%s", timer / 1e4,
             full == 2 ? ", kept whatever the windows show" : full ? ", the speed kept whatever the windows show" : "");
    const char *game_dll = argc > 2 ? argv[2] : "popn.dll";
    const char *dll_base = strrchr(game_dll, '\\');
    g_iidx_game = !_stricmp(dll_base ? dll_base + 1 : game_dll, "bm2dx.dll");
    char contents[MAX_PATH], modules[MAX_PATH + 16];
    GetFullPathNameA(argv[1], sizeof contents, contents, NULL);
    snprintf(modules, sizeof modules, "%s\\modules", contents);
    if (GetFileAttributesA(modules) == INVALID_FILE_ATTRIBUTES) {
        pc64_log("no %s: not the game's folder", modules);
        return 2;
    }
    SetDllDirectoryA(modules);
    // HK_PC64_DATA_ROOT: the data from another contents folder (only read), the program from CONTENTS
    char data_root[MAX_PATH];
    const char *other_data = getenv("HK_PC64_DATA_ROOT");
    snprintf(data_root, sizeof data_root, "%s", contents);
    if (other_data && *other_data) {
        GetFullPathNameA(other_data, sizeof data_root, data_root, NULL);
        if (GetFileAttributesA(data_root) == INVALID_FILE_ATTRIBUTES) {
            pc64_log("no %s: the data's folder isn't there", data_root);
            return 2;
        }
        pc64_log("the program from %s, the data from %s", contents, data_root);
    }
    const int data_apart = _stricmp(data_root, contents) != 0;
    // HK_PC64_SAVE: the run in that folder, the game's own only read (files.c)
    const char *save = getenv("HK_PC64_SAVE");
    if (save) {
        CreateDirectoryA(save, NULL);
        if (!SetCurrentDirectoryA(save)) {
            pc64_log("can't use %s as the save folder", save);
            return 2;
        }
        char refreshed[1024] = "";
        copy_tree(contents, "prop", refreshed, sizeof refreshed);
        if (refreshed[0]) pc64_log("the game's folder's prop changed: refreshed in the save folder: %s", refreshed);
    } else if (!SetCurrentDirectoryA(contents)) {
        pc64_log("can't run in %s", contents);
        return 2;
    }
    CreateDirectoryA("dev", NULL);
    CreateDirectoryA("dev\\nvram", NULL);
    CreateDirectoryA("dev\\raw", NULL);
    pc64_faults_install();

    HMODULE core = LoadLibraryA("avs2-core.dll"), ea3 = core ? LoadLibraryA("avs2-ea3.dll") : NULL;
    if (!core || !ea3) {
        const DWORD error = GetLastError();
        pc64_log("AVS2 didn't load from %s (%lu)", modules, error);
        say_missing(core ? "avs2-ea3.dll" : "avs2-core.dll", error, modules);
        return 2;
    }
    avs_boot = need(core, "avs2-core", "XCgsqzn0000129");
    property_create = need(core, "avs2-core", "XCgsqzn0000090");
    property_insert_read = need(core, "avs2-core", "XCgsqzn0000094");
    property_read_query_memsize = need(core, "avs2-core", "XCgsqzn00000b0");
    property_search = need(core, "avs2-core", "XCgsqzn00000a1");
    property_node_create = need(core, "avs2-core", "XCgsqzn00000a2");
    property_node_remove = need(core, "avs2-core", "XCgsqzn00000a3");
    property_node_refer = need(core, "avs2-core", "XCgsqzn00000af");
    std_setenv = need(core, "avs2-core", "XCgsqzn00000d4");
    avs_fs_copy = need(core, "avs2-core", "XCgsqzn0000065");
    avs_fs_lstat = need(core, "avs2-core", "XCgsqzn0000063");
    ea3_boot = need(ea3, "avs2-ea3", "XEmdwapa000024");
    pc64_net_install(core);

    // AVS2: Japan's time, the PC's own clock (not e-AMUSEMENT's), its log here
    prop_t config = read_property_file("prop\\avs-config.xml", 0x10000);
    node_t root = property_search(config, NULL, "/config");
    drop(config, root, "/time/gmt_offset");
    property_node_create(config, root, NODE_S32, "/time/gmt_offset", 9 * 3600);
    drop(config, root, "/sntp/ea_on");
    property_node_create(config, root, NODE_BOOL, "/sntp/ea_on", 0);
    drop(config, root, "/log/level");
    property_node_create(config, root, NODE_STR, "/log/level", "misc");
    local_mounts(config);
    const size_t heap = 0x20000000;   // spice2x's for this cabinet
    pc64_clock_before_boot();   // clock.c: whether the backup's store is there before AVS2 mounts it
    avs_boot(root, malloc(heap), heap, NULL, (void *)avs_log, NULL);

    // The cabinet's settings start as its defaults
    char st[512];
    static const char *defaults[] = {"ea3-config.xml", "coin.xml", "eacoin.xml"};
    for (int i = 0; i < 3; i++) {
        char from[64], to[64];
        snprintf(from, sizeof from, "/prop/defaults/%s", defaults[i]);
        snprintf(to, sizeof to, "/dev/nvram/%s", defaults[i]);
        if (avs_fs_lstat(to, st) <= 0) avs_fs_copy(from, to);
    }

    // A 64-bit PC IIDX reads its own switches with getenv at its I/O and sound boot (its DLL's
    // strings CONNECT_CAMERA, SOUND_OUTPUT_DEVICE, CONNECT_IO, CONNECT_ICCA): camera off takes its
    // own dummy-camera path, and WASAPI is the sound path runtime/pc64/sound.c answers. CONNECT_IO
    // and CONNECT_ICCA are left alone: the board and the reader stay "connected", answered by the
    // stand-ins. Set before the game's DLL is loaded, for this game only
    // HK_PC64_CAMERA=1 (hiraku-pc's --cameras): the cabinet's two cameras are there, the game's own
    // camera path is left on. Its boot then waits for both and stops with its I/O error when one is
    // missing, as on the cabinet: only for a cabinet that has them
    if (pc64_game_is_iidx()) {
        const char *cam = getenv("HK_PC64_CAMERA");
        const int cameras = cam && *cam == '1';
        if (!cameras) SetEnvironmentVariableA("CONNECT_CAMERA", "0");
        SetEnvironmentVariableA("SOUND_OUTPUT_DEVICE", "wasapi");
        pc64_log("a 64-bit PC IIDX: its switches set for this run: %sSOUND_OUTPUT_DEVICE=wasapi%s", cameras ? "" : "CONNECT_CAMERA=0, ",
                 cameras ? "; its cameras left on (--cameras): the game looks for the cabinet's two" : "");
    }
    say_game_dll(game_dll, modules);
    HMODULE game = LoadLibraryA(game_dll);
    if (!game) {
        const DWORD error = GetLastError();
        pc64_log("%s didn't load (%lu)", game_dll, error);
        say_missing(game_dll, error, modules);
        return 2;
    }
    pc64_files_install(game, save || data_apart ? data_root : NULL, contents);
    pc64_fonts_install(game);   // fonts.c: the game's own fonts found on a Windows that isn't Japanese
    pc64_glyphs_install(game);   // glyphs.c: the mods' fallback faces for letters the game's lack (none: nothing hooked)
    if (pc64_game_is_iidx()) pc64_clock_install(game);   // a 64-bit PC IIDX's clock record, first-boot TEST (clock.c)
    pc64_display_install(game);
    if (pc64_game_is_iidx()) pc64_afp_names_install();   // the music select's picture names (display.c)
    if (pc64_game_is_iidx()) pc64_board_iidx_install(game);   // a 64-bit PC IIDX's board (board_iidx.c)
    else pc64_board_install(game);
    pc64_touch_install(game);
    pc64_monitor_install(game);   // link.c: the monitor check's meter clock (a 64-bit PC IIDX; =real keeps the real-time one)
    pc64_sound_install(game);
    crt_loads_install(game);   // the game DLL's C runtime's helper DLLs, kept from Wine's loader lock (above)
    pc64_trace_install(game);
    pc64_peek_install(game);
    pc64_trace_d3dx_install(game);
    pc64_crt_install(game);
    pc64_songs_install(game);
    pc64_patches_install(game);
    pc64_texts_install(game);   // texts.c: the mods' longer texts moved (the others are patches)
    pc64_hooks_install(game);   // hooks.c: the mods' [[hook]]s and game scripts (none: nothing added), after their patches
    pc64_inspect_install(game);
    pc64_waits_install(game);   // waits.c: the game's own frame limiter off; the wait accounting when the frame log is on
    pc64_netlog_install(core, game);
    int (*entry_init)(char *, node_t) = need(game, game_dll, "dll_entry_init");
    int (*entry_main)(void) = need(game, game_dll, "dll_entry_main");

    // ea3: the IDs the cabinet's bootstrap sets in AVS2's environment (spice2x's ea3.cpp)
    prop_t e = read_property_file("prop\\ea3-config.xml", 0x40000);
    char model[8], dest[4], spec[4], rev[4], ext[16], pcbid[32], softid[32], hardid[32], account[32];
    text(e, "/ea3/soft/model", model, sizeof model);
    text(e, "/ea3/soft/dest", dest, sizeof dest);
    text(e, "/ea3/soft/spec", spec, sizeof spec);
    text(e, "/ea3/soft/rev", rev, sizeof rev);
    text(e, "/ea3/soft/ext", ext, sizeof ext);
    text(e, "/ea3/id/pcbid", pcbid, sizeof pcbid);
    text(e, "/ea3/id/softid", softid, sizeof softid);
    text(e, "/ea3/id/hardid", hardid, sizeof hardid);
    text(e, "/ea3/id/accountid", account, sizeof account);
    // HK_PC64_PCBID: the cabinet's own PCB ID (20 hex digits: hiraku-pc's -p) in place of ea3-config's,
    // in the config itself: ea3_boot takes the calls' PCB ID (srcid) and sets system_id again from
    // /ea3/id/pcbid, so the environment alone wasn't enough (the calls went out as ea3-config's).
    // Without it, ea3-config's own, as before
    const char *own_id = getenv("HK_PC64_PCBID");
    if (own_id && strlen(own_id) == 20 && strspn(own_id, "0123456789ABCDEFabcdef") == 20) {
        snprintf(pcbid, sizeof pcbid, "%s", own_id);
        node_t id = property_search(e, NULL, "/ea3/id");
        if (id) {
            drop(e, id, "pcbid");
            property_node_create(e, id, NODE_STR, "pcbid", pcbid);
        } else
            property_node_create(e, NULL, NODE_STR, "/ea3/id/pcbid", pcbid);
        pc64_log("PCB ID: the cabinet's own (hiraku-pc's -p) in place of ea3-config's");   // (never the ID itself)
    }
    // HK_PC64_MARKET: the cabinet's market (dest: J Japan, A Asia, K Korea, U the USA) in place of
    // ea3-config's. The game writes a mark of its market (dev/raw/X.dest) at its first start and
    // won't start as another while one is there (dll_entry_init): the others' put aside
    // (X.dest.hiraku) and the market's own back if it was, for the market in use (so the
    // setting can change, and go back to the data's)
    const char *market = getenv("HK_PC64_MARKET");
    if (market && market[0] && !market[1] && strchr("JAKU", market[0])) {
        dest[0] = market[0], dest[1] = 0;
        node_t soft = property_search(e, NULL, "/ea3/soft");
        drop(e, soft, "dest");
        property_node_create(e, soft, NODE_STR, "dest", dest);
        pc64_log("market %s (HIRAKU's setting)", dest);
    }
    // HK_PC64_SOFT: the program's own soft ID, MODEL:DEST:SPEC:REV:EXT (machine.txt's soft=: an
    // update's, whose prop has no ea3-config of its own, only its bootstrap's codes): its spec, rev
    // and release date code in place of ea3-config's, in the config as the calls send them (the
    // model is the same; the market is HK_PC64_MARKET's)
    const char *own_soft = getenv("HK_PC64_SOFT");
    char s_model[8] = "", s_dest[4] = "", s_spec[4] = "", s_rev[4] = "", s_ext[16] = "";
    if (own_soft && sscanf(own_soft, "%7[^:]:%3[^:]:%3[^:]:%3[^:]:%15s", s_model, s_dest, s_spec, s_rev, s_ext) == 5 &&
        !strcmp(s_model, model) && strlen(s_ext) == 10 && strspn(s_ext, "0123456789") == 10) {
        node_t soft = property_search(e, NULL, "/ea3/soft");
        const struct { char *mine; size_t size; const char *own, *name; } parts[] = {
            {spec, sizeof spec, s_spec, "spec"}, {rev, sizeof rev, s_rev, "rev"}, {ext, sizeof ext, s_ext, "ext"}};
        for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
            snprintf(parts[i].mine, parts[i].size, "%s", parts[i].own);
            drop(e, soft, parts[i].name);
            property_node_create(e, soft, NODE_STR, parts[i].name, parts[i].mine);
        }
        pc64_log("soft ID %s:%s:%s:%s:%s (the program's own, machine.txt's soft=)", model, dest, spec, rev, ext);
    }
    if (dest[0] && !dest[1] && strchr("JAKU", dest[0]))
        for (const char *c = "jaku"; *c; c++) {
            char mark[32], aside[40];
            snprintf(mark, sizeof mark, "dev\\raw\\%c.dest", *c);
            snprintf(aside, sizeof aside, "%s.hiraku", mark);
            const int ours = *c == (char)(dest[0] - 'A' + 'a');
            if (ours && GetFileAttributesA(mark) == INVALID_FILE_ATTRIBUTES) MoveFileA(aside, mark);
            else if (!ours && GetFileAttributesA(mark) != INVALID_FILE_ATTRIBUTES) {
                DeleteFileA(aside);
                if (MoveFileA(mark, aside)) pc64_log("market %s: the cabinet's mark of %c set aside", dest, *c - 'a' + 'A');
            }
        }
    if (!hardid[0]) property_node_create(e, NULL, NODE_STR, "/ea3/id/hardid", strcpy(hardid, "0100DEADBEEF"));
    if (!account[0]) property_node_create(e, NULL, NODE_STR, "/ea3/id/accountid", strcpy(account, "012018008135"));
    char security[32], soft_id[64], init_code[64];
    snprintf(security, sizeof security, "G*%s%s%s%s", model, dest, spec, rev);
    snprintf(soft_id, sizeof soft_id, "%s:%s:%s:%s:%s", model, dest, spec, rev, ext);
    snprintf(init_code, sizeof init_code, "%s%s%s%s%s", model, dest, spec, rev, ext);
    std_setenv("/env/boot/build", "HIRAKU");
    std_setenv("/env/boot/version", "HIRAKU");
    std_setenv("/env/boot/tag", "HIRAKU");
    std_setenv("/env/profile/security_code", security);
    std_setenv("/env/profile/secplug_b_security_code", security);
    std_setenv("/env/profile/system_id", pcbid);
    std_setenv("/env/profile/hardware_id", hardid);
    std_setenv("/env/profile/license_id", softid);
    std_setenv("/env/profile/software_id", softid);
    std_setenv("/env/profile/account_id", account);
    std_setenv("/env/profile/soft_id_code", soft_id);

    // dll_entry_init(the soft ID, its app-config's /param: an empty one)
    static const char app_config[] = "<?xml version=\"1.0\"?><param></param>";
    FILE *app = tmpfile();
    fwrite(app_config, 1, sizeof app_config - 1, app);
    rewind(app);
    prop_t param = read_property(app, "app-config", 0x1000);
    fclose(app);
    pc64_hang_watch_start();   // log.c: HK_PC64_HANG_WATCH (tests)
    g_crt_span = 1;
    const int init_r = entry_init(init_code, property_search(param, NULL, "/param"));
    g_crt_span = 0;
    pc64_hang_watch_end();
    crt_loads_check();
    pc64_log("%s: dll_entry_init(%s) -> %d", game_dll, init_code, init_r);
    if (!init_r) {
        pc64_log("dll_entry_init failed (returned %d): the game refuses to start", init_r);
        return 2;
    }
    char from_pc[64];
    const char *url = getenv("HK_PC64_EA");
    if (!url && getenv("HK_PC_EA")) {   // hiraku-pc's server, a.b.c.d:port
        snprintf(from_pc, sizeof from_pc, "http://%s/", getenv("HK_PC_EA"));
        url = from_pc;
    }
    if (url) {
        node_t network = property_search(e, NULL, "/ea3/network");
        if (network) {
            drop(e, network, "services");
            property_node_create(e, network, NODE_STR, "services", url);
        } else   // (a config without the node: made, so no default of the library's is used)
            property_node_create(e, NULL, NODE_STR, "/ea3/network/services", url);
        pc64_log("e-AMUSEMENT at %s", url);
    }
    ea3_boot(property_search(e, NULL, "/ea3"));
    pc64_script_start();
    const DWORD main_at = GetTickCount();
    int r = entry_main();
    pc64_hooks_exit();   // (the mods' kept stores written now: hooks.c)
    unsigned long miss_err = 0;
    const char *miss = pc64_files_last_miss(&miss_err);
    // a game that stopped within its first minute: each time that was a file missing from its data (the
    // VM); later (a quit from its own menu) an old miss would be no reason
    if (!r && miss && GetTickCount() - main_at < 60000)
        pc64_log("dll_entry_main -> 0: the game stopped; the last of its data files it couldn't open: %s (error %lx)", miss, miss_err);
    else pc64_log("dll_entry_main -> %d", r);
    pc64_last_word_again();
    pc64_frame_log_exit();   // HK_PC64_FRAME_LOG: the exit line and the thread table (link.c)
    return r;
}
