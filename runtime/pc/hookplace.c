// SPDX-License-Identifier: GPL-3.0-or-later
// Where a mod's [[hook]] goes in a PC game's code, and its covered instructions moved (hookplace.h)
#include "hookplace.h"

#include <stdlib.h>
#include <string.h>

static uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }
static uint64_t u64(const uint8_t *p) { return u32(p) | (uint64_t)u32(p + 4) << 32; }

int hk_code_open(struct hk_code *c, const void *map, uint64_t base) {
    memset(c, 0, sizeof *c);
    const uint8_t *b = (const uint8_t *)map;
    if (!b || b[0] != 'M' || b[1] != 'Z') return 0;
    const uint8_t *pe = b + u32(b + 0x3c), *opt = pe + 24;
    if (memcmp(pe, "PE\0\0", 4)) return 0;
    const uint32_t magic = u16(opt), nsec = u16(pe + 6), optsize = u16(pe + 20);
    const uint8_t *dirs;
    uint32_t ndirs;
    if (magic == 0x10b) c->bits = 32, ndirs = u32(opt + 92), dirs = opt + 96;
    else if (magic == 0x20b) c->bits = 64, ndirs = u32(opt + 108), dirs = opt + 112;
    else return 0;
    c->map = b, c->base = base, c->size = u32(opt + 56);
    for (uint32_t k = 0; k < nsec && c->ntext < 16; k++) {
        const uint8_t *s = opt + optsize + 40 * k;
        const uint32_t vsize = u32(s + 8), va = u32(s + 12), raw = u32(s + 16), ch = u32(s + 36);
        const uint32_t len = vsize ? vsize : raw;
        if (!(ch & 0x20000000u) && !(ch & 0x20u)) continue;   // MEM_EXECUTE, CNT_CODE
        if (va >= c->size || !len) continue;
        c->text[c->ntext].lo = va;
        c->text[c->ntext].hi = len > c->size - va ? c->size : va + len;
        c->ntext++;
    }
    if (ndirs > 5 && !(u16(pe + 22) & 1)) {   // IMAGE_DIRECTORY_ENTRY_BASERELOC; not RELOCS_STRIPPED
        c->relocs = u32(dirs + 5 * 8), c->relocs_size = u32(dirs + 5 * 8 + 4);
        if (!c->relocs || c->relocs >= c->size || c->relocs_size > c->size - c->relocs) c->relocs = c->relocs_size = 0;
    }
    if (c->bits == 64 && ndirs > 3) {   // IMAGE_DIRECTORY_ENTRY_EXCEPTION: RUNTIME_FUNCTIONs (start, end, unwind)
        c->pdata = u32(dirs + 3 * 8), c->pdata_size = u32(dirs + 3 * 8 + 4);
        if (!c->pdata || c->pdata >= c->size || c->pdata_size > c->size - c->pdata) c->pdata = c->pdata_size = 0;
    }
    return 1;
}

// the executable section holding offset `off` (-1: none)
static int text_of(const struct hk_code *c, uint64_t off) {
    for (int k = 0; k < c->ntext; k++)
        if (off >= c->text[k].lo && off < c->text[k].hi) return k;
    return -1;
}

static int refuse(struct hk_place *p, int why, uint64_t at) {
    p->why = why, p->why_at = at;
    return 0;
}

