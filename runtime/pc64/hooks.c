// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' [[hook]]s and game scripts in the 64-bit PC games (docs/MODS.md, "Hooks and game scripts
// on the 64-bit PC games"), as runtime/pc/hooks.c puts them in the 32-bit games: hiraku-pc's lists
// (HK_PC_FINDS, HK_PC_HOOKS, HK_PC_GAME_SCRIPTS: runtime/pc/hooklist.h writes them), a hooked
// instruction made a 5-byte jump (E9) to code of HIRAKU's in a block within 2 GB of the game's DLL
// (texts.c pc64_block_near): it saves the flags and every general register, runs the hooks' steps on
// them (run_place: a register or memory set, raised or lowered, a count, a call of the mod's game
// script), puts them back as the steps left them, then runs the instructions the jump covered, moved
// (runtime/pc/hookplace.h: whole instructions, rip-relative operands and relative jumps re-pointed, a
// call last made to return into the game's code), and jumps back after them; or goes elsewhere (a
// skip) or returns from the function (rax as the steps left it).
//
// The list's words are hooks.c's, with 64-bit meanings: AT, mem=, skip= are offsets in the game's DLL
// (as a disassembler shows it from 0); reg=N: 0-15 rax rcx rdx rbx rsp rbp rsi rdi r8-r15, 16 rflags;
// base=N: 0-15; value=N a 32-bit operand, sign-extended for a register; pop=0 only. Every hook has
// its `orig` (hiraku-pc refuses one without): a hook whose bytes aren't there is left out, said.
//
// A place with a script's call saves the whole x87/SSE/AVX state (XSAVE, or FXSAVE without it) and
// gives Lua the x87 and SSE as it wants them; a place with fixed steps only saves none (run_place
// touches no vector register). The game scripts run in hiraku-lua64.dll (runtime/pc/gamescript.c
// built for x64, HK_PC_LUA_DLL), loaded only when a mod has one.
#include "pc64.h"
#include "../pc/gamescript.h"
#include "../pc/hookplace.h"
#include "../pc/imagebase.h"
#include "../pc/link.h"

#include <cpuid.h>
#include <stdlib.h>
#include <string.h>

enum { OP_SET, OP_ADD, OP_SUB, OP_COUNT, OP_CALL, OP_NONE };
#define REG_MEMORY 0xffu
#define REG_SETTING 0xfeu   // a when's: a setting's value (the link's hook_when)
#define REG_RSP 4u
#define REG_FLAGS 16u
#define FLAGS_STATUS 0x8d5u   // CF PF AF ZF SF OF: what a hook may change of rflags

// the registers by the list's numbers: their word in the frame (HK_LUA_F_*; rsp: none, the frame's end)
static const uint8_t SLOT[17] = {HK_LUA_F_RAX, HK_LUA_F_RCX, HK_LUA_F_RDX, HK_LUA_F_RBX, 0xff,        HK_LUA_F_RBP,
                                 HK_LUA_F_RSI, HK_LUA_F_RDI, HK_LUA_F_R8,  HK_LUA_F_R9,  HK_LUA_F_R10, HK_LUA_F_R11,
                                 HK_LUA_F_R12, HK_LUA_F_R13, HK_LUA_F_R14, HK_LUA_F_R15, HK_LUA_F_FLAGS};

struct step {
    uint8_t op, reg, size;
    uint8_t when, when_reg, when_size;
    uint8_t base, when_base;
    uint8_t ret;
    volatile int32_t *follow;
    int32_t imm;
    uint8_t *mem, *when_mem;
    int64_t min, max;
    volatile uint32_t *runs_lo, *runs_hi;
    uintptr_t skip_to;   // this run's address (0: no)
    uint32_t mod_at;
    int script, ref;
};

struct hook {
    uint32_t at, mem_at, when_at;
    uint8_t *orig;
    int norig;
    struct step step;
    char mod[80], fn[64], counter[48];
    int script;
    uint32_t skip_at;
    int has_skip;
    int find_at, find_skip;
    int place, fits;
    unsigned state;
};

struct place {
    uintptr_t at;
    uint32_t mod_at;
    struct step *steps;
    int nsteps;
    struct hk_place where;
    unsigned state;
    int said;
    uint8_t *moved;                  // its covered instructions' moved copy (in the hooks' block)
    uint8_t offs[HK_HOOK_JMP];       // ... each one's place in it
    int bad_skip_said;
};

static struct hook *g_hooks;
static int g_nhooks;
static struct place *g_places;
static int g_nplaces;
static struct hk_image g_img;
static struct hk_code g_code;
static struct hk_pc_mods g_own;
static struct hk_pc_mods *g_mods;
static const struct hk_lua_api *g_lua;

// ---- the guarded copy: n bytes that may not be there (a vectored exception handler turns the fault
// into the answer 0); rcx dst, rdx src, r8 n. Only general registers
__asm__(".text\n.globl hk_guard_copy64\nhk_guard_copy64:\n"
        " pushq %rsi\n pushq %rdi\n movq %rcx, %rdi\n movq %rdx, %rsi\n movq %r8, %rcx\n cld\n"
        ".globl hk_guard_from64\nhk_guard_from64:\n rep movsb\n"
        ".globl hk_guard_to64\nhk_guard_to64:\n movl $1, %eax\n popq %rdi\n popq %rsi\n ret\n"
        ".globl hk_guard_fault64\nhk_guard_fault64:\n xorl %eax, %eax\n popq %rdi\n popq %rsi\n ret\n");
