// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit PC loader's [[text]]s (runtime/pc/textplan.h) on a made-up PE32+ module: strings in
// place when they fit their room (the zero padding to the next 8 bytes, never over a place something
// points at), moved when longer with every reference found (the relocation table's pointers, a
// movabs's included; rip-relative lea operands), and refused when a reference can't be made out for
// sure (none found, one into the string's middle, code bytes that may be one from another start,
// a ref that doesn't address it); refs listed by the mod; two places with and without every; then
// the loader's list. No game: every byte here is made up.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "pc/textplan.h"

using namespace hk::pc;

static int failed = 0;
#define CHECK(ok, ...) do { printf("%s", (ok) ? "ok    " : "FAIL  "); printf(__VA_ARGS__); printf("\n"); failed += !(ok); } while (0)

static const uint64_t BASE = 0x180000000ull;
static const uint32_t TEXT = 0x1000, RDATA = 0x2000, RELOC = 0x3000;
static const uint32_t F_TEXT = 0x400, F_RDATA = 0x600, F_RELOC = 0xa00, F_END = 0xb00;

static void put16(std::string &f, size_t at, uint32_t v) { f[at] = (char)v, f[at + 1] = (char)(v >> 8); }
static void put32(std::string &f, size_t at, uint32_t v) { put16(f, at, v), put16(f, at + 2, v >> 16); }
static void put64(std::string &f, size_t at, uint64_t v) { put32(f, at, (uint32_t)v), put32(f, at + 4, (uint32_t)(v >> 32)); }
static void wstr(std::string &f, uint32_t rva, const char *s) {   // an ASCII text as UTF-16 in .rdata
    for (size_t i = 0; s[i]; i++) put16(f, F_RDATA + (rva - RDATA) + 2 * i, (unsigned char)s[i]);
}
static std::vector<uint8_t> w(const char *s) {
    std::vector<uint8_t> v;
    for (size_t i = 0; s[i]; i++) v.push_back((uint8_t)s[i]), v.push_back(0);
    return v;
}
// lea REG, [rip + target] at rva (3 bytes of opcode)
static void lea(std::string &f, uint32_t rva, const char *op, uint32_t target) {
    for (int k = 0; k < 3; k++) f[F_TEXT + (rva - TEXT) + k] = op[k];
    put32(f, F_TEXT + (rva - TEXT) + 3, target - (rva + 7));
}

static std::string module() {
    std::string f(F_END, '\0');
    f[0] = 'M', f[1] = 'Z';
    put32(f, 0x3c, 0x80);
    memcpy(&f[0x80], "PE\0\0", 4);
    put16(f, 0x84, 0x8664);
    put16(f, 0x86, 3);         // sections
    put16(f, 0x94, 0xf0);      // optional header's size
    put16(f, 0x96, 0x2022);    // a DLL
    const size_t opt = 0x98;
    put16(f, opt, 0x20b);
    put64(f, opt + 24, BASE);
    put32(f, opt + 32, 0x1000), put32(f, opt + 36, 0x200);
    put32(f, opt + 56, 0x4000);   // SizeOfImage
    put32(f, opt + 60, 0x400);
    put32(f, opt + 108, 16);
    put32(f, opt + 112 + 5 * 8, RELOC), put32(f, opt + 112 + 5 * 8 + 4, 28);
    const struct { const char *name; uint32_t va, size, raw, ch; } sec[] = {
        {".text", TEXT, 0x200, F_TEXT, 0x60000020}, {".rdata", RDATA, 0x400, F_RDATA, 0x40000040}, {".reloc", RELOC, 0x100, F_RELOC, 0x42000040}};
    for (int k = 0; k < 3; k++) {
        const size_t h = opt + 0xf0 + 40 * (size_t)k;
        memcpy(&f[h], sec[k].name, strlen(sec[k].name));
        put32(f, h + 8, sec[k].size), put32(f, h + 12, sec[k].va), put32(f, h + 16, sec[k].size), put32(f, h + 20, sec[k].raw), put32(f, h + 36, sec[k].ch);
    }
    // .rdata: a table of three pointers, then the strings
    put64(f, F_RDATA + 0x00, BASE + 0x2100);   // Hello
    put64(f, F_RDATA + 0x08, BASE + 0x2120);   // World
    put64(f, F_RDATA + 0x10, BASE + 0x2180);   // Middle
    wstr(f, 0x2100, "Hello");                  // zeros to 0x2110: room 16
    wstr(f, 0x2120, "World");                  // then "X" right after its zero: room 12
    wstr(f, 0x212c, "X");
    wstr(f, 0x2140, "Again");                  // two leas and a movabs
    wstr(f, 0x2160, "Lonely");                 // nothing uses it
    wstr(f, 0x2180, "Middle");                 // a pointer, and a lea at its third letter
    memcpy(&f[F_RDATA + 0x1a0], "ABC", 3);     // a narrow one
    wstr(f, 0x21c0, "Twice");
    wstr(f, 0x21e0, "Twice");
    wstr(f, 0x2200, "Doubt");                  // a lea, and code bytes that could be another
    wstr(f, 0x2222, "Cut");                    // room to 0x2230, cut by a lea at 0x222c
    // .text
    std::string &t = f;
    memset(&t[F_TEXT], 0xcc, 0x200);
    lea(t, 0x1000, "\x48\x8d\x0d", 0x2120);   // lea rcx, World
    lea(t, 0x1007, "\x48\x8d\x15", 0x2140);   // lea rdx, Again
    lea(t, 0x100e, "\x4c\x8d\x05", 0x2140);   // lea r8, Again
    lea(t, 0x1015, "\x48\x8d\x05", 0x2184);   // lea rax, Middle + 4
    lea(t, 0x101c, "\x48\x8d\x05", 0x2200);   // lea rax, Doubt
    // mov eax, imm32 whose bytes are a lea rax, [rip + Doubt] from one byte on (48 8d 05 + disp)
    t[F_TEXT + 0x23] = (char)0xb8;
    lea(t, 0x1024, "\x48\x8d\x05", 0x2200);
    t[F_TEXT + 0x2b] = (char)0xc3;
    lea(t, 0x1030, "\x48\x8d\x05", 0x222c);   // lea rax, an empty string after Cut
    t[F_TEXT + 0x37] = (char)0xc3;
    t[F_TEXT + 0x40] = 0x48, t[F_TEXT + 0x41] = (char)0xb8;   // movabs rax, Again
    put64(t, F_TEXT + 0x42, BASE + 0x2140);
    t[F_TEXT + 0x4a] = (char)0xc3;
    // .reloc: 0x1042 (the movabs), 0x2000, 0x2008, 0x2010
    put32(f, F_RELOC, TEXT), put32(f, F_RELOC + 4, 12), put16(f, F_RELOC + 8, 0xa000 | 0x042);
    put32(f, F_RELOC + 12, RDATA), put32(f, F_RELOC + 16, 16);
    put16(f, F_RELOC + 20, 0xa000), put16(f, F_RELOC + 22, 0xa008), put16(f, F_RELOC + 24, 0xa010);
    return f;
}

