// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' game scripts in a PC game's own process (gamescript.h; docs/MODS.md, "Game scripts"):
// hiraku-lua32.dll, Lua 5.4 in the sandbox the host's scripts have (runtime/host/modscript.cpp:
// the base library less dofile, loadfile and require, load of text only, collectgarbage "count",
// string less dump, table, math from a fixed seed, utf8), with `hk` for the game: its registers in
// a hook's call, its memory (guarded: a bad address is nil or false, never a crash), calls of its
// functions, the shared store with hiraku-pc's script, the mod's settings.
//
// A script's Lua state is entered by one thread at a time (a critical section: a hook its function
// reaches again through hk.call enters again, 8 deep at most, then that call is left out and said);
// each entry has an instruction budget (a hook's call 100,000, on_picture and on_load a million, the
// file's first run ten million) and the state 32 MB. Over either, or an error, and the script is
// stopped: its calls do nothing from then on (the mod's fixed hooks and patches stay), said in
// pc.log and to hiraku-pc (the link's message ring), which says it in its log.
//
// The same file is the 64-bit loader's game scripts' DLL, hiraku-lua64.dll (2026-12-07,
// runtime/pc64/hooks.c): its registers 64 bits wide (rax..r15, rflags and their parts), its addresses
// as wide, hk.call by the Windows x64 convention; what differs is under _WIN64. Both have the mods'
// kept store (capability "store": runtime/pc/modstore.h), a file a mod in the save folder, written
// by a thread of this DLL's at most every 2 seconds when it changed, and as the process ends.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gamescript.h"
#include "hookplace.h"
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
#include "modstore.h"

enum { BUDGET_HOOK = 100000, BUDGET_CALLBACK = 1000000, BUDGET_LOAD = 10000000, STEP = 1000, DEPTH = 8 };
#define MEMORY ((size_t)32 << 20)
#define STORE_EVERY_MS 2000u   // a changed store written at most this often (and as the process ends)

struct script {
    int index;
    char folder[128], mod[96], file[MAX_PATH];
    lua_State *L;
    int alive, memory, call;   // running; its requires lists game-memory, game-call
    size_t used;
    int over_memory, over_budget;
    int64_t left, budget;
    int regs_ref;
    CRITICAL_SECTION lock;
    int depth, deep_said;
    uintptr_t *frame;   // the hook's registers during its call
    const char *in;    // what runs (for a stop's words)
    // the kept store (requires "store"): its entries under store_lock (never the script's lock: the
    // writing thread takes only this one), its file ("": kept for this run only)
    int store_on;
    struct hk_store store;
    CRITICAL_SECTION store_lock;
    char store_file[MAX_PATH];
    DWORD store_written;   // GetTickCount of its last write
    int store_failed;      // a write failed (said once)
};

static struct script g_s[HK_PC_SCRIPTS];
static int g_n;
static const struct hk_lua_host *H;
static struct hk_lua_api g_api;
static LARGE_INTEGER g_t0, g_freq;
static CRITICAL_SECTION g_ring;
static char g_skip_token, g_ret_token;   // (their addresses: what hk.skip and hk.ret give back first)

// ---- the log and hiraku-pc's ring ---------------------------------------------------------------

static void say(struct script *s, const char *fmt, ...) {
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
#ifdef _WIN64
    H->log("mods: %s: %s", s->mod, text);   // (the 64-bit loader's log says whose it is)
#else
    H->log("hiraku-pc: mods: %s: %s", s->mod, text);
#endif
    EnterCriticalSection(&g_ring);
    struct hk_pc_mods *m = H->mods;
    const uint32_t k = m->msg_seq;
    snprintf(m->msg[k % HK_PC_MSGS], sizeof m->msg[0], "%s: %s", s->mod, text);
    __atomic_store_n(&m->msg_seq, k + 1, __ATOMIC_RELEASE);
    LeaveCriticalSection(&g_ring);
}

static void stop(struct script *s, const char *why) {
    if (!s->alive) return;
    s->alive = 0;
    H->mods->script_state[s->index] = HK_PC_SCRIPT_STOPPED;
    say(s, "its game script is stopped, the game goes on: %s (in %s)", why, s->in ? s->in : "?");
}

// ---- Lua's memory and budget ------------------------------------------------------------------

static void *alloc(void *ud, void *ptr, size_t osize, size_t nsize) {
    struct script *s = ud;
    const size_t old = ptr ? osize : 0;
    if (!nsize) {
        free(ptr);
        s->used -= old;
        return NULL;
    }
    if (nsize > old && s->used - old + nsize > MEMORY) {
        s->over_memory = 1;
        return NULL;
    }
    void *p = realloc(ptr, nsize);
    if (p) s->used = s->used - old + nsize;
    return p;
}

static struct script *of(lua_State *L) {
    void *ud;
    lua_getallocf(L, &ud);
    return ud;
}

static void count_hook(lua_State *L, lua_Debug *ar) {
    (void)ar;
    struct script *s = of(L);
    s->left -= STEP;
    if (s->left < 0) {
        s->over_budget = 1;
        lua_sethook(L, count_hook, LUA_MASKCOUNT, 1);
        luaL_error(L, "over its budget of %d instructions", (int)s->budget);
    }
}

// The function on the stack with nargs above it, nres results, in a protected call with `budget`
// (an outer call's budget and place kept for it). 0: it failed, the script stopped
static int pcall_budget(struct script *s, int nargs, int nres, const char *what, int64_t budget) {
    lua_State *L = s->L;
    const int64_t left = s->left, outer = s->budget;
    const char *in = s->in;
    s->in = what, s->budget = s->left = budget;
    s->over_budget = s->over_memory = 0;
    lua_sethook(L, count_hook, LUA_MASKCOUNT, STEP);
    const int status = lua_pcall(L, nargs, nres, 0);
    char why[300];
    if (status != LUA_OK || s->over_budget || s->over_memory) {
        if (s->over_budget) snprintf(why, sizeof why, "over its budget of %lld instructions", (long long)budget);
        else if (s->over_memory) snprintf(why, sizeof why, "over its memory, %u MB", (unsigned)(MEMORY >> 20));
        else snprintf(why, sizeof why, "%s", lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "an error");
        if (status != LUA_OK) lua_pop(L, 1);
        stop(s, why);
        s->in = in, s->budget = outer, s->left = left;
        return 0;
    }
    s->in = in, s->budget = outer, s->left = left;
    lua_sethook(L, count_hook, LUA_MASKCOUNT, STEP);
    return 1;
}

// ---- the sandbox (as the host's scripts') -------------------------------------------------------

static int l_print(lua_State *L) {
    char line[400];
    size_t at = 0;
    line[0] = 0;
    for (int i = 1, n = lua_gettop(L); i <= n; i++) {
        size_t len;
        const char *t = luaL_tolstring(L, i, &len);
        at += (size_t)snprintf(line + at, at < sizeof line ? sizeof line - at : 0, "%s%s", i > 1 ? "\t" : "", t);
        lua_pop(L, 1);
        if (at >= sizeof line) break;
    }
    say(of(L), "%s", line);
    return 0;
}
static int l_collectgarbage(lua_State *L) {
    if (strcmp(luaL_optstring(L, 1, ""), "count") != 0) return luaL_error(L, "collectgarbage: only \"count\" in a mod's script");
    lua_pushnumber(L, (lua_Number)lua_gc(L, LUA_GCCOUNT, 0) + (lua_Number)lua_gc(L, LUA_GCCOUNTB, 0) / 1024);
    return 1;
}
static int l_load(lua_State *L) {
    const int n = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushvalue(L, 1);
    if (n >= 2) lua_pushvalue(L, 2);
    else lua_pushnil(L);
    lua_pushliteral(L, "t");
    int args = 3;
    if (n >= 4) lua_pushvalue(L, 4), args++;
    lua_call(L, args, LUA_MULTRET);
    return lua_gettop(L) - n;
}
static int l_randomseed(lua_State *L) {
    luaL_checkinteger(L, 1);
    const int n = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, n, LUA_MULTRET);
    return lua_gettop(L);
}

