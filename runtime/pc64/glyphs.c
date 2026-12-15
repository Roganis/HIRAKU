// SPDX-License-Identifier: GPL-3.0-or-later
// A fallback face for the letters a game's own faces lack (docs/MODS.md, "[[font]]"): a 64-bit PC
// game that draws its text a glyph at a time through GDI (GetGlyphOutlineW, or GetGlyphOutlineA with
// Shift-JIS codes) gets each letter its selected face hasn't from the face a mod names instead, at
// the game font's em size, its advance, box and origin as that face draws it (the baseline is
// shared), so the game's glyph cache lays it out as any other. "Hasn't" is decided here, the same on
// Wine and on Windows (Wine fills a missing glyph from a system face of its own, Windows draws the
// face's missing-glyph box or nothing): the face's cmap has no glyph for it (GetGlyphIndicesW,
// GGI_MARK_NONEXISTING_GLYPHS), or its glyph has no ink while the letter isn't a space. Each letter's
// answer is kept per font. hiraku-pc's HK_PC64_FONTS names the faces, a line each:
//   FALLBACK<tab>FILE<tab>FOR<tab>WEIGHT<tab>SCALE<tab>RISE<tab>CHARS   (UTF-8; "-" for none)
// FILE a font file registered for this process only (else an installed family); FOR the game's face
// it is for (else every face); WEIGHT 0 the game font's own; CHARS the letters it is for (else any).
// Without that list nothing is hooked: the game's GDI calls stay as they are.
#include "pc64.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct rule {
    wchar_t face[LF_FACESIZE], for_face[LF_FACESIZE];
    wchar_t *chars;   // NULL: any
    int weight, ok;
    double scale, rise;
};
static struct rule *g_rules;
static int g_nrules;

// A game font as GDI has it (its LOGFONT's fields that size and shape it), its rule, the fallback
// made for it, and each letter's answer (seen, then missing: from the fallback)
struct entry {
    LOGFONTW key;
    int rule, em;
    HFONT fb;
    uint32_t seen[2048], from_fb[2048];   // (one bit a letter of the BMP)
};
#define ENTRIES 64
static struct entry *g_cache[ENTRIES];
static int g_ncache, g_evict;
static CRITICAL_SECTION g_lock;
static int g_said;
static const MAT2 g_ident = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};

static DWORD(WINAPI *r_GetGlyphOutlineW)(HDC, UINT, UINT, LPGLYPHMETRICS, DWORD, LPVOID, const MAT2 *);
static DWORD(WINAPI *r_GetGlyphOutlineA)(HDC, UINT, UINT, LPGLYPHMETRICS, DWORD, LPVOID, const MAT2 *);

static int same_key(const LOGFONTW *a, const LOGFONTW *b) {
    return a->lfHeight == b->lfHeight && a->lfWidth == b->lfWidth && a->lfWeight == b->lfWeight && a->lfItalic == b->lfItalic &&
           a->lfEscapement == b->lfEscapement && a->lfQuality == b->lfQuality && a->lfCharSet == b->lfCharSet &&
           !wcsncmp(a->lfFaceName, b->lfFaceName, LF_FACESIZE);   // (another character set can be another face)
}
static void utf8(const wchar_t *w, char *out, int size) {
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, size, NULL, NULL)) out[0] = 0;
}
// Whether a letter is a space of some kind (an empty glyph is its right glyph) or a control
static int blank(UINT c) {
    return c <= 0x20 || (c >= 0x7f && c <= 0xa0) || c == 0xad || c == 0x1680 || (c >= 0x2000 && c <= 0x200f) || (c >= 0x2028 && c <= 0x202f) ||
           c == 0x205f || (c >= 0x2060 && c <= 0x206f) || c == 0x3000 || c == 0xfeff || (c >= 0xfe00 && c <= 0xfe0f);
}

