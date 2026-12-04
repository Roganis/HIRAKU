// SPDX-License-Identifier: GPL-3.0-or-later
// An x86 instruction's length and parts (x86dec.h), from Intel's and AMD's opcode maps: the one-byte
// and two-byte (0F) opcodes, the three-byte ones (0F 38, 0F 3A) that compilers emit (SSSE3 to
// SSE4.2, AES, SHA, CRC32, MOVBE), x87, MMX, 3DNow!, VEX (AVX, AVX2, FMA). Not EVEX (AVX-512) nor
// XOP: 0, as an opcode it doesn't know.
#include "x86dec.h"

#include <string.h>

enum {
    MR = 0x001,    // a ModRM byte (then a SIB byte and a displacement, as its mod and r/m say)
    I8 = 0x002,    // a one-byte immediate
    I16 = 0x004,   // a two-byte immediate (enter: I16 | I8)
    IZ = 0x008,    // a four-byte immediate (two with 66)
    IP = 0x010,    // a far pointer: offset and segment, six bytes (four with 66)
    RL = 0x020,    // the immediate is a jump's or call's offset from the instruction's end
    GT = 0x040,    // F6, F7: an immediate for /0 and /1 (test) only
    BD = 0x080,    // not a valid instruction
    N64 = 0x100,   // not valid in 64-bit code
    PF = 0x200,    // a prefix: taken before the tables are looked at
    SP = 0x400,    // more said in the code below
    RG = 0x800,    // ModRM names registers whatever its mod (0F 20-23: mov to and from CRn and DRn)
};

#define R4(a) a, a, a, a
#define R8(a) R4(a), R4(a)
#define R16(a) R8(a), R8(a)

// one-byte opcodes
static const uint16_t ONE[256] = {
    // 00: add, or, push/pop es, cs; 0F the two-byte opcodes
    MR, MR, MR, MR, I8, IZ, N64, N64, MR, MR, MR, MR, I8, IZ, N64, SP,
    // 10: adc, sbb, push/pop ss, ds
    MR, MR, MR, MR, I8, IZ, N64, N64, MR, MR, MR, MR, I8, IZ, N64, N64,
    // 20: and, es:, daa, sub, cs:, das
    MR, MR, MR, MR, I8, IZ, PF, N64, MR, MR, MR, MR, I8, IZ, PF, N64,
    // 30: xor, ss:, aaa, cmp, ds:, aas
    MR, MR, MR, MR, I8, IZ, PF, N64, MR, MR, MR, MR, I8, IZ, PF, N64,
    // 40: inc, dec (REX in 64-bit code: taken as prefixes)
    R16(0),
    // 50: push, pop
    R16(0),
    // 60: pusha, popa, bound (EVEX), arpl (movsxd), fs:, gs:, 66, 67, push imm, imul, push imm8, imul, ins, outs
    N64, N64, MR | SP | N64, MR, PF, PF, PF, PF, IZ, MR | IZ, I8, MR | I8, 0, 0, 0, 0,
    // 70: jcc short
    R16(RL | I8),
    // 80: the arithmetic group with an immediate, test, xchg, mov, mov sreg, lea, pop r/m (XOP)
    MR | I8, MR | IZ, MR | I8 | N64, MR | I8, MR, MR, MR, MR, MR, MR, MR, MR, MR, MR | SP, MR, MR | SP,
    // 90: nop, xchg, cbw, cwd, call far, wait, pushf, popf, sahf, lahf
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, IP | N64, 0, 0, 0, 0, 0,
    // A0: mov al/eax <-> [address], movs, cmps, test imm, stos, lods, scas
    SP, SP, SP, SP, 0, 0, 0, 0, I8, IZ, 0, 0, 0, 0, 0, 0,
    // B0: mov reg8, imm8; mov reg, imm
    R8(I8), R8(IZ),
    // C0: shifts by imm8, ret n, ret, les/lds (VEX), mov r/m imm, enter, leave, retf n, retf, int3, int n, into, iret
    MR | I8, MR | I8, I16, 0, MR | SP, MR | SP, MR | I8 | SP, MR | IZ | SP, I16 | I8, 0, I16, 0, 0, I8, N64, 0,
    // D0: shifts by 1 and cl, aam, aad, salc (undefined), xlat, x87
    MR, MR, MR, MR, I8 | N64, I8 | N64, BD, 0, R8(MR),
    // E0: loopne, loope, loop, jecxz, in, out, call, jmp, jmp far, jmp short, in, out
    RL | I8, RL | I8, RL | I8, RL | I8, I8, I8, I8, I8, RL | IZ, RL | IZ, IP | N64, RL | I8, 0, 0, 0, 0,
    // F0: lock, int1, repne, rep, hlt, cmc, test/not/neg/mul/div, clc..std, inc/dec r/m8, the FF group
    PF, 0, PF, PF, 0, 0, MR | GT | SP, MR | GT | SP, 0, 0, 0, 0, 0, 0, MR | SP, MR | SP,
};