// ---- hk: memory ---------------------------------------------------------------------------------

static void need(lua_State *L, int have, const char *fn, const char *cap) {
    if (!have) luaL_error(L, "hk.%s: the mod's requires doesn't list \"%s\"", fn, cap);
}
// an address: this run's (32 bits on the 32-bit games, 64 on the 64-bit: Lua's integers are 64-bit,
// so a pointer keeps every bit)
#ifdef _WIN64
static uintptr_t addr_arg(lua_State *L, int i) { return (uintptr_t)luaL_checkinteger(L, i); }
#else
static uintptr_t addr_arg(lua_State *L, int i) { return (uintptr_t)(uint32_t)luaL_checkinteger(L, i); }
#endif

static int read_n(lua_State *L, int size, const char *fn) {
    need(L, of(L)->memory, fn, "game-memory");
    uint64_t v = 0;
    if (!H->guard_copy(&v, (const void *)addr_arg(L, 1), (unsigned)size)) {
        lua_pushnil(L);
        return 1;
    }
    const int sign = lua_toboolean(L, 2);
    lua_pushinteger(L, size == 8 ? (lua_Integer)v   // (the same 64 bits: above 2^63 it reads negative)
                       : sign ? (size == 1 ? (lua_Integer)(int8_t)v : size == 2 ? (lua_Integer)(int16_t)v : (lua_Integer)(int32_t)v)
                              : (lua_Integer)v);
    return 1;
}
static int l_read8(lua_State *L) { return read_n(L, 1, "read8"); }
static int l_read16(lua_State *L) { return read_n(L, 2, "read16"); }
static int l_read32(lua_State *L) { return read_n(L, 4, "read32"); }
static int l_read64(lua_State *L) { return read_n(L, 8, "read64"); }
// hk.read_string(a [, max]): the bytes at a up to their first zero (max: 256 by default, 65536 at
// most), as a Lua string; nil where the first can't be read (a string cut by memory that isn't there
// ends there)
static int l_read_string(lua_State *L) {
    need(L, of(L)->memory, "read_string", "game-memory");
    const uintptr_t a = addr_arg(L, 1);
    const lua_Integer max = luaL_optinteger(L, 2, 256);
    if (max < 1 || max > 65536) return luaL_error(L, "hk.read_string: max is 1 to 65536 bytes");
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    lua_Integer n = 0;
    for (; n < max; n++) {
        char c;
        if (!H->guard_copy(&c, (const void *)(a + (uintptr_t)n), 1)) {
            if (!n) {
                lua_pushnil(L);
                return 1;
            }
            break;
        }
        if (!c) break;
        luaL_addchar(&b, c);
    }
    luaL_pushresult(&b);
    return 1;
}
static int l_readf(lua_State *L) {
    need(L, of(L)->memory, "readf", "game-memory");
    float f;
    if (!H->guard_copy(&f, (const void *)addr_arg(L, 1), 4)) lua_pushnil(L);
    else lua_pushnumber(L, f);
    return 1;
}
static int l_readd(lua_State *L) {
    need(L, of(L)->memory, "readd", "game-memory");
    double d;
    if (!H->guard_copy(&d, (const void *)addr_arg(L, 1), 8)) lua_pushnil(L);
    else lua_pushnumber(L, d);
    return 1;
}
static int l_read_bytes(lua_State *L) {
    need(L, of(L)->memory, "read_bytes", "game-memory");
    const lua_Integer n = luaL_checkinteger(L, 2);
    if (n < 0 || n > (1 << 20)) return luaL_error(L, "hk.read_bytes: 0 to 1 MB");
    luaL_Buffer b;
    char *p = luaL_buffinitsize(L, &b, (size_t)n);
    if (n && !H->guard_copy(p, (const void *)addr_arg(L, 1), (unsigned)n)) {
        lua_pushnil(L);
        return 1;
    }
    luaL_pushresultsize(&b, (size_t)n);
    return 1;
}
static int write_n(lua_State *L, int size, const char *fn) {
    need(L, of(L)->memory, fn, "game-memory");
    const uint64_t v = (uint64_t)luaL_checkinteger(L, 2);   // (its low `size` bytes: little-endian)
    lua_pushboolean(L, H->guard_copy((void *)addr_arg(L, 1), &v, (unsigned)size));
    return 1;
}
static int l_write8(lua_State *L) { return write_n(L, 1, "write8"); }
static int l_write16(lua_State *L) { return write_n(L, 2, "write16"); }
static int l_write32(lua_State *L) { return write_n(L, 4, "write32"); }
static int l_write64(lua_State *L) { return write_n(L, 8, "write64"); }
static int l_writef(lua_State *L) {
    need(L, of(L)->memory, "writef", "game-memory");
    const float f = (float)luaL_checknumber(L, 2);
    lua_pushboolean(L, H->guard_copy((void *)addr_arg(L, 1), &f, 4));
    return 1;
}
static int l_writed(lua_State *L) {
    need(L, of(L)->memory, "writed", "game-memory");
    const double d = luaL_checknumber(L, 2);
    lua_pushboolean(L, H->guard_copy((void *)addr_arg(L, 1), &d, 8));
    return 1;
}
static int l_write_bytes(lua_State *L) {
    need(L, of(L)->memory, "write_bytes", "game-memory");
    size_t n;
    const char *p = luaL_checklstring(L, 2, &n);
    lua_pushboolean(L, !n || H->guard_copy((void *)addr_arg(L, 1), p, (unsigned)n));
    return 1;
}
// code (read-only pages of the program's image): made writable for the write, as patches are
static int l_write_code(lua_State *L) {
    need(L, of(L)->memory, "write_code", "game-memory");
    const uintptr_t a = addr_arg(L, 1);
    size_t n;
    const char *p = luaL_checklstring(L, 2, &n);
    if (a < H->base || a + n > H->base + H->size || n > (1 << 16)) return luaL_error(L, "hk.write_code: only the program's own image");
    DWORD old;
    if (!VirtualProtect((void *)a, n, PAGE_EXECUTE_READWRITE, &old)) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const int ok = H->guard_copy((void *)a, p, (unsigned)n);
    VirtualProtect((void *)a, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void *)a, n);
    lua_pushboolean(L, ok);
    return 1;
}

// ---- hk: the program, calls -------------------------------------------------------------------

