// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit loader's fallback face for missing letters (runtime/pc64/glyphs.c) on this program's own
// GDI imports, as the loader hooks a game's: a face registered from memory as a game registers its
// own (a made-up one: tests/pc/test_glyphs.sh makes it with fontTools: 'A' inked, U+00E9 in its cmap
// but empty, U+00E7 not in it), asked for its letters through GetGlyphOutlineW and GetGlyphOutlineA
// before and after the hooks. First what GDI itself gives for the missing letters (Wine fills them
// from a face of its own, Windows doesn't: printed, not checked), then with a [[font]] rule: the
// face's own letters as they were, the missing ones exactly the fallback's at the same em (bitmap,
// advance, box, origin), the narrow path's too, a space left alone, and a rule for another face
// changing nothing. Runs under Wine (the test) and on Windows (the VM probe):
//   test_glyphs.exe FONT_FILE FACE FALLBACK_FAMILY
#include "pc64.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

void pc64_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    fputs("log: ", stdout);
    vprintf(fmt, a);
    fputc('\n', stdout);
    va_end(a);
}

static int checks, failed;
#define CHECK(c, ...)                                                    \
    do {                                                                 \
        checks++;                                                        \
        printf("%s", (c) ? "ok    " : "FAIL  ");                         \
        printf(__VA_ARGS__);                                             \
        printf("\n");                                                    \
        if (!(c)) failed++;                                              \
    } while (0)

static const MAT2 ID = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};

// A glyph as GetGlyphOutline gives it: its size, metrics and a sum of its bytes. Called as a game
// calls it, through the import's slot read each time (the compiler takes a dllimport's address for a
// constant and may keep it from before the hooks)
typedef DWORD(WINAPI *ggo_fn)(HDC, UINT, UINT, LPGLYPHMETRICS, DWORD, LPVOID, const MAT2 *);
static void **g_slot_w, **g_slot_a;
static DWORD ggo(int narrow, HDC dc, UINT c, GLYPHMETRICS *gm, DWORD n, void *buf) {
    ggo_fn f = (ggo_fn) * (void *volatile *)(narrow ? g_slot_a : g_slot_w);
    return f(dc, c, GGO_GRAY8_BITMAP, gm, n, buf, &ID);
}
struct glyph {
    DWORD n;
    GLYPHMETRICS gm;
    unsigned sum, ink;
};
static struct glyph get(HDC dc, UINT c, int narrow) {
    static BYTE buf[1 << 18];
    struct glyph g;
    memset(&g, 0, sizeof g);
    const DWORD need = ggo(narrow, dc, c, &g.gm, 0, NULL);
    g.n = need;
    if (need == GDI_ERROR || need > sizeof buf) return g;
    if (need) {
        memset(buf, 0, need);
        const DWORD r = ggo(narrow, dc, c, &g.gm, need, buf);
        if (r == GDI_ERROR) g.n = GDI_ERROR;
    }
    for (DWORD i = 0; i < need; i++) g.sum = g.sum * 31 + buf[i], g.ink += buf[i];
    return g;
}
static int same(struct glyph a, struct glyph b) {
    return a.n == b.n && a.sum == b.sum && a.gm.gmBlackBoxX == b.gm.gmBlackBoxX && a.gm.gmBlackBoxY == b.gm.gmBlackBoxY &&
           a.gm.gmptGlyphOrigin.x == b.gm.gmptGlyphOrigin.x && a.gm.gmptGlyphOrigin.y == b.gm.gmptGlyphOrigin.y && a.gm.gmCellIncX == b.gm.gmCellIncX;
}
static void show(const char *what, UINT c, struct glyph g) {
    if (g.n == GDI_ERROR) printf("      %s U+%04X: GDI_ERROR\n", what, c);
    else
        printf("      %s U+%04X: %lu bytes, ink %u, box %ux%u at (%ld,%ld), advance %d\n", what, c, (unsigned long)g.n, g.ink, g.gm.gmBlackBoxX,
               g.gm.gmBlackBoxY, (long)g.gm.gmptGlyphOrigin.x, (long)g.gm.gmptGlyphOrigin.y, g.gm.gmCellIncX);
}
// (the fallback bold: the rule's weight 700, unlike the regular face Wine fills missing letters from)
static HFONT font_w(const wchar_t *face, int height, int charset, int weight) {
    LOGFONTW lf;
    memset(&lf, 0, sizeof lf);
    lf.lfHeight = height;
    lf.lfWeight = weight;
    lf.lfCharSet = (BYTE)charset;
    lf.lfQuality = ANTIALIASED_QUALITY;
    wcsncpy(lf.lfFaceName, face, LF_FACESIZE - 1);
    return CreateFontIndirectW(&lf);
}
static HFONT font(const wchar_t *face, int height, int charset) { return font_w(face, height, charset, FW_NORMAL); }
static wchar_t *wide(const char *s) {
    static wchar_t w[4][256];
    static int k;
    wchar_t *o = w[k++ & 3];
    MultiByteToWideChar(CP_UTF8, 0, s, -1, o, 256);
    return o;
}

