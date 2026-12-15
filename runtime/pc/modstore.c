// SPDX-License-Identifier: GPL-3.0-or-later
// A mod's kept store: its entries, its file's text, and the file written safely (modstore.h)
#include "modstore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

static const char HEADER[] = "# HIRAKU mod store 1";

void hk_store_init(struct hk_store *st) { memset(st, 0, sizeof *st); }

void hk_store_free(struct hk_store *st) {
    for (int k = 0; k < st->n; k++) free(st->e[k].key), free(st->e[k].s);
    free(st->e);
    hk_store_init(st);
}

static int cmp_key(const char *a, size_t an, const char *b, size_t bn) {
    const int c = memcmp(a, b, an < bn ? an : bn);
    return c ? c : an < bn ? -1 : an > bn;
}

// the entry with that key (*at its place), or where it would go (-1 returned)
static int find(const struct hk_store *st, const char *key, size_t klen, int *at) {
    int lo = 0, hi = st->n - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const int c = cmp_key(key, klen, st->e[mid].key, st->e[mid].klen);
        if (!c) {
            *at = mid;
            return mid;
        }
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    *at = lo;
    return -1;
}

int hk_store_get(const struct hk_store *st, const char *key, size_t klen, int64_t *i, const char **s, size_t *slen) {
    int at;
    if (find(st, key, klen, &at) < 0) return HK_STORE_NONE;
    const struct hk_store_entry *e = &st->e[at];
    if (e->type == HK_STORE_INT && i) *i = e->i;
    if (e->type == HK_STORE_STR) {
        if (s) *s = e->s;
        if (slen) *slen = e->slen;
    }
    return e->type;
}

int hk_store_set(struct hk_store *st, const char *key, size_t klen, int type, int64_t i, const char *s, size_t slen) {
    if (!klen || klen > HK_STORE_KEY) return HK_STORE_KEY_SIZE;
    if (type == HK_STORE_STR && slen > HK_STORE_TEXT) return HK_STORE_TEXT_SIZE;
    int at;
    const int k = find(st, key, klen, &at);
    if (type == HK_STORE_NONE) {
        if (k < 0) return HK_STORE_OK;
        struct hk_store_entry *e = &st->e[k];
        st->bytes -= e->klen + (e->type == HK_STORE_STR ? e->slen : 0);
        free(e->key), free(e->s);
        memmove(e, e + 1, sizeof *e * (size_t)(st->n - k - 1));
        st->n--;
        st->dirty = 1;
        return HK_STORE_OK;
    }
    if (k >= 0) {   // there: changed (or the same)
        struct hk_store_entry *e = &st->e[k];
        if (e->type == type && (type == HK_STORE_INT ? e->i == i : e->slen == slen && !memcmp(e->s, s, slen))) return HK_STORE_OK;
        const size_t was = e->type == HK_STORE_STR ? e->slen : 0, now = type == HK_STORE_STR ? slen : 0;
        if (st->bytes - was + now > HK_STORE_BYTES) return HK_STORE_ALL_BYTES;
        char *ns = NULL;
        if (type == HK_STORE_STR) {
            ns = malloc(slen ? slen : 1);
            if (!ns) return HK_STORE_ALL_BYTES;
            memcpy(ns, s, slen);
        }
        free(e->s);
        e->s = ns, e->slen = now, e->type = type, e->i = type == HK_STORE_INT ? i : 0;
        st->bytes = st->bytes - was + now;
        st->dirty = 1;
        return HK_STORE_OK;
    }
    if (st->n >= HK_STORE_ENTRIES) return HK_STORE_FULL;
    const size_t add = klen + (type == HK_STORE_STR ? slen : 0);
    if (st->bytes + add > HK_STORE_BYTES) return HK_STORE_ALL_BYTES;
    if (st->n == st->cap) {
        const int cap = st->cap ? 2 * st->cap : 64;
        struct hk_store_entry *ne = realloc(st->e, sizeof *ne * (size_t)cap);
        if (!ne) return HK_STORE_FULL;
        st->e = ne, st->cap = cap;
    }
    char *nk = malloc(klen), *ns = type == HK_STORE_STR ? malloc(slen ? slen : 1) : NULL;
    if (!nk || (type == HK_STORE_STR && !ns)) {
        free(nk), free(ns);
        return HK_STORE_FULL;
    }
    memcpy(nk, key, klen);
    if (ns) memcpy(ns, s, slen);
    memmove(&st->e[at + 1], &st->e[at], sizeof *st->e * (size_t)(st->n - at));
    st->e[at] = (struct hk_store_entry){nk, klen, type, type == HK_STORE_INT ? i : 0, ns, ns ? slen : 0};
    st->n++;
    st->bytes += add;
    st->dirty = 1;
    return HK_STORE_OK;
}