int hk_guard_copy64(void *dst, const void *src, unsigned n);
extern char hk_guard_from64[], hk_guard_to64[], hk_guard_fault64[];
static LONG CALLBACK guard_fault(EXCEPTION_POINTERS *e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    const uintptr_t ip = (uintptr_t)e->ContextRecord->Rip;
    if ((code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_GUARD_PAGE) && ip >= (uintptr_t)hk_guard_from64 && ip < (uintptr_t)hk_guard_to64) {
        e->ContextRecord->Rip = (DWORD64)(uintptr_t)hk_guard_fault64;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static void guard_on(void) {
    static int on;
    if (!on++) AddVectoredExceptionHandler(1, guard_fault);   // (first: before the loader's fault log, log.c)
}

// ---- run on the game's threads ----------------------------------------------------------------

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
__attribute__((target("general-regs-only"))) static inline uint64_t reg_value(const uint64_t *f, unsigned r) {
    return r == REG_RSP ? (uint64_t)(uintptr_t)&f[HK_LUA_F_SP] : f[SLOT[r]];   // (rsp: the game's)
}
__attribute__((target("general-regs-only"))) static inline int mem_read(const uint64_t *f, uint8_t base, const uint8_t *m, int size, uint32_t *v) {
    if (base == REG_MEMORY) {
        *v = read_mem(m, size);
        return 1;
    }
    *v = 0;
    return hk_guard_copy64(v, (const void *)(uintptr_t)(reg_value(f, base) + (uint64_t)(int64_t)(int32_t)(uint32_t)(uintptr_t)m), (unsigned)size);
}

// where a skip goes: an address among the place's covered instructions after the first is its moved
// copy's (the jump is there now); one inside an instruction: nowhere (0)
__attribute__((target("general-regs-only"))) static uintptr_t skip_place(const struct place *p, uintptr_t to) {
    if (to <= p->at || to >= p->at + p->where.covered) return to;
    for (int i = 1, o = p->where.ins[0].len; i < p->where.n; o += p->where.ins[i].len, i++)
        if (p->at + (uintptr_t)o == to) return (uintptr_t)(p->moved + p->offs[i]);
    return 0;
}

// The steps of a place on the frame its code pushed (HK_LUA_F_*). 0: on to the moved instructions;
// 1: the code goes on as f[ROOM0] says (rsp loaded from it, then a return through the word there)
__attribute__((target("general-regs-only"), used)) static uint64_t run_place(struct place *p, uint64_t *f) {
    for (int i = 0; i < p->nsteps; i++) {
        const struct step *s = &p->steps[i];
        if (s->when) {
            uint32_t w = 0;
            int64_t v;
            if (s->when_reg == REG_SETTING) v = *(const volatile int32_t *)s->when_mem;
            else if (s->when_reg == REG_MEMORY) {
                if (!mem_read(f, s->when_base, s->when_mem, s->when_size, &w)) continue;
                v = signed_of(w, s->when_size);
            } else v = (int64_t)reg_value(f, s->when_reg);
            if (v < s->min || v > s->max) continue;
        }
        uintptr_t skip = s->skip_to;
        uint64_t ret = s->ret;
        if (s->op == OP_COUNT) {
            if (__atomic_fetch_add(s->runs_lo, 1u, __ATOMIC_RELAXED) == 0xffffffffu) __atomic_fetch_add(s->runs_hi, 1u, __ATOMIC_RELAXED);
        } else if (s->op == OP_CALL) {
            uintptr_t target = 0, value = 0;
            uint32_t pop = 0;
            const int act = g_lua ? g_lua->hook(s->script, s->ref, (uintptr_t *)f, s->mod_at, &target, &value, &pop) : HK_LUA_GO_ON;
            if (act == HK_LUA_SKIP) {
                skip = skip_place(p, target ? target : p->at + p->where.ins[0].len), ret = 0;
                if (!skip) {   // (inside an instruction: nowhere to go; the game goes on as it would)
                    if (!p->bad_skip_said++) pc64_log("mods: a hook at +%x: its game script's hk.skip goes inside an instruction (%p): left out",
                                                      p->mod_at, (void *)target);
                    continue;
                }
            } else if (act == HK_LUA_RET) {
                f[HK_LUA_F_RAX] = value, ret = 1, skip = 0;
            }
        } else if (s->op != OP_NONE) {
            const int64_t operand = s->follow ? (int64_t)*s->follow : (int64_t)s->imm;
            if (s->reg == REG_MEMORY) {
                uint32_t now;
                if (!mem_read(f, s->base, s->mem, s->size, &now)) continue;
                const uint32_t v = s->op == OP_SET ? (uint32_t)operand : s->op == OP_ADD ? now + (uint32_t)operand : now - (uint32_t)operand;
                if (s->base == REG_MEMORY) write_mem(s->mem, s->size, v);
                else
                    hk_guard_copy64((void *)(uintptr_t)(reg_value(f, s->base) + (uint64_t)(int64_t)(int32_t)(uint32_t)(uintptr_t)s->mem), &v,
                                    (unsigned)s->size);
            } else {
                const uint64_t now = reg_value(f, s->reg);
                const uint64_t v = s->op == OP_SET ? (uint64_t)operand : s->op == OP_ADD ? now + (uint64_t)operand : now - (uint64_t)operand;
                if (s->reg == REG_FLAGS) f[HK_LUA_F_FLAGS] = (f[HK_LUA_F_FLAGS] & ~(uint64_t)FLAGS_STATUS) | (v & FLAGS_STATUS);
                else f[SLOT[s->reg]] = v;   // (rsp: refused when the list is read)
            }
        }
        if (skip) {   // rsp to ROOM1, a return through it: the game goes on at `skip`, rsp as it was
            f[HK_LUA_F_ROOM1] = skip;
            f[HK_LUA_F_ROOM0] = (uint64_t)(uintptr_t)&f[HK_LUA_F_ROOM1];
            return 1;
        }
        if (ret) {   // rsp at the return address (the function's first instruction, or its epilogue's ret): a return
            f[HK_LUA_F_ROOM0] = (uint64_t)(uintptr_t)&f[HK_LUA_F_SP];
            return 1;
        }
    }
    return 0;
}

// ---- putting them in place ----------------------------------------------------------------------

static uint8_t *g_room;   // the places' code: one block within 2 GB of the game's DLL
static size_t g_room_used;
#define ROOM (64u << 10)
static uint64_t g_xmask;   // XSAVE's features (XCR0), 0: FXSAVE
static uint32_t g_xsize;   // its area (a multiple of 64)

static void ext_state(void) {
    unsigned a, b, c, d;
    g_xmask = 0, g_xsize = 512;
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & (1u << 27))) return;   // OSXSAVE
    uint32_t lo, hi;
    __asm__ volatile(".byte 0x0f, 0x01, 0xd0" : "=a"(lo), "=d"(hi) : "c"(0));   // xgetbv
    if (!__get_cpuid_count(0xd, 0, &a, &b, &c, &d) || b < 576) return;
    g_xmask = (uint64_t)hi << 32 | lo;
    g_xsize = (b + 63) & ~63u;
}

