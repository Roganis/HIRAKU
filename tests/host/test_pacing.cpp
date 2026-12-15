// SPDX-License-Identifier: GPL-3.0-or-later
// Display pacing's judgement of the compositor's deadline (runtime/host/pacing.cpp, presented())
// with no display: made-up presentation feedback, as Wayland's fifo-v1 would give it, fed to the
// file's own function (the file is included here, so its state can be set and read).
//
// A miss in a window of ten pictures after a late commit is the game's (the pictures after it still
// a refresh behind), not the deadline's: caught up, and the lead neither raised nor let down, however
// many such windows come. A miss with no late commit before it raises the lead; without fifo (DXGI's
// swap chain, or none) a miss raises it at once, late commit or not. A late commit among the pictures
// skipped (after a catch-up, or after another late commit) is seen as one outside them is.
// A modelled display (model()), a deadline that moves for a while or for good: the lead follows it
// in a few raises and stops, at 60, 120 and 240 Hz (judged by commit to screen, 240 Hz ran away).
// The whole game loop on a made-up clock against a modelled fifo compositor (loop()), at the game's
// own speed: after a hold-up or the compositor's own miss the pictures come back to the first refresh
// they can make within a window, the lead isn't raised for a miss of the compositor's, and each
// frame's moment is on its first refresh (HK_PACING_EXACT_CATCHUP); locked, as it was.
// Smooth motion through DWM's vblank (Windows' way, its reading made up: g_test_vblank) with a core that
// makes no in-between pictures (drift()): held for whole refreshes, not drifting across them.
//
//   test_pacing    exit 0 when all hold (HK_PACING_DRAIN=0: the old catch-up, the grid moved a
//                  refresh, checked instead of the next commit dropped; HK_PACING_EXACT_CATCHUP=0:
//                  the loop's checks fail, as before the switch)
//   test_pacing sim HZ GAME_HZ EXACT SECONDS WORK_MS STALL_EVERY STALL_MS HICCUP_EVERY [BETWEEN [trace]]
//                  one loop() printed (trace: each frame on stderr)
#include "host/pacing.cpp"

#include <cstdio>
#include <string>

using namespace hk::host::pacing;

static int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) g_failed++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
    } while (0)

