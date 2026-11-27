// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit loader's readability check (runtime/pc64/readable.c), under Wine: committed memory,
// read-only, no-access, a guard page, released memory, a range across a readable and an unreadable
// page, NULL and a range that wraps; and no fault is ever raised (a vectored handler counts them)
#include <windows.h>

#include <stdint.h>
#include <stdio.h>

int pc64_readable(const void *p, size_t n);

static int checks, failed;
static volatile LONG faults;
#define CHECK(c)                                                                \
    do {                                                                        \
        checks++;                                                               \
        if (!(c)) failed++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
    } while (0)
static LONG CALLBACK count(EXCEPTION_POINTERS *e) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || e->ExceptionRecord->ExceptionCode == STATUS_GUARD_PAGE_VIOLATION)
        InterlockedIncrement(&faults);
    return EXCEPTION_CONTINUE_SEARCH;
}

int main(void) {
    AddVectoredExceptionHandler(1, count);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const size_t page = si.dwPageSize;
    BYTE *m = VirtualAlloc(NULL, 4 * page, MEM_RESERVE, PAGE_NOACCESS);
    VirtualAlloc(m, 2 * page, MEM_COMMIT, PAGE_READWRITE);   // pages 0-1 committed, 2-3 only reserved
    DWORD old;
    static int global = 1;
    CHECK(pc64_readable(&global, sizeof global));
    CHECK(pc64_readable(m, 2 * page));
    CHECK(!pc64_readable(m + 2 * page, 8));             // reserved, not committed
    CHECK(!pc64_readable(m + 2 * page - 4, 8));          // across into it
    CHECK(pc64_readable(m + 2 * page - 8, 8));           // its last bytes before it
    VirtualProtect(m + page, page, PAGE_READONLY, &old);
    CHECK(pc64_readable(m, 2 * page));                   // read-only reads
    VirtualProtect(m + page, page, PAGE_NOACCESS, &old);
    CHECK(!pc64_readable(m + page, 1) && !pc64_readable(m, page + 1) && pc64_readable(m, page));
    VirtualProtect(m + page, page, PAGE_READWRITE | PAGE_GUARD, &old);
    CHECK(!pc64_readable(m + page, 8));                  // a guard page: never touched
    VirtualProtect(m + page, page, PAGE_EXECUTE_READ, &old);
    CHECK(pc64_readable(m + page, 8));
    CHECK(!pc64_readable(NULL, 8) && !pc64_readable((void *)(uintptr_t)0xFFFFFFFFFFFFFFF0ull, 64) &&
          !pc64_readable((void *)(uintptr_t)0xFFFFFFFFFFFFFFFFull, 8));
    CHECK(pc64_readable(m, 0));
    VirtualFree(m, 0, MEM_RELEASE);
    CHECK(!pc64_readable(m, 8));                         // released
    CHECK(faults == 0);
    printf("test_readable: %d checks, %d failed, %ld faults\n", checks, failed, (long)faults);
    return failed ? 1 : 0;
}
