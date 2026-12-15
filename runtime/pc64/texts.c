// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' [[text]]s longer than their room (docs/MODS.md, "[[text]]"; hiraku-pc's plan:
// runtime/pc/textplan.h), HK_PC64_TEXTS's list: each replacement put in a block of the loader's
// within 2 GB of its module, and each reference the plan names pointed there - an 8-byte pointer
// (the module's relocation table names it) or a rip-relative operand (its 4-byte field, the place
// its instruction ends). Each is checked first: the string's bytes where the plan found them, each
// pointer and operand addressing it now; a move that doesn't hold is left out whole, said in the log.
// (The texts that fit their room are memory patches: patches.c.)
#include "pc64.h"
#include "../pc/imagebase.h"

#include <stdlib.h>
#include <string.h>

struct move {
    char module[64];
    uint32_t rva;
    BYTE *original, *replace;
    size_t n_original, n_replace;
    uint32_t *ptrs, (*rips)[2];
    int nptrs, nrips;
};

static size_t unhex(const char *h, BYTE **out) {
    const size_t n = strlen(h) / 2;
    *out = malloc(n ? n : 1);
    for (size_t i = 0; *out && i < n; i++) {
        unsigned v;
        if (sscanf(h + 2 * i, "%2x", &v) != 1) return 0;
        (*out)[i] = (BYTE)v;
    }
    return *out ? n : 0;
}

// A free place for `size` bytes that every byte of [lo, hi) reaches with a 32-bit displacement
// (within 2 GB of both ends), committed; NULL when there's none (pc64.h: the hooks' code goes there too)
BYTE *pc64_block_near(uintptr_t lo, uintptr_t hi, size_t size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t g = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;
    const uintptr_t reach = 0x7fff0000u;
    // above the module first, then below it
    const uintptr_t up_from = (hi + g - 1) & ~(g - 1), up_to = lo + reach - size;
    for (uintptr_t a = up_from; a + size <= up_to;) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery((void *)a, &mi, sizeof mi)) break;
        const uintptr_t start = ((uintptr_t)mi.BaseAddress + g - 1) & ~(g - 1), end = (uintptr_t)mi.BaseAddress + mi.RegionSize;
        if (mi.State == MEM_FREE && start + size <= end && start + size <= up_to) {
            void *p = VirtualAlloc((void *)start, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (p) return p;
        }
        a = end > a ? end : a + g;
    }
    const uintptr_t down_from = hi > reach ? hi - reach : g;
    for (uintptr_t a = lo > size + g ? (lo - size) & ~(g - 1) : 0; a >= down_from && a >= g;) {
        MEMORY_BASIC_INFORMATION mi;
        uintptr_t below = a - g;   // the next place to try
        if (VirtualQuery((void *)a, &mi, sizeof mi)) {
            if (mi.State == MEM_FREE && (uintptr_t)mi.BaseAddress + mi.RegionSize >= a + size) {
                void *p = VirtualAlloc((void *)a, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
                if (p) return p;
            } else if (mi.State != MEM_FREE && (uintptr_t)mi.AllocationBase > size + g) {
                below = ((uintptr_t)mi.AllocationBase - size) & ~(g - 1);   // under what's there
            }
        }
        if (below >= a) break;
        a = below;
    }
    return NULL;
}

static void write_bytes(void *at, const void *v, size_t n) {
    DWORD old;
    VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, v, n);
    VirtualProtect(at, n, old, &old);
}

