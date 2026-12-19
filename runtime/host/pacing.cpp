// SPDX-License-Identifier: GPL-3.0-or-later
#include "pacing.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unordered_set>
#include <vector>

#include "../core/prof.h"
#include "../shell/logall.h"
#include "../shell/smoothgate.h"
#ifdef _WIN32
#include "dwm.h"
#include "swapchain.h"
#endif

#ifdef HK_WITH_WAYLAND
#include <poll.h>
#include <wayland-client.h>

#include "fifo-v1-client.h"
#include "presentation-time-client.h"
#include "content-type-v1-client.h"
#endif

namespace hk::host::pacing {

namespace {

bool g_smooth_motion = false;  // set_smooth_motion: the game at its own speed, every refresh a picture (fifo)
bool g_exact = false;          // ... and in use (fifo-v1 and presentation-time there, or DWM's vblank)
bool g_whole = false;          // set_whole_refreshes: a whole number of refreshes a frame where it nearly fits
bool g_dwm = false;            // Windows: DWM says when the display refreshes (dwm.h)
double g_frame_at = 0;         // exact speed: when the current frame's moment is, on the steady clock (ns)
double g_period_ns = 0;        // exact speed: the game's frame period (ns), the last one seen
double g_max_skew = 0.03;   // the most the game's speed may change (pop'n at 60 Hz: 2.6 %); HK_DISPLAY_SYNC_SKEW
bool g_smooth_asked = false;   // set_smooth_asked: --smooth-motion songs (g_smooth_motion: in a song now)
bool g_far = false;            // ... locking would change the game's speed more than 0.5 % (smoothgate.h): exact outside songs too
double g_lock_change = 0;      // ... that change, the last frame's
uint64_t n_outside_exact = 0, n_outside_locked = 0;   // frames outside songs at exact speed, locked
// set_no_in_between: smooth motion asked for, but the core makes no in-between pictures for this game
// (shell/core.h makes_in_between). At its own exact rate each frame's picture would stand for its
// moment alone, on whichever refreshes the moments fall: a game a few tens of ppm off the display (120
// Hz on a display at 119.985) drifts across the refreshes, and while a frame's moment is within the
// vblank reading's jitter of a refresh, the frames' refreshes flip between 1 and 0 for seconds (a
// frame not shown, the one before it shown twice: the notes' motion uneven, then steady again;
// modelled in tests/host/test_pacing.cpp, drift()). Where the rate fits (locking
// changes it 0.5 % or less, smoothgate.h) each frame is held for its whole refreshes instead, as
// without smooth motion; where it doesn't (the far case), the exact rate as before
bool g_no_between = false;
bool g_no_between_said = false;
// exact speed: the frames given no refresh, and (the game's rate within the skew of a whole number n of
// refreshes) those given more than n (or than the rate's ceiling), and the stretches they came in (one
// less than a second after the last: the same stretch), for the exit report
uint64_t n_exact_frames = 0, n_off_none = 0, n_off_more = 0, n_off_stretches = 0;
double g_off_last = -1, g_off_start = 0, g_off_longest = 0;   // (frame moments, ns)
constexpr int64_t MS = 1'000'000;

SDL_Window *g_win = nullptr;
bool g_enabled = false, g_active = false, g_fresh = true;
int64_t g_T = 0;               // the display's refresh period, ns (0: unknown)
bool g_T_exact = false;        // from the compositor's presentation feedback
int g_k = 1;                   // refreshes per frame
double g_speed = 1.0;
double g_game_hz = 0;

int64_t g_target = 0;          // the vblank the current frame is for (steady clock, ns)
int64_t g_lead = 0;            // commit this long before it (negative: after it)
bool g_lead_set = false;
bool g_settled = false;        // a frame came late while the lead was coming down: keep it
int g_streak = 0;              // frames on time since the lead last changed
int g_quiet = 0;               // (DXGI) frames since the lead last went up
// (DXGI) The lead a window of ten was last missed at, and the quiet minutes it stays the least the
// lead is let down to: with real misses the let-down crept back to the lead that had missed and
// missed there again (a cabinet, 2026-12-12: 141 let-downs, 48 raises in 80 minutes, a quarter of
// the late pictures ready and presented on time at a lead let down too far). Forgotten after
// LEAD_FLOOR_KEEP quiet minutes (a stall's miss doesn't hold the lead up for good).
// HK_PACING_LEAD_FLOOR=0: as before
int64_t g_lead_floor = INT64_MIN;
int g_lead_floor_quiet = 0;
bool g_lead_floor_on = true;
constexpr int LEAD_FLOOR_KEEP = 10;
int64_t g_budget = 4 * MS;     // the burst starts this long before its commit
std::vector<int64_t> g_samples;   // recent burst + draw times
size_t g_sample_at = 0;
int64_t g_burst_start = 0;
bool g_overrun = false;        // this frame wasn't ready at its commit time
// Wayland fifo-v1: a picture committed after the compositor's deadline is shown a refresh late, and
// every picture after it, each held behind the one before by its barrier, comes a refresh late too,
// for good. It was caught up by the machine waiting a refresh (presented(): a "miss"), which took a
// refresh of sound out of the queue: with a 5 ms queue at 240 Hz, a break each time (pop'n music 14
// with its high frame rate, 2026-11-16: 157 catch-ups, 153 breaks in 6 minutes), and each also raised
// the lead for good (to 117 ms), though the deadline had not moved. Now the commit after a late one
// doesn't wait for the barrier: it is taken with the late one at the same refresh (an empty hold
// commit, nothing lost; or the next frame's picture, the late one never shown), and the game keeps
// its time. HK_PACING_DRAIN=0: the old way, to compare.
const bool g_drain = !getenv("HK_PACING_DRAIN") || strcmp(getenv("HK_PACING_DRAIN"), "0") != 0;
[[maybe_unused]] bool g_drop = false;   // the next commit doesn't wait for the fifo barrier
bool g_overrun_seen = false;   // a late commit since the last window was judged (its miss: the game's, not the deadline's)
// testing: HK_PACING_STALL=N,MS: every Nth frame's burst runs MS ms long (a stall, as the game's)
int g_stall_every = 0;
double g_stall_ms = 0;

uint64_t n_fresh_starts = 0;   // (fresh_starts)
uint64_t n_frames = 0, n_presented = 0, n_on_time = 0, n_late = 0, n_overrun = 0, n_resync = 0, n_discarded = 0,
         n_moved = 0;
uint64_t n_extra = 0, n_extra_shown = 0, n_extra_late = 0, n_extra_discarded = 0;   // the frames' other refreshes' commits (commit_extra)
// how many refreshes after the one meant each frame's own picture, and each of its other refreshes'
// pictures, reached the screen (-1 to 3 and more: the report). The same number for all is a steady
// picture a little later; a mix of them is pictures out of step: judder (2026-11-16, pop'n music 3 at
// 240 Hz: half of the in-between pictures a refresh late, the report saying no more)
uint64_t n_frame_off[5] = {}, n_extra_off[5] = {};
void count_off(uint64_t *hist, int64_t late) {
    if (g_T <= 0) return;
    const long o = std::lround((double)late / (double)g_T);
    hist[std::clamp(o, -1L, 3L) + 1]++;
}
// each frame's own picture from its commit to the screen, in half milliseconds (the last: 100 ms and
// more): the report's mean and percentiles. "At best" alone said nothing of pictures waiting behind
// others in the compositor's queue (2026-11-26: a lead of 39.5 ms at exit, the pictures all "a
// refresh or more before the one meant": shown at once, or queued for nine refreshes?)
uint32_t n_to_screen[201] = {};
double sum_to_screen = 0;
void count_to_screen(int64_t d) {
    if (d < 0) return;
    n_to_screen[std::min<int64_t>(d / (MS / 2), 200)]++;
    sum_to_screen += (double)d / (double)MS;
}
uint64_t n_shown = 0, n_zero_copy = 0;   // every frame's presentation feedback, either mode: shown, and
                                         // of them scanned out straight from our buffer (not composited)
std::string g_state;           // the last announced state, to print changes once
bool g_debug = getenv("HK_PACING_DEBUG") != nullptr;

uint64_t g_waited_in[prof::NCAT] = {};
uint64_t g_waited_by[NWAIT] = {};

// The log's account of the picture path (Burst): when the frame's own picture was handed over (0:
// not since the last burst), the waits by then, and how late it was for its commit time
int64_t g_handed = 0, g_handed_late = 0;
uint64_t g_handed_waits[NWAIT] = {};
Burst g_burst;

void handed(int64_t at, int64_t late) {
    g_handed = at, g_handed_late = late;
    std::copy(g_waited_by, g_waited_by + NWAIT, g_handed_waits);
}

// The log's account of the schedule (2026-12-11: the 64-bit PC beatmania IIDX on a 120 Hz cabinet,
// 1.3 % of its pictures shown a refresh late, in stretches of 20-60 s after each scene change and
// none for the rest of a song, the frames' own work on time). What moves the commit point and what
// a late picture had of room: each move of the lead (why, before and after), each re-sync and fresh
// start (why, how far behind, the frames' moments put on their refresh), each change of the burst
// budget, and each picture shown a refresh or more after the one meant, with the room from its
// burst's start to its commit time (with --game-ahead the game draws its next picture in it: the
// GPU's too), its frame's first refresh after its moment, how long after the last re-sync, when its
// picture was handed over against its commit time, and when it was presented. A few of each (all,
// up to logall::kMost, with HK_LOG_ALL_SLOW=1); at exit the frames shown late by that room and by
// the time since the last re-sync (describe())
enum Said { SAID_LEAD, SAID_SEARCH, SAID_RESYNC, SAID_BUDGET, SAID_LATE, NSAID };
int g_said[NSAID] = {};
void (*g_test_log)(const char *) = nullptr;   // (testing: the lines here instead of stderr)
int64_t g_log_t0 = 0;                         // init(): the log's seconds are from there
bool say(Said kind) {
    const int most = logall::on() ? logall::kMost : kind == SAID_SEARCH ? 8 : 30;
    if (g_said[kind] >= most) return false;
    g_said[kind]++;
    return true;
}
void line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int64_t now_ns();
void line(const char *fmt, ...) {
    char b[600];
    const int n = snprintf(b, sizeof b, "display sync (%.1f s): ", g_log_t0 ? (double)(now_ns() - g_log_t0) / 1e9 : 0.0);
    va_list a;
    va_start(a, fmt);
    vsnprintf(b + n, sizeof b - (size_t)n, fmt, a);
    va_end(a);
    if (g_test_log) g_test_log(b);
    else fprintf(stderr, "%s\n", b);
}
const char *g_fresh_why = "the start";        // why g_fresh was set (the next fresh start's line)
uint64_t g_resync_frame = 0;                  // n_frames at the last re-sync or fresh start
int64_t g_resync_at = 0;                      // ... and when (0: none yet)
int64_t g_burst_began = 0;                    // the latest burst's start (wait_next; g_burst_start goes to 0 at its end)
// HK_PACING_ROOM_MS=N (a test switch for an A/B on a cabinet, off by default): the burst budget never
// under N ms, so a frame's burst, and with --game-ahead the game's next picture, starts at least that
// long before its commit time
int64_t g_room_floor = 0;
// Each frame's own picture as committed (wait_commit, commit_queued), for its late line and the exit's
// counts when its refresh's feedback comes: found by its target
struct Commit {
    int64_t target = 0, burst = 0, at = 0, handed_late = 0;
    int64_t present_late = INT64_MIN;   // (Windows, queued) presented this long after its time
    int64_t since_ns = -1;              // after the last re-sync (-1: none)
    double delta = -1;                  // at the game's own speed: its first refresh after its moment, ns (-1: locked)
    uint64_t frame = 0;
    int64_t budget = 0, lead = 0;
};
Commit g_commits[64];
size_t g_commit_n = 0;
Commit *commit_of(int64_t target) {
    for (size_t i = 0; i < 64 && i < g_commit_n; i++) {
        Commit &c = g_commits[(g_commit_n - 1 - i) % 64];
        if (c.target == target) return &c;
    }
    return nullptr;
}
// the frames presented, and those shown a refresh or more late, by the room from their burst's start
// to their commit time (ms: under 1, 1-2, 2-3, 3-4, 4-5, 5-6, 6-8, 8 and more) and by the time since
// the last re-sync (s: under 5, 5-15, 15-30, 30-60, 60-120, 120 and more)
constexpr int ROOM_BINS = 8, SINCE_BINS = 6;
uint64_t n_room[ROOM_BINS] = {}, n_room_late[ROOM_BINS] = {}, n_since[SINCE_BINS] = {}, n_since_late[SINCE_BINS] = {};
int room_bin(int64_t room) {
    const double ms = (double)room / 1e6;
    return ms < 1 ? 0 : ms < 2 ? 1 : ms < 3 ? 2 : ms < 4 ? 3 : ms < 5 ? 4 : ms < 6 ? 5 : ms < 8 ? 6 : 7;
}
int since_bin(int64_t ns) {
    const double s = (double)ns / 1e9;
    return s < 5 ? 0 : s < 15 ? 1 : s < 30 ? 2 : s < 60 ? 3 : s < 120 ? 4 : 5;
}

}  // namespace

void waited(uint64_t ticks, Wait kind) {
    prof::g_wait_ticks += ticks;
    if (prof::g_open >= 0) g_waited_in[prof::g_open] += ticks;
    g_waited_by[(int)kind] += ticks;
}
const uint64_t *waited_in() { return g_waited_in; }
const uint64_t *waited_by() { return g_waited_by; }
const Burst &last_burst() { return g_burst; }

namespace {

// testing (tests/host/test_pacing.cpp): a made-up clock in place of the steady one, and its sleep,
// so a whole game loop (wait_next, frame, wait_commit, commit) runs against a modelled compositor
int64_t (*g_test_now)() = nullptr;
void (*g_test_sleep)(int64_t ns) = nullptr;
// (and, with g_dwm set, a made-up DWM vblank reading in place of dwm::vblank's: its time and period)
[[maybe_unused]] bool (*g_test_vblank)(int64_t &v, int64_t &p) = nullptr;
int64_t now_ns() { return g_test_now ? g_test_now() : (int64_t)prof::now_ns(); }
void delay(int64_t ns) {
    if (g_test_sleep) g_test_sleep(ns);
    else SDL_DelayPrecise((Uint64)ns);
}

// (the clock as it was read on the way in: the log's)
int64_t sleep_until(int64_t t, Wait kind) {
    const int64_t now = now_ns();
    int64_t d = t - now;
    if (d <= 0) return now;
    const uint64_t w0 = prof::ticks();
    delay(d);
    waited(prof::ticks() - w0, kind);
    return now;
}

// testing: HK_DISPLAY_HZ=N, the refresh rate of a display that gives none (SDL's offscreen driver:
// the rigs that try display sync and its log lines without a screen)
const double g_test_hz = getenv("HK_DISPLAY_HZ") ? atof(getenv("HK_DISPLAY_HZ")) : 0;

// The display mode's refresh period, ns (0: unknown)
int64_t mode_period() {
    if (!g_win) return 0;
    const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(g_win));
    const int64_t test = g_test_hz > 0 ? (int64_t)(1e9 / g_test_hz + 0.5) : 0;
    if (!m) return test;
    if (m->refresh_rate_numerator > 0 && m->refresh_rate_denominator > 0)
        return (int64_t)(1e9 * m->refresh_rate_denominator / m->refresh_rate_numerator + 0.5);
    return m->refresh_rate > 0 ? (int64_t)(1e9 / m->refresh_rate + 0.5) : test;
}

void refresh_from_mode() {
    if (const int64_t t = mode_period(); t > 0) g_T = t;
}

// DWM's vblank at `v`, the refresh period `p` (Windows; or the test's): the period, and the grid's
// phase (the commits' targets on it)
[[maybe_unused]] void vblank_seen(int64_t v, int64_t p) {
    g_T = p;
    if (g_target > 0) g_target -= (g_target - v) - std::llround((double)(g_target - v) / (double)p) * p;
    else g_target = v;
}

#ifdef _WIN32
// DWM's refresh period is its estimate, not the mode's: after a stall, in fullscreen and on a
// variable-refresh display it wanders (a 120 Hz cabinet's read 86 to 114 Hz, 2026-10-23: display
// sync turned off and on with it ~200 times a run, the grid it aims frames at moving each time).
// The mode's rate decides; DWM's refines it, smoothed, while it is within 0.5 % of the mode's.
int64_t g_dwm_lo = 0, g_dwm_hi = 0;   // DWM's own periods seen, for the report
int64_t dwm_period(int64_t p) {
    g_dwm_lo = g_dwm_lo ? std::min(g_dwm_lo, p) : p, g_dwm_hi = std::max(g_dwm_hi, p);
    const int64_t m = mode_period();
    if (m > 0 && std::llabs(p - m) > m / 200) p = m;
    return g_T > 0 && std::llabs(g_T - p) <= p / 200 ? g_T + (p - g_T) / 64 : p;
}
#endif

// Print the state when it changes (`key`: what counts as a change), not every flutter of the rates.
std::string g_key;
void announce(const std::string &key, const std::string &s) {
    g_state = s;
    if (key == g_key) return;
    g_key = key;
    fprintf(stderr, "display sync: %s\n", s.c_str());
}

// A frame reached the screen at `t` (steady clock), committed at `committed`. The compositor
// shows a frame at the first refresh its deadline allows (and with fifo-v1 never before the
// previous frame's last refresh), so the time from commit to screen falls as the commit moves
// later, until a commit misses the deadline: from then on every frame comes a refresh later
// (with fifo, the queue moved; without, until the next frame). Measured at 240 Hz on KWin: about
// 8 ms at best, and the deadline wanders by up to a refresh with KWin's render-time estimate.
// So: start half a refresh ahead; move the commit later, a 32nd of a refresh every 20 frames,
// until commit-to-screen (the median of 10) is a refresh slower than the best: a miss. Then catch
// up (the grid moves a refresh later: the machine waits one refresh, the sound queue absorbs it)
// and commit a 32nd plus 1.5 ms earlier, and stay. Each later miss adds 0.75 ms.
// A window is judged by how long after the refresh it was meant for its pictures came (t - target),
// not by their commit to the screen. A picture is shown at the first refresh after its commit that
// the deadline allows, so commit to screen is the lead less whole refreshes: it rose with every
// raise of the lead (until it passed a refresh and fell by one) while its best stayed where the lead
// was lowest. After the first miss it sat a 32nd plus 1.5 ms over the best; at 240 Hz, where half a
// refresh is 2.08 ms, one more real miss (0.75 ms) put the windows after it over the line: each a
// "miss", a refresh skipped and 0.75 ms more lead (2026-11-22, a 240 Hz display with fifo: leads of
// 9.6 to 85.5 ms at exit, moved 10 to 118 times, 0.75 ms a move; at 35.6 ms, 41364 of 42088 pictures
// shown a refresh or more before the one meant). At 60 and 120 Hz it took more real misses. The time
// after the refresh meant is whole refreshes (the grid kept on the vblanks), the same whatever the
// lead but for one fewer each time the lead passes a refresh; a miss still puts it one more
int g_skip = 5;                // presented frames ignored (the window settling, or after a catch-up)
bool g_sweep = getenv("HK_PACING_SWEEP") != nullptr;   // testing: keep moving the commit, to map the deadline
int64_t g_prev_t = 0;          // the previous presented frame, 0 after a gap
int g_prev_k = 0;              // ... and its refreshes
int64_t g_best = 0;            // the shortest commit-to-screen median (0: none yet; the report's)
int64_t g_best_late = 0;       // (Wayland) the least median time after the refresh meant (with g_best)
std::vector<int64_t> g_window; // commit-to-screen times for the next median
std::vector<int64_t> g_late;   // how late each picture reached the screen after its refresh
constexpr int64_t MARGIN = 3 * MS / 2;
bool g_dxgi = false;           // presented through the DXGI swap chain (Windows: dxgi_feedback())
bool g_fifo_on = false;        // presented through Wayland's fifo-v1 (each commit held behind the one before)
// (not at the game's own speed, smooth motion's: there each frame starts at its own moment
// (wait_next), so a catch-up moving the grid a refresh never held the machine; it is what puts each
// in-between picture's moment on the refresh it shows on. Dropped there instead, all of pop'n music
// 3's in-between pictures at 240 Hz came a refresh after the moment each was drawn for)
bool draining() { return g_fifo_on && g_drain && !(g_active && g_exact); }
// At the game's own speed with fifo, a late commit was left in the chain: each commit held behind the
// one before, the pictures after it all a refresh late, until a window of ten judged without a late
// commit in it (14 frames at the least) caught it up. A game with hold-ups every 14 frames or so (the
// 64-bit PC beatmania IIDX at 120 Hz on a 240 Hz display, 2026-11-26: commit to screen p50 9.5 ms
// against 4.6 at best, 828 late commits in 226 s) had its pictures a refresh late most of the time;
// modelled (tests/host/test_pacing.cpp, loop()), commit to screen 8.8 ms where 5.8 was possible.
// Now the commit after a late one doesn't wait for the barrier there either, as when locked: it is
// the frame's own next commit (its hold, or its first in-between picture, taken at the late
// picture's refresh, which is its own refresh when the late one was a refresh late), not the next
// frame's, so the grid and each in-between picture's moment stay as they were (the note above).
// And the frames' moments are put on the display's vblanks as the grid is at a start (g_align): left
// where the first frame's clock read put them, each frame's first refresh came up to a refresh after
// its moment (2.8 ms of 4.17 in the model), the burst that long before it, its controls that much
// older. HK_PACING_EXACT_CATCHUP=0: as before, to compare
bool g_exact_catch = !getenv("HK_PACING_EXACT_CATCHUP") || strcmp(getenv("HK_PACING_EXACT_CATCHUP"), "0") != 0;
bool exact_catch() { return g_fifo_on && g_drain && g_exact_catch && g_active && g_exact; }
[[maybe_unused]] bool drains_late() { return draining() || exact_catch(); }   // (its caller is Wayland's)
int g_align = 0;               // exact speed: presented pictures left that move the frames' moments with the grid
bool g_missed_once = false;    // exact speed: the last window judged was a miss (caught up, the lead left alone)
[[maybe_unused]] void presented(int64_t t, int64_t committed, int64_t target, bool overrun, int64_t refresh, int k) {
    n_presented++;
    if (refresh > 0) g_T = refresh, g_T_exact = true;
    if (!g_active || g_T <= 0) return;
    int64_t e = t - target;
    count_off(n_frame_off, e);
    // (the log's: its room and time since the last re-sync; a late one's line)
    if (const Commit *c = target ? commit_of(target) : nullptr) {
        const long off = std::lround((double)e / (double)g_T);
        const int rb = room_bin(c->at - c->burst), sb = c->since_ns >= 0 ? since_bin(c->since_ns) : -1;
        n_room[rb]++, n_room_late[rb] += off >= 1;
        if (sb >= 0) n_since[sb]++, n_since_late[sb] += off >= 1;
        if (off >= 1 && now_ns() - g_log_t0 >= 10'000'000'000 && say(SAID_LATE)) {   // (not the start-up's, as the slow-frame lines)
            char handed[96] = "", present[96] = "", delta[96] = "";
            if (c->handed_late) snprintf(handed, sizeof handed, "; its picture handed over %.2f ms %s its commit time", std::fabs((double)c->handed_late) / 1e6,
                                         c->handed_late > 0 ? "after" : "before");
            if (c->present_late != INT64_MIN) snprintf(present, sizeof present, ", presented %.2f ms after it", (double)c->present_late / 1e6);
            if (c->delta >= 0) snprintf(delta, sizeof delta, " + the frame's first refresh %.2f ms after its moment", c->delta / 1e6);
            line("frame %llu's picture shown %ld refresh%s after the one meant%s: its burst started %.2f ms before its commit time (the "
                 "budget %.2f%s), %.1f s after the last re-sync%s%s; lead %.2f ms, commit to screen %.2f ms",
                 (unsigned long long)c->frame, off, off == 1 ? "" : "es", overrun ? " (not ready in time)" : "", (double)(c->at - c->burst) / 1e6,
                 (double)c->budget / 1e6, delta, c->since_ns >= 0 ? (double)c->since_ns / 1e9 : -1.0, handed, present, (double)c->lead / 1e6,
                 (double)(t - committed) / 1e6);
        }
    }
    const int64_t on_grid = (e - std::llround((double)e / (double)g_T) * g_T) / 8;
    g_target += on_grid;   // keep the grid on the real vblanks
    if (g_align > 0 && exact_catch()) g_frame_at += (double)on_grid, g_align--;
    const int64_t prev = g_prev_t, d = t - committed;
    g_prev_t = t;
    count_to_screen(d);
    if (prev) {   // the cadence, for the report: did the previous frame stay up its k refreshes?
        if (std::llround((double)(t - prev) / (double)g_T) == g_prev_k) n_on_time++;
        else n_late++;
    }
    g_prev_k = k;
    if (g_debug) fprintf(stderr, "pacing: commit to screen %.3f ms, %.3f ms after its refresh, lead %.2f ms, overrun %d\n", d / 1e6, e / 1e6, g_lead / 1e6, (int)overrun);
    if (overrun) {   // committed late: says nothing about the deadline
        // (DXGI: and the pictures after it may still be queued behind it, shown late with their
        // own commits on time: not a deadline missed either; counted as such, each of a game's
        // stalls raised the lead for good, past a refresh, and the swap chain's queue backed up)
        // (Wayland fifo: the pictures after it no longer queue behind it, the next commit taken with
        // it, but any of them judged with it would still be the game's lateness)
        // Among the pictures skipped after a catch-up or an earlier late commit, too: it was let go
        // with them, unseen, and the window after it, missed for the game's lateness, raised the lead
        // as the deadline's (a stall every 16-20 frames at 240 Hz, smooth motion's fifo: up at each
        // one, without end). A game late every 4 pictures or more often is then never judged: no
        // window of its says anything of the deadline
        if (g_dxgi || g_fifo_on) g_skip = std::max(g_skip - 1, 4), g_window.clear(), g_late.clear();
        else if (g_skip > 0) g_skip--;
        g_overrun_seen = true;
        return;
    }
    if (g_skip > 0) {
        g_skip--;
        return;
    }
    // A miss: on Wayland, the pictures came half a refresh later after the refresh each was meant
    // for than at their best (the frame waited a refresh more). DXGI's swap chain queues pictures, so a picture presented at
    // any point of a refresh shows at the next and its commit to the screen says nothing (judged so,
    // the lead only grew: 219 ms on a cabinet); there a miss is a picture shown after the refresh
    // it was meant for
    g_window.push_back(d);
    g_late.push_back(t - target);
    if (g_window.size() >= 10) {
        std::nth_element(g_window.begin(), g_window.begin() + 5, g_window.end());
        const int64_t median = g_window[5];
        g_window.clear();
        std::nth_element(g_late.begin(), g_late.begin() + (long)g_late.size() / 2, g_late.end());
        const int64_t late = g_late[g_late.size() / 2];
        g_late.clear();
        const bool first = !g_best;
        if (first || median < g_best) g_best = median;
        bool missed = false;
        if (g_dxgi) missed = late > g_T / 2;
        else if (first || late < g_best_late) g_best_late = late;
        else missed = late > g_best_late + g_T / 2;
        // Wayland fifo: a miss after a late commit is the pictures still a refresh behind it (smooth
        // motion's, which go on queueing); caught up, but the deadline hasn't moved: the lead stays,
        // neither raised nor let down by this window (it falling through to the step below, a window
        // that says nothing of the deadline counted towards a later commit: with late commits often
        // enough the lead came down to two refreshes after the vblank and settled there). A deadline
        // that really moved while the game stalls this often is not seen until the stalls stop
        const bool games = g_fifo_on && g_overrun_seen;
        g_overrun_seen = false;
        if (missed && !g_sweep && games) {
            if (draining()) g_drop = true;
            else g_target += g_T;
            g_skip = 6;
            g_streak = 0;
            return;
        }
        // At the game's own speed (HK_PACING_EXACT_CATCHUP), settled: a first miss is caught up and the
        // lead left alone; only a second in a row raises it. One alone was the compositor's own miss
        // (its picture a refresh late, the chain behind it after it), caught up by the catch-up
        // alone; a deadline that moved misses again. Each raised the lead 0.75 ms for good (the
        // 240 Hz display: 38 raises in 226 s, a lead of 29.9 ms, the pictures' commit a refresh and
        // more before the compositor needed them; modelled with a miss of the compositor's every
        // 500 commits: 5 raises in 120 s, commit to screen 9.6 ms where 5.0 would do)
        if (missed && !g_sweep && exact_catch() && g_settled && !g_missed_once && say(SAID_LEAD))
            line("a window of ten missed (its median picture %.2f ms after the refresh meant): caught up, the lead %.2f ms left (a second miss in a "
                 "row raises it)", (double)late / 1e6, (double)g_lead / 1e6);
        if (missed && !g_sweep && exact_catch() && g_settled && !g_missed_once) {
            g_target += g_T;
            g_missed_once = true;
            g_skip = 6;
            g_streak = 0;
            return;
        }
        if (missed && !g_sweep) {   // a miss: catch up, then commit earlier
            // Wayland fifo: the next commit taken with the late one; the machine keeps its time
            if (draining()) g_drop = true;
            else g_target += g_T;
            const int64_t was = g_lead;
            if (g_dxgi && g_settled && g_lead_floor_on) g_lead_floor = was + g_T / 32, g_lead_floor_quiet = 0;   // (the lead floor)
            g_lead += g_settled ? MARGIN / 2 : g_T / 32 + MARGIN;
            // DXGI: under a refresh. Earlier, each picture would wait in the swap chain's queue
            // behind the last, two deep, and a present that found it full waited a refresh
            if (g_dxgi) g_lead = std::min(g_lead, g_T - MS);
            if (say(SAID_LEAD))
                line("lead %.2f -> %.2f ms%s: a window of ten missed (its median picture %.2f ms after the refresh meant, commit to screen %.2f ms; "
                     "the best %.2f), caught up a refresh", (double)was / 1e6, (double)g_lead / 1e6, g_settled ? "" : ", settled",
                     (double)late / 1e6, (double)median / 1e6, (double)g_best / 1e6);
            g_settled = true;
            g_skip = 6;
            g_quiet = 0;
            n_moved++;
            g_missed_once = false;
            return;
        }
        g_missed_once = false;
    }
    if ((!g_settled || g_sweep) && ++g_streak >= 20) {
        g_lead -= g_T / 32, g_streak = 0;
        if (say(SAID_SEARCH)) line("lead %.2f -> %.2f ms: twenty pictures on time while the deadline is looked for", (double)(g_lead + g_T / 32) / 1e6, (double)g_lead / 1e6);
        if (g_lead < -g_T * 2) g_settled = true;   // no deadline found in two refreshes: stay
    }
    // DXGI, settled: a minute of frames without a miss lets the lead down a little, so a miss the
    // lead was raised for that wasn't the deadline's (a stall's) doesn't keep it up for good
    if (g_dxgi && g_settled && !g_sweep && ++g_quiet >= 3600) {
        // (the lead floor: not under the lead last missed at, until it is forgotten)
        if (g_lead_floor != INT64_MIN && ++g_lead_floor_quiet > LEAD_FLOOR_KEEP) {
            if (say(SAID_LEAD)) line("the lead's least %.2f ms forgotten: %d minutes' pictures without a miss", (double)g_lead_floor / 1e6, LEAD_FLOOR_KEEP);
            g_lead_floor = INT64_MIN;
        }
        const int64_t down = std::max(std::max(g_lead - g_T / 32, (int64_t)0), std::min(g_lead, g_lead_floor));
        if (down != g_lead && say(SAID_LEAD))
            line("lead %.2f -> %.2f ms: 3600 pictures without a miss%s", (double)g_lead / 1e6, (double)down / 1e6,
                 g_lead_floor != INT64_MIN && down == g_lead_floor ? " (to its least: the lead last missed at, and a little)" : "");
        g_lead = down;
        g_quiet = 0;
    }
}