namespace {

constexpr int64_t T = 4'166'667;            // 240 Hz
constexpr int64_t BEST = 8 * MS;            // commit to screen at best (KWin at 240 Hz)
int64_t g_t = 1'000'000'000;                // the made-up commits' clock

// one picture shown `d` after its commit, `late` after the refresh it was meant for (by default the
// refresh BEST after the commit: a picture shown later than BEST came refreshes late)
void picture(int64_t d, bool overrun = false, int64_t late = -1) {
    if (late < 0) late = d - BEST;
    presented(g_t + d, g_t, g_t + d - late, overrun, T, 1);
    g_t += T;
}

// pictures until a window of ten is judged (the ones skipped first: not in it)
void window(int64_t d) {
    for (int n = 0; n < 100; n++) {
        const bool skipped = g_skip > 0;
        picture(d);
        if (!skipped && g_window.empty()) return;
    }
    CHECK(!"no window judged");
}

struct Seen {
    int64_t lead, target;
    uint64_t moved;
};
Seen now() { return {g_lead, g_target, n_moved}; }

// a window that misses (commit to screen a refresh slower than the best), after a late commit or not;
// whether the lead went up for it, the catch-up checked either way
bool miss_window(bool late) {
    while (g_skip > 0) picture(BEST);
    if (late) picture(BEST, true);
    const Seen a = now();
    g_drop = false;
    window(BEST + T);
    const Seen b = now();
    // caught up: the next commit dropped (fifo, draining), else the grid a refresh later
    if (draining()) CHECK(g_drop);
    else CHECK(b.target == a.target + T);
    if (b.moved == a.moved) {
        CHECK(b.lead == a.lead);
        return false;
    }
    CHECK(b.moved == a.moved + 1 && b.lead > a.lead);
    return true;
}

void start(bool fifo, bool dxgi = false) {
    g_active = true, g_T = T, g_T_exact = true, g_k = 1;
    g_fifo_on = fifo, g_dxgi = dxgi, g_exact = false, g_sweep = false;
    g_lead = T / 2, g_lead_set = true, g_settled = false, g_streak = 0, g_quiet = 0;
    g_skip = 5, g_prev_t = 0, g_best = 0, g_best_late = 0, g_overrun_seen = false;
    g_window.clear();
    g_late.clear();
    g_target = 0, n_moved = 0;
    window(BEST);   // the best commit to screen
    CHECK(g_best == BEST);
}

// A modelled display, run for 90 s at `hz`: real vblanks every refresh, the compositor's deadline
// `need` before each (4.6 ms, wandering +-0.4 ms from picture to picture); a commit is shown at the
// first vblank its deadline allows, and with fifo never before the refresh after the previous held
// picture's (a picture late once, all after it late too, until one is taken unheld: g_drop). The
// presentation feedback comes at the vblank. Frames as frame() makes them (one refresh each, the
// grid started 0.3 ms off the real vblanks), commits as wait_commit() makes them (up to 0.1 ms after
// their time). `stretch`: from 20 to 30 s the deadline 2 ms further off; `moved`: from 40 s on, 3 ms
// further off for good. The excess: the last 10 s' commit to screen less the most the deadline
// needed in the run (a lead raised for a stretch stays up: what it costs is the excess)
struct Model {
    double lead_ms;        // the lead at the end
    double excess_ms;      // the last 10 s' median commit to screen, less the most the deadline needed then
    uint64_t moved;        // the lead's raises
    int catch_ups;         // refreshes skipped (the grid moved a refresh) or pictures dropped
    uint64_t moved_late;   // raises in the last 20 s (the deadline followed, then left alone)
};
Model model(double hz, bool fifo, bool exact, bool stretch, bool moved) {
    const int64_t P = (int64_t)(1e9 / hz + 0.5);
    g_active = true, g_T = P, g_T_exact = true, g_k = 1;
    g_fifo_on = fifo, g_dxgi = false, g_exact = exact, g_sweep = false;
    g_lead = P / 2, g_lead_set = true, g_settled = false, g_streak = 0, g_quiet = 0;
    g_skip = 5, g_prev_t = 0, g_best = 0, g_overrun_seen = false, g_drop = false;
    g_best_late = 0;
    g_window.clear();
    g_late.clear();
    n_moved = 0;
    uint32_t rnd = 12345;
    auto uniform = [&](double a, double b) { rnd = rnd * 1664525u + 1013904223u; return a + (b - a) * (rnd >> 8) / 16777216.0; };
    struct Shown { int64_t r, c, target; };
    std::vector<Shown> queue;   // committed, feedback not yet come
    const int64_t t0 = 1'000'000'000 / P * P;   // a real vblank
    g_target = t0 + 2 * P + 3 * MS / 10;
    int64_t last_r = 0;
    Model m{};
    std::vector<int64_t> tail;
    const int frames = (int)(90 * hz);
    for (int i = 0; i < frames; i++) {
        const double s = (double)i / hz;
        g_target += P;
        const int64_t c = g_target - g_lead + (int64_t)uniform(0, 0.1 * MS);
        for (size_t n = 0; n < queue.size();) {   // the feedback come by this commit
            if (queue[n].r > c) break;
            const int64_t before = g_target;
            const bool dropped = g_drop;
            presented(queue[n].r, queue[n].c, queue[n].target, false, P, 1);
            if (g_target - before > P / 2 || (g_drop && !dropped)) m.catch_ups++;
            if (s >= 80) tail.push_back(queue[n].r - queue[n].c);
            queue.erase(queue.begin());
        }
        if (i == (int)(70 * hz)) m.moved_late = n_moved;   // (the count at 70 s: a difference below)
        const double need = 4.6 + uniform(-0.4, 0.4) + (stretch && s >= 20 && s < 30 ? 2.0 : 0) + (moved && s >= 40 ? 3.0 : 0);
        int64_t r = (c + (int64_t)(need * MS) + P - 1) / P * P;
        const bool held = fifo && !g_drop;
        g_drop = false;   // (fifo_barrier: no late commits here)
        if (held) r = std::max(r, last_r + P);
        else if (fifo && !queue.empty() && queue.back().r >= r) queue.pop_back(), n_discarded++, g_prev_t = 0;   // taken with it
        last_r = r;
        queue.push_back({r, c, g_target});
    }
    std::nth_element(tail.begin(), tail.begin() + (long)tail.size() / 2, tail.end());
    m.lead_ms = (double)g_lead / MS;
    m.excess_ms = (double)tail[tail.size() / 2] / MS - (4.6 + 0.4 + (stretch ? 2.0 : 0) + (moved ? 3.0 : 0));
    m.moved = n_moved;
    m.moved_late = n_moved - m.moved_late;
    return m;
}

// The whole game loop at the game's own speed or locked (wait_next, the burst, frame, wait_commit,
// the commit and the frame's other commits), on a made-up clock (g_test_now), against a modelled
// fifo-v1 compositor: vblanks every refresh; a commit shown at the first vblank `need` (+-0.4 ms)
// after it, and when held (its barrier waited for) never before the refresh after the commit before
// it; one not held (g_drop) is taken with the one queued last if that isn't shown by then (a
// picture replaced, its feedback discarded; an empty hold commit replaces nothing). The burst takes `work` (+-10 %),
// and every `stall_every`th one `stall` more (the game's hold-ups); the compositor itself shows a
// commit a refresh late every `hiccup_every`th (its own misses). The frame's other refreshes have
// empty hold commits, or (`between`) in-between pictures, each meant for its own refresh. Measured
// over the last 30 s, the hold-ups' own frames left out: each frame's picture from its burst's start
// (the controls read) to the screen
struct Loop {
    double to_screen_ms;   // burst start to screen, mean
    double floor_ms;       // ... the least it could be on average: the burst's work and `need`
    double commit_ms;      // commit to screen, mean
    double behind;         // the part of the pictures shown a refresh or more after the first the compositor
                           // could show them at (held behind the one before: fifo's chain slipped)
    double out_of_step;    // the part of the pictures (own and in-between) shown a different number of refreshes
                           // after the one each was meant for than most are (one number for all: steady)
    double best_ms, lead_ms;
    uint64_t moved;
};
int64_t g_clock = 0;
Loop loop(double hz, double game_hz, bool exact, double seconds, double work_ms, int stall_every, double stall_ms,
          int hiccup_every, bool between = false, double need_ms = 4.6, bool trace = false) {
    const int64_t P = (int64_t)(1e9 / hz + 0.5);
    g_test_now = [] { return g_clock; };
    g_test_sleep = [](int64_t ns) { g_clock += ns; };
    g_clock = 1'000'000'000 / P * P + P / 3;   // (the first frame's clock read off the vblanks)
    g_enabled = true, g_active = false, g_fresh = true, g_T = P, g_T_exact = true, g_k = 1;
    g_fifo_on = true, g_dxgi = false, g_exact = exact, g_smooth_motion = exact, g_sweep = false;
    g_lead_set = false, g_settled = false, g_streak = 0, g_quiet = 0;
    g_skip = 5, g_prev_t = 0, g_best = 0, g_best_late = 0, g_overrun_seen = false, g_drop = false;
    g_window.clear(), g_late.clear();
    g_target = 0, g_frame_at = 0, g_game_hz = 0, g_budget = 4 * MS, g_burst_start = 0;
    g_samples.assign(512, 0), g_sample_at = 0;
    n_moved = 0, n_frames = 0, n_overrun = 0, n_resync = 0;
    uint32_t rnd = 777;
    auto uniform = [&](double a, double b) { rnd = rnd * 1664525u + 1013904223u; return a + (b - a) * (rnd >> 8) / 16777216.0; };
    struct Q {
        int64_t r, c, target;
        bool overrun, feedback, shown;
        int k;
        int64_t meant;   // the refresh it is meant for (target + its refresh's index)
        bool tail;
    };
    std::vector<Q> queue;
    int64_t last_r = 0;
    uint64_t commits = 0;
    double off[8] = {};   // refreshes after the one meant (-2 to 5), shown pictures
    auto deliver = [&](int64_t upto) {
        while (!queue.empty() && queue.front().r <= upto) {
            const Q q = queue.front();
            queue.erase(queue.begin());
            if (q.shown && q.tail) off[std::clamp<long>(std::lround((double)(q.r - q.meant) / (double)P), -2L, 5L) + 2]++;
            if (q.feedback) presented(q.r, q.c, q.target, q.overrun, P, q.k);
        }
    };
    double n_tail = 0, sum = 0, floor = 0, d_sum = 0, behind = 0;
    const int frames = (int)(seconds * game_hz);
    for (int i = 0; i < frames; i++) {
        wait_next();
        const int64_t start = g_clock;
        const bool stall = stall_every > 0 && i > 0 && i % stall_every == 0;
        const int64_t work = (int64_t)(work_ms * uniform(0.9, 1.1) * MS) + (stall ? (int64_t)(stall_ms * MS) : 0);
        g_clock += work;
        deliver(g_clock);
        if (!frame(1.0 / game_hz) || g_k == 0) continue;
        wait_commit();
        const int64_t c = g_clock;
        const double need = need_ms + uniform(-0.4, 0.4);
        const bool tail = (double)i >= (seconds - 30) * game_hz;
        auto shown_at = [&](int64_t at, bool held, bool empty) {
            int64_t r = (at + (int64_t)(need * MS) + P - 1) / P * P;
            if (hiccup_every > 0 && ++commits % (uint64_t)hiccup_every == 0) r += P;
            if (held) r = std::max(r, last_r + P);
            else if (!queue.empty() && queue.back().r >= r) {   // taken with the one queued last
                // (an empty hold commit: the picture stays, its feedback discarded but the hold's
                // standing in for it, at the same refresh: committed())
                r = queue.back().r;
                if (!empty) {
                    if (queue.back().feedback) n_discarded++, g_prev_t = 0, queue.back().feedback = false;
                    queue.back().shown = false;
                }
            }
            return last_r = r;
        };
        // (fifo_barrier: the picture's commit, then the frame's others)
        bool held = !g_drop;
        g_drop = g_overrun && drains_late();
        const int64_t r = shown_at(c, held, false);
        queue.push_back({r, c, g_target, g_overrun, true, true, g_k, g_target, tail});
        const int64_t own = (c + (int64_t)(need * MS) + P - 1) / P * P;   // (the first it could be shown at)
        g_clock += MS / 10;
        for (int h = 1; h < g_k; h++) {
            if (!between && exact_catch()) g_drop = true;   // (committed(): empty hold commits, the picture's feedback stood in for)
            held = !g_drop;
            g_drop = false;
            const int64_t rh = shown_at(g_clock, held, !between);
            queue.push_back({rh, g_clock, 0, false, false, between, -1, g_target + h * P, tail});
        }
        if (trace)
            fprintf(stderr, "sim %5d %s start->screen %6.2f could %6.2f commit->screen %6.2f lead %6.2f target-moment %6.2f k %d\n", i,
                    stall ? "STALL" : "     ", (double)(r - start) / 1e6, (double)(own - start) / 1e6, (double)(r - c) / 1e6,
                    (double)g_lead / 1e6, ((double)g_target - g_frame_at) / 1e6, g_k);
        if (tail && !stall) {
            n_tail++, sum += (double)(r - start), floor += (double)work + need * MS, d_sum += (double)(r - c);
            behind += r - own > P / 2;
        }
    }
    g_test_now = nullptr, g_test_sleep = nullptr;
    Loop m{};
    m.to_screen_ms = sum / n_tail / 1e6, m.floor_ms = floor / n_tail / 1e6, m.commit_ms = d_sum / n_tail / 1e6;
    m.behind = behind / n_tail;
    double all = 0, most = 0;
    for (const double n : off) all += n, most = std::max(most, n);
    m.out_of_step = all > 0 ? 1.0 - most / all : 0;
    m.best_ms = (double)g_best / MS, m.lead_ms = (double)g_lead / MS, m.moved = n_moved;
    return m;
}

