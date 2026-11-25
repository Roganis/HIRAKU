// SPDX-License-Identifier: GPL-3.0-or-later
// A PC game's picture that comes while it owes frames (runtime/pc/owed.h): made up when its frame
// was quicker than a period (a game catching up), shown when it took a period or more (a game that
// can't keep its rate would otherwise never show a picture); either way, while frames are owed, the
// game goes on at once: a game whose every frame takes a little over a period draws as fast as it
// can, never a frame in two or three of the shell's
#include "pc/owed.h"

#include <cmath>
#include <cstdio>

static int fails;
static void expect(double frame_ms, double period_ms, bool want) {
    const bool show = hk::pc::show_owed_picture(frame_ms, period_ms);
    if (show != want) {
        fprintf(stderr, "show_owed_picture(%g ms, period %g ms): %d, expected %d\n", frame_ms, period_ms, show, want);
        fails++;
    }
}

// The frame loop (core.cpp's run), in milliseconds: the game draws each frame in `frame_ms` from its
// go; the shell shows a frame at each `period_ms` (a show returns at the next refresh after it's
// asked for, a frame's sound with it), and shows the last again when no picture has come a period
// after the last shown; pictures owed are made up or shown by owed_picture. `stall_at`: one frame
// of the game's that long (a hold-up). The game's frames over the refreshes gone by (its charts'
// speed against its music's, a frame's sound for each, for a game that counts its charts in
// frames); `owed_left`: still owed at the end
struct Run {
    double speed;
    int owed_left;
};
static Run run(double frame_ms, double period_ms, double stall_ms = 0, double seconds = 20) {
    const double end = seconds * 1e3;
    auto refresh_after = [&](double t) { return (std::floor(t / period_ms + 1e-9) + 1) * period_ms; };
    double t = 0, last = 0, go_at = 0, pic_at = frame_ms;
    int owed = 0, game = 0, n = 0;
    auto go = [&](double at) {
        go_at = at;
        pic_at = at + (stall_ms > 0 && ++n == 60 ? stall_ms : frame_ms);
    };
    while (t < end) {
        if (pic_at <= last + period_ms) {   // the picture first
            t = std::max(t, pic_at);
            game++;
            const hk::pc::OwedPicture p = hk::pc::owed_picture(owed, pic_at - go_at, period_ms);
            const double came = t;
            pic_at = 1e300;
            if (!p.show) {
                owed--;
                go(came);
                continue;
            }
            if (p.go_at_once) go(came);
            t = last = refresh_after(t);
            if (!p.go_at_once) go(t);
        } else {   // shown again
            t = last = refresh_after(last + period_ms);
            if (++owed > 60) owed = 0;   // (given up: MAX_OWED at the rate)
        }
    }
    return {game / (t / period_ms), owed};
}

static void expect_speed(double frame_ms, double period_ms, double want, double stall_ms = 0, double within = 0.01) {
    const Run r = run(frame_ms, period_ms, stall_ms);
    if (std::fabs(r.speed - want) > within || (frame_ms < period_ms && r.owed_left)) {
        fprintf(stderr, "a game of %g ms frames (a %g ms stall) at %g ms a frame: at %.3f of its rate, %d frames owed; expected %.3f, none\n",
                frame_ms, stall_ms, period_ms, r.speed, r.owed_left, want);
        fails++;
    }
}

int main() {
    // the loop: a game that keeps its rate, at its rate; one that can't, as fast as it can draw
    // (2026-11-25: RED at 120 Hz, 8.5 ms frames, at half speed with the go after the shell's frame)
    const double p120 = 1e3 / 120;
    expect_speed(4.0, p120, 1.0);
    expect_speed(8.0, p120, 1.0);
    expect_speed(8.5, p120, p120 / 8.5);
    expect_speed(10.0, p120, p120 / 10.0);
    // ... less a little where its picture comes while the last is being shown again (the loop
    // busy with that frame: the go after it), more often the slower it is: 12 ms, 0.60 for 0.69
    expect_speed(12.0, p120, 0.60, 0, 0.03);
    expect_speed(5.0, 1e3 / 240, (1e3 / 240) / 5.0);
    // a hold-up (a 40 ms frame) in a quick game: made up, nothing left owed
    expect_speed(2.0, p120, 1.0, 40.0);
    expect_speed(6.0, p120, 1.0, 40.0);
    // the choice: in time as any; owed, made up or shown, the game on at once
    if (hk::pc::owed_picture(0, 12.0, p120).show != true || hk::pc::owed_picture(0, 12.0, p120).go_at_once ||
        hk::pc::owed_picture(1, 2.0, p120).show || !hk::pc::owed_picture(1, 2.0, p120).go_at_once ||
        !hk::pc::owed_picture(1, 9.0, p120).show || !hk::pc::owed_picture(1, 9.0, p120).go_at_once) {
        fprintf(stderr, "owed_picture: not as expected\n");
        fails++;
    }
    // catching up after a hold-up: frames drawn at once, made up
    expect(0.5, 1e3 / 120, false);
    expect(2.0, 1e3 / 120, false);
    expect(5.0, 1e3 / 60, false);
    expect(8.0, 1e3 / 120, false);   // just under the period: still a gain
    // a game slower than its rate (a 64-bit PC IIDX's music select: 11 ms a frame at 120 Hz): shown
    expect(11.0, 1e3 / 120, true);
    expect(1e3 / 120, 1e3 / 120, true);
    expect(17.0, 1e3 / 60, true);
    expect(5.0, 1e3 / 240, true);
    // no rate known: as before
    expect(50.0, 0, false);
    if (fails) return 1;
    puts("owed pictures: all as expected");
    return 0;
}
