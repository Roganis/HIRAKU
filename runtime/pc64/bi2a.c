// SPDX-License-Identifier: GPL-3.0-or-later
// A 64-bit PC IIDX's board in the older cabinet's mode: a BIO2 running its BI2A firmware, on a
// serial port. In that mode the game's DLL drives the board itself (its own driver, linked in, the
// one docs/BIO2-BI2A.md reads in an older PC IIDX: no libaio): it looks for the Ports-class device
// whose description has "BIO2(VIDEO)" (SetupAPI), reads its "PortName" from the device's registry
// key, opens that port (CreateFileA, 115200 8N1), syncs (a BREAK, then AA bytes until they come
// back), then talks classic ACIO packets: 0001 id, 0002 version, 0003, 0100 init, 0120 watchdog,
// then 0152 (the outputs out, the inputs back) as fast as the board answers. Nothing of this is
// asked in the newer cabinet's mode (its board is libaio's, board_iidx.c).
//
// Here every one of those calls the game's DLL imports is answered at its import table: a Ports
// device that is this board alone, its port a name of HIRAKU's own, and a board behind that port
// answering each packet from HIRAKU's controls (the link: keys, starts, VEFX/Effect, turntables,
// TEST/SERVICE, coins, sliders) with the lamps it is sent going onto the link (board_iidx.c's
// lamp words). Any other device class, registry key, file or handle goes to Windows as before.
#include "pc64.h"
#include "../pc/link.h"
#include "ticker.h"

#include <setupapi.h>
#include <stdio.h>
#include <string.h>

#define PORT_NAME "COM99"                 // the port the board is on (any name the game opens as given)
#define DESC "BIO2(VIDEO)"                // what the game looks for in the device's description
static const GUID ports_class = {0x4d36e978, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};

static char g_devinfo;                    // the device list handed out: its address is the handle
static char g_regkey;                     // the device's registry key, likewise
static HANDLE g_port;                     // the open port (a real event handle: unique, closable)
static CRITICAL_SECTION g_lock;
static uint8_t g_out[512];                // the board's bytes not yet read by the game
static size_t g_out_n, g_out_at;
static uint8_t g_in[300];                 // a packet coming in (after its AA, unescaped)
static size_t g_in_n;
static int g_in_esc, g_in_on, g_packets_seen;
static unsigned g_logs;
#define LOG(...) do { if (g_logs++ < 80) pc64_log(__VA_ARGS__); } while (0)

