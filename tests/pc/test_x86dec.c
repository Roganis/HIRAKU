// SPDX-License-Identifier: GPL-3.0-or-later
// The PC games' hooks: the x86 decoder (runtime/pc/x86dec.h) on hand-written instructions (prefixes,
// ModRM, SIB and displacement forms, immediates, the 0F, 0F 38 and 0F 3A opcodes, x87, VEX, short
// and long jumps, the usual function prologues, and what isn't an instruction), then where a hook
// can go (runtime/pc/hookplace.h) in a made-up program: the instructions its jump covers, moved
// elsewhere with their jumps and calls still landing where they did, and the places refused (an
// instruction not known, code that ends, a loop, a jump or a pointer into the covered bytes, code
// that can't be made out, two hooks overlapping). No game: every byte here is made up.
#include "hookplace.h"
#include "x86dec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;
#define CHECK(c)                                                                       \
    do {                                                                               \
        checks++;                                                                      \
        if (!(c)) failed++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);    \
    } while (0)

// ---- the decoder --------------------------------------------------------------------------------

struct vec {
    const char *hex;   // the instruction's bytes (and a few more after it, as code has)
    int len;           // its length (0: not an instruction)
    int flow;
    int rel;           // its relative offset's size
    const char *what;
};
#define N HK_X86_NEXT
static const struct vec V32[] = {
    // prologues and epilogues
    {"55", 1, N, 0, "push ebp"},
    {"8bec", 2, N, 0, "mov ebp, esp (MSVC)"},
    {"89e5", 2, N, 0, "mov ebp, esp (gcc)"},
    {"8bff", 2, N, 0, "mov edi, edi (hot-patch point)"},
    {"83ec20", 3, N, 0, "sub esp, 0x20"},
    {"81ec00010000", 6, N, 0, "sub esp, 0x100"},
    {"83e4f8", 3, N, 0, "and esp, -8"},
    {"6aff", 2, N, 0, "push -1 (SEH frame)"},
    {"6878563412", 5, N, 0, "push imm32"},
    {"64a100000000", 6, N, 0, "mov eax, fs:[0]"},
    {"a10000001090", 5, N, 0, "mov eax, [abs]"},
    {"a30000001090", 5, N, 0, "mov [abs], eax"},
    {"66a1000000109090", 6, N, 0, "mov ax, [abs] (66 leaves the address 4 bytes)"},
    {"c9", 1, N, 0, "leave"},
    {"5f5e5b", 1, N, 0, "pop edi"},
    {"c3", 1, HK_X86_RET, 0, "ret"},
    {"c20800", 3, HK_X86_RET, 0, "ret 8"},
    {"f3c3", 2, HK_X86_RET, 0, "rep ret"},
    {"c8100000", 4, N, 0, "enter 16, 0"},
    // ModRM, SIB, displacements
    {"89c8", 2, N, 0, "mov eax, ecx"},
    {"8b0424", 3, N, 0, "mov eax, [esp]"},
    {"8b442404", 4, N, 0, "mov eax, [esp+4]"},
    {"8b84240001000090", 7, N, 0, "mov eax, [esp+0x100]"},
    {"8b0578563412", 6, N, 0, "mov eax, [abs]"},
    {"8b048d00100000", 7, N, 0, "mov eax, [ecx*4+0x1000] (SIB, no base)"},
    {"8b4508", 3, N, 0, "mov eax, [ebp+8]"},
    {"8b8500ffffff", 6, N, 0, "mov eax, [ebp-0x100]"},
    {"8b4500", 3, N, 0, "mov eax, [ebp+0]"},
    {"8b04c5f0000000", 7, N, 0, "mov eax, [eax*8+0xf0]"},
    {"8b0c18", 3, N, 0, "mov ecx, [eax+ebx]"},
    {"8d4c2410", 4, N, 0, "lea ecx, [esp+0x10]"},
    {"8d742600", 4, N, 0, "lea esi, [esi+0] (a 4-byte nop)"},
    {"8db42600000000", 7, N, 0, "lea esi, [esi+0] (a 7-byte nop)"},
    // immediates
    {"b878563412", 5, N, 0, "mov eax, imm32"},
    {"b001", 2, N, 0, "mov al, 1"},
    {"66b83412", 4, N, 0, "mov ax, imm16"},
    {"83c410", 3, N, 0, "add esp, 16"},
    {"c744240401000000", 8, N, 0, "mov dword [esp+4], 1"},
    {"c6050000001001", 7, N, 0, "mov byte [abs], 1"},
    {"66c700010090", 5, N, 0, "mov word [eax], 1"},
    {"f6c101", 3, N, 0, "test cl, 1"},
    {"f7c100010000", 6, N, 0, "test ecx, 0x100"},
    {"66f7c10001", 5, N, 0, "test cx, 0x100"},
    {"f7d8", 2, N, 0, "neg eax (F7 /3: no immediate)"},
    {"f6e1", 2, N, 0, "mul cl"},
    {"69c010000000", 6, N, 0, "imul eax, eax, 16"},
    {"6bc010", 3, N, 0, "imul eax, eax, 16 (imm8)"},
    {"c1e004", 3, N, 0, "shl eax, 4"},
    {"d1e8", 2, N, 0, "shr eax, 1"},
    {"a801", 2, N, 0, "test al, 1"},
    {"3d00010000", 5, N, 0, "cmp eax, 0x100"},
    {"663d0001", 4, N, 0, "cmp ax, 0x100"},
    {"cd2e", 2, N, 0, "int 0x2e"},
    // prefixes
    {"6689c8", 3, N, 0, "mov ax, cx"},
    {"f3a5", 2, N, 0, "rep movsd"},
    {"f3ab", 2, N, 0, "rep stosd"},
    {"f00fb10a", 4, N, 0, "lock cmpxchg [edx], ecx"},
    {"f0ff00", 3, N, 0, "lock inc dword [eax]"},
    {"3e8b00", 3, N, 0, "mov eax, ds:[eax]"},
    {"678b07", 3, N, 0, "mov eax, [bx] (16-bit address)"},
    {"678b4602", 4, N, 0, "mov eax, [bp+2]"},
    {"678b063412", 5, N, 0, "mov eax, [0x1234] (16-bit)"},
    {"678b870001", 5, N, 0, "mov eax, [bx+0x100]"},
    // two-byte opcodes
    {"0fb6c0", 3, N, 0, "movzx eax, al"},
    {"0fbf4508", 4, N, 0, "movsx eax, word [ebp+8]"},
    {"0fafc1", 3, N, 0, "imul eax, ecx"},
    {"0f94c0", 3, N, 0, "sete al"},
    {"0f44c1", 3, N, 0, "cmove eax, ecx"},
    {"0f1f4000", 4, N, 0, "nop dword [eax+0]"},
    {"0f1f440000", 5, N, 0, "nop (5)"},
    {"0f1f8000000000", 7, N, 0, "nop (7)"},
    {"660f1f840000000000", 9, N, 0, "nop (9)"},
    {"0f100500000010", 7, N, 0, "movups xmm0, [abs]"},
    {"f30f10442404", 6, N, 0, "movss xmm0, [esp+4]"},
    {"f20f5ec1", 4, N, 0, "divsd xmm0, xmm1"},
    {"660f6fc1", 4, N, 0, "movdqa xmm0, xmm1"},
    {"660f70c11b", 5, N, 0, "pshufd xmm0, xmm1, 0x1b"},
    {"0fc6c11b", 4, N, 0, "shufps xmm0, xmm1, 0x1b"},
    {"660fc4c001", 5, N, 0, "pinsrw xmm0, eax, 1"},
    {"0f31", 2, N, 0, "rdtsc"},
    {"0fa2", 2, N, 0, "cpuid"},
    {"0fbae003", 4, N, 0, "bt eax, 3"},
    {"0fa4c204", 4, N, 0, "shld edx, eax, 4"},
    {"0fc8", 2, N, 0, "bswap eax"},
    {"0fae5c2404", 5, N, 0, "stmxcsr [esp+4]"},
    {"0faef0", 3, N, 0, "mfence"},
    {"0f0d08", 3, N, 0, "prefetchw [eax]"},
    {"0f2002", 3, N, 0, "mov edx, cr0 (ModRM's mod ignored)"},
    {"f30f1efb", 4, N, 0, "endbr32"},
    {"f30fb8c1", 4, N, 0, "popcnt eax, ecx"},
    {"0f0fc19e", 4, N, 0, "pfadd mm0, mm1 (3DNow!)"},
    {"660f78c1020390", 6, N, 0, "extrq xmm1, 2, 3 (two immediates)"},
    // three-byte opcodes
    {"660f3800c1", 5, N, 0, "pshufb xmm0, xmm1"},
    {"660f3a0fc108", 6, N, 0, "palignr xmm0, xmm1, 8"},
    {"660f3a16c001", 6, N, 0, "pextrd eax, xmm0, 1"},
    {"f20f38f1c1", 5, N, 0, "crc32 eax, ecx"},
    {"660f38dcc1", 5, N, 0, "aesenc xmm0, xmm1"},
    // x87
    {"d9ee", 2, N, 0, "fldz"},
    {"dd1c24", 3, N, 0, "fstp qword [esp]"},
    {"d97c240e", 4, N, 0, "fnstcw [esp+0xe]"},
    {"dfe0", 2, N, 0, "fnstsw ax"},
    {"9b", 1, N, 0, "fwait"},
    {"dec9", 2, N, 0, "fmulp st(1)"},
    {"d9c9", 2, N, 0, "fxch st(1)"},
    // VEX
    {"c5f877", 3, N, 0, "vzeroupper"},
    {"c5fc28c1", 4, N, 0, "vmovaps ymm0, ymm1"},
    {"c4e37d18c101", 6, N, 0, "vinsertf128 ymm0, ymm0, xmm1, 1"},
    {"c4e279180500000010", 9, N, 0, "vbroadcastss xmm0, [abs]"},
    {"c5f9700001", 5, N, 0, "vpshufd xmm0, [eax], 1"},
    {"c40090", 2, N, 0, "les eax, [eax] (C4 with a memory operand: not VEX)"},
    // jumps and calls
    {"7405", 2, HK_X86_JCC, 1, "jz short"},
    {"75fe", 2, HK_X86_JCC, 1, "jnz short (to itself)"},
    {"2e7405", 3, HK_X86_JCC, 1, "jz short with a branch hint"},
    {"0f8400010000", 6, HK_X86_JCC, 4, "jz near"},
    {"0f8ffaffffff", 6, HK_X86_JCC, 4, "jg near, back"},
    {"ebfe", 2, HK_X86_JMP, 1, "jmp short"},
    {"e900010000", 5, HK_X86_JMP, 4, "jmp near"},
    {"e800000000", 5, HK_X86_CALL, 4, "call near"},
    {"66e80000", 4, HK_X86_CALL, 2, "call with a 16-bit offset"},
    {"e2fe", 2, HK_X86_LOOP, 1, "loop"},
    {"e302", 2, HK_X86_LOOP, 1, "jecxz"},
    {"c7f800000000", 6, HK_X86_LOOP, 4, "xbegin"},
    {"ffd0", 2, HK_X86_CALL_IND, 0, "call eax"},
    {"ff1500000010", 6, HK_X86_CALL_IND, 0, "call [abs] (an import)"},
    {"ff5004", 3, HK_X86_CALL_IND, 0, "call [eax+4] (a virtual call)"},
    {"ffe0", 2, HK_X86_JMP_IND, 0, "jmp eax"},
    {"ff248500000010", 7, HK_X86_JMP_IND, 0, "jmp [eax*4+table] (a switch)"},
    {"ff2500000010", 6, HK_X86_JMP_IND, 0, "jmp [abs] (an import's thunk)"},
    {"ff18", 2, HK_X86_FAR, 0, "call far [eax]"},
    {"9a000000000000", 7, HK_X86_FAR, 0, "call far ptr"},
    {"ea000000000800", 7, HK_X86_FAR, 0, "jmp far ptr"},
    {"0f34", 2, HK_X86_FAR, 0, "sysenter"},
    {"cc", 1, HK_X86_STOP, 0, "int3"},
    {"f4", 1, HK_X86_STOP, 0, "hlt"},
    {"0f0b", 2, HK_X86_STOP, 0, "ud2"},
    {"cf", 1, HK_X86_RET, 0, "iret"},
    // not instructions (or not ones it knows)
    {"0f04", 0, N, 0, "0F 04"},
    {"0f0a", 0, N, 0, "0F 0A"},
    {"0f24c0", 0, N, 0, "0F 24 (mov tr)"},
    {"0fa6", 0, N, 0, "0F A6"},
    {"0f3850c1", 0, N, 0, "0F 38 50 (not known)"},
    {"0f3aff00", 0, N, 0, "0F 3A FF"},
    {"d6", 0, N, 0, "salc (undefined)"},
    {"62c0", 0, N, 0, "EVEX"},
    {"8fe87800", 0, N, 0, "XOP"},
    {"8dc0", 0, N, 0, "lea with a register"},
    {"ffff", 0, N, 0, "FF /7"},
    {"fed0", 0, N, 0, "FE /2"},
    {"ffe9", 0, N, 0, "jmp far through a register"},
    {"c7c001000000", 6, N, 0, "mov eax, imm32 (C7 /0)"},
    {"c7c801000000", 0, N, 0, "C7 /1"},
    {"0fbac003", 0, N, 0, "0F BA /0"},
    {"0fb2c0", 0, N, 0, "lss with a register"},
    {"ddf8", 0, N, 0, "DD /7 with a register (x87 reserved)"},
    {"ded0", 0, N, 0, "DE /2 with a register (x87 reserved)"},
    {"c5f80a00", 0, N, 0, "VEX 0F 0A"},
    {"66c5f877", 0, N, 0, "66 before VEX"},
    {"6666666666666666666666666666666690", 0, N, 0, "16 bytes"},
};
static const struct vec V64[] = {
    {"55", 1, N, 0, "push rbp"},
    {"4889e5", 3, N, 0, "mov rbp, rsp"},
    {"4883ec28", 4, N, 0, "sub rsp, 0x28"},
    {"4157", 2, N, 0, "push r15"},
    {"488b0500000000", 7, N, 0, "mov rax, [rip+0]"},
    {"48b88877665544332211", 10, N, 0, "mov rax, imm64"},
    {"b878563412", 5, N, 0, "mov eax, imm32"},
    {"48a18877665544332211", 10, N, 0, "mov rax, [abs64]"},
    {"4c8d0c24", 4, N, 0, "lea r9, [rsp]"},
    {"f3480f2ac0", 5, N, 0, "cvtsi2ss xmm0, rax"},
    {"c5f877", 3, N, 0, "vzeroupper"},
    {"e800000000", 5, HK_X86_CALL, 4, "call"},
    {"66e800000000", 6, HK_X86_CALL, 4, "call with 66: 4 bytes of offset in 64-bit code"},
    {"ff1500000000", 6, HK_X86_CALL_IND, 0, "call [rip+0]"},
    {"0f05", 2, HK_X86_FAR, 0, "syscall"},
    {"4863c1", 3, N, 0, "movsxd rax, ecx"},
    {"06", 0, N, 0, "push es (not in 64-bit code)"},
    {"60", 0, N, 0, "pusha"},
    {"9a000000000000", 0, N, 0, "call far ptr"},
    {"62f17c48", 0, N, 0, "EVEX"},
};

