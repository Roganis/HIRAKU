// SPDX-License-Identifier: GPL-3.0-or-later
// Mods' [[hook]]s in a PC game's own process (hooks.h; docs/MODS.md, "The PC games"). A hook's
// instruction is replaced by a 5-byte jump to code of HIRAKU's (one place a hooked address, every
// hook at it): it saves the flags and the general registers, runs the hooks' steps on them in the
// list's order (run_place), puts them back as the steps left them, runs the instructions the jump
// covered, moved (hookplace.h: relative jumps and calls made to land where they did), and jumps
// back after them. The steps run on whichever of the game's threads reaches the instruction, as
// many at once as reach it: they keep nothing of their own (a count is a locked add in the link).
//
// The list, HK_PC_HOOKS (pc/core.cpp writes it, mods-hooks.txt in the save folder), a line a hook
// in the mods' order (the first mod's first), its place in the link's arrays its line's number:
//   AT [orig=HEX] do=set|add|sub|count|call|none [reg=N | mem=ADDRESS/SIZE] [base=N] [value=N]
//      [follow=1] [when=reg:N | when=mem:ADDRESS/SIZE] [when_base=N] [min=N] [max=N] [skip=ADDRESS]
//      [ret=1] [pop=N] [fn=NAME script=K] [counter=NAME] mod=THE MOD'S NAME (the rest of the line)
// AT and the addresses in hex, as the mod wrote them (the program's own at its preferred base:
// moved with it, imagebase.h); reg: 0-7 eax ecx edx ebx esp ebp esi edi, 8 eflags; value: the
// operand, signed (follow=1: the link's hook_value instead, a setting's now); min and max signed.
// base / when_base: the memory is at that register plus ADDRESS (an offset, 32 bits, wrapping),
// read and written through the guarded copy (a bad address: the step does nothing). skip: after the
// steps, the game goes on at ADDRESS (the moved instructions not run); ret: it returns from the
// function, eax as the steps left it, pop bytes of arguments off (esp must be at the return
// address). call: the function fn of game script K (gamescript.h), which may skip or return too.
// The first hook at a place that skips or returns ends the place's steps.
//
// With game scripts (HK_PC_GAME_SCRIPTS, the list gamescript.c reads), the scripts' DLL
// (HK_PC_LUA_DLL, hiraku-lua32.dll) is loaded here, before the hooks; with none, it never is.
#include "hooks.h"

#include "cabinet.h"
#include "gamescript.h"
#include "hookplace.h"
#include "imagebase.h"
#include "link.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OP_SET, OP_ADD, OP_SUB, OP_COUNT, OP_CALL, OP_NONE };
#define REG_MEMORY 0xffu
#define REG_SETTING 0xfeu   // a when's: a setting's value (the link's hook_when)
#define REG_ESP 4u
#define REG_EFLAGS 8u
#define FLAGS_STATUS 0x8d5u   // CF PF AF ZF SF OF: what a hook may change of eflags

// A hook's step, as run_place runs it
struct step {
    uint8_t op, reg, size;              // reg: 0-8, or REG_MEMORY (mem, size bytes)
    uint8_t when, when_reg, when_size;  // its condition: a register or memory (when_mem) from min to max
    uint8_t base, when_base;            // memory at a register plus mem (when_mem) as an offset (REG_MEMORY: none)
    uint8_t ret;                        // return from the function after the step (pop bytes)
    volatile int32_t *follow;           // the operand: a setting's, from the link (else imm)
    int32_t imm;
    uint8_t *mem, *when_mem;   // (when_reg REG_SETTING: when_mem the link's hook_when word)
    int64_t min, max;
    volatile uint32_t *runs_lo, *runs_hi;
    uintptr_t skip_to;                  // go on there after the step (0: no)
    uint32_t pop, mod_at;
    int script, ref;                    // a call: game script and its function's reference
};

// A line of the list
struct hook {
    uint32_t at, mem_at, when_at;   // as the mod wrote them
    uint8_t *orig;                   // its original bytes (moved as the loader moved the program), or none
    int norig;
    struct step step;
    char mod[80];
    char fn[64], counter[48];   // a call's function; a count's counter's name (hk.counter)
    int script;                 // its mod's game script (-1: none)
    uint32_t skip_at;           // skip: where, as the mod wrote it
    int find_at, find_skip;     // at / skip a [[find]]'s place (-1: no)
    int place;      // its place's number
    int fits;       // its original bytes are there (or it has none)
    unsigned state; // HK_PC_HOOK_*
};

// A hooked address: run_place runs its steps (those of its hooks whose bytes fit, in the list's order)
struct place {
    uintptr_t at;
    uint32_t mod_at;
    struct step *steps;
    int nsteps;
    struct hk_place where;   // its covered instructions (hookplace.h)
    unsigned state;          // HK_PC_HOOK_*
    int said;                // its waiting said
};

static struct hook *g_hooks;
static int g_nhooks;
static struct place *g_places;
static int g_nplaces, g_waiting;
static struct hk_image g_img;
static struct hk_code g_code;
static struct hk_pc_mods g_own;   // no hiraku-pc: the hooks' values and counts here
static struct hk_pc_mods *g_mods;
static const struct hk_lua_api *g_lua;   // the game scripts' DLL, when the mods have one
static const uintptr_t *g_patch_at;
static const size_t *g_patch_n;
static int g_npatches;

// ---- run on the game's threads, as it reaches a hooked instruction ----------------------------
// Only the general registers: the game's SSE and x87 registers aren't saved, so nothing here may
// touch them (general-regs-only), nor call anything that might

// the registers as the code below pushed them (pushfd, pushad): edi esi ebp esp ebx edx ecx eax, eflags
static const uint8_t FRAME[9] = {7, 6, 5, 4, 3, 2, 1, 0, 8};