// --- the Ports device: one, this board
static HDEVINFO (WINAPI *r_GetClassDevsA)(const GUID *, PCSTR, HWND, DWORD);
static HDEVINFO WINAPI GetClassDevsA_(const GUID *g, PCSTR e, HWND w, DWORD f) {
    if (g && !memcmp(g, &ports_class, sizeof *g)) {
        LOG("bi2a: the game looks for its board among the serial ports: one, \"%s\" on %s", DESC, PORT_NAME);
        return (HDEVINFO)&g_devinfo;
    }
    return r_GetClassDevsA(g, e, w, f);
}
static BOOL (WINAPI *r_GetDeviceInfoListDetailA)(HDEVINFO, PSP_DEVINFO_LIST_DETAIL_DATA_A);
static BOOL WINAPI GetDeviceInfoListDetailA_(HDEVINFO h, PSP_DEVINFO_LIST_DETAIL_DATA_A d) {
    if (h != (HDEVINFO)&g_devinfo) return r_GetDeviceInfoListDetailA(h, d);
    if (d) {
        const DWORD size = d->cbSize;
        memset(d, 0, size);
        d->cbSize = size;
        d->ClassGuid = ports_class;
    }
    return TRUE;
}
static BOOL (WINAPI *r_EnumDeviceInfo)(HDEVINFO, DWORD, PSP_DEVINFO_DATA);
static BOOL WINAPI EnumDeviceInfo_(HDEVINFO h, DWORD i, PSP_DEVINFO_DATA d) {
    if (h != (HDEVINFO)&g_devinfo) return r_EnumDeviceInfo(h, i, d);
    if (i != 0) { SetLastError(ERROR_NO_MORE_ITEMS); return FALSE; }
    if (d) { d->ClassGuid = ports_class; d->DevInst = 1; d->Reserved = 0; }
    return TRUE;
}
static BOOL (WINAPI *r_GetDeviceRegistryPropertyA)(HDEVINFO, PSP_DEVINFO_DATA, DWORD, PDWORD, PBYTE, DWORD, PDWORD);
static BOOL WINAPI GetDeviceRegistryPropertyA_(HDEVINFO h, PSP_DEVINFO_DATA d, DWORD prop, PDWORD type, PBYTE buf, DWORD size, PDWORD need) {
    if (h != (HDEVINFO)&g_devinfo) return r_GetDeviceRegistryPropertyA(h, d, prop, type, buf, size, need);
    // the description and the friendly name both say what the board is
    const char *s = prop == SPDRP_FRIENDLYNAME ? DESC " (" PORT_NAME ")" : DESC;
    const DWORD n = (DWORD)strlen(s) + 1;
    if (type) *type = REG_SZ;
    if (need) *need = n;
    if (!buf || size < n) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    memcpy(buf, s, n);
    return TRUE;
}
static HKEY (WINAPI *r_OpenDevRegKey)(HDEVINFO, PSP_DEVINFO_DATA, DWORD, DWORD, DWORD, REGSAM);
static HKEY WINAPI OpenDevRegKey_(HDEVINFO h, PSP_DEVINFO_DATA d, DWORD scope, DWORD profile, DWORD type, REGSAM sam) {
    if (h != (HDEVINFO)&g_devinfo) return r_OpenDevRegKey(h, d, scope, profile, type, sam);
    return (HKEY)&g_regkey;
}
static BOOL (WINAPI *r_DestroyDeviceInfoList)(HDEVINFO);
static BOOL WINAPI DestroyDeviceInfoList_(HDEVINFO h) {
    return h == (HDEVINFO)&g_devinfo ? TRUE : r_DestroyDeviceInfoList(h);
}
static LSTATUS (WINAPI *r_RegQueryValueExA)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static LSTATUS WINAPI RegQueryValueExA_(HKEY k, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE buf, LPDWORD size) {
    if (k != (HKEY)&g_regkey) return r_RegQueryValueExA(k, name, res, type, buf, size);
    if (!name || _stricmp(name, "PortName")) return ERROR_FILE_NOT_FOUND;
    const DWORD n = (DWORD)sizeof PORT_NAME;
    if (type) *type = REG_SZ;
    if (!size) return ERROR_INVALID_PARAMETER;
    if (!buf || *size < n) { *size = n; return buf ? ERROR_MORE_DATA : ERROR_SUCCESS; }
    memcpy(buf, PORT_NAME, n);
    *size = n;
    return ERROR_SUCCESS;
}
static LSTATUS (WINAPI *r_RegCloseKey)(HKEY);
static LSTATUS WINAPI RegCloseKey_(HKEY k) { return k == (HKEY)&g_regkey ? ERROR_SUCCESS : r_RegCloseKey(k); }

// --- the board: packets in, answers out
static void put(uint8_t b, int first) {
    if (g_out_n + 2 > sizeof g_out) return;
    if (!first && (b == 0xaa || b == 0xff)) { g_out[g_out_n++] = 0xff; b = (uint8_t)~b; }
    g_out[g_out_n++] = b;
}
static void answer(uint8_t addr, uint16_t cmd, uint8_t tag, const uint8_t *data, uint8_t len) {
    uint8_t sum = 0;
    const uint8_t head[5] = {(uint8_t)(addr | 0x80), (uint8_t)(cmd >> 8), (uint8_t)cmd, tag, len};
    put(0xaa, 1);
    for (int i = 0; i < 5; i++) { put(head[i], 0); sum = (uint8_t)(sum + head[i]); }
    for (int i = 0; i < len; i++) { put(data[i], 0); sum = (uint8_t)(sum + data[i]); }
    put(sum, 0);
}