#ifdef HK_WITH_WAYLAND
wl_display *g_wd = nullptr;
wl_event_queue *g_q = nullptr;
wl_display *g_wrap = nullptr;
wl_registry *g_reg = nullptr;
wp_presentation *g_pres = nullptr;
wp_fifo_manager_v1 *g_fifo_mgr = nullptr;
wp_fifo_v1 *g_fifo = nullptr;   // holds each frame for its refreshes (fifo-v1), when the compositor has it
// The surface's content type, "game" (content-type-v1): the compositor may then treat it as one
// (KWin: direct scanout and adaptive sync are for fullscreen games)
wp_content_type_manager_v1 *g_ct_mgr = nullptr;
wp_content_type_v1 *g_ct = nullptr;
wl_surface *g_surface = nullptr;
clockid_t g_clock = CLOCK_MONOTONIC;
// Feedbacks not yet answered: destroyed before the queue, or the compositor's answer arriving
// after shutdown lands on a destroyed queue and libwayland aborts ("Tried to add event to destroyed queue").
std::unordered_set<struct wp_presentation_feedback *> g_live;

struct Pending {
    int64_t target;
    bool overrun;
    int k;
    int64_t committed;
    uint64_t frame = 0;      // (n_frames at the commit)
    bool stand_in = false;   // a hold commit's, standing in for its frame's picture if that's discarded
};
// The last frame whose picture's feedback was discarded: its hold commit, taken with it when not held
// (committed()), may have replaced it in the compositor's queue with the picture still on the screen;
// the hold's feedback then tells when it got there
// (either may come first: the other's kept until it comes)
uint64_t g_picture_gone = UINT64_MAX;
int64_t g_prev_t_gone = 0;   // g_prev_t as the discard found it (the cadence's count goes on through a stand-in)
struct StandIn {
    uint64_t frame = UINT64_MAX;
    int64_t t, committed, target, refresh;
    bool overrun;
    int k;
} g_stand_in;
void stood_in(const StandIn &s) {
    g_picture_gone = UINT64_MAX, g_stand_in.frame = UINT64_MAX;
    if (!g_prev_t) g_prev_t = g_prev_t_gone;
    n_discarded--;
    n_shown++;
    presented(s.t, s.committed, s.target, s.overrun, s.refresh, s.k);
}

