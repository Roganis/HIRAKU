// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>
#include <cstdlib>
#include <thread>
#ifdef __linux__
#include <sched.h>
#include <sys/prctl.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <powrprof.h>
#endif

#include "../shell/core.h"
#include "../shell/smoothgate.h"
#include "../shell/mixlevel.h"
#include "../shell/sys.h"
#include "../lang/lang.h"
#include "macro.h"
#include "pacing.h"
#include "alsa.h"
#include "asio.h"
#include "wasapi.h"
#include "soundwatch.h"
#include "directsound.h"
#include "audiofill.h"
#include "lampview.h"
#include "shaderview.h"
#include "statsview.h"
#include "notice.h"
#include "warp.h"
#include "menukey.h"
#include "menuview.h"
#include "modscript.h"
#include "picture.h"
#include "gpupicture.h"
#include "record.h"
#include "input.h"
#include "../core/prof.h"
#ifdef _WIN32
#include "swapchain.h"
#endif

// The report's text is built in one buffer: a piece that doesn't fit is cut, and the pieces after it
// are left out (snprintf's own count would run past the end, and the next piece's room go negative)
static int put(char *b, size_t size, int n, const char *fmt, ...) {
    if (n < 0 || (size_t)n + 1 >= size) return n;
    va_list ap;
    va_start(ap, fmt);
    const int m = vsnprintf(b + n, size - (size_t)n, fmt, ap);
    va_end(ap);
    return m < 0 ? n : (int)std::min((size_t)n + (size_t)m, size - 1);
}

namespace hk::host {

static void watch_audio();   // below: the sound's way out, opened again if it stopped taking the sound
static void stats_window(statsview::Window &w);   // below: the window's numbers for the performance overlay
static void log_display(const char *when);         // below: the window's display and size, in the run log

namespace {
// (read by the sound device's own thread too, in the callback below: atomic)
std::atomic<uint64_t> g_settle_until{0};   // window/renderer setup right after opening: not a stall
std::atomic<uint64_t> g_device_pulls{0}, g_device_short{0};   // the device's pulls, and those the queue fell short of
// signalled at each pull, for who waits for the queue to go down (wait_pull). Never taken down: the
// sound device's thread signals it until the process is gone, and a program that ends by exit()
// (the game menu with its choice made) would otherwise have it destroyed under that thread
hk::sys::Wake &g_pulled = *new hk::sys::Wake;
std::atomic<uint64_t> g_device_short_late{0};                  // ... of those, after the game's boot (g_tune_from)
// the last pull the queue fell short of: what was there and what the device asked for (bytes of the
// stream's output, the device's format: g_out_bytes_per_ms), for the slow-frame line
std::atomic<int> g_short_avail{-1}, g_short_want{0};
double g_out_bytes_per_ms = 0;   // the stream's output: bytes a millisecond (0: not known)
std::atomic<uint64_t> g_tune_from{0};   // the queue target self-tunes from here on (window_open + 10 s)

// window_set_split: each of the frame's monitors (Core::screens) in a window of its own
bool g_split_wanted = false, g_split = false;
SDL_Window *g_win2 = nullptr;     // the second monitor's window (player 2's)
SDL_Renderer *g_ren2 = nullptr;   // ... its SDL renderer, without OpenGL
SDL_Texture *g_tex2 = nullptr;
std::vector<uint32_t> g_half[2];  // the frame's two halves, when split

// A new window: 480 lines a scale step, as wide as the core's monitor shape makes them (640 for
// 4:3; IIDX's 16:9 tube, 853), or one of its monitors' when split
static int window_width(int scale) {
    // HK_WINDOW_WIDTH=N: N pixels wide (what shows beside the picture, mods' side panels, tried
    // without a wide display: with HK_WINDOW_SNAP)
    if (const char *e = getenv("HK_WINDOW_WIDTH"); e && atoi(e) >= 160) return atoi(e);
    double a = core().display_aspect();
    if (a <= 0) a = 4.0 / 3.0;
    if (g_split) a /= core().screens();
    return (int)std::lround(480.0 * scale * a);
}
SDL_Window *g_win = nullptr;
SDL_Renderer *g_ren = nullptr;
SDL_Texture *g_tex = nullptr;
SDL_GLContext g_gl = nullptr;     // OpenGL (the picture modes, runtime/host/picture.h), else the SDL renderer
#ifdef _WIN32
// OpenGL's context made on a hidden window of its own, the game's window (g_win) made without OpenGL
// and given only the DXGI swap chain. A graphics driver that takes over a window OpenGL is set up on
// (AMD's "OpenGL Triple Buffering") then has no hold on the game's: Windows refused the swap chain
// there (E_ACCESSDENIED). open_gl does it by itself where DXGI lists an AMD card and OpenGL is AMD's;
// HK_GL_OWN_WINDOW=0: never, any other value: always. Null: OpenGL on g_win
SDL_Window *g_gl_win = nullptr;
// How open_gl chose about g_gl_win, for start_dxgi's words when the swap chain is refused:
// plain (no AMD card listed, or OpenGL not AMD's), off (HK_GL_OWN_WINDOW=0), split (a
// window for each monitor), failed (no hidden window or context for it), own (g_gl_win made)
enum class GlOwn { plain, off, split, failed, own };
GlOwn g_gl_own = GlOwn::plain;
// OpenGL's own swap in use because Windows refused the swap chain with E_ACCESSDENIED, on an AMD
// card: window_close leaves the windows alone (the driver's hook crashed on their last messages)
bool g_gl_swap_refused_amd = false;
#endif
// The window OpenGL's context is made current on: OpenGL's own (g_gl_win), else the game's
SDL_Window *gl_window() {
#ifdef _WIN32
    if (g_gl_win) return g_gl_win;
#endif
    return g_win;
}
std::string g_shaders_dir, g_title, g_macro;   // g_macro: the code macro being typed, for the title
bool g_title_dirty = false;
std::vector<std::string> g_picture_config;
picture::Mode g_mode = picture::Mode::off, g_shown = picture::Mode::off;
SDL_AudioStream *g_audio = nullptr;
int g_tw = 0, g_th = 0;
SDL_FRect g_dst{};                // where the frame goes in the logical presentation (SDL renderer path)
// Where each window (the first, and the second when split) last showed its picture, in its pixels,
// and which part of the frame that was: the mouse's place in the frame, for a core whose screen is
// touched (Core::input_position("Pointer"): the C33 cabinet's touch panel)
struct PointerView {
    int x = 0, y = 0, w = 0, h = 0;   // the picture's place in the window (pixels)
    int fx = 0, fw = 0, fh = 0;       // the frame's columns fx..fx+fw it showed, and its height
} g_pview[2];
std::chrono::steady_clock::time_point g_t0;
bool g_started = false;

int g_rate = 44100;               // the core's audio rate (Core::audio_rate)
std::string g_audio_device;       // window_set_audio_output: an ALSA device to have alone ("": the default);
                                  // Windows: an output device by name
bool g_audio_exclusive = false;   // Windows: WASAPI exclusive mode (wasapi.h)
std::string g_audio_asio;         // Windows: an ASIO driver (asio.h)
int g_audio_buffer = 0;           // ... and the device buffer in frames (0: 128)
std::string g_audio_output;       // what it got, for the report
int g_target_frames = 0;          // audio queued ahead, when audio paces
int g_target_min = 0;             // ... the starting setting: self-tuning keeps it at least this
bool g_audio_fixed = false;       // window_set_audio_fixed: no self-tuning
std::atomic<bool> g_fast{false};  // Tab held, or the fast start-up (host/warp.h): run as fast as possible (audio is dropped); the sound's thread reads it
bool g_tab = false;               // Tab held
int g_device_frames = 0;
bool g_quit = false;
std::string g_menu_key;   // --game-menu-key: a binding held like the 10-key's 5, 7 and 3 (host/menukey.h)
std::atomic<bool> g_interrupt{false};   // window_interrupt: Ctrl-C, the waits on the sound end
SoundWatch g_sound_watch;         // whether the device still takes the sound (host/soundwatch.h)
int g_audio_level = 0;            // the way out: 0 the one asked for, 1 the system's default only, 2 none
int g_audio_again = 0;            // times it was opened again in the run (the report)
uint64_t g_audio_opened_ns = 0;   // when it was last opened
bool g_display_sync = true;       // display pacing (pacing.h)
bool g_smooth_motion = false;     // --smooth-motion: the core's in-between pictures on the frame's other refreshes
uint64_t g_in_between = 0;        // how many it showed (the exit report)
uint64_t g_smooth_frames = 0, g_smooth_open = 0;   // frames shown with it asked for; of them in a song (smoothgate.h)
bool g_beam = false, g_beam_ok = false;   // --crt-beam, and its shader built
float g_beam_gamma = 2.2f, g_beam_gain = 0.7f;
uint64_t g_beam_frames = 0, g_beam_without = 0;   // frames through it, and not (the exit report)
const char *g_beam_why = nullptr;                 // the last reason a frame went without
std::atomic<double> g_ratio{1.0}; // the audio stream's frequency ratio: the game's speed, steered (the direct path's thread steers it too)
// Display sync off, and the core hands its sound on once per frame (Core::audio_per_frame): the
// window waits for the sound after showing a frame, before the next one runs (window_frame), and
// push_chunk doesn't wait. Waiting in push_chunk, which the core calls just before the frame hook,
// put that wait between a frame's ~2 ms of emulation and its picture: a frame (16.7 ms) from the
// controls being read to the picture, where display sync takes a few milliseconds.
bool g_frame_paced = false;
uint64_t g_frame_start_ns = 0;    // when the window last let a frame run (the controls just read)
int g_low_frames = -1;            // display sync: the queue at its least as the frame's chunks came (-1: none yet), for steer_audio
// ... and with a core whose picture comes at the end of vertical blank, near the frame's start,
// with the frame's work and its sound still to come (Core::picture_after_sound: DJ Main), the
// picture is kept here until that sound has been handed on (next_frame shows it, before it waits).
// Shown at once, its draw, its hold and the display taking it stood between the frame's start and
// its sound: on the IIDX cabinet (crt-royale on a GTX 1650, a 4 ms ASIO buffer, a 5 ms queue kept
// fixed) the sound came 4-8 ms after the frame's start on a third of the frames, the queue ran
// dry each time, and beatmania 7th MIX ran at 55 frames a second instead of 58: what the device
// plays as silence, a machine paced by its sound never makes up.
struct KeptPicture {
    std::vector<uint32_t> rgb;
    int w = 0, h = 0;
    double vsec = 0;
    bool has = false;
} g_kept;
uint64_t g_kept_shown = 0;        // pictures shown that way (the exit report)
uint64_t g_last_push_end = 0;     // the host's work since then is what must fit (push_chunk)
int g_queued_after = 0;           // frames queued at g_last_push_end
bool g_log_stalls = getenv("HK_LOG_STALLS") != nullptr;   // each stall, break and second's lead, to stderr

// The queue target's self-tuning (unless window_set_audio_fixed). As each chunk comes, the lead it
// needed: the target, less what was left of the queue, plus a device buffer (the device takes
// whole buffers: less than one left can break the sound). The target is what covers all but the
// two worst seconds of the last minute, never below the starting setting, at most 30 ms: it grows
// for late frames that keep coming and comes back down when they stop, and a stall no sensible
// lead covers (a rare one) breaks the sound once instead of adding to every keysound for the rest
// of the run.
struct LeadTuner {
    static constexpr int SECS = 60, SPARED = 2;   // a minute, but for its 2 worst seconds
    float worst[SECS] = {};                       // each second's largest needed lead, ms
    uint64_t sec_of[SECS] = {};                   // the second each slot holds (+1; 0: none)
    int lo = 0, hi = 0;                           // the target's range over the run (frames)
    uint64_t cur = 0;
    void add(uint64_t now_ns, float need) {
        const double target_ms = g_target_frames * 1000.0 / g_rate;
        const uint64_t sec = now_ns / 1'000'000'000ull + 1;
        const int i = (int)(sec % SECS);
        if (sec_of[i] != sec) sec_of[i] = sec, worst[i] = 0;
        const bool past = need > worst[i] && need > target_ms;
        worst[i] = std::max(worst[i], need);
        if (g_log_stalls && sec != cur && cur)
            fprintf(stderr, "lead: second %llu needed %.2f ms, target %.2f ms\n", (unsigned long long)cur, worst[cur % SECS], target_ms);
        if (past || sec != cur) {   // a lead past the target, or a new second (one falls out of the minute)
            cur = sec;
            retune(sec);
        }
    }
    void retune(uint64_t sec) {
        float all[SECS];   // seconds not seen yet (the first minute of tuning) count as needing nothing
        for (int i = 0; i < SECS; i++) all[i] = sec_of[i] && sec_of[i] + SECS > sec ? worst[i] : 0.0f;
        std::nth_element(all, all + SPARED, all + SECS, std::greater<float>());
        const int frames = (int)std::ceil(all[SPARED] * g_rate / 1000.0);
        g_target_frames = std::clamp(frames, g_target_min, std::max(g_target_min, g_rate * 30 / 1000));
        lo = std::min(lo, g_target_frames);
        hi = std::max(hi, g_target_frames);
    }
} g_tuner;

// The run's three latest chunks (after the first 10 s): the lead each needed (LeadTuner) and where
// the time since the chunk before went, for the exit report
struct LateChunks {
    struct Late {
        float need = 0, gap = 0, wait = 0, cat[prof::NCAT] = {}, by[pacing::NWAIT] = {};
        uint64_t frame = 0;
    } worst[3];
    uint64_t wait_mark = 0;   // prof::g_wait_ticks at the chunk before
    uint64_t by_mark[pacing::NWAIT] = {};   // ... and pacing::waited_by()
    void mark() {
        wait_mark = prof::g_wait_ticks;
        std::copy(pacing::waited_by(), pacing::waited_by() + pacing::NWAIT, by_mark);
    }
    void add(float need, double gap) {
        if (need > worst[2].need) {
            Late l;
            l.need = need, l.gap = (float)gap, l.frame = core().frame_count();
            l.wait = (float)((prof::g_wait_ticks - wait_mark) * prof::ns_per_tick() / 1e6);
            for (int k = 0; k < pacing::NWAIT; k++) l.by[k] = (float)((pacing::waited_by()[k] - by_mark[k]) * prof::ns_per_tick() / 1e6);
            for (int c = 0; c < prof::NCAT; c++) l.cat[c] = (float)(prof::ns((prof::Cat)c) / 1e6);
            int k = 2;
            for (; k > 0 && need > worst[k - 1].need; k--) worst[k] = worst[k - 1];
            worst[k] = l;
        }
    }
} g_late;


// With g_frame_paced, each picture is held until a steady time after its frame started: the slow
// end of recent frames' emulation and drawing (as display sync's burst budget, pacing.cpp), so the
// pictures keep the game's cadence while a frame's work varies (pop'n 9: 1-8 ms with the GS).
struct FrameBudget {
    std::vector<int64_t> samples = std::vector<int64_t>(256, 0);
    size_t at = 0;
    int64_t budget = 0;           // ns; 0 until 64 frames are in
    void add(int64_t ns) {
        samples[at++ % samples.size()] = ns;
        if (at % 64) return;      // the 99th percentile of the recent ones, plus 0.5 ms
        std::vector<int64_t> s(samples.begin(), samples.begin() + (long)std::min(at, samples.size()));
        std::nth_element(s.begin(), s.begin() + (long)(s.size() * 99 / 100), s.end());
        budget = std::min(s[s.size() * 99 / 100] + 500'000, (int64_t)12'000'000);
    }
    // the picture is ready: wait until its time
    void hold(uint64_t start_ns) {
        if (!start_ns) return;
        const int64_t ready = (int64_t)(prof::now_ns() - start_ns);
        add(ready);
        if (budget > ready) {
            const uint64_t w0 = prof::ticks();
            SDL_DelayPrecise((Uint64)(budget - ready));
            pacing::waited(prof::ticks() - w0, pacing::Wait::hold);
        }
    }
} g_frame_budget;
double g_last_vsec = -1;
void (*g_glFlush)() = nullptr;
auto g_last_poll = std::chrono::steady_clock::now();
uint64_t g_pointer_until = 0;     // the pointer shown over the game until then, unless the mouse moves again (0: hidden, or left alone)
constexpr uint64_t POINTER_NS = 2'500'000'000ull;
// The pointer over the game, for a moment: in a window whenever the mouse moves, in full screen only
// to take the performance overlay's panel with (below)
void show_pointer() {
    if (!SDL_CursorVisible()) SDL_ShowCursor();
    g_pointer_until = prof::now_ns() + POINTER_NS;
}
std::atomic<bool> g_picture_asked{false};   // F12 (window_picture_asked)
std::atomic<bool> g_record_asked{false};    // F6 (window_record_asked)
std::atomic<bool> g_screenshot_asked{false};   // F5 (window_screenshot_asked)

// The mouse on a touched screen (Core::input_position("Pointer") >= 0: the C33 cabinet's small
// display): the left button's presses, and moves while it's down, as "Pointer X"/"Pointer Y" (the
// frame's pixels) and "Pointer" (down). True if the event was that
bool pointer_event(const SDL_Event &e) {
    const bool press = (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) && e.button.button == SDL_BUTTON_LEFT;
    const bool drag = e.type == SDL_EVENT_MOUSE_MOTION && (e.motion.state & SDL_BUTTON_LMASK);
    if (!press && !drag) return false;
    if (core().input_position("Pointer") < 0) return false;
    SDL_Window *w = SDL_GetWindowFromEvent(&e);
    const int k = w && w == g_win2 && g_split ? 1 : 0;
    if (!w || (w != g_win && w != g_win2)) return false;
    const float mx = press ? e.button.x : e.motion.x, my = press ? e.button.y : e.motion.y;
    int fx, fy;
    if (g_gl || k == 1) {
        const PointerView &v = g_pview[k];
        if (v.w <= 0 || v.h <= 0) return true;
        const float density = SDL_GetWindowPixelDensity(w) > 0 ? SDL_GetWindowPixelDensity(w) : 1.0f;
        fx = v.fx + (int)std::floor((mx * density - v.x) * v.fw / v.w);
        fy = (int)std::floor((my * density - v.y) * v.fh / v.h);
    } else {   // the SDL renderer: its logical presentation, the frame at g_dst
        float lx = 0, ly = 0;
        if (!g_ren || g_dst.w <= 0 || g_dst.h <= 0 || !SDL_RenderCoordinatesFromWindow(g_ren, mx, my, &lx, &ly)) return true;
        fx = (int)std::floor((lx - g_dst.x) * g_tw / g_dst.w);
        fy = (int)std::floor((ly - g_dst.y) * g_th / g_dst.h);
    }
    core().set_input("Pointer X", fx);
    core().set_input("Pointer Y", fy);
    core().set_input("Pointer", press ? e.type == SDL_EVENT_MOUSE_BUTTON_DOWN : 1);
    return true;
}

// The PC keyboard typing for the game (Core::input_position("Typing") == 1: the C33 cabinet's
// program reading its touch keyboard): letters, digits, '.', '-', '_' (Shift+-), Backspace ('\b'),
// Enter ('\r') and the arrows left and right ('<', '>') as "Type" (the character), not as the
// controls they're bound to. A key whose press was typed has its release kept from the controls too
bool typing_event(const SDL_Event &e) {
    static bool typed[SDL_SCANCODE_COUNT];
    if (e.type != SDL_EVENT_KEY_DOWN && e.type != SDL_EVENT_KEY_UP) return false;
    const SDL_Scancode sc = e.key.scancode;
    if (sc < 0 || sc >= SDL_SCANCODE_COUNT) return false;
    if (e.type == SDL_EVENT_KEY_UP) {
        const bool was = typed[sc];
        typed[sc] = false;
        return was;
    }
    if (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) return false;
    const SDL_Keycode k = e.key.key;
    int c = 0;
    if (k >= SDLK_A && k <= SDLK_Z) c = 'A' + (int)(k - SDLK_A);
    else if (k >= SDLK_0 && k <= SDLK_9) c = '0' + (int)(k - SDLK_0);
    else if (k >= SDLK_KP_1 && k <= SDLK_KP_9) c = '1' + (int)(k - SDLK_KP_1);
    else if (k == SDLK_KP_0) c = '0';
    else if (k == SDLK_PERIOD || k == SDLK_KP_PERIOD) c = '.';
    else if (k == SDLK_MINUS || k == SDLK_KP_MINUS) c = e.key.mod & SDL_KMOD_SHIFT ? '_' : '-';
    else if (k == SDLK_UNDERSCORE) c = '_';
    else if (k == SDLK_BACKSPACE) c = '\b';
    else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) c = '\r';
    else if (k == SDLK_LEFT) c = '<';
    else if (k == SDLK_RIGHT) c = '>';
    if (!c || core().input_position("Typing") != 1) return false;
    if (!e.key.repeat) core().set_input("Type", c);
    typed[sc] = true;
    return true;
}

// Poll controls: called every few milliseconds of emulated time.
void poll() {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||   // (either window, when split)
            (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE))
            g_quit = true;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
            (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
            SDL_Window *w = SDL_GetWindowFromEvent(&e);   // the window with the keyboard
            if (!w) w = g_win;
            bool fs = SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN;
            SDL_SetWindowFullscreen(w, !fs);
        }
        if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && e.key.key == SDLK_TAB) {
            g_tab = e.type == SDL_EVENT_KEY_DOWN;
            const bool was = g_fast;
            g_fast = g_tab || warp::on();
            if (g_fast && !was && g_audio) SDL_ClearAudioStream(g_audio);
        }
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && (e.key.mod & SDL_KMOD_CTRL) &&
            e.key.key >= SDLK_1 && e.key.key <= SDLK_9) {   // Ctrl+1..9: the game's code macros
            macro::trigger((size_t)(e.key.key - SDLK_1));
            continue;   // not a game input
        }
        {   // F7: the performance overlay; the mouse drags its panel (host/statsview.h)
            const bool mouse = e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP;
            const float density = g_win ? SDL_GetWindowPixelDensity(g_win) : 0.0f;   // (the mouse's coordinates to pixels)
            if ((!mouse || SDL_GetWindowFromEvent(&e) == g_win) && statsview::event(e, density > 0 ? density : 1.0f)) continue;
            // in full screen the pointer is hidden: there while the mouse moves, to take the panel with
            if (e.type == SDL_EVENT_MOUSE_MOTION && statsview::level() != statsview::Level::off && g_win &&
                (SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN))
                show_pointer();
            // in a window it goes once the mouse has been still for a moment, and is back as it moves
            if (SDL_Window *w = mouse ? SDL_GetWindowFromEvent(&e) : nullptr;
                w && (w == g_win || w == g_win2) && !(SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN))
                show_pointer();
        }
        if (pointer_event(e)) continue;
        if (typing_event(e)) continue;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F9) {   // F9: the game's lights
            lampview::toggle();
            continue;
        }
        if (shaderview::event(e, g_mode, g_gl != nullptr))   // F8: the shader's settings (its controls: not the game's)
            continue;
        if (!g_menu_key.empty())   // the player's own way out to the game menu, held (host/menukey.h)
            if (const int r = input_binding_event(g_menu_key, e)) {
                menukey::input(menukey::OWN_KEY, r > 0);
                continue;
            }
        // F12: this screen, the game's picture. After the player's own way out (a key:F12 there is
        // theirs), and only while none of the game's controls is bound to F12: one that is stays the
        // control's, the key going on to the bindings and no picture taken
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F12 && !input_key_bound(e)) {
            g_picture_asked = true;
            continue;
        }
        // F6: the game recorded to a video file, or no longer (host/record.h), likewise unless a control has it
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F6 && !input_key_bound(e)) {
            g_record_asked = true;
            continue;
        }
        // F5: a screenshot of the game's own picture (host/screenshot.h), likewise unless a control has it
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F5 && !input_key_bound(e)) {
            g_screenshot_asked = true;
            continue;
        }
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F10 && g_gl)   // F10: off, light, full, lola
            g_mode = g_mode == picture::Mode::off     ? picture::Mode::light
                   : g_mode == picture::Mode::light ? picture::Mode::full
                   : g_mode == picture::Mode::full  ? picture::Mode::lola
                                                    : picture::Mode::off;
        if (e.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED || e.type == SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED)
            pacing::display_changed();
        if (const char *what = e.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED       ? "on another display"
                               : e.type == SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED ? "a display's mode changed"
                               : e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN      ? "full screen"
                               : e.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN      ? "out of full screen"
                                                                                  : nullptr;
            what && (e.type == SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED || SDL_GetWindowFromEvent(&e) == g_win))
            log_display(what);
        // the window out of sight and back (Alt+Tab, minimized, covered), in the run log with the game's
        // frame: what a picture that stopped or stuttered went with (the first 16 times a run)
        if (const char *what = e.type == SDL_EVENT_WINDOW_FOCUS_LOST     ? "another window took the keyboard"
                               : e.type == SDL_EVENT_WINDOW_FOCUS_GAINED ? "the keyboard back"
                               : e.type == SDL_EVENT_WINDOW_MINIMIZED    ? "minimized"
                               : e.type == SDL_EVENT_WINDOW_RESTORED     ? "restored"
                               : e.type == SDL_EVENT_WINDOW_OCCLUDED     ? "out of sight"
                                                                         : nullptr;
            what && g_win && SDL_GetWindowFromEvent(&e) == g_win) {
            static int said = 0;
            if (said++ < 16)
                fprintf(stderr, "window: %s at frame %llu%s\n", what, (unsigned long long)core().frame_count(),
                        said == 16 ? " (not said again)" : "");
        }
        // no pointer over the game in fullscreen (it would also keep the compositor from
        // scanning the picture out directly, where the pointer isn't a plane of its own)
        if (e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN) SDL_HideCursor();
        if (e.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN) show_pointer();
        if (e.type == SDL_EVENT_JOYSTICK_ADDED) input_joystick_added(e.jdevice.which);
        if (e.type == SDL_EVENT_JOYSTICK_REMOVED) input_joystick_removed(e.jdevice.which);
        input_event(e);
    }
    if (g_pointer_until && prof::now_ns() > g_pointer_until && !statsview::dragging()) {
        g_pointer_until = 0;
        SDL_HideCursor();
    }
    auto now = std::chrono::steady_clock::now();
    input_update(std::chrono::duration<double, std::milli>(now - g_last_poll).count());
    g_last_poll = now;
    watch_audio();
}