// Smooth motion asked for on Windows' way (DWM's vblank read each frame, the grid put on it), with a
// core that makes no in-between pictures (the 64-bit PC loader's games): a 120.000 Hz game on a display
// at 119.985 Hz whose vblank reads +-0.2 ms off (a fixed-seed generator), `seconds` of the game loop on
// the made-up clock. `no_between`: the core says so (set_no_in_between); without it, as before the
// fix. Each frame's refreshes counted, and the frames given none or 2 and more, in stretches (one less
// than a second after the last: the same stretch)
struct Drift {
    uint64_t frames = 0, none = 0, more = 0, ones = 0, stretches = 0, resyncs = 0;
    double longest_s = 0;
    uint64_t exact = 0, rep_none = 0, rep_more = 0, rep_stretches = 0;   // pacing's own count (the exit report's)
    double rep_longest_s = 0;
    int said = 0;   // the "not used" line, times said
    std::string line;   // ... and as said
};
Drift drift(bool no_between, double seconds, double display_hz = 119.985) {
    static int64_t P;
    P = (int64_t)(1e9 / display_hz + 0.5);
    static uint32_t rnd;
    static auto uniform = [](double a, double b) { rnd = rnd * 1664525u + 1013904223u; return a + (b - a) * (rnd >> 8) / 16777216.0; };
    rnd = 4242;
    static int said;
    static std::string line;
    said = 0, line.clear();
    g_test_log = [](const char *s) {
        if (strstr(s, "makes no in-between pictures")) said++, line = s;
    };
    g_test_now = [] { return g_clock; };
    g_test_sleep = [](int64_t ns) { g_clock += ns; };
    g_test_vblank = [](int64_t &v, int64_t &p) {
        v = g_clock / P * P + (int64_t)(uniform(-0.2, 0.2) * MS);   // the latest vblank, as read
        p = P;
        return true;
    };
    g_clock = 1'000'000'000 / P * P + P / 3;
    g_enabled = true, g_active = false, g_fresh = true, g_T = P, g_T_exact = true, g_k = 1;
    g_fifo_on = false, g_dxgi = false, g_dwm = true, g_exact = false, g_whole = false, g_sweep = false;
    g_smooth_motion = true, g_smooth_asked = true, g_no_between = no_between, g_no_between_said = false;
    g_lead_set = false, g_settled = false, g_streak = 0, g_quiet = 0;
    g_skip = 5, g_prev_t = 0, g_best = 0, g_best_late = 0, g_overrun_seen = false, g_drop = false;
    g_window.clear(), g_late.clear();
    g_target = 0, g_frame_at = 0, g_game_hz = 0, g_budget = 4 * MS, g_burst_start = 0;
    g_samples.assign(512, 0), g_sample_at = 0;
    n_moved = 0, n_frames = 0, n_overrun = 0, n_resync = 0;
    n_exact_frames = 0, n_off_none = 0, n_off_more = 0, n_off_stretches = 0, g_off_last = -1, g_off_start = 0, g_off_longest = 0;
    Drift d;
    int64_t last = -1, first = 0;
    const int frames = (int)(seconds * 120);
    for (int i = 0; i < frames; i++) {
        wait_next();
        g_clock += (int64_t)(1.0 * uniform(0.9, 1.1) * MS);   // the burst
        if (!frame(1.0 / 120)) continue;
        d.frames++;
        const int k = refreshes_per_frame();
        if (k > 0) wait_commit();
        if (k == 1) {
            d.ones++;
            continue;
        }
        d.none += k == 0, d.more += k >= 2;
        if (last < 0 || g_clock - last >= 1'000'000'000) d.stretches++, first = g_clock;
        last = g_clock;
        d.longest_s = std::max(d.longest_s, (double)(g_clock - first) / 1e9);
    }
    d.resyncs = n_resync;
    d.exact = n_exact_frames, d.rep_none = n_off_none, d.rep_more = n_off_more, d.rep_stretches = n_off_stretches, d.rep_longest_s = g_off_longest;
    d.said = said, d.line = line;
    g_test_now = nullptr, g_test_sleep = nullptr, g_test_vblank = nullptr, g_test_log = nullptr;
    g_dwm = false, g_no_between = false, g_smooth_motion = false, g_smooth_asked = false, g_exact = false;
    return d;
}

}  // namespace