const char *hk_store_refusal(int r) {
    switch (r) {
    case HK_STORE_OK: return "kept";
    case HK_STORE_FULL: return "the store is full (4096 entries)";
    case HK_STORE_KEY_SIZE: return "a key is 1 to 128 bytes";
    case HK_STORE_TEXT_SIZE: return "a text is 4096 bytes at most";
    case HK_STORE_ALL_BYTES: return "the store's keys and texts are 1 MB at most";
    }
    return "?";
}

// ---- the text --------------------------------------------------------------------------------

struct buf { char *p; size_t n, cap; int bad; };
static void put(struct buf *b, const char *s, size_t n) {
    if (b->bad) return;
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->n + n + 1) cap *= 2;
        char *np = realloc(b->p, cap);
        if (!np) {
            b->bad = 1;
            return;
        }
        b->p = np, b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}
static void put_escaped(struct buf *b, const char *s, size_t n) {
    for (size_t k = 0; k < n; k++) {
        const unsigned char c = (unsigned char)s[k];
        char e[5];
        if (c == '\\') put(b, "\\\\", 2);
        else if (c == '\t') put(b, "\\t", 2);
        else if (c == '\n') put(b, "\\n", 2);
        else if (c == '\r') put(b, "\\r", 2);
        else if (c < 0x20 || c == 0x7f) snprintf(e, sizeof e, "\\x%02x", c), put(b, e, 4);
        else put(b, (const char *)&s[k], 1);
    }
}

char *hk_store_text(const struct hk_store *st, size_t *n) {
    struct buf b = {0};
    put(&b, HEADER, sizeof HEADER - 1);
    put(&b, "\n", 1);
    for (int k = 0; k < st->n; k++) {
        const struct hk_store_entry *e = &st->e[k];
        put_escaped(&b, e->key, e->klen);
        if (e->type == HK_STORE_INT) {
            char v[32];
            const int len = snprintf(v, sizeof v, "\ti\t%lld\n", (long long)e->i);
            put(&b, v, (size_t)len);
        } else {
            put(&b, "\ts\t", 3);
            put_escaped(&b, e->s, e->slen);
            put(&b, "\n", 1);
        }
    }
    char end[40];
    const int len = snprintf(end, sizeof end, "# end %d\n", st->n);
    put(&b, end, (size_t)len);
    if (b.bad) {
        free(b.p);
        return NULL;
    }
    *n = b.n;
    return b.p;
}

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
// [s, end) unescaped into out (as long or shorter): its length, or -1 when it isn't written so
static long unescape(const char *s, const char *end, char *out) {
    long n = 0;
    while (s < end) {
        if (*s != '\\') {
            out[n++] = *s++;
            continue;
        }
        if (s + 1 >= end) return -1;
        const char c = s[1];
        if (c == '\\') out[n++] = '\\', s += 2;
        else if (c == 't') out[n++] = '\t', s += 2;
        else if (c == 'n') out[n++] = '\n', s += 2;
        else if (c == 'r') out[n++] = '\r', s += 2;
        else if (c == 'x' && s + 4 <= end && hexval(s[2]) >= 0 && hexval(s[3]) >= 0)
            out[n++] = (char)(hexval(s[2]) << 4 | hexval(s[3])), s += 4;
        else return -1;
    }
    return n;
}