// two-byte opcodes (0F xx)
static const uint16_t TWO[256] = {
    // 00: sldt.., lgdt.., lar, lsl, -, syscall, clts, sysret, invd, wbinvd, -, ud2, -, prefetch, femms, 3DNow!
    MR, MR, MR, MR, BD, 0, 0, 0, 0, 0, BD, 0, BD, MR, 0, MR | I8,
    // 10: SSE moves, prefetch and hint nops (endbr)
    R16(MR),
    // 20: mov cr/dr, -, SSE
    MR | RG, MR | RG, MR | RG, MR | RG, BD, BD, BD, BD, R8(MR),
    // 30: wrmsr, rdtsc, rdmsr, rdpmc, sysenter, sysexit, -, getsec, 38 (three bytes), -, 3A (three bytes), -
    0, 0, 0, 0, 0, 0, BD, 0, SP, BD, SP, BD, BD, BD, BD, BD,
    // 40: cmovcc; 50, 60: SSE, MMX
    R16(MR), R16(MR), R16(MR),
    // 70: pshuf.., shifts by imm8, pcmpeq, emms, vmread (extrq), vmwrite (insertq), -, -, SSE
    MR | I8, MR | I8, MR | I8, MR | I8, MR, MR, MR, 0, MR | SP, MR, BD, BD, MR, MR, MR, MR,
    // 80: jcc
    R16(RL | IZ),
    // 90: setcc
    R16(MR),
    // A0: push/pop fs, cpuid, bt, shld, -, -, push/pop gs, rsm, bts, shrd, the AE group, imul
    0, 0, 0, MR, MR | I8, MR, BD, BD, 0, 0, 0, MR, MR | I8, MR, MR, MR,
    // B0: cmpxchg, lss, btr, lfs, lgs, movzx, popcnt, ud1, the bt group with imm8, btc, bsf, bsr, movsx
    MR, MR, MR, MR, MR, MR, MR, MR, MR, MR, MR | I8 | SP, MR, MR, MR, MR, MR,
    // C0: xadd, cmpps, movnti, pinsrw, pextrw, shufps, the C7 group, bswap
    MR, MR, MR | I8, MR, MR | I8, MR | I8, MR | I8, MR, R8(0),
    // D0..F0: MMX and SSE (FF: ud0)
    R16(MR), R16(MR), R16(MR),
};

// The three-byte opcodes it knows (0F 38 xx, 0F 3A xx): bits by opcode
static int known3(int map, unsigned op) {
    static const struct { uint8_t lo, hi; } M38[] = {
        {0x00, 0x0b}, {0x10, 0x10}, {0x14, 0x15}, {0x17, 0x17}, {0x1c, 0x1e}, {0x20, 0x25}, {0x28, 0x2b},
        {0x30, 0x35}, {0x37, 0x41}, {0x80, 0x82}, {0xc8, 0xcd}, {0xcf, 0xcf}, {0xdb, 0xdf}, {0xf0, 0xf1},
        {0xf5, 0xf6}, {0xf8, 0xf9},
    };
    static const struct { uint8_t lo, hi; } M3A[] = {
        {0x08, 0x0f}, {0x14, 0x17}, {0x20, 0x22}, {0x40, 0x42}, {0x44, 0x44}, {0x60, 0x63}, {0xcc, 0xcc},
        {0xce, 0xcf}, {0xdf, 0xdf},
    };
    if (map == 2) {
        for (size_t i = 0; i < sizeof M38 / sizeof *M38; i++)
            if (op >= M38[i].lo && op <= M38[i].hi) return 1;
    } else {
        for (size_t i = 0; i < sizeof M3A / sizeof *M3A; i++)
            if (op >= M3A[i].lo && op <= M3A[i].hi) return 1;
    }
    return 0;
}