#ifdef _WIN64
// the 64-bit games: an address as the mod writes it is an offset in the game's DLL (below its size),
// or one at the DLL's preferred base; this run's address back, and the other way an offset
static uint64_t moved(uint64_t a) {
    if (a < H->size) return a + H->base;
    return a >= H->preferred && a - H->preferred < H->size ? a - H->preferred + H->base : a;
}
static uint64_t unmoved(uint64_t a) { return a >= H->base && a - H->base < H->size ? a - H->base : a; }
static uint64_t mod_addr(lua_State *L, int i) { return (uint64_t)luaL_checkinteger(L, i); }
#else
static uint64_t moved(uint64_t a) { return a >= H->preferred && a - H->preferred < H->size ? a - H->preferred + H->base : a; }
static uint64_t unmoved(uint64_t a) { return a >= H->base && a - H->base < H->size ? a - H->base + H->preferred : a; }
static uint64_t mod_addr(lua_State *L, int i) { return (uint32_t)luaL_checkinteger(L, i); }
#endif
static int l_program(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)H->base);
    lua_pushinteger(L, (lua_Integer)H->size);
    lua_pushinteger(L, (lua_Integer)H->preferred);
    return 3;
}
static int l_moved(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)moved(mod_addr(L, 1)));
    return 1;
}
static int l_unmoved(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)unmoved(mod_addr(L, 1)));
    return 1;
}
// hk.module(name): a module of the game's process by its file's name ("game.dll"): where it is in this
// run and its size (its image's, as Windows laid it out); nil when it isn't loaded
static int l_module(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    const uint8_t *m = (const uint8_t *)GetModuleHandleA(name);
    if (!m) {
        lua_pushnil(L);
        return 1;
    }
    const uint8_t *pe = m + *(const uint32_t *)(m + 0x3c);
    lua_pushinteger(L, (lua_Integer)(uintptr_t)m);
    lua_pushinteger(L, (lua_Integer) * (const uint32_t *)(pe + 24 + 56));   // SizeOfImage (the same place in PE32 and PE32+)
    return 2;
}

#ifdef _WIN64
// The Windows x64 convention: the first four in rcx, rdx, r8, r9, the rest on the stack, 32 bytes of
// room for the four under them, the caller taking them off. Called with 16 whatever the function
// takes (it reads those it has; the caller's room for the rest is the caller's), by C itself: the
// call has the unwinding data every 64-bit function needs (an exception the game's function throws
// and catches itself is the game's own)
typedef uint64_t (*call16_t)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                             uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
static int l_call(lua_State *L) {
    struct script *s = of(L);
    need(L, s->call, "call", "game-call");
    const uintptr_t fn = (uintptr_t)luaL_checkinteger(L, 1);
    int first = 2;
    if (lua_type(L, 2) == LUA_TSTRING) {   // (a 32-bit mod's convention: all one on x64)
        const char *c = lua_tostring(L, 2);
        if (strcmp(c, "cdecl") && strcmp(c, "stdcall") && strcmp(c, "thiscall") && strcmp(c, "fastcall") && strcmp(c, "win64"))
            return luaL_error(L, "hk.call: the 64-bit games have one calling convention (\"win64\"; cdecl, stdcall, thiscall and fastcall are it too)");
        first = 3;
    }
    const int n = lua_gettop(L) - first + 1;
    if (n > 16) return luaL_error(L, "hk.call: 16 arguments at most");
    if (!fn) return luaL_error(L, "hk.call: no function at address 0");
    uint64_t a[16] = {0};
    for (int i = 0; i < n; i++) {
        const int k = first + i;
        a[i] = lua_isboolean(L, k) ? (uint64_t)lua_toboolean(L, k) : lua_isnil(L, k) ? 0 : (uint64_t)luaL_checkinteger(L, k);
    }
    uintptr_t *frame = s->frame;
    const uint64_t r = ((call16_t)fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13], a[14], a[15]);
    s->frame = frame;
    if (!s->alive) return luaL_error(L, "stopped (by a call inside hk.call)");
    lua_pushinteger(L, (lua_Integer)r);
    return 1;
}
#else
// fn(args) by a calling convention (0 cdecl, 1 stdcall, 2 thiscall: the first in ecx, 3 fastcall: the
// first two in ecx and edx); eax and edx back. esp is put back from esi whoever pops the arguments
uint64_t __cdecl hk_call_thunk(uint32_t fn, int conv, const uint32_t *args, int n);
__asm__(".intel_syntax noprefix\n.text\n.globl _hk_call_thunk\n_hk_call_thunk:\n"
        " push ebp\n mov ebp, esp\n push esi\n push edi\n push ebx\n mov esi, esp\n"
        " mov ecx, [ebp+20]\n mov edx, [ebp+16]\n mov eax, [ebp+12]\n xor ebx, ebx\n"
        " cmp eax, 2\n jne 1f\n mov ebx, 1\n1:\n cmp eax, 3\n jne 2f\n mov ebx, 2\n2:\n"
        " cmp ebx, ecx\n jle 3f\n mov ebx, ecx\n3:\n mov edi, ecx\n"
        "4:\n cmp edi, ebx\n jle 5f\n dec edi\n push dword ptr [edx+edi*4]\n jmp 4b\n"
        "5:\n mov eax, [ebp+8]\n cmp ebx, 1\n jl 7f\n mov ecx, [edx]\n cmp ebx, 2\n jl 7f\n mov edx, [edx+4]\n"
        "7:\n call eax\n mov esp, esi\n pop ebx\n pop edi\n pop esi\n pop ebp\n ret\n"
        ".att_syntax prefix\n");

static int l_call(lua_State *L) {
    struct script *s = of(L);
    need(L, s->call, "call", "game-call");
    const uint32_t fn = (uint32_t)luaL_checkinteger(L, 1);
    const char *c = luaL_checkstring(L, 2);
    const int conv = !strcmp(c, "cdecl") ? 0 : !strcmp(c, "stdcall") ? 1 : !strcmp(c, "thiscall") ? 2 : !strcmp(c, "fastcall") ? 3 : -1;
    if (conv < 0) return luaL_error(L, "hk.call: a calling convention: \"cdecl\", \"stdcall\", \"thiscall\" or \"fastcall\"");
    const int n = lua_gettop(L) - 2;
    if (n > 16) return luaL_error(L, "hk.call: 16 arguments at most");
    uint32_t args[16];
    for (int i = 0; i < n; i++) {
        const int k = i + 3;
        args[i] = lua_isboolean(L, k) ? (uint32_t)lua_toboolean(L, k) : lua_isnil(L, k) ? 0 : (uint32_t)luaL_checkinteger(L, k);
    }
    uintptr_t *frame = s->frame;
    const uint64_t r = hk_call_thunk(fn, conv, args, n);
    s->frame = frame;
    if (!s->alive) return luaL_error(L, "stopped (by a call inside hk.call)");
    lua_pushinteger(L, (lua_Integer)(uint32_t)r);
    lua_pushinteger(L, (lua_Integer)(uint32_t)(r >> 32));
    return 2;
}
#endif

// ---- hk: settings, the shared store, the rest ------------------------------------------------

static int l_setting(lua_State *L) {
    struct script *s = of(L);
    char key[64];
    snprintf(key, sizeof key, "%d/%s", s->index, luaL_checkstring(L, 1));
    const struct hk_pc_mods *m = H->mods;
    const uint32_t n = m->setting_n < HK_PC_SETTINGS ? m->setting_n : HK_PC_SETTINGS;
    for (uint32_t i = 0; i < n; i++)
        if (!strncmp(m->setting[i].name, key, sizeof m->setting[i].name)) {
            lua_pushinteger(L, (lua_Integer)__atomic_load_n(&m->setting[i].value, __ATOMIC_RELAXED));
            return 1;
        }
    lua_pushnil(L);
    return 1;
}

