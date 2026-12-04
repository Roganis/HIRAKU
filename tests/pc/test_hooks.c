// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' [[hook]]s in a PC game's process (runtime/pc/hooks.c; docs/MODS.md, "The PC games"), as
// a game meets them: this program has small made-up functions at known places (hand-assembled
// below), writes the list hiraku-pc would hand the game (HK_PC_HOOKS) and a link file (as
// hiraku-pc's, link.h), then loads HIRAKU's board DLL beside it, which puts the hooks into this
// program's code as it would into a game's. Then it calls the functions:
//   - a register set, raised, lowered (the code after the hook sees it), by a number or by the
//     link's value (a setting's, moved while running), and only while a register is in a range;
//   - memory set and raised (2 bytes, wrapping), two hooks at one address in the list's order;
//   - a count, and the same hooked function called from two threads at once (no count lost);
//   - every register and the flags as they were when the hooks change nothing (and only ecx when
//     one sets it), eflags' status flags set by a hook and read by the code after;
//   - a call and a long jz among the covered instructions, and a short jz made long: still landing
//     where they did;
//   - places refused (a loop's branch into the covered bytes, an instruction not known, code that
//     ends, a [[patch]] over the bytes, memory outside the program, original bytes not there):
//     their code unchanged, the link and the DLL's log saying why.
//
//   test_hooks hooks DIR    the hooks as above (DIR: where the list, the link and the patch list go)
//   test_hooks plain        no hooks (no HK_PC_HOOKS): the functions as they are, the code unchanged
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../runtime/pc/link.h"

static int failed;
static void check(int ok, const char *what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what);
    failed += !ok;
}

volatile int32_t g_word;
volatile uint16_t g_half[2];
uint32_t *g_out;
int f_add(int), f_sub(int), f_when(int), f_set(int), f_mem(void), f_count(int), f_twice(int), f_flags(int), f_call(int), f_jcc(int), f_jcc8(int);
int f_loop(int), f_loop2(int), f_plain(int), f_skip(int), f_base(int *), f_base2(int *);
typedef int(__stdcall *std2_t)(int, int);
extern char f_std[], hp_skip[], hp_std[], hp_base[], hp_base2[], skip_here[];
void regs_probe(uint32_t *out), regs_plain(uint32_t *out), regs_set(uint32_t *out);
extern char hp_add[], hp_sub[], hp_when[], hp_set[], hp_mem[], hp_count[], hp_twice[], hp_flags[], hp_call[], hp_jcc[], hp_jcc8[], hp_regs[],
    hp_regs_set[], hp_loop[], hp_loop2[], hp_bad[], hp_ends[], hp_patched[], hp_orig[], hp_outside[];

// The functions, each with a hook's place (hp_*) at a known instruction; int3 between them, as a
// compiler pads functions
#define PROBE(name, hp)                                                                                    \
    ".p2align 4, 0xcc\n.globl _" name "\n_" name ":\n push ebp\n push ebx\n push esi\n push edi\n"          \
    " mov eax, [esp+20]\n mov dword ptr [_g_out], eax\n push 0xcd7\n popfd\n"   /* CF PF AF ZF SF DF OF */ \
    " mov eax, 0x11111111\n mov ecx, 0x22222222\n mov edx, 0x33333333\n mov ebx, 0x44444444\n"             \
    " mov ebp, 0x55555555\n mov esi, 0x66666666\n mov edi, 0x77777777\n"                                   \
    ".globl _" hp "\n_" hp ":\n .byte 0x89, 0xc0, 0x89, 0xc0, 0x89, 0xc0\n"   /* mov eax, eax (x3) */       \
    " pushfd\n pushad\n cld\n mov esi, esp\n mov edi, dword ptr [_g_out]\n mov ecx, 9\n rep movsd\n"        \
    " popad\n popfd\n cld\n pop edi\n pop esi\n pop ebx\n pop ebp\n ret\n"
// a function of one argument: eax = it, then at the hook's place mov ecx, eax; add ecx, 1; mov eax, ecx
#define PLUS1(name, hp)                                                                                    \
    ".p2align 4, 0xcc\n.globl _" name "\n_" name ":\n mov eax, [esp+4]\n"                                  \
    ".globl _" hp "\n_" hp ":\n .byte 0x89, 0xc1, 0x83, 0xc1, 0x01, 0x89, 0xc8\n ret\n"
