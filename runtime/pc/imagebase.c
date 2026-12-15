// SPDX-License-Identifier: GPL-3.0-or-later
// A game's program where Windows put it: a mod's addresses and bytes moved with it (imagebase.h)
#include "imagebase.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

int hk_image_open(struct hk_image *im, const void *map, uint64_t real) {
    memset(im, 0, sizeof *im);
    const uint8_t *b = (const uint8_t *)map;
    if (!b || b[0] != 'M' || b[1] != 'Z') return 0;
    const uint8_t *pe = b + u32(b + 0x3c), *opt = pe + 24;
    if (memcmp(pe, "PE\0\0", 4)) return 0;
    const uint32_t magic = u16(opt);
    uint64_t base;
    const uint8_t *dirs;
    uint32_t ndirs;
    if (magic == 0x10b) base = u32(opt + 28), ndirs = u32(opt + 92), dirs = opt + 96;
    else if (magic == 0x20b) base = u32(opt + 24) | (uint64_t)u32(opt + 28) << 32, ndirs = u32(opt + 108), dirs = opt + 112;
    else return 0;
    im->map = b, im->preferred = base, im->real = real, im->size = u32(opt + 56);
    if (ndirs > 5 && !(u16(pe + 22) & 1)) {   // IMAGE_DIRECTORY_ENTRY_BASERELOC; not RELOCS_STRIPPED
        im->relocs = u32(dirs + 5 * 8), im->relocs_size = u32(dirs + 5 * 8 + 4);
        if (!im->relocs || im->relocs >= im->size || im->relocs_size > im->size - im->relocs) im->relocs = im->relocs_size = 0;
    }
    return 1;
}

