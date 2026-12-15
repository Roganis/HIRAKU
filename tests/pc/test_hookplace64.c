// SPDX-License-Identifier: GPL-3.0-or-later
// Where a mod's [[hook]] goes in 64-bit code, and its covered instructions moved (runtime/pc/hookplace.h,
// for the 64-bit loader's hooks: runtime/pc64/hooks.c), on a made-up PE32+ image at a 64-bit base:
// x86-64 lengths (REX, rip-relative, a 15-byte instruction), the covered instructions moved elsewhere
// within 2 GB (rip-relative operands, jcc, jmp short and near re-pointed; a call last made a push of its
// 8-byte return address and a jump, direct or through memory, [rsp+d] made up for), refusals (an
// indirect call before the last, call [rsp], a target out of reach, code that ends, a branch into
// them, a function start inside them from the exception directory), and each moved instruction's
// place. Plain C on byte strings: no Windows.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hookplace.h"

static int checks, failed;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) failed++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
    } while (0)

#define BASE 0x180000000ull
enum { SIZE = 0x6000, TEXT = 0x1000, TEXT_END = 0x4000, PDATA = 0x4000, DATA = 0x5000 };
static uint8_t img[SIZE];
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v), put16(p + 2, v >> 16); }
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static int unhex(const char *h, uint8_t *b) {
    int n = 0;
    for (; h[0] && h[1]; h += 2) {
        unsigned v;
        sscanf(h, "%2x", &v);
        b[n++] = (uint8_t)v;
    }
    return n;
}

// a PE32+ image (mapped): .text (int3 everywhere at first), .pdata (no entries but those added), .data
static int g_npdata;
static void image(void) {
    memset(img, 0, sizeof img);
    img[0] = 'M', img[1] = 'Z';
    put32(img + 0x3c, 0x80);
    uint8_t *pe = img + 0x80, *opt = pe + 24;
    memcpy(pe, "PE\0\0", 4);
    put16(pe + 4, 0x8664), put16(pe + 6, 3), put16(pe + 20, 240), put16(pe + 22, 0x2022);
    put16(opt, 0x20b), put32(opt + 24, (uint32_t)BASE), put32(opt + 28, (uint32_t)(BASE >> 32)), put32(opt + 56, SIZE), put32(opt + 108, 16);
    uint8_t *s = opt + 240;
    memcpy(s, ".text", 5), put32(s + 8, TEXT_END - TEXT), put32(s + 12, TEXT), put32(s + 16, TEXT_END - TEXT), put32(s + 36, 0x60000020);
    s += 40;
    memcpy(s, ".pdata", 6), put32(s + 8, DATA - PDATA), put32(s + 12, PDATA), put32(s + 16, DATA - PDATA), put32(s + 36, 0x40000040);
    s += 40;
    memcpy(s, ".data", 5), put32(s + 8, SIZE - DATA), put32(s + 12, DATA), put32(s + 16, SIZE - DATA), put32(s + 36, 0xc0000040);
    memset(img + TEXT, 0xcc, TEXT_END - TEXT);
    g_npdata = 0;
}
// a function's entry in the exception directory (its start and end, as offsets)
static void pdata(uint32_t start, uint32_t end) {
    uint8_t *e = img + PDATA + 12 * g_npdata++;
    put32(e, start), put32(e + 4, end), put32(e + 8, DATA);
    uint8_t *dirs = img + 0x80 + 24 + 112;
    put32(dirs + 3 * 8, PDATA), put32(dirs + 3 * 8 + 4, 12 * (uint32_t)g_npdata);
}
static void code(uint32_t off, const char *hex) { unhex(hex, img + off); }

static struct hk_code open_code(void) {
    struct hk_code c;
    CHECK(hk_code_open(&c, img, BASE));
    return c;
}
static int place(uint32_t off, struct hk_place *p) {
    struct hk_code c = open_code();
    if (hk_place_take(&c, BASE + off, p)) hk_place_check(&c, p, 1);
    return p->why;
}
// the 32-bit offset at out+k, as an address from the instruction ending at `end`
static uint64_t rel_to(const uint8_t *out, size_t k, uint64_t end) { return end + (uint64_t)(int64_t)(int32_t)get32(out + k); }
// the push of a return address: lea rsp, [rsp-8]; mov dword [rsp], lo; mov dword [rsp+4], hi (20 bytes): its address
static int pushes(const uint8_t *out, uint64_t back) {
    return !memcmp(out, "\x48\x8d\x64\x24\xf8\xc7\x04\x24", 8) && get32(out + 8) == (uint32_t)back && !memcmp(out + 12, "\xc7\x44\x24\x04", 4) &&
           get32(out + 16) == (uint32_t)(back >> 32);
}