int hk_place_take(const struct hk_code *c, uint64_t at, struct hk_place *p) {
    memset(p, 0, sizeof *p);
    p->at = at;
    if (at < c->base || at - c->base >= c->size) return refuse(p, HK_PLACE_NOT_CODE, at);
    const uint64_t off = at - c->base;
    const int t = text_of(c, off);
    if (t < 0) return refuse(p, HK_PLACE_NOT_CODE, at);
    if (c->bits != 32 && c->bits != 64) return refuse(p, HK_PLACE_NOT_YET, at);
    const uint32_t hi = c->text[t].hi;
    size_t pos = 0;
    while (pos < HK_HOOK_JMP) {
        struct hk_x86 *x = &p->ins[p->n];
        const uint64_t ia = at + pos;
        if (!hk_x86_decode(c->map + off + pos, hi - (off + pos), c->bits, x)) return refuse(p, HK_PLACE_UNKNOWN, ia);
        if (x->flow == HK_X86_LOOP) return refuse(p, HK_PLACE_SHORT_LOOP, ia);
        if (x->flow == HK_X86_FAR) return refuse(p, HK_PLACE_FAR, ia);
        if (x->rel_size == 2) return refuse(p, HK_PLACE_REL16, ia);
        p->n++;
        pos += x->len;
        if (pos < HK_HOOK_JMP && (x->flow == HK_X86_RET || x->flow == HK_X86_JMP || x->flow == HK_X86_JMP_IND || x->flow == HK_X86_STOP))
            return refuse(p, HK_PLACE_ENDS, ia);
        // 64-bit code: a call must return into the game's code (the unwinder finds no function of the
        // game's in HIRAKU's: a C++ exception the game throws in the function called and catches
        // above it would be lost there), so an indirect one is the last covered, and not through [rsp]
        // (the pushed return address moves rsp under it) without a displacement to make up for it
        if (c->bits == 64 && x->flow == HK_X86_CALL_IND) {
            const uint8_t *b = c->map + off + pos - x->len;
            const unsigned mod = x->modrm >> 6, rm = x->modrm & 7;
            const int on_stack = mod != 3 && rm == 4 && (b[x->modrm_at + 1] & 7) == 4 && !(x->rex & 1);   // a SIB with base rsp (not r12)
            if (pos < HK_HOOK_JMP || (mod == 3 && rm == 4 && !(x->rex & 1)) || (on_stack && mod == 0)) return refuse(p, HK_PLACE_CALL_MOVE, ia);
            if (on_stack && mod == 1 && (int8_t)b[x->disp_at] > 127 - 8) return refuse(p, HK_PLACE_CALL_MOVE, ia);
        }
    }
    p->covered = (uint8_t)pos;
    memcpy(p->bytes, c->map + off, pos);
    // a covered jump into the covered bytes after the first would land in the middle of the jump
    for (size_t i = 0, o = 0; i < p->n; o += p->ins[i].len, i++) {
        if (!p->ins[i].rel_size) continue;
        const uint64_t to = hk_x86_target(&p->ins[i], p->bytes + o, at + o);
        if (to > at && to < at + p->covered) return refuse(p, HK_PLACE_BRANCH_IN, at + o);
    }
    return 1;
}

// ---- the program searched for what lands inside the places' covered bytes ----

struct span { uint64_t lo, hi; int k; };   // [lo, hi): a place's covered bytes (or those after its first)
static int by_lo(const void *a, const void *b) {
    const struct span *x = a, *y = b;
    return x->lo < y->lo ? -1 : x->lo > y->lo;
}
static int by_value(const void *a, const void *b) {
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}
// the span holding v (spans sorted and apart), -1 none
static int find(const struct span *s, int n, uint64_t v) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (v < s[mid].lo) hi = mid - 1;
        else if (v >= s[mid].hi) lo = mid + 1;
        else return s[mid].k;
    }
    return -1;
}

static void mark(struct hk_place *p, int why, uint64_t at) {
    if (!p->why && !p->done) p->why = why, p->why_at = at;
}

struct starts { uint64_t *v; size_t n, cap; };
static void add_start(struct starts *s, uint64_t v) {
    if (s->n == s->cap) {
        const size_t cap = s->cap ? 2 * s->cap : 4096;
        uint64_t *nv = realloc(s->v, cap * sizeof *nv);
        if (!nv) return;   // (fewer starts: more places looked at by their bytes alone)
        s->v = nv, s->cap = cap;
    }
    s->v[s->n++] = v;
}

