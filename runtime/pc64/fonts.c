// SPDX-License-Identifier: GPL-3.0-or-later
// The game's own fonts on a Windows whose code page isn't Japanese (PLAN.md section 32).
//
// A 64-bit PC IIDX registers its font files itself (AddFontMemResourceEx, from its data's font
// folder) and asks GDI for them by face name, some through the wide calls (CreateFontIndirectW) and
// some through the narrow ones (CreateFontIndirectA, CreateFontA) with the face name in Shift-JIS.
// Windows reads a narrow face name in the PC's own code page: on a Japanese Windows (932) it is the
// face the game registered; on any other (1252: English, French...) it is a string of other letters
// that names no font, and GDI gives its default face for the character set instead (MS PGothic on an
// English Windows 11). Wine runs the game in Japanese, so it never showed there. The loader makes the
// game DLL's narrow font calls the wide ones, the face name read as Shift-JIS whatever the PC's code
// page: the faces the game registered, on any Windows. (Its letters, GetGlyphOutlineA's Shift-JIS
// codes, are read by the font's character set already, the PC's code page aside.)
// HK_PC64_FONT_SJIS=0: as the game calls them.
//
// HK_PC64_FONT_LOG=1 (tests, off by default): the game DLL's GDI font calls logged: each
// AddFontMemResourceEx (size, faces added) and RemoveFontMemResourceEx, and the first fonts it
// creates (each face at least once): the face asked for, and the face GDI gave
#include "pc64.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define SJIS 932

static int g_log, g_sjis;

static void utf8(const wchar_t *w, char *out, int size) {
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, size, NULL, NULL)) out[0] = 0;
}
// A narrow face name (LF_FACESIZE bytes at most) in Shift-JIS, wide
static void face_from_sjis(const char *a, wchar_t w[LF_FACESIZE]) {
    char z[LF_FACESIZE + 1];
    memcpy(z, a, LF_FACESIZE);
    z[LF_FACESIZE] = 0;
    w[0] = 0;
    wchar_t t[LF_FACESIZE * 2];
    const int n = MultiByteToWideChar(SJIS, 0, z, -1, t, LF_FACESIZE * 2);
    if (n <= 0) return;
    memcpy(w, t, sizeof(wchar_t) * (n < LF_FACESIZE ? n : LF_FACESIZE));
    w[LF_FACESIZE - 1] = 0;
}
static void lf_wide(const LOGFONTA *a, LOGFONTW *w) {
    memcpy(w, a, offsetof(LOGFONTA, lfFaceName));   // the same fields up to the face name
    face_from_sjis(a->lfFaceName, w->lfFaceName);
}
static unsigned long rva(const void *ra) {
    HMODULE m = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, ra, &m);
    return (unsigned long)((const char *)ra - (const char *)m);
}

// --- HK_PC64_FONT_LOG: the face GDI gave for a font (its own name for it)
static void given_face(HFONT font, char *out, int size) {
    out[0] = 0;
    HDC dc = font ? CreateCompatibleDC(NULL) : NULL;
    if (!dc) return;
    HGDIOBJ old = SelectObject(dc, font);
    wchar_t w[LF_FACESIZE + 1] = L"";
    if (GetTextFaceW(dc, LF_FACESIZE + 1, w)) utf8(w, out, size);
    SelectObject(dc, old);
    DeleteDC(dc);
}
#define FACES_KEPT 64
static char g_faces[FACES_KEPT][LF_FACESIZE * 3 + 1];
static int g_nfaces, g_ncreated;
static CRITICAL_SECTION g_lock;
static void note_font(const char *how, const wchar_t *wface, long height, int charset, HFONT got, const void *ra) {
    char face[LF_FACESIZE * 3 + 1];
    wchar_t z[LF_FACESIZE + 1];
    memcpy(z, wface, sizeof(wchar_t) * LF_FACESIZE);
    z[LF_FACESIZE] = 0;
    utf8(z, face, sizeof face);
    EnterCriticalSection(&g_lock);
    int seen = 0;
    for (int i = 0; i < g_nfaces && !seen; i++) seen = !strcmp(g_faces[i], face);
    if (!seen && g_nfaces < FACES_KEPT) snprintf(g_faces[g_nfaces++], sizeof g_faces[0], "%s", face);
    const int say = g_ncreated++ < 40 || !seen;
    LeaveCriticalSection(&g_lock);
    if (!say) return;
    char given[LF_FACESIZE * 3 + 1];
    given_face(got, given, sizeof given);
    pc64_log("font log: %s \"%s\" height %ld charset %d from game+%lx: %s (GDI's face \"%s\")%s", how, face, height, charset,
             rva(ra), got ? "made" : "failed", given, got && strcmp(given, face) ? " - NOT the face asked for" : "");
}