__asm__(".intel_syntax noprefix\n.text\n"
        PLUS1("f_add", "hp_add") PLUS1("f_sub", "hp_sub") PLUS1("f_when", "hp_when") PLUS1("f_set", "hp_set")
        PLUS1("f_count", "hp_count") PLUS1("f_twice", "hp_twice") PLUS1("f_plain", "hp_plain")
        // memory: mov eax, 0 (5 bytes: the place); mov eax, [g_word]
        ".p2align 4, 0xcc\n.globl _f_mem\n_f_mem:\n"
        ".globl _hp_mem\n_hp_mem:\n .byte 0xb8, 0, 0, 0, 0\n mov eax, dword ptr [_g_word]\n ret\n"
        // eflags: test eax, eax; (the place) mov ecx, 5; setz al; movzx eax, al
        ".p2align 4, 0xcc\n.globl _f_flags\n_f_flags:\n mov eax, [esp+4]\n test eax, eax\n"
        ".globl _hp_flags\n_hp_flags:\n .byte 0xb9, 5, 0, 0, 0\n setz al\n movzx eax, al\n ret\n"
        // a call first: call helper (rel32); add eax, 1. helper: lea eax, [ecx+ecx]
        ".p2align 4, 0xcc\n.globl _f_call\n_f_call:\n mov ecx, [esp+4]\n"
        ".globl _hp_call\n_hp_call:\n .byte 0xe8\n .long helper_double - . - 4\n add eax, 1\n ret\n"
        ".p2align 4, 0xcc\nhelper_double:\n lea eax, [ecx+ecx]\n ret\n"
        // test eax, eax; jz near (rel32) to "2"; mov eax, 1; ret; 2: mov eax, 2; ret
        ".p2align 4, 0xcc\n.globl _f_jcc\n_f_jcc:\n mov eax, [esp+4]\n"
        ".globl _hp_jcc\n_hp_jcc:\n .byte 0x85, 0xc0, 0x0f, 0x84\n .long jcc_two - . - 4\n mov eax, 1\n ret\n"
        ".p2align 4, 0xcc\njcc_two:\n mov eax, 2\n ret\n"
        // test eax, eax; jz short +8; mov ecx, 1; mov eax, ecx; ret; mov eax, 2; ret
        ".p2align 4, 0xcc\n.globl _f_jcc8\n_f_jcc8:\n mov eax, [esp+4]\n"
        ".globl _hp_jcc8\n_hp_jcc8:\n .byte 0x85, 0xc0, 0x74, 0x08, 0xb9, 1, 0, 0, 0, 0x89, 0xc8, 0xc3, 0xb8, 2, 0, 0, 0, 0xc3\n"
        // loops: nop; 3: inc eax; dec ecx; jnz 3 (into the covered bytes); and its branch after them
        ".p2align 4, 0xcc\n.globl _f_loop\n_f_loop:\n mov ecx, [esp+4]\n xor eax, eax\n"
        ".globl _hp_loop\n_hp_loop:\n .byte 0x90, 0x40, 0x49, 0x75, 0xfc, 0xc3\n"
        ".p2align 4, 0xcc\n.globl _f_loop2\n_f_loop2:\n mov ecx, [esp+4]\n xor eax, eax\n"
        ".globl _hp_loop2\n_hp_loop2:\n .byte 0x90, 0x40, 0x90, 0x90, 0x90, 0x90, 0x49, 0x75, 0xf8, 0xc3\n"
        // never run: an instruction no CPU knows; code that ends; a place a patch covers; one whose
        // original bytes the mod has wrong; one whose memory isn't the program's
        ".p2align 4, 0xcc\n.globl _hp_bad\n_hp_bad:\n .byte 0x40, 0x0f, 0x04, 0x90, 0x90, 0xc3\n"
        ".p2align 4, 0xcc\n.globl _hp_ends\n_hp_ends:\n .byte 0x40, 0xc3, 0x55, 0x55, 0x55, 0xc3\n"
        ".p2align 4, 0xcc\n.globl _hp_patched\n_hp_patched:\n .byte 0x40, 0x41, 0x42, 0x43, 0x44, 0xc3\n"
        ".p2align 4, 0xcc\n.globl _hp_orig\n_hp_orig:\n .byte 0x40, 0x41, 0x42, 0x43, 0x44, 0xc3\n"
        ".p2align 4, 0xcc\n.globl _hp_outside\n_hp_outside:\n .byte 0x40, 0x41, 0x42, 0x43, 0x44, 0xc3\n"
        PROBE("regs_probe", "hp_regs") PROBE("regs_plain", "hp_regs_plain") PROBE("regs_set", "hp_regs_set")
        // skip: add eax, 1; add eax, 2 (the place) | add eax, 4 (where a skip goes on)
        ".p2align 4, 0xcc\n.globl _f_skip\n_f_skip:\n mov eax, [esp+4]\n"
        ".globl _hp_skip\n_hp_skip:\n .byte 0x83, 0xc0, 0x01, 0x83, 0xc0, 0x02\n.globl _skip_here\n_skip_here:\n .byte 0x83, 0xc0, 0x04\n ret\n"
        // stdcall a + b, hooked at its first instruction (return with pop 8)
        ".p2align 4, 0xcc\n.globl _f_std\n_f_std:\n.globl _hp_std\n_hp_std:\n .byte 0x8b, 0x44, 0x24, 0x04, 0x03, 0x44, 0x24, 0x08\n ret 8\n"
        // eax = the argument (a pointer); mov ecx, [eax+4]; mov eax, ecx
        ".p2align 4, 0xcc\n.globl _f_base\n_f_base:\n mov eax, [esp+4]\n"
        ".globl _hp_base\n_hp_base:\n .byte 0x8b, 0x48, 0x04, 0x89, 0xc8\n ret\n"
        PLUS1("f_base2", "hp_base2")
        ".p2align 4, 0xcc\n"
        ".att_syntax prefix\n");

