// SPDX-License-Identifier: GPL-3.0-or-later
// A 64-bit PC IIDX's card readers in the older cabinet's mode: two e-AMUSEMENT readers with their
// 10-keys on a serial port, which the game drives through Konami's libacio.dll (ac_io_begin, then
// ac_io_icca_* per unit: 1 player 1's, 2 player 2's). In the newer cabinet's mode the game reads its
// readers through libaio instead (board_iidx.c) and never calls these.
//
// Here the game's imports of libacio.dll are answered at its import table, as HIRAKU's own
// libacio.dll answers the 32-bit PC games (runtime/pc/libacio.c, whose reader states this follows,
// its IIDX ways: two readers, a slot that keeps the pass until the game pushes it out): the card
// held to each reader is the link's (player 1: the link's card, HK_SCRIPT's "card", HK_PC64_CARD;
// player 2: the link's second card), the 10-keys are the link's keypad and keypad2.
//
// A 64-bit PC IIDX never pushes a pass out (no EJECT, END or CLOSE_* workflow: only STEP): it asks
// for a number (req_uid), takes it (get_uid_felica), and at its next entry (after a game over, an
// entry cancelled or timed out) takes a reader still ACTIVE with a number as a new player's pass,
// without asking. The owner's readers are touch readers: a pass is read once per touch. So a pass
// the game has taken leaves the reader TOUCH_MS later (or at the game's next ask, if sooner), and
// the reader waits empty (GET_USERID) until the link's card count moves on (a new touch): before
// this, the same pass started a new entry by itself after each game over (cabinet report 2026-12-04).
#include "pc64.h"
#include "../pc/link.h"

#include <stdlib.h>
#include <string.h>

struct icca_status {   // 24 bytes, as ac_io_icca_get_status fills it
    uint8_t state, solenoid, front_sensor, rear_sensor;
    uint8_t uid[8];
    int32_t error;
    uint32_t key_edge, key_level;
};
enum { STEP = 0, SLEEP = 1, START = 2, INIT = 3, READY = 4, GET_USERID = 5, ACTIVE = 6, EJECT = 7,
       EJECT_CHECK = 8, END = 9, CLOSE_EJECT = 10, CLOSE_END = 12, ERR_GETUID = -2 };
#define MOUTH_MS 1500
#define TOUCH_MS 2000   // a taken pass still at the reader: a touch's moment

struct reader {
    struct icca_status st;
    int state;
    uint32_t seen_seq;   // the card count last taken
    DWORD card_at;       // when a card went in (GetTickCount), 0: none
    DWORD ejected_at;    // when the game pushed it out (EJECT), 0: not
    uint8_t key_serial;
    uint32_t keys_last;
    int ended;           // the game ended the card's reading (workflow END): END, not ACTIVE, until its next step
    DWORD taken_at;      // when the game took this pass's number (get_uid_felica), 0: not yet
};
static struct reader g_readers[2];
static CRITICAL_SECTION g_lock;
// the game names its readers' units 1 (player 1's) and 2 (player 2's)
static struct reader *reader(int unit) { return &g_readers[unit == 2 ? 1 : 0]; }

// HK_PC_USB_LOG: the reader's calls as the game makes them (each change)
static void trace(const char *what, int a, int b) {
    static int on = -1;
    static char last[64];
    char now[64];
    if (on < 0) on = getenv("HK_PC_USB_LOG") != NULL;
    if (!on) return;
    snprintf(now, sizeof now, "%s %d %d", what, a, b);
    if (strcmp(now, last)) pc64_log("acio: %s", now), strcpy(last, now);
}