int hk_store_parse(struct hk_store *st, const char *text, size_t n, char *why, size_t why_n) {
    const char *p = text, *end = text + n;
    int line = 0, ended = 0, count = -1;
    if (why_n) why[0] = 0;
    char *key = malloc(HK_STORE_KEY * 4 + 8), *val = malloc(HK_STORE_TEXT * 4 + 8);
    if (!key || !val) {
        free(key), free(val);
        if (why_n) snprintf(why, why_n, "no memory to read it");
        return 0;
    }
    int ok = 1;
    while (p < end && ok) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        const char *l = p;
        p = nl ? nl + 1 : end;
        line++;
        if (le > l && le[-1] == '\r') le--;
        if (line == 1) {
            if ((size_t)(le - l) != sizeof HEADER - 1 || memcmp(l, HEADER, sizeof HEADER - 1)) {
                if (why_n) snprintf(why, why_n, "not a mod store (its first line)");
                ok = 0;
            }
            continue;
        }
        if (ended) {
            if (le > l) {
                if (why_n) snprintf(why, why_n, "line %d after its end", line);
                ok = 0;
            }
            continue;
        }
        if (le == l) continue;
        if (*l == '#') {
            if (le - l > 6 && !memcmp(l, "# end ", 6)) ended = 1, count = atoi(l + 6);
            continue;
        }
        const char *t1 = memchr(l, '\t', (size_t)(le - l));
        const char *t2 = t1 ? memchr(t1 + 1, '\t', (size_t)(le - t1 - 1)) : NULL;
        if (!t1 || !t2 || t2 != t1 + 2 || (t1[1] != 'i' && t1[1] != 's') || t1 - l > HK_STORE_KEY * 4 || le - t2 - 1 > HK_STORE_TEXT * 4) {
            if (why_n) snprintf(why, why_n, "line %d isn't an entry", line);
            ok = 0;
            break;
        }
        const long kn = unescape(l, t1, key);
        long vn = 0;
        int64_t iv = 0;
        if (t1[1] == 'i') {
            char num[32];
            const size_t len = (size_t)(le - t2 - 1);
            char *e = NULL;
            if (len && len < sizeof num) {
                memcpy(num, t2 + 1, len), num[len] = 0;
                iv = strtoll(num, &e, 10);
            }
            if (!e || *e) vn = -1;
        } else {
            vn = unescape(t2 + 1, le, val);
        }
        if (kn <= 0 || vn < 0 ||
            hk_store_set(st, key, (size_t)kn, t1[1] == 'i' ? HK_STORE_INT : HK_STORE_STR, iv, val, (size_t)vn) != HK_STORE_OK) {
            if (why_n) snprintf(why, why_n, "line %d isn't an entry this store takes", line);
            ok = 0;
        }
    }
    free(key), free(val);
    if (ok && !line) {
        if (why_n) snprintf(why, why_n, "empty");
        ok = 0;
    }
    if (ok && !ended) {
        if (why_n) snprintf(why, why_n, "cut short (no end line)");
        ok = 0;
    }
    if (ok && count != st->n) {
        if (why_n) snprintf(why, why_n, "its end line counts %d entries, it has %d", count, st->n);
        ok = 0;
    }
    st->dirty = 0;
    return ok;
}

// ---- the file --------------------------------------------------------------------------------

static char *read_all(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *t = NULL;
    size_t cap = 0;
    *n = 0;
    for (;;) {
        if (*n + 4096 + 1 > cap) {
            char *nt = realloc(t, cap = cap ? 2 * cap : 8192);
            if (!nt) break;
            t = nt;
        }
        const size_t got = fread(t + *n, 1, 4096, f);
        *n += got;
        if (!got) break;
        if (*n > HK_STORE_BYTES * 5u) break;   // (no store is this big: escaped bytes four times at most)
    }
    fclose(f);
    if (t) t[*n] = 0;
    return t;
}

int hk_store_load(struct hk_store *st, const char *path, char *said, size_t said_n) {
    if (said_n) said[0] = 0;
    // its new copy first: one that is whole is the last write, stopped before its rename (a copy cut
    // short is a write stopped before its end: the file is then the last whole one)
    char alt[1024];
    snprintf(alt, sizeof alt, "%s.new", path);
    const char *paths[2] = {alt, path};
    char why[2][128] = {"", ""};
    int there[2] = {0, 0};
    for (int k = 0; k < 2; k++) {
        size_t n = 0;
        char *t = read_all(paths[k], &n);
        if (!t) continue;
        there[k] = 1;
        struct hk_store tmp;
        hk_store_init(&tmp);
        const int whole = hk_store_parse(&tmp, t, n, why[k], sizeof why[k]);
        free(t);
        if (whole || k == 1) {   // (the file not whole: the lines read of it kept)
            hk_store_free(st);
            *st = tmp;
        } else {
            hk_store_free(&tmp);
        }
        if (whole && k == 0) {
            if (said_n) snprintf(said, said_n, "%s: its new copy taken (a write stopped before its rename)", path);
            st->dirty = 1;   // (written again as the store's file)
            return 1;
        }
        if (whole) return 1;
    }
    if (there[1] && said_n) snprintf(said, said_n, "%s is %s: %d entries of it taken", path, why[1], st->n);
    return 0;
}

int hk_store_write(const char *path, const char *text, size_t n) {
    char tmp[1024];
    if (snprintf(tmp, sizeof tmp, "%s.new", path) >= (int)sizeof tmp) return 0;
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    int ok = fwrite(text, 1, n, f) == n && fflush(f) == 0;
#ifdef _WIN32
    if (ok) ok = FlushFileBuffers((HANDLE)_get_osfhandle(_fileno(f))) != 0;
#else
    if (ok) ok = fsync(fileno(f)) == 0;
#endif
    ok = fclose(f) == 0 && ok;
    if (!ok) {
        remove(tmp);
        return 0;
    }
#ifdef _WIN32
    return MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(tmp, path) == 0;
#endif
}