// The sound queued for the device, in bytes (none without a device: nothing to wait for)
int queued_bytes() { return g_audio ? std::max(0, SDL_GetAudioStreamQueued(g_audio)) : 0; }

// An OpenGL 3.3 window; false (and nothing left open) if it can't run here.
bool open_gl(const char *title, int scale) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    // opaque, 8 bits a channel: a buffer the compositor can scan out directly in fullscreen,
    // skipping its own composition (and a frame's worth of its latency)
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
#ifdef _WIN32
    // OpenGL on a hidden window of its own (g_gl_win): HK_GL_OWN_WINDOW unset or empty: where DXGI lists
    // an AMD card and OpenGL turns out to be AMD's; 0: never; anything else: always. Without an AMD card
    // nothing of it is tried (no window, no context): the plain way below, as before
    const char *e = getenv("HK_GL_OWN_WINDOW");
    const bool forced = e && *e && strcmp(e, "0") != 0, automatic = !e || !*e;
    g_gl_own = forced || automatic ? GlOwn::plain : GlOwn::off;
    // (the second window, when split, presents with OpenGL's own swap: OpenGL on the game's windows then)
    if ((forced || automatic) && g_split) {
        g_gl_own = GlOwn::split;
        if (forced)
            fprintf(stderr, "video: HK_GL_OWN_WINDOW is set, but not used with a window for each monitor (the second "
                            "presents with OpenGL): OpenGL on the game's windows\n");
    } else if (forced || (automatic && dxgi::amd_adapter())) {
        const char *who = forced ? "HK_GL_OWN_WINDOW is set" : "an AMD card";
        if (!(g_gl_win = SDL_CreateWindow("", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN))) {
            fprintf(stderr, "video: %s, but there is no window for OpenGL (%s): OpenGL on the game's window\n", who, SDL_GetError());
            g_gl_own = GlOwn::failed;
        } else if (!(g_gl = SDL_GL_CreateContext(g_gl_win))) {   // (current on it: gl_amd can ask)
            fprintf(stderr, "video: %s, but no OpenGL context on a window of its own (%s): OpenGL on the game's window\n", who,
                    SDL_GetError());
            g_gl_own = GlOwn::failed;
        } else if (!forced && !dxgi::gl_amd()) {   // an AMD card, but OpenGL on another: as if nothing was tried
            fprintf(stderr, "video: an AMD card, but OpenGL isn't AMD's (another card draws): OpenGL on the game's window\n");
        } else {
            g_gl_own = GlOwn::own;
            if (forced) fprintf(stderr, "video: OpenGL on a window of its own (HK_GL_OWN_WINDOW is set)\n");
            else
                fprintf(stderr, "video: an AMD card: OpenGL on a window of its own, the game's window left to the DXGI swap chain "
                                "(Radeon Software's \"OpenGL Triple Buffering\" takes over a window OpenGL is set up on; "
                                "HK_GL_OWN_WINDOW=0 turns this off)\n");
        }
        if (g_gl_own != GlOwn::own) {
            if (g_gl) SDL_GL_DestroyContext(g_gl);
            if (g_gl_win) SDL_DestroyWindow(g_gl_win);
            g_gl = nullptr, g_gl_win = nullptr;
        }
    }
    if (g_gl_win) {   // the game's window without OpenGL: no pixel format, nothing of OpenGL's on it
        g_win = SDL_CreateWindow(title, window_width(scale), 480 * scale, SDL_WINDOW_RESIZABLE);
        if (g_win && (SDL_GetWindowFlags(g_win) & SDL_WINDOW_OPENGL))   // (SDL set OpenGL up on it all the same)
            fprintf(stderr, "video: OpenGL on a window of its own, but SDL made the game's window an OpenGL one all the same\n");
        if (!g_win) SDL_GL_DestroyContext(g_gl), g_gl = nullptr;   // (no window: below, nothing left open)
    } else
#endif
    {
        g_win = SDL_CreateWindow(title, window_width(scale), 480 * scale, SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL);
        if (g_win) g_gl = SDL_GL_CreateContext(g_win);
    }
    if (g_gl) SDL_GL_SetSwapInterval(0);   // as with the renderer: presenting never waits for the display
    if (g_gl && picture::init(g_shaders_dir, g_picture_config)) {
        picture::set_monitor(core().monitor_khz());
        if (g_beam) {
            g_beam_ok = picture::set_beam(true, {g_beam_gamma, g_beam_gain, core().monitor_turned(), core().screens()});
            if (!g_beam_ok) fprintf(stderr, "picture: the CRT beam's shader doesn't build here: no beam\n");
        }
        return true;
    }
    fprintf(stderr, "picture: no OpenGL 3.3 (%s): the SDL renderer, sharp pixels only\n", g_gl ? "see above" : SDL_GetError());
    picture::shutdown();
    if (g_gl) SDL_GL_DestroyContext(g_gl);
    if (g_win) SDL_DestroyWindow(g_win);
#ifdef _WIN32
    if (g_gl_win) SDL_DestroyWindow(g_gl_win);
    g_gl_win = nullptr;
#endif
    g_gl = nullptr;
    g_win = nullptr;
    return false;
}
}  // namespace

void window_set_picture(const std::string &mode, const std::string &shaders_dir, const std::vector<std::string> &config_dirs) {
    if (!picture::parse_mode(mode, g_mode)) fprintf(stderr, "picture: %s is not off, light, full or lola\n", mode.c_str());
    g_shaders_dir = shaders_dir;
    g_picture_config = config_dirs;
}

void window_set_display_sync(bool on) { g_display_sync = on; }
void window_set_lights_overlay(bool on) { lampview::set_shown(on); }
bool window_picture_asked() { return g_picture_asked.exchange(false); }
bool window_record_asked() { return g_record_asked.exchange(false); }
bool window_screenshot_asked() { return g_screenshot_asked.exchange(false); }
bool window_set_stats_overlay(const std::string &level, const std::string &store) {
    statsview::Level l;
    if (!statsview::parse_level(level, l)) return false;
    statsview::set_source(stats_window);
    statsview::set_store(store);
    statsview::set_level(l);
    return true;
}
void window_set_menu_key(const std::string &binding) { g_menu_key = binding; }
bool window_set_shader_key(const std::string &spec) {
    const size_t eq = spec.find('=');
    return eq != std::string::npos && shaderview::set_control(spec.substr(0, eq), spec.substr(eq + 1));
}
// smooth motion on this frame: asked for, and (--smooth-motion songs) a song being played (shell/smoothgate.h)
static bool smooth_now() { return g_smooth_motion && smoothgate::open(); }
void window_set_smooth_motion(bool on) {
    g_smooth_motion = on, pacing::set_smooth_asked(on), pacing::set_smooth_motion(smooth_now() || g_beam);
}
bool window_smooth_motion() { return g_smooth_motion; }
void window_set_beam(bool on, float gamma, float gain) {
    g_beam = on, g_beam_gamma = gamma, g_beam_gain = gain;
    pacing::set_smooth_motion(on || smooth_now());   // the game at its own speed, every refresh a picture
    pacing::set_whole_refreshes(on);                     // ... the same refreshes every frame where it nearly fits
}

void window_set_audio_output(const std::string &device, int frames, bool exclusive) {
    g_audio_device = device;
    g_audio_buffer = frames;
    g_audio_exclusive = exclusive;
}

void window_set_audio_asio(const std::string &driver) { g_audio_asio = driver; }

namespace {
float g_volume = 1.0f;   // the player's volume and the game's level together (audio_push)
double g_volume_db = 0, g_level_db = 0;
std::vector<float> g_out;   // audio_push's samples after the DC blocker and the volume
double g_dc_x[2], g_dc_y[2];
void volume_again() { g_volume = (float)std::pow(10.0, (g_volume_db + g_level_db) / 20.0); }

// The mods' adjustment (shell/mixlevel.h: hk.volume), its gain ramped linearly over kRampMs from
// where it is to a new one, a stereo frame at a time, so that a change never clicks
mixlevel::Ramp g_mod_ramp;

// HK_WINDOW_WAV=FILE (a test switch): the sound as it goes to the device, after the volumes and the
// clamp, into a WAV file (32-bit float, stereo, the core's rate): what the player hears, for
// measuring a mod's volume (--wav has the core's own sound, before the window). HK_WINDOW_WAV_IN=FILE:
// the same sound before the volumes (after the DC blocker), sample for sample with it: a game whose
// sound isn't the same from run to run (the PC games) is measured against itself
struct WindowWav {
    const char *env;
    FILE *f = nullptr;
    uint64_t bytes = 0;
    bool asked = false;
};
WindowWav g_window_wav{"HK_WINDOW_WAV"}, g_window_wav_in{"HK_WINDOW_WAV_IN"};
std::vector<float> g_wav_in;   // volume_block's samples before the volumes, for HK_WINDOW_WAV_IN
void window_wav(WindowWav &g, const float *lr, int frames) {
    if (!g.asked) {
        g.asked = true;
        if (const char *e = getenv(g.env); e && *e) {
            g.f = fopen(e, "wb");
            if (g.f) fprintf(stderr, "window: the sound %s the volumes also into %s (%s)\n", &g == &g_window_wav ? "after" : "before", e, g.env);
        }
    }
    FILE *&g_window_wav_f = g.f;
    uint64_t &g_window_wav_bytes = g.bytes;
    if (!g_window_wav_f || frames <= 0) return;
    auto u32 = [](uint8_t *p, uint32_t v) { for (int k = 0; k < 4; k++) p[k] = (uint8_t)(v >> (8 * k)); };
    auto u16 = [](uint8_t *p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); };
    g_window_wav_bytes += (uint64_t)frames * 8;
    uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 3, 0, 2, 0};
    u32(h + 4, (uint32_t)std::min<uint64_t>(36 + g_window_wav_bytes, 0xffffffffu));
    u32(h + 24, (uint32_t)g_rate);
    u32(h + 28, (uint32_t)g_rate * 8);
    u16(h + 32, 8);
    u16(h + 34, 32);
    memcpy(h + 36, "data", 4);
    u32(h + 40, (uint32_t)std::min<uint64_t>(g_window_wav_bytes, 0xffffffffu));
    fseek(g_window_wav_f, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, g_window_wav_f);
    fseek(g_window_wav_f, 0, SEEK_END);
    fwrite(lr, 4, 2 * (size_t)frames, g_window_wav_f);
}

// The DC blocker, the volumes and the clamp, a block (audio_push's and the direct path's): `in` to
// `out`; the game's mix measured before them where a script reads it (shell/mixlevel.h)
void volume_block(const float *in, float *out, int frames, double *dc_x, double *dc_y) {
    const double r = 1.0 - 6.283185307179586 * 5.0 / g_rate;
    g_mod_ramp.to(mixlevel::adjust(), g_rate);
    const bool meter = mixlevel::g_metering.load(std::memory_order_relaxed);
    const bool wav_in = g_window_wav_in.f || !g_window_wav_in.asked;
    if (wav_in) g_wav_in.resize(2 * (size_t)frames);
    mixlevel::Measure m;
    float gain = g_volume * g_mod_ramp.gain;
    for (int i = 0; i < 2 * frames; i++) {
        const int c = i & 1;
        if (!c) gain = g_volume * g_mod_ramp.next();
        const double y = in[i] - dc_x[c] + r * dc_y[c];
        dc_x[c] = in[i];
        dc_y[c] = y;
        const float v = (float)y * gain;
        out[i] = std::clamp(v, -1.0f, 1.0f);
        if (wav_in) g_wav_in[(size_t)i] = (float)y;
        if (meter) {
            const double a = std::fabs(y);
            m.peak = std::max(m.peak, a);
            m.sum_squares += y * y;
            m.clipped += v > 1.0f || v < -1.0f;
        }
    }
    if (meter) {
        m.samples = 2 * (uint64_t)frames;
        mixlevel::add(m);
    }
    window_wav(g_window_wav, out, frames);
    if (wav_in) window_wav(g_window_wav_in, g_wav_in.data(), frames);
}
}
void window_set_volume(double db) { g_volume_db = db, volume_again(); }
void window_set_level(double db) { g_level_db = db, volume_again(); }
void window_set_audio_fixed(bool on) { g_audio_fixed = on; }
bool g_audio_own_clock = false;   // window_set_audio_own_clock
void window_set_audio_own_clock(bool on) {
    static const bool wanted = !getenv("HK_AUDIO_OWN_CLOCK") || strcmp(getenv("HK_AUDIO_OWN_CLOCK"), "0") != 0;
    g_audio_own_clock = on && wanted;
}
uint64_t g_fills = 0;             // steer_audio: the times the queue was topped up with silence, and how much
double g_fill_ms = 0;
// steer_audio's decision (host/audiofill.h; HK_AUDIO_FILL=half: the old rule), and what it knows of the
// frame before: the device's short pulls then, the pacing's fresh starts, the frame it was called for
hk::host::QueueSteer g_queue_steer = [] {
    hk::host::QueueSteer s;
    s.rule = hk::host::QueueSteer::rule_from_env();
    return s;
}();
uint64_t g_steer_shorts = 0, g_steer_fresh = 0, g_steer_frame = 0;
uint64_t g_next_frames = 0;       // next_frame's calls (steer_audio: whether the frame before was steered too)
uint64_t g_fill_lines = 0;        // the top-ups' log lines (the first FILL_LINES, then a count)
constexpr uint64_t FILL_LINES = 40;
void window_set_split(bool on) { g_split_wanted = on; }

namespace {
// When split: player 2's window beside the first; with two displays or more, player 1's on the
// leftmost and player 2's on the next (where the system lets a program place its windows: not
// on Wayland, where they're moved by hand), each then fullscreen there if asked
bool open_second(const std::string &title, int scale, bool fullscreen) {
    const int ww = window_width(scale), wh = 480 * scale;
    if (g_gl) {
        g_win2 = SDL_CreateWindow((title + " - 2P").c_str(), ww, wh, SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL);
        if (!g_win2 || !SDL_GL_MakeCurrent(g_win2, g_gl)) return false;
        SDL_GL_SetSwapInterval(0);
        SDL_GL_MakeCurrent(gl_window(), g_gl);
    } else {
        if (!SDL_CreateWindowAndRenderer((title + " - 2P").c_str(), ww, wh, SDL_WINDOW_RESIZABLE, &g_win2, &g_ren2)) return false;
        SDL_SetRenderVSync(g_ren2, 0);
    }
    SDL_SetWindowSize(g_win, ww, wh);
    int n = 0;
    SDL_DisplayID *ds = SDL_GetDisplays(&n);
    std::vector<std::pair<int, SDL_DisplayID>> byx;
    for (int k = 0; ds && k < n; k++) {
        SDL_Rect r;
        if (SDL_GetDisplayBounds(ds[k], &r)) byx.push_back({r.x, ds[k]});
    }
    SDL_free(ds);
    std::sort(byx.begin(), byx.end());
    if (byx.size() >= 2) {
        SDL_SetWindowPosition(g_win, SDL_WINDOWPOS_CENTERED_DISPLAY(byx[0].second), SDL_WINDOWPOS_CENTERED_DISPLAY(byx[0].second));
        SDL_SetWindowPosition(g_win2, SDL_WINDOWPOS_CENTERED_DISPLAY(byx[1].second), SDL_WINDOWPOS_CENTERED_DISPLAY(byx[1].second));
    } else {
        int x, y;
        SDL_GetWindowPosition(g_win, &x, &y);
        SDL_SetWindowPosition(g_win2, x + ww + 8, y);
    }
    if (fullscreen) SDL_SetWindowFullscreen(g_win2, true);
    g_title_dirty = true;   // " - 1P" on the first
    fprintf(stderr, "window: each monitor in its own window (%d displays)\n", (int)byx.size());
    return true;
}
}  // namespace


bool g_prio_rtkit = false;   // raise_priority went through RealtimeKit: window_open raises the other threads