// --- the game DLL's GDI font calls
static HANDLE(WINAPI *r_AddFontMemResourceEx)(PVOID, DWORD, PVOID, DWORD *);
static HANDLE WINAPI AddFontMemResourceEx_(PVOID p, DWORD size, PVOID rsv, DWORD *n) {
    HANDLE h = r_AddFontMemResourceEx(p, size, rsv, n);
    const DWORD e = GetLastError();
    pc64_log("font log: AddFontMemResourceEx(%lu bytes) from game+%lx: %p, %lu faces", (unsigned long)size,
             rva(__builtin_return_address(0)), (void *)h, n ? (unsigned long)*n : 0ul);
    SetLastError(e);
    return h;
}
static BOOL(WINAPI *r_RemoveFontMemResourceEx)(HANDLE);
static BOOL WINAPI RemoveFontMemResourceEx_(HANDLE h) {
    BOOL r = r_RemoveFontMemResourceEx(h);
    pc64_log("font log: RemoveFontMemResourceEx(%p): %d", (void *)h, r);
    return r;
}
static HFONT(WINAPI *r_CreateFontIndirectW)(const LOGFONTW *);
static HFONT WINAPI CreateFontIndirectW_(const LOGFONTW *lf) {
    HFONT f = r_CreateFontIndirectW(lf);
    if (lf && g_log) note_font("CreateFontIndirectW", lf->lfFaceName, lf->lfHeight, lf->lfCharSet, f, __builtin_return_address(0));
    return f;
}
static HFONT(WINAPI *r_CreateFontIndirectA)(const LOGFONTA *);
static HFONT WINAPI CreateFontIndirectA_(const LOGFONTA *lf) {
    if (!lf) return r_CreateFontIndirectA(lf);
    LOGFONTW w;
    lf_wide(lf, &w);
    HFONT f = g_sjis ? CreateFontIndirectW(&w) : r_CreateFontIndirectA(lf);
    if (g_log) note_font("CreateFontIndirectA", w.lfFaceName, lf->lfHeight, lf->lfCharSet, f, __builtin_return_address(0));
    return f;
}
static HFONT(WINAPI *r_CreateFontA)(int, int, int, int, int, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, LPCSTR);
static HFONT WINAPI CreateFontA_(int h, int wd, int esc, int ori, int wt, DWORD it, DWORD ul, DWORD so, DWORD cs, DWORD op,
                                 DWORD cp, DWORD q, DWORD pf, LPCSTR name) {
    char a[LF_FACESIZE] = "";
    if (name) strncpy(a, name, LF_FACESIZE - 1);
    wchar_t face[LF_FACESIZE];
    face_from_sjis(a, face);
    HFONT f = g_sjis ? CreateFontW(h, wd, esc, ori, wt, it, ul, so, cs, op, cp, q, pf, name ? face : NULL)
                     : r_CreateFontA(h, wd, esc, ori, wt, it, ul, so, cs, op, cp, q, pf, name);
    if (g_log) note_font("CreateFontA", face, h, (int)cs, f, __builtin_return_address(0));
    return f;
}
void pc64_fonts_install(HMODULE game) {
    const char *l = getenv("HK_PC64_FONT_LOG"), *s = getenv("HK_PC64_FONT_SJIS");
    g_log = l && *l && *l != '0';
    g_sjis = !(s && *s == '0');
    if (!game) return;
    InitializeCriticalSection(&g_lock);
    void *o;
    int narrow = 0;
#define HOOKF(name) ((o = pc64_import(game, "gdi32.dll", #name, (void *)name##_)) ? (*(void **)&r_##name = o, 1) : 0)
    if (g_sjis || g_log) {
        narrow += HOOKF(CreateFontIndirectA);
        narrow += HOOKF(CreateFontA);
    }
    if (g_log) {
        HOOKF(AddFontMemResourceEx);
        HOOKF(RemoveFontMemResourceEx);
        HOOKF(CreateFontIndirectW);
        pc64_log("font log: the game's GDI font calls logged (HK_PC64_FONT_LOG)");
    }
#undef HOOKF
    if (!narrow) return;   // a game without narrow GDI font calls: nothing to say
    if (g_sjis)
        pc64_log("fonts: the game's %d narrow GDI font calls read its face names as Shift-JIS (Windows' code page here: %u), "
                 "so its own fonts are found (HK_PC64_FONT_SJIS=0: as it calls them)", narrow, GetACP());
    else
        pc64_log("fonts: the game's narrow GDI font calls as it makes them, in Windows' code page %u (HK_PC64_FONT_SJIS=0)", GetACP());
}
