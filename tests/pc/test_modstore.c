// SPDX-License-Identifier: GPL-3.0-or-later
// A mod's kept store (runtime/pc/modstore.h: hk.store_get/hk.store_set, capability "store"): entries
// set, changed, let go; its limits; its file's text (sorted, escaped, its end line), read back the
// same; a file cut short, a wrong first line, a count that doesn't match; the safe write (a new copy
// then a rename) and the read that takes a whole new copy left by a write stopped before its rename,
// and leaves one cut short.
//
//   test_modstore SCRATCH_DIR      exit 0 when all hold
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "modstore.h"

static int checks, failed;
#define CHECK(c)                                                                     \
    do {                                                                             \
        checks++;                                                                    \
        if (!(c)) failed++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
    } while (0)

static int set_i(struct hk_store *st, const char *k, int64_t v) { return hk_store_set(st, k, strlen(k), HK_STORE_INT, v, NULL, 0); }
static int set_s(struct hk_store *st, const char *k, const char *v) { return hk_store_set(st, k, strlen(k), HK_STORE_STR, 0, v, strlen(v)); }
static int64_t get_i(struct hk_store *st, const char *k) {
    int64_t v = -999;
    return hk_store_get(st, k, strlen(k), &v, NULL, NULL) == HK_STORE_INT ? v : -999;
}
static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (f) fputs(text, f), fclose(f);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    struct hk_store st;
    hk_store_init(&st);
    // set, get, change, the same again, let go
    CHECK(set_i(&st, "count", 3) == HK_STORE_OK && st.dirty && get_i(&st, "count") == 3);
    st.dirty = 0;
    CHECK(set_i(&st, "count", 3) == HK_STORE_OK && !st.dirty);   // (the same: nothing to write)
    CHECK(set_i(&st, "count", INT64_MIN) == HK_STORE_OK && st.dirty && get_i(&st, "count") == INT64_MIN);
    const char *s = NULL;
    size_t sn = 0;
    CHECK(set_s(&st, "count", "now a text") == HK_STORE_OK && hk_store_get(&st, "count", 5, NULL, &s, &sn) == HK_STORE_STR && sn == 10 &&
          !memcmp(s, "now a text", 10));
    CHECK(hk_store_set(&st, "count", 5, HK_STORE_NONE, 0, NULL, 0) == HK_STORE_OK && hk_store_get(&st, "count", 5, NULL, NULL, NULL) == HK_STORE_NONE);
    CHECK(st.n == 0 && st.bytes == 0);
    CHECK(hk_store_set(&st, "none", 4, HK_STORE_NONE, 0, NULL, 0) == HK_STORE_OK);   // (letting go of nothing)
    // limits: a key 1 to 128 bytes, a text 4096, 4096 entries, 1 MB in all
    char big[5000];
    memset(big, 'k', sizeof big);
    CHECK(hk_store_set(&st, big, 128, HK_STORE_INT, 1, NULL, 0) == HK_STORE_OK);
    CHECK(hk_store_set(&st, big, 129, HK_STORE_INT, 1, NULL, 0) == HK_STORE_KEY_SIZE && hk_store_set(&st, "", 0, HK_STORE_INT, 1, NULL, 0) == HK_STORE_KEY_SIZE);
    CHECK(hk_store_set(&st, "t", 1, HK_STORE_STR, 0, big, 4096) == HK_STORE_OK && hk_store_set(&st, "t", 1, HK_STORE_STR, 0, big, 4097) == HK_STORE_TEXT_SIZE);
    hk_store_free(&st);
    char key[32];
    int r = HK_STORE_OK;
    for (int i = 0; i < HK_STORE_ENTRIES && r == HK_STORE_OK; i++) snprintf(key, sizeof key, "player %05d", i), r = set_i(&st, key, i);
    CHECK(r == HK_STORE_OK && st.n == HK_STORE_ENTRIES && set_i(&st, "one more", 1) == HK_STORE_FULL && get_i(&st, "player 04095") == 4095);
    CHECK(set_i(&st, "player 00000", 7) == HK_STORE_OK && get_i(&st, "player 00000") == 7);   // (full: a change still is one)
    hk_store_free(&st);
    r = HK_STORE_OK;
    for (int i = 0; i < 300 && r == HK_STORE_OK; i++) snprintf(key, sizeof key, "%d", i), r = hk_store_set(&st, key, strlen(key), HK_STORE_STR, 0, big, 4096);
    CHECK(r == HK_STORE_ALL_BYTES && st.bytes <= HK_STORE_BYTES);
    hk_store_free(&st);

    // the text: sorted, escaped, an end line; read back the same
    set_s(&st, "zeta", "tab\there\nline\r \\ \x01 caf\xc3\xa9");
    set_i(&st, "alpha", -42);
    hk_store_set(&st, "key\twith\ttabs", 13, HK_STORE_INT, 9, NULL, 0);
    set_s(&st, "empty", "");
    size_t n = 0;
    char *text = hk_store_text(&st, &n);
    const char *want = "# HIRAKU mod store 1\nalpha\ti\t-42\nempty\ts\t\nkey\\twith\\ttabs\ti\t9\nzeta\ts\ttab\\there\\nline\\r \\\\ \\x01 caf\xc3\xa9\n# end 4\n";
    CHECK(text && n == strlen(want) && !strcmp(text, want));
    struct hk_store back;
    hk_store_init(&back);
    char why[128];
    CHECK(hk_store_parse(&back, text, n, why, sizeof why) == 1 && back.n == 4 && !back.dirty);
    size_t n2 = 0;
    char *text2 = hk_store_text(&back, &n2);
    CHECK(text2 && n2 == n && !memcmp(text, text2, n));
    CHECK(hk_store_get(&back, "zeta", 4, NULL, &s, &sn) == HK_STORE_STR && sn == strlen("tab\there\nline\r \\ \x01 caf\xc3\xa9"));
    free(text2);
    hk_store_free(&back);
    // ... refused: cut short (no end line), a wrong first line, a count that doesn't match, a broken line
    CHECK(hk_store_parse(&back, text, n - 8, why, sizeof why) == 0 && strstr(why, "cut short") && back.n == 4);
    hk_store_free(&back);
    CHECK(hk_store_parse(&back, "not a store\n# end 0\n", 20, why, sizeof why) == 0 && strstr(why, "first line"));
    hk_store_free(&back);
    const char *miscount = "# HIRAKU mod store 1\na\ti\t1\n# end 2\n";
    CHECK(hk_store_parse(&back, miscount, strlen(miscount), why, sizeof why) == 0 && strstr(why, "counts 2"));
    hk_store_free(&back);
    const char *broken = "# HIRAKU mod store 1\na\tx\t1\n# end 1\n";
    CHECK(hk_store_parse(&back, broken, strlen(broken), why, sizeof why) == 0 && strstr(why, "line 2"));
    hk_store_free(&back);
    const char *badnum = "# HIRAKU mod store 1\na\ti\t12x\n# end 1\n";
    CHECK(hk_store_parse(&back, badnum, strlen(badnum), why, sizeof why) == 0);
    hk_store_free(&back);
    const char *crlf = "# HIRAKU mod store 1\r\na\ti\t5\r\n# end 1\r\n";   // (an editor's line ends)
    CHECK(hk_store_parse(&back, crlf, strlen(crlf), why, sizeof why) == 1 && get_i(&back, "a") == 5);
    hk_store_free(&back);

    // the file: written safely, read back; no file: empty, nothing said
    char path[1024], alt[1100], said[400];
    snprintf(path, sizeof path, "%s/test-store.txt", dir);
    snprintf(alt, sizeof alt, "%s.new", path);
    remove(path), remove(alt);
    CHECK(hk_store_load(&back, path, said, sizeof said) == 0 && back.n == 0 && !said[0]);
    CHECK(hk_store_write(path, text, n) == 1);
    FILE *f = fopen(alt, "rb");
    CHECK(!f);   // (renamed: no new copy left)
    if (f) fclose(f);
    CHECK(hk_store_load(&back, path, said, sizeof said) == 1 && back.n == 4 && !said[0] && get_i(&back, "alpha") == -42);
    hk_store_free(&back);
    // ... a write stopped before its rename: the whole new copy taken (and made the file at the next write)
    write_file(alt, "# HIRAKU mod store 1\nalpha\ti\t43\n# end 1\n");
    CHECK(hk_store_load(&back, path, said, sizeof said) == 1 && back.n == 1 && get_i(&back, "alpha") == 43 && back.dirty && strstr(said, "new copy"));
    hk_store_free(&back);
    // ... a write stopped before its end: the new copy cut short, the file as it was
    write_file(alt, "# HIRAKU mod store 1\nalpha\ti\t44\n");
    CHECK(hk_store_load(&back, path, said, sizeof said) == 1 && back.n == 4 && get_i(&back, "alpha") == -42);
    hk_store_free(&back);
    remove(alt);
    // ... the file itself cut short (a disk that lost its end): the entries read of it kept, said
    write_file(path, "# HIRAKU mod store 1\nalpha\ti\t1\nbeta\ti\t2\n");
    CHECK(hk_store_load(&back, path, said, sizeof said) == 0 && back.n == 2 && strstr(said, "cut short") && strstr(said, "2 entries"));
    hk_store_free(&back);
    remove(path);
    free(text);
    hk_store_free(&st);
    printf("test_modstore: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
