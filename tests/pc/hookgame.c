// SPDX-License-Identifier: GPL-3.0-or-later
// A made-up "game" for hiraku-pc with the mods' hooks and a game script on it
// (tests/pc/test_hookgame.sh): the whole way a hook mod goes, mods.cpp -> hiraku-pc's lists ->
// the cabinet DLL in this program -> the link -> hiraku-pc's log and counts. It draws nothing (no
// Direct3D: Wine needs no display for it), so hiraku-pc shows its frames again; it loads the
// board's DLL, which puts the hooks into the functions below, calls them, writes what they gave on
// the backup drive (E:\hookgame.txt, the save folder) and reads the pad until hiraku-pc ends it.
// The functions' places are in g_marks for the test to read from the program file (the addresses
// as a disassembler shows them): "HKMK", then hp_follow, hp_count, hp_loop, hp_script.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

int f_follow(int), f_count(int), f_loop(int), f_script(int);
extern char hp_follow[], hp_count[], hp_loop[], hp_script[];
#define PLUS1(name, hp)                                                                                    \
    ".p2align 4, 0xcc\n.globl _" name "\n_" name ":\n mov eax, [esp+4]\n"                                  \
    ".globl _" hp "\n_" hp ":\n .byte 0x89, 0xc1, 0x83, 0xc1, 0x01, 0x89, 0xc8\n ret\n"
__asm__(".intel_syntax noprefix\n.text\n"
        PLUS1("f_follow", "hp_follow") PLUS1("f_count", "hp_count") PLUS1("f_script", "hp_script")
        // nop; 3: inc eax; dec ecx; jnz 3 (into the bytes a hook's jump would cover: refused)
        ".p2align 4, 0xcc\n.globl _f_loop\n_f_loop:\n mov ecx, [esp+4]\n xor eax, eax\n"
        ".globl _hp_loop\n_hp_loop:\n .byte 0x90, 0x40, 0x49, 0x75, 0xfc, 0xc3\n"
        ".p2align 4, 0xcc\n.att_syntax prefix\n");
__attribute__((used)) const void *const g_marks[] = {(const void *)0x4b4d4b48, hp_follow, hp_count, hp_loop, hp_script};

typedef int(__cdecl *start_t)(int);
typedef int(__cdecl *pad_read_t)(unsigned long *);

int main(void) {
    const HMODULE board = LoadLibraryA("ezusb.dll");
    if (!board) return 1;
    const start_t usb_start = (start_t)(void *)GetProcAddress(board, "?usbStart@@YAHH@Z");
    const pad_read_t usb_pad_read = (pad_read_t)(void *)GetProcAddress(board, "?usbPadRead@@YAHPAK@Z");
    if (!usb_start || !usb_pad_read) return 1;
    usb_start(0);
    const int follow = f_follow(1);
    for (int i = 0; i < 1000; i++) f_count(i);
    const int loop = f_loop(5), script = f_script(1);
    char line[128];
    const int len = snprintf(line, sizeof line, "follow=%d loop=%d script=%d\r\n", follow, loop, script);
    HANDLE out = CreateFileA("E:\\hookgame.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        WriteFile(out, line, (DWORD)len, &wrote, NULL);
        CloseHandle(out);
    }
    printf("hookgame: %s", line);
    fflush(stdout);
    for (;;) {   // as a game: its pad read each frame, until hiraku-pc ends it (or the Test switch)
        unsigned long pad = 0;
        usb_pad_read(&pad);
        if (pad & 0x80) break;
        Sleep(16);
    }
    return 0;
}
