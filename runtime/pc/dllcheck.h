// SPDX-License-Identifier: GPL-3.0-or-later
// A game DLL that Windows wouldn't load for a library it can't find (error 126): which libraries,
// for which of the game's modules, and what installs them. The import tables are walked from the
// game's DLL through every DLL of the game's own folders it imports (the game's modules/ folder,
// the loader's folder); API sets (api-ms-*, ext-ms-*) aren't files and are left out. For the
// loaders hiraku-pc64.exe and hiraku-pc32.exe (runtime/pc64/main.c, runtime/pc32/main.c); the walk
// itself takes its files through callbacks, so it is tested on the build machine
// (tests/pc/test_dllcheck.c).
//
// Also the game DLL's size and a short hash of it (the first 16 hex digits of its SHA-1) for the
// start-up's log: a report then shows which program a cabinet runs.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The DLL names a PE file's import table holds (`data`: the whole file), each handed to `each`;
// *pe64 set (PE32+). 0 when it isn't a PE file
int hk_pe_imports(const uint8_t *data, size_t size, void (*each)(const char *name, void *ctx), void *ctx, int *pe64);

// What installs a library Windows itself doesn't have (msvcr100.dll: "the Microsoft Visual C++ 2010
// Redistributable (x64)"; d3dx9_43.dll: "the DirectX End-User Runtime (June 2010)"), for a 64-bit or
// a 32-bit program; NULL for a library not in the table
const char *hk_dll_installer(const char *name, int pe64);

struct hk_dll_finder {
    const char *dirs[4];   // the game's folders, in Windows' search order (modules\, the loader's): walked
    int ndirs;
    const char *system[2];   // Windows' own (System32, Windows): looked in, never walked
    int nsystem;
    int (*exists)(const char *dir, const char *name, void *ctx);   // DIR\NAME is a file
    // DIR\NAME's bytes (malloc'd: the caller frees *data); 0 when it can't be read
    int (*read)(const char *dir, const char *name, uint8_t **data, size_t *size, void *ctx);
    void *ctx;
};

// The libraries `start` (the game's DLL) needs, through its folders' DLLs, that are in none of the
// folders: their number, and in `out` the sentence for the log, e.g. "Windows can't find
// MSVCR100.dll (for afp-core.dll, afp-utils.dll) and d3dx9_43.dll (for bm2dx.dll): the game needs
// the Microsoft Visual C++ 2010 Redistributable (x64) and the DirectX End-User Runtime (June 2010)".
// `start` itself in none of the game's folders: named as missing. 0 and "" when all are there
int hk_dll_missing(const struct hk_dll_finder *f, const char *start, char *out, size_t out_size);

#ifdef _WIN32
// The above with Windows' own file calls: the folders as given (the system's added), the sentence
// in `out`; the count
int hk_dll_missing_here(const char *const *dirs, int ndirs, const char *start, char *out, size_t out_size);
// The file's size and the first 16 hex digits of its SHA-1 (CryptoAPI): 0 when it can't be read
int hk_file_id(const char *path, unsigned long long *size, char hex16[17]);
#endif

#ifdef __cplusplus
}
#endif