static int short_jump(uint8_t b) { return (b >= 0x70 && b <= 0x7f) || b == 0xeb || (b >= 0xe0 && b <= 0xe3); }

// Short jumps into place k's covered bytes from [from, to) (addresses), by bytes alone: any byte
// there that a short jump's opcode could be, its next byte the offset (a superset of the real ones)
static void bytes_alone(const struct hk_code *c, struct hk_place *p, uint64_t from, uint64_t to, uint64_t lo, uint64_t hi) {
    for (uint64_t q = from; q < to && q + 2 <= c->base + c->size; q++) {
        const uint8_t *b = c->map + (q - c->base);
        if (!short_jump(b[0])) continue;
        const uint64_t t = q + 2 + (uint64_t)(int64_t)(int8_t)b[1];
        if (t > lo && t < hi) {
            mark(p, HK_PLACE_UNSURE, q);
            return;
        }
    }
}

// Decoded from `s` up to `end` (addresses in section tx): each relative branch into (lo, hi) refuses
// the place. The address where decoding stopped (at end, or where an instruction wasn't known);
// *landed: it reached `land` exactly (0: don't look)
static uint64_t walk(const struct hk_code *c, struct hk_place *p, int tx, uint64_t s, uint64_t end, uint64_t lo, uint64_t hi,
                     uint64_t land, int *landed, int report) {
    const uint64_t top = c->base + c->text[tx].hi;
    uint64_t a = s;
    if (landed) *landed = 0;
    while (a < end && a < top) {
        if (land && a == land) {
            *landed = 1;
            return a;
        }
        struct hk_x86 x;
        const uint8_t *b = c->map + (a - c->base);
        if (!hk_x86_decode(b, (size_t)(top - a), c->bits, &x)) return a;
        if (x.rel_size && report) {
            const uint64_t t = hk_x86_target(&x, b, a);
            if (t > lo && t < hi) mark(p, HK_PLACE_BRANCH_IN, a);
        }
        a += x.len;
    }
    if (land && a == land) *landed = 1;
    return a;
}