static int unhex(const char *h, uint8_t *b) {
    int n = 0;
    for (; h[0] && h[1]; h += 2) {
        unsigned v;
        sscanf(h, "%2x", &v);
        b[n++] = (uint8_t)v;
    }
    return n;
}

static void decoder(const struct vec *v, size_t n, int bits) {
    for (size_t i = 0; i < n; i++) {
        uint8_t b[32] = {0};
        const int k = unhex(v[i].hex, b);
        struct hk_x86 x;
        const int len = hk_x86_decode(b, (size_t)k + (v[i].len ? 8 : 0), bits, &x);   // (bytes after it, as code has)
        checks++;
        if (len != v[i].len || (len && (x.flow != v[i].flow || x.rel_size != v[i].rel))) {
            failed++;
            fprintf(stderr, "%d-bit %s (%s): length %d flow %d offset %d, wanted %d %d %d\n", bits, v[i].hex, v[i].what, len, x.flow, x.rel_size,
                    v[i].len, v[i].flow, v[i].rel);
        }
    }
}

// ---- the places: a made-up program ------------------------------------------------------------

enum { BASE = 0x400000, SIZE = 0x4000, TEXT = 0x1000, TEXT_END = 0x3000, DATA = 0x3000 };
static uint8_t img[SIZE];
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v), put16(p + 2, v >> 16); }
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// a PE32 image (mapped): .text at TEXT (int3 everywhere at first), .data at DATA; no relocation table
static void image(void) {
    memset(img, 0, sizeof img);
    img[0] = 'M', img[1] = 'Z';
    put32(img + 0x3c, 0x80);
    uint8_t *pe = img + 0x80, *opt = pe + 24;
    memcpy(pe, "PE\0\0", 4);
    put16(pe + 4, 0x14c), put16(pe + 6, 2), put16(pe + 20, 224), put16(pe + 22, 0x0102);
    put16(opt, 0x10b), put32(opt + 28, BASE), put32(opt + 56, SIZE), put32(opt + 92, 16);
    uint8_t *s = opt + 224;
    memcpy(s, ".text", 5), put32(s + 8, TEXT_END - TEXT), put32(s + 12, TEXT), put32(s + 16, TEXT_END - TEXT), put32(s + 36, 0x60000020);
    s += 40;
    memcpy(s, ".data", 5), put32(s + 8, SIZE - DATA), put32(s + 12, DATA), put32(s + 16, SIZE - DATA), put32(s + 36, 0xc0000040);
    memset(img + TEXT, 0xcc, TEXT_END - TEXT);
}
// code at an address (hex)
static void code(uint32_t at, const char *hex) { unhex(hex, img + (at - BASE)); }

