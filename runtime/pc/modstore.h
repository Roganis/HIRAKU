// SPDX-License-Identifier: GPL-3.0-or-later
// A mod's kept store (docs/MODS.md, "The kept store"; capability "store"): named strings and whole
// numbers a game script keeps from one run of the game to the next, in one small text file a mod in
// the game's save folder (<saves>/mod-store/<the mod's folder>.txt). Read once at the start; written
// by the game scripts' DLL (runtime/pc/gamescript.c) when it changed, a new file then a rename, so a
// PC switched off at the wall leaves the last whole file or the one before it, never half of one.
//
// The file (UTF-8 text, sorted by key, so the same store is the same file):
//   # HIRAKU mod store 1
//   KEY<tab>i<tab>-42          a whole number (64-bit)
//   KEY<tab>s<tab>TEXT         a string
//   # end 2                    the count: a file without it (cut short) isn't taken
// In keys and texts \\ \t \n \r and \xNN (other control bytes) stand for themselves; other bytes as
// they are. Limits (HK_STORE_*): 4096 entries, a key 1 to 128 bytes, a text 4096 bytes at most, 1 MB
// of keys and texts in all.
//
// Plain C, no Windows but the write (MoveFileEx there, rename elsewhere): the unit test runs it here.
// Not thread-safe: the caller holds its lock around each call.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HK_STORE_ENTRIES 4096
#define HK_STORE_KEY 128
#define HK_STORE_TEXT 4096
#define HK_STORE_BYTES (1u << 20)

enum { HK_STORE_NONE = 0, HK_STORE_INT = 1, HK_STORE_STR = 2 };
// hk_store_set's refusals
enum { HK_STORE_OK = 0, HK_STORE_FULL = 1, HK_STORE_KEY_SIZE = 2, HK_STORE_TEXT_SIZE = 3, HK_STORE_ALL_BYTES = 4 };

struct hk_store_entry {
    char *key;
    size_t klen;
    int type;
    int64_t i;
    char *s;
    size_t slen;
};
struct hk_store {
    struct hk_store_entry *e;
    int n, cap;
    size_t bytes;   // keys and texts
    int dirty;      // changed since it was last written (or read)
};

void hk_store_init(struct hk_store *st);
void hk_store_free(struct hk_store *st);
// The file's text taken in: 1 whole (its end line there, every line read), 0 not (*why says why:
// "cut short", "line 3 isn't one", "not a store"); st holds the lines read either way
int hk_store_parse(struct hk_store *st, const char *text, size_t n, char *why, size_t why_n);
// The store as the file's text (malloc'd, *n its length)
char *hk_store_text(const struct hk_store *st, size_t *n);
// An entry by key: its type (HK_STORE_NONE: none), *i or *s and *slen (the store's own bytes: valid
// until the next change)
int hk_store_get(const struct hk_store *st, const char *key, size_t klen, int64_t *i, const char **s, size_t *slen);
// Set (type HK_STORE_INT with i, HK_STORE_STR with s, slen; HK_STORE_NONE: removed): HK_STORE_OK or a
// refusal (the store as it was). A set to what it holds already changes nothing (not dirty)
int hk_store_set(struct hk_store *st, const char *key, size_t klen, int type, int64_t i, const char *s, size_t slen);
const char *hk_store_refusal(int r);   // a refusal in words

// The file at path read (its ".new" when the file isn't there or isn't whole and that one is: a run
// stopped between the two steps of a write): 1 read whole, 0 none or not whole (st empty, or with
// the lines read: *said says which, for the log; "" when there was no file)
int hk_store_load(struct hk_store *st, const char *path, char *said, size_t said_n);
// The text written safely: path.new written and flushed to the disk, then renamed over path. 1 done
int hk_store_write(const char *path, const char *text, size_t n);

#ifdef __cplusplus
}
#endif
