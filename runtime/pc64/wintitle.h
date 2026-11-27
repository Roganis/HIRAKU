// SPDX-License-Identifier: GPL-3.0-or-later
// Which of the game's two windows a title names: the 64-bit PC pop'n's are "Main Screen" and "Sub
// Screen"; the 64-bit PC beatmania IIDX's are its own name followed by " main" and " sub" (Windows'
// window list, 2026-11-28). One rule for display.c (the main window hidden while HIRAKU's window shows
// its pictures, the sub screen placed) and touch.c (the touch screen's window). Pure, so it's tested
// on the build machine (tests/pc/test_wintitle.c).
#pragma once
#include <ctype.h>
#include <string.h>

enum { PC64_WIN_OTHER = 0, PC64_WIN_MAIN = 1, PC64_WIN_SUB = 2 };

// the title ends in " WORD", case aside
static inline int pc64_title_ends(const char *title, const char *word) {
    const size_t n = strlen(title), w = strlen(word);
    if (n < w + 1 || title[n - w - 1] != ' ') return 0;
    for (size_t i = 0; i < w; i++)
        if (tolower((unsigned char)title[n - w + i]) != tolower((unsigned char)word[i])) return 0;
    return 1;
}

static inline int pc64_title_kind(const char *title) {
    if (!title || !*title) return PC64_WIN_OTHER;
    if (!strcmp(title, "Main Screen") || pc64_title_ends(title, "main")) return PC64_WIN_MAIN;
    if (!strcmp(title, "Sub Screen") || pc64_title_ends(title, "sub")) return PC64_WIN_SUB;
    return PC64_WIN_OTHER;
}