void hk_place_check(const struct hk_code *c, struct hk_place *places, int n) {
    // places overlapping one before them in the list: refused (the same address is the same place)
    for (int i = 0; i < n; i++) {
        if (places[i].why || places[i].done) continue;
        for (int j = 0; j < n; j++) {
            if (j == i || places[j].why || places[j].at == places[i].at || (j > i && !places[j].done)) continue;
            if (places[i].at < places[j].at + places[j].covered && places[j].at < places[i].at + places[i].covered) {
                mark(&places[i], HK_PLACE_OVERLAP_HOOK, places[j].at);
                break;
            }
        }
    }
    struct span *in = calloc((size_t)n + 1, sizeof *in), *cov = calloc((size_t)n + 1, sizeof *cov);
    if (!in || !cov) {
        for (int i = 0; i < n; i++) mark(&places[i], HK_PLACE_UNSURE, places[i].at);
        free(in), free(cov);
        return;
    }
    int ni = 0;
    for (int i = 0; i < n; i++) {
        if (places[i].why) continue;
        int dup = 0;
        for (int j = 0; j < ni; j++) dup |= cov[j].lo == places[i].at;
        if (dup) continue;
        in[ni] = (struct span){places[i].at + 1, places[i].at + places[i].covered, i};
        cov[ni] = (struct span){places[i].at, places[i].at + places[i].covered, i};
        ni++;
    }
    if (!ni) {
        free(in), free(cov);
        return;
    }
    qsort(in, (size_t)ni, sizeof *in, by_lo);
    qsort(cov, (size_t)ni, sizeof *cov, by_lo);
    const uint64_t min = in[0].lo, max = in[ni - 1].hi;
    // each place's own covered jumps into another's
    for (int j = 0; j < n; j++) {
        if (places[j].why) continue;
        for (size_t i = 0, o = 0; i < places[j].n; o += places[j].ins[i].len, i++) {
            if (!places[j].ins[i].rel_size) continue;
            const uint64_t a = places[j].at + o;
            const int k = find(in, ni, hk_x86_target(&places[j].ins[i], places[j].bytes + o, a));
            if (k < 0 || places[k].at == places[j].at) continue;
            if (places[k].done) mark(&places[j], HK_PLACE_BRANCH_IN, a);   // (into one in place: this one can't go)
            else mark(&places[k], HK_PLACE_BRANCH_IN, a);
        }
    }
    // 1. long jumps and calls (E8, E9, 0F 8x and their 32-bit offsets) anywhere in the code, by their
    // bytes: real ones and a few that only look like one (the bytes of other instructions), all refusing
    // what they land in; and the calls' targets, as where functions start
    struct starts st = {0};
    for (int t = 0; t < c->ntext; t++)
        for (uint64_t off = c->text[t].lo; off + 5 <= c->text[t].hi; off++) {
            const uint8_t *b = c->map + off;
            uint64_t to;
            if (b[0] == 0xe8 || b[0] == 0xe9) to = c->base + off + 5 + (uint64_t)(int64_t)(int32_t)u32(b + 1);
            else if (b[0] == 0x0f && (b[1] & 0xf0) == 0x80 && off + 6 <= c->text[t].hi) to = c->base + off + 6 + (uint64_t)(int64_t)(int32_t)u32(b + 2);
            else continue;
            if (c->bits == 32) to &= 0xffffffffu;
            if (b[0] == 0xe8 && to >= c->base && text_of(c, to - c->base) >= 0) add_start(&st, to);
            if (to < min || to >= max) continue;
            const int k = find(in, ni, to);
            if (k < 0 || find(cov, ni, c->base + off) >= 0) continue;   // (the covered instructions: their own, above)
            mark(&places[k], HK_PLACE_BRANCH_IN, c->base + off);
        }
    // 2. addresses: each field the relocation table names (a DLL's every absolute address), or
    // without one every 4 (8) bytes anywhere in the image; those into the code are where functions
    // start too (pointers to functions, tables of them)
    const int w = c->bits == 64 ? 8 : 4;
    if (c->relocs) {
        for (uint32_t at = c->relocs, end = c->relocs + c->relocs_size; at + 8 <= end;) {
            const uint32_t page = u32(c->map + at), block = u32(c->map + at + 4);
            if (block < 8 || block > end - at) break;
            for (uint32_t e = at + 8; e + 2 <= at + block; e += 2) {
                const uint32_t entry = u16(c->map + e), type = entry >> 12, f = page + (entry & 0xfff);
                const int fw = type == 3 ? 4 : type == 10 ? 8 : 0;
                if (!fw || f + (uint32_t)fw > c->size) continue;
                const uint64_t v = fw == 4 ? u32(c->map + f) : u64(c->map + f);
                if (v >= c->base && v - c->base < c->size && text_of(c, v - c->base) >= 0) add_start(&st, v);
                const int k = v >= min && v < max ? find(in, ni, v) : -1;
                if (k >= 0) mark(&places[k], HK_PLACE_POINTER_IN, c->base + f);
            }
            at += block;
        }
    } else {
        for (uint64_t off = 0; off + (uint64_t)w <= c->size; off++) {
            const uint64_t v = w == 4 ? u32(c->map + off) : u64(c->map + off);
            if (v < min || v >= max) {
                if (!(off & 3) && text_of(c, off) < 0 && v >= c->base && v - c->base < c->size && text_of(c, v - c->base) >= 0) add_start(&st, v);
                continue;
            }
            const int k = find(in, ni, v);
            if (k >= 0 && find(cov, ni, c->base + off) < 0) mark(&places[k], HK_PLACE_POINTER_IN, c->base + off);
        }
    }
    // ... and 64-bit code's exception directory: every function's start (where step 3 decodes from); one
    // inside a place's covered bytes after its first (the covered bytes run into the next function)
    // refuses it as an address pointing there
    for (uint32_t at = c->pdata, end = c->pdata + c->pdata_size; c->pdata && at + 12 <= end; at += 12) {
        const uint64_t v = c->base + u32(c->map + at);
        if (v < c->base || v - c->base >= c->size || text_of(c, v - c->base) < 0) continue;
        add_start(&st, v);
        const int k = v >= min && v < max ? find(in, ni, v) : -1;
        if (k >= 0) mark(&places[k], HK_PLACE_POINTER_IN, c->base + at);
    }
    if (st.n) qsort(st.v, st.n, sizeof *st.v, by_value);
    // 3. short jumps (one byte of offset: 128 bytes either way) into each place: the code before it
    // decoded from where its function starts (a call's target, an address of code, the end of a run
    // of int3 padding), nearest first, until one lands on the place exactly; the code after it
    // decoded on from its covered bytes. Where the code can't be made out, its bytes alone (any byte
    // that could be a short jump into the place refuses it)
    for (int i = 0; i < ni; i++) {
        struct hk_place *p = &places[cov[i].k];
        if (p->why || p->done) continue;
        const uint64_t at = p->at, lo = at, hi = at + p->covered;
        const int tx = text_of(c, at - c->base);
        const uint64_t tlo = c->base + c->text[tx].lo, thi = c->base + c->text[tx].hi;
        const uint64_t back = at - tlo > 0x10000 ? at - 0x10000 : tlo;
        // where functions may start, nearest first: the starts found, the end of int3 padding, the section's start
        uint64_t cand[24];
        int nc = 0;
        for (uint64_t q = at; q > back && nc < 1; q--)
            if (c->map[q - 1 - c->base] == 0xcc && c->map[q - c->base] != 0xcc) cand[nc++] = q;
        if (st.n) {
            size_t lo_i = 0, hi_i = st.n;   // the first start after `at`
            while (lo_i < hi_i) {
                const size_t mid = (lo_i + hi_i) / 2;
                if (st.v[mid] <= at) lo_i = mid + 1;
                else hi_i = mid;
            }
            for (size_t s = lo_i; s-- > 0 && nc < 20;) {
                if (st.v[s] < back) break;
                if (s + 1 < lo_i && st.v[s] == st.v[s + 1]) continue;
                cand[nc++] = st.v[s];
            }
        }
        if (back == tlo && nc < 24) cand[nc++] = tlo;
        // nearest first
        for (int a = 1; a < nc; a++)
            for (int b = a; b > 0 && cand[b] > cand[b - 1]; b--) {
                const uint64_t x = cand[b];
                cand[b] = cand[b - 1], cand[b - 1] = x;
            }
        int landed = 0;
        for (int k = 0; k < nc && !landed; k++) {
            if (cand[k] > at) continue;
            // first without saying (it may not land), then again saying, once it has
            walk(c, p, tx, cand[k], at + 1, lo, hi, at, &landed, 0);
            if (landed) walk(c, p, tx, cand[k], at, lo, hi, 0, NULL, 1);
        }
        if (!landed) bytes_alone(c, p, at > tlo + 129 ? at - 129 : tlo, at, lo, hi);
        // after it: 127 bytes on from its covered bytes reach back into them at most
        const uint64_t stop = hi + 130 < thi ? hi + 130 : thi;
        const uint64_t got = walk(c, p, tx, hi, stop, lo, hi, 0, NULL, 1);
        if (got < stop) bytes_alone(c, p, got, stop, lo, hi);
    }
    free(st.v);
    free(in);
    free(cov);
}