static int present(const void *at, size_t n) { return pc64_readable(at, n); }
static int writable(const void *at, size_t n) {
    MEMORY_BASIC_INFORMATION mi;
    if (!present(at, n) || !VirtualQuery(at, &mi, sizeof mi)) return 0;
    return (mi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}
static uint8_t *in_program(uint32_t off, int n) { return (uint64_t)off + (uint64_t)n <= g_img.size ? (uint8_t *)(uintptr_t)(g_img.real + off) : NULL; }

static char *hex_of(const uint8_t *b, int n, char *out) {
    out[0] = 0;
    for (int i = 0; i < n && i < 24; i++) sprintf(out + 2 * i, "%02x", b[i]);
    return out;
}
static void set_state(int h, unsigned state, uint32_t detail) {
    g_hooks[h].state = state;
    if (h < (int)HK_PC_HOOKS) g_mods->hook_state[h] = (uint8_t)state, g_mods->hook_detail[h] = detail;
}
static uint32_t off_of(uint64_t a) { return a >= g_img.real && a - g_img.real < g_img.size ? (uint32_t)(a - g_img.real) : (uint32_t)a; }

static void refuse_place(struct place *pl, int why, uint64_t why_at) {
    pl->state = HK_PC_HOOK_REFUSED + (unsigned)why;
    char bytes[64];
    const int n = present((const void *)pl->at, 8) ? 8 : 0;
    hex_of((const uint8_t *)pl->at, n, bytes);
    for (int h = 0; h < g_nhooks; h++) {
        if (g_hooks[h].place != (int)(pl - g_places) || g_hooks[h].state >= HK_PC_HOOK_REFUSED) continue;
        set_state(h, HK_PC_HOOK_REFUSED + (unsigned)why, off_of(why_at));
        pc64_log("mods: %s: its hook at +%x is refused, left out: %s (at +%x; the bytes there: %s)", g_hooks[h].mod, pl->mod_at, hk_place_why(why),
                 off_of(why_at), n ? bytes : "none");
    }
}

// the jump at the place: one 8-byte write when its 5 bytes are in one aligned 8, the rest int3
static void write_jump(uint8_t *at, const uint8_t *to, int covered) {
    DWORD old;
    VirtualProtect(at, (SIZE_T)covered, PAGE_EXECUTE_READWRITE, &old);
    uint8_t jmp[5] = {0xe9};
    const int32_t d = (int32_t)((intptr_t)to - (intptr_t)(at + 5));   // (the block: within 2 GB of every byte of the DLL)
    memcpy(jmp + 1, &d, 4);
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

// The place's code (NULL: no room, or its instructions don't reach from the block):
//   lea rsp, [rsp-16]; pushfq; push rax rcx rdx rbx rbp rsi rdi r8..r15; cld; mov rbx, rsp
//   [a script's call: and rsp, -64; sub rsp, AREA; the XSAVE header zeroed; xsave64 [rsp] (or fxsave64);
//    fninit; ldmxcsr 0x1f80 | else: and rsp, -16]
//   sub rsp, 32; mov rcx, place; mov rdx, rbx; mov rax, run_place; call rax; add rsp, 32
//   [mov esi, eax; xrstor64 [rsp] (or fxrstor64); mov eax, esi]
//   mov rsp, rbx; test eax, eax; jnz OUT
//   pop r15..r8 rdi rsi rbp rbx rdx rcx rax; popfq; lea rsp, [rsp+16]; the covered instructions moved; jmp back
//   OUT: pop ...; popfq; mov rsp, [rsp]; ret        (a skip or a return: rsp from ROOM0, through the word there)
static uint8_t *build(struct place *pl, int *reach) {
    uint8_t buf[512];
    *reach = 0;
    if (!g_room) {
        g_room = pc64_block_near((uintptr_t)g_img.real, (uintptr_t)g_img.real + g_img.size, ROOM);
        if (!g_room) return NULL;
        DWORD old;
        VirtualProtect(g_room, ROOM, PAGE_EXECUTE_READ, &old);
    }
    const size_t start = (g_room_used + 15) & ~(size_t)15;
    if (start + sizeof buf > ROOM) return NULL;
    uint8_t *code = g_room + start;
    int full = 0;
    for (int i = 0; i < pl->nsteps; i++) full |= pl->steps[i].op == OP_CALL;
    size_t n = 0;
#define B(...)                                          \
    do {                                                \
        const uint8_t b_[] = {__VA_ARGS__};             \
        memcpy(buf + n, b_, sizeof b_), n += sizeof b_; \
    } while (0)
#define U32(v) (uint8_t)(v), (uint8_t)((v) >> 8), (uint8_t)((v) >> 16), (uint8_t)((v) >> 24)
#define U64(v) U32((uint64_t)(v)), U32((uint64_t)(v) >> 32)
    static const uint8_t pops[] = {0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58,
                                   0x5f, 0x5e, 0x5d, 0x5b, 0x5a, 0x59, 0x58, 0x9d};
    B(0x48, 0x8d, 0x64, 0x24, 0xf0, 0x9c, 0x50, 0x51, 0x52, 0x53, 0x55, 0x56, 0x57);
    B(0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57);
    B(0xfc, 0x48, 0x89, 0xe3);
    const uint32_t mlo = (uint32_t)g_xmask, mhi = (uint32_t)(g_xmask >> 32);
    if (full) {
        B(0x48, 0x83, 0xe4, 0xc0, 0x48, 0x81, 0xec, U32(g_xsize));
        if (g_xmask) {
            B(0x31, 0xc0);
            for (uint32_t k = 0; k < 8; k++) B(0x48, 0x89, 0x84, 0x24, U32(512 + 8 * k));
            B(0xb8, U32(mlo), 0xba, U32(mhi), 0x48, 0x0f, 0xae, 0x24, 0x24);
        } else {
            B(0x48, 0x0f, 0xae, 0x04, 0x24);
        }
        B(0xdb, 0xe3, 0x68, 0x80, 0x1f, 0x00, 0x00, 0x0f, 0xae, 0x14, 0x24, 0x48, 0x8d, 0x64, 0x24, 0x08);
    } else {
        B(0x48, 0x83, 0xe4, 0xf0);
    }
    B(0x48, 0x83, 0xec, 0x20, 0x48, 0xb9, U64((uintptr_t)pl), 0x48, 0x89, 0xda, 0x48, 0xb8, U64((uintptr_t)run_place), 0xff, 0xd0,
      0x48, 0x83, 0xc4, 0x20);
    if (full) {
        B(0x89, 0xc6);
        if (g_xmask) B(0xb8, U32(mlo), 0xba, U32(mhi), 0x48, 0x0f, 0xae, 0x2c, 0x24);
        else B(0x48, 0x0f, 0xae, 0x0c, 0x24);
        B(0x89, 0xf0);
    }
    B(0x48, 0x89, 0xdc, 0x85, 0xc0, 0x0f, 0x85);
    const size_t jnz = n;
    n += 4;
    memcpy(buf + n, pops, sizeof pops), n += sizeof pops;
    B(0x48, 0x8d, 0x64, 0x24, 0x10);
    int runs_on = 0;
    const size_t moved_at = n;
    const size_t moved = hk_place_move_at(&g_code, &pl->where, (uintptr_t)(code + n), buf + n, sizeof buf - n - 64, &runs_on, pl->offs);
    if (!moved) {
        *reach = 1;
        return NULL;
    }
    n += moved;
    if (runs_on) {
        const int64_t d = (int64_t)(pl->at + pl->where.covered) - (int64_t)(uintptr_t)(code + n + 5);
        if (d < INT32_MIN || d > INT32_MAX) {
            *reach = 1;
            return NULL;
        }
        B(0xe9, U32((uint32_t)(int32_t)d));
    }
    const uint32_t out = (uint32_t)(n - (jnz + 4));
    memcpy(buf + jnz, &out, 4);
    memcpy(buf + n, pops, sizeof pops), n += sizeof pops;
    B(0x48, 0x8b, 0x24, 0x24, 0xc3);
#undef B
#undef U32
#undef U64
    DWORD old;
    VirtualProtect(g_room, ROOM, PAGE_EXECUTE_READWRITE, &old);
    memcpy(code, buf, n);
    VirtualProtect(g_room, ROOM, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), code, n);
    g_room_used = start + n;
    pl->moved = code + moved_at;
    return code;
}

// Each place not in place nor refused: its hooks whose original bytes are there go in, checked
// against the program together; a place none of whose hooks' bytes are there is left out, said
static void try_places(void) {
    struct hk_place *pl = calloc((size_t)g_nplaces + 1, sizeof *pl);
    if (!pl) return;
    int any = 0;
    for (int k = 0; k < g_nplaces; k++) {
        struct place *p = &g_places[k];
        pl[k] = p->where;
        if (p->state == HK_PC_HOOK_IN) {
            pl[k].done = 1;
            continue;
        }
        pl[k].why = -1;
        if (p->state >= HK_PC_HOOK_REFUSED) continue;
        int fit = 0;
        for (int h = 0; h < g_nhooks; h++) {
            struct hook *hk = &g_hooks[h];
            if (hk->place != k || hk->state >= HK_PC_HOOK_REFUSED) continue;
            hk->fits = present((const void *)p->at, (size_t)hk->norig) && !memcmp((const void *)p->at, hk->orig, (size_t)hk->norig);
            fit += hk->fits;
            if (!hk->fits) {   // the DLL's code is all there once it's loaded: another program, left out
                char now[64], want[64];
                const int n = present((const void *)p->at, 8) ? 8 : 0;
                set_state(h, HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_PROGRAM, p->mod_at);
                pc64_log("mods: %s: its hook at +%x isn't the program this mod was made for: left out (its original bytes %s, there: %s)", hk->mod,
                         p->mod_at, hex_of(hk->orig, hk->norig, want), n ? hex_of((const uint8_t *)p->at, n, now) : "nothing to read");
            }
        }
        if (!fit) {
            p->state = HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_PROGRAM;
            continue;
        }
        if (!hk_place_take(&g_code, p->at, &pl[k])) {
            p->where = pl[k];
            refuse_place(p, pl[k].why, pl[k].why_at);
            pl[k].why = -1;
            continue;
        }
        uintptr_t pat;
        if (pc64_patch_overlaps(p->at, p->at + pl[k].covered, &pat)) pl[k].why = HK_PLACE_OVERLAP_PATCH, pl[k].why_at = pat;
        any = 1;
    }
    if (any) hk_place_check(&g_code, pl, g_nplaces);
    for (int k = 0; k < g_nplaces && any; k++) {
        struct place *p = &g_places[k];
        if (p->state == HK_PC_HOOK_IN || p->state >= HK_PC_HOOK_REFUSED || pl[k].why == -1) continue;
        p->where = pl[k];
        if (pl[k].why) {
            refuse_place(p, pl[k].why, pl[k].why_at);
            continue;
        }
        int n = 0;
        for (int h = 0; h < g_nhooks; h++) n += g_hooks[h].place == k && g_hooks[h].fits && g_hooks[h].state < HK_PC_HOOK_REFUSED;
        p->steps = calloc((size_t)n + 1, sizeof *p->steps);
        if (!p->steps) continue;
        for (int h = 0; h < g_nhooks; h++)
            if (g_hooks[h].place == k && g_hooks[h].fits && g_hooks[h].state < HK_PC_HOOK_REFUSED) {
                p->steps[p->nsteps++] = g_hooks[h].step;   // (a skip_to among the covered: made below, once build placed them)
            }
        int reach = 0;
        uint8_t *code = build(p, &reach);
        if (!code) {
            const int why = reach ? HK_PLACE_REACH : -1;
            p->state = HK_PC_HOOK_REFUSED + (reach ? (unsigned)HK_PLACE_REACH : HK_PC_HOOK_WHY_ROOM);
            for (int h = 0; h < g_nhooks; h++)
                if (g_hooks[h].place == k && g_hooks[h].state < HK_PC_HOOK_REFUSED) {
                    set_state(h, p->state, p->mod_at);
                    pc64_log("mods: %s: its hook at +%x is refused, left out: %s", g_hooks[h].mod, p->mod_at,
                             why >= 0 ? hk_place_why(why) : "no room for its code within 2 GB of the game's DLL (or too many hooks)");
                }
            continue;
        }
        // a fixed skip_to among the covered instructions: their moved copies (known now)
        for (int i = 0, h = 0; h < g_nhooks; h++)
            if (g_hooks[h].place == k && g_hooks[h].fits && g_hooks[h].state < HK_PC_HOOK_REFUSED) {
                if (g_hooks[h].step.skip_to) p->steps[i].skip_to = skip_place(p, g_hooks[h].step.skip_to);
                if (g_hooks[h].step.skip_to && !p->steps[i].skip_to)
                    pc64_log("mods: %s: its hook at +%x: its skip_to +%x is inside one of the instructions its jump covers: no skip", g_hooks[h].mod,
                             p->mod_at, g_hooks[h].skip_at);
                i++;
            }
        char was[64];
        hex_of((const uint8_t *)p->at, p->where.covered, was);
        write_jump((uint8_t *)p->at, code, p->where.covered);
        p->state = HK_PC_HOOK_IN;
        for (int h = 0; h < g_nhooks; h++) {
            if (g_hooks[h].place != k || g_hooks[h].state >= HK_PC_HOOK_REFUSED || !g_hooks[h].fits) continue;
            set_state(h, HK_PC_HOOK_IN, p->mod_at);
            pc64_log("mods: %s: hook at +%x (%p in this run) in place (%d instruction%s, %d bytes moved: %s)", g_hooks[h].mod, p->mod_at, (void *)p->at,
                     p->where.n, p->where.n == 1 ? "" : "s", p->where.covered, was);
        }
    }
    free(pl);
}

// ---- the lists --------------------------------------------------------------------------------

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

static int place_of(const char *v, int is_reg, uint8_t *reg, uint32_t *addr, uint8_t *size) {
    if (is_reg) {
        const unsigned long r = strtoul(v, NULL, 10);
        if (r > 16) return 0;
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

// a line (runtime/pc/hooks.c's words, 64-bit meanings above): 1 read
static int read_line(char *line, struct hook *h) {
    memset(h, 0, sizeof *h);
    h->step.reg = REG_MEMORY;
    h->step.size = 4;
    h->step.base = h->step.when_base = REG_MEMORY;
    h->step.min = INT64_MIN, h->step.max = INT64_MAX;
    h->script = -1;
    h->find_at = h->find_skip = -1;
    char *at = line + strspn(line, " \t"), *end;
    if (*at == '@') {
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
        if (!strncmp(w, "mod=", 4)) {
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
            h->step.follow = (volatile int32_t *)(uintptr_t)(*v == '1');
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
            if (r > 15) return 0;
            *(k[0] == 'b' ? &h->step.base : &h->step.when_base) = (uint8_t)r;
        } else if (!strcmp(k, "skip")) {
            h->has_skip = 1;
            if (*v == '@') h->find_skip = (int)strtol(v + 1, NULL, 10);
            else h->skip_at = (uint32_t)strtoul(v, NULL, 16);
        } else if (!strcmp(k, "ret")) {
            h->step.ret = *v == '1';
        } else if (!strcmp(k, "pop")) {
            if (strtoul(v, NULL, 10) != 0) return 0;   // (no callee-popped arguments on x64: mods.cpp refuses it)
        } else if (!strcmp(k, "fn")) {
            snprintf(h->fn, sizeof h->fn, "%s", v);
        } else if (!strcmp(k, "script")) {
            h->script = (int)strtol(v, NULL, 10);
        } else if (!strcmp(k, "counter")) {
            snprintf(h->counter, sizeof h->counter, "%s", v);
        }
        *e = save;
        w = e;
    }
    const int needs_place = h->step.op <= OP_SUB;
    if (!has_op || (needs_place && !has_place) || !h->norig) return 0;   // (64-bit: original required)
    if (needs_place && h->step.reg == REG_RSP) return 0;
    if (h->step.op == OP_CALL && (!h->fn[0] || h->script < 0)) return 0;
    if (h->step.op == OP_NONE && !h->has_skip && !h->step.ret) return 0;
    if (h->has_skip && h->step.ret) return 0;
    if (h->step.base != REG_MEMORY && h->step.reg != REG_MEMORY) return 0;
    if (h->step.when_base != REG_MEMORY && (!h->step.when || h->step.when_reg != REG_MEMORY)) return 0;
    if (!h->mod[0]) snprintf(h->mod, sizeof h->mod, "a mod");
    return 1;
}

// ---- [[find]]s (offsets in the game's DLL, as the mod writes addresses) ------------------------

static struct found { char folder[128], mod[80], name[64]; uint32_t addr; int ok; } *g_found;
static int g_nfound;

static void finds_start(void) {
    char *t = read_list(getenv("HK_PC_FINDS"));
    if (!t) return;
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
        const int r = n ? hk_find_run(&g_code, bytes, mask, n, from ? g_img.real + from : 0, to ? g_img.real + to : 0, atoi(f[4]),
                                      strtoll(f[3], NULL, 10), atoi(f[5]), &at, &count)
                        : HK_FIND_NONE;
        const int inside = r == HK_FIND_OK && at >= g_img.real && at - g_img.real < g_img.size;
        if (inside || (r == HK_FIND_OK && atoi(f[5]) == 2)) {   // (a "u32" read: the word itself)
            fd->ok = 1;
            fd->addr = inside ? (uint32_t)(at - g_img.real) : (uint32_t)at;
            g_mods->find_addr[k] = fd->addr;
            g_mods->find_state[k] = HK_PC_FIND_FOUND;
            pc64_log("mods: %s: [[find]] %s at +%x (%d place%s with its bytes)", fd->mod, fd->name, fd->addr, count, count == 1 ? "" : "s");
        } else {
            const int why = r == HK_FIND_OK ? HK_FIND_READ : r;
            g_mods->find_state[k] = (uint32_t)why;
            pc64_log("mods: %s: [[find]] %s %s: the tables naming it are left out", fd->mod, fd->name,
                     why == HK_FIND_NONE ? (count ? "found fewer times than its nth" : "not found in the game's DLL")
                     : why == HK_FIND_MANY ? "found in more than one place (its nth says which)"
                                           : "found, but its read isn't there (or leads out of the game's DLL)");
        }
    }
    free(t);
}
static int find_address(int k, uint32_t *addr) {
    if (k < 0 || k >= g_nfound || !g_found[k].ok) return 0;
    *addr = g_found[k].addr;
    return 1;
}
static int find_named(const char *mod, const char *name, uint32_t *addr) {
    for (int k = 0; k < g_nfound; k++)
        if (g_found[k].ok && !strcmp(g_found[k].name, name) && !strcmp(g_found[k].folder, mod)) {
            *addr = g_found[k].addr;
            return 1;
        }
    return 0;
}

// ---- the game scripts' DLL ----------------------------------------------------------------------

static uint64_t counter_of(int script, const char *name) {
    uint64_t n = 0;
    for (int h = 0; h < g_nhooks && h < (int)HK_PC_HOOKS; h++)
        if (g_hooks[h].script == script && g_hooks[h].step.op == OP_COUNT && !strcmp(g_hooks[h].counter, name))
            n += (uint64_t)g_mods->hook_runs_hi[h] << 32 | g_mods->hook_runs_lo[h];
    return n;
}
static int guard_copy(void *dst, const void *src, unsigned n) { return n ? hk_guard_copy64(dst, src, n) : 1; }

static struct hk_lua_host g_host;
static void start_scripts(void) {
    const char *list = getenv("HK_PC_GAME_SCRIPTS"), *dll = getenv("HK_PC_LUA_DLL");
    if (!list || !*list) return;
    HMODULE m = dll && *dll ? LoadLibraryA(dll) : NULL;
    const DWORD err = m ? 0 : GetLastError();
    const hk_lua_open_t open = m ? (hk_lua_open_t)(void *)GetProcAddress(m, "hk_lua_open") : NULL;
    g_host.version = HK_LUA_VERSION;
    g_host.log = pc64_log;
    g_host.guard_copy = guard_copy;
    g_host.base = (uintptr_t)g_img.real, g_host.size = g_img.size, g_host.preferred = (uintptr_t)g_img.preferred;
    g_host.mods = g_mods;
    g_host.counter = counter_of;
    g_host.found = find_named;
    g_lua = open ? open(&g_host) : NULL;
    if (!g_lua || g_lua->version != HK_LUA_VERSION) {
        g_lua = NULL;
        pc64_log("mods: the game scripts' DLL (%s) couldn't be loaded (error %lu): no game script runs", dll && *dll ? dll : "none named", err);
        return;
    }
    const int n = g_lua->load(list);
    pc64_log("mods: %d game script%s running", n, n == 1 ? "" : "s");
}

// ---- the start, each frame, the end ------------------------------------------------------------

void pc64_hooks_install(HMODULE game) {
    const char *hooks = getenv("HK_PC_HOOKS"), *scripts = getenv("HK_PC_GAME_SCRIPTS"), *finds = getenv("HK_PC_FINDS");
    if (!(hooks && *hooks) && !(scripts && *scripts) && !(finds && *finds)) return;   // (no mod: nothing added)
    struct hk_pc_link *l = pc64_link();
    g_mods = l ? (struct hk_pc_mods *)((char *)l + HK_PC_MODS) : &g_own;
    if (!hk_image_open(&g_img, game, (uintptr_t)game) || !hk_code_open(&g_code, game, (uintptr_t)game) || g_code.bits != 64) {
        pc64_log("mods: the game's DLL can't be read as a 64-bit program: no hooks, no game scripts");
        return;
    }
    guard_on();
    ext_state();
    finds_start();
    if (scripts && *scripts) start_scripts();
    char *t = read_list(hooks);
    if (!t) {
        if (g_lua) g_lua->on_load();
        return;
    }
    int lines = 0;
    for (char *p = t; *p; p += strcspn(p, "\n"), p += *p == '\n') lines += strcspn(p, "\r\n") && *p != '#';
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
        if (!read_line(p, h)) {
            h->place = -1;
            set_state(k, HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_LINE, 0);
            pc64_log("mods: %s: a hook's line couldn't be read (or has no original bytes): left out", h->mod[0] ? h->mod : "a mod");
            unread++;
            continue;
        }
        struct step *s = &h->step;
        if (h->find_at >= 0 || h->find_skip >= 0) {
            uint32_t a = 0, b = 0;
            if ((h->find_at >= 0 && !find_address(h->find_at, &a)) || (h->find_skip >= 0 && !find_address(h->find_skip, &b))) {
                h->place = -1;
                set_state(k, HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_FIND, 0);
                pc64_log("mods: %s: a hook of its is refused, left out: the [[find]] it names wasn't found (once)", h->mod);
                continue;
            }
            if (h->find_at >= 0) h->at = a;
            if (h->find_skip >= 0) h->skip_at = b;
        }
        if (k < (int)HK_PC_HOOKS) {
            if (s->when_reg == REG_SETTING) s->when_mem = (uint8_t *)(uintptr_t)&g_mods->hook_when[k];
            if (s->follow) s->follow = &g_mods->hook_value[k];
            if (s->follow && g_mods == &g_own) g_own.hook_value[k] = s->imm;
            s->runs_lo = &g_mods->hook_runs_lo[k], s->runs_hi = &g_mods->hook_runs_hi[k];
        } else {   // (past the link's arrays: hiraku-pc refuses more than HK_PC_HOOKS)
            h->place = -1;
            pc64_log("mods: %s: more than %u hooks: left out", h->mod, HK_PC_HOOKS);
            continue;
        }
        // the original bytes as the loader made them (a relocated field among them)
        if (g_img.real != g_img.preferred) hk_image_fix_patch(&g_img, h->at, (size_t)h->norig, h->orig, NULL);
        s->mod_at = h->at;
        if (s->op == OP_CALL) {
            s->script = h->script;
            s->ref = g_lua ? g_lua->function_ref(h->script, h->fn) : 0;
            if (!s->ref) {
                h->place = -1;
                set_state(k, HK_PC_HOOK_REFUSED + (g_lua ? HK_PC_HOOK_WHY_FUNCTION : HK_PC_HOOK_WHY_LUA), h->at);
                pc64_log("mods: %s: its hook at +%x is refused, left out: %s %s", h->mod, h->at,
                         g_lua ? "its game script has no function (or didn't load):" : "the game scripts' DLL isn't loaded:", h->fn);
                continue;
            }
        }
        if (h->has_skip) {   // in the game's DLL's code
            const uint64_t to = g_img.real + h->skip_at;
            int code = 0;
            for (int x = 0; x < g_code.ntext; x++) code |= h->skip_at >= g_code.text[x].lo && h->skip_at < g_code.text[x].hi;
            if (!code) {
                h->place = -1;
                set_state(k, HK_PC_HOOK_REFUSED + HK_PLACE_NOT_CODE, h->skip_at);
                pc64_log("mods: %s: its hook at +%x is refused, left out: its skip_to +%x isn't in the game's DLL's code", h->mod, h->at, h->skip_at);
                continue;
            }
            s->skip_to = (uintptr_t)to;
        }
        if (s->base != REG_MEMORY) s->mem = (uint8_t *)(uintptr_t)h->mem_at;
        if (s->when_base != REG_MEMORY) s->when_mem = (uint8_t *)(uintptr_t)h->when_at;
        const char *bad = NULL;
        uint32_t bad_at = 0;
        if (s->reg == REG_MEMORY && s->op <= OP_SUB && s->base == REG_MEMORY) {
            s->mem = in_program(h->mem_at, s->size);
            bad_at = h->mem_at;
            if (!s->mem) bad = "isn't in the game's DLL (a hook's memory is the DLL's own: its data)";
            else if (!writable(s->mem, s->size)) bad = "is read-only (code or constants: a [[patch]] changes those)";
        }
        if (!bad && s->when && s->when_reg == REG_MEMORY && s->when_base == REG_MEMORY) {
            s->when_mem = in_program(h->when_at, s->when_size);
            bad_at = h->when_at;
            if (!s->when_mem || !present(s->when_mem, s->when_size)) bad = "(its when's) isn't in the game's DLL";
        }
        if (bad) {
            h->place = -1;
            set_state(k, HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_MEMORY, bad_at);
            pc64_log("mods: %s: its hook at +%x is refused, left out: its memory at +%x %s", h->mod, h->at, bad_at, bad);
            continue;
        }
        if (h->at >= g_img.size) {
            h->place = -1;
            set_state(k, HK_PC_HOOK_REFUSED + HK_PLACE_NOT_CODE, h->at);
            pc64_log("mods: %s: its hook at +%x is refused, left out: past the game's DLL's end (+%x)", h->mod, h->at, g_img.size);
            continue;
        }
        const uintptr_t real = (uintptr_t)(g_img.real + h->at);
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
        pc64_log("mods: the game's DLL at %llx, not its own base %llx: the hooks' offsets are from where it is", (unsigned long long)g_img.real,
                 (unsigned long long)g_img.preferred);
    try_places();
    int in = 0;
    for (int h = 0; h < g_nhooks; h++) in += g_hooks[h].state == HK_PC_HOOK_IN;
    pc64_log("mods: %d hook%s: %d in place, %d left out%s", g_nhooks, g_nhooks == 1 ? "" : "s", in, g_nhooks - in,
             unread ? " (lines that couldn't be read among them)" : "");
    if (g_lua) g_lua->on_load();
}

void pc64_hooks_frame(void) {
    if (g_lua) g_lua->picture();
}

void pc64_hooks_exit(void) {
    if (g_lua && g_lua->flush) g_lua->flush();
}