int64_t clock_to_steady(int64_t t) {
    timespec ts{};
    clock_gettime(g_clock, &ts);
    return t - ((int64_t)ts.tv_sec * 1'000'000'000 + ts.tv_nsec - (int64_t)prof::now_ns());
}

const wp_presentation_feedback_listener feedback_listener = {
    [](void *, struct wp_presentation_feedback *, wl_output *) {},
    [](void *data, struct wp_presentation_feedback *fb, uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec, uint32_t refresh,
       uint32_t, uint32_t, uint32_t flags) {
        auto *p = (Pending *)data;
        int64_t t = (int64_t)(((uint64_t)sec_hi << 32) | sec_lo) * 1'000'000'000 + nsec;
        if (p->stand_in) {   // the hold's: for its picture, if that one's was discarded
            const StandIn st{p->frame, clock_to_steady(t), p->committed, p->target, (int64_t)refresh, p->overrun, p->k};
            if (g_picture_gone == p->frame) stood_in(st);
            else g_stand_in = st;
            delete p;
            g_live.erase(fb);
            wp_presentation_feedback_destroy(fb);
            return;
        }
        if (p->k < 0) {   // an in-between commit: shown at its refresh, or later
            n_extra_shown++;
            if (clock_to_steady(t) - p->target > g_T / 2) n_extra_late++;
            count_off(n_extra_off, clock_to_steady(t) - p->target);
            delete p;
            g_live.erase(fb);
            wp_presentation_feedback_destroy(fb);
            return;
        }
        n_shown++;
        if (flags & WP_PRESENTATION_FEEDBACK_KIND_ZERO_COPY) n_zero_copy++;
        if (p->k > 0) presented(clock_to_steady(t), p->committed, p->target, p->overrun, refresh, p->k);   // k 0: observe()
        delete p;
        g_live.erase(fb);
        wp_presentation_feedback_destroy(fb);
    },
    [](void *data, struct wp_presentation_feedback *fb) {   // replaced before it was shown, or the window is hidden
        const auto *p = (const Pending *)data;
        if (p->stand_in) {}
        else if (p->k < 0) n_extra_discarded++;
        else {
            g_prev_t_gone = g_prev_t;
            n_discarded++, g_prev_t = 0, g_picture_gone = p->frame;
            if (g_stand_in.frame == p->frame) stood_in(g_stand_in);
        }
        delete (Pending *)data;
        g_live.erase(fb);
        wp_presentation_feedback_destroy(fb);
    },
};

const wp_presentation_listener presentation_listener = {
    [](void *, wp_presentation *, uint32_t clk_id) { g_clock = (clockid_t)clk_id; },
};

const wl_registry_listener registry_listener = {
    [](void *, wl_registry *reg, uint32_t name, const char *iface, uint32_t) {
        if (std::string(iface) == wp_presentation_interface.name) {
            g_pres = (wp_presentation *)wl_registry_bind(reg, name, &wp_presentation_interface, 1);
            wp_presentation_add_listener(g_pres, &presentation_listener, nullptr);
        } else if (std::string(iface) == wp_fifo_manager_v1_interface.name && !getenv("HK_PACING_NO_FIFO")) {
            g_fifo_mgr = (wp_fifo_manager_v1 *)wl_registry_bind(reg, name, &wp_fifo_manager_v1_interface, 1);
        } else if (std::string(iface) == wp_content_type_manager_v1_interface.name) {
            g_ct_mgr = (wp_content_type_manager_v1 *)wl_registry_bind(reg, name, &wp_content_type_manager_v1_interface, 1);
        }
    },
    [](void *, wl_registry *, uint32_t) {},
};

void wayland_init() {
    SDL_PropertiesID props = SDL_GetWindowProperties(g_win);
    g_wd = (wl_display *)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
    g_surface = (wl_surface *)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    if (!g_wd || !g_surface) {
        g_wd = nullptr;
        return;
    }
    // our own queue, so SDL's event handling never sees these objects
    g_q = wl_display_create_queue(g_wd);
    g_wrap = (wl_display *)wl_proxy_create_wrapper(g_wd);
    wl_proxy_set_queue((wl_proxy *)g_wrap, g_q);
    g_reg = wl_display_get_registry(g_wrap);
    wl_registry_add_listener(g_reg, &registry_listener, nullptr);
    wl_display_roundtrip_queue(g_wd, g_q);   // the globals
    wl_display_roundtrip_queue(g_wd, g_q);   // the presentation clock
    if (g_enabled && g_fifo_mgr && g_pres) g_fifo = wp_fifo_manager_v1_get_fifo(g_fifo_mgr, g_surface);
    g_fifo_on = g_fifo != nullptr;
    if (g_ct_mgr) {   // applies from the next commit (the first frame)
        g_ct = wp_content_type_manager_v1_get_surface_content_type(g_ct_mgr, g_surface);
        wp_content_type_v1_set_content_type(g_ct, WP_CONTENT_TYPE_V1_TYPE_GAME);
    }
}

void wayland_shutdown() {
    if (!g_wd) return;
    for (struct wp_presentation_feedback *fb : g_live) {
        delete (Pending *)wl_proxy_get_user_data((wl_proxy *)fb);
        wp_presentation_feedback_destroy(fb);
    }
    g_live.clear();
    if (g_ct) wp_content_type_v1_destroy(g_ct);
    if (g_ct_mgr) wp_content_type_manager_v1_destroy(g_ct_mgr);
    if (g_fifo) wp_fifo_v1_destroy(g_fifo);
    g_fifo_on = false;
    if (g_fifo_mgr) wp_fifo_manager_v1_destroy(g_fifo_mgr);
    if (g_pres) wp_presentation_destroy(g_pres);
    if (g_reg) wl_registry_destroy(g_reg);
    if (g_wrap) wl_proxy_wrapper_destroy(g_wrap);
    if (g_q) wl_event_queue_destroy(g_q);
    g_pres = nullptr, g_reg = nullptr, g_wrap = nullptr, g_q = nullptr, g_wd = nullptr, g_fifo = nullptr, g_fifo_mgr = nullptr;
    g_ct = nullptr, g_ct_mgr = nullptr;
}
#endif

#ifdef _WIN32
// The DXGI swap chain's frame statistics (swapchain.h): the latest picture that reached the screen, and
// when. Each picture is noted with its present number as it goes; the statistics, read before each
// present (the last picture's refresh has come by then) and each frame, name the latest shown, whose
// time goes to presented() as Wayland's feedback does. Those shown between two readings are counted
// without a time (the cadence check then starts again).
// A picture queued for the swap chain's own thread (commit_extra) has a ticket, and its present
// number once that thread has presented it (dxgi::went); the thread reads the statistics before each
// of its presents, where this thread did when it waited there itself (dxgi::seen)
struct Sent {
    uint32_t id;       // 0: queued, not presented yet
    uint32_t ticket;   // (queued ones)
    int64_t target, committed;
    bool overrun;
    int k;   // the frame's refreshes; -1: one of its other refreshes' pictures (commit_extra)
};
std::vector<Sent> g_sent;   // in the order presented
uint32_t g_seen_id = 0, g_ticket = 0;

void dxgi_shown(const dxgi::Shown &s) {
    if (s.id == g_seen_id || (int32_t)(s.id - g_seen_id) < 0) return;
    g_seen_id = s.id;
    n_shown++;
    if (s.direct) n_zero_copy++;
    size_t used = 0;
    for (; used < g_sent.size() && g_sent[used].id && g_sent[used].id <= s.id; used++) {
        const Sent &p = g_sent[used];
        if (p.id < s.id) {   // shown, when not read
            if (p.k < 0) n_extra_shown++;
            else n_presented++, g_prev_t = 0;
            continue;
        }
        const int64_t t = s.vblank_ns - (int64_t)s.since * g_T;
        if (p.k >= 0) {
            presented(t, p.committed, p.target, p.overrun, 0, p.k);
        } else {
            n_extra_shown++;
            if (t - p.target > g_T / 2) n_extra_late++;
            count_off(n_extra_off, t - p.target);
        }
    }
    g_sent.erase(g_sent.begin(), g_sent.begin() + (long)used);
}

void dxgi_feedback() {
    dxgi::Went w[32];
    for (size_t n; (n = dxgi::went(w, 32)) > 0;)   // the queued ones' present numbers
        for (size_t i = 0; i < n; i++) {
            const auto e = std::find_if(g_sent.begin(), g_sent.end(), [&](const Sent &p) { return !p.id && p.ticket == w[i].ticket; });
            if (e == g_sent.end()) continue;
            if (w[i].id) {
                e->id = w[i].id;
                if (e->k >= 0)   // (the log's: a frame's own picture, presented so long after its time)
                    if (Commit *c = commit_of(e->target)) c->present_late = w[i].late_ns;
            } else {
                g_sent.erase(e);   // left out
            }
        }
    dxgi::Shown s[32];
    for (size_t n; (n = dxgi::seen(s, 32)) > 0;)   // what the queue's thread read, then now
        for (size_t i = 0; i < n; i++) dxgi_shown(s[i]);
    if (dxgi::shown(s[0])) dxgi_shown(s[0]);
}

// A picture about to be presented by this thread (k as Sent's): its present number the next one
// (the queued ones presented first)
void dxgi_sent(int64_t target, int k) {
    dxgi::settle();
    dxgi_feedback();
    const Sent e{dxgi::last_present() + 1, 0, target, (int64_t)prof::now_ns(), k >= 0 && g_overrun, k};
    if (!g_sent.empty() && g_sent.back().id == e.id) g_sent.back() = e;   // the one before was left out (dxgi::present)
    else g_sent.push_back(e);
    if (g_sent.size() > 64) g_sent.erase(g_sent.begin());
}

// One of a frame's other refreshes' pictures, for the swap chain's own thread to present at `at`:
// false if it can't be queued (commit_extra then waits for its time itself)
bool dxgi_queue(int64_t target, int64_t at) {
    if (!dxgi::queues()) return false;
    if (!++g_ticket) ++g_ticket;
    if (dxgi::queue(at, g_ticket)) {
        g_sent.push_back({0, g_ticket, target, at, false, -1});
        if (g_sent.size() > 64) g_sent.erase(g_sent.begin());
    } else if (!dxgi::queues()) {
        return false;
    }   // (else left out: no texture free)
    dxgi_feedback();
    return true;
}
#endif

}  // namespace