// VEX-encoded opcodes that are instructions, by map (1: 0F, 2: 0F 38, 3: 0F 3A); the others 0
static int known_vex(int map, unsigned op) {
    static const struct { uint8_t lo, hi; } V1[] = {
        {0x10, 0x17}, {0x28, 0x2f}, {0x41, 0x4b}, {0x50, 0x7f}, {0x90, 0x93}, {0x98, 0x99}, {0xae, 0xae}, {0xc2, 0xc2},
        {0xc4, 0xc6}, {0xd0, 0xff},
    };
    static const struct { uint8_t lo, hi; } V2[] = {
        {0x00, 0x0f}, {0x13, 0x13}, {0x16, 0x1a}, {0x1c, 0x1e}, {0x20, 0x25}, {0x28, 0x2f}, {0x30, 0x47}, {0x49, 0x4b},
        {0x50, 0x53}, {0x58, 0x5a}, {0x5c, 0x5e}, {0x6c, 0x6c}, {0x72, 0x72}, {0x78, 0x79}, {0x8c, 0x8c}, {0x8e, 0x8e},
        {0x90, 0x93}, {0x96, 0x9f}, {0xa6, 0xaf}, {0xb0, 0xb1}, {0xb4, 0xb5}, {0xb6, 0xbf}, {0xcf, 0xcf}, {0xdb, 0xdf},
        {0xe0, 0xef}, {0xf2, 0xf7},
    };
    static const struct { uint8_t lo, hi; } V3[] = {
        {0x00, 0x06}, {0x08, 0x0f}, {0x14, 0x22}, {0x30, 0x33}, {0x38, 0x39}, {0x40, 0x42}, {0x44, 0x44}, {0x46, 0x46},
        {0x48, 0x4c}, {0x5c, 0x5f}, {0x60, 0x63}, {0x68, 0x6f}, {0x78, 0x7f}, {0xce, 0xcf}, {0xde, 0xdf}, {0xf0, 0xf0},
    };
    const struct { uint8_t lo, hi; } *t = map == 1 ? (const void *)V1 : map == 2 ? (const void *)V2 : (const void *)V3;
    const size_t k = map == 1 ? sizeof V1 / sizeof *V1 : map == 2 ? sizeof V2 / sizeof *V2 : sizeof V3 / sizeof *V3;
    for (size_t i = 0; i < k; i++)
        if (op >= t[i].lo && op <= t[i].hi) return 1;
    return 0;
}