__attribute__((target("general-regs-only"))) static inline uint32_t read_mem(const uint8_t *m, int size) {
    if (size == 1) return *(const volatile uint8_t *)m;
    if (size == 2) {
        uint16_t v;
        __builtin_memcpy(&v, (const void *)m, 2);
        return v;
    }
    uint32_t v;
    __builtin_memcpy(&v, (const void *)m, 4);
    return v;
}
__attribute__((target("general-regs-only"))) static inline void write_mem(uint8_t *m, int size, uint32_t v) {
    if (size == 1) *(volatile uint8_t *)m = (uint8_t)v;
    else if (size == 2) {
        const uint16_t h = (uint16_t)v;
        __builtin_memcpy(m, &h, 2);
    } else {
        __builtin_memcpy(m, &v, 4);
    }
}
__attribute__((target("general-regs-only"))) static inline int64_t signed_of(uint32_t v, int size) {
    return size == 1 ? (int64_t)(int8_t)v : size == 2 ? (int64_t)(int16_t)v : (int64_t)(int32_t)v;
}

// A copy that may fail: n bytes from src to dst, 1, or 0 when either isn't there (the vectored
// exception handler below turns the fault in the copy into the answer). Only general registers
__asm__(".text\n.globl _hk_guard_copy\n_hk_guard_copy:\n"
        " pushl %esi\n pushl %edi\n movl 12(%esp), %edi\n movl 16(%esp), %esi\n movl 20(%esp), %ecx\n cld\n"
        ".globl _hk_guard_from\n_hk_guard_from:\n rep movsb\n"
        ".globl _hk_guard_to\n_hk_guard_to:\n movl $1, %eax\n popl %edi\n popl %esi\n ret\n"
        ".globl _hk_guard_fault\n_hk_guard_fault:\n xorl %eax, %eax\n popl %edi\n popl %esi\n ret\n");