// the slot named "<mod folder>/<name>", taken when `make` and there's none
static struct hk_pc_slot *slot(struct script *s, const char *name, int make) {
    char key[sizeof ((struct hk_pc_slot *)0)->name];
    snprintf(key, sizeof key, "%s/%s", s->folder, name);
    struct hk_pc_mods *m = H->mods;
    for (unsigned i = 0; i < HK_PC_SHARED; i++)
        if (__atomic_load_n(&m->shared[i].state, __ATOMIC_ACQUIRE) == 2 && !strcmp(m->shared[i].name, key)) return &m->shared[i];
    if (!make) return NULL;
    for (unsigned i = 0; i < HK_PC_SHARED; i++) {
        uint32_t free_ = 0;
        if (__atomic_compare_exchange_n(&m->shared[i].state, &free_, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            snprintf(m->shared[i].name, sizeof m->shared[i].name, "%s", key);
            __atomic_store_n(&m->shared[i].value, 0, __ATOMIC_RELAXED);
            __atomic_store_n(&m->shared[i].state, 2, __ATOMIC_RELEASE);
            return &m->shared[i];
        }
    }
    return NULL;
}
static int l_shared_get(lua_State *L) {
    const struct hk_pc_slot *sl = slot(of(L), luaL_checkstring(L, 1), 0);
    if (sl) lua_pushinteger(L, (lua_Integer)__atomic_load_n(&sl->value, __ATOMIC_ACQUIRE));
    else lua_pushnil(L);
    return 1;
}
static int l_shared_set(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    const lua_Integer v = luaL_checkinteger(L, 2);
    struct hk_pc_slot *sl = slot(of(L), name, 1);
    if (!sl) return luaL_error(L, "hk.shared.set: the store is full (%d names)", (int)HK_PC_SHARED);
    __atomic_store_n(&sl->value, (int64_t)v, __ATOMIC_RELEASE);
    return 0;
}
static int l_log(lua_State *L) {
    say(of(L), "%s", luaL_checkstring(L, 1));
    return 0;
}
static int l_counter(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)H->counter(of(L)->index, luaL_checkstring(L, 1)));
    return 1;
}
static int l_time(lua_State *L) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    lua_pushnumber(L, (lua_Number)(t.QuadPart - g_t0.QuadPart) / (lua_Number)g_freq.QuadPart);
    return 1;
}
static int l_has(lua_State *L) {
    const char *n = luaL_checkstring(L, 1);
    struct script *s = of(L);
    lua_pushboolean(L, !strcmp(n, "hook") || !strcmp(n, "settings") || !strcmp(n, "game-script") || (!strcmp(n, "game-memory") && s->memory) ||
                           (!strcmp(n, "game-call") && s->call) || (!strcmp(n, "store") && s->store_on));
    return 1;
}

// ---- hk: the kept store (requires "store": modstore.h) -------------------------------------------

// hk.store_get(key): a string or a whole number kept under key (a string), nil when there's none
static int l_store_get(lua_State *L) {
    struct script *s = of(L);
    need(L, s->store_on, "store_get", "store");
    size_t kn;
    const char *k = luaL_checklstring(L, 1, &kn);
    EnterCriticalSection(&s->store_lock);
    int64_t i = 0;
    const char *t = NULL;
    size_t tn = 0;
    const int type = hk_store_get(&s->store, k, kn, &i, &t, &tn);
    if (type == HK_STORE_INT) lua_pushinteger(L, (lua_Integer)i);
    else if (type == HK_STORE_STR) lua_pushlstring(L, t, tn);   // (copied before the lock is let go)
    else lua_pushnil(L);
    LeaveCriticalSection(&s->store_lock);
    return 1;
}
// hk.store_set(key, value): a string or a whole number kept (nil: the key let go); true, or false and
// why (the store full, a key or text too long: nothing changed). Written to the file soon after
static int l_store_set(lua_State *L) {
    struct script *s = of(L);
    need(L, s->store_on, "store_set", "store");
    size_t kn, tn = 0;
    const char *k = luaL_checklstring(L, 1, &kn), *t = NULL;
    int type = HK_STORE_NONE;
    lua_Integer i = 0;
    if (lua_type(L, 2) == LUA_TSTRING) type = HK_STORE_STR, t = lua_tolstring(L, 2, &tn);
    else if (lua_type(L, 2) == LUA_TNUMBER) {
        int is = 0;
        i = lua_tointegerx(L, 2, &is);
        if (!is) return luaL_error(L, "hk.store_set: a number kept is a whole one (%f isn't)", lua_tonumber(L, 2));
        type = HK_STORE_INT;
    } else if (!lua_isnoneornil(L, 2)) {
        return luaL_error(L, "hk.store_set: a value is a string or a whole number (nil lets the key go), not a %s", luaL_typename(L, 2));
    }
    EnterCriticalSection(&s->store_lock);
    const int r = hk_store_set(&s->store, k, kn, type, (int64_t)i, t, tn);
    LeaveCriticalSection(&s->store_lock);
    lua_pushboolean(L, r == HK_STORE_OK);
    if (r == HK_STORE_OK) return 1;
    lua_pushstring(L, hk_store_refusal(r));
    return 2;
}

// Each changed store written (now: whatever its last write's time, as the process ends); `wait` 0:
// a store whose lock another thread holds is left (the process ending: that thread may be gone)
static void store_flush(int now, int wait);
static HANDLE g_store_thread;
static DWORD WINAPI store_writer(void *arg) {
    (void)arg;
    for (;;) {
        Sleep(250);
        store_flush(0, 1);
    }
    return 0;
}
// hk.found(name): a [[find]] of the mod's, as the mod would write it (nil: not found)
static int l_found(lua_State *L) {
    uint32_t a;
    if (H->found && H->found(of(L)->folder, luaL_checkstring(L, 1), &a)) lua_pushinteger(L, (lua_Integer)a);
    else lua_pushnil(L);
    return 1;
}
// hk.find(pattern [, from, to]): every place of the pattern (as [[find]]'s: hex, ?? any byte) in the
// program's code, or from..to (addresses as the mod writes them), as the mod would write them; 256 at most
static int l_find(lua_State *L) {
    uint8_t bytes[256], mask[256];
    const size_t n = hk_find_pattern(luaL_checkstring(L, 1), bytes, mask, sizeof bytes);
    if (!n) return luaL_error(L, "hk.find: a pattern is bytes in hex and ?? for any byte, the first one known (\"84 c0 74 ?? 80\")");
    struct hk_code c;
    if (!hk_code_open(&c, (const void *)H->base, H->base)) return luaL_error(L, "hk.find: the program can't be read");
    uint64_t lo = 0, hi = 0;
    if (!lua_isnoneornil(L, 2)) lo = moved(mod_addr(L, 2)), hi = moved(mod_addr(L, 3));
    lua_newtable(L);
    int k = 0;
    for (int nth = 1; k < 256; nth++) {
        uint64_t at;
        int count;
        if (hk_find_run(&c, bytes, mask, n, lo, hi, nth, 0, 0, &at, &count) != HK_FIND_OK) break;
        lua_pushinteger(L, (lua_Integer)unmoved(at));
        lua_rawseti(L, -2, ++k);
        if (count <= nth) break;
    }
    return 1;
}