static struct hk_code open_code(void) {
    struct hk_code c;
    CHECK(hk_code_open(&c, img, BASE));
    return c;
}

// one place, alone: taken and checked; its refusal (0: fits)
static int place(uint32_t at, struct hk_place *p) {
    struct hk_code c = open_code();
    if (hk_place_take(&c, at, p)) hk_place_check(&c, p, 1);
    return p->why;
}

static void places(void) {
    struct hk_place p;
    uint8_t out[128];
    int on;
    // a function's prologue: push ebp; mov ebp, esp; sub esp, 0x10 (6 bytes), moved as it is
    image();
    code(0x401000, "558bec83ec10" "8b4508" "c9c3");
    CHECK(place(0x401000, &p) == 0 && p.covered == 6 && p.n == 3);
    size_t n = hk_place_move(&(struct hk_code){0}, &p, 0x500000, out, sizeof out, &on);
    CHECK(n == 0);   // (a code without bits: nothing)
    struct hk_code c = open_code();
    n = hk_place_move(&c, &p, 0x500000, out, sizeof out, &on);
    CHECK(n == 6 && on && !memcmp(out, "\x55\x8b\xec\x83\xec\x10", 6));
    // the program's own image: the same
    CHECK(c.bits == 32 && c.ntext == 1 && c.text[0].lo == TEXT && c.text[0].hi == TEXT_END && !c.relocs);

    // a call first: made a push of its return address and a jump, so the function returns into the game
    image();
    code(0x401000, "55" "8bec" "c3");
    code(0x401100, "e8fbfeffff" "40" "c3");   // call 0x401000; inc eax; ret
    CHECK(place(0x401100, &p) == 0 && p.covered == 5 && p.n == 1);
    c = open_code();
    n = hk_place_move(&c, &p, 0x500000, out, sizeof out, &on);
    CHECK(n == 10 && !on && out[0] == 0x68 && get32(out + 1) == 0x401105 && out[5] == 0xe9 && 0x50000a + get32(out + 6) == 0x401000);

    // test eax, eax; jz short; mov ecx, 1: the short jz made long, landing where it did
    image();
    code(0x401000, "85c0" "7410" "b901000000" "c3");
    code(0x401014, "31c0c3");
    CHECK(place(0x401000, &p) == 0 && p.covered == 9 && p.n == 3);
    c = open_code();
    n = hk_place_move(&c, &p, 0x500000, out, sizeof out, &on);
    CHECK(n == 13 && on && out[0] == 0x85 && out[2] == 0x0f && out[3] == 0x84 && 0x500008 + get32(out + 4) == 0x401014 &&
          !memcmp(out + 8, "\xb9\x01\x00\x00\x00", 5));
    // ... a near jz, and a jmp short last (no jump back after it)
    image();
    code(0x401000, "85c0" "0f840c000000" "c3");
    code(0x401014, "31c0c3");
    CHECK(place(0x401000, &p) == 0 && p.covered == 8);
    c = open_code();
    n = hk_place_move(&c, &p, 0x500000, out, sizeof out, &on);
    CHECK(n == 8 && on && 0x500008 + get32(out + 4) == 0x401014);
    image();
    code(0x401000, "31c0" "40" "40" "eb10");
    code(0x401016, "c3");
    CHECK(place(0x401000, &p) == 0 && p.covered == 6);
    c = open_code();
    n = hk_place_move(&c, &p, 0x500000, out, sizeof out, &on);
    CHECK(n == 9 && !on && out[4] == 0xe9 && 0x500009 + get32(out + 5) == 0x401016);

    // refused: code that ends before 5 bytes; an instruction not known; a loop among the covered;
    // a jump with a 16-bit offset; not code at all
    image();
    code(0x401000, "40c3" "5555" "55");
    CHECK(place(0x401000, &p) == HK_PLACE_ENDS && p.why_at == 0x401001);
    image();
    code(0x401000, "40" "0f04" "909090");
    CHECK(place(0x401000, &p) == HK_PLACE_UNKNOWN && p.why_at == 0x401001);
    image();
    code(0x401000, "49" "e2fd" "909090");
    CHECK(place(0x401000, &p) == HK_PLACE_SHORT_LOOP);
    image();
    code(0x401000, "66e90000" "9090");
    CHECK(place(0x401000, &p) == HK_PLACE_REL16);
    image();
    CHECK(place(0x403010, &p) == HK_PLACE_NOT_CODE);
    CHECK(place(0x300000, &p) == HK_PLACE_NOT_CODE);

    // a loop's own branch back into the covered bytes (after them in the code: found walking on)
    image();
    code(0x401000, "4041424344" "45" "75fa" "c3");   // inc x6; jnz 0x401002
    CHECK(place(0x401000, &p) == HK_PLACE_BRANCH_IN && p.why_at == 0x401006);
    // ... the same to the first covered byte: fine (it runs the hook again, as the instruction it was)
    image();
    code(0x401000, "4041424344" "45" "75f8" "c3");   // jnz 0x401000
    CHECK(place(0x401000, &p) == 0);
    // a covered jump into the covered bytes
    image();
    code(0x401000, "40" "7400" "414243");   // jz 0x401003
    CHECK(place(0x401000, &p) == HK_PLACE_BRANCH_IN && p.why_at == 0x401001);
    // a long jump from far away into them, and a call
    image();
    code(0x401000, "4041424344c3");
    code(0x402000, "e9fdefffff");   // jmp 0x401002
    CHECK(place(0x401000, &p) == HK_PLACE_BRANCH_IN && p.why_at == 0x402000);
    image();
    code(0x401000, "4041424344c3");
    code(0x402000, "0f85fcefffff");   // jnz 0x401002
    CHECK(place(0x401000, &p) == HK_PLACE_BRANCH_IN && p.why_at == 0x402000);
    // a short jump from before it, in the same function (found decoding from the function's start,
    // after its int3 padding)
    image();
    code(0x400ff0, "cc");
    code(0x401000, "55" "8bec" "85c0" "7404" "33c0" "4041424344" "c9c3");   // jz 0x40100b: inside the place at 0x401009
    CHECK(place(0x401009, &p) == HK_PLACE_BRANCH_IN && p.why_at == 0x401005);
    // ... and one that jumps past it: fine
    image();
    code(0x401000, "55" "8bec" "85c0" "7407" "33c0" "4041424344" "c9c3");   // jz 0x401010
    CHECK(place(0x401009, &p) == 0);
    // an address in the program (a table's) pointing inside the covered bytes
    image();
    code(0x401000, "4041424344c3");
    put32(img + DATA + 0x10, 0x401003);
    CHECK(place(0x401000, &p) == HK_PLACE_POINTER_IN && p.why_at == 0x403010);
    // ... pointing at the first byte: fine
    put32(img + DATA + 0x10, 0x401000);
    CHECK(place(0x401000, &p) == 0);
    // code before it that can't be made out, with a byte there that could be a short jump into it
    image();
    for (uint32_t a = 0x401000; a < 0x401100; a++) img[a - BASE] = 0x0f, img[a - BASE + 1] = 0x04, a++;   // (no instruction)
    code(0x401100, "4041424344c3");
    code(0x4010f0, "eb11");   // could be jmp short 0x401103
    CHECK(place(0x401100, &p) == HK_PLACE_UNSURE && p.why_at == 0x4010f0);
    // ... and without that byte: fine (any short jump into it would be such a byte)
    code(0x4010f0, "0f04");
    CHECK(place(0x401100, &p) == 0);

    // several places: one overlapping one before it refused, the same address twice is one place,
    // one in place already wins over one before it in the list
    image();
    code(0x401000, "404142434445464748494a4b" "c3");
    struct hk_place ps[4];
    c = open_code();
    CHECK(hk_place_take(&c, 0x401000, &ps[0]) && hk_place_take(&c, 0x401002, &ps[1]) && hk_place_take(&c, 0x401000, &ps[2]) &&
          hk_place_take(&c, 0x401006, &ps[3]));
    hk_place_check(&c, ps, 4);
    CHECK(ps[0].why == 0 && ps[1].why == HK_PLACE_OVERLAP_HOOK && ps[1].why_at == 0x401000 && ps[2].why == 0 && ps[3].why == 0);
    CHECK(hk_place_take(&c, 0x401000, &ps[0]) && hk_place_take(&c, 0x401003, &ps[1]));
    ps[1].done = 1;
    hk_place_check(&c, ps, 2);
    CHECK(ps[0].why == HK_PLACE_OVERLAP_HOOK && ps[1].why == 0);
    // a covered short jump in one place into another's covered bytes
    image();
    code(0x401000, "4041" "740c" "4243" "c3");   // jz short 0x401010
    code(0x40100e, "4546474849" "c3");       // the place at 0x40100e covers 0x40100e..0x401012
    CHECK(hk_place_take(&c, 0x401000, &ps[0]) && hk_place_take(&c, 0x40100e, &ps[1]));
    c = open_code();
    hk_place_check(&c, ps, 2);
    CHECK(ps[0].why == 0 && ps[1].why == HK_PLACE_BRANCH_IN && ps[1].why_at == 0x401002);
    // ... the other way round when the one it lands in is in place already: the new one refused
    CHECK(hk_place_take(&c, 0x401000, &ps[0]) && hk_place_take(&c, 0x40100e, &ps[1]));
    ps[1].done = 1;
    hk_place_check(&c, ps, 2);
    CHECK(ps[0].why == HK_PLACE_BRANCH_IN && ps[0].why_at == 0x401002 && ps[1].why == 0);
    // 64-bit code (its own test since 2026-12-07: tests/pc/test_hookplace64.c); code of neither width: refused
    CHECK(hk_place_take(&(struct hk_code){.map = img, .base = BASE, .size = SIZE, .bits = 16, .text = {{TEXT, TEXT_END}}, .ntext = 1}, 0x401000, &p) == 0 &&
          p.why == HK_PLACE_NOT_YET);
}