// Feral's GameMode, if installed: asked for while the game runs (the CPU governor at performance
// and whatever else its gamemode.ini says), through its own library, as games that use it do
int (*g_gamemode_end)() = nullptr;
static std::string gamemode_start() {
#ifdef __linux__
    SDL_SharedObject *lib = SDL_LoadObject("libgamemode.so.0");
    if (!lib) return "";   // not installed
    auto start = reinterpret_cast<int (*)()>(SDL_LoadFunction(lib, "real_gamemode_request_start"));
    auto error = reinterpret_cast<const char *(*)()>(SDL_LoadFunction(lib, "real_gamemode_error_string"));
    g_gamemode_end = reinterpret_cast<int (*)()>(SDL_LoadFunction(lib, "real_gamemode_request_end"));
    if (!start) return "GameMode: its library has no real_gamemode_request_start";
    if (start() < 0) {
        g_gamemode_end = nullptr;
        return std::string("GameMode: refused (") + (error ? error() : "?") + ")";
    }
    return "GameMode: on while the game runs";
#else
    return "";
#endif
}

#ifdef __linux__
// The process's threads at normal priority raised through RealtimeKit, as raise_priority raised the
// one that asked: a thread it raises starts its own threads at normal priority again
// (SCHED_RESET_ON_FORK). Those that lowered themselves (Mesa's, at 19) or run real-time are left
static void raise_threads_rtkit(int nice) {
    std::error_code ec;
    for (const auto &e : std::filesystem::directory_iterator("/proc/self/task", ec)) {
        const pid_t tid = (pid_t)atoi(e.path().filename().c_str());
        if (tid <= 0 || sched_getscheduler(tid) != SCHED_OTHER) continue;
        errno = 0;
        if (getpriority(PRIO_PROCESS, (id_t)tid) == 0 && errno == 0) alsa::rtkit("MakeThreadHighPriority", (uint64_t)tid, false, nice);
    }
}
#endif

void preload_media() {
#ifdef __linux__
    // the files the machine has open now (its media), and the binary itself (the recompiled code is
    // most of it: a page first run is otherwise read from the disk then, a seek on a hard disk)
    std::vector<std::string> files;
    std::error_code ec;
    if (auto exe = std::filesystem::canonical("/proc/self/exe", ec); !ec) files.push_back(exe.string());
    for (const auto &e : std::filesystem::directory_iterator("/proc/self/fd", ec)) {
        auto t = std::filesystem::read_symlink(e.path(), ec);
        if (ec || t.empty() || t.string()[0] != '/' || t.string().rfind("/dev/", 0) == 0 || t.string().rfind("/proc/", 0) == 0 ||
            t.string().rfind("/sys/", 0) == 0)
            continue;
        if (!std::filesystem::is_regular_file(t, ec) || std::find(files.begin(), files.end(), t.string()) != files.end()) continue;
        files.push_back(t.string());
    }
    std::thread([files]() mutable {
        setpriority(PRIO_PROCESS, (id_t)gettid(), 19);   // behind everything; the disk too: idle class (bfq, mq-deadline honour it)
        syscall(SYS_ioprio_set, 1 /* IOPRIO_WHO_PROCESS */, (int)gettid(), 3 << 13 /* IOPRIO_CLASS_IDLE */);
        constexpr uint64_t MOST = 1ull << 30;   // a file up to 1 GB (a disc's or a ROM's; not a hard disk's image)
        // A larger one (a hard disk's image) is read into the cache too, last and not locked, while
        // there's room: up to 8 GB and a third of the memory free. A song's data read cold where the
        // game asked for it stopped the machine: pop'n music 3's 4.3 GB disk on a 5400 rpm drive,
        // 30-150 ms frames as it loaded its demo song (2026-11-16). The game's own reads go first
        // (this thread's disk class is idle)
        uint64_t room = 0;
        if (FILE *mi = fopen("/proc/meminfo", "r")) {
            char line[256];
            unsigned long long kb;
            while (fgets(line, sizeof line, mi))
                if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1) room = std::min<uint64_t>(8ull << 30, kb * 1024 / 3);
            fclose(mi);
        }
        // and locked there where RLIMIT_MEMLOCK allows (a PC short of memory otherwise takes the pages
        // back: under memory pressure, a page of code run the first time in minutes was read again)
        rlimit ml{};
        getrlimit(RLIMIT_MEMLOCK, &ml);
        uint64_t budget = ml.rlim_cur == RLIM_INFINITY ? UINT64_MAX : (uint64_t)ml.rlim_cur;
        if (const long pages = sysconf(_SC_PHYS_PAGES); pages > 0) budget = std::min(budget, (uint64_t)pages * 4096 / 16);   // at most 1/16 of the RAM
        // (the large ones last)
        if (files.size() > 1)
            std::stable_partition(files.begin() + 1, files.end(), [](const std::string &f) {
                std::error_code e;
                return std::filesystem::file_size(f, e) <= MOST;
            });
        const uint64_t t0 = prof::now_ns();
        uint64_t total = 0, locked = 0;
        int n = 0;
        std::vector<char> buf(4 << 20);
        for (size_t k = 0; k < files.size(); k++) {
            const std::string &f = files[k];
            std::error_code e2;
            const uint64_t size = std::filesystem::file_size(f, e2);
            if (e2 || size == 0 || (size > MOST && (k == 0 || size > room))) continue;
            const bool large = size > MOST;
            if (large) room -= size;
            bool done = false;
            if (k == 0 && locked + size <= budget) {   // the binary: its own mappings (code and data), locked
                if (FILE *maps = fopen("/proc/self/maps", "r")) {
                    char line[4096];
                    uint64_t got = 0;
                    while (fgets(line, sizeof line, maps)) {
                        unsigned long a, b;
                        char perm[8];
                        int at = 0;
                        if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %n", &a, &b, perm, &at) < 3 || !at) continue;
                        std::string path = line + at;
                        while (!path.empty() && (path.back() == '\n' || path.back() == ' ')) path.pop_back();
                        if (path == f && perm[0] == 'r' && mlock((void *)a, b - a) == 0) got += b - a;
                    }
                    fclose(maps);
                    if (got) locked += got, done = true;
                }
            } else if (k > 0 && !large && locked + size <= budget) {   // a medium: mapped, locked, kept for the run
                if (int fd = open(f.c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) {
                    void *p = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
                    close(fd);
                    if (p != MAP_FAILED && mlock(p, size) == 0) locked += size, done = true;
                    else if (p != MAP_FAILED) munmap(p, size);
                }
            }
            if (!done) {   // read into the page cache, at least
                FILE *fp = fopen(f.c_str(), "rb");
                if (!fp) continue;
                // a large one in reads of 256 KB, the kernel's own read-ahead off: a request on the
                // drive can't be overtaken, and the game's read waited 236 ms behind those of 4 MB
                size_t piece = buf.size();
                if (large) piece = 256 << 10, setvbuf(fp, nullptr, _IONBF, 0), posix_fadvise(fileno(fp), 0, 0, POSIX_FADV_RANDOM);
                while (fread(buf.data(), 1, piece, fp) == piece) {}
                fclose(fp);
            }
            total += size, n++;
        }
        fprintf(stderr, "preload: %d files, %.0f MB (the game's binary and media up to 1 GB, a hard disk's while memory allows) in memory "
                        "in %.1f s, %.0f MB of it locked there\n", n, total / 1e6, (prof::now_ns() - t0) / 1e9, locked / 1e6);
    }).detach();
#endif
}

std::string raise_priority() {
    if (std::string gm = gamemode_start(); !gm.empty()) fprintf(stderr, "%s\n", gm.c_str());
#ifdef __linux__
    // timer slack: a sleep may otherwise end up to 50 us late (the kernel's default, to batch wake-ups)
    prctl(PR_SET_TIMERSLACK, 1UL, 0UL, 0UL, 0UL);
    constexpr int WANT = -11;   // ahead of other programs; the sound server and the compositor are elsewhere
    rlimit rl{};
    getrlimit(RLIMIT_NICE, &rl);
    const int lowest = rl.rlim_cur == RLIM_INFINITY ? -20 : 20 - (int)rl.rlim_cur;   // RLIMIT_NICE's floor
    const pid_t tid = gettid();
    std::string via = "its own limits";
    if (lowest < 0) setpriority(PRIO_PROCESS, (id_t)tid, std::max(WANT, lowest));
    if (getpriority(PRIO_PROCESS, (id_t)tid) > WANT && alsa::rtkit("MakeThreadHighPriority", (uint64_t)tid, false, WANT).empty())
        via = "RealtimeKit", g_prio_rtkit = true;
    const int got = getpriority(PRIO_PROCESS, (id_t)tid);
    if (got >= 0) return "priority: normal (neither its limits nor RealtimeKit let it go higher); timer slack 1 us";
    return "priority: nice " + std::to_string(got) + " for the game's threads (through " + via + "); timer slack 1 us";
#elif defined(_WIN32)
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    // (two cabinets on one PC: the one whose window the other covers keeps its speed and its timer)
    return sys::full_speed() ? "priority: above normal, and not slowed down while its window is covered" : "priority: above normal";
#else
    return "priority: normal";
#endif
}

// The window's display and its mode, and the window's size and place, in the run log: when it opens
// and when its display, the display's mode or full screen changes (the first 12 times). What tells a
// display's own trouble (another mode or rate, HDR, a scaled or turned desktop, the window on another
// display than the one looked at) apart from the program's
static void log_display(const char *when) {
    static int said = 0;
    if (!g_win || said >= 12) return;
    said++;
    int n = 0;
    SDL_free(SDL_GetDisplays(&n));
    const SDL_DisplayID d = SDL_GetDisplayForWindow(g_win);
    const char *name = SDL_GetDisplayName(d);
    SDL_Rect b{};
    SDL_GetDisplayBounds(d, &b);
    auto mode = [](const SDL_DisplayMode *m) {
        if (!m) return std::string("unknown");
        char s[128];
        snprintf(s, sizeof s, "%dx%d %.2f Hz %s%s", m->w, m->h, m->refresh_rate, SDL_GetPixelFormatName(m->format),
                 m->pixel_density != 1.0f ? (" density " + std::to_string(m->pixel_density)).c_str() : "");
        return std::string(s);
    };
    const SDL_DisplayOrientation o = SDL_GetCurrentDisplayOrientation(d);
    const bool hdr = SDL_GetBooleanProperty(SDL_GetDisplayProperties(d), SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN, false);
    int x = 0, y = 0, w = 0, h = 0, pw = 0, ph = 0;
    SDL_GetWindowPosition(g_win, &x, &y);
    SDL_GetWindowSize(g_win, &w, &h);
    SDL_GetWindowSizeInPixels(g_win, &pw, &ph);
    const bool fs = SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN;
    const SDL_DisplayMode *fsm = SDL_GetWindowFullscreenMode(g_win);
    fprintf(stderr,
            "window: %s at frame %llu: display %u of %d (\"%s\"%s) at %d,%d %dx%d, mode %s (desktop's %s), scale %.2f, "
            "HDR %s%s; the window %s at %d,%d, %dx%d (%dx%d pixels)\n",
            when, (unsigned long long)core().frame_count(), (unsigned)d, n, name ? name : "?",
            d == SDL_GetPrimaryDisplay() ? ", the primary" : "", b.x, b.y, b.w, b.h, mode(SDL_GetCurrentDisplayMode(d)).c_str(),
            mode(SDL_GetDesktopDisplayMode(d)).c_str(), SDL_GetDisplayContentScale(d), hdr ? "on" : "off",
            o == SDL_ORIENTATION_PORTRAIT || o == SDL_ORIENTATION_PORTRAIT_FLIPPED ? ", turned (portrait)"
            : o == SDL_ORIENTATION_LANDSCAPE_FLIPPED                                 ? ", turned upside down"
                                                                                     : "",
            !fs ? "in a window" : fsm ? "full screen in a mode of its own" : "full screen on the desktop's mode", x, y, w, h,
            pw, ph);
}

#ifdef _WIN32
// OpenGL on a window of its own (g_gl_win) without its swap chain: the game's window made again with
// OpenGL, its place, size, title and full screen kept, and the context made current on it (the second
// window, g_win2, shares the context the same way); OpenGL's own window let go. running: in the game
// (display pacing told of the new window)
static void gl_onto_game_window(bool running) {
    SDL_Window *was = g_win;
    int x = 0, y = 0, w = 0, h = 0;
    SDL_GetWindowPosition(was, &x, &y);
    SDL_GetWindowSize(was, &w, &h);
    const bool fs = SDL_GetWindowFlags(was) & SDL_WINDOW_FULLSCREEN;
    const std::string title = SDL_GetWindowTitle(was) ? SDL_GetWindowTitle(was) : g_title;
    // (made hidden and shown once the other is gone: never two on the screen. The attributes of
    // open_gl's are still set: the same pixel format as OpenGL's own window, so the context fits it)
    SDL_Window *win = SDL_CreateWindow(title.c_str(), std::max(1, w), std::max(1, h), SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win || !SDL_GL_MakeCurrent(win, g_gl)) {
        fprintf(stderr, "video: no window with OpenGL for OpenGL's own swap (%s): no pictures\n", SDL_GetError());
        if (win) SDL_DestroyWindow(win);
        SDL_GL_MakeCurrent(g_gl_win, g_gl);
        return;
    }
    if (running) pacing::shutdown();   // (it holds the window)
    if (fs) SDL_SetWindowFullscreen(was, false);
    SDL_DestroyWindow(was);
    g_win = win;
    SDL_GL_SetSwapInterval(0);   // (this window's swap: never waits for the display)
    SDL_SetWindowPosition(g_win, x, y);
    SDL_ShowWindow(g_win);
    if (fs) SDL_SetWindowFullscreen(g_win, true);
    SDL_DestroyWindow(g_gl_win);
    g_gl_win = nullptr;
    picture::set_window_fbo(0);
    if (running) {
        pacing::init(g_win, g_display_sync);
        log_display("made again with OpenGL");
    }
    fprintf(stderr, "video: the game's window made again with OpenGL on it, for OpenGL's own swap\n");
}

// The window's pictures through a DXGI flip-model swap chain (swapchain.h), where the driver lets
// OpenGL draw into it; else OpenGL's own swap, as before
static void start_dxgi() {
    void *hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(g_win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    void *gl_hwnd = g_gl_win ? SDL_GetPointerProperty(SDL_GetWindowProperties(g_gl_win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr) : nullptr;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_win, &w, &h);
    std::string why;
    if (hwnd && dxgi::start(hwnd, w, h, why, gl_hwnd)) {
        fprintf(stderr, "video: presented through a DXGI flip-model swap chain\n");
        if (g_gl_win) fprintf(stderr, "video: OpenGL on a window of its own: the game's window has only the DXGI swap chain\n");
    } else {
        // Windows refuses the swap chain (E_ACCESSDENIED) on a window something else presents to: on an
        // AMD card, Radeon Software's "OpenGL Triple Buffering" takes over a window OpenGL is set up on
        const bool refused = hwnd && dxgi::refused_access(), amd = dxgi::gl_amd();
        if (!amd)
            fprintf(stderr, "video: OpenGL's own swap (no DXGI flip-model swap chain: %s); a PC game in full screen on an NVIDIA "
                            "card then needs NVIDIA's \"Vulkan/OpenGL present method\" set to \"Prefer layered on DXGI Swapchain\" "
                            "for this program\n", hwnd ? why.c_str() : "no window handle");
        else if (refused)   // (what else may help: OpenGL off the game's window, where it wasn't)
            fprintf(stderr, "video: OpenGL's own swap (no DXGI flip-model swap chain: %s); on an AMD card Radeon Software's "
                            "\"OpenGL Triple Buffering\" does this: turn it off for HIRAKU (Radeon Software > Gaming > Graphics > "
                            "Advanced)%s\n", why.c_str(),
                    g_gl_own == GlOwn::off     ? ", or leave HK_GL_OWN_WINDOW unset (it is 0), so OpenGL goes on a window of its own"
                    : g_gl_own == GlOwn::split ? ", or play in one window (with a window for each monitor OpenGL stays on the game's windows)"
                    : g_gl_own == GlOwn::plain ? ", or try HK_GL_OWN_WINDOW=1, which keeps OpenGL off the game's window"
                                               : "");
        else fprintf(stderr, "video: OpenGL's own swap (no DXGI flip-model swap chain: %s)\n", hwnd ? why.c_str() : "no window handle");
        g_gl_swap_refused_amd = refused && amd;
        if (g_gl_win) gl_onto_game_window(false);
    }
    picture::set_window_fbo(dxgi::fbo());
}
#endif

// The window's picture to the screen: through the DXGI swap chain on Windows, else OpenGL's swap.
// sync: display pacing's (each picture in turn); extra: one of a frame's other refreshes' pictures
// (dxgi::present may leave it out)
static void swap_time(uint64_t ticks);   // below: the swaps' own time in the frame's account
// The swaps' own time, of the window's work (but for the waits in them: the DXGI present the display
// held, pacing::Wait::present): on Linux a swap that blocks counts as the window's work, and the
// slow-frame line says how much of it was the swap's, so the drawing and the display can be told apart
struct SwapTime {
    uint64_t t0 = prof::ticks(), w0 = prof::g_wait_ticks;
    ~SwapTime() { swap_time((prof::ticks() - t0) - (prof::g_wait_ticks - w0)); }
};

static void swap_window(bool sync, bool extra = false) {
    SwapTime timed;
    // HK_WINDOW_SWAP_MS=N: each swap takes N ms more, as a display that takes its pictures slowly
    // does (a cabinet's present was 2-8 ms): for trying the pacing around it on a PC that swaps at once
    static const double slow_ms = getenv("HK_WINDOW_SWAP_MS") ? atof(getenv("HK_WINDOW_SWAP_MS")) : 0;
    if (slow_ms > 0) SDL_DelayPrecise((Uint64)(slow_ms * 1e6));
#ifdef _WIN32
    if (dxgi::on()) {
        dxgi::present(sync, extra);
        return;
    }
#endif
    (void)sync, (void)extra;
    SDL_GL_SwapWindow(g_win);
}

// The device's stream (g_audio) against the direct path's thread (audio_direct): closed and opened
// again only with this held
std::mutex g_audio_mu;
// The sound's way out, opened: at level 0 the one asked for (a card of its own, a device by name),
// else and failing that the system's default. target_ms: the queue's target, or -1 to keep it (the
// way out opened again in a run: what the tuner learnt stays)
static void open_audio(int level, int target_ms) {
    std::lock_guard<std::mutex> lock(g_audio_mu);
    SDL_AudioSpec spec{SDL_AUDIO_F32, 2, g_rate};
    g_audio_output.clear();
    g_device_frames = 0;
#ifdef _WIN32
    if (level == 0 && !g_audio_asio.empty()) {   // the card through its own ASIO driver: no Windows audio in between
        std::string what, why = asio::open(g_audio_asio, spec, g_audio_buffer, g_audio, what);
        if (why.empty()) {
            g_audio_output = "ASIO: " + what;
            g_device_frames = asio::period_frames();
        } else {
            fprintf(stderr, "audio: ASIO driver \"%s\": %s; Windows' audio instead\n", g_audio_asio.c_str(), why.c_str());
        }
    }
    if (level == 0 && !g_audio && g_audio_exclusive) {   // the device alone, in WASAPI exclusive mode: no system mixer in between
        std::string what, why = wasapi::open(g_audio_device, spec, g_audio_buffer > 0 ? g_audio_buffer : 128, g_audio, what);
        if (why.empty()) {
            g_audio_output = (g_audio_device.empty() ? std::string("the default output") : g_audio_device) +
                             " (alone, WASAPI exclusive: " + what + ")";
            g_device_frames = wasapi::period_frames();
        } else {
            fprintf(stderr, "audio: exclusive mode on %s: %s; shared mode instead\n",
                    g_audio_device.empty() ? "the default output" : g_audio_device.c_str(), why.c_str());
        }
    }
    if (level == 0 && !g_audio && !g_audio_device.empty()) {   // that device, shared: SDL's WASAPI output, by its name
        int n = 0;
        SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&n);
        for (int k = 0; ids && k < n && !g_audio; k++)
            if (const char *name = SDL_GetAudioDeviceName(ids[k]); name && g_audio_device == name) {
                g_audio = SDL_OpenAudioDeviceStream(ids[k], &spec, nullptr, nullptr);
                if (g_audio) g_audio_output = g_audio_device + std::string(" (shared, ") + SDL_GetCurrentAudioDriver() + ")";
            }
        SDL_free(ids);
        if (!g_audio) fprintf(stderr, "audio: no output device named \"%s\"; the system's default output instead\n", g_audio_device.c_str());
    }
#else
    if (level == 0 && !g_audio_device.empty()) {   // the card itself, through ALSA: no sound server in between
        std::string what, why = alsa::open(g_audio_device, spec, g_audio_buffer > 0 ? g_audio_buffer : 128, g_audio, what);
        if (why.empty()) {
            g_audio_output = g_audio_device + " (the card alone, through ALSA: " + what + ")";
            g_device_frames = alsa::period();
        } else {   // busy (the sound server has it open while anything plays), or no such device
            fprintf(stderr, "audio: %s: %s; the system's default output instead%s\n", g_audio_device.c_str(), why.c_str(),
                    target_ms < 0 ? "" : " (the sound server lets go of a card a few seconds after the last sound on it stops)");
        }
    }
#endif
    if (!g_audio) g_audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (g_audio_output.empty() && g_audio) g_audio_output = std::string("the system's default (") + SDL_GetCurrentAudioDriver() + ")";
    if (g_audio) {
        SDL_AudioSpec dev{};
        if (SDL_GetAudioStreamDevice(g_audio)) SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(g_audio), &dev, &g_device_frames);
        if (target_ms >= 0) {
            g_target_frames = g_target_min = g_rate * target_ms / 1000;
            g_tuner.lo = g_tuner.hi = g_target_frames;
        }
        // start with the target lead of silence: the first frames' window setup
        // would otherwise find an empty queue (and grow the target for nothing)
        std::vector<float> silence((size_t)g_target_frames * 2, 0.0f);
        SDL_PutAudioStreamData(g_audio, silence.data(), (int)(silence.size() * sizeof(float)));
        // the device's own view: a pull the queue can't fill breaks the sound. The queue level
        // when a chunk arrives misses most of these: with a core whose sound comes once per frame
        // the queue runs dry between chunks and is full again when the next one is counted
        SDL_SetAudioStreamGetCallback(g_audio, [](void *, SDL_AudioStream *s, int, int total) {
            g_device_pulls.fetch_add(1, std::memory_order_relaxed);
            g_pulled.signal();
            const uint64_t t = prof::now_ns();
            if (const int avail = SDL_GetAudioStreamAvailable(s); avail < total && !g_fast && t >= g_settle_until) {
                g_short_avail.store(avail, std::memory_order_relaxed), g_short_want.store(total, std::memory_order_relaxed);
                g_device_short.fetch_add(1, std::memory_order_relaxed);
                if (t >= g_tune_from) g_device_short_late.fetch_add(1, std::memory_order_relaxed);
            }
        }, nullptr);
        SDL_ResumeAudioStreamDevice(g_audio);
        {   // what the stream gives the device, for the log's milliseconds of a short pull
            SDL_AudioSpec out{};
            if (!SDL_GetAudioStreamFormat(g_audio, nullptr, &out) || out.freq <= 0 || out.channels <= 0) out = spec;
            g_out_bytes_per_ms = (double)SDL_AUDIO_FRAMESIZE(out) * out.freq / 1000.0;
        }
        g_settle_until = prof::now_ns() + 250'000'000;
        // the queue's target tunes itself once the game has started; a way out opened in a run is
        // left two seconds (the changeover's own late chunks aren't the device's)
        g_tune_from = target_ms >= 0 ? prof::now_ns() + 10'000'000'000ull : std::max<uint64_t>(g_tune_from.load(), prof::now_ns() + 2'000'000'000ull);
    }
    g_ratio = 1.0;   // (a new stream plays at the game's own speed until it is steered)
    g_sound_watch.opened(g_audio_opened_ns = prof::now_ns(), g_device_pulls.load(std::memory_order_relaxed));
}