// The inputs, 0x2E bytes, in the board's layout (docs/BIO2-BI2A.md, "Inputs")
static void inputs(uint8_t in[0x2e]) {
    if (!pc64_board_t0) pc64_board_t0 = GetTickCount();
    pc64_link_pad_read();
    memset(in, 0, 0x2e);
    const unsigned h = pc64_crt_inputs(pc64_held | pc64_link_inputs()) | (pc64_clock_test_held() ? PC64_IN_TEST : 0);
    pc64_clock_poll();
    const uint32_t pad = pc64_link_pad();   // the series' bits (HK_PC_C02_*)
    pc64_lat_poll(pad);
    struct hk_pc_link *l = pc64_link();
    static const int slider_at[5] = {0, 2, 4, 6, 7};
    if (l) for (int i = 0; i < 5; i++) in[slider_at[i]] = (uint8_t)((l->slider[i] & 15) << 4);
    if (l) {   // the effector's sliders as the game is given them, said at each change (the first 300)
        static uint8_t was[5] = {255, 255, 255, 255, 255};
        static unsigned said;
        uint8_t now[5];
        for (int i = 0; i < 5; i++) now[i] = l->slider[i] & 15;
        if (memcmp(was, now, 5) && said < 300) {
            said++;
            pc64_log("bi2a: picture %u: the sliders (0-15): VEFX %u, low EQ %u, high EQ %u, filter %u, play volume %u", pc64_frames, now[0], now[1],
                     now[2], now[3], now[4]);
        }
        memcpy(was, now, 5);
    }
    if (h & PC64_IN_COIN) in[1] |= 0x02;                                          // the coin switch
    if ((pad & HK_PC_C02_SERVICE) || (h & PC64_IN_SERVICE)) in[1] |= 0x04;
    if ((pad & HK_PC_C02_TEST) || (h & PC64_IN_TEST)) in[1] |= 0x08;
    in[8] = (uint8_t)((l ? l->coins : 0) & 0x3f);                                 // the coin count, 6 bits
    if (pad & HK_PC_C02_EFFECT) in[9] |= 0x10;
    if (pad & HK_PC_C02_VEFX) in[9] |= 0x20;
    if (pad & HK_PC_C02_START(2)) in[9] |= 0x40;
    if (pad & HK_PC_C02_START(1)) in[9] |= 0x80;
    if (l) { in[0x10] = l->turntable[0]; in[0x11] = l->turntable[1]; }
    for (int k = 1; k <= 7; k++) {
        if (pad & HK_PC_C02_KEY(1, k)) in[0x12 + 2 * (k - 1)] |= 0x80;
        if (pad & HK_PC_C02_KEY(2, k)) in[0x20 + 2 * (k - 1)] |= 0x80;
    }
    static uint8_t last[0x2e];
    static unsigned changes;
    if (memcmp(last, in, 0x12) && changes++ < 40)
        pc64_log("bi2a: inputs switches %02x buttons %02x coins %u tt %u/%u", in[1], in[9], in[8], in[0x10], in[0x11]);
    memcpy(last, in, sizeof last);
}
// The outputs, 0x30 bytes: a lamp is on with its byte's bit 7 (docs/BIO2-BI2A.md, "Outputs")
static void outputs(const uint8_t *o, size_t n) {
    if (n < 0x15) return;
    uint32_t lamps = 0, led = 0;
    for (int p = 0; p < 2; p++)
        for (int k = 0; k < 7; k++)
            if (o[7 + p * 7 + k] & 0x80) lamps |= 1u << (p * 7 + k);
    if (o[3] & 0x80) led |= 1;     // 1P start
    if (o[4] & 0x80) led |= 2;     // 2P start
    if (o[5] & 0x80) led |= 4;     // VEFX
    if (o[6] & 0x80) led |= 8;     // Effect
    pc64_board_lamps(lamps, led);
    // the 16-segment ticker (0x17-0x1f): onto the link's, as the C02 cabinet's (hiraku-pc's
    // display_text(): a real board's ticker through --bio2, the window's title); said at each change,
    // the first 40
    char text[PC64_TICKER_LEN];
    struct hk_pc_link *l = pc64_link();
    if (l && pc64_ticker_from_outputs(o, n, text)) {
        static char was[PC64_TICKER_LEN];
        static unsigned said;
        memcpy((void *)l->ticker, text, PC64_TICKER_LEN);
        if (memcmp(was, text, PC64_TICKER_LEN) && said < 40) {
            said++;
            char s[4 * PC64_TICKER_LEN + 1];
            pc64_ticker_said(text, s);
            pc64_log("bi2a: the ticker \"%s\"", s);
        }
        memcpy(was, text, PC64_TICKER_LEN);
    }
}

