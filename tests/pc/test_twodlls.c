// SPDX-License-Identifier: GPL-3.0-or-later
// HIRAKU's two DLLs in one PC game's process (runtime/pc/cabinet.c): the first to load hooks the
// game's modules, and its paths go where HK_PC_MAP says; the second is HIRAKU's own and must keep
// its files where hiraku-pc named them. The game's backup drive E:\ is mapped whole, so a HIRAKU
// folder on the player's own E: drive is under it: pop'n music 15 loads the reader first, and its
// board then looked for the link (link.h) in the backup folder, found none, and had the keyboard
// alone, no controller. Here Z:\ (Wine's root) is the drive mapped whole.
//
//   test_twodlls reader|board      the DLL loaded first; tests/pc/test_twodlls.sh runs both
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../runtime/pc/link.h"

static int failed;
static void check(int ok, const char *what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what);
    failed += !ok;
}
static int there(const char *p) {
    HANDLE h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return h != INVALID_HANDLE_VALUE;
}

// (a function of its own: the import read again at each call, so the second goes through the hook)
static __attribute__((noinline)) HMODULE load(const char *dll) {
    HMODULE m = LoadLibraryA(dll);
    __asm__ volatile("" ::: "memory");
    return m;
}

int main(int argc, char **argv) {
    const int reader = argc > 1 && !strcmp(argv[1], "reader");
    // hiraku-pc's side: the link, made before the game starts
    HANDLE f = CreateFileA(getenv("HK_PC_LINK"), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           CREATE_ALWAYS, 0, NULL);
    HANDLE m = f != INVALID_HANDLE_VALUE ? CreateFileMappingA(f, NULL, PAGE_READWRITE, 0, HK_PC_LINK_SIZE, NULL) : NULL;
    struct hk_pc_link *l = m ? (struct hk_pc_link *)MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, HK_PC_LINK_SIZE) : NULL;
    check(l != NULL, "the link is made");
    if (!l) return 1;
    l->version = HK_PC_LINK_VERSION;
    l->magic = HK_PC_LINK_MAGIC;

    // the second one through the program's own LoadLibraryA, which the first has hooked by then
    HMODULE one = load(reader ? "libacio.dll" : "ezusb.dll");
    HMODULE two = load(reader ? "ezusb.dll" : "libacio.dll");
    check(one && two, "both DLLs load");
    int(__cdecl * pad_read)(unsigned long *) =
        (int(__cdecl *)(unsigned long *))(void *)GetProcAddress(reader ? two : one, "?usbPadRead@@YAHPAK@Z");
    check(pad_read != NULL, "the board's usbPadRead");
    if (!pad_read) return 1;
    unsigned long pad = 0;
    pad_read(&pad);
    l->pad = HK_PC_PAD_BUTTON(3);
    pad_read(&pad);
    check((pad & HK_PC_PAD_BUTTON(3)) != 0, "a button hiraku-pc holds down reaches the game");
    l->pad = 0;
    pad_read(&pad);
    check((pad & HK_PC_PAD_BUTTON(3)) == 0, "... and is let go");

    // the game's own files: its backup drive goes to the backup folder, and a file it names by its
    // full place in the program's folder (GetModuleFileNameA's) is that file
    char own[MAX_PATH];
    GetModuleFileNameA(NULL, own, sizeof own);
    check(there("Z:\\kept.txt"), "a file on the backup drive is the backup folder's");
    check(there(own), "a file in the program's folder, by its full name");
    printf(failed ? "FAILED %d\n" : "all ok\n", failed);
    return failed != 0;
}
