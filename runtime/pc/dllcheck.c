// SPDX-License-Identifier: GPL-3.0-or-later
// The libraries a game DLL needs that Windows can't find, and the DLL's size and hash (dllcheck.h)
#include "dllcheck.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t u16(const uint8_t *d, size_t n, size_t o) { return o + 2 <= n ? (uint32_t)(d[o] | d[o + 1] << 8) : 0u; }
static uint32_t u32(const uint8_t *d, size_t n, size_t o) { return o + 4 <= n ? u16(d, n, o) | u16(d, n, o + 2) << 16 : 0u; }

int hk_pe_imports(const uint8_t *d, size_t n, void (*each)(const char *, void *), void *ctx, int *pe64) {
    if (u16(d, n, 0) != 0x5a4d) return 0;
    const size_t nt = u32(d, n, 0x3c), opt = nt + 24;
    if (nt >= n || u32(d, n, nt) != 0x4550) return 0;
    const int wide = u16(d, n, opt) == 0x20b;
    if (pe64) *pe64 = wide;
    const size_t dirs = opt + (wide ? 112 : 96), sections = opt + u16(d, n, nt + 20);
    const uint32_t imports = u32(d, n, dirs + 8), count = u16(d, n, nt + 6);
    if (!imports) return 1;
    // a virtual address's place in the file (0: in no section)
#define OFFSET(rva, out)                                                                              \
    do {                                                                                              \
        out = 0;                                                                                      \
        for (uint32_t i_ = 0; i_ < count; i_++) {                                                     \
            const size_t s_ = sections + 40 * (size_t)i_;                                             \
            const uint32_t va_ = u32(d, n, s_ + 12), raw_ = u32(d, n, s_ + 16), vs_ = u32(d, n, s_ + 8); \
            const uint32_t size_ = vs_ > raw_ ? vs_ : raw_;                                           \
            if ((rva) >= va_ && (rva) - va_ < size_) {                                                \
                out = (size_t)((rva) - va_) + u32(d, n, s_ + 20);                                     \
                break;                                                                                \
            }                                                                                         \
        }                                                                                             \
    } while (0)
    size_t e;
    OFFSET(imports, e);
    for (int k = 0; e && e + 20 <= n && u32(d, n, e + 12) && k < 4096; e += 20, k++) {
        size_t at;
        OFFSET(u32(d, n, e + 12), at);
        char name[260];
        size_t len = 0;
        while (at && at < n && d[at] && len < sizeof name - 1) name[len++] = (char)d[at++];
        name[len] = 0;
        if (len) each(name, ctx);
    }
#undef OFFSET
    return 1;
}

// ---- what installs a library ----
static int starts(const char *low, const char *prefix) { return !strncmp(low, prefix, strlen(prefix)); }
static int number_after(const char *low, const char *prefix) {   // "d3dcompiler_43" -> 43; -1 when not a number
    if (!starts(low, prefix)) return -1;
    const char *p = low + strlen(prefix);
    if (!isdigit((unsigned char)*p)) return -1;
    int v = 0;
    while (isdigit((unsigned char)*p)) v = v * 10 + (*p++ - '0');
    return *p ? -1 : v;
}