static void put32(uint8_t *o, uint32_t v) {
    o[0] = (uint8_t)v, o[1] = (uint8_t)(v >> 8), o[2] = (uint8_t)(v >> 16), o[3] = (uint8_t)(v >> 24);
}

// a 64-bit displacement from `from` to `to` that fits in 32 bits (0: it doesn't)
static int fits32(uint64_t to, uint64_t from, int32_t *d) {
    const int64_t v = (int64_t)(to - from);
    if (v < INT32_MIN || v > INT32_MAX) return 0;
    *d = (int32_t)v;
    return 1;
}

// 64-bit code: the covered instructions moved (hk_place_move's comment)
static size_t move64(const struct hk_place *p, uint64_t to, uint8_t *out, size_t cap, int *runs_on, uint8_t *offs) {
    const uint8_t *src = p->bytes;
    size_t pos = 0, o = 0;
    *runs_on = 1;
    for (int i = 0; i < p->n; o += p->ins[i].len, i++) {
        const struct hk_x86 *x = &p->ins[i];
        const uint8_t *b = src + o;
        const uint64_t ia = p->at + o;
        const int last = i == p->n - 1;
        if (offs) offs[i] = (uint8_t)pos;
        if (pos + 48 > cap) return 0;
        const uint64_t t = x->rel_size ? hk_x86_target(x, b, ia) : 0;
        int32_t d;
        // a call last: its return address (the instruction after the covered ones) pushed as the call
        // would push it, no register or flag touched: lea rsp, [rsp-8]; mov dword [rsp], lo; mov
        // dword [rsp+4], hi
        const int push = last && (x->flow == HK_X86_CALL || x->flow == HK_X86_CALL_IND);
        if (push) {
            const uint64_t back = ia + x->len;
            static const uint8_t lea[] = {0x48, 0x8d, 0x64, 0x24, 0xf8};
            memcpy(out + pos, lea, 5);
            out[pos + 5] = 0xc7, out[pos + 6] = 0x04, out[pos + 7] = 0x24;
            put32(out + pos + 8, (uint32_t)back);
            out[pos + 12] = 0xc7, out[pos + 13] = 0x44, out[pos + 14] = 0x24, out[pos + 15] = 0x04;
            put32(out + pos + 16, (uint32_t)(back >> 32));
            pos += 20;
            *runs_on = 0;
        }
        const uint64_t here = to + pos;
        switch (x->flow) {
        case HK_X86_JCC:   // jcc rel32, whichever form it was
            if (!fits32(t, here + 6, &d)) return 0;
            out[pos] = 0x0f, out[pos + 1] = (uint8_t)(0x80 | (x->opcode & 0x0f));
            put32(out + pos + 2, (uint32_t)d);
            pos += 6;
            break;
        case HK_X86_JMP:
        case HK_X86_CALL:   // (a call is always last here: rel32 is 5 bytes; pushed above, then a jump)
            if (!fits32(t, here + 5, &d)) return 0;
            out[pos] = 0xe9;
            put32(out + pos + 1, (uint32_t)d);
            pos += 5;
            if (last) *runs_on = 0;
            break;
        default: {
            // as it is, its rip-relative operand re-pointed; an indirect call last as a jump (ff /2 -> ff
            // /4), its operand through [rsp] made up for the address pushed
            memcpy(out + pos, b, x->len);
            if (x->rip) {
                int32_t was;
                memcpy(&was, b + x->disp_at, 4);
                const uint64_t target = ia + x->len + (uint64_t)(int64_t)was;
                if (!fits32(target, here + x->len, &d)) return 0;
                put32(out + pos + x->disp_at, (uint32_t)d);
            }
            if (push) {
                out[pos + x->modrm_at] = (uint8_t)((x->modrm & ~0x38u) | 0x20u);
                const unsigned mod = x->modrm >> 6, rm = x->modrm & 7;
                if (mod != 3 && rm == 4 && (b[x->modrm_at + 1] & 7) == 4 && !(x->rex & 1)) {
                    if (mod == 1) out[pos + x->disp_at] = (uint8_t)(int8_t)((int8_t)b[x->disp_at] + 8);
                    else if (mod == 2) {
                        int32_t v;
                        memcpy(&v, b + x->disp_at, 4);
                        put32(out + pos + x->disp_at, (uint32_t)(v + 8));
                    }
                }
            }
            pos += x->len;
            if (last && (x->flow == HK_X86_RET || x->flow == HK_X86_JMP_IND || x->flow == HK_X86_STOP)) *runs_on = 0;
            break;
        }
        }
    }
    return pos;
}