#ifdef _WIN64
// hk.skip([a]): on at a (as the mod writes addresses), or without one after the hooked instruction
static int l_skip(lua_State *L) {
    const lua_Integer to = luaL_optinteger(L, 1, 0);   // (read before anything is pushed)
    lua_pushlightuserdata(L, &g_skip_token);
    lua_pushinteger(L, to);
    return 2;
}
// hk.ret([v]): return from the function, rax v (nothing to pop on x64: a second number other than 0 is an error)
static int l_ret(lua_State *L) {
    if (luaL_optinteger(L, 2, 0) != 0) return luaL_error(L, "hk.ret: the 64-bit games' functions take no arguments off the stack (no pop)");
    const lua_Integer v = luaL_optinteger(L, 1, 0);
    lua_pushlightuserdata(L, &g_ret_token);
    lua_pushinteger(L, v);
    lua_pushinteger(L, 0);
    return 3;
}
#else
// (their arguments read before the token is pushed: pushed first, hk.ret() without a value read the
// token as its value, an error, and hk.ret(v) without pop read v as its pop - fixed 2026-12-07)
static int l_skip(lua_State *L) {
    const lua_Integer to = luaL_checkinteger(L, 1);
    lua_pushlightuserdata(L, &g_skip_token);
    lua_pushinteger(L, to);
    return 2;
}
static int l_ret(lua_State *L) {
    const lua_Integer v = luaL_optinteger(L, 1, 0), pop = luaL_optinteger(L, 2, 0);
    lua_pushlightuserdata(L, &g_ret_token);
    lua_pushinteger(L, v);
    lua_pushinteger(L, pop);
    return 3;
}
#endif

// ---- a hook's registers ------------------------------------------------------------------------

#ifdef _WIN64
// by name: the frame's word (HK_LUA_F_*; SP: the game's rsp, read only), and the part of it (0 all 64
// bits, 1 low byte, 2 bits 8-15, 3 low 16 bits, 4 low 32 bits: written, the upper 32 cleared as the CPU
// does); flags: their bit in rflags
enum { SP = -1 };
static const struct reg { const char *name; int slot, part, flag; } REGS[] = {
    {"rax", HK_LUA_F_RAX, 0, -1}, {"rcx", HK_LUA_F_RCX, 0, -1}, {"rdx", HK_LUA_F_RDX, 0, -1}, {"rbx", HK_LUA_F_RBX, 0, -1},
    {"rsp", SP, 0, -1},           {"rbp", HK_LUA_F_RBP, 0, -1}, {"rsi", HK_LUA_F_RSI, 0, -1}, {"rdi", HK_LUA_F_RDI, 0, -1},
    {"r8", HK_LUA_F_R8, 0, -1},   {"r9", HK_LUA_F_R9, 0, -1},   {"r10", HK_LUA_F_R10, 0, -1}, {"r11", HK_LUA_F_R11, 0, -1},
    {"r12", HK_LUA_F_R12, 0, -1}, {"r13", HK_LUA_F_R13, 0, -1}, {"r14", HK_LUA_F_R14, 0, -1}, {"r15", HK_LUA_F_R15, 0, -1},
    {"rflags", HK_LUA_F_FLAGS, 0, -1},
    {"eax", HK_LUA_F_RAX, 4, -1}, {"ecx", HK_LUA_F_RCX, 4, -1}, {"edx", HK_LUA_F_RDX, 4, -1}, {"ebx", HK_LUA_F_RBX, 4, -1},
    {"esp", SP, 4, -1},           {"ebp", HK_LUA_F_RBP, 4, -1}, {"esi", HK_LUA_F_RSI, 4, -1}, {"edi", HK_LUA_F_RDI, 4, -1},
    {"r8d", HK_LUA_F_R8, 4, -1},  {"r9d", HK_LUA_F_R9, 4, -1},  {"r10d", HK_LUA_F_R10, 4, -1}, {"r11d", HK_LUA_F_R11, 4, -1},
    {"r12d", HK_LUA_F_R12, 4, -1}, {"r13d", HK_LUA_F_R13, 4, -1}, {"r14d", HK_LUA_F_R14, 4, -1}, {"r15d", HK_LUA_F_R15, 4, -1},
    {"ax", HK_LUA_F_RAX, 3, -1},  {"cx", HK_LUA_F_RCX, 3, -1},  {"dx", HK_LUA_F_RDX, 3, -1},  {"bx", HK_LUA_F_RBX, 3, -1},
    {"bp", HK_LUA_F_RBP, 3, -1},  {"si", HK_LUA_F_RSI, 3, -1},  {"di", HK_LUA_F_RDI, 3, -1},
    {"r8w", HK_LUA_F_R8, 3, -1},  {"r9w", HK_LUA_F_R9, 3, -1},  {"r10w", HK_LUA_F_R10, 3, -1}, {"r11w", HK_LUA_F_R11, 3, -1},
    {"r12w", HK_LUA_F_R12, 3, -1}, {"r13w", HK_LUA_F_R13, 3, -1}, {"r14w", HK_LUA_F_R14, 3, -1}, {"r15w", HK_LUA_F_R15, 3, -1},
    {"al", HK_LUA_F_RAX, 1, -1},  {"cl", HK_LUA_F_RCX, 1, -1},  {"dl", HK_LUA_F_RDX, 1, -1},  {"bl", HK_LUA_F_RBX, 1, -1},
    {"bpl", HK_LUA_F_RBP, 1, -1}, {"sil", HK_LUA_F_RSI, 1, -1}, {"dil", HK_LUA_F_RDI, 1, -1},
    {"r8b", HK_LUA_F_R8, 1, -1},  {"r9b", HK_LUA_F_R9, 1, -1},  {"r10b", HK_LUA_F_R10, 1, -1}, {"r11b", HK_LUA_F_R11, 1, -1},
    {"r12b", HK_LUA_F_R12, 1, -1}, {"r13b", HK_LUA_F_R13, 1, -1}, {"r14b", HK_LUA_F_R14, 1, -1}, {"r15b", HK_LUA_F_R15, 1, -1},
    {"ah", HK_LUA_F_RAX, 2, -1},  {"ch", HK_LUA_F_RCX, 2, -1},  {"dh", HK_LUA_F_RDX, 2, -1},  {"bh", HK_LUA_F_RBX, 2, -1},
    {"cf", HK_LUA_F_FLAGS, 0, 0}, {"pf", HK_LUA_F_FLAGS, 0, 2}, {"af", HK_LUA_F_FLAGS, 0, 4}, {"zf", HK_LUA_F_FLAGS, 0, 6},
    {"sf", HK_LUA_F_FLAGS, 0, 7}, {"of", HK_LUA_F_FLAGS, 0, 11}, {"df", HK_LUA_F_FLAGS, 0, 10},
};
static const struct reg *reg_of(lua_State *L) {
    const char *n = luaL_checkstring(L, 2);
    for (size_t i = 0; i < sizeof REGS / sizeof *REGS; i++)
        if (!strcmp(REGS[i].name, n)) return &REGS[i];
    luaL_error(L, "no register '%s' (rax rcx rdx rbx rsp rbp rsi rdi r8-r15 rflags, their parts eax..r15d, ax..r15w, al..r15b, ah..bh, "
                  "the flags cf pf af zf sf of df)", n);
    return NULL;
}
static int regs_index(lua_State *L) {
    struct script *s = of(L);
    if (!s->frame) return luaL_error(L, "the registers are a hook's call's only");
    const struct reg *r = reg_of(L);
    uint64_t v = r->slot == SP ? (uint64_t)(uintptr_t)&s->frame[HK_LUA_F_SP] : s->frame[r->slot];   // (rsp: the game's)
    if (r->flag >= 0) {
        lua_pushboolean(L, (v >> r->flag) & 1);
        return 1;
    }
    v = r->part == 1 ? v & 0xff : r->part == 2 ? (v >> 8) & 0xff : r->part == 3 ? v & 0xffff : r->part == 4 ? v & 0xffffffffu : v;
    lua_pushinteger(L, (lua_Integer)v);   // (the same 64 bits: one above 2^63 reads negative)
    return 1;
}
static int regs_newindex(lua_State *L) {
    struct script *s = of(L);
    if (!s->frame) return luaL_error(L, "the registers are a hook's call's only");
    const struct reg *r = reg_of(L);
    if (r->slot == SP) return luaL_error(L, "rsp can be read, not changed: return hk.ret(...) or hk.skip(...) instead");
    uintptr_t *w = &s->frame[r->slot];
    if (r->flag >= 0) {
        if (r->flag == 10) return luaL_error(L, "df is the game's: of rflags, cf pf af zf sf of change");
        const uint64_t bit = (uint64_t)1 << r->flag;
        *w = lua_toboolean(L, 3) ? *w | bit : *w & ~bit;
        return 0;
    }
    const uint64_t v = (uint64_t)luaL_checkinteger(L, 3);
    if (r->slot == HK_LUA_F_FLAGS) *w = (*w & ~(uint64_t)0x8d5) | (v & 0x8d5);
    else if (r->part == 1) *w = (*w & ~(uint64_t)0xff) | (v & 0xff);
    else if (r->part == 2) *w = (*w & ~(uint64_t)0xff00) | (v & 0xff) << 8;
    else if (r->part == 3) *w = (*w & ~(uint64_t)0xffff) | (v & 0xffff);
    else if (r->part == 4) *w = v & 0xffffffffu;   // (as a 32-bit write: the upper half cleared)
    else *w = v;
    return 0;
}
#else
// by name: the frame's word (FRAME), and the part of it (0 all, 1 low byte, 2 high byte, 3 low 16
// bits); flags: their bit in eflags
static const struct reg { const char *name; int slot, part, flag; } REGS[] = {
    {"eax", 7, 0, -1}, {"ecx", 6, 0, -1}, {"edx", 5, 0, -1}, {"ebx", 4, 0, -1}, {"esp", 3, 0, -1}, {"ebp", 2, 0, -1}, {"esi", 1, 0, -1},
    {"edi", 0, 0, -1}, {"eflags", 8, 0, -1}, {"al", 7, 1, -1},  {"cl", 6, 1, -1},  {"dl", 5, 1, -1},  {"bl", 4, 1, -1},  {"ah", 7, 2, -1},
    {"ch", 6, 2, -1},  {"dh", 5, 2, -1},  {"bh", 4, 2, -1},  {"ax", 7, 3, -1},  {"cx", 6, 3, -1},  {"dx", 5, 3, -1},  {"bx", 4, 3, -1},
    {"sp", 3, 3, -1},  {"bp", 2, 3, -1},  {"si", 1, 3, -1},  {"di", 0, 3, -1},  {"cf", 8, 0, 0},   {"pf", 8, 0, 2},   {"af", 8, 0, 4},
    {"zf", 8, 0, 6},   {"sf", 8, 0, 7},   {"of", 8, 0, 11},  {"df", 8, 0, 10},
};
static const struct reg *reg_of(lua_State *L) {
    const char *n = luaL_checkstring(L, 2);
    for (size_t i = 0; i < sizeof REGS / sizeof *REGS; i++)
        if (!strcmp(REGS[i].name, n)) return &REGS[i];
    luaL_error(L, "no register '%s' (eax ecx edx ebx esp ebp esi edi eflags, their parts al..bh ax..di, the flags cf pf af zf sf of df)", n);
    return NULL;
}
static int regs_index(lua_State *L) {
    struct script *s = of(L);
    if (!s->frame) return luaL_error(L, "the registers are a hook's call's only");
    const struct reg *r = reg_of(L);
    uint32_t v = r->slot == 3 ? s->frame[3] + 12 : s->frame[r->slot];   // (esp: the game's)
    if (r->flag >= 0) {
        lua_pushboolean(L, (v >> r->flag) & 1);
        return 1;
    }
    v = r->part == 1 ? v & 0xff : r->part == 2 ? (v >> 8) & 0xff : r->part == 3 ? v & 0xffff : v;
    lua_pushinteger(L, (lua_Integer)v);
    return 1;
}
static int regs_newindex(lua_State *L) {
    struct script *s = of(L);
    if (!s->frame) return luaL_error(L, "the registers are a hook's call's only");
    const struct reg *r = reg_of(L);
    if (r->slot == 3) return luaL_error(L, "esp can be read, not changed: return hk.ret(...) or hk.skip(...) instead");
    uint32_t *w = &s->frame[r->slot];
    if (r->flag >= 0) {
        if (r->flag == 10) return luaL_error(L, "df is the game's: of eflags, cf pf af zf sf of change");
        const uint32_t bit = 1u << r->flag;
        *w = lua_toboolean(L, 3) ? *w | bit : *w & ~bit;
        return 0;
    }
    const uint32_t v = (uint32_t)luaL_checkinteger(L, 3);
    if (r->slot == 8) *w = (*w & ~0x8d5u) | (v & 0x8d5u);
    else if (r->part == 1) *w = (*w & ~0xffu) | (v & 0xff);
    else if (r->part == 2) *w = (*w & ~0xff00u) | (v & 0xff) << 8;
    else if (r->part == 3) *w = (*w & ~0xffffu) | (v & 0xffff);
    else *w = v;
    return 0;
}
#endif