void init(SDL_Window *win, bool enabled) {
    g_win = win;
    g_enabled = enabled;
    g_samples.assign(512, 0);
    if (const char *s = getenv("HK_DISPLAY_SYNC_SKEW")) g_max_skew = atof(s);
    if (const char *s = getenv("HK_PACING_LEAD_FLOOR"); s && *s == '0') g_lead_floor_on = false;
    if (const char *s = getenv("HK_PACING_ROOM_MS"); s && atof(s) > 0) {
        g_room_floor = (int64_t)(atof(s) * 1e6);
        g_budget = std::max(g_budget, g_room_floor);
        fprintf(stderr, "display sync: HK_PACING_ROOM_MS=%s (a test switch): the burst budget at least %.2f ms\n", s, (double)g_room_floor / 1e6);
    }
    g_log_t0 = now_ns();
    if (const char *s = getenv("HK_PACING_STALL")) {
        g_stall_every = atoi(s);
        if (const char *c = strchr(s, ',')) g_stall_ms = atof(c + 1);
    }
    refresh_from_mode();
#ifdef HK_WITH_WAYLAND
    wayland_init();   // with display sync off too: the content type, and whether frames go out directly
#endif
#ifdef _WIN32
    // the display's own vblanks (the window's monitor's, from the graphics kernel; DWM's estimate
    // until they come in)
    if (enabled) dwm::start(win ? SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr) : nullptr);
    int64_t v, p;
    if (enabled && dwm::vblank(v, p)) g_dwm = true, g_T = dwm_period(p), g_T_exact = true;
    g_dxgi = dxgi::on();
