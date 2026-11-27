// SPDX-License-Identifier: GPL-3.0-or-later
// Which of the game's windows a title names (runtime/pc64/wintitle.h): the 64-bit PC pop'n's exact
// titles, the 64-bit PC beatmania IIDX's endings, and titles that are neither
#include "wintitle.h"

#include <stdio.h>

static int checks, failed;
#define KIND(title, want)                                                                                   \
    do {                                                                                                    \
        checks++;                                                                                           \
        if (pc64_title_kind(title) != (want)) failed++, fprintf(stderr, "%s:%d: \"%s\"\n", __FILE__, __LINE__, title ? title : "(null)"); \
    } while (0)

int main(void) {
    KIND("Main Screen", PC64_WIN_MAIN);
    KIND("Sub Screen", PC64_WIN_SUB);
    KIND("A Game Title 33 main", PC64_WIN_MAIN);
    KIND("A Game Title 33 sub", PC64_WIN_SUB);
    KIND("A Game Title 33 SUB", PC64_WIN_SUB);
    KIND("main", PC64_WIN_OTHER);                 // (the word alone: not an ending)
    KIND("domain", PC64_WIN_OTHER);
    KIND("A Game Title 33 submarine", PC64_WIN_OTHER);
    KIND("Default IME", PC64_WIN_OTHER);
    KIND("GDI+ Window (hiraku-pc64.exe)", PC64_WIN_OTHER);
    KIND("Main Screen 2", PC64_WIN_OTHER);
    KIND("", PC64_WIN_OTHER);
    KIND((const char *)0, PC64_WIN_OTHER);
    printf("test_wintitle: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
