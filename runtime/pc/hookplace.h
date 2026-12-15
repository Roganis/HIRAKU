// SPDX-License-Identifier: GPL-3.0-or-later
// Where a mod's [[hook]] goes in a PC game's code (runtime/pc/hooks.c; docs/MODS.md, "The PC games"):
// a 5-byte jump at the hooked instruction to HIRAKU's code, which runs the hook's steps, then the
// instructions the jump covered, moved, then jumps back after them. This says which whole
// instructions those are, whether they can be moved and still do what they did (a relative jump or
// call made to land where it did; a short one made long), and refuses a place where that can't be
// promised: an instruction it doesn't know, code that ends (ret, jmp) before the 5 bytes, a loop or
// jecxz (no long form), and anything that jumps or points into the covered bytes after the first
// (a jump from elsewhere, a pointer in a table, a loop's own branch back), which would land in the
// middle of the jump. Plain C on the program's bytes as mapped, no Windows: the unit test runs it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "x86dec.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HK_HOOK_JMP 5   // the jump's bytes (E9 and a 32-bit offset)

// Why a place is refused (what refused it in hk_place.why_at)
enum {
    HK_PLACE_OK = 0,
    HK_PLACE_NOT_CODE,      // `at` isn't in the program's code (an executable section)
    HK_PLACE_UNKNOWN,       // an instruction the decoder doesn't know (why_at: it)
    HK_PLACE_ENDS,          // the code ends (ret, jmp, int3...) before the jump's 5 bytes (why_at: there)
    HK_PLACE_SHORT_LOOP,    // loop, loope, loopne, jecxz or xbegin among the covered: no longer form
    HK_PLACE_FAR,           // a far jump or call, sysenter...: not moved
    HK_PLACE_REL16,         // a jump or call with a 16-bit offset (66): not moved
    HK_PLACE_BRANCH_IN,     // a jump or call at why_at lands inside the covered bytes
    HK_PLACE_POINTER_IN,    // an address at why_at (a table's, an operand's) points inside them
    HK_PLACE_UNSURE,        // the code around it couldn't be made out, and the byte at why_at could be
                            // a short jump into the covered bytes
    HK_PLACE_OVERLAP_HOOK,  // the covered bytes overlap another hook's (why_at: its place)
    HK_PLACE_OVERLAP_PATCH, // ... a [[patch]]'s (why_at: its address)
    HK_PLACE_NOT_YET,       // (no longer given: 64-bit code is moved since 2026-12-07)
    HK_PLACE_CALL_MOVE,     // 64-bit code: a call among the covered that can't be moved so it returns into
                            // the game's code (an indirect call before the last, one through [rsp])
    HK_PLACE_REACH,         // 64-bit code: a rip-relative operand or a jump among the covered that doesn't
                            // reach its target from HIRAKU's code (more than 2 GB away)
};

// The program as mapped: map[0] at address `base`, `size` bytes (SizeOfImage); its executable
// sections; its base relocation table (offsets in map; 0: none, and the whole image is searched for
// addresses instead)
struct hk_code {
    const uint8_t *map;
    uint64_t base;
    uint32_t size;
    int bits;   // 32 or 64
    struct { uint32_t lo, hi; } text[16];
    int ntext;
    uint32_t relocs, relocs_size;
    uint32_t pdata, pdata_size;   // 64-bit: the exception directory (each function's start; 0: none)
};
// The PE image mapped at `map` (its address `base`): its sections and relocation table. 0: not a PE image
int hk_code_open(struct hk_code *c, const void *map, uint64_t base);

struct hk_place {
    uint64_t at;      // the hooked instruction's address
    uint8_t covered;  // the covered instructions' bytes (>= HK_HOOK_JMP)
    uint8_t n;        // how many
    struct hk_x86 ins[HK_HOOK_JMP];
    uint8_t bytes[HK_HOOK_JMP + 15];   // the covered bytes as they were (once the jump is there, the
                                       // code is no longer: these are what moves)
    int why;          // HK_PLACE_*
    uint64_t why_at;
    uint8_t done;     // in place already (hk_place_check: never refused, and wins over any it overlaps)
};

// The instructions the jump at `at` covers (p->at, covered, n, ins); 0 with p->why set when they can't be
// moved as they are (the place alone: hk_place_check looks at the rest of the program)
int hk_place_take(const struct hk_code *c, uint64_t at, struct hk_place *p);

// The places hk_place_take took (why 0), each refused (why set) where a jump, a call or an address in
// the program lands inside its covered bytes after the first, or where its covered bytes overlap
// another's before it in the list or one in place already (done; one at the same address is the
// same place: not refused). Places with why set are left out. The program is searched once for all
void hk_place_check(const struct hk_code *c, struct hk_place *places, int n);

// The covered instructions as they run elsewhere, at address `to`: each relative jump or call made
// to land where it did (a short one long), a call last of them made a push of its return address
// (the instruction after the covered ones) and a jump, so the function called returns into the
// game's code. *runs_on: the code after them must be jumped back to (0 when they end in a jump, a
// ret, or that call). The bytes in out (cap: 96 is room for any), or 0 when they can't be.
// 64-bit code (2026-12-07): rip-relative operands re-pointed too, `to` within 2 GB of their targets
// (0 when one isn't: HK_PLACE_REACH); a call last pushes its 8-byte return address without touching a
// register or a flag (lea rsp, [rsp-8]; two dword movs; then a jmp, or the indirect call's own operand
// as a jmp)
size_t hk_place_move(const struct hk_code *c, const struct hk_place *p, uint64_t to, uint8_t *out, size_t cap, int *runs_on);
// ... and where each covered instruction starts in that moved code (offs[i] for p->ins[i]), so a hook
// that skips to an instruction among the covered goes on at its moved copy; the same bytes as
// hk_place_move's
size_t hk_place_move_at(const struct hk_code *c, const struct hk_place *p, uint64_t to, uint8_t *out, size_t cap, int *runs_on, uint8_t *offs);

// A refusal in words, for the logs ("a jump at 0x1000a0b2 lands inside its bytes")
const char *hk_place_why(int why);

// ---- [[find]]: a place in the program by its bytes (docs/MODS.md) --------------------------------
enum { HK_FIND_OK = 0, HK_FIND_NONE = 2, HK_FIND_MANY = 3, HK_FIND_READ = 4 };   // (link.h's HK_PC_FIND_*)
// "84 c0 ?? 7f" into bytes and a mask (0: any byte); how many, 0 when it isn't such a pattern
size_t hk_find_pattern(const char *text, uint8_t *bytes, uint8_t *mask, size_t cap);
// The pattern's n-th place (nth 0: its only one) in [lo, hi) (this run's addresses; 0, 0: the
// program's code), offset added; read 1: where the call or jump there goes (E8, E9, 0F 8x), 2: the
// 32-bit word there. HK_FIND_OK with *out, else why not (*count: the places found)
int hk_find_run(const struct hk_code *c, const uint8_t *bytes, const uint8_t *mask, size_t n, uint64_t lo, uint64_t hi, int nth, int64_t offset,
                int read, uint64_t *out, int *count);

#ifdef __cplusplus
}
#endif