const char *hk_dll_installer(const char *name, int pe64) {
    char low[64];
    size_t n = 0;
    for (; name[n] && n < sizeof low - 1; n++) low[n] = (char)tolower((unsigned char)name[n]);
    low[n] = 0;
    if (n > 4 && !strcmp(low + n - 4, ".dll")) low[n - 4] = 0;
    // Microsoft's C and C++ runtimes, by their Visual C++ version
    static const struct { const char *year, *names[6]; } VC[] = {
        {"2005", {"msvcr80", "msvcp80", "mfc80", "vcomp80", NULL}},
        {"2008", {"msvcr90", "msvcp90", "mfc90", "vcomp90", NULL}},
        {"2010", {"msvcr100", "msvcp100", "mfc100", "vcomp100", NULL}},
        {"2012", {"msvcr110", "msvcp110", "mfc110", "vcomp110", "vccorlib110", NULL}},
        {"2013", {"msvcr120", "msvcp120", "mfc120", "vcomp120", "vccorlib120", NULL}},
        {"2015-2022", {"vcruntime140", "msvcp140", "mfc140", "vcomp140", "vccorlib140", "concrt140"}},
    };
    static const char *const VC_X64[] = {"the Microsoft Visual C++ 2005 Redistributable (x64)",
                                         "the Microsoft Visual C++ 2008 Redistributable (x64)",
                                         "the Microsoft Visual C++ 2010 Redistributable (x64)",
                                         "the Microsoft Visual C++ 2012 Redistributable (x64)",
                                         "the Microsoft Visual C++ 2013 Redistributable (x64)",
                                         "the Microsoft Visual C++ 2015-2022 Redistributable (x64)"};
    static const char *const VC_X86[] = {"the Microsoft Visual C++ 2005 Redistributable (x86)",
                                         "the Microsoft Visual C++ 2008 Redistributable (x86)",
                                         "the Microsoft Visual C++ 2010 Redistributable (x86)",
                                         "the Microsoft Visual C++ 2012 Redistributable (x86)",
                                         "the Microsoft Visual C++ 2013 Redistributable (x86)",
                                         "the Microsoft Visual C++ 2015-2022 Redistributable (x86)"};
    for (size_t v = 0; v < sizeof VC / sizeof *VC; v++)
        for (int i = 0; i < 6 && VC[v].names[i]; i++) {
            const char *b = VC[v].names[i];
            const size_t bl = strlen(b);
            // the name, or it with a suffix of its own family (msvcp140_1, mfc140u, vcruntime140_1)
            if (!strncmp(low, b, bl) && (!low[bl] || low[bl] == '_' || ((!strncmp(b, "mfc", 3)) && (low[bl] == 'u' || low[bl] == 'd'))))
                return pe64 ? VC_X64[v] : VC_X86[v];
        }
    // DirectX's June 2010 redistributable (both sizes in one): the parts Windows itself doesn't carry
    static const char DX[] = "the DirectX End-User Runtime (June 2010)";
    int k;
    if (starts(low, "d3dx9_") || starts(low, "d3dx10") || starts(low, "d3dx11_") || starts(low, "x3daudio1_") || starts(low, "xapofx1_") ||
        starts(low, "d3dcsx_"))
        return DX;
    if ((k = number_after(low, "d3dcompiler_")) >= 33 && k <= 43) return DX;
    if ((k = number_after(low, "xaudio2_")) >= 0 && k <= 7) return DX;
    if (!strcmp(low, "xinput1_1") || !strcmp(low, "xinput1_2") || !strcmp(low, "xinput1_3")) return DX;
    return NULL;
}

// A library Windows or a graphics driver brings (not the game's own when missing): named only
static int system_kind(const char *name) {
    char low[64];
    size_t n = 0;
    for (; name[n] && n < sizeof low - 1; n++) low[n] = (char)tolower((unsigned char)name[n]);
    low[n] = 0;
    static const char *const SYS[] = {"vulkan", "opengl", "nv", "amd", "ati", "ig", "d3d", "dxgi", "dxva", "xinput", "xaudio", "x3daudio",
                                      "mf", "msvc", "ucrt", "vcruntime", "concrt", "vcomp", "mfc", "api-ms-", "ext-ms-", "nvcuda"};
    for (size_t i = 0; i < sizeof SYS / sizeof *SYS; i++)
        if (starts(low, SYS[i])) return 1;
    return 0;
}

// ---- the walk ----
enum { MODS = 128, SEEN = 512, MISSING = 32, NEEDERS = 240 };
struct walk {
    char seen[SEEN][64];   // every name met, lower case
    int nseen;
    char todo[MODS][64];   // the game's folders' DLLs still to read, in the order met
    int head, ntodo;
    struct { char name[64], needers[NEEDERS]; int pe64; } missing[MISSING];
    int nmissing;
    char names[256][64];   // one file's imports
    int nnames;
};