// [[find]]: a pattern's places in the made-up program
static void finds(void) {
    uint8_t b[64], m[64];
    CHECK(hk_find_pattern("84 c0 ?? 7f", b, m, sizeof b) == 4 && b[0] == 0x84 && m[2] == 0 && b[3] == 0x7f && m[3] == 0xff);
    CHECK(hk_find_pattern("?? c0", b, m, sizeof b) == 0);   // (the first byte known)
    CHECK(hk_find_pattern("84 c", b, m, sizeof b) == 0 && hk_find_pattern("84 zz", b, m, sizeof b) == 0);
    image();
    code(0x401000, "558bece81000000085c07405c9c3");   // push ebp; mov ebp, esp; call +0x10; test eax, eax; jz +5; leave; ret
    code(0x401100, "558bece81000000085c07499c9c3");
    put32(img + DATA + 0x20, 0x401100);
    struct hk_code c = open_code();
    uint64_t at = 0;
    int count = 0;
    size_t n = hk_find_pattern("85 c0 74 05", b, m, sizeof b);
    CHECK(hk_find_run(&c, b, m, n, 0, 0, 0, 0, 0, &at, &count) == HK_FIND_OK && at == 0x401008 && count == 1);
    n = hk_find_pattern("55 8b ec e8", b, m, sizeof b);
    CHECK(hk_find_run(&c, b, m, n, 0, 0, 0, 0, 0, &at, &count) == HK_FIND_MANY && count == 2);
    CHECK(hk_find_run(&c, b, m, n, 0, 0, 2, 0, 0, &at, &count) == HK_FIND_OK && at == 0x401100);
    CHECK(hk_find_run(&c, b, m, n, 0, 0, 3, 0, 0, &at, &count) == HK_FIND_NONE && count == 2);
    CHECK(hk_find_run(&c, b, m, n, 0x401080, 0x402000, 0, 0, 0, &at, &count) == HK_FIND_OK && at == 0x401100);   // (from, to)
    CHECK(hk_find_run(&c, b, m, n, 0, 0, 1, 3, 1, &at, &count) == HK_FIND_OK && at == 0x401003 + 5 + 0x10);      // read = "call"
    CHECK(hk_find_run(&c, b, m, n, 0, 0, 1, 1, 1, &at, &count) == HK_FIND_READ);                                  // (no call there)
    n = hk_find_pattern("00 11 40 00", b, m, sizeof b);
    CHECK(hk_find_run(&c, b, m, n, 0x403000, 0x404000, 0, 0, 2, &at, &count) == HK_FIND_OK && at == 0x401100);   // read = "u32"
    n = hk_find_pattern("de ad be ef", b, m, sizeof b);
    CHECK(hk_find_run(&c, b, m, n, 0, 0, 0, 0, 0, &at, &count) == HK_FIND_NONE && count == 0);
}

