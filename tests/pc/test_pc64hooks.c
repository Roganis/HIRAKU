// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit loader's mods' hooks and game scripts (runtime/pc64/hooks.c, runtime/pc/gamescript.c as
// hiraku-lua64.dll, the kept store runtime/pc/modstore.c) on a made-up DLL (tests/pc/pc64hookdll.c),
// as the loader puts them in a game's DLL: this program loads it, writes the lists hiraku-pc would
// (runtime/pc/hooklist.h's words: offsets in the DLL, each hook with its original bytes read from it),
// two made-up game scripts, then calls the loader's own pc64_patches_install and pc64_hooks_install
// and the DLL's functions:
//   - a hook at a function's start changing an argument through another function of the DLL (hk.call);
//   - a hook at a call instruction skipping the call (rax set), and calling a hooked function itself;
//   - hk.ret; a skip to an instruction among the covered ones (their moved copy) and past them;
//   - a fixed hook setting a register, a count over a rip-relative instruction (moved: re-pointed);
//   - the flags and xmm5 kept across a script's hook that does float maths; a flag set by a script;
//   - memory: a bad address nil or false, a 64-bit pointer read, a string, hk.call with six arguments;
//   - two threads through one hook; a second mod's script stopped by its error, the game going on;
//   - a hook and a patch made for other bytes left out, said;
//   - the kept store: a count of runs and of calls kept across two runs of this program (the
//     second run sees the first's), a string with a tab, a newline and UTF-8.
//
//   test_pc64hooks RUN DIR LUA_DLL     RUN 1 or 2; DIR (Windows path) the lists, scripts and store; the
//                                      made-up DLL beside this program. Exit 0 when all hold.
#include "pc64.h"
#include "gamescript.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

void pc64_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    fputs("log: ", stdout);
    vprintf(fmt, a);
    fputc('\n', stdout);
    va_end(a);
}
struct hk_pc_link *pc64_link(void) { return NULL; }   // (no hiraku-pc: the loader's own mods area)

static int checks, failed;
#define CHECK(c, ...)                            \
    do {                                         \
        checks++;                                \
        printf("%s", (c) ? "ok    " : "FAIL  "); \
        printf(__VA_ARGS__);                     \
        printf("\n");                            \
        if (!(c)) failed++;                      \
    } while (0)

static HMODULE g_dll;
static uint32_t off(const char *name) {
    const BYTE *p = (const BYTE *)GetProcAddress(g_dll, name);
    if (!p) {
        printf("FAIL  the made-up DLL has no %s\n", name);
        exit(1);
    }
    return (uint32_t)(p - (const BYTE *)g_dll);
}
static void *fn(const char *name) { return (void *)GetProcAddress(g_dll, name); }
// a hook's line: at the export's offset, its original bytes (n of them) read from the DLL
static void hook_line(FILE *f, const char *at, int n, const char *rest) {
    fprintf(f, "%08x orig=", off(at));
    const BYTE *p = (const BYTE *)g_dll + off(at);
    for (int i = 0; i < n; i++) fprintf(f, "%02x", p[i]);
    fprintf(f, " %s\n", rest);
}

typedef int64_t (*f1_t)(int64_t);
typedef int64_t (*f2_t)(int64_t, int64_t);
typedef int64_t (*f4_t)(int64_t, int64_t, int64_t, int64_t);
typedef int64_t (*f0_t)(void);