size_t hk_place_move(const struct hk_code *c, const struct hk_place *p, uint64_t to, uint8_t *out, size_t cap, int *runs_on) {
    return hk_place_move_at(c, p, to, out, cap, runs_on, NULL);
}

size_t hk_place_move_at(const struct hk_code *c, const struct hk_place *p, uint64_t to, uint8_t *out, size_t cap, int *runs_on, uint8_t *offs) {
    if (p->why || !p->n) return 0;
    if (c->bits == 64) return move64(p, to, out, cap, runs_on, offs);
    if (c->bits != 32) return 0;
    const uint8_t *src = p->bytes;
    size_t pos = 0, o = 0;
    *runs_on = 1;
    for (int i = 0; i < p->n; o += p->ins[i].len, i++) {
        const struct hk_x86 *x = &p->ins[i];
        const uint8_t *b = src + o;
        const uint64_t ia = p->at + o, here = to + pos;
        const int last = i == p->n - 1;
        if (offs) offs[i] = (uint8_t)pos;
        if (pos + 16 > cap) return 0;
        const uint32_t t = (uint32_t)hk_x86_target(x, b, ia);
        switch (x->flow) {
        case HK_X86_JCC:   // jcc rel32, whichever form it was
            out[pos] = 0x0f, out[pos + 1] = (uint8_t)(0x80 | (x->opcode & 0x0f));
            put32(out + pos + 2, t - (uint32_t)(here + 6));
            pos += 6;
            break;
        case HK_X86_JMP:
            out[pos] = 0xe9;
            put32(out + pos + 1, t - (uint32_t)(here + 5));
            pos += 5;
            if (last) *runs_on = 0;
            break;
        case HK_X86_CALL:
            if (last) {   // push the address after the covered bytes; jmp: it returns into the game's code
                out[pos] = 0x68;
                put32(out + pos + 1, (uint32_t)(ia + x->len));
                out[pos + 5] = 0xe9;
                put32(out + pos + 6, t - (uint32_t)(here + 10));
                pos += 10;
                *runs_on = 0;
            } else {
                out[pos] = 0xe8;
                put32(out + pos + 1, t - (uint32_t)(here + 5));
                pos += 5;
            }
            break;
        default:
            memcpy(out + pos, b, x->len);
            pos += x->len;
            if (last && (x->flow == HK_X86_RET || x->flow == HK_X86_JMP_IND || x->flow == HK_X86_STOP)) *runs_on = 0;
            break;
        }
    }
    return pos;
}