static hk::mods::TextPatch text(const char *find, const char *replace, bool every = false) {
    hk::mods::TextPatch t;
    t.mod = "test", t.line = "mod.toml:1", t.label = find, t.unit = 2;
    t.find = w(find), t.replace = w(replace), t.every = every;
    return t;
}
static const TextMove *move_at(const TextPlan &p, uint32_t rva) {
    for (const TextMove &m : p.moves)
        if (m.rva == rva) return &m;
    return nullptr;
}
static bool said(const TextPlan &p, const char *what) {
    for (const std::string &s : p.said)
        if (s.find(what) != std::string::npos) return true;
    return false;
}
static void show(const TextPlan &p) {
    for (const std::string &s : p.said) printf("      %s\n", s.c_str());
}

int main() {
    const std::string file = module();
    PeFile pe;
    CHECK(pe.open(file) && pe.pe64 && pe.base == BASE && pe.size == 0x4000 && pe.sections.size() == 3, "the made-up module reads as PE32+");
    CHECK(pe.ptr_fields == std::vector<uint32_t>({0x1042, 0x2000, 0x2008, 0x2010}), "its four relocated 8-byte fields");
    uint32_t r = 0;
    CHECK(pe.rva_of(0x2100, r) && r == 0x2100 && pe.rva_of(BASE + 0x2100, r) && r == 0x2100 && !pe.rva_of(BASE + 0x5000, r),
          "addresses as offsets or at the preferred base");

    // in place: fits the padding after it
    TextPlan p = plan_texts(pe, {text("Hello", "Bonjour")}, "game.dll");
    show(p);
    CHECK(p.patches.size() == 1 && p.moves.empty() && p.patches[0].address == 0x2100 && p.patches[0].module == "game.dll" && p.patches[0].once,
          "Hello -> Bonjour (7 letters) in place");
    CHECK(!p.patches.empty() && p.patches[0].original.size() == 16 && p.patches[0].replace.size() == 16 && p.patches[0].replace[14] == 0 &&
              p.patches[0].replace[0] == 'B',
          "... its 16 bytes of room, the zero kept");
    // longer than its room: moved (a pointer, a lea)
    p = plan_texts(pe, {text("World", "Worlds!")}, "game.dll");
    show(p);
    const TextMove *m = move_at(p, 0x2120);
    CHECK(p.patches.empty() && m && m->ptrs == std::vector<uint32_t>({0x2008}) && m->rips.size() == 1 && m->rips[0].field == 0x1003 &&
              m->rips[0].end == 0x1007,
          "World -> Worlds! moved: the table's pointer and the lea");
    std::vector<uint8_t> world = w("World");
    world.push_back(0), world.push_back(0);
    CHECK(m && m->original == world && m->replace.size() == 16,
          "... the bytes expected there and the replacement with its zero");
    // two leas and a movabs's relocated operand
    p = plan_texts(pe, {text("Again", "Encore une fois")}, "game.dll");
    show(p);
    m = move_at(p, 0x2140);
    CHECK(m && m->ptrs == std::vector<uint32_t>({0x1042}) && m->rips.size() == 2, "Again moved: the movabs and both leas");
    // refused
    p = plan_texts(pe, {text("Lonely", "Tout seul")}, "game.dll");
    show(p);
    CHECK(p.moves.empty() && p.patches.empty() && said(p, "no reference to it was found"), "Lonely: nothing uses it, refused");
    p = plan_texts(pe, {text("Middle", "Au milieu")}, "game.dll");
    show(p);
    CHECK(p.moves.empty() && said(p, "uses its middle"), "Middle: a lea into its middle, refused");
    p = plan_texts(pe, {text("Doubt", "Peut-etre")}, "game.dll");
    show(p);
    CHECK(p.moves.empty() && said(p, "may use it too"), "Doubt: code bytes that decode as a lea from another start, refused");
    // ... unless the mod lists its references
    hk::mods::TextPatch t = text("Doubt", "Peut-etre");
    t.refs = {BASE + 0x101c};
    p = plan_texts(pe, {t}, "game.dll");
    show(p);
    m = move_at(p, 0x2200);
    CHECK(m && m->rips.size() == 1 && m->rips[0].field == 0x101f && m->ptrs.empty(), "Doubt with refs = [the lea]: moved");
    t.refs = {0x1007};
    p = plan_texts(pe, {t}, "game.dll");
    show(p);
    CHECK(p.moves.empty() && said(p, "doesn't address it"), "a ref that addresses another string: refused");
    t.refs = {0x1023};
    p = plan_texts(pe, {t}, "game.dll");
    CHECK(p.moves.empty() && said(p, "isn't an instruction with a rip-relative operand"), "a ref that isn't a rip operand: refused");
    // a room cut short by a place the code points at (the empty string after it)
    p = plan_texts(pe, {text("Cut", "Cutss")}, "game.dll");
    show(p);
    CHECK(p.patches.empty() && p.moves.empty() && said(p, "has room for 8 bytes"), "Cut -> Cutss: its room ends where a lea points");
    p = plan_texts(pe, {text("Cut", "Cu")}, "game.dll");
    CHECK(p.patches.size() == 1 && p.patches[0].original.size() == 8, "Cut -> Cu: in place");
    // two places
    p = plan_texts(pe, {text("Twice", "Deux")}, "game.dll");
    CHECK(p.patches.empty() && said(p, "found in 2 places"), "Twice without every: refused");
    p = plan_texts(pe, {text("Twice", "Deux", true)}, "game.dll");
    CHECK(p.patches.size() == 2, "Twice with every: both");
    // from/to (preferred-base addresses) narrow it
    t = text("Twice", "Deux");
    t.from = BASE + 0x21d0, t.to = BASE + 0x2200;
    p = plan_texts(pe, {t}, "game.dll");
    CHECK(p.patches.size() == 1 && p.patches[0].address == 0x21e0, "Twice from/to: the second one");
    // not there
    p = plan_texts(pe, {text("Absent", "x")}, "game.dll");
    CHECK(p.patches.empty() && said(p, "isn't in game.dll"), "a text that isn't there: said");
    // narrow (Shift-JIS bytes)
    hk::mods::TextPatch n;
    n.mod = "test", n.line = "mod.toml:2", n.label = "ABC";
    n.find = {'A', 'B', 'C'}, n.replace = {'A', 'B', 'C', 'D', 'E'};
    p = plan_texts(pe, {n}, "game.dll");
    CHECK(p.patches.size() == 1 && p.patches[0].address == 0x21a0 && p.patches[0].original.size() == 6, "a narrow text in place");
    // two mods at one place: the first in the list (the last in mods' order) wins
    hk::mods::TextPatch a = text("Hello", "Salut"), b = text("Hello", "Ciao");
    a.mod = "second", b.mod = "first";
    p = plan_texts(pe, {a, b}, "game.dll");
    CHECK(p.patches.size() == 1 && p.patches[0].mod == "first", "two mods' texts at one place: the first mod's");
    // the loader's list
    p = plan_texts(pe, {text("World", "Worlds!")}, "game.dll");
    const std::string list = move_list(p.moves);
    CHECK(list == "move game.dll 2120 57006f0072006c0064000000 57006f0072006c006400730021000000\nptr 2008\nrip 1003 1007\nend\n",
          "the loader's list: %s", list.c_str());

    printf(failed ? "%d FAILED\n" : "all passed\n", failed);
    return failed ? 1 : 0;
}