static void close_audio() {
    std::lock_guard<std::mutex> lock(g_audio_mu);
    alsa::close();
#ifdef _WIN32
    wasapi::close();
    asio::close();
#endif
    if (g_audio) SDL_DestroyAudioStream(g_audio);
    g_audio = nullptr;
}

// Each time the controls are read: a way out that has stopped taking the sound (host/soundwatch.h
// says how that is known) is closed and the sound opened again, the same way first: a card or a
// driver that was restarted plays on, and one that is gone leaves the system's default output.
// Where the sound paces the game this is also what lets the game go on: its waits are for a queue
// that device would never have emptied.
static void watch_audio() {
    if (!g_audio) return;
    bool gone = alsa::lost(), restart = false;
#ifdef _WIN32
    gone = gone || wasapi::lost();
    restart = asio::restart_wanted();
#endif
    SoundWatch::Do todo = g_sound_watch.look(prof::now_ns(), g_device_pulls.load(std::memory_order_relaxed), gone, restart);
    const char *why = g_sound_watch.why();
    // HK_AUDIO_AGAIN=SECONDS, to try this on a PC's own devices: that long after the game opened
    // the sound, it is closed and opened again as if its driver had asked (once)
    static double again_after = getenv("HK_AUDIO_AGAIN") ? atof(getenv("HK_AUDIO_AGAIN")) : 0;
    if (todo == SoundWatch::Do::nothing && again_after > 0 && (double)(prof::now_ns() - g_audio_opened_ns) >= again_after * 1e9)
        again_after = 0, todo = SoundWatch::Do::again, why = "HK_AUDIO_AGAIN";
    if (todo == SoundWatch::Do::nothing) return;
    const std::string was = g_audio_output;
    fprintf(stderr, "audio: %s stopped taking the sound (%s): the sound is opened again\n", was.c_str(), why);
    if (todo == SoundWatch::Do::lesser) g_audio_level++;
    close_audio();
    if (g_audio_level < 2) open_audio(g_audio_level, -1);
    if (!g_audio) g_audio_level = 2;
    g_audio_again++;
    g_last_push_end = 0;   // (the time this took isn't a late chunk)
    fprintf(stderr, "audio: %s%s\n", g_audio ? "the sound now plays on " : "no sound device now: the game goes on without sound, by the clock",
            g_audio ? g_audio_output.c_str() : "");
    // (the boxes' texts in English, translated where shown: host/notice.h)
    if (!g_audio) notice::hint({HK_N("boxes", "The sound device stopped."), HK_N("boxes", "No other: the game goes on without sound.")}, 12, ui::Icon::sound);
    else if (g_audio_output == was) notice::hint({HK_N("boxes", "The sound device stopped, and was started again.")}, 6, ui::Icon::sound);
    else
        notice::hint({HK_N("boxes", "The sound device stopped."),
                      // TR: %1 the sound device's name
                      lang::later(HK_N("boxes", "The sound now plays on another: %1"), {g_audio_output})},
                     12, ui::Icon::sound);
}

static bool open_window(const char *title, int scale, const std::string &bindings, int target_ms, bool fullscreen, int rate) {
    g_rate = rate;
    // the device's buffer: the sound server's quantum (PipeWire: node.latency)
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(g_audio_buffer > 0 ? g_audio_buffer : 128).c_str());
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) return false;
    input_init(bindings);
    open_audio(0, target_ms);
    g_title = title;
    g_split = g_split_wanted && core().screens() == 2;
    if (g_split_wanted && !g_split) fprintf(stderr, "window: this machine has one monitor: one window\n");
    macro::on_change([](const std::string &name) {
        g_macro = name;
        g_title_dirty = true;
    });
    if (open_gl(title, scale)) {
        picture::prepare(g_mode);
        if (g_split && !open_second(title, scale, fullscreen)) {
            fprintf(stderr, "window: no second window (%s): one window\n", SDL_GetError());
            g_split = false;
        }
        g_glFlush = (void (*)())SDL_GL_GetProcAddress("glFlush");
#ifdef _WIN32
        // the swap chain made on the window before it goes full screen (its buffers then follow the
        // window's size, show_frame's dxgi::resize): before any full-screen handling of the graphics
        // driver's own has had the window (an AMD card's refused it, 0x80070005, made after it went
        // full screen on one TV: whether that order was why isn't known)
        start_dxgi();
#endif
        if (fullscreen) SDL_SetWindowFullscreen(g_win, true);
        log_display("opened");
        pacing::init(g_win, g_display_sync);
        return true;
    }
    if (!SDL_CreateWindowAndRenderer(title, window_width(scale), 480 * scale, SDL_WINDOW_RESIZABLE, &g_win, &g_ren)) return false;
    SDL_SetRenderVSync(g_ren, 0);   // presenting must never block on the display: we choose when (pacing.h)
    SDL_SetRenderLogicalPresentation(g_ren, 640, 480, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    if (g_split && !open_second(title, scale, fullscreen)) {
        fprintf(stderr, "window: no second window (%s): one window\n", SDL_GetError());
        g_split = false;
    }
    if (fullscreen) SDL_SetWindowFullscreen(g_win, true);
    log_display("opened");
    pacing::init(g_win, g_display_sync);
    return true;
}

bool window_open(const char *title, int scale, const std::string &bindings, int target_ms, bool fullscreen, int rate) {
    const bool ok = open_window(title, scale, bindings, target_ms, fullscreen, rate);
    g_fast = g_tab || warp::on();   // the fast start-up's from the first sound on
    if (ok) show_pointer();         // (one left over the window goes too, without having moved)
#ifdef __linux__
    if (ok && g_prio_rtkit) raise_threads_rtkit(getpriority(PRIO_PROCESS, (id_t)gettid()));   // the threads it has by now
#endif
    return ok;
}

// Present pacing: real time between presents, against the machine's own frame period. With the
// display not waiting (vsync off), this is what a variable-refresh display shows; a fixed one
// shows each frame for a whole number of its refreshes (docs/PLAY.md, "Frame pacing").
struct PresentStats {
    uint64_t n = 0, last_ns = 0;
    double last_vsec = 0, sum = 0, sum2 = 0, worst = 0;   // deviation from the period, ms
    uint64_t hist[6] = {};   // |deviation| <0.5, <1, <2, <4, <8, >=8 ms
    void add(double vsec) {
        uint64_t t = prof::now_ns();
        if (last_ns && !g_fast && t >= g_settle_until) {
            double d = (t - last_ns) / 1e6 - (vsec - last_vsec) * 1e3, a = std::fabs(d);
            n++, sum += d, sum2 += d * d, worst = std::max(worst, a);
            hist[a < 0.5 ? 0 : a < 1 ? 1 : a < 2 ? 2 : a < 4 ? 3 : a < 8 ? 4 : 5]++;
        }
        last_ns = t, last_vsec = vsec;
    }
} g_present;

// From the window letting a frame run (the controls just read: the games read theirs at the
// frame's start) to that frame's picture handed to the display, in 0.1 ms steps up to 50 ms.
// The display adds its own on top (pacing.h: commit to screen).
struct StartToPicture {
    uint64_t hist[501] = {}, n = 0;
    double sum = 0;
    // at_ns: the picture goes to the display then (queued for that time), not now
    void add(uint64_t start_ns, int64_t at_ns = 0) {
        const uint64_t t = std::max(prof::now_ns(), (uint64_t)std::max<int64_t>(at_ns, 0));
        if (!start_ns || g_fast || t < g_settle_until) return;
        const double ms = (t - start_ns) / 1e6;
        hist[std::min(500, (int)(ms * 10))]++, n++, sum += ms;
    }
    double percentile(double q) const {
        uint64_t need = (uint64_t)(q * (double)n), acc = 0;
        for (int k = 0; k <= 500; k++)
            if ((acc += hist[k]) > need) return (k + 1) / 10.0;
        return 50.0;
    }
} g_start_to_picture;

// From the window letting a frame run (the controls read) to that moment's sound entering the
// sound device: the sound queued ahead of it, and how far the sound handed on lags the machine
// (MAME's System 573 and Twinkle hand theirs on 50 times a second, up to 20 ms behind, unless
// --fine-sound). The device's buffer comes on top. In 0.1 ms steps up to 100 ms.
uint64_t g_machine_frames = 0;   // the machine's sound frames handed on (queued, or dropped by fast-forward)
struct StartToSound {
    uint64_t hist[1001] = {}, n = 0;
    double sum = 0, behind_sum = 0, behind_max = 0;
    void add(double ms, double behind) {
        hist[std::clamp((int)(ms * 10), 0, 1000)]++, n++, sum += ms;
        behind_sum += behind, behind_max = std::max(behind_max, behind);
    }
    double percentile(double q) const {
        uint64_t need = (uint64_t)(q * (double)n), acc = 0;
        for (int k = 0; k <= 1000; k++)
            if ((acc += hist[k]) > need) return (k + 1) / 10.0;
        return 100.0;
    }
} g_start_to_sound;

// Display pacing: steer the sound's playback rate to the game's speed, keeping the queue at its
// target where it is lowest (as the burst starts). The device's clock is not the system's (a card's
// crystal: 0.1-0.3 % off): a part learnt over seconds (QueueSteer::learnt) takes that up, or the queue settles
// short of its target by as much as it does (a card 0.25 % off: at half of it), and the lead tuner,
// reading the shortfall as late frames, raised the target, and with it the shortfall, to 30 ms.
std::atomic<bool> g_direct{false};   // audio_direct_begin to audio_direct_end: the direct path's thread steers
void steer_audio() {
    if (!g_audio || g_direct.load(std::memory_order_relaxed)) {   // (the direct path steers its own queue: audio_direct)
        g_low_frames = -1;
        return;
    }
    const double now_ms = queued_bytes() / 8 * 1000.0 / (g_rate * g_ratio);
    double q_ms = now_ms;
    // The queue is lowest as a frame's first sound comes, some way into the burst: after the whole
    // frame's work for a core that hands its sound on once a frame (DJ Main), after the frame's
    // in-between pictures are made for one that makes them first (Twinkle: 3-4 ms on the IIDX
    // cabinet). Steered at the burst's start, a 5 ms queue was down to 1 ms by then, under what the
    // card takes at a time (4 ms), and dry at the first frame a little late. What was left at the
    // lowest as the last frame's sound came is what is steered
    const bool sound = g_low_frames >= 0;
    if (sound) q_ms = g_low_frames * 1000.0 / (g_rate * g_ratio);
    g_low_frames = -1;
    const double target_ms = g_target_frames * 1000.0 / g_rate;
    // Silence at once only where it can't be avoided (host/audiofill.h says when and why). Not a stall in
    // a song, where the old rule stays (QueueSteer::In::fresh): the sound just opened (g_settle_until:
    // the game's start, the device opened again), the frame before not steered (fast-forward, which
    // empties the queue, or display sync off for it), or the pacing started afresh (a pause of the
    // game's, the display or smooth motion changed). A frame with no sound of its own (sound handed on
    // in pieces longer than a frame) is steered on the queue as it is now, by the same rule.
    // (Not for sound that comes by its own clock, the 64-bit loader's: there the queue is low as a
    // frame's first sound comes by as much as the window waited before it (for the commit time, the
    // next burst: no sound is taken meanwhile), and that sound is waiting, not missing. Topped up,
    // each longer wait put 5 ms and more of silence into the music, and the steering below then
    // played the surplus away within a second or so, until the next: the 64-bit IIDX on a 240 Hz
    // display, 2026-11-26, a gap of 4.8-6.0 ms every 1.1-1.5 s in what reached the sound card, the
    // queue never short at the device. HK_AUDIO_OWN_CLOCK=0: topped up all the same)
    const uint64_t t = prof::now_ns();
    const uint64_t shorts = g_device_short.load(std::memory_order_relaxed), fresh_starts = pacing::fresh_starts();
    hk::host::QueueSteer::In in;
    in.low_ms = q_ms, in.target_ms = target_ms, in.device_ms = g_device_frames * 1000.0 / g_rate;
    in.shorts = shorts - g_steer_shorts;
    in.fresh = t < g_settle_until || g_steer_frame + 1 != g_next_frames || fresh_starts != g_steer_fresh;
    in.own_clock = g_audio_own_clock;
    g_steer_shorts = shorts, g_steer_fresh = fresh_starts, g_steer_frame = g_next_frames;
    const hk::host::QueueSteer::Out o = g_queue_steer.step(in);
    if (o.silence_ms > 0) {
        std::vector<float> silence((size_t)(o.silence_ms * g_rate * g_ratio / 1000) * 2, 0.0f);
        SDL_PutAudioStreamData(g_audio, silence.data(), (int)(silence.size() * sizeof(float)));
        if (t >= g_settle_until) {
            g_fills++, g_fill_ms += o.silence_ms;
            if (++g_fill_lines <= FILL_LINES)
                fprintf(stderr, "audio: frame %llu: the queue topped up with %.1f ms of silence (its least as the frame's sound came "
                                "%.2f ms, %.2f ms at the decision, target %.1f ms, floor %.1f ms; the device short %llu times "
                                "since the frame before): %s\n",
                        (unsigned long long)core().frame_count(), o.silence_ms, q_ms, now_ms, target_ms,
                        hk::host::QueueSteer::floor_ms(in.device_ms, target_ms), (unsigned long long)in.shorts,
                        hk::host::QueueSteer::why_text(o.why));
            else if (g_fill_lines == FILL_LINES + 1)
                fprintf(stderr, "audio: the queue's top-ups from here on are not listed; the exit report counts them all\n");
        }
    }
    if (o.reset) {   // far too long (the steering takes minutes): back to the target at once
        SDL_ClearAudioStream(g_audio);
        std::vector<float> silence((size_t)(target_ms * g_rate * g_ratio / 1000) * 2, 0.0f);
        SDL_PutAudioStreamData(g_audio, silence.data(), (int)(silence.size() * sizeof(float)));
    }
    double r = pacing::speed() * o.ratio;
    if (g_log_stalls) {
        static uint64_t last = 0;
        if (t - last > 1'000'000'000ull)
            last = t, fprintf(stderr, "steer: queue %.2f ms, target %.2f, ratio %.5f (learnt %+.4f %%)\n", o.q_ms, target_ms, r,
                              g_queue_steer.learnt * 100);
    }
    if (std::fabs(r - g_ratio) > 1e-6) SDL_SetAudioStreamFrequencyRatio(g_audio, (float)r), g_ratio = r;
}

// The shape a frame is shown at: the core's monitor, or the frame's own with square pixels
static double display_aspect(int w, int h) {
    const double a = core().display_aspect();
    return a > 0 ? a : (double)w / h;
}

bool g_sync = false;   // display pacing for the frame last presented

// A box's size in the window: whole times its size, as large as a 360-line screen's, or, drawn
// at `scale` times that already (host/uibox.h), as many 360ths of the window's height (smaller
// rather than wider than the window)
static void box_size(int w, int h, double scale, int win_w, int win_h, int &dw, int &dh, int &k) {
    k = std::max(1, win_h / 360);
    if (scale <= 1) {
        while (k > 1 && w * k > win_w - 16) k--;
        dw = w * k, dh = h * k;
        return;
    }
    double f = (double)std::max(360, win_h) / 360 / scale;
    if (w * f > win_w - 16) f = (double)(win_w - 16) / w;
    dw = std::max(1, (int)std::lround(w * f)), dh = std::max(1, (int)std::lround(h * f));
}

// host/notice.h's banner: as large as a 360-line screen's (box_size), centred near the window's
// bottom
static void place_banner(const notice::Banner &b, int win_w, int win_h, int &x, int &y, int &dw, int &dh) {
    int k;
    box_size(b.w, b.h, b.scale, win_w, win_h, dw, dh, k);
    x = (win_w - dw) / 2;
    y = win_h - dh - 8 * k;
}

// host/lampview.h's panel: top left, whole times its size, up to 60 % of the window's width
static void place_lights(const lampview::Panel &p, int win_w, int win_h, int &x, int &y, int &dw, int &dh) {
    int k = std::max(1, std::min(win_h / 540, win_w * 6 / 10 / std::max(1, p.w)));
    dw = p.w * k;
    dh = p.h * k;
    x = y = 8 * k;
}

// A box as large as the banner's (box_size), in the middle of the window
static void place_middle(int w, int h, double scale, int win_w, int win_h, int &x, int &y, int &dw, int &dh) {
    int k;
    box_size(w, h, scale, win_w, win_h, dw, dh, k);
    x = (win_w - dw) / 2;
    y = (win_h - dh) / 2;
}
// host/warp.h's box
static void place_warp(const warp::Panel &p, int win_w, int win_h, int &x, int &y, int &dw, int &dh) {
    place_middle(p.w, p.h, p.scale, win_w, win_h, x, y, dw, dh);
}

// The window's work by part (prof::ticks, run-long), for the slow-frame lines and the exit report:
// what the CPU spent issuing it (OpenGL's own work may come later, in a flush or the swap: those are
// timed where they are; no glFinish is added to time anything)
struct WinParts {
    uint64_t picture = 0;                       // picture::draw: the picture mode's drawing
    uint64_t mods = 0, pieces = 0, sent = 0;    // the mods' window layer: its pieces drawn, of them their pixels sent
    uint64_t own = 0;                           // HIRAKU's own boxes over the picture
    uint64_t flush = 0;                         // glFlush before the wait for the commit time
    uint64_t pictures = 0;                      // pictures drawn (the frame's, in-between ones, the beam's)
};
static WinParts g_wp;
struct PartTime {   // a part's time, into one of g_wp's
    uint64_t &into, t0 = prof::ticks();
    explicit PartTime(uint64_t &v) : into(v) {}
    ~PartTime() { into += prof::ticks() - t0; }
};

// The overlays over a picture in the GL window: the banner (host/notice.h) and the lights
static void draw_overlays(int ww, int wh) {
    // mods' scripts' window layer (host/modscript.h), under HIRAKU's own boxes: each piece's texture
    // kept while its pixels are the same (picture::overlay_piece)
    {
        PartTime t(g_wp.mods);
        for (const modscript::Piece &p : modscript::window_pieces()) {
            g_wp.pieces++;
            g_wp.sent += picture::overlay_piece(p.key, p.px, p.w, p.h, p.x, p.y, p.dw, p.dh, ww, wh);
        }
    }
    PartTime own(g_wp.own);
    if (warp::Panel p; warp::panel(p)) {   // the fast start-up's box (host/warp.h): in the middle
        int px, py, pw, ph;
        place_warp(p, ww, wh, px, py, pw, ph);
        picture::overlay(p.pixels->data(), p.w, p.h, px, py, pw, ph, p.alpha, ww, wh);
    }
    if (notice::Banner b; notice::banner(b)) {
        int bx, by, bw, bh;
        place_banner(b, ww, wh, bx, by, bw, bh);
        picture::overlay(b.pixels->data(), b.w, b.h, bx, by, bw, bh, b.alpha, ww, wh);
    }
    if (menuview::Panel p; menuview::panel(p)) {   // the way out to the game menu, held (host/menukey.h): in the middle
        int px, py, pw, ph;
        place_middle(p.w, p.h, p.scale, ww, wh, px, py, pw, ph);
        picture::overlay(p.pixels->data(), p.w, p.h, px, py, pw, ph, 1.0f, ww, wh);
    }
    if (lampview::Panel p; lampview::panel(p)) {
        int px, py, pw, ph;
        place_lights(p, ww, wh, px, py, pw, ph);
        picture::overlay(p.pixels->data(), p.w, p.h, px, py, pw, ph, 1.0f, ww, wh);
    }
    // host/shaderview.h's panel: at the top right (or left), whole times its size, as the lights'
    if (shaderview::Panel p; shaderview::panel(p, g_mode)) {
        const int k = std::max(1, std::min(wh / 540, ww * 4 / 10 / std::max(1, p.w)));
        const int pw = p.w * k, ph = p.h * k;
        const int px = shaderview::on_left() ? 8 * k : std::max(0, ww - pw - 8 * k);
        picture::overlay(p.pixels->data(), p.w, p.h, px, 8 * k, pw, ph, 1.0f, ww, wh);
    }
    if (statsview::Panel p; statsview::panel(p)) {   // the performance overlay (F7), where it was left
        int px, py, pw, ph;
        statsview::place(p, ww, wh, px, py, pw, ph);
        picture::overlay(p.pixels->data(), p.w, p.h, px, py, pw, ph, 1.0f, ww, wh);
    }
    if (record::Mark m; record::mark(m)) {   // recording (F6, host/record.h): top right, whole times a 360-line screen's
        const int k = std::max(1, wh / 360);
        picture::overlay(m.pixels->data(), m.w, m.h, std::max(0, ww - (m.w + 6) * k), 6 * k, m.w * k, m.h * k, 1.0f, ww, wh);
    }
}

// The second monitor's half in player 2's window (window_set_split), after the first window's
// picture: nothing waits here, the first window's pacing stands for both
static void present_second(const uint32_t *rgb, int w, int h, double aspect, uint64_t frame) {
    if (g_gl) {
        SDL_GL_MakeCurrent(g_win2, g_gl);
        int ww = 0, wh = 0;
        SDL_GetWindowSizeInPixels(g_win2, &ww, &wh);
        int vw = ww, vh = (int)std::lround(ww / aspect);
        if (vh > wh) vh = wh, vw = (int)std::lround(wh * aspect);
        picture::set_window_fbo(0);   // (this window's own: the DXGI swap chain is the first's)
        picture::draw(rgb, w, h, (ww - vw) / 2, (wh - vh) / 2, std::max(1, vw), std::max(1, vh), ww, wh, g_mode, 1, frame);
        g_pview[1] = {(ww - vw) / 2, (wh - vh) / 2, vw, vh, w, w, h};
        {
            SwapTime timed;
            SDL_GL_SwapWindow(g_win2);
        }
        SDL_GL_MakeCurrent(gl_window(), g_gl);
#ifdef _WIN32
        picture::set_window_fbo(dxgi::fbo());
#endif
        return;
    }
    static int tw = 0, th = 0;
    if (!g_tex2 || w != tw || h != th) {
        if (g_tex2) SDL_DestroyTexture(g_tex2);
        g_tex2 = SDL_CreateTexture(g_ren2, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        SDL_SetTextureScaleMode(g_tex2, SDL_SCALEMODE_NEAREST);
        SDL_SetRenderLogicalPresentation(g_ren2, std::max(1, (int)std::lround(h * aspect)), h, SDL_LOGICAL_PRESENTATION_LETTERBOX);
        tw = w, th = h;
    }
    const SDL_FRect dst{(float)((std::lround(h * aspect) - w) / 2), 0, (float)w, (float)h};
    SDL_UpdateTexture(g_tex2, nullptr, rgb, w * 4);
    SDL_RenderClear(g_ren2);
    SDL_RenderTexture(g_ren2, g_tex2, nullptr, &dst);
    SwapTime timed;
    SDL_RenderPresent(g_ren2);
}

#ifdef _WIN32
// How fast Windows lets the CPU run, for the exit report: each processor's speed as the power
// manager has it (its performance state, of the nominal speed: a plan that holds the CPU back, or
// lets it fall asleep between a frame's short bursts of work, shows here; a turbo above nominal
// doesn't), read about once a second while the game runs, and the plan's name.
struct ProcessorPower {   // PROCESSOR_POWER_INFORMATION (no SDK header declares it)
    ULONG number, max_mhz, current_mhz, mhz_limit, max_idle_state, current_idle_state;
};
struct CpuSpeed {
    uint64_t n = 0, sum = 0, next_ns = 0;
    ULONG lowest = ~0ul, nominal = 0, limit = 0;
    ULONG last = 0;   // the latest reading
} g_cpu_speed;
void cpu_speed_sample() {
    const uint64_t t = prof::now_ns();
    if (t < g_cpu_speed.next_ns) return;
    g_cpu_speed.next_ns = t + 1'000'000'000ull;
    static ProcessorPower p[256];
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const ULONG n = std::min<ULONG>(si.dwNumberOfProcessors, 256);
    if (!n || CallNtPowerInformation(ProcessorInformation, nullptr, 0, p, n * (ULONG)sizeof p[0]) != 0) return;
    ULONG fastest = 0;   // the game's own threads are on the busiest, so the fastest, processors
    for (ULONG i = 0; i < n; i++) {
        fastest = std::max(fastest, p[i].current_mhz);
        g_cpu_speed.nominal = std::max(g_cpu_speed.nominal, p[i].max_mhz);
        g_cpu_speed.limit = std::max(g_cpu_speed.limit, p[i].mhz_limit);
    }
    if (!fastest) return;
    g_cpu_speed.last = fastest;
    g_cpu_speed.n++;
    g_cpu_speed.sum += fastest;
    g_cpu_speed.lowest = std::min(g_cpu_speed.lowest, fastest);
}
std::string cpu_speed_describe() {
    if (!g_cpu_speed.n) return {};
    char b[800];
    int n = snprintf(b, sizeof b, "system: the CPU at %lu MHz on average over the run (its fastest processor each second; lowest %lu), "
                     "of its nominal %lu MHz", (unsigned long)(g_cpu_speed.sum / g_cpu_speed.n), (unsigned long)g_cpu_speed.lowest,
                     (unsigned long)g_cpu_speed.nominal);
    if (g_cpu_speed.limit && g_cpu_speed.limit < g_cpu_speed.nominal)
        n = put(b, sizeof b, n, " (the power plan holds it to %lu MHz)", (unsigned long)g_cpu_speed.limit);
    const bool slowed = g_cpu_speed.lowest * 10 < g_cpu_speed.nominal * 9;
    GUID *scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) == ERROR_SUCCESS && scheme) {
        wchar_t name[128] = {};
        DWORD size = sizeof name - sizeof name[0];
        char utf8[256] = {};
        if (PowerReadFriendlyName(nullptr, scheme, nullptr, nullptr, (UCHAR *)name, &size) == ERROR_SUCCESS &&
            WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, sizeof utf8 - 1, nullptr, nullptr) > 0)
            n = put(b, sizeof b, n, "; Windows' power plan: %s", utf8);
        LocalFree(scheme);
    }
    // A game's frame is a short burst of work, then a wait: a plan that lets the processors slow down
    // while they wait starts each burst slow. The same work then takes longer, and frames come late.
    if (slowed)
        (void)put(b, sizeof b, n, "\nsystem: Windows let the CPU slow down between the frames' bursts of work, which then take "
                 "longer: its High performance power plan (or a minimum processor state of 100 %% in this one) keeps it at speed. "
                 "HIRAKU's Settings > Audio can change to that plan while a game runs");
    return b;
}
#endif

