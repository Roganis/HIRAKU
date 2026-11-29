// SPDX-License-Identifier: GPL-3.0-or-later
// runtime/pc/net.c's cabinet network card, as the ee'MALL station's network library reads it at
// start-up: GetIfTable asked for its size (with no table), then for the table; the station gives up
// (its network off, NET ERROR at boot) when the table is over 16 KB or when the next-to-last row has
// no MAC address, the case on Windows 10/11 and on a PC with only a loopback and one card.
//   HK_PC_EA=127.0.0.1:80 HK_PC_EA_RDNS=1 wine test_netcard.exe
// tests/pc/test_netcard.sh runs it. Prints what it checked; exits 0 when all went well.
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../runtime/pc/cabinet.h"

void hk_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vfprintf(stderr, fmt, a);
    va_end(a);
    fputc('\n', stderr);
}

static int failed;
static void check(int ok, const char *what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failed = 1;
}

typedef DWORD(WINAPI *iftable_t)(PMIB_IFTABLE, PULONG, BOOL);
typedef DWORD(WINAPI *adapters_t)(PIP_ADAPTER_INFO, PULONG);

int main(void) {
    iftable_t iftable = (iftable_t)hk_net_card_hook("GetIfTable");
    adapters_t adapters = (adapters_t)hk_net_card_hook("GetAdaptersInfo");
    check(iftable != NULL, "GetIfTable stood in for the station (HK_PC_EA, HK_PC_EA_RDNS)");
    if (!iftable || !adapters) return 1;
    ULONG size = 0;
    check(iftable(NULL, &size, FALSE) == ERROR_INSUFFICIENT_BUFFER, "asked with no table: the size it needs");
    check(size > 0 && size <= 0x4000, "the table within the station's 16 KB");
    MIB_IFTABLE *t = calloc(1, 0x4000);
    ULONG small = size - 1;
    check(iftable(t, &small, FALSE) == ERROR_INSUFFICIENT_BUFFER && small == size, "a table too small: the size again");
    check(iftable(t, &size, FALSE) == NO_ERROR, "the table given");
    check(t->dwNumEntries >= 2, "at least two rows (the station reads all but the last)");
    if (t->dwNumEntries >= 2) {
        const MIB_IFROW *r = &t->table[t->dwNumEntries - 2];
        BYTE any = 0, all = 0xff;
        for (int i = 0; i < 6; i++) any |= r->bPhysAddr[i], all &= r->bPhysAddr[i];
        check(r->dwPhysAddrLen == 6 && any && all != 0xff, "the next-to-last row's MAC address neither zeros nor ones");
        IP_ADAPTER_INFO info;
        ULONG isize = sizeof info;
        check(adapters(&info, &isize) == NO_ERROR && !memcmp(info.Address, r->bPhysAddr, 6) && info.Index == r->dwIndex,
              "the same card as GetAdaptersInfo's (address and index)");
    }
    free(t);
    printf("test_netcard: %s\n", failed ? "FAILED" : "all passed");
    return failed;
}