static volatile LONG g_thread_adds;
static DWORD WINAPI adder(void *arg) {
    f2_t add = (f2_t)arg;
    for (int i = 0; i < 500; i++) {
        if (add(i, 1) != i + 2) InterlockedIncrement(&g_thread_adds);   // (wrong answers counted: none wanted)
    }
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 4) {
        printf("usage: test_pc64hooks RUN DIR LUA_DLL\n");
        return 2;
    }
    const int run = atoi(argv[1]);
    const char *dir = argv[2];
    g_dll = LoadLibraryA("pc64hookdll.dll");
    if (!g_dll) {
        printf("FAIL  pc64hookdll.dll didn't load (%lu)\n", GetLastError());
        return 1;
    }
    printf("info  the made-up DLL at %p\n", (void *)g_dll);
    char path[MAX_PATH * 2];
    // the game scripts (offsets as a mod writes them: in the DLL)
    snprintf(path, sizeof path, "%s\\game.lua", dir);
    FILE *f = fopen(path, "wb");
    fprintf(f,
            "local base = hk.module('pc64hookdll.dll')\n"
            "local function at(o) return base + o end\n"
            "local O = {g_runs = 0x%x, g_adds = 0x%x, g_at = 0x%x, g_checks = 0x%x, g_self = 0x%x, g_text = 0x%x,\n"
            "  f_twice = 0x%x, f_add = 0x%x, f_sum6 = 0x%x, at_skip2 = 0x%x, at_skip4 = 0x%x}\n",
            off("g_runs"), off("g_adds"), off("g_at"), off("g_checks"), off("g_self"), off("g_text"), off("f_twice"), off("f_add"), off("f_sum6"),
            off("at_skip2"), off("at_skip4"));
    fputs("function on_load()\n"
          "  local runs = hk.store_get('runs') or 0\n"
          "  hk.write64(at(O.g_runs), runs)\n"
          "  assert(hk.store_set('runs', runs + 1))\n"
          "  assert(hk.store_set('name', 'tab\\there\\nline \\\\ \\u{e9}'))\n"
          "end\n"
          "function on_add(r, a)\n"
          "  r.rdx = hk.call(at(O.f_twice), r.rdx)\n"
          "  local n = (hk.store_get('adds') or 0) + 1\n"
          "  hk.store_set('adds', n)\n"
          "  hk.write64(at(O.g_adds), n)\n"
          "  hk.write64(at(O.g_at), a)\n"
          "end\n"
          "function on_call(r)\n"
          "  if r.rcx == 7 then r.rax = 555 return hk.skip() end\n"
          "  if r.rcx == 9 then r.rax = hk.call(at(O.f_add), 1, 2) return hk.skip() end\n"
          "end\n"
          "function on_ret(r) if r.rcx == 1 then return hk.ret(77) end end\n"
          "function on_keep(r)\n"
          "  local s = 0.0\n"
          "  for i = 1, 50 do s = s + math.sin(i) * 1.5 + math.sqrt(i) end\n"
          "  r.r11 = math.floor(s)\n"
          "end\n"
          "function on_flags(r) if r.rcx == 3 then r.zf = true end end\n"
          "function on_skip(r)\n"
          "  if r.rcx == 10 then return hk.skip(O.at_skip2) end\n"
          "  if r.rcx == 20 then return hk.skip(O.at_skip4) end\n"
          "end\n"
          "function on_probe(r)\n"
          "  local c, bit = 0, 1\n"
          "  local function ok(v) if v then c = c | bit end bit = bit << 1 end\n"
          "  ok(hk.read32(0) == nil)\n"
          "  ok(hk.write32(16, 1) == false)\n"
          "  ok(hk.read64(at(O.g_self)) == at(O.g_self))\n"
          "  ok(hk.read_string(at(O.g_text)) == 'made-up')\n"
          "  ok(hk.call(at(O.f_sum6), 1, 2, 3, 4, 5, 6) == 91)\n"
          "  ok(hk.call(at(O.f_sum6), 'win64', 6, 5, 4, 3, 2, 1) == 56)\n"
          "  ok(hk.bits == 64 and hk.has('store') and hk.has('game-call'))\n"
          "  ok(hk.counter('rip') == 3)\n"
          "  ok(hk.moved(O.f_add) == at(O.f_add) and hk.unmoved(at(O.f_add)) == O.f_add)\n"
          "  ok(r.rsp % 8 == 0 and hk.read64(r.rsp) ~= nil)\n"
          "  ok(r.r8 == 3 and r.r8d == 3 and r.r9 == 4)\n"
          "  ok(hk.store_set(string.rep('k', 129), 1) == false and select(2, hk.store_set('t', string.rep('x', 4097))) ~= nil)\n"
          "  ok(not pcall(hk.store_set, 'f', 1.5))\n"
          "  r.r9 = 0x123456789abcdef0\n"
          "  hk.write64(at(O.g_checks), c)\n"
          "end\n",
          f);
    fclose(f);
    snprintf(path, sizeof path, "%s\\bad.lua", dir);
    f = fopen(path, "wb");
    fputs("function on_bad(r) if r.rcx == 13 then error('a made-up error') end end\n", f);
    fclose(f);
    // the lists, as hiraku-pc writes them
    snprintf(path, sizeof path, "%s\\scripts.txt", dir);
    f = fopen(path, "wb");
    fprintf(f, "0\ttest-mod\tTest mod\t%s\\game.lua\tapi,hook,game-script,game-memory,game-call,store\n", dir);
    fprintf(f, "1\tbad-mod\tBad mod\t%s\\bad.lua\thook,game-script\n", dir);
    fclose(f);
    char scripts[MAX_PATH * 2];
    snprintf(scripts, sizeof scripts, "%s", path);
    snprintf(path, sizeof path, "%s\\hooks.txt", dir);
    f = fopen(path, "wb");
    hook_line(f, "f_add", 6, "do=call fn=on_add script=0 mod=Test mod");
    hook_line(f, "at_call", 5, "do=call fn=on_call script=0 mod=Test mod");
    hook_line(f, "f_ret", 7, "do=call fn=on_ret script=0 mod=Test mod");
    hook_line(f, "at_keep", 5, "do=call fn=on_keep script=0 mod=Test mod");
    hook_line(f, "at_flags", 5, "do=call fn=on_flags script=0 mod=Test mod");
    hook_line(f, "at_skip1", 8, "do=call fn=on_skip script=0 mod=Test mod");
    hook_line(f, "f_sq", 7, "do=set reg=1 value=3 script=0 mod=Test mod");
    hook_line(f, "f_rip", 7, "do=count script=0 counter=rip mod=Test mod");
    hook_line(f, "f_probe", 5, "do=call fn=on_probe script=0 mod=Test mod");
    hook_line(f, "f_bad", 5, "do=call fn=on_bad script=1 mod=Bad mod");
    fprintf(f, "%08x orig=4889c8c3 do=call fn=on_add script=0 mod=Wrong mod\n", off("f_wrong"));   // (other bytes)
    fprintf(f, "%08x do=count script=0 counter=x mod=No original\n", off("f_wrong"));             // (none: refused)
    fclose(f);
    char hooks[MAX_PATH * 2];
    snprintf(hooks, sizeof hooks, "%s", path);
    snprintf(path, sizeof path, "%s\\patches.txt", dir);
    f = fopen(path, "wb");
    fprintf(f, "pc64hookdll.dll+%x 0 deadbeef 90909090\n", off("f_wrong"));
    fclose(f);
    _putenv_s("HK_PC_PATCHES", path);   // (getenv's: as hiraku-pc gives them at the start)
    _putenv_s("HK_PC_HOOKS", hooks);
    _putenv_s("HK_PC_GAME_SCRIPTS", scripts);
    _putenv_s("HK_PC_LUA_DLL", argv[3]);
    snprintf(path, sizeof path, "%s\\mod-store", dir);
    _putenv_s("HK_PC_STORE_DIR", path);
    // ... and what the loader does with them (main.c's order)
    pc64_patches_install(g_dll);
    pc64_hooks_install(g_dll);

    const int64_t runs = g_dll ? *(volatile int64_t *)fn("g_runs") : -1;
    CHECK(runs == run - 1, "on_load ran, the store's count of runs before this one: %lld (want %d)", (long long)runs, run - 1);
    f2_t add = (f2_t)fn("f_add");
    int64_t calls = 0;
    int64_t r = add(1, 2);
    calls++;
    CHECK(r == 5, "a hook at a function's start changed its argument through another of its functions: f_add(1, 2) = %lld (want 1 + 2*2)", (long long)r);
    r = add(0x100000000ll, 7);
    calls++;
    CHECK(r == 0x100000000ll + 14, "... the 64-bit registers whole: f_add(2^32, 7) = 0x%llx", (long long)r);
    CHECK(*(volatile int64_t *)fn("g_at") == off("f_add"), "the hook's function was given its at as the mod wrote it (+%llx)", (long long)*(volatile int64_t *)fn("g_at"));
    f1_t outer = (f1_t)fn("f_outer");
    r = outer(5);
    CHECK(r == 106, "a hook at a call instruction: the call moved runs as it was (f_outer(5) = %lld, want 106)", (long long)r);
    r = outer(7);
    CHECK(r == 556, "... the script skipped the call, rax set: f_outer(7) = %lld (want 556)", (long long)r);
    r = outer(9);
    calls++;
    CHECK(r == 6, "... the script called a hooked function from its hook (that hook ran inside): f_outer(9) = %lld (want 1 + 2*2 + 1)", (long long)r);
    f1_t ret = (f1_t)fn("f_ret");
    CHECK(ret(1) == 77 && ret(2) == 1002, "hk.ret: f_ret(1) = %lld (77), f_ret(2) = %lld (1002)", (long long)ret(1), (long long)ret(2));
    f1_t keep = (f1_t)fn("f_keep");
    r = keep(0x123456789ll);
    CHECK(r == 0x123456789ll, "xmm5 kept across a script's hook doing float maths: f_keep = 0x%llx", (long long)r);
    f1_t flags = (f1_t)fn("f_flags");
    CHECK(flags(0) == 1 && flags(5) == 0 && flags(3) == 1, "the flags kept across a hook (f_flags(0) = 1, (5) = 0), and set by a script ((3) = %lld)",
          (long long)flags(3));
    f1_t skip = (f1_t)fn("f_skip");
    CHECK(skip(1) == 8 && skip(10) == 16 && skip(20) == 24,
          "a skip to an instruction among the covered ones (their moved copy) and past them: f_skip(1, 10, 20) = %lld %lld %lld (8 16 24)", (long long)skip(1),
          (long long)skip(10), (long long)skip(20));
    f1_t sq = (f1_t)fn("f_sq");
    CHECK(sq(9) == 9, "a fixed hook setting rcx to 3: f_sq(9) = %lld (want 9)", (long long)sq(9));
    f0_t rip = (f0_t)fn("f_rip");
    int64_t v1 = rip(), v2 = rip(), v3 = rip();
    CHECK(v1 == 0x1122334455667788ll && v2 == v1 && v3 == v1, "a rip-relative instruction moved and re-pointed, counted: f_rip() = 0x%llx", (long long)v1);
    f4_t probe = (f4_t)fn("f_probe");
    r = probe(1, 2, 3, 4);
    const int64_t c = *(volatile int64_t *)fn("g_checks");
    CHECK(c == 0x1fff, "the script's own checks (memory, calls, counters, registers, the store's limits): 0x%llx (want 0x1fff)", (long long)c);
    CHECK(r == 0x123456789abcdef0ll, "a 64-bit register set by a script: f_probe = 0x%llx", (long long)r);
    // two threads through one hook (each call counted in the store under the script's lock)
    HANDLE t[2];
    for (int i = 0; i < 2; i++) t[i] = CreateThread(NULL, 0, adder, (void *)add, 0, NULL);
    WaitForMultipleObjects(2, t, TRUE, 60000);
    calls += 1000;
    CHECK(g_thread_adds == 0, "two threads through one hook: every answer right (%ld wrong)", g_thread_adds);
    const int64_t adds = *(volatile int64_t *)fn("g_adds");
    CHECK(adds == calls * run, "the store's count of f_add's calls kept across runs: %lld (want %lld)", (long long)adds, (long long)(calls * run));
    // a second mod's script stopped by its error: the game goes on, its hook does nothing more
    f1_t bad = (f1_t)fn("f_bad");
    CHECK(bad(1) == 2 && bad(13) == 14 && bad(20) == 21, "a script's error stops it, the game going on: f_bad(1, 13, 20) = 2 14 21");
    // a hook made for other bytes: the function as it was
    f1_t wrong = (f1_t)fn("f_wrong");
    CHECK(wrong(5) == 5, "a hook made for other bytes left out: f_wrong(5) = %lld", (long long)wrong(5));
    // what a hook costs (under Wine, this PC): a script's (its state saved whole, Lua entered, an empty
    // function: on_flags for 5 does nothing), a fixed one's, none
    LARGE_INTEGER q0, q1, q2, q3, fq;
    f1_t twice = (f1_t)fn("f_twice");
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&q0);
    for (int i = 0; i < 20000; i++) flags(5);
    QueryPerformanceCounter(&q1);
    for (int i = 0; i < 20000; i++) sq(5);
    QueryPerformanceCounter(&q2);
    for (int i = 0; i < 20000; i++) twice(5);
    QueryPerformanceCounter(&q3);
    printf("info  a call through a script's hook %.0f ns, a fixed hook's %.1f ns, none %.1f ns\n",
           (double)(q1.QuadPart - q0.QuadPart) * 1e9 / (double)fq.QuadPart / 20000, (double)(q2.QuadPart - q1.QuadPart) * 1e9 / (double)fq.QuadPart / 20000,
           (double)(q3.QuadPart - q2.QuadPart) * 1e9 / (double)fq.QuadPart / 20000);
    pc64_hooks_exit();
    printf("%s: %d checks, %d failed\n", failed ? "FAILED" : "all ok", checks, failed);
    return failed != 0;
}