// Each frame's account for the performance overlay (host/statsview.h): from one frame's start to
// the next, the time less the waits is the work; of it, what window_present took is the window's
// and the rest the machine's.
static struct StatsFrame {
    uint64_t last = 0, last_wait = 0;     // the frame's start (prof::ticks), and the waits counted by then
    uint64_t draw_ticks = 0;              // window_present's work since
    uint64_t part[prof::NCAT] = {};       // prof::g_total at the frame's start, less the waits in each part
    uint64_t late = 0, breaks = 0;        // the late frames and the sound's breaks counted by then
    double period = 0;                    // the frame's period, s (0: not at the game's pace)
    // for the slow-frame lines and the breaks' classes (host/breaks.h)
    uint64_t swap_ticks = 0;              // the swaps' own time since (SwapTime)
    uint64_t wait_by[pacing::NWAIT] = {}; // pacing::waited_by() at the frame's start
    int low_frames = -1;                  // the sound queued at its lowest as a chunk came (frames; -1: none)
    uint64_t burst_n = 0;                 // pacing::last_burst().n as the frame started
    float own_late_ms = -1;               // the frame's own burst, after its time (-1: not on the grid)
    breaks::Path own_path;                // ... and the picture path before it (the frame before's)
    WinParts wp;                          // g_wp at the frame's start
    modscript::Stats ms;                  // the scripts' at the frame's start
    uint64_t handover = 0;                // Windows: dxgi::handover_ticks() at the frame's start
} g_sf;
// the run's handing over to DXGI (prof::ticks; 0 elsewhere)
static uint64_t handover_ticks() {
#ifdef _WIN32
    return dxgi::handover_ticks();
#else
    return 0;
#endif
}
breaks::Summary g_break_kinds;            // every break of the run, by class (the exit report)

static void stats_frame() {
    const uint64_t t = prof::ticks(), w = prof::g_wait_ticks;
    const double tick_ms = prof::ns_per_tick() / 1e6;
    // display sync: the burst that starts now (pacing::wait_next just ran), and the picture path before it
    const pacing::Burst &burst = pacing::last_burst();
    const bool on_grid = burst.n != g_sf.burst_n;
    g_sf.burst_n = burst.n;
    const float next_late = on_grid ? (float)std::max<int64_t>(0, burst.late_ns) / 1e6f : -1.0f;
    breaks::Path path;
    if (on_grid && burst.handed) {
        path.known = true;
        path.commit_late_ms = (float)burst.commit_late_ns / 1e6f;
        path.room_ms = (float)burst.room_ns / 1e6f, path.took_ms = (float)burst.took_ns / 1e6f;
        path.swap_ms = (float)((double)g_sf.swap_ticks * tick_ms);   // (a frame's swaps all come after its picture is handed over)
        for (int k = 0; k < pacing::NWAIT; k++) path.wait_ms[k] = (float)((double)burst.waits[k] * tick_ms);
    }
    // a part's work so far: its scopes' time, the one open on this thread up to now (the frame hook
    // is called inside one: a device's timer), less the waits inside them
    auto part = [t](int c) {
        const uint64_t all = prof::g_total[c] + (prof::g_open == c ? t - prof::g_open_since : 0);
        return all - std::min(all, pacing::waited_in()[c]);
    };
    const uint64_t late = pacing::late_frames(), breaks = g_device_short_late.load(std::memory_order_relaxed);
    if (g_fast || !g_frame_start_ns || prof::now_ns() < g_settle_until) {   // fast-forward, leaving, the window just open
        statsview::gap();
        g_sf.last = 0;
    } else {
        if (g_sf.last && g_sf.period > 0) {
            const double ms = prof::ns_per_tick() / 1e6;
            statsview::Frame f;
            f.number = core().frame_count();
            const double total = (double)(t - g_sf.last) * ms, wait = (double)(w - g_sf.last_wait) * ms;
            f.draw_ms = (float)((double)g_sf.draw_ticks * ms);
            f.game_ms = (float)std::max(0.0, total - wait - f.draw_ms);
            f.period_ms = (float)(g_sf.period * 1000.0 / pacing::speed());
            f.sync = g_sync;
            f.late = g_sync ? late != g_sf.late : total > f.period_ms * 1.5;
            f.breaks = (int)(breaks - g_sf.breaks);
            f.again = core().frame_repeated();
#ifdef _WIN32
            f.cpu_mhz = (int)g_cpu_speed.last, f.cpu_nominal_mhz = (int)g_cpu_speed.nominal;
#endif
            for (int c = 0; c < prof::NCAT; c++) f.part_ms[c] = (float)((double)(part(c) - std::min(part(c), g_sf.part[c])) * ms);
            // what tells a late frame's or a break's causes apart (host/breaks.h)
            f.swap_ms = (float)((double)g_sf.swap_ticks * ms);
            for (int k = 0; k < pacing::NWAIT; k++) f.wait_ms[k] = (float)((double)(pacing::waited_by()[k] - g_sf.wait_by[k]) * ms);
            f.own_late_ms = g_sf.own_late_ms, f.next_late_ms = next_late, f.path = path;
            {   // the window's work by part, and the scripts'
                const WinParts &a = g_sf.wp, &b = g_wp;
                const modscript::Stats m = modscript::stats();
                f.picture_ms = (float)((double)(b.picture - a.picture) * ms), f.pictures = (int)(b.pictures - a.pictures);
                f.mods_ms = (float)((double)(b.mods - a.mods) * ms), f.pieces = (int)(b.pieces - a.pieces), f.sent = (int)(b.sent - a.sent);
                f.own_ms = (float)((double)(b.own - a.own) * ms), f.flush_ms = (float)((double)(b.flush - a.flush) * ms);
                f.compose_ms = (float)((double)(m.compose_ticks - g_sf.ms.compose_ticks) * ms);
                f.composed = (int)(m.compose_n - g_sf.ms.compose_n);
                f.scripts_ms = (float)((double)(m.script_ticks - g_sf.ms.script_ticks) * ms);
                f.handover_ms = (float)((double)(handover_ticks() - g_sf.handover) * ms);
            }
            const double frames_ms = 1000.0 / (g_rate * g_ratio);
            f.queue_low_ms = g_sf.low_frames >= 0 ? (float)(g_sf.low_frames * frames_ms) : -1.0f;
            f.target_ms = (float)(g_target_frames * 1000.0 / g_rate), f.device_ms = (float)(g_device_frames * 1000.0 / g_rate);
            if (f.breaks && g_out_bytes_per_ms > 0) {
                f.short_queued_ms = (float)(g_short_avail.load(std::memory_order_relaxed) / g_out_bytes_per_ms);
                f.short_wanted_ms = (float)(g_short_want.load(std::memory_order_relaxed) / g_out_bytes_per_ms);
            }
            breaks::Input in;
            in.period_ms = f.period_ms, in.window_ms = f.draw_ms, in.again = f.again;
            in.cpu_mhz = f.cpu_mhz, in.cpu_nominal_mhz = f.cpu_nominal_mhz;
            float named = 0;
            for (int c = 0; c < prof::NCAT; c++)
                if (c != prof::PRESENT) in.machine_ms[c] = f.part_ms[c], named += f.part_ms[c];
            in.other_ms = std::max(0.0f, f.game_ms - named);
            // the later of the frame's own burst and the next one's: a late one before the frame's sound
            // or after it, before the next sound, runs the queue down in this frame
            in.paced = f.own_late_ms >= 0 || next_late >= 0;
            const bool own_later = f.own_late_ms > next_late;
            in.late_ms = std::max(f.own_late_ms, next_late);
            in.path = own_later ? g_sf.own_path : path;
            if (in.paced && in.late_ms >= breaks::LATE_MS) f.cause = breaks::cause(in.path);
            if (f.breaks > 0) f.kind = g_break_kinds.add(in, f.breaks, f.queue_low_ms, f.short_queued_ms);
            statsview::frame(f);
        }
        g_sf.last = t;
    }
    if (next_late >= 0 && !g_fast && prof::now_ns() >= g_tune_from) g_break_kinds.burst(next_late);   // (as the breaks: after the first 10 s)
    g_sf.last_wait = w, g_sf.draw_ticks = 0, g_sf.late = late, g_sf.breaks = breaks;
    for (int c = 0; c < prof::NCAT; c++) g_sf.part[c] = part(c);
    g_sf.swap_ticks = 0, g_sf.low_frames = -1;
    std::copy(pacing::waited_by(), pacing::waited_by() + pacing::NWAIT, g_sf.wait_by);
    g_sf.own_late_ms = next_late, g_sf.own_path = path;
    g_sf.wp = g_wp, g_sf.ms = modscript::stats(), g_sf.handover = handover_ticks();
}

static uint64_t g_swap_all = 0, g_frames_shown_parts = 0;   // the run's swaps (prof::ticks), and the frames shown (show_frame)
static void swap_time(uint64_t ticks) { g_sf.swap_ticks += ticks, g_swap_all += ticks; }

struct DrawTime {   // the window's own work, for the slow-frame lines (every way out of where it stands)
    uint64_t t0 = prof::ticks(), w0 = prof::g_wait_ticks;
    ~DrawTime() { g_sf.draw_ticks += (prof::ticks() - t0) - (prof::g_wait_ticks - w0); }
};

// HK_PICTURE_AFTER_SOUND=0: every picture shown where the core hands it over, as before (g_kept, g_shot)
const bool g_after_sound = !getenv("HK_PICTURE_AFTER_SOUND") || strcmp(getenv("HK_PICTURE_AFTER_SOUND"), "0") != 0;

static void present_now(const uint32_t *rgb, int w, int h, double vsec, bool before_work);
static void show_frame(const uint32_t *rgb, int w, int h, double frame_aspect, bool sync, double vsec);

// before_work: the core hands its picture over at the end of vertical blank (its present hook), with
// the frame's work and sound still to come; else at the frame's end (window_frame)
// The picture handed over on the GPU (gpupicture.h): the frame's picture copied from the loader's
// texture into the newest kept picture (picture::set_gpu_frame), the pixels given with it (the last
// ones read back) not used. A frame that can't be (the mods' game layer drawn into a copy, split
// windows: main.cpp and the core ask for the pixels while those are on) shows those pixels instead,
// counted; a copy that fails stops it for the rest of the run (the core tells the loader)
static bool gpu_copy_frame(unsigned dst, int w, int h) {
#ifdef _WIN32
    const uint64_t t0 = prof::now_ns();
    std::string why;
    if (!dxgi::gpu_copy(gpupic::g_index, dst, w, h, why)) {
        gpupic::refuse("the copy from the loader's texture failed: " + why);
        return false;
    }
    if (gpupic::g_copy_ms.size() < 2'000'000) gpupic::g_copy_ms.push_back((float)((double)(prof::now_ns() - t0) / 1e6));
    return true;
#else
    (void)dst, (void)w, (void)h;
    return false;
#endif
}
static bool gpu_frame_begin(const uint32_t *given, const uint32_t *rgb, int w, int h) {
    if (gpupic::g_index < 0) return false;
#ifdef _WIN32
    if (gpupic::g_w == w && gpupic::g_h == h && rgb == given && g_gl && !g_split && gpupic::g_refused.empty() && dxgi::on()) {
        picture::set_gpu_frame(rgb, w, h, gpu_copy_frame);
        gpupic::g_copied++;
        return true;
    }
    if (g_gl && !dxgi::on()) gpupic::refuse("the DXGI swap chain stopped");
#endif
    (void)given, (void)rgb, (void)w, (void)h;
    gpupic::g_missed++;
    return false;
}
struct GpuFrameEnd {
    bool on;
    ~GpuFrameEnd() {
        if (on) picture::set_gpu_frame(nullptr, 0, 0, nullptr);
    }
};

bool window_gpu_picture_possible(std::string &why) {
    if (!g_gl) {
        why = "the window draws without OpenGL (the SDL renderer)";
        return false;
    }
    if (g_split) {
        why = "the monitors are in windows of their own";
        return false;
    }
#ifdef _WIN32
    if (!dxgi::on()) {
        why = "the window doesn't present through a DXGI flip-model swap chain (its \"video:\" line says why)";
        return false;
    }
    return true;
#else
    why = "Windows only (the window's DXGI swap chain opens the textures)";
    return false;
#endif
}

bool window_gpu_picture_open(std::string &why) {
    if (!window_gpu_picture_possible(why)) return false;
#ifdef _WIN32
    const gpupic::Textures &t = gpupic::g_textures;
    return dxgi::gpu_open(t.handle, gpupic::TEXTURES, t.w, t.h, gpupic::g_flip, why);
#else
    return false;
#endif
}

static void present(const uint32_t *rgb, int w, int h, double vsec, bool before_work) {
    const uint32_t *given = rgb;
    {   // mods' scripts' game layer, on the window's copy (host/modscript.h): the window's work
        DrawTime draw_time;
        rgb = modscript::compose_frame(rgb, w, h);
    }
    const GpuFrameEnd gpu_end{gpu_frame_begin(given, rgb, w, h)};
    // the sound paces this frame and is still to come: the picture after it (g_kept)
    if (before_work && g_after_sound && g_frame_paced && !g_fast && g_audio && core().picture_after_sound()) {
        g_kept.rgb.assign(rgb, rgb + (size_t)w * h);
        g_kept.w = w, g_kept.h = h, g_kept.vsec = vsec, g_kept.has = true;
        return;
    }
    present_now(rgb, w, h, vsec, before_work);
}