const char *hk_place_why(int why) {
    switch (why) {
    case HK_PLACE_OK: return "fits";
    case HK_PLACE_NOT_CODE: return "isn't in the program's code";
    case HK_PLACE_UNKNOWN: return "an instruction HIRAKU doesn't know is among the bytes its jump would cover";
    case HK_PLACE_ENDS: return "the code ends (ret, jmp, int3) before the 5 bytes its jump needs: what follows may be another function's";
    case HK_PLACE_SHORT_LOOP: return "a loop, jecxz or xbegin is among the bytes its jump would cover (no longer form to move it as)";
    case HK_PLACE_FAR: return "a far jump or call (or sysenter, syscall) is among the bytes its jump would cover";
    case HK_PLACE_REL16: return "a jump or call with a 16-bit offset is among the bytes its jump would cover";
    case HK_PLACE_BRANCH_IN: return "a jump or call lands inside the bytes its jump would cover";
    case HK_PLACE_POINTER_IN: return "an address in the program points inside the bytes its jump would cover";
    case HK_PLACE_UNSURE: return "the code around it couldn't be made out, and a byte there could be a short jump into the bytes its jump would cover";
    case HK_PLACE_OVERLAP_HOOK: return "the bytes its jump would cover overlap another hook's";
    case HK_PLACE_OVERLAP_PATCH: return "the bytes its jump would cover overlap a [[patch]]'s";
    case HK_PLACE_NOT_YET: return "hooks in 64-bit code: not yet";
    case HK_PLACE_CALL_MOVE:
        return "a call among the bytes its jump would cover can't be moved so it returns into the game's code (an indirect call before the "
               "last instruction covered, or one through [rsp])";
    case HK_PLACE_REACH: return "an instruction among the bytes its jump would cover addresses a place more than 2 GB from HIRAKU's code";
    }
    return "?";
}

