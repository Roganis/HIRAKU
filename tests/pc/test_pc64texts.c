// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit loader's moved texts (runtime/pc64/texts.c) on this program's own image, as the loader
// moves a game DLL's: a made-up wide string named by a table of pointers (relocated: the image's
// relocation table names them) and by a function's rip-relative lea, a list as hiraku-pc writes it
// (runtime/pc/textplan.h's move_list), then: the pointer and the code both reach the longer text, the
// block within 2 GB of the image and read-only, the original left as it was; a move whose string
// isn't there as listed, and one whose pointer no longer names it, left out whole. Runs under Wine.
#include "pc64.h"
#include "x86dec.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

void pc64_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    fputs("log: ", stdout);
    vprintf(fmt, a);
    fputc('\n', stdout);
    va_end(a);
}

static int checks, failed;
#define CHECK(c, ...)                            \
    do {                                         \
        checks++;                                \
        printf("%s", (c) ? "ok    " : "FAIL  "); \
        printf(__VA_ARGS__);                     \
        printf("\n");                            \
        if (!(c)) failed++;                      \
    } while (0)

static const wchar_t hello[] = L"Hello";
static const wchar_t other[] = L"Other";
static const wchar_t third[] = L"Third";
const wchar_t *const table[3] = {hello, other, third};   // (pointers: relocated fields)
__attribute__((noinline)) const wchar_t *get_hello(void) {
    const wchar_t *p;
    __asm__ volatile("lea %1, %0" : "=r"(p) : "m"(hello));   // a rip-relative lea, whatever the compiler would do
    return p;
}

static void hexs(FILE *f, const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) fprintf(f, "%02x", ((const BYTE *)p)[i]);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    BYTE *base = (BYTE *)GetModuleHandleW(NULL);
    char me[MAX_PATH];
    GetModuleFileNameA(NULL, me, sizeof me);
    const char *name = strrchr(me, '\\') ? strrchr(me, '\\') + 1 : me;
    // the lea's operand in get_hello
    const BYTE *code = (const BYTE *)get_hello;
    struct hk_x86 x;
    uint32_t field = 0, end = 0;
    for (int i = 0; i < 32 && !field;) {
        const int n = hk_x86_decode(code + i, 32 - i, 64, &x);
        if (!n) break;
        if (x.rip && x.disp_size == 4 && code + i + n + *(const int32_t *)(code + i + x.disp_at) == (const BYTE *)hello)
            field = (uint32_t)(code + i + x.disp_at - base), end = (uint32_t)(code + i + n - base);
        i += n;
    }
    CHECK(field && get_hello() == hello, "get_hello's lea found (field +%x)", field);
    const wchar_t longer[] = L"Bonjour tout le monde, \x00e9\x0153 !";
    char list[MAX_PATH];
    GetTempPathA(sizeof list, list);
    strcat(list, "hk-test-texts.txt");
    FILE *f = fopen(list, "wb");
    // 1: Hello -> the longer one (its pointer and the lea)
    fprintf(f, "move %s %x ", name, (unsigned)((const BYTE *)hello - base));
    hexs(f, hello, sizeof hello);
    fputc(' ', f);
    hexs(f, longer, sizeof longer);
    fprintf(f, "\nptr %x\nrip %x %x\nend\n", (unsigned)((const BYTE *)&table[0] - base), field, end);
    // 2: Other, but the bytes listed aren't there
    fprintf(f, "move %s %x 4f0074000000 ", name, (unsigned)((const BYTE *)other - base));
    hexs(f, longer, sizeof longer);
    fprintf(f, "\nptr %x\nend\n", (unsigned)((const BYTE *)&table[1] - base));
    // 3: Third, with a pointer field that names something else (table[0]'s place before the move: hello)
    fprintf(f, "move %s %x ", name, (unsigned)((const BYTE *)third - base));
    hexs(f, third, sizeof third);
    fputc(' ', f);
    hexs(f, longer, sizeof longer);
    fprintf(f, "\nptr %x\nptr %x\nend\n", (unsigned)((const BYTE *)&table[2] - base), (unsigned)((const BYTE *)&table[1] - base));
    fprintf(f, "something unreadable\n");
    fclose(f);
    char env[MAX_PATH + 32];
    snprintf(env, sizeof env, "HK_PC64_TEXTS=%s", list);
    _putenv(env);
    pc64_texts_install((HMODULE)base);
    remove(list);
    const wchar_t *const volatile *t = table;
    const wchar_t *h = t[0], *g = get_hello();
    CHECK(h != hello && !wcscmp(h, longer), "the table's pointer names the longer text");
    CHECK(g == h, "the code's lea addresses it too");
    const intptr_t dist = (intptr_t)h - (intptr_t)base;
    CHECK(dist > -0x7fff0000ll && dist < 0x7fff0000ll, "the block is within 2 GB of the image (%+lld)", (long long)dist);
    MEMORY_BASIC_INFORMATION mi;
    CHECK(VirtualQuery(h, &mi, sizeof mi) && mi.Protect == PAGE_READONLY, "the block is read-only");
    CHECK(!wcscmp(hello, L"Hello"), "the original string as it was");
    CHECK(t[1] == other && t[2] == third, "the moves that don't hold left out, whole");
    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
