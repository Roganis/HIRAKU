// SPDX-License-Identifier: GPL-3.0-or-later
// The libraries a game DLL needs that Windows can't find (runtime/pc/dllcheck.h), on made-up PE
// files in a made-up set of folders: the game's DLL importing a module of its folder, a DirectX
// part and Windows' own DLLs; the modules importing the Visual C++ 2010 runtime; an API set; a
// 32-bit game; the game's DLL itself not there; a file that isn't a PE file
#include "dllcheck.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static int checks, failed;
#define CHECK(c)                                                                     \
    do {                                                                             \
        checks++;                                                                    \
        if (!(c)) failed++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
    } while (0)
#define SAME(got, want)                                                                                 \
    do {                                                                                                \
        checks++;                                                                                       \
        if (strcmp(got, want)) failed++, fprintf(stderr, "%s:%d:\n  got  %s\n  want %s\n", __FILE__, __LINE__, got, want); \
    } while (0)

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v), put16(p + 2, v >> 16); }

// A PE file (PE32+ when wide) whose import table names `names` (NULL-ended): one section at RVA
// 0x2000, file offset 0x400, holding the descriptors and then the names
static uint8_t *make_pe(int wide, const char *const *names, size_t *size) {
    enum { RAW = 0x400, RVA = 0x2000, LEN = 0x1000 };
    uint8_t *f = calloc(1, RAW + LEN);
    f[0] = 'M', f[1] = 'Z';
    put32(f + 0x3c, 0x80);
    uint8_t *pe = f + 0x80, *opt = pe + 24;
    memcpy(pe, "PE\0\0", 4);
    put16(pe + 6, 1);                                // one section
    const uint32_t opt_size = wide ? 240 : 224;
    put16(pe + 20, opt_size);
    put16(pe + 22, 0x2000);                          // a DLL
    put16(opt, wide ? 0x20b : 0x10b);
    uint8_t *dirs = opt + (wide ? 112 : 96);
    put32(dirs + 8, RVA);                            // the import table
    uint8_t *sec = opt + opt_size;
    memcpy(sec, ".idata", 6);
    put32(sec + 8, LEN), put32(sec + 12, RVA), put32(sec + 16, LEN), put32(sec + 20, RAW);
    int n = 0;
    while (names[n]) n++;
    uint32_t text = (uint32_t)(n + 1) * 20;          // (the descriptors, the last all zero)
    for (int i = 0; i < n; i++) {
        put32(f + RAW + 20 * i + 12, RVA + text);
        strcpy((char *)f + RAW + text, names[i]);
        text += (uint32_t)strlen(names[i]) + 1;
    }
    *size = RAW + LEN;
    return f;
}

// The made-up folders: files by folder and name, PE files or not
struct file {
    const char *dir, *name;
    int wide;
    const char *imports[8];
    int not_pe;
};
#define PE(dir, name, wide, ...) {dir, name, wide, {__VA_ARGS__}, 0}
#define END {0, 0, 0, {0}, 0}
static const struct file *g_files;
static int exists(const char *dir, const char *name, void *ctx) {
    (void)ctx;
    for (const struct file *f = g_files; f->dir; f++)
        if (!strcmp(f->dir, dir) && !strcasecmp(f->name, name)) return 1;
    return 0;
}
static int read_file(const char *dir, const char *name, uint8_t **data, size_t *size, void *ctx) {
    (void)ctx;
    for (const struct file *f = g_files; f->dir; f++)
        if (!strcmp(f->dir, dir) && !strcasecmp(f->name, name)) {
            if (f->not_pe) {
                *data = (uint8_t *)strdup("not a program");
                *size = 13;
            } else *data = make_pe(f->wide, f->imports, size);
            return 1;
        }
    return 0;
}
static int run(const struct file *files, const char *start, char *out, size_t n) {
    g_files = files;
    struct hk_dll_finder f = {{"loader", "modules"}, 2, {"system32", "windows"}, 2, exists, read_file, NULL};
    return hk_dll_missing(&f, start, out, n);
}

static void each_name(const char *name, void *ctx) {
    char *all = ctx;
    strcat(all, name), strcat(all, ";");
}