// ---- [[find]] ---------------------------------------------------------------------------------

size_t hk_find_pattern(const char *text, uint8_t *bytes, uint8_t *mask, size_t cap) {
    size_t n = 0;
    for (const char *p = text; *p;) {
        if (*p == ' ' || *p == '\t') {
            p++;
            continue;
        }
        if (!p[1] || n == cap) return 0;
        if (p[0] == '?' && p[1] == '?') bytes[n] = 0, mask[n] = 0;
        else {
            unsigned v = 0;
            for (int k = 0; k < 2; k++) {
                const char c = p[k];
                v = v << 4 | (unsigned)(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99);
            }
            if (v > 0xff) return 0;
            bytes[n] = (uint8_t)v, mask[n] = 0xff;
        }
        n++;
        p += 2;
    }
    return n && mask[0] ? n : 0;
}

static int matches(const uint8_t *m, const uint8_t *bytes, const uint8_t *mask, size_t n) {
    for (size_t i = 0; i < n; i++)
        if ((m[i] & mask[i]) != bytes[i]) return 0;
    return 1;
}

int hk_find_run(const struct hk_code *c, const uint8_t *bytes, const uint8_t *mask, size_t n, uint64_t lo, uint64_t hi, int nth, int64_t offset,
                int read, uint64_t *out, int *count) {
    *count = 0;
    uint64_t at = 0;
    const int want = nth > 0 ? nth : 1;
    for (int t = lo || hi ? -1 : 0; t < (lo || hi ? 0 : c->ntext); t++) {
        uint64_t a = t < 0 ? lo : c->base + c->text[t].lo, b = t < 0 ? hi : c->base + c->text[t].hi;
        if (a < c->base) a = c->base;
        if (b > c->base + c->size) b = c->base + c->size;
        for (uint64_t q = a; q + n <= b; q++) {
            const uint8_t *m = c->map + (q - c->base);
            if (m[0] != bytes[0] || !matches(m, bytes, mask, n)) continue;
            if (++*count == want) at = q;
        }
    }
    if (!*count || *count < want) return HK_FIND_NONE;
    if (!nth && *count > 1) return HK_FIND_MANY;
    at += (uint64_t)offset;
    if (read) {
        if (at < c->base || at + 6 > c->base + c->size) return HK_FIND_READ;
        const uint8_t *m = c->map + (at - c->base);
        if (read == 2) at = u32(m);
        else if (m[0] == 0xe8 || m[0] == 0xe9) at = at + 5 + (uint64_t)(int64_t)(int32_t)u32(m + 1);
        else if (m[0] == 0x0f && (m[1] & 0xf0) == 0x80) at = at + 6 + (uint64_t)(int64_t)(int32_t)u32(m + 2);
        else return HK_FIND_READ;
        if (c->bits == 32) at &= 0xffffffffu;
    }
    *out = at;
    return HK_FIND_OK;
}