#endif
    if (!enabled) announce("disabled", "off (--display-sync off): frames are shown as they come");
}

void shutdown() {
#ifdef HK_WITH_WAYLAND
    wayland_shutdown();
#endif
    g_win = nullptr;
}

void display_changed() {
#ifdef _WIN32
    if (g_enabled && g_win) dwm::start(SDL_GetPointerProperty(SDL_GetWindowProperties(g_win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
#endif
    g_T_exact = false;
    refresh_from_mode();
    g_fresh = true;
    g_fresh_why = "the display changed: its deadline looked for again";
    if (say(SAID_LEAD)) line("lead %.2f ms let go: the display changed (found again from half a refresh)", (double)g_lead / 1e6);
    g_lead_set = false;   // find this display's deadline again
    g_lead_floor = INT64_MIN, g_lead_floor_quiet = 0;
    g_settled = false;
    g_skip = 5, g_prev_t = 0, g_best = 0, g_overrun_seen = false;
    g_window.clear();
    g_late.clear();
}

void pump() {
#ifdef _WIN32
    if (g_dxgi) dxgi_feedback();
#endif
#ifdef HK_WITH_WAYLAND
    if (!g_wd || !g_pres) return;
    while (wl_display_prepare_read_queue(g_wd, g_q) != 0) wl_display_dispatch_queue_pending(g_wd, g_q);
    wl_display_flush(g_wd);
    pollfd p{wl_display_get_fd(g_wd), POLLIN, 0};
    if (::poll(&p, 1, 0) > 0) wl_display_read_events(g_wd);
    else wl_display_cancel_read(g_wd);
    wl_display_dispatch_queue_pending(g_wd, g_q);
#endif
}

// (switched in a run, --smooth-motion songs at a song's start and end: the next frame starts afresh
// on the display's grid, its moment at its first refresh; carried over, a frame's moment from before a
// song gave its refreshes to the past, none shown)
void set_smooth_motion(bool on) {
    // (from exact speed with its pictures to exact speed without, or back: the frames' moments go on)
    // (... and with no in-between pictures where the rate fits: locked either way, the grid goes on)
    if (on != g_smooth_motion && !(g_smooth_asked && g_far && g_exact) && !(g_no_between && !g_far && !g_exact))
        g_fresh = true, g_fresh_why = on ? "smooth motion on" : "smooth motion off";
    g_smooth_motion = on;
}
void set_smooth_asked(bool on) { g_smooth_asked = on; }
void set_no_in_between(bool on) { g_no_between = on; }
void outside_songs(uint64_t &exact, uint64_t &locked, double &change) {
    exact = n_outside_exact, locked = n_outside_locked, change = g_lock_change;
}
void set_whole_refreshes(bool on) { g_whole = on; }

// --smooth-motion: the game at its own speed. Each frame has a moment on the steady clock, one
// period after the last; it gets the refreshes from the first at or after its moment up to the
// next frame's (2 or 3 a frame at 144 Hz for 58 Hz games, 4 or 5 at 240; 0 when the game is
// faster than the display and two frames fall between refreshes: the first isn't shown), and the
// window shows on each the frame carried on to that refresh's moment (phase()). The schedule
// (lead, burst budget, the grid kept on the real vblanks) is display sync's.
static bool frame_exact(double period, double hz) {
    g_active = true;
    g_speed = 1.0;
    g_period_ns = period * 1e9;
    char b[256];
    snprintf(b, sizeof b, "on: %.2f Hz display, %s, the game at its own %.2f Hz (exact speed)", hz,
             g_smooth_motion ? "smooth motion: every refresh a picture of its own moment"
                             : "outside a song: each frame held for its refreshes (locking would change its speed more than 0.5 %)",
             1.0 / period);
    announce(std::string(g_smooth_motion ? "exact " : "held ") + std::to_string(std::lround(hz * 10)) + " " +
                 std::to_string(std::lround(2.0 / period)), b);
    const int64_t now = now_ns();
    if (!g_lead_set) g_lead = g_T / 2, g_lead_set = true;
    // the first refresh this frame can make: the one after the last frame's (g_target + g_k * T)
    int64_t first = now + MS + g_lead;
    if (g_fresh || g_target + (int64_t)g_k * g_T - g_lead < now - g_T / 2) {   // a start, or far behind: rejoin
        if (!g_fresh) n_resync++;
        const int64_t behind = now - (g_target + (int64_t)g_k * g_T - g_lead);
        const double was = g_target > 0 ? (double)(g_target + (int64_t)g_k * g_T) - (g_frame_at + g_period_ns) : -1;
        int64_t t = g_target > 0 ? g_target : now;
        if (t < first) t += ((first - t + g_T - 1) / g_T) * g_T;
        g_target = t;
        g_frame_at = (double)t;   // this frame's moment: its first refresh
        if (say(SAID_RESYNC)) {
            if (g_fresh) line("frame %llu: started afresh (%s); the frames' moments on their first refresh", (unsigned long long)n_frames, g_fresh_why);
            else
                line("frame %llu: re-synced, %llu frames after the last: the frame came %.2f ms after its commit time (more than half a refresh); "
                     "its first refresh was %.2f ms after its moment, now 0 (the moments put on the refreshes); budget %.2f, lead %.2f ms",
                     (unsigned long long)n_frames, (unsigned long long)(n_frames - g_resync_frame), (double)behind / 1e6, was / 1e6,
                     (double)g_budget / 1e6, (double)g_lead / 1e6);
        }
        g_resync_frame = n_frames, g_resync_at = now;
        if (g_fresh) g_align = 64, n_fresh_starts++;   // (and on the real vblanks once the grid is: HK_PACING_EXACT_CATCHUP)
        g_fresh = false;
    } else {
        g_target += (int64_t)g_k * g_T;
        g_frame_at += g_period_ns;
        // (HK_PACING_EXACT_CATCHUP) a moment within a thousandth of a refresh of the frame's first
        // refresh is on it. A game at a whole number of refreshes but for nanoseconds (120 Hz on a
        // display whose refresh reads 4166666 ns: 2 of them 1.3 ns short of the game's frame) had its
        // first frame given 3 refreshes for the 1.3 ns over 2, and every frame's first refresh a whole
        // refresh after its moment from then on (for hours, the 1.3 ns a frame taking it back), its
        // burst a refresh earlier than it needed (the model at 120 Hz with a 60 Hz game: 8.3 ms).
        // Held on the refresh, the game's pace changes by those nanoseconds a frame
        if (exact_catch() && std::fabs((double)g_target - g_frame_at) < (double)g_T / 1000) g_frame_at = (double)g_target;
        // estimated a frame early or late (the period changed, or the grid moved under it): its
        // first refresh is the first at or after its moment
        while ((double)g_target < g_frame_at - 0.5 && (double)(g_target + g_T) < g_frame_at + g_period_ns) g_target += g_T;
    }
    const double end = g_frame_at + g_period_ns;   // the next frame's moment
    const double over = exact_catch() ? 1e-3 : 1e-9;   // (as above: a thousandth of a refresh over is none)
    g_k = (double)g_target >= end ? 0 : (int)std::ceil((end - (double)g_target) / (double)g_T - over);
    {   // (the exit report's) a frame off its usual refreshes: none, or more than the rate's whole number
        const double r = g_period_ns / (double)g_T;
        const long n = std::lround(r);
        n_exact_frames++;
        if (n >= 1 && std::fabs(r / (double)n - 1.0) <= g_max_skew) {
            const bool none = g_k == 0, more = g_k > std::max((int)n, (int)std::ceil(r - 1e-9));
            if (none || more) {
                n_off_none += none, n_off_more += more;
                if (g_off_last < 0 || g_frame_at - g_off_last >= 1e9) n_off_stretches++, g_off_start = g_frame_at;
                g_off_last = g_frame_at;
                g_off_longest = std::max(g_off_longest, (g_frame_at - g_off_start) / 1e9);
            }
        }
    }
    if (g_debug) {
        std::string s;
        for (int i = 0; i < g_k; i++) s += " " + std::to_string(phase(i)).substr(0, 5);
        fprintf(stderr, "pacing: frame %d refreshes, at%s\n", g_k, s.c_str());
    }
    n_frames++;
    return true;
}

bool frame(double period) {
    if (!g_enabled) return false;
    pump();
    if (period <= 0.001 || period > 0.2) {   // the first frame, or a pause: keep the decision
        if (!g_fresh) g_fresh_why = "a pause of the game's";
        g_fresh = true;
        return g_active;
    }
    if (!g_T_exact) refresh_from_mode();
    char b[256];
    if (g_T <= 0) {
        g_active = false;
        announce("unknown", "off: the display's refresh rate is unknown");
        return false;
    }
    double hz = 1e9 / (double)g_T;
    int k = std::max(1, (int)std::lround(period * 1e9 / (double)g_T));
    double f = period * 1e9 / ((double)k * (double)g_T);
    // --smooth-motion songs, outside a song: the game at its exact speed too where locking it to the
    // display would change that more than 0.5 % (shell/smoothgate.h): no step in speed at a song's ends
    g_lock_change = smoothgate::lock_change(period, (double)g_T * 1e-9);
    g_far = smoothgate::exact_outside_songs(period, (double)g_T * 1e-9);
    const bool exact_pacing = g_smooth_motion || (g_smooth_asked && g_far);
    (void)exact_pacing;   // (a build with neither fifo-v1 nor DWM: never exact)
    // smoothed, so the sound's rate doesn't flutter with each frame's jitter; but a jump of more than
    // 5 % is the game's rate changing (a mod's [[rate]]: 59.94 Hz <-> the display's), taken at once:
    // smoothed, the sound played at a fraction of its speed (a quarter, 240 -> 60 Hz) until it caught
    // up, and its queue grew seconds long
    const double game_hz = 1.0 / period;
    if (g_game_hz <= 0 || std::fabs(game_hz - g_game_hz) > 0.05 * g_game_hz) g_game_hz = game_hz;
    else g_game_hz += (game_hz - g_game_hz) / 64;
#ifdef HK_WITH_WAYLAND
    g_exact = exact_pacing && g_fifo && g_pres;
#endif
#ifdef _WIN32
    // DWM's vblank: the refresh period, and the grid's phase (the commits' targets on it)
    if (int64_t v, p; g_dwm && dwm::vblank(v, p)) vblank_seen(v, dwm_period(p));
    g_exact = exact_pacing && g_dwm;
#else
    if (g_test_vblank) {   // (testing: DWM's way, its vblank made up)
        if (int64_t v, p; g_dwm && g_test_vblank(v, p)) vblank_seen(v, p);
        g_exact = exact_pacing && g_dwm;
    }
#endif
    // smooth motion asked for, but the core makes no in-between pictures for this game (g_no_between):
    // where locking fits (its rate changed 0.5 % or less, within the skew) each frame is held for its
    // whole refreshes, as without smooth motion; the far case keeps the game's exact rate
    if (g_exact && g_no_between && !g_far && std::fabs(f - 1.0) <= g_max_skew) {
        g_exact = false;
        if (!g_no_between_said) {
            g_no_between_said = true;
            line("smooth motion asked for, its pacing not used: this game makes no in-between pictures, so each frame is held for "
                 "its %d refresh%s, the game at the display's rate (%+.3f %% speed), as without smooth motion (at its own rate it "
                 "would drift across the refreshes, frames dropped and shown twice for seconds at a time)",
                 k, k == 1 ? "" : "es", (f - 1.0) * 100.0);
        }
    }
    // the CRT beam: the same refreshes every frame where display sync would (within its skew: 59.94 Hz
    // games 0.1 % faster at 120 or 240 Hz, pop'n music's 58.49 Hz 2.6 %); at exact speed the light's
    // split over the refreshes drifts, and the display's own response (its curve, its slow dark
    // transitions) turns that into a slow wave of brightness in the darker parts
    if (g_exact && g_whole && k >= 2 && std::fabs(f - 1.0) <= g_max_skew) g_exact = false;
    if (g_exact) {
        if (g_smooth_asked && !g_smooth_motion) n_outside_exact++;
        return frame_exact(period, hz);
    }
    if (std::fabs(f - 1.0) > g_max_skew) {
        if (g_active) g_active = false;
        g_fresh = true, g_fresh_why = "display sync back on: the game's rate fits the display again";
        g_speed = 1.0;
        snprintf(b, sizeof b,
                 "off: the %.2f Hz display doesn't fit the game's %.2f Hz, so frames are shown as they come and "
                 "scrolling judders (60, 120 or 240 Hz fit; a variable-refresh display doesn't need this)",
                 hz, g_game_hz);
        announce("off " + std::to_string(std::lround(hz * 10)), b);
        return false;
    }
    // A new number of refreshes a frame (a mod's [[rate]]: 4 at 59.94 Hz on a 240 Hz display, 1 at
    // 240): the compositor's time to the screen found again. Kept from the other, it judged a "miss"
    // in nearly every window of ten frames: pop'n music 14 back at 60 Hz after a song at 240, a frame
    // shown late every 0.3 s, against one in 5 s before the song (its best from the 1-refresh frames,
    // each frame of 4 committed with 3 empty ones after it)
    if (g_active && k != g_k) g_best = 0, g_window.clear(), g_late.clear(), g_skip = std::max(g_skip, 5);
    g_active = true;
    g_k = k;
    if (g_smooth_asked && !g_smooth_motion) n_outside_locked++;
    g_speed = 1e9 / (g_game_hz * (double)k * (double)g_T);   // smoothed: the sound's rate shouldn't flutter
    // said again when the game changes its video mode (pop'n boots at 59.94 Hz, then runs at 58.49)
    snprintf(b, sizeof b, "on: %.2f Hz display, %d refresh%s per frame, the game's %.2f Hz at %+.1f %% speed", hz, k,
             k == 1 ? "" : "es", 1.0 / period, (1e9 / ((double)k * (double)g_T) * period - 1.0) * 100.0);
    // (by the half hertz: beatmania III's frames come 59.93 to 59.95 a second, and by the tenth the
    // line was said again at every change between them, hundreds of times a run)
    announce("on " + std::to_string(std::lround(hz * 10)) + " " + std::to_string(k) + " " +
                 std::to_string(std::lround(2.0 / period)), b);

    const int64_t now = now_ns();
    if (!g_lead_set) g_lead = g_T / 2, g_lead_set = true;   // then later and later (presented())
    if (g_fresh) {
        // the first vblank this frame can make, on the grid of the last one seen
        int64_t t = g_target > 0 ? g_target : now;
        int64_t first = now + MS + g_lead;
        if (t < first) t += ((first - t + g_T - 1) / g_T) * g_T;
        g_target = t;
        g_fresh = false;
        n_fresh_starts++;
        if (say(SAID_RESYNC)) line("frame %llu: started afresh (%s)", (unsigned long long)n_frames, g_fresh_why);
        g_resync_frame = n_frames, g_resync_at = now;
    } else {
        g_target += (int64_t)k * g_T;
        if (g_target - g_lead < now - (int64_t)k * g_T / 2) {   // far behind (a stall): rejoin the grid
            if (say(SAID_RESYNC))
                line("frame %llu: re-synced, %llu frames after the last: the frame came %.2f ms after its commit time (more than half "
                     "its refreshes); budget %.2f, lead %.2f ms", (unsigned long long)n_frames, (unsigned long long)(n_frames - g_resync_frame),
                     (double)(now - (g_target - g_lead)) / 1e6, (double)g_budget / 1e6, (double)g_lead / 1e6);
            g_resync_frame = n_frames, g_resync_at = now;
            int64_t first = now + MS + g_lead;
            g_target += ((first - g_target + g_T - 1) / g_T) * g_T;
            n_resync++;
            if (g_dxgi) g_skip = std::max(g_skip, 4), g_window.clear(), g_late.clear();   // (as after a late commit)
        }
    }
    n_frames++;
    return true;
}

bool active() { return g_active; }
uint64_t fresh_starts() { return n_fresh_starts; }
double refresh_hz() { return g_T > 0 ? 1e9 / (double)g_T : 0.0; }
double speed() { return g_active ? g_speed : 1.0; }

// The burst has ended (its picture is drawn): how long it took, for the budget. Once a burst.
static void burst_done(int64_t now) {
    if (!g_burst_start) return;
    g_samples[g_sample_at++ % g_samples.size()] = now - g_burst_start;
    g_burst_start = 0;
    if (g_sample_at % 64 == 0) {   // the burst's budget: the 99th percentile of recent ones, plus 1 ms
        std::vector<int64_t> s(g_samples.begin(), g_samples.begin() + (long)std::min(g_sample_at, g_samples.size()));
        std::nth_element(s.begin(), s.begin() + (long)(s.size() * 99 / 100), s.end());
        const int64_t was = g_budget, p99 = s[s.size() * 99 / 100];
        g_budget = std::clamp(std::max(p99 + MS, g_room_floor), MS, (int64_t)std::max(g_k, 1) * g_T);
        if (std::llabs(g_budget - was) >= MS / 2 && say(SAID_BUDGET))
            line("burst budget %.2f -> %.2f ms (the 99th percentile of the last %zu bursts %.2f ms, the longest %.2f; %s%s)", (double)was / 1e6,
                 (double)g_budget / 1e6, s.size(), (double)p99 / 1e6, (double)*std::max_element(s.begin(), s.end()) / 1e6,
                 g_budget == (int64_t)std::max(g_k, 1) * g_T ? "held to the frame's refreshes" : "plus 1 ms",
                 g_room_floor > 0 ? ", HK_PACING_ROOM_MS's least" : "");
    }
}

// (the log's) the frame's own picture committed at `at`, handed over `handed_late` after that time
static void note_commit(int64_t at, int64_t handed_late) {
    Commit &c = g_commits[g_commit_n++ % 64];
    c = Commit{};
    c.target = g_target, c.burst = g_burst_began ? g_burst_began : at, c.at = at, c.handed_late = handed_late;
    c.since_ns = g_resync_at ? now_ns() - g_resync_at : -1;
    c.delta = g_active && g_exact ? (double)g_target - g_frame_at : -1;
    c.frame = n_frames, c.budget = g_budget, c.lead = g_lead;
}

void wait_commit() {
    if (g_stall_every > 0 && n_frames % (uint64_t)g_stall_every == 0) delay((int64_t)(g_stall_ms * 1e6));
    const int64_t now = now_ns();
    burst_done(now);
    const int64_t at = g_target - g_lead;
    g_overrun = now > at + MS / 5;
    if (g_overrun) n_overrun++;
    sleep_until(at, Wait::commit);
    handed(std::max(now, at), now - at);   // (out of the sleep about its time: no clock read for it)
    note_commit(at, now - at);
}

// The frame's own picture to the swap chain's own thread (Windows, the DXGI queue), which presents
// it at its commit time as it does the frame's other pictures: this thread doesn't wait for that
// time. Waiting here (wait_commit), with the game at its own speed, the commit came anywhere in a
// refresh after the burst's budget, and the other pictures' drawing after it: on the IIDX cabinet
// (120 Hz, crt-royale: 2 ms of this thread a picture) that ran past the next burst's start whenever
// budget + a refresh + the drawing was more than a frame (beatmania III: 8.0 + 8.3 + 3.4 ms of
// 16.7), for some 200 frames of every 600 as the game's 59.95 Hz drifts across the display's 120:
// each of those bursts 1-3 ms late, its sound with it, and a 5 ms queue ran dry (400-900 breaks a
// run), its picture not ready at its own time. HK_DXGI_QUEUE_OWN=0: waited for here, as it was.
bool commit_queued(int64_t *at_ns) {
#ifdef _WIN32
    static const bool wanted = !getenv("HK_DXGI_QUEUE_OWN") || strcmp(getenv("HK_DXGI_QUEUE_OWN"), "0") != 0;
    if (!wanted || !g_dxgi || !g_dwm || !dxgi::queues()) return false;
    const int64_t at = g_target - g_lead;
    if (!++g_ticket) ++g_ticket;
    if (!dxgi::queue(at, g_ticket)) return false;   // (no texture for it: wait_commit, and the swap)
    // (the burst's end is here: OpenGL's copy to the shared texture waits for the picture's drawing)
    const int64_t now = now_ns();
    burst_done(now);
    g_overrun = now > at + MS / 5;
    if (g_overrun) n_overrun++;
    handed(now, now - at);
    note_commit(at, now - at);
    g_sent.push_back({0, g_ticket, g_target, std::max(at, now), g_overrun, g_k});
    if (g_sent.size() > 64) g_sent.erase(g_sent.begin());
    dxgi_feedback();
    if (at_ns) *at_ns = at;
    return true;
#else
    (void)at_ns;
    return false;
#endif
}

#ifdef HK_WITH_WAYLAND
// The commit about to be made shown no sooner than the previous one's refresh, and for one at least
// (fifo-v1); or, after a late commit or a miss (g_drop), taken with the one before as soon as that is
int64_t g_commit_ns = 0;   // (HK_PACING_DEBUG: the frame's commit, for the swap's time)
bool g_commit_held = false;
static void fifo_barrier(bool late) {
    wp_fifo_v1_set_barrier(g_fifo);
    g_commit_held = !g_drop;
    if (!g_drop) wp_fifo_v1_wait_barrier(g_fifo);
    g_drop = late && drains_late();
}
#endif

void commit() {
#ifdef _WIN32
    if (g_dxgi) dxgi_sent(g_target, g_k);
#endif
#ifdef HK_WITH_WAYLAND
    if (g_pres) {
        struct wp_presentation_feedback *fb = wp_presentation_feedback(g_pres, g_surface);
        wp_presentation_feedback_add_listener(fb, &feedback_listener, new Pending{g_target, g_overrun, g_k, now_ns(), n_frames});
        g_live.insert(fb);
    }
    g_commit_ns = now_ns();
    if (g_fifo) fifo_barrier(g_overrun);   // shown no sooner than the previous frame's last refresh
#endif
}

void committed(bool hold) {
#ifdef HK_WITH_WAYLAND
    if (!g_fifo) return;
    if (g_debug) fprintf(stderr, "pacing: swapped %.3f ms after the commit, %s\n", (now_ns() - g_commit_ns) / 1e6,
                         g_commit_held ? "held behind the one before" : "not held");
    for (int i = 1; hold && i < g_k; i++) {   // the frame's other refreshes: empty updates, one refresh each
        // (at the game's own speed, HK_PACING_EXACT_CATCHUP: not held, so taken with the picture,
        // and the next frame's picture held behind it alone. Held, the frame's k commits kept the
        // pictures a refresh late for good once one was: a late commit, or the compositor's own
        // miss, a chain that a window judged with its reference taken in the same state never
        // caught up (the model: commit to screen 9.6 ms where 5.0 would do, for good after the
        // compositor's first miss). Empty, they replace nothing; the frame's refreshes come from
        // the commits' times, a frame apart)
        if (exact_catch()) {
            g_drop = true;
            if (i == 1 && g_pres) {   // (its feedback, standing in for the picture's)
                struct wp_presentation_feedback *fb = wp_presentation_feedback(g_pres, g_surface);
                wp_presentation_feedback_add_listener(fb, &feedback_listener,
                                                      new Pending{g_target, g_overrun, g_k, g_commit_ns, n_frames, true});
                g_live.insert(fb);
            }
        }
        fifo_barrier(false);
        wl_surface_commit(g_surface);
    }
    wl_display_flush(g_wd);
#endif
}

int refreshes_per_frame() { return g_active ? g_k : 1; }

bool exact_speed() { return g_active && g_exact; }

double refreshes_in_frame() {
    if (exact_speed() && g_period_ns > 0 && g_T > 0) return g_period_ns / (double)g_T;
    return refreshes_per_frame();
}

double phase(int i) {
    if (!exact_speed() || g_period_ns <= 0) return (double)i / std::max(g_k, 1);
    return std::max(0.0, ((double)g_target + (double)i * (double)g_T - g_frame_at) / g_period_ns);
}

bool can_fill_refreshes() {
#ifdef HK_WITH_WAYLAND
    return g_active && g_fifo != nullptr;
#elif defined(_WIN32)
    return g_active && g_dwm;   // each refresh's picture committed at its own time (commit_extra)
#else
    return false;
#endif
}

// before a picture of the frame's own for its refresh i (1 to k - 1): shown no sooner than the
// refresh after the last one's (the swap that follows commits it). With fifo-v1 the compositor
// holds it. With DWM's vblank (Windows) the DXGI swap chain's own thread presents it at that
// refresh's commit time (no swap follows: true), and this thread goes on; through OpenGL's own swap
// this waits for that time
bool commit_extra(int i) {
    n_extra++;
#ifdef HK_WITH_WAYLAND
    if (g_pres) {   // whether it reaches the screen, at its refresh (the exit report)
        struct wp_presentation_feedback *fb = wp_presentation_feedback(g_pres, g_surface);
        wp_presentation_feedback_add_listener(fb, &feedback_listener, new Pending{g_target + (int64_t)i * g_T, false, -1, now_ns()});
        g_live.insert(fb);
    }
    if (g_fifo) {
        fifo_barrier(false);
        return false;
    }
#endif
#ifdef _WIN32
    if (g_dxgi && g_dwm && dxgi_queue(g_target + (int64_t)i * g_T, g_target + (int64_t)i * g_T - g_lead)) return true;
#endif
    if (g_dwm) sleep_until(g_target + (int64_t)i * g_T - g_lead, Wait::extra);
#ifdef _WIN32
    if (g_dxgi) dxgi_sent(g_target + (int64_t)i * g_T, -1);
#endif
    return false;
}

// At the game's own speed (frame_exact) the next frame's burst starts a fixed time before that
// frame's moment, which comes one game period after this one's: the controls are read, and the
// frame's sound made, at the game's even pace. Started before the frame's first refresh instead
// (the refresh at or after its moment, 0 to 1 refresh later), the bursts came 2 or 3 refreshes
// apart for a 58 Hz game at 120 Hz: a press was taken up to a refresh sooner or later than the
// game's clock said, and the sound of a frame held a third refresh came 8 ms late (the IIDX
// cabinet's breaks with a short queue). The picture's own wait is the same refresh either way; what
// it costs is the frame's own picture read from controls up to a refresh older (half on average).
// HK_PACING_EVEN=0: before the first refresh, as it was.
const bool g_even = !getenv("HK_PACING_EVEN") || strcmp(getenv("HK_PACING_EVEN"), "0") != 0;

void wait_next() {
    int64_t start = g_target + (int64_t)g_k * g_T - g_lead - g_budget;
    if (g_active && g_exact && g_even && g_period_ns > 0)
        start = std::min(start, (int64_t)(g_frame_at + g_period_ns) - g_lead - g_budget);
    const int64_t entry = sleep_until(start, Wait::next);
    const int64_t now = now_ns();
    g_burst_start = std::max(start, now);
    g_burst_began = g_burst_start;
    // the log's (Burst): how late this burst is, and the picture path before it. The waits since
    // the picture was handed over are those up to here, but for this one's own
    Burst &b = g_burst;
    b.n++;
    b.late_ns = now - start;
    b.handed = g_handed != 0;
    b.commit_late_ns = b.handed ? g_handed_late : 0;
    b.room_ns = b.handed ? start - g_handed : 0;
    b.took_ns = b.handed ? entry - g_handed : 0;
    for (int k = 0; k < NWAIT; k++) b.waits[k] = b.handed ? g_waited_by[k] - g_handed_waits[k] : 0;
    b.waits[(int)Wait::next] = 0;
    g_handed = 0;
}

void observe() {
#ifdef _WIN32
    if (g_dxgi) dxgi_feedback();   // (the frames that went out directly: scanout_describe)
#endif
#ifdef HK_WITH_WAYLAND
    if (!g_pres) return;
    pump();
    struct wp_presentation_feedback *fb = wp_presentation_feedback(g_pres, g_surface);
    wp_presentation_feedback_add_listener(fb, &feedback_listener, new Pending{0, false, 0, (int64_t)prof::now_ns()});
    g_live.insert(fb);
#endif
}

std::string scanout_describe() {
    if (!n_shown) return {};
    char b[320];
    snprintf(b, sizeof b, "video: %llu frames shown, %llu of them straight from HIRAKU's picture (direct scanout, not composited)%s",
             (unsigned long long)n_shown, (unsigned long long)n_zero_copy,
             n_zero_copy * 2 < n_shown ? "; the compositor scans a window out directly when it is fullscreen (F11) with nothing over it" : "");
    return b;
}

Stats stats() {
    Stats s;
    s.enabled = g_enabled, s.active = g_active, s.exact = g_active && g_exact;
    s.refreshes = g_active ? (g_exact ? 0 : g_k) : 1;
    s.refresh_hz = refresh_hz(), s.speed = speed();
    s.presented = n_presented, s.on_time = n_on_time, s.late = n_late, s.not_ready = n_overrun, s.replaced = n_discarded;
    s.extra = n_extra, s.extra_late = n_extra_late;
    s.feedback = n_on_time + n_late > 0;
    s.lead_ms = (double)g_lead / MS, s.budget_ms = (double)g_budget / MS, s.to_screen_ms = (double)g_best / MS;
    s.state = g_state;
    return s;
}

uint64_t late_frames() { return n_on_time + n_late ? n_late : n_overrun; }

std::string describe() {
    char b[512];
    std::string refreshes = std::to_string(g_k);
    if (g_exact && g_game_hz > 0 && g_T > 0) {   // smooth motion at the game's own speed: so many, or one more
        const double r = 1e9 / (g_game_hz * (double)g_T);
        refreshes = std::to_string(std::max(0, (int)std::floor(r))) + "-" + std::to_string((int)std::ceil(r));
    }
    if (!g_enabled) return "video: display sync off (--display-sync off)";
    if (!n_frames) return "video: display sync " + (g_state.empty() ? std::string("not used") : g_state);
    snprintf(b, sizeof b,
             "video: display sync %s%s, %llu frames on the %.3f Hz %s, the game at %+.2f %% speed; %llu presented: %llu held their %s refreshes, "
             "%llu irregular, %llu replaced; %llu not ready in time, %llu re-synced; commit to screen %.1f ms at best, "
             "lead %.1f ms%s (moved %llu times), burst budget %.1f ms",
             g_active ? "on" : "was on",
#ifdef HK_WITH_WAYLAND
             g_fifo ? " (fifo)" : "",
#elif defined(_WIN32)
             !g_dwm ? ""
             : g_dxgi ? dwm::kernel() ? " (the display's vblank, DXGI flip model)" : " (DWM's vblank, DXGI flip model)"
             : dwm::kernel() ? " (the display's vblank)" : " (DWM's vblank)",
#else
             "",
#endif
             (unsigned long long)n_frames, g_T ? 1e9 / (double)g_T : 0.0,
             g_T_exact ? "refresh (from the compositor)" : "display mode (phase unknown)", (g_speed - 1.0) * 100.0, (unsigned long long)n_presented,
             (unsigned long long)n_on_time, refreshes.c_str(), (unsigned long long)n_late,
             (unsigned long long)n_discarded, (unsigned long long)n_overrun, (unsigned long long)n_resync,
             (double)g_best / MS, (double)g_lead / MS, g_settled ? " (settled)" : "", (unsigned long long)n_moved,
             (double)g_budget / MS);
    std::string out = b;
    if (n_extra) {
        snprintf(b, sizeof b, "\nvideo: the frames' other refreshes: %llu pictures committed, %llu shown (%llu of them a refresh or more late), %llu replaced",
                 (unsigned long long)n_extra, (unsigned long long)n_extra_shown, (unsigned long long)n_extra_late,
                 (unsigned long long)n_extra_discarded);
        out += b;
    }
    {
        uint64_t n = 0;
        for (const uint32_t c : n_to_screen) n += c;
        if (n) {
            auto at = [&](double part) {   // the half millisecond the part's last picture falls in
                uint64_t upto = 0;
                for (int i = 0; i <= 200; i++)
                    if ((double)(upto += n_to_screen[i]) >= part * (double)n) return (i + 1) * 0.5;
                return 100.5;
            };
            snprintf(b, sizeof b, "\nvideo: a frame's picture from its commit to the screen: mean %.1f ms, p50 %.1f, p90 %.1f, p99 %.1f (%llu pictures)",
                     sum_to_screen / (double)n, at(0.5), at(0.9), at(0.99), (unsigned long long)n);
            out += b;
        }
    }
    if (n_frame_off[0] + n_frame_off[1] + n_frame_off[2] + n_frame_off[3] + n_frame_off[4]) {
        const uint64_t *f = n_frame_off, *x = n_extra_off;
        snprintf(b, sizeof b, "\nvideo: refreshes after the one meant (-1, 0, 1, 2, 3+): the frames' pictures %llu/%llu/%llu/%llu/%llu; "
                 "their other refreshes' %llu/%llu/%llu/%llu/%llu (one number for all: steady; a mix: pictures out of step)",
                 (unsigned long long)f[0], (unsigned long long)f[1], (unsigned long long)f[2], (unsigned long long)f[3],
                 (unsigned long long)f[4], (unsigned long long)x[0], (unsigned long long)x[1], (unsigned long long)x[2],
                 (unsigned long long)x[3], (unsigned long long)x[4]);
        out += b;
    }
    if (n_exact_frames) {   // at the game's own speed: frames off their usual refreshes, and in how many stretches
        snprintf(b, sizeof b, "\nvideo: at the game's own speed, frames off their usual refreshes: %llu given none, %llu given more, of %llu; "
                 "in %llu stretch%s (the longest %.1f s)",
                 (unsigned long long)n_off_none, (unsigned long long)n_off_more, (unsigned long long)n_exact_frames,
                 (unsigned long long)n_off_stretches, n_off_stretches == 1 ? "" : "es", g_off_longest);
        out += b;
    }
    {   // the log's (see Said): frames shown late by their room and by the time since the last re-sync
        uint64_t n = 0;
        for (const uint64_t c : n_room) n += c;
        if (n) {
            static const char *rooms[ROOM_BINS] = {"under 1", "1-2", "2-3", "3-4", "4-5", "5-6", "6-8", "8+"};
            static const char *sinces[SINCE_BINS] = {"under 5", "5-15", "15-30", "30-60", "60-120", "120+"};
            out += "\nvideo: frames shown a refresh or more late, by the room from their burst's start to their commit time (ms):";
            for (int i = 0; i < ROOM_BINS; i++)
                if (n_room[i]) snprintf(b, sizeof b, " %s %llu of %llu,", rooms[i], (unsigned long long)n_room_late[i], (unsigned long long)n_room[i]), out += b;
            out.back() = ';';
            out += " by the time since the last re-sync (s):";
            for (int i = 0; i < SINCE_BINS; i++)
                if (n_since[i]) snprintf(b, sizeof b, " %s %llu of %llu,", sinces[i], (unsigned long long)n_since_late[i], (unsigned long long)n_since[i]), out += b;
            if (out.back() == ',') out.pop_back();
            if (g_room_floor > 0) snprintf(b, sizeof b, " (HK_PACING_ROOM_MS: the budget at least %.2f ms)", (double)g_room_floor / 1e6), out += b;
        }
    }
#ifdef _WIN32
    if (g_dwm && g_dwm_lo > 0) {   // DWM's own estimates (dwm_period), against the mode's
        const int64_t m = mode_period();
        snprintf(b, sizeof b, "\nvideo: the refresh period read %.3f to %.3f Hz over the run; the display mode's %.2f Hz",
                 1e9 / (double)g_dwm_hi, 1e9 / (double)g_dwm_lo, m > 0 ? 1e9 / (double)m : 0.0);
        out += b;
        // the graphics kernel's vblanks (dwm.h), else DWM's estimate throughout
        out += "\nvideo: " + (dwm::report().empty() ? std::string("DWM's estimate of the vblank (the graphics kernel's wasn't there)")
                                                   : dwm::report());
    }
#endif
    return out;
}

}  // namespace hk::host::pacing