int main(int argc, char **argv) {
    if (argc < 4) {
        printf("test_glyphs FONT_FILE FACE FALLBACK\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    g_slot_w = pc64_import_slot(GetModuleHandleW(NULL), "gdi32.dll", "GetGlyphOutlineW");
    g_slot_a = pc64_import_slot(GetModuleHandleW(NULL), "gdi32.dll", "GetGlyphOutlineA");
    if (!g_slot_w || !g_slot_a) return printf("this program doesn't import GetGlyphOutlineW/A\n"), 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return printf("no %s\n", argv[1]), 2;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, f) != (size_t)size) return 2;
    fclose(f);
    DWORD faces = 0;
    HANDLE added = AddFontMemResourceEx(data, (DWORD)size, NULL, &faces);   // (as a game registers its own)
    printf("      the face's file: %lu faces registered (%p)\n", (unsigned long)faces, added);
    const wchar_t *face = wide(argv[2]), *fb = wide(argv[3]);
    HDC dc = CreateCompatibleDC(NULL);
    HFONT game = font(face, -40, DEFAULT_CHARSET), game_narrow = font(face, -40, ANSI_CHARSET), fallback = font_w(fb, -40, DEFAULT_CHARSET, FW_BOLD);
    wchar_t got[LF_FACESIZE] = L"";
    SelectObject(dc, game);
    GetTextFaceW(dc, LF_FACESIZE, got);
    CHECK(!_wcsicmp(got, face), "the made-up face is there");
    const UINT letters[] = {'A', 0xe9, 0xe7, 0x153, ' '};
    struct glyph before[5], before_a, ref[5];
    printf("      before the hooks (GDI as it is), the game's face at 40 px:\n");
    for (int i = 0; i < 5; i++) {
        WORD gi = 0;
        wchar_t w = (wchar_t)letters[i];
        GetGlyphIndicesW(dc, &w, 1, &gi, GGI_MARK_NONEXISTING_GLYPHS);
        before[i] = get(dc, letters[i], 0);
        printf("      U+%04X glyph index %s%u\n", letters[i], gi == 0xffff ? "NONE " : "", gi);
        show("GetGlyphOutlineW", letters[i], before[i]);
    }
    SelectObject(dc, game_narrow);
    wchar_t narrow_face[LF_FACESIZE] = L"";
    GetTextFaceW(dc, LF_FACESIZE, narrow_face);
    const int narrow_same = !_wcsicmp(narrow_face, face);   // (a face without Latin-1 is another face in a code page 1252 font)
    before_a = get(dc, 0xe9, 1);
    struct glyph before_aa = get(dc, 'A', 1);
    show("GetGlyphOutlineA (code page 1252)", 0xe9, before_a);
    printf("      the face in a code page 1252 font: GDI gives \"%ls\"\n", narrow_face);
    SelectObject(dc, fallback);
    GetTextFaceW(dc, LF_FACESIZE, got);
    printf("      the fallback \"%s\": GDI gives \"%ls\"\n", argv[3], got);
    for (int i = 0; i < 5; i++) ref[i] = get(dc, letters[i], 0);
    show("the fallback's own", 0xe9, ref[1]);

    // the rules: one for a face the program hasn't (never taken), one for every face
    char list[MAX_PATH];
    GetTempPathA(sizeof list, list);
    strcat(list, "hk-test-glyphs.txt");
    FILE *l = fopen(list, "wb");
    fprintf(l, "%s\t-\tNo Such Game Face\t0\t1\t0\t-\n%s\t-\t-\t700\t1\t0\t-\n", argv[3], argv[3]);
    fclose(l);
    char env[MAX_PATH + 32];
    snprintf(env, sizeof env, "HK_PC64_FONTS=%s", list);
    _putenv(env);
    pc64_glyphs_install(GetModuleHandleW(NULL));
    remove(list);
    SelectObject(dc, game);
    struct glyph after[5];
    for (int i = 0; i < 5; i++) after[i] = get(dc, letters[i], 0);
    CHECK(same(after[0], before[0]) && after[0].ink, "'A', in the face: as it was");
    CHECK(same(after[1], ref[1]) && ref[1].ink, "U+00E9, empty in the face: the fallback's glyph, metrics and all");
    CHECK(same(after[2], ref[2]) && ref[2].ink, "U+00E7, not in the face: the fallback's");
    printf("      (GDI's own answer for U+00E7 was %s the fallback's)\n", same(before[2], ref[2]) ? "the same as" : "not");
    CHECK(same(after[3], ref[3]) && ref[3].ink, "U+0153: the fallback's");
    CHECK(same(after[4], before[4]), "a space: as it was");
    show("after: GetGlyphOutlineW", 0xe9, after[1]);
    SelectObject(dc, game_narrow);
    struct glyph after_a = get(dc, 0xe9, 1);
    if (narrow_same) CHECK(same(after_a, ref[1]), "GetGlyphOutlineA 0xE9 in a code page 1252 font: the fallback's U+00E9");
    else CHECK(same(after_a, before_a), "GetGlyphOutlineA 0xE9 in a code page 1252 font that is another face (which has it): as it was");
    struct glyph after_aa = get(dc, 'A', 1);
    SelectObject(dc, game);
    CHECK(same(after_aa, before_aa), "GetGlyphOutlineA 'A': as it was");
    // the fallback's own font: its letters as they are
    SelectObject(dc, fallback);
    CHECK(same(get(dc, 0xe9, 0), ref[1]), "the fallback face itself: unchanged");
    // another size: the fallback made at that em
    HFONT small = font(face, -18, DEFAULT_CHARSET), small_fb = font_w(fb, -18, DEFAULT_CHARSET, FW_BOLD);
    SelectObject(dc, small_fb);
    struct glyph sref = get(dc, 0xe9, 0);
    SelectObject(dc, small);
    CHECK(same(get(dc, 0xe9, 0), sref), "at 18 px: the fallback's 18 px glyph");
    SelectObject(dc, GetStockObject(SYSTEM_FONT));
    DeleteObject(small), DeleteObject(small_fb), DeleteObject(game), DeleteObject(game_narrow), DeleteObject(fallback);
    DeleteDC(dc);
    if (added) RemoveFontMemResourceEx(added);
    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