int main(void) {
    decoder(V32, sizeof V32 / sizeof *V32, 32);
    decoder(V64, sizeof V64 / sizeof *V64, 64);
    // a relative jump's target, and a cut-short instruction
    {
        struct hk_x86 x;
        const uint8_t call[] = {0xe8, 0xfb, 0xff, 0xff, 0xff}, back[] = {0xeb, 0x80}, cut[] = {0xe8, 0, 0};
        CHECK(hk_x86_decode(call, 5, 32, &x) == 5 && hk_x86_target(&x, call, 0x1000) == 0x1000);
        CHECK(hk_x86_decode(back, 2, 32, &x) == 2 && hk_x86_target(&x, back, 0x2000) == 0x2000 + 2 - 128);
        CHECK(hk_x86_decode(cut, 3, 32, &x) == 0);
        const uint8_t sib[] = {0x8b, 0x04, 0x8d, 0, 0x10, 0, 0};
        CHECK(hk_x86_decode(sib, sizeof sib, 32, &x) == 7 && x.modrm_at == 1 && x.disp_at == 3 && x.disp_size == 4);
        const uint8_t imm[] = {0xc7, 0x44, 0x24, 0x04, 1, 0, 0, 0};
        CHECK(hk_x86_decode(imm, sizeof imm, 32, &x) == 8 && x.disp_at == 3 && x.disp_size == 1 && x.imm_at == 4 && x.imm_size == 4);
        const uint8_t rip[] = {0x48, 0x8b, 0x05, 0, 0, 0, 0};
        CHECK(hk_x86_decode(rip, sizeof rip, 64, &x) == 7 && x.rip && x.rex == 0x48);
    }
    places();
    finds();
    printf("test_x86dec: %d checks, %d failed (%zu 32-bit and %zu 64-bit instructions)\n", checks, failed, sizeof V32 / sizeof *V32,
           sizeof V64 / sizeof *V64);
    return failed != 0;
}
