// SPDX-License-Identifier: GPL-3.0-or-later
// Whether memory can be read, from Windows' own record of it (VirtualQuery): every page of the range
// committed, with a readable protection, neither a guard page nor no-access. Never faults: Windows'
// IsBadReadPtr reads and catches its own fault, which the loader's fault log (log.c) took for the
// game's crash on Windows 11 ("the game faulted: c0000005 at KERNEL32.DLL+..., reading
// FFFFFFFFFFFFFFFF", eight a run from the clock's search, 2026-11-28). Tested under Wine
// (tests/pc/test_readable.c).
#include <windows.h>

#include <stdint.h>

int pc64_readable(const void *p, size_t n) {
    if (!p) return 0;
    if (!n) return 1;
    uintptr_t a = (uintptr_t)p;
    const uintptr_t end = a + n;
    if (end < a) return 0;   // (wraps round)
    const DWORD READ = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    while (a < end) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery((const void *)a, &mi, sizeof mi) || mi.State != MEM_COMMIT) return 0;
        if ((mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mi.Protect & READ)) return 0;
        const uintptr_t next = (uintptr_t)mi.BaseAddress + mi.RegionSize;
        if (next <= a) return 0;
        a = next;
    }
    return 1;
}