// ---- a script ---------------------------------------------------------------------------------

static int open_libs(lua_State *L) {
    struct script *s = of(L);
    const luaL_Reg libs[] = {{LUA_GNAME, luaopen_base}, {LUA_STRLIBNAME, luaopen_string}, {LUA_TABLIBNAME, luaopen_table},
                             {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8}};
    for (size_t i = 0; i < sizeof libs / sizeof *libs; i++) {
        luaL_requiref(L, libs[i].name, libs[i].func, 1);
        lua_pop(L, 1);
    }
    const char *gone[] = {"dofile", "loadfile", "require"};
    for (size_t i = 0; i < 3; i++) {
        lua_pushnil(L);
        lua_setglobal(L, gone[i]);
    }
    lua_pushcfunction(L, l_print);
    lua_setglobal(L, "print");
    lua_pushcfunction(L, l_collectgarbage);
    lua_setglobal(L, "collectgarbage");
    lua_getglobal(L, "load");
    lua_pushcclosure(L, l_load, 1);
    lua_setglobal(L, "load");
    lua_getglobal(L, "math");
    lua_getfield(L, -1, "randomseed");
    lua_pushvalue(L, -1);
    lua_pushinteger(L, 0x484b);
    lua_call(L, 1, 0);
    lua_pushcclosure(L, l_randomseed, 1);
    lua_setfield(L, -2, "randomseed");
    lua_pop(L, 1);
    lua_getglobal(L, "string");
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);

    lua_newtable(L);
    const luaL_Reg hk[] = {{"read8", l_read8},       {"read16", l_read16},     {"read32", l_read32},   {"readf", l_readf},
                           {"readd", l_readd},       {"read_bytes", l_read_bytes}, {"write8", l_write8}, {"write16", l_write16},
                           {"write32", l_write32},   {"writef", l_writef},     {"writed", l_writed},   {"write_bytes", l_write_bytes},
                           {"write_code", l_write_code}, {"call", l_call},     {"program", l_program}, {"moved", l_moved},
                           {"unmoved", l_unmoved},   {"setting", l_setting},   {"log", l_log},         {"counter", l_counter},
                           {"time", l_time},         {"has", l_has},           {"skip", l_skip},       {"ret", l_ret},
                           {"found", l_found},       {"find", l_find},
                           {"read64", l_read64},     {"write64", l_write64},   {"read_string", l_read_string}, {"module", l_module},
                           {"store_get", l_store_get}, {"store_set", l_store_set},
                           {NULL, NULL}};
    luaL_setfuncs(L, hk, 0);
    lua_newtable(L);
    lua_pushcfunction(L, l_shared_get);
    lua_setfield(L, -2, "get");
    lua_pushcfunction(L, l_shared_set);
    lua_setfield(L, -2, "set");
    lua_setfield(L, -2, "shared");
    lua_pushinteger(L, 1);
    lua_setfield(L, -2, "api");
    lua_pushinteger(L, (lua_Integer)sizeof(void *) * 8);   // 32 or 64: the game's code
    lua_setfield(L, -2, "bits");
    lua_setglobal(L, "hk");

    lua_newuserdatauv(L, 1, 0);
    lua_newtable(L);
    lua_pushcfunction(L, regs_index);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, regs_newindex);
    lua_setfield(L, -2, "__newindex");
    lua_pushliteral(L, "registers");
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    s->regs_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

