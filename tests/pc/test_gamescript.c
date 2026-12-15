// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' game scripts in a PC game's process (runtime/pc/gamescript.c; docs/MODS.md, "Game
// scripts"), as a game meets them: this program has small made-up functions at known places, writes
// three made-up game scripts and the lists hiraku-pc would hand the game (HK_PC_HOOKS,
// HK_PC_GAME_SCRIPTS) and a link (as hiraku-pc's), then loads HIRAKU's board DLL beside it, which
// loads the game scripts' DLL and puts the hooks in. Then it calls the functions:
//   - a script's hook changing a register, its byte and word parts, a flag; skip and ret from a script;
//   - memory read and written by a script (a bad address nil or false, never a fault), code written;
//   - hk.call in each calling convention, a called function that passes a script's hook itself, and
//     a hook reached again through hk.call 8 deep at most;
//   - the x87 and SSE registers as they were across a script's hook (which does float maths);
//   - two threads at once through a script's hook;
//   - a script's error and its budget overrun each stopping that script (said to hiraku-pc's ring)
//     while the fixed hooks at the same places go on;
//   - the shared store, the settings and a count seen from the other side; on_load, on_picture.
//
//   test_gamescript DIR    (DIR: where the scripts, the lists and the link go; hiraku-lua32.dll and
//                          ezusb.dll beside the program)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../runtime/pc/gamescript.h"
#include "../../runtime/pc/link.h"

static int failed;
static void check(int ok, const char *what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what);
    failed += !ok;
}

volatile int32_t g_word;
uint8_t g_fp_out[160];
int f_sadd(int), f_sbyte(int), f_sflags(int), f_sskip(int), f_inner(int), f_rec(int), f_st2(int), f_err(int), f_err2(int), f_loopy(int), f_empty(int);
int f_cnt(int), f_code(void), f_plain(int), f_fnd(int);
volatile uint32_t g_val;
void fp_probe(uint8_t *out);
typedef int(__stdcall *std2_t)(int, int);
extern char f_sstd[], c_cdecl[], c_std[], c_this[], c_fast[], hp_sadd[], hp_sbyte[], hp_sflags[], hp_sskip[], sskip_here[], hp_inner[], hp_rec[],
    hp_st2[], hp_err[], hp_err2[], hp_loopy[], hp_empty[], hp_cnt[], hp_fp[], hp_plain[], hp_fnd[];

#define PLUS1(name, hp)                                                                                    \
    ".p2align 4, 0xcc\n.globl _" name "\n_" name ":\n mov eax, [esp+4]\n"                                  \
    ".globl _" hp "\n_" hp ":\n .byte 0x89, 0xc1, 0x83, 0xc1, 0x01, 0x89, 0xc8\n ret\n"