// The rule for a game font's face: the one for that face, else the one for every face; -1 none
static int rule_for(const wchar_t *face) {
    int any = -1;
    for (int i = 0; i < g_nrules; i++) {
        if (!g_rules[i].ok) continue;
        if (g_rules[i].for_face[0] && !_wcsnicmp(g_rules[i].for_face, face, LF_FACESIZE)) return i;
        if (!g_rules[i].for_face[0] && any < 0) any = i;
    }
    return any;
}

// The DC's font's entry (made the first time: its fallback at the same em), under g_lock; NULL when
// no rule is for its face
static struct entry *entry_for(HDC dc) {
    LOGFONTW lf;
    HGDIOBJ font = GetCurrentObject(dc, OBJ_FONT);
    if (!font || GetObjectW(font, sizeof lf, &lf) != sizeof lf) return NULL;
    lf.lfFaceName[LF_FACESIZE - 1] = 0;
    for (int i = 0; i < g_ncache; i++)
        if (same_key(&g_cache[i]->key, &lf)) return g_cache[i]->rule >= 0 ? g_cache[i] : NULL;
    struct entry *e;
    if (g_ncache < ENTRIES) {
        e = calloc(1, sizeof *e);
        if (!e) return NULL;
        g_cache[g_ncache++] = e;
    } else {   // (a game making more fonts than this: the oldest made again when asked for)
        e = g_cache[g_evict++ % ENTRIES];
        if (e->fb) DeleteObject(e->fb);
        memset(e, 0, sizeof *e);
    }
    e->key = lf;
    e->rule = rule_for(lf.lfFaceName);
    if (e->rule < 0) return NULL;
    const struct rule *r = &g_rules[e->rule];
    TEXTMETRICW tm;
    e->em = GetTextMetricsW(dc, &tm) ? tm.tmHeight - tm.tmInternalLeading : (lf.lfHeight < 0 ? -lf.lfHeight : lf.lfHeight);
    LOGFONTW f = lf;
    f.lfHeight = -(LONG)lround(e->em * r->scale);
    f.lfWidth = lf.lfWidth ? (LONG)lround(lf.lfWidth * r->scale) : 0;
    if (r->weight) f.lfWeight = r->weight;
    f.lfCharSet = DEFAULT_CHARSET;
    memcpy(f.lfFaceName, r->face, sizeof f.lfFaceName);
    e->fb = CreateFontIndirectW(&f);
    if (!e->fb) e->rule = -1;
    return e->rule >= 0 ? e : NULL;
}