static void update(int unit) {
    struct hk_pc_link *l = pc64_link();
    struct reader *r = reader(unit);
    const int two = r == &g_readers[1];
    // the 10-key: the reader's key codes in its order (0-9, decimal, 00), level and edge; the edge
    // names a key by its place on the reader's grid, not its digit (spice2x's numbers). The game
    // reads the key at the decimal point's place as its correction key: HIRAKU's Clear is it too
    static const uint32_t code[12] = {0x100, 0x200, 0x2000, 2, 0x400, 0x4000, 4, 0x800, 0x8000, 8, 1, 0x1000};
    static const uint32_t num[12] = {0, 1, 5, 9, 2, 6, 10, 3, 7, 11, 8, 4};
    uint32_t held = two ? (l ? l->keypad2 : 0) : pc64_link_keypad();
    if (held & HK_PC_KEY_CLEAR) held |= HK_PC_KEY_DECIMAL;
    r->st.key_level = 0;
    for (int i = 0; i < 12; i++) {
        const uint32_t bit = i < 10 ? 1u << i : i == 10 ? HK_PC_KEY_DECIMAL : HK_PC_KEY_00;
        if (held & bit) {
            r->st.key_level |= code[i];
            if (!(r->keys_last & bit)) {
                r->st.key_edge = code[i] << 16 | 0x80 | (uint32_t)r->key_serial << 4 | num[i];
                r->key_serial = (r->key_serial + 1) & 7;
                // (never which digit: these keys type a player's PIN, and the log is sent with reports)
                pc64_log("acio: player %d's 10-key: %s", two ? 2 : 1, i < 10 ? "a digit" : i == 10 ? "correction" : "00");
            }
        } else if (r->st.key_edge >> 16 == code[i]) {
            r->st.key_edge = 0;   // an event left after its key comes up keeps the next page from reading keys
        }
    }
    r->keys_last = held;
    // a card held to the reader: in until the game pushes it out
    uint8_t uid[8] = {0};
    uint32_t seq;
    if (two) {
        seq = l ? l->card_seq2 : 0;
        if (l) memcpy(uid, (const void *)l->card_uid2, 8);
    } else {
        seq = pc64_card(uid);
    }
    if (seq != r->seen_seq) {
        r->seen_seq = seq;
        memcpy(r->st.uid, uid, 8);
        r->card_at = GetTickCount();
        r->ejected_at = 0;
        r->ended = 0;
        r->taken_at = 0;
        uint64_t id = 0;
        for (int i = 0; i < 8; i++) id = id << 8 | uid[i];
        // (the number's last four digits only, as the run's log gives it)
        pc64_log("acio: a card at player %d's reader (...%04llx)", two ? 2 : 1, (unsigned long long)(id & 0xffff));
    }
    if (r->card_at && r->taken_at && !r->ejected_at && GetTickCount() - r->taken_at > TOUCH_MS) {
        // the touch is over: the reader empty, waiting for the next one
        r->card_at = 0, r->taken_at = 0, r->ended = 0;
        memset(r->st.uid, 0, 8);
        r->st.front_sensor = r->st.rear_sensor = 0;
        r->state = GET_USERID;
        pc64_log("acio: player %d's pass taken by the game: the reader empty until the next touch", two ? 2 : 1);
    }
    if (r->card_at && r->ejected_at && GetTickCount() - r->ejected_at <= MOUTH_MS) {   // out, at the mouth
        r->state = EJECT_CHECK;
        r->st.front_sensor = 1, r->st.rear_sensor = 0;
    } else if (r->card_at && r->ejected_at) {
        // the pass taken: the reader asleep and empty until the game wakes it (INIT)
        r->card_at = 0, r->ejected_at = 0;
        memset(r->st.uid, 0, 8);
        r->st.front_sensor = r->st.rear_sensor = 0;
        r->state = SLEEP;
    } else if (r->card_at) {
        r->state = r->ended ? END : ACTIVE;
        r->st.front_sensor = r->st.rear_sensor = 1;
    } else if (r->state == STEP || r->state == ACTIVE) {
        r->state = CLOSE_EJECT;
    }
}