int __cdecl hk_guard_copy(void *dst, const void *src, unsigned n);
extern char hk_guard_from[], hk_guard_to[], hk_guard_fault[];
static LONG CALLBACK guard_fault(EXCEPTION_POINTERS *e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    const uintptr_t ip = (uintptr_t)e->ContextRecord->Eip;
    if ((code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_GUARD_PAGE) && ip >= (uintptr_t)hk_guard_from && ip < (uintptr_t)hk_guard_to) {
        e->ContextRecord->Eip = (DWORD)(uintptr_t)hk_guard_fault;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// a step's memory: its place (absolute, checked at start) or a register plus its offset (guarded)
__attribute__((target("general-regs-only"))) static inline int mem_read(const uint32_t *f, uint8_t base, const uint8_t *m, int size, uint32_t *v) {
    if (base == REG_MEMORY) {
        *v = read_mem(m, size);
        return 1;
    }
    const uint32_t a = (base == REG_ESP ? f[3] + 12 : f[FRAME[base]]) + (uint32_t)(uintptr_t)m;
    *v = 0;
    return hk_guard_copy(v, (const void *)(uintptr_t)a, (unsigned)size);
}

// The steps of a place, on the registers the place's code pushed (f: pushad's eight, then eflags,
// then two words of room: f[9] where esp goes, f[10] a word there). 0: on to the moved instructions;
// 1: the code goes on as f[9] and f[10] say (a skip, a return: the place's code loads esp from f[9]
// and returns, through the word put there)
__attribute__((target("general-regs-only"), used)) static uint32_t __cdecl run_place(const struct place *p, uint32_t *f) {
    for (int i = 0; i < p->nsteps; i++) {
        const struct step *s = &p->steps[i];
        if (s->when) {
            uint32_t w = 0;
            int64_t v;
            if (s->when_reg == REG_SETTING) {
                v = *(const volatile int32_t *)s->when_mem;
            } else if (s->when_reg == REG_MEMORY) {
                if (!mem_read(f, s->when_base, s->when_mem, s->when_size, &w)) continue;
                v = signed_of(w, s->when_size);
            } else {
                v = s->when_reg == REG_ESP ? (int64_t)(int32_t)(f[3] + 12)   // (the game's: before the place's code)
                                           : (int64_t)(int32_t)f[FRAME[s->when_reg]];
            }
            if (v < s->min || v > s->max) continue;
        }
        uintptr_t skip = s->skip_to;
        uint32_t ret = s->ret, pop = s->pop;
        if (s->op == OP_COUNT) {
            if (__atomic_fetch_add(s->runs_lo, 1u, __ATOMIC_RELAXED) == 0xffffffffu) __atomic_fetch_add(s->runs_hi, 1u, __ATOMIC_RELAXED);
        } else if (s->op == OP_CALL) {
            uint32_t target = 0, value = 0, n = 0;
            const int act = g_lua ? g_lua->hook(s->script, s->ref, f, s->mod_at, &target, &value, &n) : HK_LUA_GO_ON;
            if (act == HK_LUA_SKIP) skip = target, ret = 0;
            else if (act == HK_LUA_RET) f[7] = value, ret = 1, pop = n, skip = 0;
        } else if (s->op != OP_NONE) {
            const uint32_t operand = s->follow ? (uint32_t)*s->follow : (uint32_t)s->imm;
            uint32_t now;
            if (s->reg == REG_MEMORY) {
                if (!mem_read(f, s->base, s->mem, s->size, &now)) continue;
            } else {
                now = f[FRAME[s->reg]];
            }
            const uint32_t v = s->op == OP_SET ? operand : s->op == OP_ADD ? now + operand : now - operand;
            if (s->reg == REG_MEMORY && s->base == REG_MEMORY) write_mem(s->mem, s->size, v);
            else if (s->reg == REG_MEMORY) {
                const uint32_t a = (s->base == REG_ESP ? f[3] + 12 : f[FRAME[s->base]]) + (uint32_t)(uintptr_t)s->mem;
                hk_guard_copy((void *)(uintptr_t)a, &v, (unsigned)s->size);
            } else if (s->reg == REG_EFLAGS) f[8] = (f[8] & ~FLAGS_STATUS) | (v & FLAGS_STATUS);
            else f[FRAME[s->reg]] = v;   // (esp: refused when the list is read)
        }
        if (skip) {   // esp to f[10], then a return through it: the game goes on at `skip`, esp as it was
            f[10] = (uint32_t)skip;
            f[9] = (uint32_t)(uintptr_t)&f[10];
            return 1;
        }
        if (ret) {    // the return address moved up by pop (stdcall's arguments), esp to it, a return
            const uint32_t sp = f[3] + 12, back = *(const uint32_t *)(uintptr_t)sp;
            *(uint32_t *)(uintptr_t)(sp + pop) = back;
            f[9] = sp + pop;
            return 1;
        }
    }
    return 0;
}

// ---- putting them in place ----------------------------------------------------------------------

static uint8_t *g_room;   // the places' code: one block, filled from its start
static size_t g_room_used;
#define ROOM (64u << 10)

static void put32(uint8_t *o, uint32_t v) { memcpy(o, &v, 4); }

static int present(const void *at, size_t n) {
    for (const uint8_t *p = at, *end = p + n; p < end;) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery(p, &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return 0;
        p = (const uint8_t *)mi.BaseAddress + mi.RegionSize;
    }
    return 1;
}
static int writable(const void *at, size_t n) {
    MEMORY_BASIC_INFORMATION mi;
    if (!present(at, n) || !VirtualQuery(at, &mi, sizeof mi)) return 0;
    return (mi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}
// an address of the program's, as the mod wrote it: where it is in this run if it's in the program's image
static uint8_t *in_program(uint32_t a, int n) {
    const uint64_t r = hk_image_move(&g_img, a);
    if (!g_img.size || r < g_img.real || r + (uint64_t)n > g_img.real + g_img.size) return NULL;
    return (uint8_t *)(uintptr_t)r;
}

static char *hex_of(const uint8_t *b, int n, char *out) {
    out[0] = 0;
    for (int i = 0; i < n && i < 24; i++) sprintf(out + 2 * i, "%02x", b[i]);
    return out;
}

static void set_state(int h, unsigned state, uint32_t detail) {
    g_hooks[h].state = state;
    g_mods->hook_state[h] = (uint8_t)state;
    g_mods->hook_detail[h] = detail;
}

static void refuse_place(struct place *pl, int why, uint32_t why_at) {
    pl->state = HK_PC_HOOK_REFUSED + (unsigned)why;
    char bytes[64];
    const int n = present((const void *)pl->at, 8) ? 8 : 0;
    hex_of((const uint8_t *)pl->at, n, bytes);
    for (int h = 0; h < g_nhooks; h++) {
        if (g_hooks[h].place != (int)(pl - g_places) || g_hooks[h].state >= HK_PC_HOOK_REFUSED) continue;
        set_state(h, HK_PC_HOOK_REFUSED + (unsigned)why, why_at);
        hk_log("hiraku-pc: mods: %s: its hook at %08lx is refused, left out: %s (at %08lx; the bytes there: %s)", g_hooks[h].mod,
               (unsigned long)pl->mod_at, hk_place_why(why), (unsigned long)why_at, n ? bytes : "none");
    }
}

// the jump at the place: as one 8-byte write when its 5 bytes are in one aligned 8 (a thread running
// there sees the old instruction or the jump), then the rest of the covered bytes int3 (never reached:
// nothing lands there, hk_place_check saw to it)
static void write_jump(uint8_t *at, const uint8_t *to, int covered) {
    DWORD old;
    VirtualProtect(at, (SIZE_T)covered, PAGE_EXECUTE_READWRITE, &old);
    uint8_t jmp[5] = {0xe9};
    put32(jmp + 1, (uint32_t)(uintptr_t)to - (uint32_t)(uintptr_t)(at + 5));
    const uintptr_t a = (uintptr_t)at;
    if ((a & 7) + 5 <= 8) {
        uint64_t *q = (uint64_t *)(a & ~(uintptr_t)7), v = *q;
        memcpy((uint8_t *)&v + (a & 7), jmp, 5);
        __atomic_store_n(q, v, __ATOMIC_SEQ_CST);
    } else {
        memcpy(at, jmp, 5);
    }
    memset(at + 5, 0xcc, (size_t)covered - 5);
    VirtualProtect(at, (SIZE_T)covered, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, (SIZE_T)covered);
}

// The place's code:
//   lea esp, [esp-8]              two words of room (run_place's f[9], f[10]: a skip's or a return's)
//   pushfd; cld; pushad
//   [a place with a script's call: mov ebp, esp; sub esp, 528; and esp, -16; fxsave [esp]; fninit;
//    ldmxcsr 0x1f80 (the x87 and SSE as Lua wants them, the game's kept); push ebp]
//   [else: push esp]
//   push place; call run_place; add esp, 8
//   [fxrstor [esp]; mov esp, ebp]
//   test eax, eax; jz +6; popad; popfd; mov esp, [esp]; ret      (a skip or a return)
//   popad; popfd; lea esp, [esp+8]; the covered instructions moved; jmp back
// NULL: no room
static uint8_t *build(struct place *pl) {
    uint8_t buf[256];
    if (!g_room) {
        g_room = VirtualAlloc(NULL, ROOM, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!g_room) return NULL;
    }
    const size_t start = (g_room_used + 15) & ~(size_t)15;
    if (start + sizeof buf > ROOM) return NULL;
    uint8_t *code = g_room + start;
    int full = 0;
    for (int i = 0; i < pl->nsteps; i++) full |= pl->steps[i].op == OP_CALL;
    size_t n = 0;
#define B(...)                                            \
    do {                                                  \
        const uint8_t b_[] = {__VA_ARGS__};               \
        memcpy(buf + n, b_, sizeof b_), n += sizeof b_;   \
    } while (0)
    B(0x8d, 0x64, 0x24, 0xf8, 0x9c, 0xfc, 0x60);
    if (full) {
        B(0x89, 0xe5, 0x81, 0xec, 0x10, 0x02, 0x00, 0x00, 0x83, 0xe4, 0xf0, 0x0f, 0xae, 0x04, 0x24, 0xdb, 0xe3);
        B(0x68, 0x80, 0x1f, 0x00, 0x00, 0x0f, 0xae, 0x14, 0x24, 0x83, 0xc4, 0x04, 0x55);
    } else {
        B(0x54);
    }
    B(0x68);
    put32(buf + n, (uint32_t)(uintptr_t)pl), n += 4;
    B(0xe8);
    put32(buf + n, (uint32_t)(uintptr_t)run_place - (uint32_t)(uintptr_t)(code + n + 4)), n += 4;
    B(0x83, 0xc4, 0x08);
    if (full) B(0x0f, 0xae, 0x0c, 0x24, 0x89, 0xec);
    B(0x85, 0xc0, 0x74, 0x06, 0x61, 0x9d, 0x8b, 0x24, 0x24, 0xc3);
    B(0x61, 0x9d, 0x8d, 0x64, 0x24, 0x08);
#undef B
    int runs_on = 0;
    const size_t moved = hk_place_move(&g_code, &pl->where, (uintptr_t)(code + n), buf + n, sizeof buf - n - 5, &runs_on);
    if (!moved) return NULL;
    n += moved;
    if (runs_on) {
        buf[n] = 0xe9;
        put32(buf + n + 1, (uint32_t)(pl->at + pl->where.covered) - (uint32_t)(uintptr_t)(code + n + 5));
        n += 5;
    }
    DWORD old;
    VirtualProtect(g_room, ROOM, PAGE_EXECUTE_READWRITE, &old);
    memcpy(code, buf, n);
    VirtualProtect(g_room, ROOM, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), code, n);
    g_room_used = start + n;
    return code;
}

// Each place not in place nor refused: its hooks whose original bytes are there; then those that can
// go, all checked against the program together, put in
static void try_places(void) {
    struct hk_place *pl = calloc((size_t)g_nplaces, sizeof *pl);
    if (!pl) return;
    int any = 0;
    g_waiting = 0;
    for (int k = 0; k < g_nplaces; k++) {
        struct place *p = &g_places[k];
        pl[k] = p->where;
        if (p->state == HK_PC_HOOK_IN) {
            pl[k].done = 1;
            continue;
        }
        pl[k].why = -1;   // (left out of the check)
        if (p->state >= HK_PC_HOOK_REFUSED) continue;
        int fit = 0;
        for (int h = 0; h < g_nhooks; h++) {
            struct hook *hk = &g_hooks[h];
            if (hk->place != k || hk->state >= HK_PC_HOOK_REFUSED) continue;
            hk->fits = !hk->norig || (present((const void *)p->at, (size_t)hk->norig) && !memcmp((const void *)p->at, hk->orig, (size_t)hk->norig));
            fit += hk->fits;
        }
        if (!fit) {
            if (!p->said++) {
                char now[64], want[64];
                const int n = present((const void *)p->at, 8) ? 8 : 0;
                for (int h = 0; h < g_nhooks; h++)
                    if (g_hooks[h].place == k && g_hooks[h].state < HK_PC_HOOK_REFUSED) {
                        set_state(h, HK_PC_HOOK_WAITING, (uint32_t)p->mod_at);
                        hk_log("hiraku-pc: mods: %s: its hook at %08lx waits for its original bytes (%s; there now: %s)", g_hooks[h].mod,
                               (unsigned long)p->mod_at, hex_of(g_hooks[h].orig, g_hooks[h].norig, want), n ? hex_of((const uint8_t *)p->at, n, now) : "none");
                    }
            }
            p->state = HK_PC_HOOK_WAITING;
            g_waiting++;
            continue;
        }
        if (!hk_place_take(&g_code, p->at, &pl[k])) {
            p->where = pl[k];
            refuse_place(p, pl[k].why, (uint32_t)hk_image_unmove(&g_img, pl[k].why_at));
            pl[k].why = -1;
            continue;
        }
        // a [[patch]] over the covered bytes: the patch goes in, the hook doesn't
        for (int i = 0; i < g_npatches; i++)
            if (g_patch_at[i] < p->at + pl[k].covered && p->at < g_patch_at[i] + g_patch_n[i]) {
                pl[k].why = HK_PLACE_OVERLAP_PATCH, pl[k].why_at = g_patch_at[i];
                break;
            }
        any = 1;
    }
    if (any) hk_place_check(&g_code, pl, g_nplaces);
    for (int k = 0; k < g_nplaces && any; k++) {
        struct place *p = &g_places[k];
        if (p->state == HK_PC_HOOK_IN || p->state >= HK_PC_HOOK_REFUSED || pl[k].why == -1) continue;
        p->where = pl[k];
        if (pl[k].why) {
            refuse_place(p, pl[k].why, (uint32_t)hk_image_unmove(&g_img, pl[k].why_at));
            continue;
        }
        // its steps: those of its hooks that fit, in the list's order
        int n = 0;
        for (int h = 0; h < g_nhooks; h++) n += g_hooks[h].place == k && g_hooks[h].fits && g_hooks[h].state < HK_PC_HOOK_REFUSED;
        p->steps = calloc((size_t)n, sizeof *p->steps);
        if (!p->steps) continue;
        for (int h = 0; h < g_nhooks; h++)
            if (g_hooks[h].place == k && g_hooks[h].fits && g_hooks[h].state < HK_PC_HOOK_REFUSED) p->steps[p->nsteps++] = g_hooks[h].step;
        uint8_t *code = build(p);
        if (!code) {
            for (int h = 0; h < g_nhooks; h++)
                if (g_hooks[h].place == k && g_hooks[h].state < HK_PC_HOOK_REFUSED) {
                    set_state(h, HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_ROOM, p->mod_at);
                    hk_log("hiraku-pc: mods: %s: its hook at %08lx is refused, left out: no room for its code", g_hooks[h].mod, (unsigned long)p->mod_at);
                }
            p->state = HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_ROOM;
            continue;
        }
        char was[64];
        hex_of((const uint8_t *)p->at, p->where.covered, was);
        write_jump((uint8_t *)p->at, code, p->where.covered);
        p->state = HK_PC_HOOK_IN;
        for (int h = 0; h < g_nhooks; h++) {
            if (g_hooks[h].place != k || g_hooks[h].state >= HK_PC_HOOK_REFUSED) continue;
            if (!g_hooks[h].fits) {   // its original isn't what's there: left out for good (the jump is there now)
                set_state(h, HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_ORIGINAL, p->mod_at);
                hk_log("hiraku-pc: mods: %s: its hook at %08lx is left out: its original bytes aren't there (another hook at that address went in)",
                       g_hooks[h].mod, (unsigned long)p->mod_at);
                continue;
            }
            set_state(h, HK_PC_HOOK_IN, (uint32_t)p->at);
            if (p->at == p->mod_at)
                hk_log("hiraku-pc: mods: %s: hook at %08lx in place (%d instruction%s, %d bytes moved: %s)", g_hooks[h].mod, (unsigned long)p->mod_at,
                       p->where.n, p->where.n == 1 ? "" : "s", p->where.covered, was);
            else
                hk_log("hiraku-pc: mods: %s: hook at %08lx (the mod's; %p in this run) in place (%d instruction%s, %d bytes moved: %s)", g_hooks[h].mod,
                       (unsigned long)p->mod_at, (void *)p->at, p->where.n, p->where.n == 1 ? "" : "s", p->where.covered, was);
        }
    }
    free(pl);
}

// ---- the list ---------------------------------------------------------------------------------

static char *read_list(const char *path) {
    if (!path || !*path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *t = NULL;
    size_t n = 0, cap = 0;
    for (int c; (c = fgetc(f)) != EOF;) {
        if (n + 2 > cap) {
            char *nt = realloc(t, cap = cap ? 2 * cap : 4096);
            if (!nt) break;
            t = nt;
        }
        t[n++] = (char)c;
    }
    fclose(f);
    if (t) t[n] = 0;
    return t;
}

// "reg:N" or "mem:ADDRESS/SIZE" (or, for the target, the words reg=N / mem=ADDRESS/SIZE)
static int place_of(const char *v, int is_reg, uint8_t *reg, uint32_t *addr, uint8_t *size) {
    if (is_reg) {
        const unsigned long r = strtoul(v, NULL, 10);
        if (r > 8) return 0;
        *reg = (uint8_t)r;
        return 1;
    }
    char *slash;
    *addr = (uint32_t)strtoul(v, &slash, 16);
    const long s = *slash == '/' ? strtol(slash + 1, NULL, 10) : 4;
    if (s != 1 && s != 2 && s != 4) return 0;
    *reg = REG_MEMORY, *size = (uint8_t)s;
    return 1;
}

// a line: 1 read (h filled), 0 not
static int read_line(char *line, struct hook *h) {
    memset(h, 0, sizeof *h);
    h->step.reg = REG_MEMORY;
    h->step.size = 4;
    h->step.base = h->step.when_base = REG_MEMORY;
    h->step.min = INT64_MIN, h->step.max = INT64_MAX;
    h->script = -1;
    h->find_at = h->find_skip = -1;
    char *at = line + strspn(line, " \t");
    char *end;
    if (*at == '@') {   // a [[find]]'s place
        h->find_at = (int)strtol(at + 1, &end, 10);
        if (end == at + 1) return 0;
    } else {
        h->at = (uint32_t)strtoul(at, &end, 16);
        if (end == at) return 0;
    }
    int has_op = 0, has_place = 0;
    for (char *w = end; *w;) {
        w += strspn(w, " \t");
        if (!*w) break;
        if (!strncmp(w, "mod=", 4)) {   // the rest of the line
            snprintf(h->mod, sizeof h->mod, "%s", w + 4);
            break;
        }
        char *e = w + strcspn(w, " \t");
        const char save = *e;
        *e = 0;
        char *eq = strchr(w, '=');
        if (!eq) return 0;
        *eq = 0;
        const char *k = w, *v = eq + 1;
        if (!strcmp(k, "orig")) {
            const size_t n = strlen(v) / 2;
            if (!n || n > 64 || strlen(v) % 2) return 0;
            h->orig = malloc(n);
            if (!h->orig) return 0;
            for (size_t i = 0; i < n; i++) {
                unsigned x;
                if (sscanf(v + 2 * i, "%2x", &x) != 1) return 0;
                h->orig[i] = (uint8_t)x;
            }
            h->norig = (int)n;
        } else if (!strcmp(k, "do")) {
            h->step.op = !strcmp(v, "set") ? OP_SET : !strcmp(v, "add") ? OP_ADD : !strcmp(v, "sub") ? OP_SUB : !strcmp(v, "count") ? OP_COUNT
                       : !strcmp(v, "call") ? OP_CALL : !strcmp(v, "none") ? OP_NONE : 0xff;
            if (h->step.op == 0xff) return 0;
            has_op = 1;
        } else if (!strcmp(k, "reg") || !strcmp(k, "mem")) {
            if (!place_of(v, k[0] == 'r', &h->step.reg, &h->mem_at, &h->step.size)) return 0;
            has_place = 1;
        } else if (!strcmp(k, "value")) {
            h->step.imm = (int32_t)strtoll(v, NULL, 10);
        } else if (!strcmp(k, "follow")) {
            h->step.follow = (volatile int32_t *)(uintptr_t)(*v == '1');   // (made the link's below)
        } else if (!strcmp(k, "when") && !strcmp(v, "set")) {
            h->step.when = 1, h->step.when_reg = REG_SETTING;
        } else if (!strcmp(k, "when")) {
            if (!strncmp(v, "reg:", 4) ? !place_of(v + 4, 1, &h->step.when_reg, &h->when_at, &h->step.when_size)
                                       : strncmp(v, "mem:", 4) || !place_of(v + 4, 0, &h->step.when_reg, &h->when_at, &h->step.when_size))
                return 0;
            h->step.when = 1;
        } else if (!strcmp(k, "min")) {
            h->step.min = strtoll(v, NULL, 10);
        } else if (!strcmp(k, "max")) {
            h->step.max = strtoll(v, NULL, 10);
        } else if (!strcmp(k, "base") || !strcmp(k, "when_base")) {
            const unsigned long r = strtoul(v, NULL, 10);
            if (r > 7) return 0;
            *(k[0] == 'b' ? &h->step.base : &h->step.when_base) = (uint8_t)r;
        } else if (!strcmp(k, "skip")) {
            if (*v == '@') h->find_skip = (int)strtol(v + 1, NULL, 10), h->skip_at = 1;
            else h->skip_at = (uint32_t)strtoul(v, NULL, 16);
        } else if (!strcmp(k, "ret")) {
            h->step.ret = *v == '1';
        } else if (!strcmp(k, "pop")) {
            h->step.pop = (uint32_t)strtoul(v, NULL, 10);
            if (h->step.pop > 1024 || (h->step.pop & 3)) return 0;
        } else if (!strcmp(k, "fn")) {
            snprintf(h->fn, sizeof h->fn, "%s", v);
        } else if (!strcmp(k, "script")) {
            h->script = (int)strtol(v, NULL, 10);
        } else if (!strcmp(k, "counter")) {
            snprintf(h->counter, sizeof h->counter, "%s", v);
        }   // (another key: a later HIRAKU's, left alone)
        *e = save;
        w = e;
    }
    const int needs_place = h->step.op <= OP_SUB;
    if (!has_op || (needs_place && !has_place)) return 0;
    if (needs_place && h->step.reg == REG_ESP) return 0;   // (mods.cpp refuses it)
    if (h->step.op == OP_CALL && (!h->fn[0] || h->script < 0)) return 0;
    if (h->step.op == OP_NONE && !h->skip_at && !h->step.ret) return 0;
    if (h->skip_at && h->step.ret) return 0;
    if (h->step.base != REG_MEMORY && h->step.reg != REG_MEMORY) return 0;
    if (h->step.when_base != REG_MEMORY && (!h->step.when || h->step.when_reg != REG_MEMORY)) return 0;
    if (h->step.when_reg == REG_SETTING && h->step.when_base != REG_MEMORY) return 0;
    if (!h->mod[0]) snprintf(h->mod, sizeof h->mod, "a mod");
    return 1;
}

// ---- [[find]]s ---------------------------------------------------------------------------------

static struct found { char folder[128], mod[80], name[64]; uint32_t addr; int ok; } *g_found;
static int g_nfound;

static struct hk_pc_mods *mods_area(void) {
    struct hk_pc_link *l = hk_link();
    return l->magic == HK_PC_LINK_MAGIC ? (struct hk_pc_mods *)((char *)l + HK_PC_MODS) : &g_own;
}

void hk_finds_start(void) {
    char *t = read_list(getenv("HK_PC_FINDS"));
    if (!t) return;
    struct hk_pc_mods *m = mods_area();
    HMODULE prog = (HMODULE)hk_program();
    const struct hk_image *img = hk_program_image();
    struct hk_code code;
    hk_code_open(&code, prog, (uintptr_t)prog);
    g_found = calloc(HK_PC_FINDS, sizeof *g_found);
    if (!g_found) return;
    for (char *line = strtok(t, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        char *f[10] = {0};
        int nf = 0;
        for (char *p = line; nf < 10 && p; nf++) {
            f[nf] = p;
            p = strchr(p, '\t');
            if (p) *p++ = 0;
        }
        if (nf < 10) continue;
        const int k = atoi(f[0]);
        if (k < 0 || k >= (int)HK_PC_FINDS) continue;
        if (k >= g_nfound) g_nfound = k + 1;
        struct found *fd = &g_found[k];
        snprintf(fd->name, sizeof fd->name, "%s", f[1]);
        snprintf(fd->folder, sizeof fd->folder, "%s", f[8]);
        snprintf(fd->mod, sizeof fd->mod, "%s", f[9]);
        uint8_t bytes[256], mask[256];
        const size_t n = hk_find_pattern(f[2], bytes, mask, sizeof bytes);
        const uint32_t from = (uint32_t)strtoul(f[6], NULL, 16), to = (uint32_t)strtoul(f[7], NULL, 16);
        uint64_t at = 0;
        int count = 0;
        const int r = n ? hk_find_run(&code, bytes, mask, n, from ? hk_image_move(img, from) : 0, to ? hk_image_move(img, to) : 0, atoi(f[4]),
                                      strtoll(f[3], NULL, 10), atoi(f[5]), &at, &count)
                        : HK_FIND_NONE;
        if (r == HK_FIND_OK) {
            fd->ok = 1;
            fd->addr = (uint32_t)hk_image_unmove(img, at);
            m->find_addr[k] = fd->addr;
            m->find_state[k] = HK_PC_FIND_FOUND;
            hk_log("hiraku-pc: mods: %s: [[find]] %s at %08lx (%d place%s with its bytes)", fd->mod, fd->name, (unsigned long)fd->addr, count,
                   count == 1 ? "" : "s");
        } else {
            m->find_state[k] = (uint32_t)r;
            hk_log("hiraku-pc: mods: %s: [[find]] %s %s: the tables naming it are left out", fd->mod, fd->name,
                   r == HK_FIND_NONE ? (count ? "found fewer times than its nth" : "not found in the program")
                   : r == HK_FIND_MANY ? "found in more than one place (its nth says which)"
                                       : "found, but its read (\"call\" or \"u32\") isn't there");
        }
    }
    free(t);
}

int hk_find_address(int k, uint32_t *addr) {
    if (k < 0 || k >= g_nfound || !g_found[k].ok) return 0;
    *addr = g_found[k].addr;
    return 1;
}

int hk_find_named(const char *mod, const char *name, uint32_t *addr) {
    for (int k = 0; k < g_nfound; k++)
        if (g_found[k].ok && !strcmp(g_found[k].name, name) && !strcmp(g_found[k].folder, mod)) {
            *addr = g_found[k].addr;
            return 1;
        }
    return 0;
}

// ---- the game scripts' DLL ---------------------------------------------------------------------

// hk.counter: the runs of the hooks of a script's mod that count `name`
static uint64_t counter_of(int script, const char *name) {
    uint64_t n = 0;
    for (int h = 0; h < g_nhooks && h < (int)HK_PC_HOOKS; h++)
        if (g_hooks[h].script == script && g_hooks[h].step.op == OP_COUNT && !strcmp(g_hooks[h].counter, name))
            n += (uint64_t)g_mods->hook_runs_hi[h] << 32 | g_mods->hook_runs_lo[h];
    return n;
}

static struct hk_lua_host g_host;
static int g_lua_failed;
// The game scripts in HK_PC_GAME_SCRIPTS's list, run in the DLL HK_PC_LUA_DLL names
static void start_scripts(void) {
    const char *list = getenv("HK_PC_GAME_SCRIPTS"), *dll = getenv("HK_PC_LUA_DLL");
    if (!list || !*list) return;
    HMODULE m = dll && *dll ? LoadLibraryA(dll) : NULL;
    const hk_lua_open_t open = m ? (hk_lua_open_t)(void *)GetProcAddress(m, "hk_lua_open") : NULL;
    g_host.version = HK_LUA_VERSION;
    g_host.log = hk_log;
    g_host.guard_copy = hk_guard_copy;
    g_host.base = (uintptr_t)g_img.real, g_host.size = g_img.size, g_host.preferred = (uintptr_t)g_img.preferred;
    g_host.mods = g_mods;
    g_host.counter = counter_of;
    g_host.found = hk_find_named;
    g_lua = open ? open(&g_host) : NULL;
    if (!g_lua || g_lua->version != HK_LUA_VERSION) {
        g_lua = NULL, g_lua_failed = 1;
        hk_log("hiraku-pc: mods: the game scripts' DLL (%s) couldn't be loaded (error %lu): no game script runs", dll ? dll : "none", GetLastError());
        return;
    }
    const int n = g_lua->load(list);
    hk_log("hiraku-pc: mods: %d game script%s running", n, n == 1 ? "" : "s");
}

static int g_guarded;   // the guarded copy's handler is on
static void guard_on(void) {
    if (!g_guarded++) AddVectoredExceptionHandler(1, guard_fault);
}

void hk_hooks_start(const uintptr_t *patch_at, const size_t *patch_n, int npatches) {
    struct hk_pc_link *l = hk_link();
    g_mods = l->magic == HK_PC_LINK_MAGIC ? (struct hk_pc_mods *)((char *)l + HK_PC_MODS) : &g_own;
    HMODULE prog = (HMODULE)hk_program();
    g_img = *hk_program_image();   // (its preferred base the file's: cabinet.c)
    hk_code_open(&g_code, prog, (uintptr_t)prog);
    if (getenv("HK_PC_GAME_SCRIPTS") && *getenv("HK_PC_GAME_SCRIPTS")) {
        guard_on();
        start_scripts();
    }
    char *t = read_list(getenv("HK_PC_HOOKS"));
    if (!t) {
        if (g_lua) g_lua->on_load();
        return;
    }
    g_patch_at = patch_at, g_patch_n = patch_n, g_npatches = npatches;
    int lines = 0;
    for (char *p = t; *p; p += strcspn(p, "\n"), p += *p == '\n') {
        const size_t len = strcspn(p, "\r\n");
        if (len && *p != '#') lines++;
    }
    g_hooks = calloc((size_t)lines + 1, sizeof *g_hooks);
    g_places = calloc((size_t)lines + 1, sizeof *g_places);
    if (!g_hooks || !g_places) return;
    int unread = 0;
    for (char *p = t, *next; *p; p = next) {
        const size_t len = strcspn(p, "\n");
        next = p + len + (p[len] == '\n');
        p[len] = 0;
        if (len && p[len - 1] == '\r') p[len - 1] = 0;
        if (!*p || *p == '#') continue;
        const int k = g_nhooks++;
        struct hook *h = &g_hooks[k];
        if (k >= (int)HK_PC_HOOKS || !read_line(p, h)) {
            h->place = -1;
            h->state = HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_LINE;
            if (k < (int)HK_PC_HOOKS) set_state(k, h->state, 0);
            unread++;
            continue;
        }
        struct step *s = &h->step;
        // its places by a [[find]] (hk_finds_start ran before): one not found refuses it
        if (h->find_at >= 0 || h->find_skip >= 0) {
            uint32_t a = 0, b = 0;
            if ((h->find_at >= 0 && !hk_find_address(h->find_at, &a)) || (h->find_skip >= 0 && !hk_find_address(h->find_skip, &b))) {
                h->place = -1;
                set_state(k, HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_FIND, 0);
                hk_log("hiraku-pc: mods: %s: a hook of its is refused, left out: the [[find]] it names wasn't found (once)", h->mod);
                continue;
            }
            if (h->find_at >= 0) h->at = a;
            if (h->find_skip >= 0) h->skip_at = b;
        }
        if (s->when_reg == REG_SETTING) {
            s->when_mem = (uint8_t *)(uintptr_t)&g_mods->hook_when[k];
            if (g_mods == &g_own) g_own.hook_when[k] = 0;
        }
        if (s->follow) s->follow = &g_mods->hook_value[k];
        if (s->follow && g_mods == &g_own) g_own.hook_value[k] = s->imm;   // (no hiraku-pc: its value at the start)
        s->runs_lo = &g_mods->hook_runs_lo[k], s->runs_hi = &g_mods->hook_runs_hi[k];
        // the original bytes as the loader made them, where the program was moved
        if (h->norig && g_img.real != g_img.preferred && h->at >= g_img.preferred)
            hk_image_fix_patch(&g_img, h->at - (uint32_t)g_img.preferred, (size_t)h->norig, h->orig, NULL);
        // a call: its script's function
        s->mod_at = h->at;
        if (s->op == OP_CALL) {
            s->script = h->script;
            s->ref = g_lua ? g_lua->function_ref(h->script, h->fn) : 0;
            if (!s->ref) {
                h->place = -1;
                set_state(k, HK_PC_HOOK_REFUSED + (g_lua ? HK_PC_HOOK_WHY_FUNCTION : HK_PC_HOOK_WHY_LUA), h->at);
                hk_log("hiraku-pc: mods: %s: its hook at %08lx is refused, left out: %s %s", h->mod, (unsigned long)h->at,
                       g_lua ? "its game script has no function (or didn't load):" : "the game scripts' DLL isn't loaded:", h->fn);
                continue;
            }
        }
        // a skip's place: in the program's code
        if (h->skip_at) {
            const uint64_t to = hk_image_move(&g_img, h->skip_at);
            int code = 0;
            for (int x = 0; x < g_code.ntext; x++)
                code |= to >= g_code.base + g_code.text[x].lo && to < g_code.base + g_code.text[x].hi;
            if (!code) {
                h->place = -1;
                set_state(k, HK_PC_HOOK_REFUSED + HK_PLACE_NOT_CODE, h->skip_at);
                hk_log("hiraku-pc: mods: %s: its hook at %08lx is refused, left out: its skip_to %08lx isn't in the program's code", h->mod,
                       (unsigned long)h->at, (unsigned long)h->skip_at);
                continue;
            }
            s->skip_to = (uintptr_t)to;
        }
        if (s->base != REG_MEMORY || s->when_base != REG_MEMORY) guard_on();
        // its memory: the program's (its data), writable where the hook writes it (or a register's
        // plus an offset: looked at each time, guarded)
        if (s->base != REG_MEMORY) s->mem = (uint8_t *)(uintptr_t)h->mem_at;
        if (s->when_base != REG_MEMORY) s->when_mem = (uint8_t *)(uintptr_t)h->when_at;
        const char *bad = NULL;
        uint32_t bad_at = 0;
        if (s->reg == REG_MEMORY && s->op <= OP_SUB && s->base == REG_MEMORY) {
            s->mem = in_program(h->mem_at, s->size);
            bad_at = h->mem_at;
            if (!s->mem) bad = "isn't in the program's image (a hook's memory is the program's own: its data)";
            else if (!writable(s->mem, s->size)) bad = "is read-only (code or constants: a [[patch]] changes those)";
        }
        if (!bad && s->when && s->when_reg == REG_MEMORY && s->when_base == REG_MEMORY) {
            s->when_mem = in_program(h->when_at, s->when_size);
            bad_at = h->when_at;
            if (!s->when_mem || !present(s->when_mem, s->when_size)) bad = "(its when's) isn't in the program's image";
        }
        if (bad) {
            h->place = -1;
            set_state(k, HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_MEMORY, bad_at);
            hk_log("hiraku-pc: mods: %s: its hook at %08lx is refused, left out: its memory at %08lx %s", h->mod, (unsigned long)h->at,
                   (unsigned long)bad_at, bad);
            continue;
        }
        // its place: the hooked address (one place for every hook there)
        const uintptr_t real = (uintptr_t)hk_image_move(&g_img, h->at);
        h->place = -1;
        for (int q = 0; q < g_nplaces; q++)
            if (g_places[q].at == real) h->place = q;
        if (h->place < 0) {
            h->place = g_nplaces++;
            g_places[h->place].at = real;
            g_places[h->place].mod_at = h->at;
        }
    }
    free(t);
    if (g_img.real != g_img.preferred)
        hk_log("hiraku-pc: mods: the hooks' addresses moved with the program (at %08lx, not its own base %08lx)", (unsigned long)g_img.real,
               (unsigned long)g_img.preferred);
    try_places();
    int in = 0, waiting = 0;
    for (int h = 0; h < g_nhooks; h++) in += g_hooks[h].state == HK_PC_HOOK_IN, waiting += g_hooks[h].state == HK_PC_HOOK_WAITING;
    hk_log("hiraku-pc: mods: %d hook%s: %d in place, %d waiting for their bytes, %d refused%s", g_nhooks, g_nhooks == 1 ? "" : "s", in, waiting,
           g_nhooks - in - waiting, unread ? " (lines that couldn't be read among them)" : "");
    if (g_lua) g_lua->on_load();
}

int hk_hooks_picture(void) {
    if (g_waiting) try_places();
    if (g_lua) g_lua->picture();
    return g_waiting || g_lua;
}