static void packet(void) {
    // g_in: address, command (2), tag, length, data, sum
    if (g_in_n < 6) return;
    const uint8_t len = g_in[4];
    if (g_in_n < (size_t)len + 6) return;
    uint8_t sum = 0;
    for (size_t i = 0; i < (size_t)len + 5; i++) sum = (uint8_t)(sum + g_in[i]);
    g_in_on = 0;
    if (sum != g_in[len + 5]) { LOG("bi2a: a packet with a wrong sum, left unanswered"); return; }
    const uint8_t addr = g_in[0], tag = g_in[3];
    const uint16_t cmd = (uint16_t)(g_in[1] << 8 | g_in[2]);
    const uint8_t *data = g_in + 5;
    uint8_t back[0x2e] = {0};
    if (++g_packets_seen <= 12 || (cmd != 0x0152 && cmd != 0x0153 && cmd != 0x0110 && cmd != 0x0111))
        LOG("bi2a: packet %04x to node %u, %u bytes", cmd, addr, len);
    switch (cmd) {
    case 0x0001:   // the id: the address the board takes
        back[0] = 1;
        answer(addr, cmd, tag, back, 1);
        break;
    case 0x0002: { // the version: 44 bytes, the version at 5-7, "BI2A" at 8-11
        uint8_t v[0x2c] = {0};
        v[5] = 1, v[6] = 0, v[7] = 0;
        memcpy(v + 8, "BI2A", 4);
        answer(addr, cmd, tag, v, sizeof v);
        break;
    }
    case 0x0152: case 0x0153:   // the outputs, the inputs back
        outputs(data, len);
        /* fall through */
    case 0x0110: case 0x0111:
        inputs(back);
        answer(addr, cmd, tag, back, 0x2e);
        break;
    default:       // 0003, 0100, 0120, 0154 and anything else: done (status 0)
        answer(addr, cmd, tag, back, 1);
        break;
    }
}
static void received(const uint8_t *b, DWORD n) {
    for (DWORD i = 0; i < n; i++) {
        const uint8_t c = b[i];
        if (c == 0xaa) {   // a packet starts (and before the first, the sync: each AA comes back)
            if (!g_packets_seen && (!g_in_on || !g_in_n)) put(0xaa, 1);
            g_in_on = 1, g_in_n = 0, g_in_esc = 0;
            continue;
        }
        if (!g_in_on) continue;
        if (c == 0xff) { g_in_esc = 1; continue; }
        if (g_in_n < sizeof g_in) g_in[g_in_n++] = g_in_esc ? (uint8_t)~c : c;
        g_in_esc = 0;
        if (!g_packets_seen && g_in_n == 1) g_out_n = g_out_at = 0;   // the sync's echoes not read are dropped
        packet();
    }
}