#define A __cdecl
static char A begin_(size_t dev, const char *ver, unsigned *val, size_t flags, void *p, size_t baud) {
    (void)dev, (void)ver, (void)val, (void)flags, (void)p;
    pc64_log("acio: the game opens its card readers (%llu baud): HIRAKU's two, with their 10-keys", (unsigned long long)baud);
    return 1;
}
static int A end_(int a) { (void)a; return 1; }
static int A end_get_status_(int a) { (void)a; return 1; }
static void *A get_rs232c_status_(char *p, int a) { (void)a; return memset(p, 0, 88); }
static const char *A get_version_string_(void) { return "1.25.0"; }
static int A is_active2_(int a, int *b, int c) {
    (void)a, (void)c;
    if (b) *b = 6;
    return 1;
}
static char A cardunit_init_(int unit) { trace("cardunit_init", unit, 0); return 1; }
static char A cardunit_init_isfinished_(int unit, DWORD *st) {
    (void)unit;
    if (st) *st = READY;
    return 1;
}
static char A power_supply_off_(int unit) { (void)unit; return 1; }
static char A device_control_isfinished_(int unit, DWORD *a) { (void)unit; if (a) *a = 0; return 1; }
static char A get_keep_alive_error_(int unit, DWORD *a) {
    (void)unit;
    if (a) *a = 0;
    return 0;
}
static int A send_keep_alive_packet_(int a, int b, int c) { (void)a, (void)b, (void)c; return 0; }
static char A get_status_(void *out, int unit) {
    EnterCriticalSection(&g_lock);
    struct reader *r = reader(unit);
    update(unit);
    trace("get_status", unit, r->state);
    r->st.state = (uint8_t)r->state;
    memcpy(out, &r->st, sizeof r->st);
    LeaveCriticalSection(&g_lock);
    return 1;
}
static char A req_uid_(int unit) {
    EnterCriticalSection(&g_lock);
    struct reader *r = reader(unit);
    trace("req_uid", unit, r->state);
    if (r->taken_at && !r->ejected_at) r->taken_at = (GetTickCount() - TOUCH_MS - 2) | 1;   // a new ask: the touch is over
    r->state = GET_USERID;
    update(unit);
    LeaveCriticalSection(&g_lock);
    return 1;
}
static int A req_uid_isfinished_(int unit, DWORD *st) {
    EnterCriticalSection(&g_lock);
    struct reader *r = reader(unit);
    update(unit);
    trace("req_uid_isfinished", unit, r->state);
    if (r->state == ACTIVE) r->state = END;
    if (st) *st = (DWORD)r->state;
    LeaveCriticalSection(&g_lock);
    return 1;
}
// a FeliCa card is any but an ISO 15693 one (E0 04 ...): its number, then a byte saying it's FeliCa
static char A get_uid_felica_(int unit, char *card) {
    EnterCriticalSection(&g_lock);
    struct reader *r = reader(unit);
    trace("get_uid_felica", unit, r->state);
    if (r->card_at && !r->taken_at) r->taken_at = GetTickCount() | 1;
    memcpy(card, r->st.uid, 8);
    card[8] = (char)!(r->st.uid[0] == 0xe0 && r->st.uid[1] == 0x04);
    const char ok = r->state != ERR_GETUID;
    LeaveCriticalSection(&g_lock);
    return ok;
}
static int A workflow_(int w, int unit) {
    EnterCriticalSection(&g_lock);
    struct reader *r = reader(unit);
    trace(unit == 2 ? "workflow (reader 2)" : "workflow", w, r->state);
    if (w != STEP) r->ended = 0;
    switch (w) {
    case END: r->state = END, r->ended = 1; break;   // the reading ended, the pass still in
    case STEP: if (r->card_at) r->state = STEP; break;   // an empty reader stays as it is
    case SLEEP: r->state = SLEEP; break;
    case INIT: r->state = READY; break;
    case START: r->state = r->card_at ? ACTIVE : READY; break;
    case EJECT:
        if (r->card_at) { if (!r->ejected_at) r->ejected_at = GetTickCount(); }
        break;
    case CLOSE_EJECT:   // the pass pushed out as by EJECT
        if (r->card_at && !r->ejected_at) r->ejected_at = GetTickCount();
        r->state = r->card_at ? EJECT_CHECK : SLEEP;
        break;
    case CLOSE_END: r->state = SLEEP; break;
    case GET_USERID: r->state = GET_USERID; break;
    default: break;
    }
    update(unit);
    const int s = r->state;
    LeaveCriticalSection(&g_lock);
    return s;
}

void pc64_acio_install(HMODULE game) {
    InitializeCriticalSection(&g_lock);
    static const struct { const char *name; void *fn; } calls[] = {
        {"ac_io_begin", (void *)begin_},
        {"ac_io_end", (void *)end_},
        {"ac_io_end_get_status", (void *)end_get_status_},
        {"ac_io_get_rs232c_status", (void *)get_rs232c_status_},
        {"ac_io_get_version_string", (void *)get_version_string_},
        {"ac_io_is_active2", (void *)is_active2_},
        {"ac_io_icca_cardunit_init", (void *)cardunit_init_},
        {"ac_io_icca_cardunit_init_isfinished", (void *)cardunit_init_isfinished_},
        {"ac_io_icca_device_control_iccard_power_supply_off", (void *)power_supply_off_},
        {"ac_io_icca_device_control_isfinished", (void *)device_control_isfinished_},
        {"ac_io_icca_get_keep_alive_error", (void *)get_keep_alive_error_},
        {"ac_io_icca_send_keep_alive_packet", (void *)send_keep_alive_packet_},
        {"ac_io_icca_get_status", (void *)get_status_},
        {"ac_io_icca_req_uid", (void *)req_uid_},
        {"ac_io_icca_req_uid_isfinished", (void *)req_uid_isfinished_},
        {"ac_io_icca_get_uid_felica", (void *)get_uid_felica_},
        {"ac_io_icca_workflow", (void *)workflow_},
    };
    int n = 0, missing = 0;
    for (size_t i = 0; i < sizeof calls / sizeof *calls; i++) {
        if (pc64_import(game, "libacio.dll", calls[i].name, calls[i].fn)) n++;
        else missing++;
    }
    if (n) pc64_log("a 64-bit PC IIDX's card readers through libacio (the older cabinet's): %d calls answered%s", n,
                    missing ? ", some the game doesn't import" : "");
}