int hk_image_file_base(struct hk_image *im, const char *path) {
    if (!im->size || !path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t h[0x400];
    const size_t n = fread(h, 1, sizeof h, f);
    fclose(f);
    if (n < 0x40 || h[0] != 'M' || h[1] != 'Z') return 0;
    const uint32_t pe = u32(h + 0x3c);
    if (pe + 24 + 32 > n || memcmp(h + pe, "PE\0\0", 4)) return 0;
    const uint8_t *opt = h + pe + 24;
    const uint32_t magic = u16(opt);
    if (magic == 0x10b) im->preferred = u32(opt + 28);
    else if (magic == 0x20b) im->preferred = u32(opt + 24) | (uint64_t)u32(opt + 28) << 32;
    else return 0;
    return 1;
}

uint64_t hk_image_move(const struct hk_image *im, uint64_t addr) {
    return im->size && addr >= im->preferred && addr - im->preferred < im->size ? addr - im->preferred + im->real : addr;
}

uint64_t hk_image_unmove(const struct hk_image *im, uint64_t addr) {
    return im->size && addr >= im->real && addr - im->real < im->size ? addr - im->real + im->preferred : addr;
}

// One relocated field (w bytes at RVA f) that the patch's range [rva, rva + n) covers, partly or
// whole: its value at the preferred base, the patch's bytes where they cover it (the rest the
// mapped image's, un-relocated), relocated as the loader would (original: always; replace: only an
// address in the image), its bytes in the range written back
// (mask: the patch's carried bytes, NULL all; a byte not carried is taken as one outside the range)
static void fix_field(const struct hk_image *im, uint32_t f, int w, uint32_t rva, size_t n, uint8_t *bytes, const uint8_t *mask, int always) {
    const uint64_t delta = im->real - im->preferred;
    uint64_t v = 0;
    int outside = 0;
#define HK_CARRIED(k) (f + (uint32_t)(k) >= rva && f + (uint32_t)(k) - rva < n && (!mask || mask[f + (uint32_t)(k) - rva]))
    for (int k = 0; k < w; k++) outside |= !HK_CARRIED(k);
    if (outside) {   // the mapped field less the move, the patch's bytes over it below
        for (int k = w; k-- > 0;) v = v << 8 | im->map[f + (uint32_t)k];
        v -= delta;
    }
    for (int k = 0; k < w; k++)
        if (HK_CARRIED(k)) v = (v & ~((uint64_t)0xff << 8 * k)) | (uint64_t)bytes[f + (uint32_t)k - rva] << 8 * k;
#undef HK_CARRIED
    if (w == 4) v &= 0xffffffffu;
    if (!always && !(v >= im->preferred && v - im->preferred < im->size)) return;   // not an address: as the mod wrote it
    v += delta;
    for (int k = 0; k < w; k++)
        if (f + (uint32_t)k >= rva && f + (uint32_t)k - rva < n) bytes[f + (uint32_t)k - rva] = (uint8_t)(v >> 8 * k);
}

int hk_image_fix_patch(const struct hk_image *im, uint32_t rva, size_t n, uint8_t *original, uint8_t *replace) {
    return hk_image_fix_patch_masked(im, rva, n, original, NULL, replace);
}

int hk_image_fix_patch_masked(const struct hk_image *im, uint32_t rva, size_t n, uint8_t *original, const uint8_t *mask,
                              uint8_t *replace) {
    if (!im->relocs || im->real == im->preferred || !n) return 0;
    int fields = 0;
    for (uint32_t at = im->relocs, end = im->relocs + im->relocs_size; at + 8 <= end;) {
        const uint32_t page = u32(im->map + at), block = u32(im->map + at + 4);
        if (block < 8 || block > end - at) break;
        // a field in this block starts in [page, page + 0x1000) and is at most 8 bytes long
        if (page < rva + n && page + 0x1000 + 8 > rva)
            for (uint32_t e = at + 8; e + 2 <= at + block; e += 2) {
                const uint32_t entry = u16(im->map + e), type = entry >> 12, f = page + (entry & 0xfff);
                const int w = type == 3 ? 4 : type == 10 ? 8 : 0;   // HIGHLOW, DIR64 (ABSOLUTE: padding)
                if (!w || f + (uint32_t)w <= rva || f >= rva + n || f + (uint32_t)w > im->size) continue;
                if (original) fix_field(im, f, w, rva, n, original, mask, 1);
                if (replace) fix_field(im, f, w, rva, n, replace, NULL, 0);
                fields++;
            }
        at += block;
    }
    return fields;
}

// --- a patch's bytes with "??" (imagebase.h)

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

int hk_patch_unhex(const char *h, uint8_t **bytes, uint8_t **mask) {
    const size_t len = strlen(h), n = len / 2;
    *bytes = (uint8_t *)malloc(n ? n : 1);
    uint8_t *m = mask ? (uint8_t *)malloc(n ? n : 1) : NULL;
    int any = 0, ok = *bytes && (!mask || m) && len % 2 == 0;
    for (size_t i = 0; ok && i < n; i++) {
        const char a = h[2 * i], b = h[2 * i + 1];
        if (a == '?' && b == '?' && m) {
            (*bytes)[i] = 0, m[i] = 0, any = 1;
            continue;
        }
        const int x = hexval(a), y = hexval(b);
        if (x < 0 || y < 0) ok = 0;
        else (*bytes)[i] = (uint8_t)(x << 4 | y);
        if (m) m[i] = 1;
    }
    if (!ok) {
        free(*bytes), free(m);
        *bytes = NULL;
        if (mask) *mask = NULL;
        return -1;
    }
    if (mask) {
        if (!any) free(m), m = NULL;
        *mask = m;
    }
    return (int)n;
}

int hk_patch_match(const uint8_t *mem, const uint8_t *want, const uint8_t *mask, size_t n) {
    if (!mask) return !memcmp(mem, want, n);
    for (size_t k = 0; k < n; k++)
        if (mask[k] && mem[k] != want[k]) return 0;
    return 1;
}

void hk_patch_keep(uint8_t *original, const uint8_t *mask, const uint8_t *mem, size_t n) {
    if (!mask) return;
    for (size_t k = 0; k < n; k++)
        if (!mask[k]) original[k] = mem[k];
}