static void lower(char *to, const char *s, size_t n) {
    size_t i = 0;
    for (; s[i] && i < n - 1; i++) to[i] = (char)tolower((unsigned char)s[i]);
    to[i] = 0;
}
static int seen_before(struct walk *w, const char *name) {   // 1: met already; else noted
    char low[64];
    lower(low, name, sizeof low);
    for (int i = 0; i < w->nseen; i++)
        if (!strcmp(w->seen[i], low)) return 1;
    if (w->nseen < SEEN) snprintf(w->seen[w->nseen++], sizeof w->seen[0], "%s", low);
    return 0;
}
static void one_import(const char *name, void *ctx) {
    struct walk *w = ctx;
    if (w->nnames < 256) snprintf(w->names[w->nnames++], sizeof w->names[0], "%s", name);
}
static int in_dirs(const struct hk_dll_finder *f, const char *const *dirs, int n, const char *name) {   // its folder's index, or -1
    for (int i = 0; i < n; i++)
        if (dirs[i] && f->exists(dirs[i], name, f->ctx)) return i;
    return -1;
}
static void add_missing(struct walk *w, const char *name, const char *needer, int pe64) {
    char low[64], other[64];
    lower(low, name, sizeof low);
    for (int i = 0; i < w->nmissing; i++) {
        lower(other, w->missing[i].name, sizeof other);
        if (!strcmp(low, other)) {
            if (needer) {
                const size_t l = strlen(w->missing[i].needers);
                if (l + strlen(needer) + 3 < NEEDERS) snprintf(w->missing[i].needers + l, NEEDERS - l, "%s%s", l ? ", " : "", needer);
            }
            return;
        }
    }
    if (w->nmissing >= MISSING) return;
    snprintf(w->missing[w->nmissing].name, sizeof w->missing[0].name, "%s", name);
    snprintf(w->missing[w->nmissing].needers, NEEDERS, "%s", needer ? needer : "");
    w->missing[w->nmissing++].pe64 = pe64;
}
// "A", "A and B", "A, B and C": item i of n
static void join(char *out, size_t size, const char *item, int i, int n) {
    const size_t l = strlen(out);
    snprintf(out + l, size > l ? size - l : 0, "%s%s", i == 0 ? "" : i == n - 1 ? " and " : ", ", item);
}

int hk_dll_missing(const struct hk_dll_finder *f, const char *start, char *out, size_t out_size) {
    struct walk *w = calloc(1, sizeof *w);
    if (out_size) out[0] = 0;
    if (!w) return 0;
    seen_before(w, start);
    if (in_dirs(f, f->dirs, f->ndirs, start) < 0) add_missing(w, start, NULL, 1);
    else snprintf(w->todo[w->ntodo++], sizeof w->todo[0], "%s", start);
    while (w->head < w->ntodo) {
        char file[64];
        snprintf(file, sizeof file, "%s", w->todo[w->head++]);
        const int at = in_dirs(f, f->dirs, f->ndirs, file);
        uint8_t *data = NULL;
        size_t size = 0;
        int pe64 = 1;
        if (at < 0 || !f->read(f->dirs[at], file, &data, &size, f->ctx)) continue;
        w->nnames = 0;
        const int pe = hk_pe_imports(data, size, one_import, w, &pe64);
        free(data);
        if (!pe) continue;
        for (int i = 0; i < w->nnames; i++) {
            const char *name = w->names[i];
            char low[64];
            lower(low, name, sizeof low);
            if (starts(low, "api-ms-") || starts(low, "ext-ms-")) continue;
            if (seen_before(w, name)) {   // (a second module needing one already missing: named too)
                for (int m = 0; m < w->nmissing; m++) {
                    char other[64];
                    lower(other, w->missing[m].name, sizeof other);
                    if (!strcmp(other, low)) add_missing(w, name, file, pe64);
                }
                continue;
            }
            if (in_dirs(f, f->dirs, f->ndirs, name) >= 0) {
                if (w->ntodo < MODS) {
                    char *to = w->todo[w->ntodo++];
                    size_t k = 0;
                    for (; name[k] && k < sizeof w->todo[0] - 1; k++) to[k] = name[k];
                    to[k] = 0;
                }
            } else if (in_dirs(f, f->system, f->nsystem, name) < 0)
                add_missing(w, name, file, pe64);
        }
    }
    const int n = w->nmissing;
    if (n && out_size) {
        snprintf(out, out_size, "Windows can't find ");
        for (int i = 0; i < n; i++) {
            char item[64 + NEEDERS + 16];
            if (w->missing[i].needers[0]) snprintf(item, sizeof item, "%s (for %s)", w->missing[i].name, w->missing[i].needers);
            else snprintf(item, sizeof item, "%s", w->missing[i].name);
            join(out, out_size, item, i, n);
        }
        // the installers, each once, in the order of the libraries
        const char *inst[MISSING];
        int ninst = 0;
        for (int i = 0; i < n; i++) {
            const char *s = hk_dll_installer(w->missing[i].name, w->missing[i].pe64);
            int again = 0;
            for (int j = 0; j < ninst; j++) again |= inst[j] == s;
            if (s && !again) inst[ninst++] = s;
        }
        if (ninst) {
            const size_t l = strlen(out);
            snprintf(out + l, out_size > l ? out_size - l : 0, ": the game needs ");
            for (int i = 0; i < ninst; i++) join(out, out_size, inst[i], i, ninst);
        }
        // the game's own libraries (needed by its modules, no installer's, no Windows' or a driver's
        // name): its modules folder lacks them, an incomplete copy of the game
        int own[MISSING], nown = 0;
        for (int i = 0; i < n; i++)
            if (w->missing[i].needers[0] && !hk_dll_installer(w->missing[i].name, 1) && !system_kind(w->missing[i].name)) own[nown++] = i;
        if (nown) {
            size_t l = strlen(out);
            snprintf(out + l, out_size > l ? out_size - l : 0, "%s", ninst ? "; " : ": ");
            for (int k = 0; k < nown; k++) join(out, out_size, w->missing[own[k]].name, k, nown);
            l = strlen(out);
            snprintf(out + l, out_size > l ? out_size - l : 0, nown == 1 ? " is the game's own, not Windows': the game's modules folder lacks it"
                                                                          : " are the game's own, not Windows': the game's modules folder lacks them");
        }
    }
    free(w);
    return n;
}

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>

