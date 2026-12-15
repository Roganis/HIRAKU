// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Mods' scripts (docs/MODS.md, "Scripts"): a mod's `script = "mod.lua"`, run by Lua 5.4
// (third_party/lua) in a sandbox of its own. host/mods.h reads mod.toml and hands each script here;
// everything a script does runs on the machine's thread (the frame hook, a hook before an
// instruction, the window's drawing, which is on that thread too).
//
// The sandbox: Lua's base library (no dofile, loadfile or require; load takes text only;
// collectgarbage only "count"; print goes to the log), string, table, math (math.random from a fixed
// seed, math.randomseed only with one given) and utf8; nothing of io, os, package, debug. Each
// callback has an instruction budget, and each script a memory cap: over either, or an error in a
// callback, and the script is stopped (said in the log and on the window) while the game goes on.
// An error as the file first runs (at start) refuses the mod, as any mod.toml error does.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace hk::menu {
class Font;
}
namespace hk::screens {
struct Screen;
}
namespace hk::gamewords {
struct Word;
}

namespace hk::modscript {

constexpr int64_t kBudget = 1'000'000;        // Lua instructions a callback may take (on_frame, on_input, drawing)
constexpr int64_t kHookBudget = 100'000;      // ... a hook's function (before an instruction: it may run often)
constexpr int64_t kLoadBudget = 10'000'000;   // ... the file as it first runs
constexpr size_t kMemory = 32u << 20;         // bytes a script's Lua may hold

// A mod's script: `file` (in the mod's folder, checked by host/mods.cpp), for the mod named `mod`
// whose folder's name is `folder` (its settings), with what its mod.toml's `requires` lists. Run
// once now. -1, with why in err: it can't be (an error, or it defines a callback its requires
// doesn't allow: on_input needs "input", draw_game and draw_window "draw")
int load(const std::string &mod, const std::string &folder, const std::string &file, const std::vector<std::string> &needs,
         std::string &err);
// A global function of script id's, for a [[hook]]'s call: its reference, 0 when there's none
int function_ref(int id, const std::string &name);
// A [[hook]]'s call, before the instruction at `at`: fn(regs, at), regs read and written by the
// registers' names (Core::mod_registers)
void call_hook(int id, int ref, uint32_t *regs, uint32_t at);

// A control the game was given (the logical name, as the game's control table names it: after the
// bindings, from a key or controller, an input script or a macro): value 1/0 for a button, or an
// analog control's position. The scripts' on_input gets its edges, with the machine's time now,
// before their next on_frame. Any thread
void input(const std::string &name, int value);

// Once a game frame, from the frame hook: the controls given since the last (on_input), on_frame,
// then, where the game has a window (`draw`), draw_game (its picture w x h) and draw_window
bool any();   // a script is loaded
// The mods whose scripts draw in the game layer (they have draw_game): the only way a script needs
// the frame's pixels on the CPU (compose: the rest reads memory, not the picture; draw_window's
// pieces go over the window's own). Known once loaded (the callbacks are found as the file first runs)
std::vector<std::string> game_layer_mods();
void frame(uint64_t f, int w, int h, bool draw);

// ---- Drawing ----------------------------------------------------------------------------------
// What the scripts drew, as pictures: argb (straight alpha) w x h, shown at x, y as dw x dh (a
// filled rectangle is one pixel, stretched). A text drawn again as it was (the same characters,
// colour and scale) has the same pixels as the frame before, shared (px the same); `key` is the
// same for the same pixels (0: none), for the window's textures kept from frame to frame
struct Piece {
    int x = 0, y = 0, dw = 0, dh = 0;
    int w = 0, h = 0;
    std::shared_ptr<const std::vector<uint32_t>> px;
    uint64_t key = 0;
    const uint32_t *argb() const { return px->data(); }
};
// The game layer laid over a copy of the game's picture (rgb, w x h): the copy in `out`, or rgb
// itself when nothing is drawn. The window's copy only: the frame hook's picture (digests,
// snapshots, recordings) never has it
const uint32_t *compose(const uint32_t *rgb, int w, int h, std::vector<uint32_t> &out);
// ... the same with the shell's own two copies: the frame's picture, and an in-between one
// (--smooth-motion) (nullptr stays nullptr)
const uint32_t *compose_frame(const uint32_t *rgb, int w, int h);
const uint32_t *compose_between(const uint32_t *rgb, int w, int h);
// The window layer, in the window's pixels, drawn after the picture mode (picture::overlay each)
const std::vector<Piece> &window_pieces();
const std::vector<Piece> &game_pieces();
// Where the window last showed the picture: its rectangle x, y, w x h in the window's ww x wh
void set_view(int x, int y, int w, int h, int ww, int wh);
// Pieces laid on argb pixels (cw x ch), as the window's overlays are: for tests
void paint(const std::vector<Piece> &pieces, uint32_t *argb, int cw, int ch);

// The host's: the 8x8 font of text (96 glyphs from ' ', a byte a row, bit 0 the left pixel), and
// the on-screen line of hk.notice (nothing: the log only)
void set_font(const uint8_t (*glyphs)[8]);
// ... the fonts of :font_text (UTF-8 text at any height: docs/MODS.md, "Text in any language"), in
// the order they are asked for a character: each a font file and its size (menu/font.h). None: the
// 8x8 font stands in (ASCII; '?' for anything else). The fonts stay the caller's
struct FontSource {
    const hk::menu::Font *font = nullptr;
    int size = 0;
};
void set_fonts(const std::vector<FontSource> &fonts);
// The game's declared overlay areas (games/<id>/game.toml [[overlay_area]], shell/overlayarea.h): as
// fractions of its picture, given to draw_game and draw_window as w.areas (with the bars beside the
// picture, in the window)
struct Area {
    std::string name;
    double x = 0, y = 0, w = 0, h = 0;
    std::vector<std::string> screens;   // only on these screens (none: on a screen with none of its own)
};
void set_areas(const std::vector<Area> &areas);
// The game's declared screens (shell/screens.h): looked at once a frame (core().mem), the screen's
// name given as w.screen / g.screen and hk.screen(), and w.areas those of the screen now. None: no
// screen known, the areas without one given
void set_screens(const std::vector<hk::screens::Screen> &screens);
// The words the game's game.toml shows its mods ([[word]], shell/gamewords.h), for hk.word(name)
void set_words(const std::vector<hk::gamewords::Word> &words);
const std::string &screen();   // the screen now ("" none known)

// ---- Messages (host/messages.h) --------------------------------------------------------------
// The script `id` has on_message(m); it gets the messages of `source` and `channel` (mods.cpp, from
// the mod's [[messages]]). Each frame, before on_frame, the scripts that listen get the feed's
// waiting messages (at most kMessagesAFrame; the rest the next frames)
constexpr size_t kMessagesAFrame = 16;
bool has_on_message(int id);
void listen(int id, const std::string &source, const std::string &channel);
void set_notice(std::function<void(const std::vector<std::string> &)> fn);
// The PC games: the store shared with the mods' game scripts in the game's process (runtime/pc/
// link.h, hk_pc_mods.shared), as hk.shared.get(name) / hk.shared.set(name, value) in a script, by
// "<the mod's folder>/<name>": get false (nil) when there's none, set false when it's full. Before
// the scripts load; none given: scripts have no hk.shared
void set_shared(std::function<bool(const std::string &key, int64_t &value)> get, std::function<bool(const std::string &key, int64_t value)> set);
void notice(const std::vector<std::string> &lines);   // a line on the window through it (the mods' own: host/mods.cpp)

// For the window's account of a frame (host/window.cpp): the callbacks' time so far, all scripts
// (prof::ticks), and the game layer's pictures composed and their time
struct Stats {
    uint64_t script_ticks = 0, compose_n = 0, compose_ticks = 0;
};
Stats stats();

void report();   // lines in the log (at exit): what each script took, each callback's times
std::vector<std::string> report_lines();   // ... those lines ("mod: script: ...")
std::vector<std::string> stopped();   // "mod: why" for each script stopped (the tests)
void clear();    // every script closed (host/mods.h clear(): the tests)

}  // namespace hk::modscript