static char *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *t = NULL;
    size_t cap = 0;
    *n = 0;
    for (int c; (c = fgetc(f)) != EOF;) {
        if (*n + 2 > cap) {
            char *nt = realloc(t, cap = cap ? 2 * cap : 4096);
            if (!nt) break;
            t = nt;
        }
        t[(*n)++] = (char)c;
    }
    fclose(f);
    if (t) t[*n] = 0;
    return t;
}

// the x87 and SSE as Lua wants them for a callback (the game's put back after): Direct3D 9 may have
// the x87 at single precision, a game its own rounding
struct fpu { uint16_t cw; uint32_t csr; };
static void fpu_ours(struct fpu *f) {
    __asm__ volatile("fnstcw %0\n stmxcsr %1" : "=m"(f->cw), "=m"(f->csr));
    const uint16_t cw = 0x37f;
    const uint32_t csr = 0x1f80;
    __asm__ volatile("fldcw %0\n ldmxcsr %1" ::"m"(cw), "m"(csr));
}
static void fpu_back(const struct fpu *f) { __asm__ volatile("fldcw %0\n ldmxcsr %1" ::"m"(f->cw), "m"(f->csr)); }

static void load_one(struct script *s) {
    H->mods->script_state[s->index] = HK_PC_SCRIPT_REFUSED;
    size_t n = 0;
    char *text = read_file(s->file, &n);
    if (!text) {
        say(s, "its game script %s can't be read: it doesn't run", s->file);
        return;
    }
    s->L = lua_newstate(alloc, s);
    if (!s->L) {
        free(text);
        return;
    }
    s->alive = 1;
    s->in = "the sandbox";
    lua_pushcfunction(s->L, open_libs);
    if (!pcall_budget(s, 0, 0, "the sandbox", BUDGET_LOAD)) {
        free(text);
        H->mods->script_state[s->index] = HK_PC_SCRIPT_REFUSED;
        return;
    }
    const char *name = strrchr(s->file, '\\');
    char chunk[160];
    snprintf(chunk, sizeof chunk, "@%s", name ? name + 1 : s->file);
    if (luaL_loadbufferx(s->L, text, n, chunk, "t") != LUA_OK) {
        s->alive = 0;
        say(s, "its game script is refused: %s", lua_tostring(s->L, -1));
        free(text);
        return;
    }
    free(text);
    s->alive = 1;
    if (!pcall_budget(s, 0, 0, "its first run", BUDGET_LOAD)) {
        H->mods->script_state[s->index] = HK_PC_SCRIPT_REFUSED;
        return;
    }
    H->mods->script_state[s->index] = HK_PC_SCRIPT_RUNNING;
}

// `name` among the needs (the mod's requires, commas between)
static int has_need(const char *needs, const char *name) {
    const size_t n = strlen(name);
    for (const char *p = needs; p && *p;) {
        const char *e = strchr(p, ',');
        const size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == n && !strncmp(p, name, n)) return 1;
        p = e ? e + 1 : NULL;
    }
    return 0;
}

// The script's kept store: its file (HK_PC_STORE_DIR, hiraku-pc's <saves>/mod-store) read, the
// writing thread started with the first
static void store_open(struct script *s) {
    InitializeCriticalSection(&s->store_lock);
    hk_store_init(&s->store);
    s->store_on = 1;
    s->store_written = GetTickCount();
    const char *dir = getenv("HK_PC_STORE_DIR");
    if (!dir || !*dir) {
        say(s, "its kept store is this run's only: no save folder given (HK_PC_STORE_DIR)");
    } else {
        CreateDirectoryA(dir, NULL);
        snprintf(s->store_file, sizeof s->store_file, "%s\\%s.txt", dir, s->folder);
        char said[400];
        const int whole = hk_store_load(&s->store, s->store_file, said, sizeof said);
        if (said[0]) say(s, "its kept store: %s", said);
        else if (whole) say(s, "its kept store: %d entr%s read from %s", s->store.n, s->store.n == 1 ? "y" : "ies", s->store_file);
        else say(s, "its kept store starts empty (%s isn't there yet)", s->store_file);
    }
    if (!g_store_thread && s->store_file[0]) g_store_thread = CreateThread(NULL, 0, store_writer, NULL, 0, NULL);
}

static CRITICAL_SECTION g_flush;   // one writer at a time (the thread, the process's end)
static void store_flush_each(int now, int wait);
static void store_flush(int now, int wait) {
    if (wait) EnterCriticalSection(&g_flush);
    else if (!TryEnterCriticalSection(&g_flush)) return;
    store_flush_each(now, wait);
    LeaveCriticalSection(&g_flush);
}
static void store_flush_each(int now, int wait) {
    for (int k = 0; k < g_n; k++) {
        struct script *s = &g_s[k];
        if (!s->store_on || !s->store_file[0]) continue;
        if (wait) EnterCriticalSection(&s->store_lock);
        else if (!TryEnterCriticalSection(&s->store_lock)) continue;
        char *text = NULL;
        size_t n = 0;
        const DWORD t = GetTickCount();
        if (s->store.dirty && (now || t - s->store_written >= STORE_EVERY_MS)) {
            text = hk_store_text(&s->store, &n);
            if (text) s->store.dirty = 0, s->store_written = t;
        }
        LeaveCriticalSection(&s->store_lock);
        if (!text) continue;
        // (written outside the lock: a hook's hk.store_set never waits for the disk)
        if (!hk_store_write(s->store_file, text, n)) {
            EnterCriticalSection(&s->store_lock);
            s->store.dirty = 1;   // (tried again at the next turn)
            LeaveCriticalSection(&s->store_lock);
            if (!s->store_failed++) say(s, "its kept store couldn't be written to %s (error %lu): tried again while the game runs", s->store_file, GetLastError());
        } else if (s->store_failed) {
            say(s, "its kept store written to %s again", s->store_file);
            s->store_failed = 0;
        }
        free(text);
    }
}