__asm__(".intel_syntax noprefix\n.text\n"
        PLUS1("f_sadd", "hp_sadd") PLUS1("f_sbyte", "hp_sbyte") PLUS1("f_inner", "hp_inner") PLUS1("f_rec", "hp_rec")
        PLUS1("f_st2", "hp_st2") PLUS1("f_err", "hp_err") PLUS1("f_err2", "hp_err2") PLUS1("f_loopy", "hp_loopy")
        PLUS1("f_empty", "hp_empty") PLUS1("f_cnt", "hp_cnt") PLUS1("f_plain", "hp_plain")
        // test eax, eax; (the place) mov ecx, 5; setz al; movzx eax, al
        ".p2align 4, 0xcc\n.globl _f_sflags\n_f_sflags:\n mov eax, [esp+4]\n test eax, eax\n"
        ".globl _hp_sflags\n_hp_sflags:\n .byte 0xb9, 5, 0, 0, 0\n setz al\n movzx eax, al\n ret\n"
        // add eax, 1; add eax, 2 (the place) | add eax, 4
        ".p2align 4, 0xcc\n.globl _f_sskip\n_f_sskip:\n mov eax, [esp+4]\n"
        ".globl _hp_sskip\n_hp_sskip:\n .byte 0x83, 0xc0, 0x01, 0x83, 0xc0, 0x02\n.globl _sskip_here\n_sskip_here:\n .byte 0x83, 0xc0, 0x04\n ret\n"
        // stdcall a + b, hooked at its first instruction
        ".p2align 4, 0xcc\n.globl _f_sstd\n_f_sstd:\n .byte 0x8b, 0x44, 0x24, 0x04, 0x03, 0x44, 0x24, 0x08\n ret 8\n"
        // calling conventions: cdecl a*100 + b*10 + c; stdcall a - b; thiscall this + 2a; fastcall a*b + c
        ".p2align 4, 0xcc\n.globl _c_cdecl\n_c_cdecl:\n mov eax, [esp+4]\n imul eax, eax, 100\n mov ecx, [esp+8]\n imul ecx, ecx, 10\n"
        " add eax, ecx\n add eax, [esp+12]\n mov edx, 0x5a5a\n ret\n"
        ".p2align 4, 0xcc\n.globl _c_std\n_c_std:\n mov eax, [esp+4]\n sub eax, [esp+8]\n ret 8\n"
        ".p2align 4, 0xcc\n.globl _c_this\n_c_this:\n mov eax, [esp+4]\n add eax, eax\n add eax, ecx\n ret 4\n"
        ".p2align 4, 0xcc\n.globl _c_fast\n_c_fast:\n mov eax, ecx\n imul eax, edx\n add eax, [esp+4]\n ret 4\n"
        // found by its bytes ([[find]]): mov ecx, eax; add ecx, 0x3039; mov eax, ecx
        ".p2align 4, 0xcc\n.globl _f_fnd\n_f_fnd:\n mov eax, [esp+4]\n"
        ".globl _hp_fnd\n_hp_fnd:\n .byte 0x89, 0xc1, 0x81, 0xc1, 0x39, 0x30, 0x00, 0x00, 0x89, 0xc8\n ret\n"
        // mov eax, 1; ret (its 1 rewritten by a script's hk.write_code)
        ".p2align 4, 0xcc\n.globl _f_code\n_f_code:\n .byte 0xb8, 1, 0, 0, 0, 0xc3\n"
        // the x87 and SSE registers set, a script's hook (the place), then stored
        ".p2align 4, 0xcc\n.globl _fp_probe\n_fp_probe:\n push ebx\n mov ebx, [esp+8]\n"
        " movdqu xmm0, [_g_pat]\n movdqu xmm1, [_g_pat+16]\n movdqu xmm2, [_g_pat+32]\n movdqu xmm3, [_g_pat+48]\n"
        " movdqu xmm4, [_g_pat+64]\n movdqu xmm5, [_g_pat+80]\n movdqu xmm6, [_g_pat+96]\n movdqu xmm7, [_g_pat+112]\n"
        " fninit\n fldcw [_g_cw]\n ldmxcsr [_g_csr]\n fld1\n fldpi\n fldl2t\n"
        ".globl _hp_fp\n_hp_fp:\n .byte 0x89, 0xc0, 0x89, 0xc0, 0x89, 0xc0\n"
        " movdqu [ebx], xmm0\n movdqu [ebx+16], xmm1\n movdqu [ebx+32], xmm2\n movdqu [ebx+48], xmm3\n"
        " movdqu [ebx+64], xmm4\n movdqu [ebx+80], xmm5\n movdqu [ebx+96], xmm6\n movdqu [ebx+112], xmm7\n"
        " fnstcw [ebx+128]\n stmxcsr [ebx+132]\n fstp qword ptr [ebx+136]\n fstp qword ptr [ebx+144]\n fstp qword ptr [ebx+152]\n"
        " fninit\n ldmxcsr [_g_csr0]\n pop ebx\n ret\n"
        ".p2align 4, 0xcc\n"
        ".att_syntax prefix\n");
uint8_t g_pat[128];
uint16_t g_cw = 0x007f;        // single precision, all masked (as Direct3D 9 leaves it)
uint32_t g_csr = 0x9fc0, g_csr0 = 0x1f80;   // flush to zero, denormals are zero, all masked

static uint32_t g_delta;
static uint32_t pref(const void *p) { return (uint32_t)(uintptr_t)p - g_delta; }
static void set_env(const char *name, const char *value) {
    char kv[MAX_PATH + 64];
    snprintf(kv, sizeof kv, "%s=%s", name, value);
    _putenv(kv);
}