static int win_exists(const char *dir, const char *name, void *ctx) {
    (void)ctx;
    char p[MAX_PATH * 2];
    snprintf(p, sizeof p, "%s\\%s", dir, name);
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
static int win_read(const char *dir, const char *name, uint8_t **data, size_t *size, void *ctx) {
    (void)ctx;
    char p[MAX_PATH * 2];
    snprintf(p, sizeof p, "%s\\%s", dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    rewind(f);
    *data = n > 0 ? malloc((size_t)n) : NULL;
    *size = *data ? fread(*data, 1, (size_t)n, f) : 0;
    fclose(f);
    return *data != NULL;
}

int hk_dll_missing_here(const char *const *dirs, int ndirs, const char *start, char *out, size_t out_size) {
    static char sys[MAX_PATH], win[MAX_PATH];
    struct hk_dll_finder f = {{0}, 0, {0}, 0, win_exists, win_read, NULL};
    for (int i = 0; i < ndirs && i < 4; i++) f.dirs[f.ndirs++] = dirs[i];
    if (GetSystemDirectoryA(sys, MAX_PATH)) f.system[f.nsystem++] = sys;   // (a 32-bit program: SysWOW64, by Windows' redirection)
    if (GetWindowsDirectoryA(win, MAX_PATH)) f.system[f.nsystem++] = win;
    return hk_dll_missing(&f, start, out, out_size);
}

int hk_file_id(const char *path, unsigned long long *size, char hex16[17]) {
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    int ok = CryptAcquireContextA(&prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT) && CryptCreateHash(prov, CALG_SHA1, 0, 0, &hash);
    unsigned long long total = 0;
    static BYTE buf[1 << 16];
    DWORD got = 0;
    while (ok && ReadFile(h, buf, sizeof buf, &got, NULL) && got) {
        ok = CryptHashData(hash, buf, got, 0);
        total += got;
    }
    BYTE sum[20];
    DWORD len = sizeof sum;
    ok = ok && CryptGetHashParam(hash, HP_HASHVAL, sum, &len, 0) && len == 20;
    if (hash) CryptDestroyHash(hash);
    if (prov) CryptReleaseContext(prov, 0);
    CloseHandle(h);
    if (!ok) return 0;
    *size = total;
    for (int i = 0; i < 8; i++) snprintf(hex16 + 2 * i, 3, "%02x", sum[i]);
    return 1;
}
#endif