static int api_load(const char *list) {
    size_t n = 0;
    char *t = read_file(list, &n);
    if (!t) return 0;
    int ok = 0;
    for (char *line = strtok(t, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        char *f[5] = {0};
        int k = 0;
        for (char *p = line; k < 5 && p; k++) {
            f[k] = p;
            p = strchr(p, '\t');
            if (p) *p++ = 0;
        }
        if (k < 4) continue;
        const int index = atoi(f[0]);
        if (index < 0 || index >= (int)HK_PC_SCRIPTS || g_s[index].file[0]) continue;
        struct script *s = &g_s[index];
        s->index = index;
        snprintf(s->folder, sizeof s->folder, "%s", f[1]);
        snprintf(s->mod, sizeof s->mod, "%s", f[2]);
        snprintf(s->file, sizeof s->file, "%s", f[3]);
        s->memory = f[4] && strstr(f[4], "game-memory") != NULL;
        s->call = f[4] && strstr(f[4], "game-call") != NULL;
        InitializeCriticalSection(&s->lock);
        if (f[4] && has_need(f[4], "store")) store_open(s);
        if (index >= g_n) g_n = index + 1;
        struct fpu fp;
        fpu_ours(&fp);
        load_one(s);
        fpu_back(&fp);
        ok += s->alive;
    }
    free(t);
    return ok;
}

static int api_function_ref(int script, const char *name) {
    if (script < 0 || script >= g_n || !g_s[script].alive) return 0;
    struct script *s = &g_s[script];
    lua_getglobal(s->L, name);
    if (!lua_isfunction(s->L, -1)) {
        lua_pop(s->L, 1);
        return 0;
    }
    return luaL_ref(s->L, LUA_REGISTRYINDEX);
}

static int api_hook(int script, int ref, uintptr_t *frame, uintptr_t at, uintptr_t *target, uintptr_t *value, uint32_t *pop) {
    if (script < 0 || script >= g_n) return HK_LUA_GO_ON;
    struct script *s = &g_s[script];
    if (!s->alive) return HK_LUA_GO_ON;
    EnterCriticalSection(&s->lock);
    int act = HK_LUA_GO_ON;
    if (s->depth >= DEPTH) {   // (a hook reached again through hk.call, too deep)
        if (!s->deep_said++) say(s, "a hook's call reached again %d deep (through hk.call): that call left out (said once)", DEPTH);
        LeaveCriticalSection(&s->lock);
        return act;
    }
    if (s->alive) {
        s->depth++;
        uintptr_t *outer = s->frame;
        s->frame = frame;
        lua_State *L = s->L;
        const int top = lua_gettop(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        lua_rawgeti(L, LUA_REGISTRYINDEX, s->regs_ref);
        lua_pushinteger(L, (lua_Integer)at);
        if (pcall_budget(s, 2, 3, "a hook's call", BUDGET_HOOK)) {   // (the hook's code set the x87 and SSE as Lua wants them)
            const void *tok = lua_touserdata(L, -3);
            if (tok == &g_skip_token) {
#ifdef _WIN64
                const uint64_t a = (uint64_t)lua_tointeger(L, -2);
                *target = a ? (uintptr_t)moved(a) : 0, act = HK_LUA_SKIP;   // (0: after the hooked instruction)
#else
                *target = (uint32_t)moved((uint32_t)lua_tointeger(L, -2)), act = HK_LUA_SKIP;
#endif
            } else if (tok == &g_ret_token) {
                *value = (uintptr_t)lua_tointeger(L, -2), *pop = (uint32_t)lua_tointeger(L, -1), act = HK_LUA_RET;
                if (*pop > 1024 || (*pop & 3)) act = HK_LUA_GO_ON, stop(s, "hk.ret's pop: a multiple of 4 up to 1024");
            }
        }
        lua_settop(L, top);
        s->frame = outer;
        s->depth--;
    }
    LeaveCriticalSection(&s->lock);
    return act;
}

static void each(const char *fn, const char *what) {
    for (int i = 0; i < g_n; i++) {
        struct script *s = &g_s[i];
        if (!s->alive) continue;
        EnterCriticalSection(&s->lock);
        if (s->alive) {
            lua_getglobal(s->L, fn);
            if (lua_isfunction(s->L, -1)) {
                struct fpu fp;
                fpu_ours(&fp);
                s->depth++;
                pcall_budget(s, 0, 0, what, BUDGET_CALLBACK);
                s->depth--;
                fpu_back(&fp);
            } else {
                lua_pop(s->L, 1);
            }
        }
        LeaveCriticalSection(&s->lock);
    }
}
static void api_on_load(void) { each("on_load", "on_load"); }

// the actions with a call pressed and let go since the last picture (hiraku-pc's ring): fn(down)
static uint32_t g_actions_seen;
static void actions(void) {
    struct hk_pc_mods *m = H->mods;
    const uint32_t seq = __atomic_load_n(&m->action_seq, __ATOMIC_ACQUIRE);
    if (seq - g_actions_seen > HK_PC_ACTIONS) g_actions_seen = seq - HK_PC_ACTIONS;
    for (; g_actions_seen != seq; g_actions_seen++) {
        const int k = m->action[g_actions_seen % HK_PC_ACTIONS].script, down = m->action[g_actions_seen % HK_PC_ACTIONS].down;
        char fn[sizeof m->action[0].fn + 1] = {0};
        memcpy(fn, m->action[g_actions_seen % HK_PC_ACTIONS].fn, sizeof m->action[0].fn);
        if (k < 0 || k >= g_n || !g_s[k].alive) continue;
        struct script *s = &g_s[k];
        EnterCriticalSection(&s->lock);
        if (s->alive) {
            lua_getglobal(s->L, fn);
            if (lua_isfunction(s->L, -1)) {
                struct fpu fp;
                fpu_ours(&fp);
                s->depth++;
                lua_pushboolean(s->L, down);
                pcall_budget(s, 1, 0, "an action's call", BUDGET_CALLBACK);
                s->depth--;
                fpu_back(&fp);
            } else {
                lua_pop(s->L, 1);
                say(s, "an action calls %s, which its game script hasn't (left out)", fn);
            }
        }
        LeaveCriticalSection(&s->lock);
    }
}
static void api_picture(void) {
    actions();
    each("on_picture", "on_picture");
}
static void api_flush(void) { store_flush(1, 1); }

__declspec(dllexport) const struct hk_lua_api *hk_lua_open(const struct hk_lua_host *host) {
    if (!host) return H ? &g_api : NULL;
    if (H) return &g_api;
    if (host->version != HK_LUA_VERSION) return NULL;
    H = host;
    InitializeCriticalSection(&g_ring);
    InitializeCriticalSection(&g_flush);
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_t0);
    g_api.version = HK_LUA_VERSION;
    g_api.load = api_load;
    g_api.function_ref = api_function_ref;
    g_api.hook = api_hook;
    g_api.on_load = api_on_load;
    g_api.picture = api_picture;
    g_api.flush = api_flush;
    return &g_api;
}

// The process ending (ExitProcess: the game quit, or its loader's main returned): each changed store
// written now. Its other threads are gone by then, perhaps holding a lock: those stores are left
// (written within STORE_EVERY_MS of their change anyway)
BOOL WINAPI DllMain(HINSTANCE dll, DWORD why, LPVOID reserved) {
    (void)dll, (void)reserved;
    if (why == DLL_PROCESS_DETACH && H) store_flush(1, 0);
    return TRUE;
}