// --- the port
static HANDLE (WINAPI *r_CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static HANDLE WINAPI CreateFileA_(LPCSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE t) {
    const char *n = name;
    if (n && !strncmp(n, "\\\\.\\", 4)) n += 4;
    if (n && !_stricmp(n, PORT_NAME)) {
        EnterCriticalSection(&g_lock);
        if (!g_port) g_port = CreateEventA(NULL, FALSE, FALSE, NULL);
        g_out_n = g_out_at = g_in_n = 0, g_in_on = 0, g_packets_seen = 0;
        LeaveCriticalSection(&g_lock);
        LOG("bi2a: the game opens the board's port %s", name);
        return g_port;
    }
    return r_CreateFileA(name, acc, share, sa, disp, flags, t);
}
static BOOL (WINAPI *r_WriteFile)(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);
static BOOL WINAPI WriteFile_(HANDLE f, LPCVOID b, DWORD n, LPDWORD done, LPOVERLAPPED o) {
    if (!g_port || f != g_port) return r_WriteFile(f, b, n, done, o);
    EnterCriticalSection(&g_lock);
    received((const uint8_t *)b, n);
    LeaveCriticalSection(&g_lock);
    if (done) *done = n;
    return TRUE;
}
static BOOL (WINAPI *r_ReadFile)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
static BOOL WINAPI ReadFile_(HANDLE f, LPVOID b, DWORD n, LPDWORD done, LPOVERLAPPED o) {
    if (!g_port || f != g_port) return r_ReadFile(f, b, n, done, o);
    EnterCriticalSection(&g_lock);
    DWORD k = 0;
    while (k < n && g_out_at < g_out_n) ((uint8_t *)b)[k++] = g_out[g_out_at++];
    if (g_out_at == g_out_n) g_out_at = g_out_n = 0;
    LeaveCriticalSection(&g_lock);
    // nothing to read: the port's read timeout (the game asks for 4 ms; 1 ms here keeps the board's
    // round near a real one's and the inputs fresh)
    if (!k) Sleep(1);
    if (done) *done = k;
    return TRUE;
}
static BOOL (WINAPI *r_CloseHandle)(HANDLE);
static BOOL WINAPI CloseHandle_(HANDLE h) {
    if (g_port && h == g_port) { LOG("bi2a: the game closes the board's port"); return TRUE; }
    return r_CloseHandle(h);
}
static BOOL WINAPI comm_ok1(HANDLE h, DWORD a) { (void)h, (void)a; return TRUE; }
static BOOL WINAPI comm_ok2(HANDLE h, DWORD a, DWORD b) { (void)h, (void)a, (void)b; return TRUE; }
static BOOL WINAPI comm_ok0(HANDLE h) { (void)h; return TRUE; }
static BOOL WINAPI comm_okp(HANDLE h, void *p) { (void)h, (void)p; return TRUE; }
static BOOL (WINAPI *r_SetCommMask)(HANDLE, DWORD), (WINAPI *r_PurgeComm)(HANDLE, DWORD);
static BOOL (WINAPI *r_SetupComm)(HANDLE, DWORD, DWORD);
static BOOL (WINAPI *r_SetCommBreak)(HANDLE), (WINAPI *r_ClearCommBreak)(HANDLE);
static BOOL (WINAPI *r_SetCommTimeouts)(HANDLE, LPCOMMTIMEOUTS), (WINAPI *r_SetCommState)(HANDLE, LPDCB);
static BOOL (WINAPI *r_GetCommState)(HANDLE, LPDCB);
static BOOL WINAPI SetCommMask_(HANDLE h, DWORD a) { return h == g_port && g_port ? comm_ok1(h, a) : r_SetCommMask(h, a); }
static BOOL WINAPI PurgeComm_(HANDLE h, DWORD a) {
    if (!g_port || h != g_port) return r_PurgeComm(h, a);
    EnterCriticalSection(&g_lock);
    if (a & PURGE_RXCLEAR) g_out_n = g_out_at = 0;
    LeaveCriticalSection(&g_lock);
    return TRUE;
}
static BOOL WINAPI SetupComm_(HANDLE h, DWORD a, DWORD b) { return h == g_port && g_port ? comm_ok2(h, a, b) : r_SetupComm(h, a, b); }
static BOOL WINAPI SetCommBreak_(HANDLE h) { return h == g_port && g_port ? comm_ok0(h) : r_SetCommBreak(h); }
static BOOL WINAPI ClearCommBreak_(HANDLE h) { return h == g_port && g_port ? comm_ok0(h) : r_ClearCommBreak(h); }
static BOOL WINAPI SetCommTimeouts_(HANDLE h, LPCOMMTIMEOUTS t) { return h == g_port && g_port ? comm_okp(h, t) : r_SetCommTimeouts(h, t); }
static BOOL WINAPI SetCommState_(HANDLE h, LPDCB d) {
    if (!g_port || h != g_port) return r_SetCommState(h, d);
    if (d) LOG("bi2a: the port set to %lu baud", (unsigned long)d->BaudRate);
    return TRUE;
}
static BOOL WINAPI GetCommState_(HANDLE h, LPDCB d) {
    if (!g_port || h != g_port) return r_GetCommState(h, d);
    if (d) {
        const DWORD size = d->DCBlength;
        memset(d, 0, sizeof *d);
        d->DCBlength = size ? size : sizeof *d;
        d->BaudRate = CBR_115200, d->fBinary = 1, d->ByteSize = 8, d->Parity = NOPARITY, d->StopBits = ONESTOPBIT;
        d->fDtrControl = DTR_CONTROL_ENABLE, d->fRtsControl = RTS_CONTROL_ENABLE;
    }
    return TRUE;
}

#define HOOK(dll, name, fn, keep) do { void *o_ = pc64_import(game, dll, name, (void *)(fn)); \
    if (o_) { *(void **)(keep) = o_; n++; } } while (0)