// x87 (D8-DF) with a register operand (mod 3): the ModRM bytes that are instructions, a bit for
// each r/m (0-7) by opcode and reg; the reserved ones (aliases that compilers never emit) are 0
static const uint8_t X87[8][8] = {
    /* D8 */ {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
    /* D9 */ {0xff, 0xff, 0x01, 0x00, 0x33, 0x7f, 0xff, 0xff},   // fld, fxch, fnop, -, fchs fabs ftst fxam, the constants, ...
    /* DA */ {0xff, 0xff, 0xff, 0xff, 0x00, 0x02, 0x00, 0x00},   // fcmov, fucompp
    /* DB */ {0xff, 0xff, 0xff, 0xff, 0x1f, 0xff, 0xff, 0x00},   // fcmovn, fneni fndisi fnclex fninit fsetpm, fucomi, fcomi
    /* DC */ {0xff, 0xff, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff},
    /* DD */ {0xff, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00},   // ffree, -, fst, fstp, fucom, fucomp
    /* DE */ {0xff, 0xff, 0x00, 0x02, 0xff, 0xff, 0xff, 0xff},   // faddp, fmulp, -, fcompp, ...
    /* DF */ {0xff, 0x00, 0x00, 0x00, 0x01, 0xff, 0xff, 0x00},   // ffreep, -, -, -, fnstsw ax, fucomip, fcomip
};

int hk_x86_decode(const uint8_t *code, size_t avail, int bits, struct hk_x86 *x) {
    memset(x, 0, sizeof *x);
    const int b64 = bits == 64;
    const size_t n = avail < 15 ? avail : 15;   // (an instruction is 15 bytes at most)
    size_t p = 0;
    unsigned rep = 0, lock = 0;
#define NEED(k)                          \
    do {                                 \
        if (p + (size_t)(k) > n) return 0; \
    } while (0)
    // prefixes: the legacy ones in any order, then (64-bit code) a REX, which a legacy prefix after it cancels
    for (;;) {
        NEED(1);
        const uint8_t c = code[p];
        if (b64 && (c & 0xf0) == 0x40) {
            x->rex = c;
        } else {
            if (c == 0x66) x->opsize16 = 1;
            else if (c == 0x67) x->addr16 = 1;
            else if (c == 0xf0) lock = 1;
            else if (c == 0xf2 || c == 0xf3) rep = c;
            else if (c != 0x26 && c != 0x2e && c != 0x36 && c != 0x3e && c != 0x64 && c != 0x65) break;
            x->rex = 0;
        }
        p++;
        x->prefixes++;
    }
    uint8_t op = code[p++];
    unsigned fl;
    if (op == 0x0f) {
        NEED(1);
        op = code[p++];
        if (op == 0x38 || op == 0x3a) {
            x->map = op == 0x38 ? 2 : 3;
            NEED(1);
            op = code[p++];
            if (!known3(x->map, op)) return 0;
            fl = MR | (x->map == 3 ? I8 : 0);
        } else {
            x->map = 1;
            fl = TWO[op];
        }
    } else if ((op == 0xc4 || op == 0xc5) && (b64 || (p < n && (code[p] & 0xc0) == 0xc0))) {
        // VEX (in 32-bit code les/lds with a register operand, which they can't have): its map, then
        // the opcode and a ModRM; no 66, F2, F3, lock or REX before it
        if (x->opsize16 || rep || lock || x->rex) return 0;
        x->vex = 1;
        unsigned map = 1;
        if (op == 0xc4) {
            NEED(2);
            map = code[p] & 0x1f;
            p += 2;
        } else {
            NEED(1);
            p += 1;
        }
        if (map < 1 || map > 3) return 0;
        x->map = (uint8_t)map;
        NEED(1);
        op = code[p++];
        if (!known_vex((int)map, op)) return 0;
        fl = map == 1 && op == 0x77 ? 0 : MR;   // vzeroupper, vzeroall: no ModRM
        if (map == 3 || (map == 1 && ((op >= 0x70 && op <= 0x73) || op == 0xc2 || (op >= 0xc4 && op <= 0xc6)))) fl |= I8;
    } else {
        fl = ONE[op];
    }
    x->opcode = op;
    if ((fl & BD) || (fl & PF) || (b64 && (fl & N64))) return 0;
    unsigned imm = 0;
    if (x->map == 0 && !x->vex) {
        if (op == 0x62 && (b64 || (p < n && (code[p] & 0xc0) == 0xc0))) return 0;   // EVEX
        if (op == 0x8f && (p >= n || (code[p] >> 3 & 7))) return 0;                // XOP (pop r/m is /0 only)
        if (op >= 0xa0 && op <= 0xa3) {   // mov al/eax <-> [address]: the address as wide as addresses are
            const unsigned d = b64 ? (x->addr16 ? 4 : 8) : (x->addr16 ? 2 : 4);
            NEED(d);
            x->disp_at = (uint8_t)p, x->disp_size = (uint8_t)d;
            p += d;
        }
        if (b64 && op >= 0xb8 && op <= 0xbf && (x->rex & 8)) imm = 8, fl &= ~(unsigned)IZ;   // mov r64, imm64
    }
    if (fl & MR) {
        NEED(1);
        x->modrm_at = (uint8_t)p;
        const uint8_t m = x->modrm = code[p++];
        const unsigned mod = m >> 6, reg = m >> 3 & 7, rm = m & 7;
        if (mod != 3 && !(fl & RG)) {
            unsigned d = 0;
            if (x->addr16 && !b64) {   // 16-bit addressing: no SIB; [bp] with mod 0 is a 16-bit address
                d = mod == 1 ? 1 : mod == 2 ? 2 : rm == 6 ? 2 : 0;
            } else {
                d = mod == 1 ? 1 : mod == 2 ? 4 : 0;
                if (rm == 4) {   // a SIB byte; its base 5 with mod 0: a 32-bit displacement, no base
                    NEED(1);
                    if ((code[p++] & 7) == 5 && mod == 0) d = 4;
                } else if (rm == 5 && mod == 0) {
                    d = 4;
                    x->rip = (uint8_t)b64;
                }
            }
            if (d) {
                NEED(d);
                x->disp_at = (uint8_t)p, x->disp_size = (uint8_t)d;
                p += d;
            }
        }
        if (x->map == 0 && !x->vex) {   // the groups' members that aren't instructions
            if (op == 0x8d && mod == 3) return 0;                // lea of a register
            if ((op == 0xc4 || op == 0xc5) && mod == 3) return 0;   // (VEX, taken above)
            if (op == 0xfe && reg > 1) return 0;
            if (op == 0xff && (reg == 7 || ((reg == 3 || reg == 5) && mod == 3))) return 0;   // (far: through memory only)
            if (op >= 0xd8 && op <= 0xdf && mod == 3 && !(X87[op - 0xd8][reg] >> rm & 1)) return 0;
            if (mod != 3 && ((op == 0xd9 && reg == 1) || (op == 0xdb && (reg == 4 || reg == 6)) || (op == 0xdd && reg == 5)))
                return 0;   // x87's memory forms that aren't there
            if ((op == 0xc6 || op == 0xc7) && reg && m != 0xf8) return 0;   // mov r/m, imm is /0; xabort, xbegin
        }
        if (x->map == 1 && !x->vex) {
            if (op == 0xba && reg < 4) return 0;   // bt, bts, btr, btc are /4 to /7
            if ((op == 0xb2 || op == 0xb4 || op == 0xb5) && mod == 3) return 0;   // lss, lfs, lgs: memory only
            if (op == 0xc7 && mod == 3 && reg < 6) return 0;   // cmpxchg8b: memory; rdrand, rdseed, rdpid: registers
            if (op == 0x00 && reg >= 6) return 0;                // sldt..verw are /0 to /5
            if (op == 0xf7 && mod != 3) return 0;                // maskmovq, maskmovdqu: registers only
        }
        if (x->map == 1 && op == 0x78 && (x->opsize16 || rep == 0xf2)) imm += 2;   // extrq, insertq: two imm8
        if (fl & GT) imm += reg <= 1 ? (op == 0xf6 ? 1 : x->opsize16 ? 2 : 4) : 0;
    }
    if (fl & I8) imm += 1;
    if (fl & I16) imm += 2;
    if (fl & IZ) imm += x->opsize16 && !(b64 && (fl & RL)) ? 2 : 4;   // (64-bit code: a near jump's offset is 4 bytes, 66 or not)
    if (fl & IP) imm += x->opsize16 ? 4 : 6;
    if (x->map == 0 && !x->vex && op == 0xc7 && x->modrm == 0xf8) fl |= RL;   // xbegin
    if (imm) {
        NEED(imm);
        if (fl & RL) x->rel_at = (uint8_t)p, x->rel_size = (uint8_t)imm;
        else x->imm_at = (uint8_t)p, x->imm_size = (uint8_t)imm;
        p += imm;
    }
    x->len = (uint8_t)p;
    // what it does to the flow
    const unsigned reg = x->modrm >> 3 & 7;
    if (x->map == 0 && !x->vex) {
        if (op >= 0x70 && op <= 0x7f) x->flow = HK_X86_JCC;
        else if (op >= 0xe0 && op <= 0xe3) x->flow = HK_X86_LOOP;
        else if (op == 0xc7 && x->modrm == 0xf8) x->flow = HK_X86_LOOP;   // xbegin: a relative abort address
        else if (op == 0xeb || op == 0xe9) x->flow = HK_X86_JMP;
        else if (op == 0xe8) x->flow = HK_X86_CALL;
        else if (op == 0xc2 || op == 0xc3 || op == 0xca || op == 0xcb || op == 0xcf) x->flow = HK_X86_RET;
        else if (op == 0x9a || op == 0xea) x->flow = HK_X86_FAR;
        else if (op == 0xcc || op == 0xf1 || op == 0xf4) x->flow = HK_X86_STOP;
        else if (op == 0xff && reg == 2) x->flow = HK_X86_CALL_IND;
        else if (op == 0xff && reg == 4) x->flow = HK_X86_JMP_IND;
        else if (op == 0xff && (reg == 3 || reg == 5)) x->flow = HK_X86_FAR;
    } else if (x->map == 1 && !x->vex) {
        if (op >= 0x80 && op <= 0x8f) x->flow = HK_X86_JCC;
        else if (op == 0x0b || op == 0xb9 || op == 0xff) x->flow = HK_X86_STOP;
        else if (op == 0x05 || op == 0x07 || op == 0x34 || op == 0x35) x->flow = HK_X86_FAR;
    }
    return x->len;
#undef NEED
}

uint64_t hk_x86_target(const struct hk_x86 *x, const uint8_t *code, uint64_t addr) {
    const uint8_t *r = code + x->rel_at;
    int64_t rel = 0;
    if (x->rel_size == 1) rel = (int8_t)r[0];
    else if (x->rel_size == 2) rel = (int16_t)(uint16_t)(r[0] | r[1] << 8);
    else if (x->rel_size == 4) rel = (int32_t)((uint32_t)r[0] | (uint32_t)r[1] << 8 | (uint32_t)r[2] << 16 | (uint32_t)r[3] << 24);
    return addr + x->len + (uint64_t)rel;
}