static struct hk_pc_mods *g_m;
// the shared store's value "<folder>/<name>" (as hiraku-pc reads it), -1 none
static int64_t shared(const char *folder, const char *name) {
    char key[64];
    snprintf(key, sizeof key, "%s/%s", folder, name);
    for (unsigned i = 0; i < HK_PC_SHARED; i++)
        if (g_m->shared[i].state == 2 && !strcmp(g_m->shared[i].name, key)) return g_m->shared[i].value;
    return -1;
}
static int said(const char *part) {
    for (unsigned i = 0; i < HK_PC_MSGS && i < g_m->msg_seq; i++)
        if (strstr(g_m->msg[i], part)) return 1;
    return 0;
}

static DWORD WINAPI st2_thread(LPVOID arg) {
    int bad = 0;
    for (int i = 0; i < 20000; i++) bad += f_st2(i) != i + 2;
    *(int *)arg = bad;
    return 0;
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    fputs(text, f);
    fclose(f);
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    const char *dir = argv[1];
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
    for (int i = 0; i < 128; i++) g_pat[i] = (uint8_t)(i * 7 + 3);
    char path[MAX_PATH], text[8192];
    // the link
    snprintf(path, sizeof path, "%s\\link", dir);
    HANDLE f = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
    HANDLE fm = f != INVALID_HANDLE_VALUE ? CreateFileMappingA(f, NULL, PAGE_READWRITE, 0, HK_PC_LINK_SIZE, NULL) : NULL;
    struct hk_pc_link *l = fm ? (struct hk_pc_link *)MapViewOfFile(fm, FILE_MAP_ALL_ACCESS, 0, 0, HK_PC_LINK_SIZE) : NULL;
    if (!l) {
        printf("FAIL  no link file (%s)\n", path);
        return 1;
    }
    g_m = (struct hk_pc_mods *)((char *)l + HK_PC_MODS);
    // hiraku-pc's side before the game starts: a setting, a value in the shared store
    snprintf(g_m->setting[0].name, sizeof g_m->setting[0].name, "0/speed");
    g_m->setting[0].value = 6;
    g_m->setting_n = 1;
    g_m->patch_value[0] = 5;   // (the value patch's number, as hiraku-pc writes it before the game starts)
    snprintf(g_m->shared[0].name, sizeof g_m->shared[0].name, "scripted/from_host");
    g_m->shared[0].value = 77;
    g_m->shared[0].state = 2;
    l->version = HK_PC_LINK_VERSION, l->magic = HK_PC_LINK_MAGIC;
    set_env("HK_PC_LINK", path);
    // script 0: the most of it
    snprintf(text, sizeof text,
             "local inner_n, depth_n, tn, pics = 0, 0, 0, 0\n"
             "function on_add(r, at) r.eax = r.eax + 100; hk.shared.set('add_at', at) end\n"
             "function on_byte(r) hk.shared.set('ax', r.ax); r.ah = 0x12; r.al = r.al + 1 end\n"
             "function on_flags(r) if r.eax == 7 then r.zf = true end end\n"
             "function on_skip(r) if r.eax == 5 then return hk.skip(0x%08x) end end\n"
             "function on_ret(r) if hk.read32(r.esp + 4) == 100 then return hk.ret(88, 8) end end\n"
             "function on_inner(r) inner_n = inner_n + 1; r.eax = r.eax + 1000 end\n"
             "function on_rec(r) depth_n = depth_n + 1; hk.call(hk.moved(0x%08x), 'cdecl', 0); hk.shared.set('rec', depth_n) end\n"
             "function on_t(r) tn = tn + 1; r.eax = r.eax + 1; hk.shared.set('tn', tn) end\n"
             "function on_fp(r) local x = 0; for i = 1, 200 do x = x + math.sin(i) * 1.5 + i / 3 end; hk.shared.set('fp', math.floor(x * 1000)) end\n"
             "function on_empty(r) end\n"
             "function on_load()\n"
             "  local a = hk.moved(0x%08x)\n"
             "  hk.write32(a, 4242); hk.shared.set('r', hk.read32(a))\n"
             "  hk.shared.set('bad', (hk.read32(16) == nil and hk.read_bytes(16, 4) == nil) and 1 or 0)\n"
             "  hk.shared.set('badw', (hk.write32(16, 1) == false) and 1 or 0)\n"
             "  hk.write_bytes(a, '\\1\\2\\3\\4'); hk.shared.set('rb', hk.read_bytes(a, 4) == '\\1\\2\\3\\4' and 1 or 0)\n"
             "  hk.writef(a, 1.5); hk.shared.set('f', math.floor(hk.readf(a) * 10)); hk.write32(a, -2); hk.shared.set('s', hk.read32(a, true))\n"
             "  local cd, edx = hk.call(hk.moved(0x%08x), 'cdecl', 1, 2, 3); hk.shared.set('cd', cd); hk.shared.set('edx', edx)\n"
             "  hk.shared.set('st', hk.call(hk.moved(0x%08x), 'stdcall', 10, 3))\n"
             "  hk.shared.set('th', hk.call(hk.moved(0x%08x), 'thiscall', 1000, 5))\n"
             "  hk.shared.set('fa', hk.call(hk.moved(0x%08x), 'fastcall', 6, 7, 8))\n"
             "  hk.shared.set('re', hk.call(hk.moved(0x%08x), 'cdecl', 1)); hk.shared.set('inner', inner_n)\n"
             "  hk.shared.set('code', hk.write_code(hk.moved(0x%08x) + 1, '\\2') and 1 or 0)\n"
             "  hk.shared.set('seen', (hk.shared.get('from_host') or 0) + 1)\n"
             "  hk.shared.set('speed', hk.setting('speed') or -1); hk.shared.set('nosetting', hk.setting('none') == nil and 1 or 0)\n"
             "  local base, size, preferred = hk.program(); hk.shared.set('moved', hk.unmoved(hk.moved(preferred + 16)) == preferred + 16 and 1 or 0)\n"
             "  hk.store_set('n', (hk.store_get('n') or 0) + 1); hk.shared.set('store', hk.store_get('n'))\n"
             "end\n"
             "function on_picture() pics = pics + 1; hk.shared.set('pics', pics); hk.shared.set('cnt', hk.counter('cn')) end\n"
             "function on_key(down) hk.shared.set(down and 'key_down' or 'key_up', (hk.shared.get(down and 'key_down' or 'key_up') or 0) + 1) end\n"
             "function found_check() local f = hk.found('fnd'); local all = hk.find('6b c0 64 8b 4c 24 08 6b c9 0a');\n"
             "  hk.shared.set('found', f or 0); hk.shared.set('finds', #all); hk.shared.set('find1', all[1] or 0)\n"
             "  hk.shared.set('nofound', hk.found('none') == nil and 1 or 0) end\n"
             "local ol = on_load; function on_load() ol(); found_check() end\n",
             pref(sskip_here), pref(hp_rec) - 4, pref((const void *)&g_word), pref(c_cdecl), pref(c_std), pref(c_this), pref(c_fast),
             pref(hp_inner) - 4, pref(f_code));
    snprintf(path, sizeof path, "%s\\game0.lua", dir);
    write_file(path, text);
    // script 1: an error in a hook; script 2: a hook that never ends, and no game-memory
    snprintf(path, sizeof path, "%s\\game1.lua", dir);
    write_file(path, "function on_err(r) error('made up for the test') end\nfunction on_err2(r) r.eax = r.eax + 50 end\n");
    snprintf(path, sizeof path, "%s\\game2.lua", dir);
    write_file(path, "local ok = pcall(hk.read32, 0)\nhk.shared.set('nomem', ok and 0 or 1)\nfunction on_loopy(r) while true do end end\n");
    // the lists, as hiraku-pc writes them (runtime/pc/hooklist.h)
    snprintf(path, sizeof path, "%s\\mods-scripts.txt", dir);
    snprintf(text, sizeof text,
             "0\tscripted\tScripted\t%s\\game0.lua\thook,game-script,game-memory,game-call,settings,store\n"
             "1\tbad\tBad\t%s\\game1.lua\thook,game-script\n"
             "2\tloopy\tLoopy\t%s\\game2.lua\thook,game-script\n",
             dir, dir, dir);
    write_file(path, text);
    set_env("HK_PC_GAME_SCRIPTS", path);
    snprintf(path, sizeof path, "%s\\mod-store", dir);   // (the kept store: a fresh folder, a first run)
    set_env("HK_PC_STORE_DIR", path);
    char dll[MAX_PATH];
    GetModuleFileNameA(NULL, dll, sizeof dll);
    strcpy(strrchr(dll, '\\') + 1, "hiraku-lua32.dll");
    set_env("HK_PC_LUA_DLL", dll);
    snprintf(path, sizeof path, "%s\\mods-hooks.txt", dir);
    FILE *hf = fopen(path, "w");
    fprintf(hf, "%08x do=call fn=on_add script=0 mod=Scripted\n", pref(hp_sadd));              // 0
    fprintf(hf, "%08x do=call fn=on_byte script=0 mod=Scripted\n", pref(hp_sbyte));            // 1
    fprintf(hf, "%08x do=call fn=on_flags script=0 mod=Scripted\n", pref(hp_sflags));          // 2
    fprintf(hf, "%08x do=call fn=on_skip script=0 mod=Scripted\n", pref(hp_sskip));            // 3
    fprintf(hf, "%08x do=call fn=on_ret script=0 mod=Scripted\n", pref(f_sstd));               // 4
    fprintf(hf, "%08x do=call fn=on_inner script=0 mod=Scripted\n", pref(hp_inner));           // 5
    fprintf(hf, "%08x do=call fn=on_rec script=0 mod=Scripted\n", pref(hp_rec));               // 6
    fprintf(hf, "%08x do=call fn=on_t script=0 mod=Scripted\n", pref(hp_st2));                 // 7
    fprintf(hf, "%08x do=call fn=on_fp script=0 mod=Scripted\n", pref(hp_fp));                 // 8
    fprintf(hf, "%08x do=call fn=on_empty script=0 mod=Scripted\n", pref(hp_empty));           // 9
    fprintf(hf, "%08x do=count script=0 counter=cn mod=Scripted\n", pref(hp_cnt));             // 10
    fprintf(hf, "%08x do=call fn=on_err script=1 mod=Bad\n", pref(hp_err));                    // 11
    fprintf(hf, "%08x do=add reg=0 value=10 mod=Bad\n", pref(hp_err));                         // 12
    fprintf(hf, "%08x do=call fn=on_err2 script=1 mod=Bad\n", pref(hp_err2));                  // 13
    fprintf(hf, "%08x do=call fn=on_loopy script=2 mod=Loopy\n", pref(hp_loopy));              // 14
    fprintf(hf, "%08x do=count script=2 counter=lc mod=Loopy\n", pref(hp_loopy));              // 15
    fprintf(hf, "%08x do=call fn=no_such script=0 mod=Scripted\n", pref(hp_plain));            // 16
    fprintf(hf, "@0 do=count script=0 counter=fnd mod=Scripted\n");                            // 17 (a find's place)
    fprintf(hf, "@0 do=add reg=0 value=100 when=set min=1 script=0 mod=Scripted\n");          // 18 (while a setting is 1)
    fprintf(hf, "@1 do=count script=0 mod=Scripted\n");                                        // 19 (a find not found)
    fclose(hf);
    set_env("HK_PC_HOOKS", path);
    // the finds (as hiraku-pc lists them, runtime/pc/hooklist.h): found once; not found
    snprintf(path, sizeof path, "%s\\mods-finds.txt", dir);
    write_file(path, "0\tfnd\t89 c1 81 c1 39 30 00 00\t0\t0\t0\t00000000\t00000000\tscripted\tScripted\n"
                     "1\tnone\tde ad be ef 01\t0\t0\t0\t00000000\t00000000\tscripted\tScripted\n");
    set_env("HK_PC_FINDS", path);
    // a value patch on g_val (its start value 5), and a patch at a find not found (left out)
    snprintf(path, sizeof path, "%s\\mods-patches.txt", dir);
    snprintf(text, sizeof text, "%08x 0 00000000 05000000 value\n@1 0 00 01\n", pref((const void *)&g_val));
    write_file(path, text);
    set_env("HK_PC_PATCHES", path);

    if (!LoadLibraryA("ezusb.dll")) {
        printf("FAIL  no ezusb.dll beside the program (error %lu)\n", GetLastError());
        return 1;
    }
    char what[200];
    check(GetModuleHandleA("hiraku-lua32.dll") != NULL, "a game script: the game scripts' DLL loaded");
    check(g_m->script_state[0] == HK_PC_SCRIPT_RUNNING && g_m->script_state[1] == HK_PC_SCRIPT_RUNNING && g_m->script_state[2] == HK_PC_SCRIPT_RUNNING,
          "three game scripts running");
    int in = 1;
    for (int i = 0; i <= 15; i++) in &= g_m->hook_state[i] == HK_PC_HOOK_IN;
    check(in, "their hooks in place");
    check(g_m->hook_state[16] == HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_FUNCTION, "a call of a function the script hasn't: refused");
    // registers, skip, ret
    check(f_sadd(5) == 106 && shared("scripted", "add_at") == pref(hp_sadd), "a script's hook: eax + 100 (106), `at` the program's address");
    check(f_sbyte(0x0305) == 0x1207 && shared("scripted", "ax") == 0x0305, "byte parts: ah = 0x12, al + 1 (0x1207); ax read before");
    check(f_sflags(7) == 1 && f_sflags(3) == 0 && f_sflags(0) == 1, "a flag: zf set while eax is 7");
    check(f_sskip(5) == 9 && f_sskip(1) == 8, "return hk.skip(...): the moved instructions not run");
    const std2_t ss = (std2_t)(void *)f_sstd;
    check(ss(100, 1) == 88 && ss(3, 4) == 7 && ss(100, 9) == 88, "return hk.ret(88, 8) at a stdcall's first instruction: the caller's stack whole");
    // on_load: memory, calls, the store, settings
    check(g_word == -2 && shared("scripted", "r") == 4242 && shared("scripted", "s") == -2, "hk.write32 / read32 (signed too) on the game's memory");
    check(shared("scripted", "bad") == 1 && shared("scripted", "badw") == 1, "a bad address: read nil, write false, no fault");
    check(shared("scripted", "rb") == 1 && shared("scripted", "f") == 15, "read_bytes / write_bytes, readf / writef");
    check(shared("scripted", "cd") == 123 && shared("scripted", "edx") == 0x5a5a, "hk.call cdecl (1, 2, 3): 123, and edx");
    check(shared("scripted", "st") == 7, "hk.call stdcall (10, 3): 7");
    check(shared("scripted", "th") == 1010, "hk.call thiscall (this 1000, 5): 1010");
    check(shared("scripted", "fa") == 50, "hk.call fastcall (6, 7, 8): 50");
    check(shared("scripted", "re") == 1002 && shared("scripted", "inner") == 1, "hk.call of a function with a script's hook: the hook ran inside (1 + 1000 + 1)");
    check(shared("scripted", "code") == 1 && f_code() == 2, "hk.write_code: the program's code changed (2)");
    check(shared("scripted", "seen") == 78, "the shared store: hiraku-pc's value (77) seen by the game script");
    check(shared("scripted", "speed") == 6 && shared("scripted", "nosetting") == 1, "hk.setting: hiraku-pc's value (6); none: nil");
    check(shared("scripted", "moved") == 1, "hk.program, hk.moved, hk.unmoved");
    check(shared("scripted", "store") == 1, "the kept store (requires \"store\"): hk.store_set, then hk.store_get (1)");
    check(shared("loopy", "nomem") == 1, "hk.read32 without game-memory in requires: an error");
    // re-entry 8 deep
    f_rec(0);
    snprintf(what, sizeof what, "a hook reached again through hk.call: 8 deep, then left out (%lld) and said", (long long)shared("scripted", "rec"));
    check(shared("scripted", "rec") == 8 && said("8 deep"), what);
    // x87 and SSE across a script's hook
    fp_probe(g_fp_out);
    int fp_ok = !memcmp(g_fp_out, g_pat, 128) && *(uint16_t *)(g_fp_out + 128) == 0x007f && *(uint32_t *)(g_fp_out + 132) == 0x9fc0;
    double st[3];
    memcpy(st, g_fp_out + 136, 24);
    fp_ok &= st[2] == 1.0 && st[1] > 3.14159 && st[1] < 3.1416 && st[0] > 3.3219 && st[0] < 3.322;
    snprintf(what, sizeof what, "x87 (control word, three values) and SSE (xmm0-7, MXCSR) as they were across a script's float maths (%lld)",
             (long long)shared("scripted", "fp"));
    check(fp_ok && shared("scripted", "fp") > 0, what);
    // two threads
    int bad[2] = {-1, -1};
    HANDLE th[2] = {CreateThread(NULL, 0, st2_thread, &bad[0], 0, NULL), CreateThread(NULL, 0, st2_thread, &bad[1], 0, NULL)};
    WaitForMultipleObjects(2, th, TRUE, INFINITE);
    snprintf(what, sizeof what, "two threads, 20000 calls each through a script's hook: all right (%d, %d wrong), %lld counted by the script", bad[0], bad[1],
             (long long)shared("scripted", "tn"));
    check(!bad[0] && !bad[1] && shared("scripted", "tn") == 40000, what);
    // stops: an error, a budget; the fixed hooks at the same places go on
    check(f_err2(1) == 52, "script 1's hook works (+50)");
    check(f_err(1) == 12, "script 1's hook errs: the fixed hook at the same place adds 10 all the same");
    check(g_m->script_state[1] == HK_PC_SCRIPT_STOPPED && said("made up for the test") && said("stopped"), "... script 1 stopped, said to hiraku-pc");
    check(f_err2(1) == 2 && f_err(1) == 12, "... its hooks do nothing from then on; the fixed hook still adds");
    check(f_loopy(1) == 2, "script 2's hook never ends: stopped by its budget, the game goes on");
    check(g_m->script_state[2] == HK_PC_SCRIPT_STOPPED && said("budget"), "... script 2 stopped (its budget), said");
    f_loopy(1);
    check(g_m->hook_runs_lo[15] == 2, "... the count at its place counts on");
    check(g_m->script_state[0] == HK_PC_SCRIPT_RUNNING, "script 0 runs on");
    // [[find]]s, value patches, settings' whens, actions' calls (stage C)
    check(g_m->find_state[0] == HK_PC_FIND_FOUND && g_m->find_addr[0] == pref(hp_fnd) && g_m->find_state[1] == HK_PC_FIND_NONE,
          "a [[find]] found once (at its function's place), one not found: said in the link");
    check(g_m->hook_state[17] == HK_PC_HOOK_IN && g_m->hook_state[19] == HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_FIND,
          "a hook at a find's place in place; one at a find not found refused");
    check(f_fnd(1) == 0x303a && g_m->hook_runs_lo[17] == 1, "... it runs there; the when = setting hook does nothing at 0");
    g_m->hook_when[18] = 1;
    check(f_fnd(1) == 0x303a + 100, "... the setting at 1 (hiraku-pc's hook_when): its hook adds 100");
    check(g_val == 5, "a value patch: its start value (5) in place");
    check(shared("scripted", "found") == pref(hp_fnd) && shared("scripted", "finds") == 1 && shared("scripted", "find1") == pref(c_cdecl) + 4 &&
              shared("scripted", "nofound") == 1,
          "hk.found (the find's place), hk.find (a pattern's one place, in code no hook covers), a find not found: nil");
    // an action's call, as hiraku-pc hands it (the link's ring), run at the next picture
    g_m->action[0].script = 0, g_m->action[0].down = 1;
    snprintf(g_m->action[0].fn, sizeof g_m->action[0].fn, "on_key");
    g_m->action[1].script = 0, g_m->action[1].down = 0;
    snprintf(g_m->action[1].fn, sizeof g_m->action[1].fn, "on_key");
    g_m->action_seq = 2;
    // on_picture (the cabinet calls it before each picture; here as the cabinet would)
    for (int i = 0; i < 5; i++) f_cnt(i);
    const hk_lua_open_t open = (hk_lua_open_t)(void *)GetProcAddress(GetModuleHandleA("hiraku-lua32.dll"), "hk_lua_open");
    const struct hk_lua_api *api = open ? open(NULL) : NULL;
    if (api) api->picture();
    check(api && shared("scripted", "pics") == 1 && shared("scripted", "cnt") == 5, "on_picture, hk.counter (5)");
    check(shared("scripted", "key_down") == 1 && shared("scripted", "key_up") == 1, "an action's call: on_key(true), then on_key(false), at the picture");
    // the cost of a script's hook (said, not checked)
    {
        LARGE_INTEGER fq, t0, t1, t2;
        QueryPerformanceFrequency(&fq);
        volatile int sink = 0;
        QueryPerformanceCounter(&t0);
        for (int i = 0; i < 100000; i++) sink += f_empty(i);
        QueryPerformanceCounter(&t1);
        for (int i = 0; i < 100000; i++) sink += f_plain(i);
        QueryPerformanceCounter(&t2);
        printf("info  a call with a script's hook (an empty function) %.0f ns, without %.1f ns\n",
               (double)(t1.QuadPart - t0.QuadPart) * 1e9 / (double)fq.QuadPart / 1e5, (double)(t2.QuadPart - t1.QuadPart) * 1e9 / (double)fq.QuadPart / 1e5);
    }
    printf(failed ? "FAILED\n" : "all ok\n");
    return failed != 0;
}