int main(void) {
    char out[2048];
    // the import table itself, both kinds
    {
        const char *names[] = {"KERNEL32.dll", "afp-core.dll", "d3dx9_43.dll", NULL};
        size_t size;
        uint8_t *pe = make_pe(1, names, &size);
        char all[256] = "";
        int wide = -1;
        CHECK(hk_pe_imports(pe, size, each_name, all, &wide) == 1);
        CHECK(wide == 1);
        SAME(all, "KERNEL32.dll;afp-core.dll;d3dx9_43.dll;");
        free(pe);
        pe = make_pe(0, names, &size);
        all[0] = 0;
        CHECK(hk_pe_imports(pe, size, each_name, all, &wide) == 1 && wide == 0);
        SAME(all, "KERNEL32.dll;afp-core.dll;d3dx9_43.dll;");
        CHECK(hk_pe_imports(pe, 0x82, each_name, all, &wide) == 0);   // cut short: no whole PE signature
        free(pe);
        CHECK(hk_pe_imports((const uint8_t *)"MZ", 2, each_name, all, &wide) == 0);
    }
    // the installers
    SAME(hk_dll_installer("MSVCR100.dll", 1), "the Microsoft Visual C++ 2010 Redistributable (x64)");
    SAME(hk_dll_installer("msvcp100.dll", 0), "the Microsoft Visual C++ 2010 Redistributable (x86)");
    SAME(hk_dll_installer("msvcr120.dll", 1), "the Microsoft Visual C++ 2013 Redistributable (x64)");
    SAME(hk_dll_installer("VCRUNTIME140_1.dll", 1), "the Microsoft Visual C++ 2015-2022 Redistributable (x64)");
    SAME(hk_dll_installer("msvcp140.dll", 0), "the Microsoft Visual C++ 2015-2022 Redistributable (x86)");
    SAME(hk_dll_installer("d3dx9_43.dll", 1), "the DirectX End-User Runtime (June 2010)");
    SAME(hk_dll_installer("D3DX11_43.DLL", 0), "the DirectX End-User Runtime (June 2010)");
    SAME(hk_dll_installer("xinput1_3.dll", 1), "the DirectX End-User Runtime (June 2010)");
    SAME(hk_dll_installer("d3dcompiler_43.dll", 1), "the DirectX End-User Runtime (June 2010)");
    SAME(hk_dll_installer("XAudio2_7.dll", 1), "the DirectX End-User Runtime (June 2010)");
    CHECK(hk_dll_installer("d3dcompiler_47.dll", 1) == NULL);   // (Windows' own)
    CHECK(hk_dll_installer("xinput1_4.dll", 1) == NULL);
    CHECK(hk_dll_installer("xaudio2_9.dll", 1) == NULL);
    CHECK(hk_dll_installer("msvcr1000.dll", 1) == NULL);
    CHECK(hk_dll_installer("something.dll", 1) == NULL);

    // the 64-bit game on a fresh Windows: two runtimes missing, for three modules
    static const struct file fresh[] = {
        PE("modules", "game.dll", 1, "afp-core.dll", "d3dx9_43.dll", "KERNEL32.dll", "afp-utils.dll", "api-ms-win-crt-runtime-l1-1-0.dll", "d3d9.dll"),
        PE("modules", "afp-core.dll", 1, "MSVCR100.dll", "KERNEL32.dll", "afp-utils.dll"),
        PE("modules", "afp-utils.dll", 1, "msvcr100.dll", "USER32.dll"),
        PE("loader", "d3d9.dll", 1, "KERNEL32.dll", "vulkan-1.dll"),   // (HIRAKU's beside the loader: walked too)
        PE("system32", "kernel32.dll", 1, 0),
        PE("system32", "user32.dll", 1, 0),
        PE("system32", "vulkan-1.dll", 1, 0),
        END,
    };
    CHECK(run(fresh, "game.dll", out, sizeof out) == 2);
    SAME(out, "Windows can't find d3dx9_43.dll (for game.dll) and MSVCR100.dll (for afp-core.dll, afp-utils.dll): the game needs "
              "the DirectX End-User Runtime (June 2010) and the Microsoft Visual C++ 2010 Redistributable (x64)");
    // ... with both installed: nothing to say
    static const struct file installed[] = {
        PE("modules", "game.dll", 1, "afp-core.dll", "d3dx9_43.dll", "KERNEL32.dll"),
        PE("modules", "afp-core.dll", 1, "MSVCR100.dll"),
        PE("system32", "kernel32.dll", 1, 0),
        PE("system32", "msvcr100.dll", 1, 0),
        PE("system32", "d3dx9_43.dll", 1, 0),
        END,
    };
    CHECK(run(installed, "game.dll", out, sizeof out) == 0);
    SAME(out, "");
    // a 32-bit game: the x86 runtime; a library no table knows only named; three in a list
    static const struct file old[] = {
        PE("modules", "popn.dll", 0, "libavs-win32.dll", "msvcp120.dll", "konami.dll"),
        PE("loader", "libavs-win32.dll", 0, "MSVCR120.dll"),
        END,
    };
    CHECK(run(old, "popn.dll", out, sizeof out) == 3);
    SAME(out, "Windows can't find msvcp120.dll (for popn.dll), konami.dll (for popn.dll) and MSVCR120.dll (for libavs-win32.dll): "
              "the game needs the Microsoft Visual C++ 2013 Redistributable (x86); konami.dll is the game's own, not Windows': the game's modules folder lacks it");
    // only libraries no table knows: named, no installer
    static const struct file unknown[] = {
        PE("modules", "game.dll", 1, "lost.dll"),
        END,
    };
    CHECK(run(unknown, "game.dll", out, sizeof out) == 1);
    SAME(out, "Windows can't find lost.dll (for game.dll): lost.dll is the game's own, not Windows': the game's modules folder lacks it");
    // two of the game's own, as the VM found (libacc.dll for the board's libraries), and a driver's: named only
    static const struct file own[] = {
        PE("modules", "game.dll", 1, "libaio.dll", "libextra.dll", "vulkan-1.dll"),
        PE("modules", "libaio.dll", 1, "libacc.dll"),
        END,
    };
    CHECK(run(own, "game.dll", out, sizeof out) == 3);
    SAME(out, "Windows can't find libextra.dll (for game.dll), vulkan-1.dll (for game.dll) and libacc.dll (for libaio.dll): "
              "libextra.dll and libacc.dll are the game's own, not Windows': the game's modules folder lacks them");
    // the game's DLL itself not there
    static const struct file none[] = {END};
    CHECK(run(none, "game.dll", out, sizeof out) == 1);
    SAME(out, "Windows can't find game.dll");
    // a module that isn't a PE file: left alone
    static const struct file broken[] = {
        PE("modules", "game.dll", 1, "junk.dll"),
        {"modules", "junk.dll", 1, {0}, 1},   // (not a PE file)
        END,
    };
    CHECK(run(broken, "game.dll", out, sizeof out) == 0);
    // a small buffer: cut, still ended
    CHECK(run(fresh, "game.dll", out, 24) == 2 && strlen(out) == 23);

    printf("test_dllcheck: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