void window_present(const uint32_t *rgb, int w, int h, double vsec) { present(rgb, w, h, vsec, true); }

// A frame's pictures as the core gave them, under display sync, from a core that hands its picture
// over before the frame's work: kept until that work and its sound are done (next_frame shows them).
// A picture is committed at its time, a burst budget after the frame's start (the slow end of recent
// frames, 5-8 ms on the IIDX cabinet with crt-royale), and shown first, that wait stood before the
// frame's work and so before its sound, which a short sound queue did not cover. At the game's own
// speed (pacing::exact_speed) display sync also starts a frame a fixed time before its own moment
// (pacing::wait_next), the controls read and the sound made at the game's even pace, while the
// pictures go out on the display's refreshes, 0 to 1 refresh after the moment: shown first, a 58 Hz
// game's sound on a 120 Hz display came 8 ms late every frame held a third refresh (the cabinet:
// 300 to 1300 breaks a run with a queue of 5-10 ms). The in-between pictures are drawn from the
// machine as it is, so they are all made here, before the work, and only shown after it.
struct Shot {
    static constexpr int MOST = 8;   // refreshes a frame
    struct Picture {
        std::vector<uint32_t> px;
        int w = 0, h = 0;
        bool has = false;
    } frame, between[MOST];
    double frame_aspect = 0, vsec = 0;
    uint64_t number = 0;
    bool has = false;
} g_shot;
const Shot *g_showing = nullptr;   // show_frame is showing these (else what the core gives now)
uint64_t g_shots_shown = 0;

// the core's in-between picture for the frame's refresh i (nullptr: nothing moved), or the kept one
static const uint32_t *between_picture(int i, int &w, int &h) {
    if (!g_showing) return modscript::compose_between(core().render_between(pacing::phase(i), w, h), w, h);
    const Shot::Picture &b = g_showing->between[i];
    if (!b.has) return nullptr;
    w = b.w, h = b.h;
    return b.px.data();
}

static bool beam_now(bool sync) {
    return g_beam && g_beam_ok && sync && !g_split && (sync ? pacing::refreshes_in_frame() : 1) >= 1.9 && pacing::can_fill_refreshes();
}

// the frame's pictures made now, in the order show_frame asks for them (a core's in-between pictures
// follow what moved from one call to the next)
static void keep_shot(const uint32_t *rgb, int w, int h, double frame_aspect, double vsec) {
    Shot &s = g_shot;
    s.frame.px.assign(rgb, rgb + (size_t)w * h);
    s.frame.w = w, s.frame.h = h, s.frame_aspect = frame_aspect, s.vsec = vsec;
    s.number = core().frame_count();
    for (Shot::Picture &b : s.between) b.has = false;
    const int k = pacing::refreshes_per_frame();
    if (!beam_now(true) && smooth_now()) {
        auto ask = [&](int i) {
            int bw = w, bh = h;
            const uint32_t *px = modscript::compose_between(core().render_between(pacing::phase(i), bw, bh), bw, bh);
            Shot::Picture &b = s.between[i];
            b.has = px != nullptr;
            if (px) b.px.assign(px, px + (size_t)bw * bh), b.w = bw, b.h = bh;
            return b.has;
        };
        ask(0);
        const bool can = k > 1 && pacing::can_fill_refreshes();
        bool fill = can && ask(1);
        if (can && !fill && k > 2) fill = ask(k - 1);
        for (int i = 2; fill && i < k; i++) ask(i);
    }
    s.has = true;
}

static void present_now(const uint32_t *rgb, int w, int h, double vsec, bool before_work) {
    DrawTime draw_time;
#ifdef _WIN32
    cpu_speed_sample();
#endif
    // split: each half (one monitor) in its own window, at half the frame's shape
    double frame_aspect = display_aspect(w, h);
    const int full_w = w;
    if (g_split) {
        const int hw = w / 2;
        for (int k = 0; k < 2; k++) {
            g_half[k].resize((size_t)hw * h);
            for (int y = 0; y < h; y++)
                memcpy(&g_half[k][(size_t)y * hw], rgb + (size_t)y * full_w + (size_t)k * hw, (size_t)hw * 4);
        }
        rgb = g_half[0].data();
        w = hw;
        frame_aspect /= 2;
    }
    const double period = g_last_vsec < 0 || g_fast ? 0.0 : vsec - g_last_vsec;
    g_last_vsec = vsec;
    // --smooth-motion songs: outside a song display pacing runs as without smooth motion (each frame
    // held for its refreshes), and the core is asked for one in-between picture, not shown, so what it
    // pairs from frame to frame goes on and a song's first in-between pictures are those smooth motion
    // everywhere would make
    if (g_smooth_motion && !g_beam) {
        static bool was = true;
        const bool now = smoothgate::open();
        if (now != was) pacing::set_smooth_motion(now), was = now;
        g_smooth_frames++, g_smooth_open += now;
        if (!now) {
            int bw = w, bh = h;
            core().render_between(0.0, bw, bh);
        }
    }
    // ... and a core that makes no in-between pictures for this game: each frame held for its whole
    // refreshes where the rate fits, not run at the game's exact rate (pacing.h set_no_in_between)
    pacing::set_no_in_between(g_smooth_motion && !g_beam && !core().makes_in_between());
    g_sf.period = period;
    const bool sync = pacing::frame(period) && !g_fast;
    g_sync = sync;
    // the fast start-up (host/warp.h): its pictures at most 60 a second, the rest not shown
    if (warp::on()) {
        static uint64_t last_ns = 0;
        const uint64_t t = prof::now_ns();
        if (t - last_ns < 16000000) return;
        last_ns = t;
    }
    // --smooth-motion at the game's own speed (pacing::exact_speed): a frame that falls between two
    // refreshes, the game faster than the display, isn't shown
    if (sync && pacing::refreshes_per_frame() == 0) return;
    // display sync, the frame's work still to come: its pictures after it (g_shot)
    if (before_work && g_after_sound && sync && g_gl && !g_split && pacing::refreshes_per_frame() <= Shot::MOST) {
        keep_shot(rgb, w, h, frame_aspect, vsec);
        return;
    }
    show_frame(rgb, w, h, frame_aspect, sync, vsec);
}