int main(int argc, char **argv) {
    // test_pacing sim HZ GAME_HZ EXACT SECONDS WORK_MS STALL_EVERY STALL_MS HICCUP_EVERY [BETWEEN [trace]]: one
    // loop(), printed (HK_PACING_EXACT_CATCHUP=0: as before)
    if (argc > 9 && !strcmp(argv[1], "sim")) {
        const Loop m = loop(atof(argv[2]), atof(argv[3]), atoi(argv[4]), atof(argv[5]), atof(argv[6]), atoi(argv[7]), atof(argv[8]),
                            atoi(argv[9]), argc > 10 && atoi(argv[10]), 4.6, argc > 11);
        printf("start to screen %.2f ms (the least %.2f), commit to screen %.2f, %.1f %% a refresh or more behind, "
               "%.1f %% out of step; best %.2f, lead %.2f, moved %llu\n",
               m.to_screen_ms, m.floor_ms, m.commit_ms, m.behind * 100, m.out_of_step * 100, m.best_ms, m.lead_ms,
               (unsigned long long)m.moved);
        return 0;
    }
    const bool drain = !getenv("HK_PACING_DRAIN") || strcmp(getenv("HK_PACING_DRAIN"), "0") != 0;

    // fifo: windows missed after late commits leave the lead where it was, and are caught up
    start(true);
    CHECK(draining() == drain);
    int64_t lead = g_lead;
    for (int k = 0; k < 10; k++) CHECK(!miss_window(true));
    CHECK(g_lead == lead);
    CHECK(n_moved == 0);

    // a miss with no late commit before it is the deadline's: the lead up (a 32nd and the margin,
    // not settled yet), and after it a window missed after a late commit holds it again
    start(true);
    CHECK(!miss_window(true));
    lead = g_lead;
    CHECK(miss_window(false));
    CHECK(g_lead == lead + T / 32 + MARGIN);
    CHECK(g_settled);
    lead = g_lead;
    CHECK(!miss_window(true));
    CHECK(g_lead == lead);

    // while the deadline is still being looked for (not settled), a window missed after a late commit
    // doesn't count towards the commit later, and starts the count of pictures for it again: with two
    // such windows to each clean one the lead stays put (they fell through to that step: the lead came
    // down a 32nd every other window, to two refreshes after the vblank, and settled there)
    start(true);
    lead = g_lead;
    for (int k = 0; k < 20; k++) {
        CHECK(!miss_window(true));
        CHECK(!miss_window(true));
        while (g_skip > 0) picture(BEST);
        picture(BEST, true);
        window(BEST);
    }
    CHECK(!g_settled);
    CHECK(g_lead == lead);
    CHECK(n_moved == 0);

    // no fifo (DXGI's swap chain has its own rule; a display without fifo): a miss is the deadline's
    start(false);
    lead = g_lead;
    CHECK(miss_window(true));
    CHECK(g_lead == lead + T / 32 + MARGIN);

    // fifo: a late commit among the pictures skipped after a catch-up is seen: the window missed after
    // it is the game's, and the lead stays. (It went unseen: the next window's miss raised the lead,
    // and with a stall every 16-20 frames at 240 Hz it went up at each, without end)
    start(true);
    CHECK(!miss_window(true));
    CHECK(g_skip == 6);
    lead = g_lead;
    picture(BEST);
    picture(BEST);
    picture(BEST, true);
    CHECK(g_overrun_seen);
    CHECK(g_skip >= 4 && g_window.empty());   // (the pictures after it may still be behind it)
    {
        const Seen a = now();
        g_drop = false;
        window(BEST + T);
        if (draining()) CHECK(g_drop);
        else CHECK(g_target == a.target + T);
        CHECK(g_lead == lead && n_moved == a.moved);
    }
    // ... and among the four skipped after another late commit, the last of them too
    start(true);
    picture(BEST, true);
    CHECK(g_skip == 4);
    picture(BEST);
    picture(BEST);
    picture(BEST);
    picture(BEST, true);
    CHECK(g_overrun_seen && g_skip == 4);
    lead = g_lead;
    CHECK(!miss_window(false));
    CHECK(g_lead == lead && n_moved == 0);
    // a late commit every fourth picture: nothing is judged (each window would be the game's), and the
    // lead stays where it was, not raised and not let down
    start(true);
    lead = g_lead;
    for (int k = 0; k < 400; k++) picture(k % 4 ? BEST + T : BEST, k % 4 == 0);
    CHECK(g_lead == lead && n_moved == 0 && g_window.empty());

    // no fifo, not DXGI (a display without fifo): a late commit among the skipped ones is one of them
    // (counted down as before), and a miss after it is still the deadline's
    start(false);
    CHECK(miss_window(false));
    CHECK(g_skip == 6);
    picture(BEST, true);
    CHECK(g_skip == 5);
    lead = g_lead;
    CHECK(miss_window(false));
    CHECK(g_lead > lead);

    // DXGI: the pictures after a late commit may be queued behind it, shown a refresh late with their
    // own commits on time; a late commit among the skipped ones keeps the four after it out of the
    // window as one outside them does
    start(false, true);
    g_skip = 6;   // (as after a catch-up)
    picture(BEST);
    picture(BEST);
    picture(BEST);
    picture(BEST);
    picture(BEST);
    picture(BEST, true);
    CHECK(g_skip == 4 && g_late.empty());
    for (int k = 0; k < 4; k++) picture(BEST, false, T);
    CHECK(g_skip == 0 && g_late.empty());

    // The modelled display (model()): the lead found, raised as far as the deadline needs, and left
    // there, at 60, 120 and 240 Hz, fifo or not, at the game's own speed or not. Now: 2 to 4 raises,
    // none in the last 20 s, the commit 0.0 to 0.9 ms ahead of the deadline at the end; at 240 Hz a
    // lead of 2.9-3.2 ms (the 2 ms stretch) and 4.4-4.7 ms (the 3 ms move). Judged by commit to screen
    // (as before 2026-11-22), 60 and 120 Hz came out the same in these 90 s, but 240 Hz ran away: 140
    // to 150 raises and a lead of 106-114 ms after the stretch, 742 to 751 raises and 558-565 ms with
    // the deadline moved (296-300 of them in the last 20 s), each raise a refresh skipped
    for (const double hz : {60.0, 120.0, 240.0})
        for (const bool fifo : {true, false})
            for (const bool exact : {false, true})
                for (const bool moved : {false, true}) {
                    const Model m = model(hz, fifo, exact, !moved, moved);
                    printf("pacing model: %3.0f Hz, %s, %s, %s: lead %5.2f ms, commit to screen %+.2f ms over the need, "
                           "moved %llu times (%llu in the last 20 s), %d refreshes skipped or pictures dropped\n",
                           hz, fifo ? "fifo   " : "no fifo", exact ? "exact speed" : "locked     ",
                           moved ? "deadline 3 ms later from 40 s" : "deadline 2 ms later 20-30 s ", m.lead_ms, m.excess_ms,
                           (unsigned long long)m.moved, (unsigned long long)m.moved_late, m.catch_ups);
                    CHECK(m.moved <= 6);
                    CHECK(m.moved_late == 0);
                    CHECK(m.excess_ms > -0.5 && m.excess_ms < 2.5);
                }

    // The whole loop (loop()) at the game's own speed with fifo (HK_PACING_EXACT_CATCHUP; with
    // HK_PACING_DRAIN=0 neither is used). Before it (2026-11-26), at 240 Hz with a 120 Hz game: after
    // each hold-up the pictures a refresh late until a window was judged (hold-ups every 12 frames:
    // 73 % of them, commit to screen 8.8 ms, burst start to screen 17.0 ms); after the compositor's own
    // misses a refresh late for good, the lead raised at each (58.49 Hz: 100 %, 5 raises, 23.7 ms);
    // each frame's first refresh up to a refresh after its moment (no hold-ups: 14.8 ms), a whole one
    // for a game a nanosecond over 2 refreshes (120 Hz display, 60 Hz game: 23.0 ms). Now 0-5 %,
    // 1 raise, 14.0, 20.3-21.0, 11.8 and 18.1 ms. Locked (not the game's own speed) as it was
    if (drain) {
        auto show = [](const char *what, const Loop &m) {
            printf("pacing loop: %-58s start to screen %5.2f ms (the least %.2f), commit to screen %5.2f, %4.1f %% behind, "
                   "%4.1f %% out of step, lead %5.2f, moved %llu\n",
                   what, m.to_screen_ms, m.floor_ms, m.commit_ms, m.behind * 100, m.out_of_step * 100, m.lead_ms,
                   (unsigned long long)m.moved);
        };
        Loop m = loop(240, 120, true, 120, 4.15, 12, 6, 0);
        show("240 Hz, 120 Hz game, a 6 ms hold-up every 12 frames", m);
        CHECK(m.behind < 0.02 && m.commit_ms < 7.0 && m.to_screen_ms < 15.0);
        m = loop(240, 120, true, 120, 4.15, 12, 6, 0, true);
        show("... with in-between pictures", m);
        CHECK(m.behind < 0.02 && m.out_of_step < 0.05 && m.to_screen_ms < 15.5);
        m = loop(240, 58.49, true, 120, 3, 33, 8, 500, true);
        show("240 Hz, 58.49 Hz game, in-between, compositor misses", m);
        CHECK(m.behind < 0.1 && m.moved <= 2 && m.out_of_step < 0.1 && m.to_screen_ms < 22.0);
        m = loop(240, 58.49, true, 120, 3, 33, 8, 500);
        show("... held frames", m);
        CHECK(m.behind < 0.02 && m.moved <= 2 && m.to_screen_ms < 21.5);
        m = loop(240, 120, true, 120, 4.15, 0, 0, 0);
        show("240 Hz, 120 Hz game, no hold-ups", m);
        CHECK(m.behind < 0.01 && m.to_screen_ms < 13.0);
        m = loop(120, 60, true, 120, 4.15, 12, 6, 300, true);
        show("120 Hz, 60 Hz game (1 ns over 2 refreshes), in-between", m);
        CHECK(m.behind < 0.02 && m.to_screen_ms < 20.0);
        // locked: the same with the switch or without
        const bool was = g_exact_catch;
        g_exact_catch = true;
        const Loop on = loop(240, 120, false, 60, 4.15, 33, 8, 500);
        g_exact_catch = false;
        const Loop off = loop(240, 120, false, 60, 4.15, 33, 8, 500);
        g_exact_catch = was;
        show("locked, 240 Hz, 120 Hz game, hold-ups, compositor misses", on);
        CHECK(on.to_screen_ms == off.to_screen_ms && on.commit_ms == off.commit_ms && on.lead_ms == off.lead_ms && on.moved == off.moved);
    }

    // A long hold-up, then steady frames (the 64-bit PC beatmania IIDX's scene changes on a 120 Hz
    // cabinet, 2026-12-11): the log's account (Said) of what it does to the schedule. The game at its
    // own 120 Hz on a display a little slower (119.996 Hz), a 700 ms hold-up 30 s in: one re-sync,
    // said with its cause; the frames' first refresh put on their moments (0 after it) and then
    // drifting later by the display's slowness, a frame at a time (the room from the burst's start to
    // the commit time grows with it); every picture counted once by its room and by the time since the re-sync; a picture shown
    // a refresh late said with its room. And HK_PACING_ROOM_MS: the room never under its least
    {
        static std::vector<std::string> said;
        g_test_log = [](const char *s) { said.push_back(s); };
        auto fresh = [] {
            said.clear();
            std::fill(std::begin(g_said), std::end(g_said), 0);
            std::fill(std::begin(n_room), std::end(n_room), 0), std::fill(std::begin(n_room_late), std::end(n_room_late), 0);
            std::fill(std::begin(n_since), std::end(n_since), 0), std::fill(std::begin(n_since_late), std::end(n_since_late), 0);
            g_commit_n = 0, g_resync_at = 0, g_resync_frame = 0, g_burst_began = 0;
        };
        auto has = [](const char *what) {
            for (const std::string &s : said)
                if (s.find(what) != std::string::npos) return true;
            return false;
        };
        // the commits' room and first refresh after the moment, n frames after the re-sync (from the ring)
        auto at = [](uint64_t frame, double &room, double &delta) {
            for (const Commit &c : g_commits)
                if (c.frame == frame && c.target) {
                    room = (double)(c.at - c.burst) / 1e6, delta = c.delta / 1e6;
                    return true;
                }
            return false;
        };
        const double hz = 119.996, game = 120;
        const int64_t P = (int64_t)(1e9 / hz + 0.5);
        const double drift_ms = ((double)P - 1e9 / game) / 1e6;   // a frame's drift of the first refresh after the moment
        // (the ring keeps the last 64 commits: the frames looked at are run to, the rest after)
        // (as through DXGI: no fifo catch-up, so the moments aren't snapped onto the refreshes as they drift)
        const bool catch_was = g_exact_catch;
        g_exact_catch = false;
        fresh();
        g_room_floor = 0;
        Loop m = loop(hz, game, true, 30.0 + 0.7 + 1.0, 0.7, 3600, 700, 0);
        CHECK(n_resync == 1 && has("re-synced") && has("the frame came") && has("now 0 (the moments put on the refreshes)"));
        const uint64_t resync = g_resync_frame;
        double room = 0, d0 = 0, d1 = 0;
        CHECK(at(n_frames - 1, room, d1));
        const uint64_t after = n_frames - 1 - resync;
        CHECK(after > 60 && after < 400);
        // (its frame's first refresh after its moment: the display's slowness, a frame at a time)
        CHECK(std::fabs(d1 - (double)after * drift_ms) < 0.05);
        uint64_t counted = 0;
        for (int i = 0; i < ROOM_BINS; i++) counted += n_room[i];
        uint64_t counted_since = 0;
        for (int i = 0; i < SINCE_BINS; i++) counted_since += n_since[i];
        CHECK(counted > 3000 && counted_since == counted);
        printf("pacing hold-up: re-sync at frame %llu, %llu frames later the first refresh %.3f ms after the moment (%.4f ms a frame), "
               "room %.2f ms, budget %.2f ms; %llu pictures counted, start to screen %.2f ms\n", (unsigned long long)resync,
               (unsigned long long)after, d1, drift_ms, room, (double)g_budget / 1e6, (unsigned long long)counted, m.to_screen_ms);
        (void)d0;
        // a picture shown a refresh after the one meant: said with its room and time since the re-sync
        said.clear();
        g_said[SAID_LATE] = 0;
        const Commit c = g_commits[(g_commit_n - 1) % 64];
        const uint64_t late_before = n_room_late[room_bin(c.at - c.burst)];
        presented(c.target + P, c.at, c.target, false, P, 1);
        CHECK(has("shown 1 refresh after the one meant: its burst started") && has("after the last re-sync"));
        CHECK(n_room_late[room_bin(c.at - c.burst)] == late_before + 1);
        // HK_PACING_ROOM_MS=6: after the hold-up's bursts have left the budget's count, the room at least 6 ms
        fresh();
        g_room_floor = 6 * MS;
        loop(hz, game, true, 30.0 + 0.7 + 10.0, 0.7, 3600, 700, 0);
        CHECK(at(n_frames - 1, room, d1) && room >= 6.0 - 0.01);
        CHECK(g_budget >= 6 * MS);
        printf("pacing hold-up, HK_PACING_ROOM_MS=6: room %.2f ms, budget %.2f ms at the end\n", room, (double)g_budget / 1e6);
        // ... and without it, the same run: the budget back at the burst's own (the 0.7 ms work + 1 ms)
        fresh();
        g_room_floor = 0;
        loop(hz, game, true, 30.0 + 0.7 + 10.0, 0.7, 3600, 700, 0);
        CHECK(at(n_frames - 1, room, d1) && room < 6.0 && g_budget < 3 * MS);
        printf("pacing hold-up, as by default: room %.2f ms, budget %.2f ms at the end\n", room, (double)g_budget / 1e6);
        g_exact_catch = catch_was;
        g_test_log = nullptr;
    }

    // DXGI, settled, a deadline that stays (3.2 ms before the vblank, +-0.3 ms from picture to picture):
    // a quiet minute lets the lead down a step; it used to come down again to the lead it had missed
    // at and miss there again, every few minutes (a cabinet: 141 let-downs and 48 raises in 80
    // minutes). With the lead floor it stays above the lead last missed at, until ten quiet minutes
    // forget it: fewer pictures late. HK_PACING_LEAD_FLOOR=0's way: as before
    {
        auto dxgi_run = [](bool floor_on, int minutes, uint64_t &late_pictures, uint64_t &raises, double &lead_ms) {
            const int64_t P = 8'333'333;
            g_active = true, g_T = P, g_T_exact = true, g_k = 1;
            g_fifo_on = false, g_dxgi = true, g_exact = true, g_sweep = false;
            g_lead = 6 * MS, g_lead_set = true, g_settled = true, g_streak = 0, g_quiet = 0, g_missed_once = false;
            g_skip = 0, g_prev_t = 0, g_best = 0, g_best_late = 0, g_overrun_seen = false;
            g_window.clear(), g_late.clear();
            g_lead_floor_on = floor_on, g_lead_floor = INT64_MIN, g_lead_floor_quiet = 0;
            n_moved = 0;
            uint32_t rnd = 777;
            auto uniform = [&](double a, double b) { rnd = rnd * 1664525u + 1013904223u; return a + (b - a) * (rnd >> 8) / 16777216.0; };
            int64_t target = 1'000'000'000;
            late_pictures = 0;
            const bool catch_was = g_exact_catch;
            g_exact_catch = false;
            for (int64_t i = 0; i < (int64_t)minutes * 60 * 120; i++) {
                target += P;
                const int64_t c = target - g_lead;
                const double need = 3.2 + uniform(-0.3, 0.3);
                const bool late = g_lead < (int64_t)(need * MS);
                late_pictures += late;
                presented(target + (late ? P : 0) + 2 * MS, c, target, false, P, 1);
            }
            g_exact_catch = catch_was;
            raises = n_moved, lead_ms = (double)g_lead / MS;
        };
        uint64_t late_on = 0, late_off = 0, up_on = 0, up_off = 0;
        double lead_on = 0, lead_off = 0;
        dxgi_run(true, 80, late_on, up_on, lead_on);
        dxgi_run(false, 80, late_off, up_off, lead_off);
        printf("pacing lead floor (DXGI, 80 minutes, the deadline 3.2 +-0.3 ms): %llu pictures late, %llu raises, lead %.2f ms; "
               "without it (HK_PACING_LEAD_FLOOR=0): %llu late, %llu raises, lead %.2f ms\n", (unsigned long long)late_on,
               (unsigned long long)up_on, lead_on, (unsigned long long)late_off, (unsigned long long)up_off, lead_off);
        CHECK(late_on * 2 < late_off && up_on < up_off);
        CHECK(lead_on >= 3.2);
        g_lead_floor_on = true, g_lead_floor = INT64_MIN, g_lead_floor_quiet = 0, g_dxgi = false;
    }

    // Smooth motion with no in-between pictures (drift()), 4 minutes: at the game's exact rate (before the
    // fix) frames given no refresh (not shown, the frame before shown twice), in stretches of seconds
    // each time a frame's moment drifts across a refresh within the vblank reading's jitter (a refresh
    // every 67 s; the frame's first refresh is the first at or after its moment, so here it's 0s, not
    // 2s, that the jitter makes); held for their whole refreshes (the fix), every frame 1 refresh, and
    // the log says why once
    {
        const Drift before = drift(false, 240), after = drift(true, 240);
        // (and a display a little faster, 120.015 Hz: the same)
        const Drift before_f = drift(false, 240, 120.015), after_f = drift(true, 240, 120.015);
        printf("pacing drift (120 Hz game, 119.985 Hz display, vblank read +-0.2 ms, 240 s, no in-between pictures): at the exact rate "
               "%llu frames given none, %llu given 2+, of %llu, in %llu stretches, the longest %.1f s (the exit report's: %llu, %llu, "
               "%llu, %.1f s); held for their refreshes %llu of %llu given 1, %llu none, %llu 2+\n",
               (unsigned long long)before.none, (unsigned long long)before.more, (unsigned long long)before.frames,
               (unsigned long long)before.stretches, before.longest_s, (unsigned long long)before.rep_none, (unsigned long long)before.rep_more,
               (unsigned long long)before.rep_stretches, before.rep_longest_s, (unsigned long long)after.ones, (unsigned long long)after.frames,
               (unsigned long long)after.none, (unsigned long long)after.more);
        printf("pacing drift, the display at 120.015 Hz: at the exact rate %llu frames given none, %llu given 2+, in %llu stretches, "
               "the longest %.1f s; held for their refreshes %llu of %llu given 1\n", (unsigned long long)before_f.none,
               (unsigned long long)before_f.more, (unsigned long long)before_f.stretches, before_f.longest_s,
               (unsigned long long)after_f.ones, (unsigned long long)after_f.frames);
        printf("pacing drift: the log's line: %s\n", after.line.c_str());
        CHECK(before.none > 10 && before_f.none > 10);
        CHECK(before_f.stretches >= 2 && before_f.stretches <= 6 && before_f.longest_s >= 1.0 && before_f.rep_none == before_f.none);
        CHECK(after_f.ones == after_f.frames && after_f.said == 1);
        CHECK(before.stretches >= 2 && before.stretches <= 6 && before.longest_s >= 1.0);
        CHECK(before.rep_none == before.none && before.rep_more == before.more && before.rep_stretches == before.stretches);
        CHECK(before.exact == before.frames && before.said == 0);
        CHECK(after.frames > 28000 && after.ones == after.frames && after.none == 0 && after.more == 0);
        CHECK(after.exact == 0 && after.said == 1 && after.resyncs == 0);
        // (Linux's own paths, Wayland's fifo or none, aren't DWM's: their g_exact is decided as before)
    }

    if (g_failed) fprintf(stderr, "%d failed\n", g_failed);
    else printf("pacing: all hold (%s)\n", drain ? "the next commit dropped" : "HK_PACING_DRAIN=0: the grid moved");
    return g_failed ? 1 : 0;
}