// Whether the letter c comes from the entry's fallback (the DC's face lacks it, the fallback has it)
static int from_fallback(HDC dc, struct entry *e, UINT c) {
    const struct rule *r = &g_rules[e->rule];
    if (c > 0xffff || blank(c) || (r->chars && !wcschr(r->chars, (wchar_t)c))) return 0;
    const uint32_t bit = 1u << (c & 31);
    if (e->seen[c >> 5] & bit) return (e->from_fb[c >> 5] & bit) != 0;
    e->seen[c >> 5] |= bit;
    wchar_t w = (wchar_t)c;
    WORD gi = 0;
    int missing;
    if (GetGlyphIndicesW(dc, &w, 1, &gi, GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR) missing = 0;
    else if (gi == 0xffff || gi == 0) missing = 1;   // (0: .notdef, which Windows gives for some faces' missing letters)
    else {   // in the cmap: missing when its picture has no ink (an empty glyph is 0 bytes, or a blank 1x1 on Wine)
        GLYPHMETRICS gm;
        const DWORD n = r_GetGlyphOutlineW(dc, c, GGO_GRAY8_BITMAP, &gm, 0, NULL, &g_ident);
        BYTE *px = n && n != GDI_ERROR ? malloc(n) : NULL;
        missing = 1;
        if (px && r_GetGlyphOutlineW(dc, c, GGO_GRAY8_BITMAP, &gm, n, px, &g_ident) != GDI_ERROR)
            for (DWORD i = 0; i < n && missing; i++) missing = !px[i];
        else if (n && n != GDI_ERROR) missing = 0;   // (no memory for it: taken as inked)
        free(px);
    }
    if (!missing) return 0;
    HGDIOBJ old = SelectObject(dc, e->fb);
    gi = 0;
    const int has = GetGlyphIndicesW(dc, &w, 1, &gi, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR && gi != 0xffff && gi != 0;
    SelectObject(dc, old);
    if (has) e->from_fb[c >> 5] |= bit;
    if (g_said < 24) {
        g_said++;
        char face[LF_FACESIZE * 3], fb[LF_FACESIZE * 3];
        utf8(e->key.lfFaceName, face, sizeof face);
        utf8(r->face, fb, sizeof fb);
        pc64_log("fonts: U+%04X isn't in \"%s\" (%d px): %s", c, face, e->em, has ? fb : "nor in the fallback (the game's own glyph)");
        if (has && g_said == 24) pc64_log("fonts: (more letters from the fallback faces: not logged)");
    }
    return has;
}

// The glyph from the entry's fallback, as the call asked for it
static DWORD fallback_glyph(HDC dc, struct entry *e, UINT c, UINT fmt, LPGLYPHMETRICS gm, DWORD size, LPVOID buf, const MAT2 *m) {
    HGDIOBJ old = SelectObject(dc, e->fb);
    const DWORD n = r_GetGlyphOutlineW(dc, c, fmt, gm, size, buf, m);
    SelectObject(dc, old);
    const double rise = g_rules[e->rule].rise;
    if (n != GDI_ERROR && gm && rise != 0) gm->gmptGlyphOrigin.y += (LONG)lround(rise * e->em);
    return n;
}

static DWORD WINAPI GetGlyphOutlineW_(HDC dc, UINT c, UINT fmt, LPGLYPHMETRICS gm, DWORD size, LPVOID buf, const MAT2 *m) {
    if (!(fmt & GGO_GLYPH_INDEX) && dc) {
        EnterCriticalSection(&g_lock);
        struct entry *e = entry_for(dc);
        if (e && from_fallback(dc, e, c)) {
            const DWORD n = fallback_glyph(dc, e, c, fmt, gm, size, buf, m);
            LeaveCriticalSection(&g_lock);
            return n;
        }
        LeaveCriticalSection(&g_lock);
    }
    return r_GetGlyphOutlineW(dc, c, fmt, gm, size, buf, m);
}

// The narrow call: its code (a Shift-JIS one: lead byte << 8 | trail byte) read in the code page of
// the font's character set, as GDI reads it
static DWORD WINAPI GetGlyphOutlineA_(HDC dc, UINT c, UINT fmt, LPGLYPHMETRICS gm, DWORD size, LPVOID buf, const MAT2 *m) {
    if (!(fmt & GGO_GLYPH_INDEX) && dc && c <= 0xffff) {
        EnterCriticalSection(&g_lock);
        struct entry *e = entry_for(dc);
        if (e) {
            CHARSETINFO csi;
            const UINT cp = TranslateCharsetInfo((DWORD *)(uintptr_t)e->key.lfCharSet, &csi, TCI_SRCCHARSET) ? csi.ciACP : GetACP();
            char b[2] = {(char)(c >> 8), (char)c};
            wchar_t w;
            const int nb = c > 0xff ? 2 : 1;
            if (MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, nb == 2 ? b : b + 1, nb, &w, 1) == 1 && from_fallback(dc, e, w)) {
                const DWORD n = fallback_glyph(dc, e, w, fmt, gm, size, buf, m);
                LeaveCriticalSection(&g_lock);
                return n;
            }
        }
        LeaveCriticalSection(&g_lock);
    }
    return r_GetGlyphOutlineA(dc, c, fmt, gm, size, buf, m);
}

static wchar_t *wide(const char *s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? calloc((size_t)n, sizeof *w) : NULL;
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

// The face GDI gives for a family's name (to tell a fallback that isn't there)
static void given_face(const wchar_t *family, wchar_t out[LF_FACESIZE]) {
    out[0] = 0;
    LOGFONTW lf;
    memset(&lf, 0, sizeof lf);
    lf.lfHeight = -32;
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy(lf.lfFaceName, family, LF_FACESIZE - 1);
    HFONT f = CreateFontIndirectW(&lf);
    HDC dc = f ? CreateCompatibleDC(NULL) : NULL;
    if (dc) {
        HGDIOBJ old = SelectObject(dc, f);
        GetTextFaceW(dc, LF_FACESIZE, out);
        SelectObject(dc, old);
        DeleteDC(dc);
    }
    if (f) DeleteObject(f);
}

// HK_PC64_FONTS's rules read; 0 when none is usable
static int read_rules(void) {
    const char *list = getenv("HK_PC64_FONTS");
    FILE *f = list && *list ? fopen(list, "rb") : NULL;
    if (!f) return 0;
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *field[7] = {0};
        char *p = line;
        int k = 0;
        for (; k < 7 && p; k++) {
            field[k] = p;
            p = strchr(p, '\t');
            if (p) *p++ = 0;
        }
        if (k < 7 || !field[0][0]) {
            if (line[0]) pc64_log("fonts: a line of the fallback faces' list couldn't be read: left out");
            continue;
        }
        struct rule *more = realloc(g_rules, sizeof *g_rules * (size_t)(g_nrules + 1));
        if (!more) break;
        g_rules = more;
        struct rule *r = &g_rules[g_nrules++];
        memset(r, 0, sizeof *r);
        wchar_t *w = wide(field[0]);
        if (w) wcsncpy(r->face, w, LF_FACESIZE - 1), free(w);
        if (strcmp(field[2], "-") && (w = wide(field[2]))) wcsncpy(r->for_face, w, LF_FACESIZE - 1), free(w);
        r->weight = atoi(field[3]);
        r->scale = atof(field[4]);
        r->rise = atof(field[5]);
        if (!(r->scale >= 0.5 && r->scale <= 2)) r->scale = 1;
        if (strcmp(field[6], "-")) r->chars = wide(field[6]);
        char face[LF_FACESIZE * 3], forf[LF_FACESIZE * 3];
        utf8(r->face, face, sizeof face);
        utf8(r->for_face, forf, sizeof forf);
        if (strcmp(field[1], "-")) {   // the mod's own font file, for this process alone
            wchar_t *file = wide(field[1]);
            const int added = file ? AddFontResourceExW(file, FR_PRIVATE, 0) : 0;
            if (!added) pc64_log("fonts: the font file %s couldn't be added (%lu)", field[1], GetLastError());
            free(file);
        }
        wchar_t got[LF_FACESIZE];
        given_face(r->face, got);
        r->ok = !_wcsnicmp(got, r->face, LF_FACESIZE);
        char gave[LF_FACESIZE * 3];
        utf8(got, gave, sizeof gave);
        if (!r->ok)
            pc64_log("fonts: the fallback face \"%s\" isn't on this PC (GDI gives \"%s\" for it): its rule left out", face, gave);
        else
            pc64_log("fonts: letters %s lacks drawn from \"%s\"%s%s (weight %d, scale %.2f, rise %.2f)", r->for_face[0] ? forf : "the game's faces",
                     face, r->chars ? ", only " : "", r->chars ? field[6] : "", r->weight, r->scale, r->rise);
    }
    fclose(f);
    int ok = 0;
    for (int i = 0; i < g_nrules; i++) ok += g_rules[i].ok;
    return ok;
}

void pc64_glyphs_install(HMODULE game) {
    if (!game || !read_rules()) return;
    InitializeCriticalSection(&g_lock);
    void *o;
    int n = 0;
    if ((o = pc64_import(game, "gdi32.dll", "GetGlyphOutlineW", (void *)GetGlyphOutlineW_))) *(void **)&r_GetGlyphOutlineW = o, n++;
    else r_GetGlyphOutlineW = GetGlyphOutlineW;
    if ((o = pc64_import(game, "gdi32.dll", "GetGlyphOutlineA", (void *)GetGlyphOutlineA_))) *(void **)&r_GetGlyphOutlineA = o, n++;
    else r_GetGlyphOutlineA = GetGlyphOutlineA;
    pc64_log("fonts: %d of the game's glyph calls (GetGlyphOutlineW/A) take the fallback faces' letters", n);
}