// One module's moves (all in place, or those that hold): their replacements in one block
static void move_all(HMODULE m, struct move *mv, int n) {
    if (!m) {
        pc64_log("mods: %d texts in %s: the game has no such module (left out)", n, mv[0].module);
        return;
    }
    struct hk_image im;
    if (!hk_image_open(&im, m, (uintptr_t)m)) return;
    BYTE *base = (BYTE *)m;
    int *ok = calloc((size_t)n, sizeof *ok), good = 0;
    size_t total = 0;
    for (int i = 0; ok && i < n; i++) {
        struct move *v = &mv[i];
        const char *why = NULL;
        if ((uint64_t)v->rva + v->n_original > im.size || !pc64_readable(base + v->rva, v->n_original) ||
            memcmp(base + v->rva, v->original, v->n_original))
            why = "the string isn't there as the plan found it";
        for (int k = 0; !why && k < v->nptrs; k++) {
            uint64_t p;
            if ((uint64_t)v->ptrs[k] + 8 > im.size || !pc64_readable(base + v->ptrs[k], 8)) why = "a pointer's place isn't there";
            else if (memcpy(&p, base + v->ptrs[k], 8), p != (uintptr_t)(base + v->rva)) why = "a pointer no longer names it";
        }
        for (int k = 0; !why && k < v->nrips; k++) {
            int32_t d;
            if ((uint64_t)v->rips[k][0] + 4 > im.size || !pc64_readable(base + v->rips[k][0], 4)) why = "a code reference's place isn't there";
            else if (memcpy(&d, base + v->rips[k][0], 4), (uintptr_t)(base + v->rips[k][1] + d) != (uintptr_t)(base + v->rva))
                why = "a code reference no longer addresses it";
        }
        if (why) {
            pc64_log("mods: the text at %s+%x isn't moved: %s", v->module, v->rva, why);
            continue;
        }
        ok[i] = 1, good++;
        total += (v->n_replace + 15) & ~(size_t)15;
    }
    BYTE *block = good ? pc64_block_near((uintptr_t)base, (uintptr_t)base + im.size, total) : NULL;
    if (good && !block) pc64_log("mods: no room within 2 GB of %s for %d moved texts (%zu bytes): left out", mv[0].module, good, total);
    int nptrs = 0, nrips = 0;
    size_t at = 0;
    for (int i = 0; block && i < n; i++) {
        if (!ok[i]) continue;
        struct move *v = &mv[i];
        BYTE *s = block + at;
        memcpy(s, v->replace, v->n_replace);
        at += (v->n_replace + 15) & ~(size_t)15;
        for (int k = 0; k < v->nptrs; k++) {
            const uint64_t p = (uintptr_t)s;
            write_bytes(base + v->ptrs[k], &p, 8);
            nptrs++;
        }
        for (int k = 0; k < v->nrips; k++) {
            const int64_t d = (int64_t)((intptr_t)s - (intptr_t)(base + v->rips[k][1]));
            const int32_t d32 = (int32_t)d;   // (block_near: every byte of the module reaches it)
            write_bytes(base + v->rips[k][0], &d32, 4);
            nrips++;
        }
    }
    if (nrips) FlushInstructionCache(GetCurrentProcess(), base, im.size);
    if (block) {
        DWORD old;
        VirtualProtect(block, total, PAGE_READONLY, &old);
        pc64_log("mods: %d texts of %s moved to %p (%zu bytes; %d pointers and %d code references pointed there)%s", good, mv[0].module,
                 (void *)block, total, nptrs, nrips, good < n ? "; the others left out (above)" : "");
    }
    free(ok);
}

void pc64_texts_install(HMODULE game) {
    const char *list = getenv("HK_PC64_TEXTS");
    FILE *f = list && *list ? fopen(list, "rb") : NULL;
    if (!f) return;
    struct move *mv = NULL;
    int n = 0, bad = 0;
    char *line = NULL;
    size_t cap = 0;
    // (a line can be long: a text's bytes twice in hex)
    for (;;) {
        size_t len = 0;
        int c;
        while ((c = fgetc(f)) != EOF && c != '\n') {
            if (len + 2 > cap) {
                char *more = realloc(line, cap = cap ? cap * 2 : 4096);
                if (!more) break;
                line = more;
            }
            line[len++] = (char)c;
        }
        if (c == EOF && !len) break;
        if (!line) break;
        line[len] = 0;
        if (len && line[len - 1] == '\r') line[len - 1] = 0;
        char mod[64], *orig = malloc(len + 1), *repl = malloc(len + 1);
        unsigned a, b;
        if (orig && repl && sscanf(line, "move %63s %x %s %s", mod, &a, orig, repl) == 4) {
            struct move *more = realloc(mv, sizeof *mv * (size_t)(n + 1));
            if (more) {
                mv = more;
                struct move *v = &mv[n++];
                memset(v, 0, sizeof *v);
                snprintf(v->module, sizeof v->module, "%s", mod);
                v->rva = a;
                v->n_original = unhex(orig, &v->original);
                v->n_replace = unhex(repl, &v->replace);
                if (!v->n_original || !v->n_replace) n--, bad++;
            }
        } else if (n && sscanf(line, "ptr %x", &a) == 1) {
            struct move *v = &mv[n - 1];
            uint32_t *more = realloc(v->ptrs, sizeof *more * (size_t)(v->nptrs + 1));
            if (more) v->ptrs = more, v->ptrs[v->nptrs++] = a;
        } else if (n && sscanf(line, "rip %x %x", &a, &b) == 2) {
            struct move *v = &mv[n - 1];
            uint32_t(*more)[2] = realloc(v->rips, sizeof *more * (size_t)(v->nrips + 1));
            if (more) v->rips = more, v->rips[v->nrips][0] = a, v->rips[v->nrips][1] = b, v->nrips++;
        } else if (line[0] && strcmp(line, "end")) {
            bad++;
        }
        free(orig);
        free(repl);
        if (c == EOF) break;
    }
    free(line);
    fclose(f);
    if (bad) pc64_log("mods: %d lines of the moved texts' list couldn't be read: left out", bad);
    // each module's moves together (the list has them in order of their modules)
    char game_name[MAX_PATH] = "";
    GetModuleFileNameA(game, game_name, sizeof game_name);
    const char *gb = strrchr(game_name, '\\');
    gb = gb ? gb + 1 : game_name;
    for (int i = 0; i < n;) {
        int j = i;
        while (j < n && !_stricmp(mv[j].module, mv[i].module)) j++;
        HMODULE m = !_stricmp(mv[i].module, gb) ? game : GetModuleHandleA(mv[i].module);
        move_all(m, mv + i, j - i);
        i = j;
    }
    for (int i = 0; i < n; i++) free(mv[i].original), free(mv[i].replace), free(mv[i].ptrs), free(mv[i].rips);
    free(mv);
}
