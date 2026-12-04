// SPDX-License-Identifier: GPL-3.0-or-later
// An x86 instruction's length and parts, for the mods' hooks in the PC games' processes
// (runtime/pc/hookplace.h; docs/MODS.md, "The PC games"): which whole instructions a hook's jump
// covers, which of them branch and where, so they can be moved elsewhere and still land where they
// did. Strict: an opcode it doesn't know, or one that isn't valid, is 0 (never a guess), as a hook
// put over code it can't read would break the game. Table-driven; 32-bit code now, 64-bit code
// (REX, RIP-relative addresses, 64-bit immediates) decoded the same way for the 64-bit games later.
// Plain C, no Windows: the unit test runs it on the build's own machine.
// (runtime/pc32/x86.c is the 32-bit loader's own, lenient decoder for finding the game's tables.)
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// What an instruction does to the flow of the code
enum {
    HK_X86_NEXT = 0,   // runs on to the next instruction
    HK_X86_JCC,        // a conditional jump to a relative place (rel_size 1, 2 or 4)
    HK_X86_JMP,        // a jump to a relative place
    HK_X86_CALL,       // a call to a relative place
    HK_X86_LOOP,       // loop, loope, loopne, jecxz (one byte of offset, no longer form), xbegin
    HK_X86_RET,        // ret, ret n, retf, iret
    HK_X86_JMP_IND,    // a jump through a register or memory
    HK_X86_CALL_IND,   // a call through a register or memory
    HK_X86_FAR,        // a far jump or call (direct or through memory), sysenter, syscall and their returns
    HK_X86_STOP,       // never runs on: int3, int1, hlt, ud0, ud1, ud2
};

struct hk_x86 {
    uint8_t len;        // its bytes, prefixes included
    uint8_t flow;       // HK_X86_*
    uint8_t map;        // 0 one-byte opcodes, 1 0F xx, 2 0F 38 xx, 3 0F 3A xx (a VEX one's map)
    uint8_t opcode;     // the opcode byte in its map
    uint8_t vex;        // 1: VEX-encoded (AVX)
    uint8_t prefixes;   // the legacy prefixes and REX before the opcode
    uint8_t opsize16;   // 66: 16-bit operands
    uint8_t addr16;     // 67: 16-bit addresses (32-bit code), 32-bit addresses (64-bit code)
    uint8_t rex;        // 64-bit code: the REX prefix (0 none)
    uint8_t modrm_at;   // where its ModRM byte is (0: it has none)
    uint8_t modrm;
    uint8_t disp_at, disp_size;   // its address or displacement (0: none)
    uint8_t imm_at, imm_size;     // its immediate (enter's two together: 3; 0: none)
    uint8_t rel_at, rel_size;     // a relative jump's or call's offset (1, 2 or 4; 0: not relative)
    uint8_t rip;        // 64-bit code: the memory operand is [rip + displacement]
};

// The instruction at code (avail bytes there at most), in code of `bits` 32 or 64: its length, or 0
// when it isn't one this decoder knows (an invalid opcode, EVEX, XOP, more than 15 bytes, cut short)
int hk_x86_decode(const uint8_t *code, size_t avail, int bits, struct hk_x86 *x);

// A relative jump's or call's target: the instruction at `addr` (its bytes at code), decoded in x
uint64_t hk_x86_target(const struct hk_x86 *x, const uint8_t *code, uint64_t addr);

#ifdef __cplusplus
}
#endif