// this program's addresses as a disassembler shows them (at its preferred base)
static uint32_t g_delta;
static uint32_t pref(const void *p) { return (uint32_t)(uintptr_t)p - g_delta; }

static DWORD WINAPI twice_thread(LPVOID arg) {
    int bad = 0;
    for (int i = 0; i < 1000000; i++) bad += f_twice(i) != i + 2;
    *(int *)arg = bad;
    return 0;
}

static int same(const void *a, const char *b, size_t n) { return !memcmp(a, b, n); }

// for the DLL, whose C library reads its own copy of the environment (getenv): _putenv sets both
static void set_env(const char *name, const char *value) {
    char kv[MAX_PATH + 64];
    snprintf(kv, sizeof kv, "%s=%s", name, value);
    _putenv(kv);
}

int main(int argc, char **argv) {
    const int hooks = argc > 2 && !strcmp(argv[1], "hooks");
    HMODULE self = GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)((const char *)self + ((const IMAGE_DOS_HEADER *)self)->e_lfanew);
    // (the preferred base as the file has it: Wine writes the base it moved this DYNAMIC_BASE program
    // to into its mapped header)
    uint32_t base = nt->OptionalHeader.ImageBase;
    {
        char me[MAX_PATH];
        GetModuleFileNameA(NULL, me, sizeof me);
        FILE *ff = fopen(me, "rb");
        unsigned char h[0x400];
        if (ff && fread(h, 1, sizeof h, ff) == sizeof h) {
            const uint32_t pe = *(const uint32_t *)(h + 0x3c);
            if (pe + 24 + 32 < sizeof h) base = *(const uint32_t *)(h + pe + 24 + 28);
        }
        if (ff) fclose(ff);
    }
    g_delta = (uint32_t)(uintptr_t)self - base;
    printf("info  this program at %p, its file's base %08lx\n", (void *)self, (unsigned long)base);
    // the refused places' bytes before
    struct { const char *at; char was[8]; } kept[] = {{hp_loop, {0}}, {hp_loop2, {0}}, {hp_bad, {0}}, {hp_ends, {0}}, {hp_patched, {0}}, {hp_orig, {0}}, {hp_outside, {0}}};
    for (size_t i = 0; i < sizeof kept / sizeof *kept; i++) memcpy(kept[i].was, kept[i].at, 8);
    char add_was[8];
    memcpy(add_was, hp_add, 8);
    struct hk_pc_mods *m = NULL;
    if (hooks) {
        char path[MAX_PATH];
        // the link, as hiraku-pc makes it
        snprintf(path, sizeof path, "%s\\link", argv[2]);
        HANDLE f = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
        HANDLE fm = f != INVALID_HANDLE_VALUE ? CreateFileMappingA(f, NULL, PAGE_READWRITE, 0, HK_PC_LINK_SIZE, NULL) : NULL;
        struct hk_pc_link *l = fm ? (struct hk_pc_link *)MapViewOfFile(fm, FILE_MAP_ALL_ACCESS, 0, 0, HK_PC_LINK_SIZE) : NULL;
        if (!l) {
            printf("FAIL  no link file (%s)\n", path);
            return 1;
        }
        m = (struct hk_pc_mods *)((char *)l + HK_PC_MODS);
        m->hook_value[3] = 40;   // the setting's value, hiraku-pc's (the list's own says 99: not taken)
        l->version = HK_PC_LINK_VERSION, l->magic = HK_PC_LINK_MAGIC;
        set_env("HK_PC_LINK", path);
        // a patch over one place (as hiraku-pc's list has it): its byte 0x41 made 0x90
        snprintf(path, sizeof path, "%s\\mods-patches.txt", argv[2]);
        FILE *pf = fopen(path, "w");
        fprintf(pf, "%08x 0 41 90\n", pref(hp_patched + 1));
        fclose(pf);
        set_env("HK_PC_PATCHES", path);
        // the hooks, in the list's words (runtime/pc/hooklist.h writes them): regs 0 eax, 1 ecx, 4 esp, 5 ebp, 8 eflags
        snprintf(path, sizeof path, "%s\\mods-hooks.txt", argv[2]);
        FILE *hf = fopen(path, "w");
        fprintf(hf, "%08x orig=89c183c101 do=add reg=0 value=10 mod=Test add\n", pref(hp_add));               // 0
        fprintf(hf, "%08x do=sub reg=0 value=3 mod=Test sub\n", pref(hp_sub));                                // 1
        fprintf(hf, "%08x do=add reg=0 value=100 when=reg:0 min=10 max=20 mod=Test when\n", pref(hp_when));   // 2
        fprintf(hf, "%08x do=set reg=0 value=99 follow=1 mod=Test setting\n", pref(hp_set));                  // 3
        fprintf(hf, "%08x do=set mem=%08x/4 value=1234 mod=Test memory\n", pref(hp_mem), pref((const void *)&g_word));   // 4
        fprintf(hf, "%08x do=add mem=%08x/2 value=3 mod=Test memory 2\n", pref(hp_mem), pref((const void *)&g_half[0]));   // 5
        fprintf(hf, "%08x do=count mod=Test count\n", pref(hp_count));                                         // 6
        fprintf(hf, "%08x do=count mod=Test threads\n", pref(hp_twice));                                       // 7
        fprintf(hf, "%08x do=add reg=0 value=1 mod=Test threads\n", pref(hp_twice));                           // 8
        fprintf(hf, "%08x do=count when=reg:4 min=0 mod=Test registers\n", pref(hp_regs));                     // 9
        fprintf(hf, "%08x do=add reg=0 value=0 mod=Test registers\n", pref(hp_regs));                          // 10
        fprintf(hf, "%08x do=add reg=8 value=0 mod=Test registers\n", pref(hp_regs));                          // 11
        fprintf(hf, "%08x do=set reg=1 value=43981 mod=Test ecx\n", pref(hp_regs_set));                        // 12
        fprintf(hf, "%08x do=set reg=8 value=64 when=reg:0 min=7 max=7 mod=Test flags\n", pref(hp_flags));     // 13
        fprintf(hf, "%08x do=set reg=1 value=21 when=reg:1 min=100 max=100 mod=Test call\n", pref(hp_call));   // 14
        fprintf(hf, "%08x do=set reg=0 value=0 when=reg:0 min=9 max=9 mod=Test jz\n", pref(hp_jcc));           // 15
        fprintf(hf, "%08x do=set reg=0 value=0 when=reg:0 min=9 max=9 mod=Test jz short\n", pref(hp_jcc8));    // 16
        fprintf(hf, "%08x do=count mod=Refused loop\n", pref(hp_loop));                                        // 17
        fprintf(hf, "%08x do=count mod=Refused loop after\n", pref(hp_loop2));                                 // 18
        fprintf(hf, "%08x do=count mod=Refused unknown\n", pref(hp_bad));                                      // 19
        fprintf(hf, "%08x do=count mod=Refused ends\n", pref(hp_ends));                                        // 20
        fprintf(hf, "%08x do=count mod=Refused patch\n", pref(hp_patched));                                    // 21
        fprintf(hf, "%08x orig=deadbeef do=count mod=Refused original\n", pref(hp_orig));                      // 22
        fprintf(hf, "%08x do=set mem=00001000/4 value=1 mod=Refused memory\n", pref(hp_outside));              // 23
        fprintf(hf, "%08x do=set reg=4 value=1 mod=Refused esp\n", pref(hp_outside));                          // 24 (a line not read)
        fprintf(hf, "%08x do=none when=reg:0 min=5 max=5 skip=%08x mod=Skip\n", pref(hp_skip), pref(skip_here));                   // 25
        fprintf(hf, "%08x do=set reg=0 value=77 when=mem:00000004/4 when_base=4 min=100 max=100 ret=1 pop=8 mod=Return\n", pref(hp_std));   // 26
        fprintf(hf, "%08x do=set mem=00000004/4 base=0 value=555 mod=Base\n", pref(hp_base));                                       // 27
        fprintf(hf, "%08x do=add mem=fffffffc/2 base=0 value=9 mod=Base\n", pref(hp_base2));                                        // 28
        fclose(hf);
        set_env("HK_PC_HOOKS", path);
    }
    if (!LoadLibraryA("ezusb.dll")) {
        printf("FAIL  no ezusb.dll beside the program (error %lu)\n", GetLastError());
        return 1;
    }
    if (!hooks) {
        check(f_add(5) == 6 && f_sub(10) == 11 && f_when(15) == 16 && f_mem() == 0 && f_flags(7) == 0 && f_call(100) == 201 && f_jcc(9) == 1 &&
                  f_jcc8(9) == 1 && f_loop(5) == 5,
              "no hooks: the functions as they are");
        check(same(hp_add, add_was, 8), "no hooks: the code unchanged");
        printf(failed ? "FAILED\n" : "all ok\n");
        return failed != 0;
    }
    char what[160];
    check(!GetModuleHandleA("hiraku-lua32.dll"), "no game script: the game scripts' DLL isn't loaded");
    // stage B's fixed hooks: skip, return, memory through a register
    check(f_skip(5) == 9 && f_skip(1) == 8, "skip_to while eax is 5: the moved instructions not run (9; 8 without)");
    const std2_t fs = (std2_t)(void *)f_std;
    check(fs(100, 1) == 77 && fs(3, 4) == 7 && fs(100, 2) == 77, "return with pop 8 while [esp+4] is 100 (when_base esp): eax 77, the caller's stack whole");
    int arr[3] = {1, 2, 3};
    check(f_base(arr) == 555 && arr[1] == 555, "set [eax+4] (base eax): the game's own read after it sees 555");
    int arr2[3] = {0x10000, 0x20000, 3};
    check(f_base2(&arr2[1]) == (int)(uintptr_t)&arr2[1] + 1 && arr2[0] == 0x10009, "add 9 to 2 bytes at [eax-4]: only those two changed");
    check(f_base2((int *)16) == 17, "... with eax a bad address (16): the step does nothing, no fault reaches the game");
    // registers
    check(f_add(5) == 16, "add eax 10 before mov ecx, eax: f_add(5) = 16 (6 without)");
    check(hp_add[0] == (char)0xe9 && !same(hp_add, add_was, 5), "... its place is a jump now");
    check(f_sub(10) == 8, "sub eax 3: f_sub(10) = 8");
    check(f_when(5) == 6 && f_when(15) == 116 && f_when(25) == 26 && f_when(10) == 111 && f_when(20) == 121, "add while eax is 10 to 20");
    check(f_set(1) == 41, "set eax to the link's value (40, hiraku-pc's): f_set(1) = 41");
    m->hook_value[3] = 7;
    check(f_set(1) == 8, "... the value moved while running (an action's): 8");
    // memory
    g_half[0] = 0xffff, g_half[1] = 0x5a5a;
    check(f_mem() == 1234, "set [g_word] 1234 before it's read");
    check(g_half[0] == 2 && g_half[1] == 0x5a5a, "add 3 to a 2-byte word: wraps to 2, its neighbour untouched (the second hook at the place)");
    // a count
    for (int i = 0; i < 1000; i++) f_count(i);
    check(m->hook_runs_lo[6] == 1000 && f_count(41) == 42, "count: 1000 calls counted, the function as it was");
    // what a hook costs (said, not checked): a function with a count hook and one without
    {
        LARGE_INTEGER f, t0, t1, t2;
        QueryPerformanceFrequency(&f);
        volatile int sink = 0;
        QueryPerformanceCounter(&t0);
        for (int i = 0; i < 2000000; i++) sink += f_count(i);
        QueryPerformanceCounter(&t1);
        for (int i = 0; i < 2000000; i++) sink += f_plain(i);
        QueryPerformanceCounter(&t2);
        printf("info  a call with a count hook %.1f ns, without %.1f ns\n", (double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)f.QuadPart / 2e6,
               (double)(t2.QuadPart - t1.QuadPart) * 1e9 / (double)f.QuadPart / 2e6);
    }
    // two threads at once
    int bad[2] = {-1, -1};
    HANDLE th[2] = {CreateThread(NULL, 0, twice_thread, &bad[0], 0, NULL), CreateThread(NULL, 0, twice_thread, &bad[1], 0, NULL)};
    WaitForMultipleObjects(2, th, TRUE, INFINITE);
    snprintf(what, sizeof what, "two threads, 1000000 calls each: every result right (%d, %d wrong), %lu counted", bad[0], bad[1],
             (unsigned long)m->hook_runs_lo[7]);
    check(!bad[0] && !bad[1] && m->hook_runs_lo[7] == 2000000 && m->hook_runs_hi[7] == 0, what);
    // registers and flags
    uint32_t a[9], b[9], c[9];
    regs_probe(a), regs_plain(b), regs_set(c);
    int all = 1;
    for (int i = 0; i < 9; i++) all &= a[i] == b[i];
    snprintf(what, sizeof what, "hooks that change nothing: edi esi ebp esp ebx edx ecx eax eflags as without (eflags %08lx, esp %08lx)", (unsigned long)a[8],
             (unsigned long)a[3]);
    check(all && (a[8] & 0xcd5) == 0xcd5, what);
    check(m->hook_runs_lo[9] == 1, "... a count there (when esp >= 0: esp read as the game's)");
    int others = 1;
    for (int i = 0; i < 9; i++)
        if (i != 6) others &= c[i] == b[i];
    check(c[6] == 0xabcd && others, "set ecx: ecx alone changed");
    check(f_flags(7) == 1 && f_flags(0) == 1 && f_flags(3) == 0, "set eflags (ZF) while eax is 7: setz after it sees ZF");
    // covered branches
    check(f_call(100) == 43 && f_call(5) == 11, "a call among the moved: it returns into the code (f_call(100) = 43 with ecx set, 11 without)");
    check(f_jcc(9) == 2 && f_jcc(4) == 1 && f_jcc(0) == 2, "a near jz among the moved lands where it did");
    check(f_jcc8(9) == 2 && f_jcc8(4) == 1 && f_jcc8(0) == 2, "a short jz among the moved, made long, lands where it did");
    // refused places: their code as it was
    int kept_all = 1;
    kept[4].was[1] = (char)0x90;   // (the patch there went in: its byte)
    for (size_t i = 0; i < sizeof kept / sizeof *kept; i++) kept_all &= same(kept[i].at, kept[i].was, 8);
    check(kept_all, "refused places: their bytes unchanged (but the patch's, which went in)");
    check(f_loop(5) == 5 && f_loop2(3) == 3, "... and the loops run as they were");
    const unsigned want[] = {HK_PC_HOOK_REFUSED + 7,  HK_PC_HOOK_REFUSED + 7,  HK_PC_HOOK_REFUSED + 2,  HK_PC_HOOK_REFUSED + 3,
                             HK_PC_HOOK_REFUSED + 11, HK_PC_HOOK_WAITING,      HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_MEMORY,
                             HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_LINE};
    const char *says[] = {"a loop's branch into its bytes", "a loop's branch after it", "an instruction not known", "the code ends",
                          "a patch over its bytes", "its original bytes not there: waits", "memory outside the program", "esp written: its line refused"};
    for (int i = 0; i < 8; i++) {
        snprintf(what, sizeof what, "hook %d refused: %s (state %u, wanted %u)", 17 + i, says[i], m->hook_state[17 + i], want[i]);
        check(m->hook_state[17 + i] == want[i], what);
    }
    int in = 1;
    for (int i = 0; i <= 16; i++) in &= m->hook_state[i] == HK_PC_HOOK_IN;
    for (int i = 25; i <= 28; i++) in &= m->hook_state[i] == HK_PC_HOOK_IN;
    check(in, "the others in place");
    check(m->hook_detail[0] == (uint32_t)(uintptr_t)hp_add, "... where they are in this run");
    printf(failed ? "FAILED\n" : "all ok\n");
    return failed != 0;
}