void pc64_bi2a_install(HMODULE game) {
    InitializeCriticalSection(&g_lock);
    int n = 0;
    // only a game that looks for the serial ports gets them answered (the game's DLL imports these
    // for this board's driver alone)
    if (!pc64_import_slot(game, "setupapi.dll", "SetupDiGetClassDevsA") || !pc64_import_slot(game, "kernel32.dll", "SetCommBreak")) return;
    HOOK("setupapi.dll", "SetupDiGetClassDevsA", GetClassDevsA_, &r_GetClassDevsA);
    HOOK("setupapi.dll", "SetupDiGetDeviceInfoListDetailA", GetDeviceInfoListDetailA_, &r_GetDeviceInfoListDetailA);
    HOOK("setupapi.dll", "SetupDiEnumDeviceInfo", EnumDeviceInfo_, &r_EnumDeviceInfo);
    HOOK("setupapi.dll", "SetupDiGetDeviceRegistryPropertyA", GetDeviceRegistryPropertyA_, &r_GetDeviceRegistryPropertyA);
    HOOK("setupapi.dll", "SetupDiOpenDevRegKey", OpenDevRegKey_, &r_OpenDevRegKey);
    HOOK("setupapi.dll", "SetupDiDestroyDeviceInfoList", DestroyDeviceInfoList_, &r_DestroyDeviceInfoList);
    HOOK("advapi32.dll", "RegQueryValueExA", RegQueryValueExA_, &r_RegQueryValueExA);
    HOOK("advapi32.dll", "RegCloseKey", RegCloseKey_, &r_RegCloseKey);
    HOOK("kernel32.dll", "CreateFileA", CreateFileA_, &r_CreateFileA);
    HOOK("kernel32.dll", "WriteFile", WriteFile_, &r_WriteFile);
    HOOK("kernel32.dll", "ReadFile", ReadFile_, &r_ReadFile);
    HOOK("kernel32.dll", "CloseHandle", CloseHandle_, &r_CloseHandle);
    HOOK("kernel32.dll", "SetCommMask", SetCommMask_, &r_SetCommMask);
    HOOK("kernel32.dll", "PurgeComm", PurgeComm_, &r_PurgeComm);
    HOOK("kernel32.dll", "SetupComm", SetupComm_, &r_SetupComm);
    HOOK("kernel32.dll", "SetCommBreak", SetCommBreak_, &r_SetCommBreak);
    HOOK("kernel32.dll", "ClearCommBreak", ClearCommBreak_, &r_ClearCommBreak);
    HOOK("kernel32.dll", "SetCommTimeouts", SetCommTimeouts_, &r_SetCommTimeouts);
    HOOK("kernel32.dll", "SetCommState", SetCommState_, &r_SetCommState);
    HOOK("kernel32.dll", "GetCommState", GetCommState_, &r_GetCommState);
    pc64_log("a 64-bit PC IIDX's serial board (BIO2, BI2A firmware, the older cabinet's): answered on %s, %d imports", PORT_NAME, n);
}