int main(void) {
    struct hk_place p;
    uint8_t out[160], offs[HK_HOOK_JMP];
    int on;
    const uint64_t TO = BASE + 0x40000000;   // where the moved code goes (1 GB up: within reach)

    // the image itself
    image();
    struct hk_code c = open_code();
    CHECK(c.bits == 64 && c.base == BASE && c.ntext == 1 && c.text[0].lo == TEXT && c.text[0].hi == TEXT_END && !c.pdata);

    // a prologue: mov [rsp+8], rbx (5 bytes, REX.W): as it is, and on after it
    image();
    code(0x1000, "48895c2408" "4883ec20" "c3");
    CHECK(place(0x1000, &p) == 0 && p.covered == 5 && p.n == 1 && p.ins[0].rex == 0x48);
    c = open_code();
    size_t n = hk_place_move_at(&c, &p, TO, out, sizeof out, &on, offs);
    CHECK(n == 5 && on && !memcmp(out, "\x48\x89\x5c\x24\x08", 5) && offs[0] == 0);

    // push rbx; lea rax, [rip+0x1000]: the operand re-pointed to the same place from TO
    image();
    code(0x1000, "53" "488d0500100000" "c3");   // lea's target: 0x1008 + 0x1000 = +0x2008
    CHECK(place(0x1000, &p) == 0 && p.covered == 8 && p.n == 2 && p.ins[1].rip);
    c = open_code();
    n = hk_place_move_at(&c, &p, TO, out, sizeof out, &on, offs);
    CHECK(n == 8 && on && out[0] == 0x53 && !memcmp(out + 1, "\x48\x8d\x05", 3) && rel_to(out, 4, TO + 8) == BASE + 0x2008 && offs[1] == 1);
    // ... a rip-relative store with an immediate after its displacement (mov qword [rip+d], imm32): from its end
    image();
    code(0x1000, "48c705f00f0000" "2a000000" "c3");   // target: 0x100b + 0xff0 = +0x1ffb
    CHECK(place(0x1000, &p) == 0 && p.covered == 11);
    c = open_code();
    n = hk_place_move(&c, &p, TO, out, sizeof out, &on);
    CHECK(n == 11 && rel_to(out, 3, TO + 11) == BASE + 0x1ffb && get32(out + 7) == 42);
    // ... and out of reach (TO 3 GB away): not moved, HK_PLACE_REACH for the logs
    CHECK(hk_place_move(&c, &p, BASE + 0xc0000000ull, out, sizeof out, &on) == 0);
    CHECK(strstr(hk_place_why(HK_PLACE_REACH), "2 GB") != NULL);

    // a call rel32 (the commonest hook: "when the game calls F from here"): its 8-byte return address
    // pushed without touching a register or a flag, then a jump to F
    image();
    code(0x1100, "4883ec28" "e800000000" "4883c428" "c3");   // sub rsp, 0x28; call (its offset below); add rsp, 0x28; ret
    {
        const uint32_t call_at = 0x1104, target = 0x1000;
        put32(img + call_at + 1, (uint32_t)(target - (call_at + 5)));
        code(target, "31c0c3");
        CHECK(place(call_at, &p) == 0 && p.covered == 5 && p.n == 1 && p.ins[0].flow == HK_X86_CALL);
        c = open_code();
        n = hk_place_move(&c, &p, TO, out, sizeof out, &on);
        CHECK(n == 25 && !on && pushes(out, BASE + call_at + 5) && out[20] == 0xe9 && rel_to(out, 21, TO + 25) == BASE + target);
    }

    // test eax, eax; jz short; mov ecx, 1: the short jz made long (0F 84), landing where it did
    image();
    code(0x1000, "85c0" "7410" "b901000000" "c3");
    code(0x1014, "31c0c3");
    CHECK(place(0x1000, &p) == 0 && p.covered == 9 && p.n == 3);
    c = open_code();
    n = hk_place_move_at(&c, &p, TO, out, sizeof out, &on, offs);
    CHECK(n == 13 && on && out[2] == 0x0f && out[3] == 0x84 && rel_to(out, 4, TO + 8) == BASE + 0x1014 && offs[2] == 8);
    // ... a near jcc with REX in front of the next (jnz rel32; mov r8d, 1)
    image();
    code(0x1000, "0f850c000000" "41b801000000" "c3");
    code(0x1012, "c3");
    CHECK(place(0x1000, &p) == 0 && p.covered == 6 && p.n == 1);
    c = open_code();
    n = hk_place_move(&c, &p, TO, out, sizeof out, &on);
    CHECK(n == 6 && on && out[1] == 0x85 && rel_to(out, 2, TO + 6) == BASE + 0x1012);
    // jmp short last (after 4 bytes): made E9, nothing after it
    image();
    code(0x1000, "31c0" "9090" "eb10");
    code(0x1016, "c3");
    CHECK(place(0x1000, &p) == 0 && p.covered == 6);
    c = open_code();
    n = hk_place_move(&c, &p, TO, out, sizeof out, &on);
    CHECK(n == 9 && !on && out[4] == 0xe9 && rel_to(out, 5, TO + 9) == BASE + 0x1016);
    // jmp rel32 at the place itself (a tail jump)
    image();
    code(0x1000, "e9fb0f0000");   // jmp +0x2000
    CHECK(place(0x1000, &p) == 0 && p.covered == 5);
    c = open_code();
    n = hk_place_move(&c, &p, TO, out, sizeof out, &on);
    CHECK(n == 5 && !on && out[0] == 0xe9 && rel_to(out, 1, TO + 5) == BASE + 0x2000);

    // an indirect call last: call [rip+d] (pushed, then jmp [rip+d'] re-pointed); call r11 (jmp r11);
    // call [rsp+8] (its displacement made up for the 8 bytes pushed)
    image();
    code(0x1000, "ff15fa3f0000" "c3");   // call [rip + 0x3ffa] -> [+0x5000]
    CHECK(place(0x1000, &p) == 0 && p.covered == 6);
    c = open_code();
    n = hk_place_move(&c, &p, TO, out, sizeof out, &on);
    CHECK(n == 26 && !on && pushes(out, BASE + 0x1006) && out[20] == 0xff && out[21] == 0x25 && rel_to(out, 22, TO + 26) == BASE + 0x5000);
    image();
    code(0x1000, "9090" "41ffd3" "c3");
    CHECK(place(0x1000, &p) == 0 && p.covered == 5 && p.n == 3);
    c = open_code();
    n = hk_place_move(&c, &p, TO, out, sizeof out, &on);
    CHECK(n == 25 && !on && out[0] == 0x90 && pushes(out + 2, BASE + 0x1005) && !memcmp(out + 22, "\x41\xff\xe3", 3));
    image();
    code(0x1000, "90" "ff542408" "c3");
    CHECK(place(0x1000, &p) == 0 && p.covered == 5);
    c = open_code();
    n = hk_place_move(&c, &p, TO, out, sizeof out, &on);
    CHECK(n == 25 && pushes(out + 1, BASE + 0x1005) && !memcmp(out + 21, "\xff\x64\x24\x10", 4));
    // ... refused: an indirect call before the last (it would return into HIRAKU's code); call [rsp];
    // call rsp
    image();
    code(0x1000, "ffd0" "909090" "c3");
    CHECK(place(0x1000, &p) == HK_PLACE_CALL_MOVE && p.why_at == BASE + 0x1000);
    image();
    code(0x1000, "9090" "ff1424" "c3");
    CHECK(place(0x1000, &p) == HK_PLACE_CALL_MOVE);
    image();
    code(0x1000, "909090" "ffd4" "c3");
    CHECK(place(0x1000, &p) == HK_PLACE_CALL_MOVE);
    // ... but call r12-based memory with a SIB ([r12]: base 4 with REX.B, not rsp) moves
    image();
    code(0x1000, "9090" "41ff1424" "c3");
    CHECK(place(0x1000, &p) == 0);

    // the longest instruction (15 bytes: compilers' padding) and one byte more
    image();
    code(0x1000, "666666666666" "2e0f1f840000000000" "c3");
    CHECK(place(0x1000, &p) == 0 && p.covered == 15 && p.n == 1);
    c = open_code();
    n = hk_place_move(&c, &p, TO, out, sizeof out, &on);
    CHECK(n == 15 && on && !memcmp(out, img + 0x1000, 15));
    image();
    code(0x1000, "66666666666666" "2e0f1f840000000000" "c3");
    CHECK(place(0x1000, &p) == HK_PLACE_UNKNOWN);

    // REX forms: mov rax, [r12] (a SIB), mov r9, imm64 (10 bytes)
    image();
    code(0x1000, "498b0424" "49b98877665544332211" "c3");
    CHECK(place(0x1000, &p) == 0 && p.covered == 14 && p.n == 2 && p.ins[1].len == 10);

    // refused: code that ends before 5 bytes; a loop; a far jump; a branch into the covered bytes from
    // elsewhere; a function start inside them (the exception directory)
    image();
    code(0x1000, "4831c0c3" "909090");
    CHECK(place(0x1000, &p) == HK_PLACE_ENDS);
    image();
    code(0x1000, "e2fe" "909090");
    CHECK(place(0x1000, &p) == HK_PLACE_SHORT_LOOP);
    image();
    code(0x1000, "4831c0" "4831db" "c3");
    code(0x2000, "e9feefffff");   // jmp +0x1003
    CHECK(place(0x1000, &p) == HK_PLACE_BRANCH_IN && p.why_at == BASE + 0x2000);
    {
        // a function's last bytes, then the next function (no ret between: one that never returns): the
        // jump's 5 bytes would run into it
        image();
        code(0x1000, "4883ec28" "90" "90");       // ... nop; nop (no ret: the next function at +0x1006)
        code(0x1006, "4831c0" "4831db" "c3");
        pdata(0x1000, 0x1006);
        pdata(0x1006, 0x100d);
        c = open_code();
        CHECK(c.pdata == PDATA && c.pdata_size == 24);
        CHECK(place(0x1004, &p) == HK_PLACE_POINTER_IN && p.why_at == BASE + PDATA + 12);
        CHECK(place(0x1006, &p) == 0);   // (the function's own start: fine)
    }

    printf("test_hookplace64: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