// The frame's picture drawn and handed to the display at its time, and its other refreshes' pictures.
static void show_frame(const uint32_t *rgb, int w, int h, double frame_aspect, bool sync, double vsec) {
    if (g_gl) {
        prof::Scope ps(prof::PRESENT);
        int ww = 0, wh = 0;
        SDL_GetWindowSizeInPixels(g_win, &ww, &wh);
        static int drawn_w = -1, drawn_h = -1, drawn_said = 0;   // the size drawn at, in the run log when it changes (8 times)
        if ((ww != drawn_w || wh != drawn_h) && drawn_said < 8) {
            drawn_said++, drawn_w = ww, drawn_h = wh;
            fprintf(stderr, "video: pictures drawn at %dx%d from frame %llu%s\n", ww, wh, (unsigned long long)core().frame_count(),
                    ww <= 0 || wh <= 0 ? ": the window has no size" : "");
        }
#ifdef _WIN32
        dxgi::resize(ww, wh);   // the swap chain's buffers at the window's size (fullscreen, a resize)
        // (the swap chain gone at a resize, OpenGL on a window of its own: that window can't show anything)
        if (g_gl_win && !dxgi::on()) gl_onto_game_window(true);
        picture::set_window_fbo(dxgi::fbo());
#endif
        // letterboxed at the monitor's shape (Core::display_aspect), as SDL_LOGICAL_PRESENTATION_LETTERBOX
        // does: a 512x480 menu fills the same 4:3 as a 320x240 game
        const double aspect = frame_aspect;
        int vw = ww, vh = (int)std::lround(ww / aspect);
        if (vh > wh) vh = wh, vw = (int)std::lround(wh * aspect);
        // and of that, the part the frame covers (Core::display_cover)
        double cw, ch;
        core().display_cover(w, h, cw, ch);
        vw = std::max(1, (int)std::lround(vw * cw)), vh = std::max(1, (int)std::lround(vh * ch));
        modscript::set_view((ww - vw) / 2, (wh - vh) / 2, vw, vh, ww, wh);   // (mods' scripts' window layer)
        g_pview[0] = {(ww - vw) / 2, (wh - vh) / 2, vw, vh, 0, w, h};
        // --crt-beam: each of the frame's refreshes is the beam's pass at its moment (picture.h), with
        // two refreshes a frame or more (120 Hz and up): the display's rate over the game's decides,
        // not the frame's own count (2 or 3 at 144 Hz), so it doesn't come and go from frame to frame
        const double frame_refreshes = sync ? pacing::refreshes_in_frame() : 1;
        const bool beam = g_beam && g_beam_ok && sync && !g_split && frame_refreshes >= 1.9 && pacing::can_fill_refreshes();
        if (g_beam && !beam) {
            g_beam_without++;
            g_beam_why = !g_beam_ok ? "its shader doesn't build here"
                         : !sync ? "display sync is off (or fast-forward)"
                         : g_split ? "the monitors are in windows of their own"
                         : frame_refreshes < 1.9 ? "the display is under twice the game's rate: it needs 120 Hz or more"
                                                 : "this display can't take a picture every refresh (Wayland fifo-v1 or Windows' DWM)";
        }
        if (beam) g_beam_frames++;
        const double beam_fph = beam ? frame_refreshes : 0;
        // --smooth-motion at the game's own speed: the frame's first refresh comes after its moment
        // (up to a refresh), so it too is shown carried on to the refresh's
        const bool exact = !beam && sync && smooth_now() && !g_split && pacing::exact_speed();
        const uint32_t *first = rgb;
        int fw = w, fh = h;
        // (at its moment too: what scrolls is drawn on the scroll's steady line, up to a pixel off
        // the frame's own place: hiraku/scroll_guess.h)
        if (exact)
            if (const uint32_t *b = between_picture(0, fw, fh)) first = b;
        // the game's frame number: the shaders' FrameCount, and what makes the in-between pictures
        // below refreshes of this frame for them (picture.h)
        const uint64_t number = g_showing ? g_showing->number : core().frame_count();
        picture::pieces_frame();   // (the mods' pieces' textures not drawn for two frames let go)
        g_frames_shown_parts++;
        picture::Mode shown;
        {
            PartTime t(g_wp.picture);
            g_wp.pictures++;
            shown = picture::draw(first, first == rgb ? w : fw, first == rgb ? h : fh, (ww - vw) / 2, (wh - vh) / 2, vw, vh, ww, wh,
                                  g_mode, 0, number, beam ? pacing::phase(0) : -1, beam_fph);
        }
        draw_overlays(ww, wh);
        picture::after_overlays(ww, wh, number);
        // (Windows: the picture handed to the swap chain's own thread for its commit time, where it
        // can be: no wait for that time here, and no swap: pacing::commit_queued)
        int64_t queued_for = 0;
        bool queued = false;
        if (sync) {
            if (g_glFlush) {   // the GPU draws while we wait for the commit time
                PartTime t(g_wp.flush);
                g_glFlush();
            }
            if (!(queued = pacing::commit_queued(&queued_for))) {
                pacing::wait_commit();
                pacing::commit();
            }
        } else if (g_frame_paced && !g_fast) {
            if (g_glFlush) {
                PartTime t(g_wp.flush);
                g_glFlush();
            }
            g_frame_budget.hold(g_frame_start_ns);
        }
        if (!sync) pacing::observe();
        if (!queued) swap_window(sync);
        g_start_to_picture.add(g_frame_start_ns, queued_for);
        // --smooth-motion: the frame's other refreshes each with a picture of its own, the core's
        // in-between one (what moves further along its move), instead of the frame held
        const int k = sync ? pacing::refreshes_per_frame() : 1;
        // A refresh where nothing has moved a whole pixel yet (render_between gives nullptr) shows the
        // frame itself, and the next may still move (a slow note: 1 pixel a frame is 0 at a quarter, 1
        // at a half). The frame is held as it is only when neither the first refresh nor the last
        // (the furthest on) has anything moved, or the core can't
        int bw = w, bh = h;
        const bool can = !beam && smooth_now() && !g_split && k > 1 && pacing::can_fill_refreshes();
        const uint32_t *between = can ? between_picture(1, bw, bh) : nullptr;
        bool fill = beam || between != nullptr;
        if (can && !fill && k > 2) {
            int lw, lh;
            fill = between_picture(k - 1, lw, lh) != nullptr;
        }
        if (sync) pacing::committed(!fill);
        for (int i = 1; fill && i < k; i++) {
            if (beam) {   // the same frame, the beam further down
                {
                    PartTime t(g_wp.picture);
                    g_wp.pictures++;
                    picture::draw(rgb, w, h, (ww - vw) / 2, (wh - vh) / 2, vw, vh, ww, wh, g_mode, 0, number, pacing::phase(i), beam_fph);
                }
                draw_overlays(ww, wh);
                if (!pacing::commit_extra(i)) swap_window(true, true);
                continue;
            }
            if (i > 1) bw = w, bh = h, between = between_picture(i, bw, bh);
            if (between) g_in_between++;
            else between = rgb, bw = w, bh = h;
            {
                PartTime t(g_wp.picture);
                g_wp.pictures++;
                picture::draw(between, bw, bh, (ww - vw) / 2, (wh - vh) / 2, vw, vh, ww, wh, g_mode, 0, number);
            }
            draw_overlays(ww, wh);
            if (!pacing::commit_extra(i)) swap_window(true, true);
        }
        if (g_split) present_second(g_half[1].data(), w, h, frame_aspect, number);
        if (shown != g_shown) {
            g_shown = shown;
            g_title_dirty = true;
        }
    } else if (!g_tex || w != g_tw || h != g_th) {
        if (g_tex) SDL_DestroyTexture(g_tex);
        g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        SDL_SetTextureScaleMode(g_tex, SDL_SCALEMODE_NEAREST);
        // the logical size at the monitor's shape (as above), the frame's own part of it in g_dst
        double cw, ch;
        core().display_cover(w, h, cw, ch);
        const float lh = (float)(h / ch), lw = (float)std::lround(lh * frame_aspect);
        SDL_SetRenderLogicalPresentation(g_ren, std::max(1, (int)lw), std::max(1, (int)std::lround(lh)),
                                         SDL_LOGICAL_PRESENTATION_LETTERBOX);
        g_dst = {(lw - (float)(lw * cw)) / 2, (lh - (float)h) / 2, (float)(lw * cw), (float)h};
        g_tw = w;
        g_th = h;
    }
    if (!g_gl) {
        prof::Scope ps(prof::PRESENT);
        SDL_UpdateTexture(g_tex, nullptr, rgb, w * 4);
        SDL_RenderClear(g_ren);
        SDL_RenderTexture(g_ren, g_tex, nullptr, &g_dst);
        if (notice::Banner b; notice::banner(b)) {
            // in the window's own pixels, not the game's logical size
            static SDL_Texture *bt = nullptr;
            static unsigned bt_id = 0;
            if (bt && bt_id != b.id) SDL_DestroyTexture(bt), bt = nullptr;
            if (!bt && (bt = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, b.w, b.h))) {
                bt_id = b.id;
                SDL_UpdateTexture(bt, nullptr, b.pixels->data(), b.w * 4);
                SDL_SetTextureBlendMode(bt, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(bt, b.scale > 1 ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
            }
            int lw, lh, ow, oh;
            SDL_RendererLogicalPresentation lm;
            if (bt && SDL_GetRenderLogicalPresentation(g_ren, &lw, &lh, &lm)) {
                SDL_SetRenderLogicalPresentation(g_ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
                SDL_GetCurrentRenderOutputSize(g_ren, &ow, &oh);
                int bx, by, bw, bh;
                place_banner(b, ow, oh, bx, by, bw, bh);
                const SDL_FRect r{(float)bx, (float)by, (float)bw, (float)bh};
                SDL_SetTextureAlphaModFloat(bt, b.alpha);
                SDL_RenderTexture(g_ren, bt, nullptr, &r);
                SDL_SetRenderLogicalPresentation(g_ren, lw, lh, lm);
            }
        }
        if (lampview::Panel p; lampview::panel(p)) {   // the lights, likewise
            static SDL_Texture *lt = nullptr;
            static unsigned lt_id = 0;
            static int lt_w = 0, lt_h = 0;
            if (lt && (lt_w != p.w || lt_h != p.h)) SDL_DestroyTexture(lt), lt = nullptr;
            if (!lt && (lt = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, p.w, p.h))) {
                lt_w = p.w, lt_h = p.h, lt_id = p.id - 1;
                SDL_SetTextureBlendMode(lt, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(lt, SDL_SCALEMODE_NEAREST);
            }
            if (lt && lt_id != p.id) SDL_UpdateTexture(lt, nullptr, p.pixels->data(), p.w * 4), lt_id = p.id;
            int lw, lh, ow, oh;
            SDL_RendererLogicalPresentation lm;
            if (lt && SDL_GetRenderLogicalPresentation(g_ren, &lw, &lh, &lm)) {
                SDL_SetRenderLogicalPresentation(g_ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
                SDL_GetCurrentRenderOutputSize(g_ren, &ow, &oh);
                int px, py, pw, ph;
                place_lights(p, ow, oh, px, py, pw, ph);
                const SDL_FRect r{(float)px, (float)py, (float)pw, (float)ph};
                SDL_RenderTexture(g_ren, lt, nullptr, &r);
                SDL_SetRenderLogicalPresentation(g_ren, lw, lh, lm);
            }
        }
        if (warp::Panel p; warp::panel(p)) {   // the fast start-up's box, likewise
            static SDL_Texture *wt = nullptr;
            static unsigned wt_id = 0;
            if (wt && wt_id != p.id) SDL_DestroyTexture(wt), wt = nullptr;
            if (!wt && (wt = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, p.w, p.h))) {
                wt_id = p.id;
                SDL_UpdateTexture(wt, nullptr, p.pixels->data(), p.w * 4);
                SDL_SetTextureBlendMode(wt, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(wt, p.scale > 1 ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
            }
            int lw, lh, ow, oh;
            SDL_RendererLogicalPresentation lm;
            if (wt && SDL_GetRenderLogicalPresentation(g_ren, &lw, &lh, &lm)) {
                SDL_SetRenderLogicalPresentation(g_ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
                SDL_GetCurrentRenderOutputSize(g_ren, &ow, &oh);
                int px, py, pw, ph;
                place_warp(p, ow, oh, px, py, pw, ph);
                const SDL_FRect r{(float)px, (float)py, (float)pw, (float)ph};
                SDL_SetTextureAlphaModFloat(wt, p.alpha);
                SDL_RenderTexture(g_ren, wt, nullptr, &r);
                SDL_SetRenderLogicalPresentation(g_ren, lw, lh, lm);
            }
        }
        if (menuview::Panel p; menuview::panel(p)) {   // the way out to the game menu, likewise
            static SDL_Texture *mt = nullptr;
            static unsigned mt_id = 0;
            if (mt && mt_id != p.id) SDL_DestroyTexture(mt), mt = nullptr;
            if (!mt && (mt = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, p.w, p.h))) {
                mt_id = p.id;
                SDL_UpdateTexture(mt, nullptr, p.pixels->data(), p.w * 4);
                SDL_SetTextureBlendMode(mt, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(mt, p.scale > 1 ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
            }
            int lw, lh, ow, oh;
            SDL_RendererLogicalPresentation lm;
            if (mt && SDL_GetRenderLogicalPresentation(g_ren, &lw, &lh, &lm)) {
                SDL_SetRenderLogicalPresentation(g_ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
                SDL_GetCurrentRenderOutputSize(g_ren, &ow, &oh);
                int px, py, pw, ph;
                place_middle(p.w, p.h, p.scale, ow, oh, px, py, pw, ph);
                const SDL_FRect r{(float)px, (float)py, (float)pw, (float)ph};
                SDL_RenderTexture(g_ren, mt, nullptr, &r);
                SDL_SetRenderLogicalPresentation(g_ren, lw, lh, lm);
            }
        }
        if (statsview::Panel p; statsview::panel(p)) {   // the performance overlay, likewise
            static SDL_Texture *st = nullptr;
            static unsigned st_id = 0;
            static int st_w = 0, st_h = 0;
            if (st && (st_w != p.w || st_h != p.h)) SDL_DestroyTexture(st), st = nullptr;
            if (!st && (st = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, p.w, p.h))) {
                st_w = p.w, st_h = p.h, st_id = p.id - 1;
                SDL_SetTextureBlendMode(st, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(st, SDL_SCALEMODE_NEAREST);
            }
            if (st && st_id != p.id) SDL_UpdateTexture(st, nullptr, p.pixels->data(), p.w * 4), st_id = p.id;
            int lw, lh, ow, oh;
            SDL_RendererLogicalPresentation lm;
            if (st && SDL_GetRenderLogicalPresentation(g_ren, &lw, &lh, &lm)) {
                SDL_SetRenderLogicalPresentation(g_ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
                SDL_GetCurrentRenderOutputSize(g_ren, &ow, &oh);
                int px, py, pw, ph;
                statsview::place(p, ow, oh, px, py, pw, ph);
                const SDL_FRect r{(float)px, (float)py, (float)pw, (float)ph};
                SDL_RenderTexture(g_ren, st, nullptr, &r);
                SDL_SetRenderLogicalPresentation(g_ren, lw, lh, lm);
            }
        }
        if (record::Mark m; record::mark(m)) {   // recording (F6), likewise: top right
            static SDL_Texture *rt = nullptr;
            if (!rt && (rt = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, m.w, m.h))) {
                SDL_UpdateTexture(rt, nullptr, m.pixels->data(), m.w * 4);
                SDL_SetTextureBlendMode(rt, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(rt, SDL_SCALEMODE_NEAREST);
            }
            int lw, lh, ow, oh;
            SDL_RendererLogicalPresentation lm;
            if (rt && SDL_GetRenderLogicalPresentation(g_ren, &lw, &lh, &lm)) {
                SDL_SetRenderLogicalPresentation(g_ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
                SDL_GetCurrentRenderOutputSize(g_ren, &ow, &oh);
                const int k = std::max(1, oh / 360);
                const SDL_FRect r{(float)std::max(0, ow - (m.w + 6) * k), (float)(6 * k), (float)(m.w * k), (float)(m.h * k)};
                SDL_RenderTexture(g_ren, rt, nullptr, &r);
                SDL_SetRenderLogicalPresentation(g_ren, lw, lh, lm);
            }
        }
        if (sync) {
            SDL_FlushRenderer(g_ren);
            pacing::wait_commit();
            pacing::commit();
        } else if (g_frame_paced && !g_fast) {
            SDL_FlushRenderer(g_ren);
            g_frame_budget.hold(g_frame_start_ns);
        }
        if (!sync) pacing::observe();
        {
            SwapTime timed;
            SDL_RenderPresent(g_ren);
        }
        g_start_to_picture.add(g_frame_start_ns);
        if (sync) pacing::committed();
        if (g_split) present_second(g_half[1].data(), w, h, frame_aspect, core().frame_count());
    }
    if (!sync) g_present.add(vsec);

    // a text display the game drives (IIDX's 16-segment ticker): in the title while it shows something
    static std::string display;
    if (std::string d = core().display_text(); d != display) {
        display = d;
        g_title_dirty = true;
    }
    if (g_title_dirty && g_win) {
        g_title_dirty = false;
        std::string t = g_title;
        if (display.find_first_not_of(' ') != std::string::npos) t += " - [" + display + "]";
        if (g_shown != picture::Mode::off) t += std::string(" - ") + picture::mode_label(g_shown);
        if (!g_macro.empty()) t += " - typing: " + g_macro;
        SDL_SetWindowTitle(g_win, (g_split ? t + " - 1P" : t).c_str());
        if (g_win2) SDL_SetWindowTitle(g_win2, (t + " - 2P").c_str());
    }
}

// The wait of the loops below, where the sound paces the game: until the device next takes sound
// from the queue, which is the only time the queue gets shorter (so the loop sees it at once, not
// up to a quarter of a millisecond later, and wakes once a pull instead of 4,000 times a second:
// that was 4 % of a core, as much as a light game's own work). No longer than 4 ms, for the
// window's events and a device that has stopped. A core that takes its inputs with their times
// (host/input.h) keeps the quarter of a millisecond: a polled controller's time is its poll's.
static void wait_pull() {
    if (input_times_used()) SDL_DelayPrecise(250'000);
    else g_pulled.wait(4'000'000);
}

// a frame starts at machine time vsec: where its sound will be (g_start_to_sound)
static void sound_lag(double vsec) {
    if (!g_audio || g_fast || prof::now_ns() < g_settle_until || !g_machine_frames) return;
    const double queued = queued_bytes() / 8 * 1000.0 / (g_rate * g_ratio);
    const double behind = std::max(0.0, (vsec - (double)g_machine_frames / g_rate) * 1000.0 / g_ratio);
    g_start_to_sound.add(queued + behind, behind);
}

static bool next_frame(double vsec) {
    g_next_frames++;
    // the picture kept for after its frame's sound (g_kept): the sound has gone, and what follows
    // here is the wait for it to play
    if (g_kept.has) {
        g_kept.has = false;
        g_kept_shown++;
        present_now(g_kept.rgb.data(), g_kept.w, g_kept.h, g_kept.vsec, false);
    }
    if (g_shot.has) {   // (g_shot: the frame's work and sound are done)
        DrawTime draw_time;
        g_shot.has = false;
        g_shots_shown++;
        g_showing = &g_shot;
        show_frame(g_shot.frame.px.data(), g_shot.frame.w, g_shot.frame.h, g_shot.frame_aspect, true, g_shot.vsec);
        g_showing = nullptr;
    }
    const bool sync = g_sync;
    if (warp::on() && !warp::frame(vsec)) g_fast = g_tab;   // the fast start-up's end
    poll();
    g_frame_start_ns = 0;
    g_frame_paced = false;
    if (g_quit) return false;
    if (g_fast) return true;    // fast-forward: no pacing at all
    if (sync) {                 // the display's grid paces time; the sound follows
        pacing::wait_next();
        poll();
        pacing::pump();
        steer_audio();
        g_frame_start_ns = prof::now_ns();
        sound_lag(vsec);
        return !g_quit;
    }
    if (g_audio && g_ratio != 1.0 && !g_direct.load(std::memory_order_relaxed)) SDL_SetAudioStreamFrequencyRatio(g_audio, 1.0f), g_ratio = 1.0;
    if (g_audio && core().audio_per_frame()) {
        // the sound paces time, as in audio_push, but here: until the queue is down to its
        // target, then the next frame runs (with this frame's controls read last) and is shown
        // as soon as it's drawn. The queue's lowest point is the same as waiting in push_chunk.
        g_frame_paced = true;
        const uint64_t w0 = prof::ticks();
        while (queued_bytes() > g_target_frames * 8 && !g_quit && !g_interrupt.load(std::memory_order_relaxed)) {
            poll();   // (which also opens the sound again if its device has stopped: the queue then empties)
            wait_pull();
        }
        pacing::waited(prof::ticks() - w0, pacing::Wait::sound);
        poll();
        g_frame_start_ns = g_last_push_end = prof::now_ns();   // the wait isn't host work
        g_queued_after = queued_bytes() / 8;
        g_late.mark();
        sound_lag(vsec);
        return !g_quit;
    }
    if (g_audio) {              // audio paces time (audio_push)
        g_frame_start_ns = prof::now_ns();
        sound_lag(vsec);
        return true;
    }

    // no audio device: pace virtual time to real time on video frames
    auto now = std::chrono::steady_clock::now();
    if (!g_started) { g_t0 = now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(vsec)); g_started = true; }
    auto due = g_t0 + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(vsec));
    if (due > now) {
        const uint64_t w0 = prof::ticks();
        hk::sys::sleep_until(due);
        pacing::waited(prof::ticks() - w0, pacing::Wait::clock);
    }
    else if (now - due > std::chrono::milliseconds(250)) g_t0 += now - due;   // fell behind: don't try to catch up
    g_frame_start_ns = prof::now_ns();
    return true;
}

bool window_next(double vsec) {
    const bool go = next_frame(vsec);
    stats_frame();   // the frame starts here: the one before it is whole
    return go;
}

bool window_frame(const uint32_t *rgb, int w, int h, double vsec) {
    present(rgb, w, h, vsec, false);
    return window_next(vsec);
}

// Underrun accounting: the queue level when each chunk arrives, and what the
// host did since the previous chunk when it ran low.
struct AudioStats {
    uint64_t chunks = 0, low = 0, empty = 0;
    double worst_gap_ms = 0;
    uint64_t gap_hist[8] = {};   // work time per chunk: <1,<2,<4,<8,<16,<32,<64,>=64 ms
    uint64_t low_ns[prof::NCAT] = {};
} g_ast;

// g_device_short(_late) as the last chunk came: the breaks the sound came back from (the report's;
// when the run ends, the device keeps pulling from an empty queue until the window closes)
uint64_t g_breaks = 0, g_breaks_late = 0;

// One chunk to the device, with pacing, underrun accounting and input polling.
void push_chunk(const float *lr, int frames) {
    g_machine_frames += (uint64_t)frames;
    if (g_fast) {               // fast-forward: no pacing, and the time isn't a stall
        poll();
        g_last_push_end = 0;
        return;
    }
    uint64_t t = prof::now_ns();
    if (g_last_push_end && t >= g_settle_until) {
        double gap = (t - g_last_push_end) / 1e6;
        int b = gap < 1 ? 0 : gap < 2 ? 1 : gap < 4 ? 2 : gap < 8 ? 3 : gap < 16 ? 4 : gap < 32 ? 5 : gap < 64 ? 6 : 7;
        g_ast.gap_hist[b]++;
        g_ast.worst_gap_ms = std::max(g_ast.worst_gap_ms, gap);
        int queued = queued_bytes() / 8;
        g_ast.chunks++;
        if (queued == 0) g_ast.empty++;
        g_sf.low_frames = g_sf.low_frames < 0 ? queued : std::min(g_sf.low_frames, queued);   // (the slow-frame line's)
        // what was left of the queue as this chunk came (the device takes it in whole buffers, so
        // estimated from the queue after the last chunk and the time since)
        const double left = g_queued_after * 1000.0 / (g_rate * g_ratio) - gap;
        const float need = (float)(g_target_frames * 1000.0 / g_rate - left + g_device_frames * 1000.0 / g_rate);
        if (t >= g_tune_from) {
            if (!g_audio_fixed && gap < 100) g_tuner.add(t, need);
            g_late.add(need, gap);
        }
        if (g_log_stalls)
            if (const uint64_t s = g_device_short.load(std::memory_order_relaxed); s != g_breaks) {
                fprintf(stderr, "break: frame %llu, %llu short pulls, %.2f ms since the last chunk, queue after it %.2f ms, "
                                "target %.1f ms\n", (unsigned long long)core().frame_count(), (unsigned long long)(s - g_breaks),
                        gap, g_queued_after * 1000.0 / g_rate, g_target_frames * 1000.0 / g_rate);
            }
        if (queued < g_rate / 1000) {   // under 1 ms left: about to crackle
            g_ast.low++;
            for (int c = 0; c < prof::NCAT; c++) g_ast.low_ns[c] += (uint64_t)prof::ns((prof::Cat)c);
            if (g_log_stalls) {
                fprintf(stderr, "stall: frame %llu, %.2f ms of work, queue %d frames:", (unsigned long long)core().frame_count(), gap, queued);
                for (int c = 0; c < prof::NCAT; c++) fprintf(stderr, " %s %.2f", prof::NAMES[c], prof::ns((prof::Cat)c) / 1e6);
                fprintf(stderr, "\n");
            }
        }
    }
    g_breaks = g_device_short.load(std::memory_order_relaxed);
    g_breaks_late = g_device_short_late.load(std::memory_order_relaxed);
    if (g_audio && pacing::active()) {   // (the least of the frame's chunks: steer_audio)
        const int q = queued_bytes() / 8;
        g_low_frames = g_low_frames < 0 ? q : std::min(g_low_frames, q);
    } else {
        g_low_frames = -1;
    }
    if (g_audio) SDL_PutAudioStreamData(g_audio, lr, frames * 8);
    // audio is the clock: wait while more than the target is queued, polling controls
    // (with display pacing, the display is the clock, and with a core whose sound comes once
    // per frame the window waits after the frame: window_frame waits instead)
    const uint64_t w0 = prof::ticks();
    while (!pacing::active() && !g_frame_paced && queued_bytes() > g_target_frames * 8 && !g_quit &&
           !g_interrupt.load(std::memory_order_relaxed)) {
        poll();   // (which also opens the sound again if its device has stopped: the queue then empties)
        wait_pull();
    }
    pacing::waited(prof::ticks() - w0, pacing::Wait::sound);
    poll();
    prof::reset();
    g_late.mark();
    g_last_push_end = prof::now_ns();
    g_queued_after = queued_bytes() / 8;
}

// The emulated sound hardware may deliver a few samples at a time (the SPU catching
// up on every DMA word while a song loads); batch them so pacing and input polling
// run once per >= 64 frames (1.5 ms), not per sample.
std::vector<float> g_pending;

// The direct path (window.h audio_direct_begin): a core's sound by its own clock, handed to the device
// from a thread of the core's as each block comes; the main thread steers nothing meanwhile, and gets
// the same samples afterwards (audio_played_ahead) for all but the device.
bool g_played_ahead = false;   // audio_played_ahead
struct Direct {
    DirectSteer steer;
    double dc_x[2] = {}, dc_y[2] = {};   // the DC blocker's, handed over from audio_push's and back
    std::vector<float> out, silence;
    int low = -1;              // the queue at its lowest as the blocks came since the last step (frames)
    uint64_t last_step = 0;
    bool fill = false;         // the queue to start at its target (silence): the path's start, or after fast-forward
    uint64_t last_block = 0, shorts_seen = 0;   // (HK_LOG_STALLS: each break, with the block it came before)
    // the report's, after the first 10 s (g_tune_from)
    uint64_t blocks = 0, starts = 0, resets = 0, low_n = 0;
    double low_sum = 0, low_min = 1e9;
    uint64_t to_queue[1001] = {}, waits[1001] = {}, lows[1001] = {}, to_n = 0, wait_n = 0;   // 0.05 ms steps to 50 ms
    double to_sum = 0, wait_sum = 0;
    uint64_t short_from = 0, short_late_from = 0, shorts = 0, shorts_late = 0;   // the device's short pulls while on
    static double pct(const uint64_t *h, uint64_t n, double q) {
        uint64_t need = (uint64_t)(q * (double)n), acc = 0;
        for (int k = 0; k <= 1000; k++)
            if ((acc += h[k]) > need) return (k + 1) / 20.0;
        return 50.0;
    }
} g_dir;
// The direct path's log lines (HK_LOG_STALLS), written by the main thread (audio_push): its own thread
// writes no file (a write can wait on a slow disk for tens of milliseconds, and the sound with it)
std::mutex g_dir_log_mu;
std::string g_dir_log;
static void dir_say(const char *fmt, ...) {
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lock(g_dir_log_mu);
    if (g_dir_log.size() < 1 << 20) g_dir_log += line;
}
static void dir_log_out() {
    std::string out;
    {
        std::lock_guard<std::mutex> lock(g_dir_log_mu);
        out.swap(g_dir_log);
    }
    if (!out.empty()) fputs(out.c_str(), stderr);
}
// HK_AUDIO_DIRECT_MS (a test switch): the direct path's queue target, the queue at its lowest as a
// block comes; else DIRECT_MS, or --audio-ms if that is less. In the rig (2026-11-27, the 64-bit IIDX's
// 3 ms blocks, PipeWire at 128 frames, 200 s runs), the breaks of the queue's own, the game on time:
// at 2 ms 11, at 3 ms 0 and 0, at 4 ms 0 and 0 (but the one at the start, now filled), at 6 ms 0; the
// queue's lowest in a 60th of a second at its 1st percentile 0.4, 1.4, 2.4 and 4.4 ms. 4 ms: a
// millisecond over the least that held, for a PC and a sound card that aren't the rig's. Every other
// break in those runs was the game's own hold-up (its blocks 20-130 ms late), which breaks any queue
constexpr double DIRECT_MS = 4.0;

bool audio_direct_begin() {
    if (!g_audio) return false;
    if (!g_pending.empty()) {   // (the main path's last few samples first)
        push_chunk(g_pending.data(), (int)(g_pending.size() / 2));
        g_pending.clear();
    }
    std::lock_guard<std::mutex> lock(g_audio_mu);
    if (!g_audio) return false;
    const char *ms = getenv("HK_AUDIO_DIRECT_MS");
    double target = ms && atof(ms) > 0 ? atof(ms) : DIRECT_MS;
    if (!(ms && atof(ms) > 0) && g_target_min > 0) target = std::min(target, g_target_min * 1000.0 / g_rate);
    g_dir.steer.target_ms = target;   // (its learnt part kept from an earlier turn: the clocks are the same)
    for (int c = 0; c < 2; c++) g_dir.dc_x[c] = g_dc_x[c], g_dir.dc_y[c] = g_dc_y[c];
    g_dir.low = -1;
    g_dir.last_step = 0;
    // the queue at its target from the first block on, with silence: where the path starts with the game's
    // first sound, the main path's queue had run dry before it (its frames' silence comes unevenly, and is
    // never topped up for a sound by its own clock), and the device was short at the first block or so,
    // once in a run, until the steering had the queue up (the rig, 2026-11-27, two runs of two)
    g_dir.fill = true;
    g_dir.short_from = g_dir.shorts_seen = g_device_short.load(), g_dir.short_late_from = g_device_short_late.load();
    g_dir.last_block = 0;
    g_dir.starts++;
    g_direct = true;
    return true;
}

void audio_direct_end() {
    std::lock_guard<std::mutex> lock(g_audio_mu);
    if (!g_direct) return;
    for (int c = 0; c < 2; c++) g_dc_x[c] = g_dir.dc_x[c], g_dc_y[c] = g_dir.dc_y[c];
    g_dir.shorts += g_device_short.load() - g_dir.short_from;
    g_dir.shorts_late += g_device_short_late.load() - g_dir.short_late_from;
    g_direct = false;   // (the main thread steers again from the ratio as it is)
    dir_log_out();
}

void audio_direct(const float *lr, int frames, double ring_ms) {
    std::lock_guard<std::mutex> lock(g_audio_mu);
    if (!g_audio || !g_direct || frames <= 0) return;
    if (g_fast) {   // fast-forward: dropped, as push_chunk drops it
        g_dir.fill = true;
        return;
    }
    const uint64_t t = prof::now_ns();
    const double ratio = g_ratio, frame_ms = 1000.0 / (g_rate * ratio);
    int q = queued_bytes() / 8;
    if (g_dir.fill) {   // (after a fast-forward the sound was cut there anyway)
        g_dir.fill = false;
        const int want = (int)(g_dir.steer.target_ms / frame_ms);
        if (q < want) {
            g_dir.silence.assign(2 * (size_t)(want - q), 0.0f);
            SDL_PutAudioStreamData(g_audio, g_dir.silence.data(), (int)(g_dir.silence.size() * sizeof(float)));
            q = want;
        }
    }
    // far too long as this block comes (DirectSteer::far_ms: a hold-up's sound come all at once): back to
    // the target at once, not at the next step. At the step, the target's silence went in after the
    // block just put, so 3 ms later (the next block) the queue was a millisecond and the device short,
    // twice or so after each hold-up in the rig (2026-11-27)
    if (q * frame_ms > g_dir.steer.far_ms()) {
        SDL_ClearAudioStream(g_audio);
        const int want = (int)(g_dir.steer.target_ms / frame_ms);
        g_dir.silence.assign(2 * (size_t)want, 0.0f);
        SDL_PutAudioStreamData(g_audio, g_dir.silence.data(), (int)(g_dir.silence.size() * sizeof(float)));
        if (t >= g_tune_from) g_dir.resets++;
        if (g_log_stalls) dir_say("steer (direct): the queue at %.2f ms as a block came: back to %.1f ms at once\n", q * frame_ms, g_dir.steer.target_ms);
        q = want;
    }
    g_dir.low = g_dir.low < 0 ? q : std::min(g_dir.low, q);
    {   // DC blocker and volume, as audio_push's
        g_dir.out.resize(2 * (size_t)frames);
        volume_block(lr, g_dir.out.data(), frames, g_dir.dc_x, g_dir.dc_y);
    }
    SDL_PutAudioStreamData(g_audio, g_dir.out.data(), frames * 8);
    if (g_log_stalls) {
        if (const uint64_t sh = g_device_short.load(std::memory_order_relaxed); sh != g_dir.shorts_seen) {
            dir_say("break (direct): %llu short pulls, %.2f ms since the block before, the queue %.2f ms as this one came "
                            "(%d frames), it waited %.2f ms on the core's clock\n", (unsigned long long)(sh - g_dir.shorts_seen),
                    g_dir.last_block ? (double)(t - g_dir.last_block) / 1e6 : 0.0, q * frame_ms, frames, ring_ms);
            g_dir.shorts_seen = sh;
        }
        g_dir.last_block = t;
    }
    const bool counted = t >= g_tune_from;
    if (counted) {
        g_dir.blocks++;
        const double wait = q * frame_ms;
        g_dir.waits[std::clamp((int)(wait * 20), 0, 1000)]++, g_dir.wait_n++, g_dir.wait_sum += wait;
        if (ring_ms >= 0) {
            const double to = ring_ms + (double)(prof::now_ns() - t) / 1e6;
            g_dir.to_queue[std::clamp((int)(to * 20), 0, 1000)]++, g_dir.to_n++, g_dir.to_sum += to;
        }
    }
    if (!g_dir.last_step) {
        g_dir.last_step = t;
    } else if (t - g_dir.last_step >= 16'666'667) {   // a 60th of a second: steered on its lowest queue
        const double low_ms = g_dir.low * frame_ms;
        if (counted) {
            g_dir.low_n++, g_dir.low_sum += low_ms, g_dir.low_min = std::min(g_dir.low_min, low_ms);
            g_dir.lows[std::clamp((int)(low_ms * 20), 0, 1000)]++;
        }
        const DirectSteer::Out o = g_dir.steer.step(low_ms);
        if (o.reset) {   // far too long (a stall's sound all at once): back to the target at once
            SDL_ClearAudioStream(g_audio);
            g_dir.silence.assign(2 * (size_t)(g_dir.steer.target_ms / frame_ms), 0.0f);
            SDL_PutAudioStreamData(g_audio, g_dir.silence.data(), (int)(g_dir.silence.size() * sizeof(float)));
            g_dir.resets++;
            if (g_log_stalls) dir_say("steer (direct): the queue at %.2f ms at its lowest: back to %.1f ms at once\n", low_ms, g_dir.steer.target_ms);
        }
        if (g_log_stalls) {
            static uint64_t last = 0;
            if (t - last > 1'000'000'000ull)
                last = t, dir_say("steer (direct): low %.2f ms, target %.2f, ratio %.5f (learnt %+.4f %%)\n", low_ms,
                                  g_dir.steer.target_ms, o.ratio, g_dir.steer.learnt * 100);
        }
        if (std::fabs(o.ratio - g_ratio) > 1e-6) SDL_SetAudioStreamFrequencyRatio(g_audio, (float)o.ratio), g_ratio = o.ratio;
        g_dir.low = -1;
        g_dir.last_step = t;
    }
}

void audio_played_ahead(bool on) { g_played_ahead = on; }

void audio_push(const float *lr, int frames) {
    if (!g_audio) {   // before the window opens (Firebeat's skipped BIOS time): still the machine's sound
        g_machine_frames += (uint64_t)frames;
        return;
    }
    if (g_played_ahead) {   // the direct path's, already at the device: counted, and the controls read, as push_chunk does
        if (g_log_stalls) dir_log_out();
        g_machine_frames += (uint64_t)frames;
        g_breaks = g_device_short.load(std::memory_order_relaxed);
        g_breaks_late = g_device_short_late.load(std::memory_order_relaxed);
        poll();
        prof::reset();
        g_last_push_end = 0;   // (the chunks' gaps are the main path's)
        return;
    }
    {   // DC blocker, 1-pole high-pass at 5 Hz (y = x - x1 + R y1), then the volumes, held to full scale
        g_out.resize(2 * (size_t)frames);
        volume_block(lr, g_out.data(), frames, g_dc_x, g_dc_y);
        lr = g_out.data();
    }
    if (g_pending.empty() && frames >= 64) { push_chunk(lr, frames); return; }
    g_pending.insert(g_pending.end(), lr, lr + 2 * frames);
    if (g_pending.size() >= 2 * 64) {
        push_chunk(g_pending.data(), (int)(g_pending.size() / 2));
        g_pending.clear();
    }
}

void window_interrupt() { g_interrupt.store(true, std::memory_order_relaxed); }

std::string audio_describe() {
    if (!g_audio)
        return g_audio_again ? "no audio device: the one the game started on stopped taking the sound, and no other opened" : "no audio device";
    char b[4096], tuned[160];
    if (g_audio_fixed) snprintf(tuned, sizeof tuned, "fixed");
    else snprintf(tuned, sizeof tuned, "self-tuning: %.1f to %.1f ms over the run", g_tuner.lo * 1000.0 / g_rate, g_tuner.hi * 1000.0 / g_rate);
    int n = snprintf(b, sizeof b,
                     "audio: %s, device buffer %d frames (%.1f ms), queue target at the end %d frames (%.1f ms; %s)\n"
                     "audio: %llu chunks, %llu ran low (<1 ms queued), %llu found the queue empty; worst gap %.1f ms\n"
                     "audio: the device pulled %llu times, %llu of them more than was queued (a break in the sound), %llu after the first 10 s\n"
                     "audio: host work per chunk  <1:%llu <2:%llu <4:%llu <8:%llu <16:%llu <32:%llu <64:%llu >=64:%llu ms\n"
                     "audio: during low chunks:",
                     g_audio_output.c_str(), g_device_frames, g_device_frames * 1000.0 / g_rate, g_target_frames, g_target_frames * 1000.0 / g_rate, tuned,
                     (unsigned long long)g_ast.chunks, (unsigned long long)g_ast.low, (unsigned long long)g_ast.empty,
                     g_ast.worst_gap_ms, (unsigned long long)g_device_pulls.load(), (unsigned long long)g_breaks,
                     (unsigned long long)g_breaks_late,
                     (unsigned long long)g_ast.gap_hist[0], (unsigned long long)g_ast.gap_hist[1],
                     (unsigned long long)g_ast.gap_hist[2], (unsigned long long)g_ast.gap_hist[3],
                     (unsigned long long)g_ast.gap_hist[4], (unsigned long long)g_ast.gap_hist[5],
                     (unsigned long long)g_ast.gap_hist[6], (unsigned long long)g_ast.gap_hist[7]);
    for (int c = 0; c < prof::NCAT; c++)
        n = put(b, sizeof b, n, " %s %.0f ms", prof::NAMES[c], g_ast.low_ns[c] / 1e6);
    if (g_dir.starts) {
        const Direct &d = g_dir;
        const uint64_t shorts = d.shorts + (g_direct ? g_device_short.load() - d.short_from : 0);
        const uint64_t late = d.shorts_late + (g_direct ? g_device_short_late.load() - d.short_late_from : 0);
        n = put(b, sizeof b, n,
                "\naudio: the sound straight to the device from a thread of its own (it comes by its own clock; started %llu time%s), "
                "%llu blocks after the first 10 s: the queue at its lowest (each 60th of a second) held at %.1f ms, mean %.2f ms, "
                "p1 %.2f, p99 %.2f, lowest %.2f; over %.0f ms (a hold-up's sound at once) put back at once %llu times; "
                "the rate learnt %+.4f %%; the device short %llu times while it ran, %llu after the first 10 s",
                (unsigned long long)d.starts, d.starts == 1 ? "" : "s", (unsigned long long)d.blocks, d.steer.target_ms,
                d.low_n ? d.low_sum / (double)d.low_n : 0.0, d.low_n ? Direct::pct(d.lows, d.low_n, 0.01) : 0.0,
                d.low_n ? Direct::pct(d.lows, d.low_n, 0.99) : 0.0, d.low_n ? d.low_min : 0.0, d.steer.far_ms(),
                (unsigned long long)d.resets, d.steer.learnt * 100, (unsigned long long)shorts, (unsigned long long)late);
        if (d.wait_n)
            n = put(b, sizeof b, n,
                    "\naudio: a block from its time on the core's clock to the device's queue mean %.2f ms, p99 %.2f; then queued "
                    "ahead of it mean %.2f ms, p99 %.2f (the device's buffer comes on top)",
                    d.to_n ? d.to_sum / (double)d.to_n : 0.0, d.to_n ? Direct::pct(d.to_queue, d.to_n, 0.99) : 0.0,
                    d.wait_sum / (double)d.wait_n, Direct::pct(d.waits, d.wait_n, 0.99));
    }
    if (g_fills)
        n = put(b, sizeof b, n, "\naudio: the queue read under half its target %llu times and was topped up with silence (%.0f ms in all): each a gap in the sound",
                (unsigned long long)g_fills, g_fill_ms);
    if (g_queue_steer.steered_back)
        n = put(b, sizeof b, n, "\naudio: the queue read under half its target %llu other times, the device not short and the queue over its "
                                "floor (%.1f ms: the device's buffer and %.0f ms): steered back by the rate, no silence put in",
                (unsigned long long)g_queue_steer.steered_back,
                hk::host::QueueSteer::floor_ms(g_device_frames * 1000.0 / g_rate, g_target_frames * 1000.0 / g_rate),
                hk::host::QueueSteer::FLOOR_MARGIN_MS);
    if (g_late.worst[0].need > 0) {
        n = put(b, sizeof b, n, "\naudio: the latest chunks (the lead each needed; the time since the chunk "
                                           "before, the pacing's waits in it, and the host's work, present including waits):");
        for (const LateChunks::Late &l : g_late.worst) {
            if (l.need <= 0) break;
            n = put(b, sizeof b, n, "%s frame %llu %.1f ms (%.1f, waiting %.1f", &l == g_late.worst ? "" : ";",
                          (unsigned long long)l.frame, l.need, l.gap, l.wait);
            bool any = false;   // ... by what for
            for (int k = 0; k < pacing::NWAIT && n < (int)sizeof b - 200; k++)
                if (l.by[k] >= 0.05f)
                    n = put(b, sizeof b, n, "%s%s %.1f", any ? ", " : " [for ", pacing::WAIT_NAMES[k], l.by[k]), any = true;
            if (any) n = put(b, sizeof b, n, "]");
            for (int c = 0; c < prof::NCAT; c++)
                if (l.cat[c] >= 0.05f) n = put(b, sizeof b, n, ", %s %.1f", prof::NAMES[c], l.cat[c]);
            n = put(b, sizeof b, n, ")");
        }
    }
    // a queue kept fixed that kept running dry: what it cost (nothing above says the game slowed)
    if (g_audio_fixed && g_breaks_late > std::max<uint64_t>(20, g_device_pulls.load() / 200))
        n = put(b, sizeof b, n,
                      "\naudio: the queue was kept at %.1f ms (fixed) and ran dry %llu times after the first 10 s%s: a longer "
                      "queue, or one that tunes itself (Settings > Audio), holds",
                      g_target_frames * 1000.0 / g_rate, (unsigned long long)g_breaks_late,
                      pacing::active() ? "" : "; the sound paces the game here, so each break also put the game behind (it ran slower than it should)");
#ifdef _WIN32
    if (wasapi::active()) n = put(b, sizeof b, n, "\n%s", wasapi::describe().c_str());
    if (asio::active()) n = put(b, sizeof b, n, "\n%s", asio::describe().c_str());
#endif
    if (const std::string card = alsa::describe(); !card.empty())   // the card's own pace
        n = put(b, sizeof b, n, "\n%s", card.c_str());
    if (g_audio_again)
        n = put(b, sizeof b, n, "\naudio: the way out stopped taking the sound and was opened again %d time%s in the run "
                                           "(the first line says what plays now)", g_audio_again, g_audio_again == 1 ? "" : "s");
    if (g_present.n) {
        const PresentStats &p = g_present;
        double mean = p.sum / p.n, sd = std::sqrt(std::max(0.0, p.sum2 / p.n - mean * mean));
        (void)put(b, sizeof b, n,
                 "\nvideo: %llu presents, time between them minus the frame period: mean %+.3f ms, sd %.2f ms, worst %.2f ms; "
                 "|off| <0.5:%llu <1:%llu <2:%llu <4:%llu <8:%llu >=8:%llu ms",
                 (unsigned long long)p.n, mean, sd, p.worst, (unsigned long long)p.hist[0], (unsigned long long)p.hist[1],
                 (unsigned long long)p.hist[2], (unsigned long long)p.hist[3], (unsigned long long)p.hist[4],
                 (unsigned long long)p.hist[5]);
    }
    std::string out = std::string(b);
    // every break of the run by what its frame shows (host/breaks.h), and the game's thread's waits by
    // what for: the slow-frame lines are a few of them, and their "waiting" one lump
    out += "\n" + g_break_kinds.describe(g_breaks_late, g_target_frames * 1000.0 / g_rate, g_device_frames * 1000.0 / g_rate);
    {
        std::string waits;
        for (int k = 0; k < pacing::NWAIT; k++)
            if (const double s = (double)pacing::waited_by()[k] * prof::ns_per_tick() / 1e9; s >= 0.05) {
                snprintf(b, sizeof b, "%s %s %.1f s", waits.empty() ? "" : ",", pacing::WAIT_NAMES[k], s);
                waits += b;
            }
        if (!waits.empty()) out += "\nvideo: the game's thread waited over the run, for" + waits;
    }
    out += "\n" + pacing::describe();
#ifdef __linux__
    {   // what the CPU ran at by the end: GameMode, when allowed, sets the governor to performance
        auto read = [](const char *f) {
            std::string v;
            if (FILE *fp = fopen(f, "r")) {
                char line[64] = {};
                if (fgets(line, sizeof line, fp)) v = line;
                fclose(fp);
                while (!v.empty() && (v.back() == '\n' || v.back() == ' ')) v.pop_back();
            }
            return v;
        };
        const std::string gov = read("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor");
        const std::string epp = read("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference");
        if (!gov.empty())
            out += "\nsystem: CPU governor " + gov + (epp.empty() ? "" : ", energy preference " + epp) +
                   (!g_gamemode_end ? "" : gov == "performance" ? " (GameMode on)"
                                         : " (GameMode on, but it didn't change the governor: its gamemoded log says why; "
                                           "on most distributions the user must be in the gamemode group)");
    }
#endif
#ifdef _WIN32
    if (std::string cs = cpu_speed_describe(); !cs.empty()) out += "\n" + cs;
#endif
    if (g_wp.pictures) {   // the window's work by part (WinParts), a frame shown on average
        const double n = (double)std::max<uint64_t>(1, g_frames_shown_parts), t = prof::ns_per_tick() / 1e6;
        const modscript::Stats m = modscript::stats();
        snprintf(b, sizeof b, "\nvideo: the window's work a frame shown, by part (the CPU's time issuing it, over %llu frames): the picture "
                 "%.2f ms (%.2f pictures), HIRAKU's boxes %.2f ms, the flush %.2f ms, the swaps %.2f ms",
                 (unsigned long long)g_frames_shown_parts, (double)g_wp.picture * t / n, (double)g_wp.pictures / n, (double)g_wp.own * t / n,
                 (double)g_wp.flush * t / n, (double)g_swap_all * t / n);
        out += b;
        if (const uint64_t h = handover_ticks(); h) {
            snprintf(b, sizeof b, ", handed to DXGI %.2f ms", (double)h * t / n);
            out += b;
        }
        if (g_wp.pieces || m.compose_n) {
            snprintf(b, sizeof b, "; mods' window layer %.2f ms (%.1f pieces, %.1f of them sent; %.1f us a piece), their game layer %.2f ms "
                     "(%.2f pictures composed, %.2f ms each)",
                     (double)g_wp.mods * t / n, (double)g_wp.pieces / n, (double)g_wp.sent / n,
                     g_wp.pieces ? (double)g_wp.mods * t * 1000.0 / (double)g_wp.pieces : 0.0, (double)m.compose_ticks * t / n,
                     (double)m.compose_n / n, m.compose_n ? (double)m.compose_ticks * t / (double)m.compose_n : 0.0);
            out += b;
        }
    }
    if (g_smooth_motion && !g_beam) out += "\nvideo: smooth motion: " + std::to_string(g_in_between) + " in-between pictures shown";
    if (g_smooth_motion && !g_beam && smoothgate::state().has)
        out += "\nvideo: smooth motion in songs: asked for on " + std::to_string(g_smooth_open) + " of " + std::to_string(g_smooth_frames) +
               " frames shown (the others outside a song, each held for its refreshes)";
    // ... and how those were paced: at the game's exact speed (locking would have changed it more than
    // 0.5 %), or locked to the display (shell/smoothgate.h exact_outside_songs)
    if (g_smooth_motion && !g_beam && smoothgate::state().has) {
        uint64_t exact = 0, locked = 0;
        double change = 0;
        pacing::outside_songs(exact, locked, change);
        char b[320];
        snprintf(b, sizeof b,
                 "\nvideo: outside songs: %llu frames at the game's exact speed, %llu locked to the display "
                 "(locking changes its speed %+.2f %%: %s)",
                 (unsigned long long)exact, (unsigned long long)locked, change * 100.0,
                 !exact && !locked ? "display sync not used" : std::fabs(change) > smoothgate::MOST_LOCK_CHANGE ? "more than 0.5 %, kept exact" : "0.5 % or less, locked");
        out += b;
    }
    if (g_beam)
        out += "\nvideo: CRT beam: " + std::to_string(g_beam_frames) + " frames through it" +
               (g_beam_without ? ", " + std::to_string(g_beam_without) + " without (" + g_beam_why + ")" : std::string());
    if (std::string sc = pacing::scanout_describe(); !sc.empty()) out += "\n" + sc;
#ifdef _WIN32
    if (std::string d = dxgi::describe(); !d.empty()) out += "\n" + d;
#endif
    if (const StartToPicture &l = g_start_to_picture; l.n) {
        snprintf(b, sizeof b,
                 "\nvideo: from a frame starting (the controls read) to its picture handed to the display: mean %.1f ms, "
                 "p50 %.1f, p99 %.1f (%s)",
                 l.sum / (double)l.n, l.percentile(0.5), l.percentile(0.99),
                 pacing::active() ? g_shots_shown ? "display sync; shown after the frame's work and sound" : "display sync"
                 : g_kept_shown   ? "the sound once per frame: the frame's sound handed on, then its picture, then the wait"
                 : g_frame_paced  ? "the sound once per frame: waited for after the picture"
                                  : "the sound paces the machine as it comes");
        out += b;
        if (g_frame_paced && g_frame_budget.budget) {
            snprintf(b, sizeof b, ", each picture held to %.1f ms after its frame's start", g_frame_budget.budget / 1e6);
            out += b;
        }
    }
    if (const StartToSound &l = g_start_to_sound; l.n) {
        snprintf(b, sizeof b,
                 "\naudio: from a frame starting (the controls read) to that moment's sound entering the device: mean "
                 "%.1f ms, p50 %.1f, p99 %.1f; of it, the sound handed on behind the machine: mean %.1f, worst %.1f "
                 "(the device's buffer comes on top)",
                 l.sum / (double)l.n, l.percentile(0.5), l.percentile(0.99), l.behind_sum / (double)l.n, l.behind_max);
        out += b;
    }
    return out;
}

static void stats_window(statsview::Window &w) {
    w.sound = g_audio != nullptr;
    w.output = g_audio_output;
    w.queue_ms = (float)(queued_bytes() / 8 * 1000.0 / (g_rate * g_ratio));
    w.target_ms = (float)(g_target_frames * 1000.0 / g_rate);
    w.device_ms = (float)(g_device_frames * 1000.0 / g_rate);
    w.breaks = g_device_short_late.load(std::memory_order_relaxed);
    w.picture = g_shown != picture::Mode::off ? picture::mode_label(g_shown) : "";
    w.smooth = smooth_now() && !g_beam;
    w.beam = g_beam && g_beam_ok;
    w.picture_p50 = g_start_to_picture.n ? (float)g_start_to_picture.percentile(0.5) : 0.0f;
    w.picture_p99 = g_start_to_picture.n ? (float)g_start_to_picture.percentile(0.99) : 0.0f;
    w.sound_p50 = g_start_to_sound.n ? (float)g_start_to_sound.percentile(0.5) : 0.0f;
    w.sound_p99 = g_start_to_sound.n ? (float)g_start_to_sound.percentile(0.99) : 0.0f;
}

void window_close() {
    if (g_gamemode_end) g_gamemode_end(), g_gamemode_end = nullptr;   // (GameMode also notices a game that's gone)
    pacing::shutdown();
    close_audio();
#ifdef _WIN32
    // OpenGL's own swap because Windows refused the swap chain (E_ACCESSDENIED) on an AMD card: the
    // driver's hook on the window (Radeon Software's OpenGL Triple Buffering) crashed answering the
    // message of leaving full screen or hiding the window below (atio6axx.dll reading address 0x514),
    // the context still there, and the program ended with an error on its way out. No message is sent
    // to the windows then: they, OpenGL's context and SDL's video are left for Windows to close with
    // the process. picture::shutdown still runs: it ends the thread that makes the picture modes ready
    // (a thread left running would end the program with an error at exit); of windows it closes only
    // that thread's hidden one, which never presents and never was full screen.
    // HK_WINDOW_CLOSE_PLAIN=1: closed as before, to compare
    if (const char *plain = getenv("HK_WINDOW_CLOSE_PLAIN"); g_gl_swap_refused_amd && !dxgi::on() && !(plain && *plain && strcmp(plain, "0") != 0)) {
        fprintf(stderr, "window: the windows are left for Windows to close with the program (OpenGL's own swap on an AMD "
                        "card whose driver took the window over: closing them crashed in the driver; HK_WINDOW_CLOSE_PLAIN=1 "
                        "closes them)\n");
        if (g_gl) picture::shutdown();
        return;
    }
    // Windows: out of full screen and hidden first, while the OpenGL context is still there and
    // current. SDL_DestroyWindow leaves full screen itself (SetWindowPos) and a graphics driver that
    // watches the window from a hook of its own answers those messages: after the context was deleted,
    // AMD's (atio6axx.dll) read through a record that was gone and the program crashed on its way out
    for (SDL_Window *w : {g_win2, g_win})
        if (w) {
            if (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN) SDL_SetWindowFullscreen(w, false);
            SDL_HideWindow(w);
        }
#endif
    if (g_tex) SDL_DestroyTexture(g_tex);
    if (g_ren) SDL_DestroyRenderer(g_ren);
    if (g_tex2) SDL_DestroyTexture(g_tex2);
    if (g_ren2) SDL_DestroyRenderer(g_ren2);
    if (g_win2) SDL_DestroyWindow(g_win2);
    if (g_gl) {
#ifdef _WIN32
        dxgi::stop();
#endif
        picture::shutdown();
        SDL_GL_DestroyContext(g_gl);
    }
    if (g_win) SDL_DestroyWindow(g_win);
#ifdef _WIN32
    if (g_gl_win) SDL_DestroyWindow(g_gl_win);   // (OpenGL's own window: its context gone above)
    g_gl_win = nullptr;
#endif
    SDL_Quit();
}

}  // namespace hk::host
