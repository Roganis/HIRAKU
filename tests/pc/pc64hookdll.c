// SPDX-License-Identifier: GPL-3.0-or-later
// A made-up 64-bit "game DLL" for the 64-bit loader's hooks and game scripts (tests/pc/test_pc64hooks.c,
// runtime/pc64/hooks.c): small functions with known bytes at known places, written in assembly so
// the bytes a hook covers are the test's own. No game's code or data.
#include <stdint.h>

__declspec(dllexport) volatile int64_t g_runs = -1;     // the script's on_load: the runs its store counted before this one
__declspec(dllexport) volatile int64_t g_adds = -1;     // ... on_add: its count in the store
__declspec(dllexport) volatile int64_t g_at = -1;       // ... on_add: the `at` it was given
__declspec(dllexport) volatile int64_t g_checks = 0;    // ... on_probe: a bit for each of its checks that held
__declspec(dllexport) volatile int64_t g_value = 0x1122334455667788;   // read by f_rip through a rip-relative operand
__declspec(dllexport) void *volatile g_self = (void *)&g_self;           // a pointer (relocated where the DLL is moved)
__declspec(dllexport) const char g_text[] = "made-up";

__asm__(".intel_syntax noprefix\n.text\n"
        // f_add(a, b) = a + b; hooked at its start (the script makes b f_twice(b))
        ".p2align 4, 0xcc\n.globl f_add\nf_add:\n .byte 0x48, 0x89, 0xc8\n .byte 0x48, 0x01, 0xd0\n ret\n"
        // f_twice(x) = 2x (called by the script)
        ".p2align 4, 0xcc\n.globl f_twice\nf_twice:\n lea rax, [rcx + rcx]\n ret\n"
        // f_sum6(a..f) = a + 2b + 3c + 4d + 5e + 6f (the script calls it with six: two on the stack)
        ".p2align 4, 0xcc\n.globl f_sum6\nf_sum6:\n mov rax, rcx\n lea rax, [rax + rdx * 2]\n imul r8, r8, 3\n add rax, r8\n shl r9, 2\n"
        " add rax, r9\n mov r10, [rsp + 40]\n imul r10, r10, 5\n add rax, r10\n mov r11, [rsp + 48]\n imul r11, r11, 6\n add rax, r11\n ret\n"
        // f_outer(x) = f_inner(x) + 1, f_inner(x) = x + 100; hooked at its call (the script skips it)
        ".p2align 4, 0xcc\n.globl f_outer\nf_outer:\n sub rsp, 40\n.globl at_call\nat_call:\n call f_inner\n add rax, 1\n add rsp, 40\n ret\n"
        ".p2align 4, 0xcc\n.globl f_inner\nf_inner:\n .byte 0x48, 0x8d, 0x81, 0x64, 0, 0, 0\n ret\n"
        // f_sq(x) = x * x; a fixed hook sets rcx to 3 at its start
        ".p2align 4, 0xcc\n.globl f_sq\nf_sq:\n .byte 0x48, 0x89, 0xc8\n .byte 0x48, 0x0f, 0xaf, 0xc1\n ret\n"
        // f_ret(x) = x + 1000; the script returns 77 from it for x 1
        ".p2align 4, 0xcc\n.globl f_ret\nf_ret:\n .byte 0x48, 0x8d, 0x81, 0xe8, 0x03, 0, 0\n ret\n"
        // f_keep(x) = x through xmm5, across a hooked nop (the script does float maths)
        ".p2align 4, 0xcc\n.globl f_keep\nf_keep:\n .byte 0x66, 0x48, 0x0f, 0x6e, 0xe9\n.globl at_keep\nat_keep:\n .byte 0x0f, 0x1f, 0x44, 0, 0\n"
        " .byte 0x66, 0x48, 0x0f, 0x7e, 0xe8\n ret\n"
        // f_flags(x) = (x == 0), the flags of test rcx, rcx across a hooked nop (the script sets zf for 3)
        ".p2align 4, 0xcc\n.globl f_flags\nf_flags:\n .byte 0x48, 0x85, 0xc9\n.globl at_flags\nat_flags:\n .byte 0x0f, 0x1f, 0x44, 0, 0\n"
        " .byte 0x0f, 0x94, 0xc0\n .byte 0x0f, 0xb6, 0xc0\n ret\n"
        // f_skip(x) = x + 1 + 2 + 4; hooked at the first add (covering two): the script skips to one of the others
        ".p2align 4, 0xcc\n.globl f_skip\nf_skip:\n .byte 0x48, 0x89, 0xc8\n.globl at_skip1\nat_skip1:\n .byte 0x48, 0x83, 0xc0, 0x01\n"
        ".globl at_skip2\nat_skip2:\n .byte 0x48, 0x83, 0xc0, 0x02\n.globl at_skip4\nat_skip4:\n .byte 0x48, 0x83, 0xc0, 0x04\n ret\n"
        // f_rip() = g_value through a rip-relative operand, hooked (a count): the operand moved
        ".p2align 4, 0xcc\n.globl f_rip\nf_rip:\n mov rax, qword ptr [rip + g_value]\n ret\n"
        // f_probe(a, b, c, d) = d; hooked at its start: the script's checks, and r9 set to a 64-bit value
        ".p2align 4, 0xcc\n.globl f_probe\nf_probe:\n .byte 0x4c, 0x89, 0xc8, 0x90, 0x90\n ret\n"
        // f_bad(x) = x + 1; a second mod's script errors in its hook for 13 (stopped, the game goes on)
        ".p2align 4, 0xcc\n.globl f_bad\nf_bad:\n .byte 0x48, 0x8d, 0x41, 0x01, 0x90\n ret\n"
        // f_wrong(x) = x; a hook made for other bytes (left out)
        ".p2align 4, 0xcc\n.globl f_wrong\nf_wrong:\n .byte 0x48, 0x89, 0xc8, 0x90, 0x90\n ret\n"
        ".p2align 4, 0xcc\n.att_syntax prefix\n");
