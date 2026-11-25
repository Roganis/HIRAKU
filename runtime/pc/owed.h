// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// A PC game's picture that comes while it owes frames (core.cpp's frame loop: frames shown again
// while it was late, made up by not showing its next pictures and telling it to go on at once).
// Making up works only with frames quicker than a period: a picture whose own frame (from its go
// to its arrival) took a whole period or more made nothing up (a frame was shown again while it
// was drawn), and a game whose every frame takes that long would never show a picture again. Such
// a picture is shown as it comes; the frames still owed are made up later if the game gets quicker,
// or given up with the other pauses' (MAX_OWED). The catch-up of a game that is fast (its frames
// drawn at once, far under a period) is as it was.
// While it owes frames the game is told to go on at once, its picture shown or not: a shown one's
// go waiting for the shell's next frame (as a picture in time) made a game whose every frame took a
// little over a period run a frame in two or three of the shell's (its picture just after a frame
// was shown again, shown at the next, and only then its go): a 120 Hz IIDX's charts, counted in its
// frames, at half speed or less while its music, a frame's sound for every shell frame, went on
// (2026-11-25, RED with its 120 Hz mod on a cabinet). Gone on at once, it draws as fast as it can:
// its notes fall behind its music only by what it really can't keep.

namespace hk::pc {

// Show (true) or make up (false) a picture that came while frames are owed: its frame took
// `frame_ms` from its go, a frame of the game's rate is `period_ms`
inline bool show_owed_picture(double frame_ms, double period_ms) {
    return period_ms > 0 && frame_ms >= period_ms;
}

// A picture that came, with `owed` frames owed: shown or made up, and whether the game's next frame
// starts at once (before the show: a frame owed, or none shown) or with the shell's next frame
struct OwedPicture {
    bool show;
    bool go_at_once;
};
inline OwedPicture owed_picture(int owed, double frame_ms, double period_ms) {
    if (owed <= 0) return {true, false};   // in time: as any
    return {show_owed_picture(frame_ms, period_ms), true};
}

}  // namespace hk::pc
