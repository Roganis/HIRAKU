// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Mods (docs/MODS.md): folders with a mod.toml, laid over the game as it runs. load() reads them
// before the machine starts (their media ranges go to shell/overlay.h, so the core's images see
// them from the first read); frame() puts their memory patches in place, once a frame.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace hk::mods {

// Mods for every game (game = "*" in their mod.toml: docs/MODS.md, "Mods for every game") live in a
// folder of this name where a game's id would be: games/all/mods/<mod> (those that come with
// HIRAKU), <saves>/mods/all/<mod> (the player's); their settings in <saves>/mod-settings/all
constexpr const char *kAnyGameFolder = "all";

// Each folder's mod.toml and the game's files at their paths in it (as ifs_layeredfs), for `game`,
// in order: the first mod wins where two touch the same place.
// root is the HIRAKU folder (dumps/<game>/machine.txt names the media). false, with a message in
// err, when a mod can't be used as it is.
bool load(const std::vector<std::string> &dirs, const std::string &game, const std::string &root, std::string &err);

// The memory patches: each put in place when its original bytes are there (call once a frame)
void frame();

// The display's refresh rate (Hz, 0: none or unknown), for a [[rate]] at hz = "display"; the shell
// tells it once a frame
void display_rate(double hz);

// The mods loaded, for the log: "name version (folder)"
std::vector<std::string> describe();

// For a core whose game runs as a program of its own (the PC games: core().mem() has nothing),
// what the mods change there, for the core to hand to the game's process:
// - the memory patches (not those tied to a [[rate]]), at the program's own addresses, or (module
//   given) at an offset in one of the program's modules, wherever Windows put it;
// - the game's files that a mod's file takes the place of, in a folder medium of machine.txt
//   (the PC games' data=): the game's file -> the mod's, absolute paths.
struct MemoryPatch {
    std::string mod;
    uint32_t address = 0;
    std::string module;   // a module of the program's ("popn.dll"): address is an offset in it
    std::vector<uint8_t> original, replace;   // original empty: written every frame (a cheat)
    bool once = false;
    // a mod that changes the game's rate ([[rate]], patches tied to one) goes in whole or not at all:
    // its number (0, 1...), the same for all its patches; -1 any other mod's. The game's process
    // puts none of a group's patches in, and starts none of its chart_times, until each of its
    // patches with an 'original' has been seen fitting (those bytes or its 'replace' there)
    int group = -1;
    // (the PC games) its address a [[find]]'s (find_specs()'s number; address unused), -1 none
    int find = -1;
    // a value patch ([[patch]] value = "setting:NAME"): its bytes are patch_value(value)'s, `replace`
    // as they are at the start; -1 none
    int value = -1;
    // empty: every byte of `original` carried; else one a byte, 1 carried, 0 not (a "??" of the
    // mod's: not compared, 0 in `original`; the process keeps the byte it finds there as it puts the
    // patch in, and puts that back)
    std::vector<uint8_t> mask;
};
std::vector<MemoryPatch> memory_patches();
// A value patch's number now (its setting times its scale, rounded): its bytes, in the machine's order
int64_t patch_value(int value);
// [[find]] (the PC games: looked for in the game's process as it's loaded): a place in the program
// by its bytes. mask[i] 0: any byte there (`??`). nth: the n-th place found (0: it must be the only
// one); offset from the place; read: 0 the place itself, 1 the target of the call or jump there,
// 2 the 32-bit word there (an address of the program's); from, to (0: the program's code)
struct FindSpec {
    std::string mod, folder, where, name;
    std::vector<uint8_t> bytes, mask;
    int64_t offset = 0;
    int nth = 0, read = 0;
    uint32_t from = 0, to = 0;
};
std::vector<FindSpec> find_specs();
// [[action]] call = "fn": the game script's fn(down), on the game's thread at its next picture (the
// PC games: the core takes them each frame and hands them over)
struct ActionCall {
    int script = -1;
    std::string fn;
    bool down = false;
};
std::vector<ActionCall> take_action_calls();
// Such a core tells each patch its game's process has seen fitting (or put in place): frame() then
// lets that patch's mod's [[rate]] on once all of the mod's are (in the emulated cores frame() sees
// them in the machine's memory itself)
void patch_fits(const MemoryPatch &p);
// ... and those tied to a [[rate]] (while_rate; between_ticks: only on the frames between the
// cabinet's ticks), which the game's process puts in and takes out itself as the rate goes on and
// off (no module: the program's own addresses)
struct RatePatch {
    MemoryPatch patch;
    bool between_ticks = false;
    bool per_picture = false;   // a float of one cabinet frame's time: the rate's picture's while it's on
};
std::vector<RatePatch> rate_patches();
// The words of the game's memory the [[rate]]s look at (while_changing, while_equal): such a core
// reads them for frame() through core().mem(address, 4)
std::vector<uint32_t> rate_words();
// A [[rate]]'s chart_times: the game's chart files read with their times this many times as many
// frames (beatmania IIDX 9th style to GOLD, whose charts are in frames: runtime/pc/cabinet.c); 1: none.
// group: its mod's (MemoryPatch::group): the game's process starts it only once that group is whole
int chart_times(int *group = nullptr);
std::vector<std::pair<std::string, std::string>> folder_files();
// - the files a mod's folder (or a [[file]] at medium = "data") has that the folder medium "data"
//   lacks: new files there, the path they'd have (the folder's case for the folders it has) -> the
//   mod's, the first mod winning; the core takes them or leaves them out (the 32-bit PC games)
std::vector<std::pair<std::string, std::string>> added_files();
std::vector<std::string> folders();   // the mods' folders, in the list's order (the first wins)
// The game's sound level the mods state (mod.toml [sound] level_db: docs/MODS.md "The game's sound
// level"), for --even-volume (shell/level.h): it replaces the game's own while the mod is on. The one
// that's used first (the first in the mods' list, laid on last: it wins as its patches do), then the
// others it replaced; empty when no mod states one (or its `when` doesn't hold)
struct SoundLevel {
    double db = 0;
    std::string mod;    // its name
    std::string file;   // its mod.toml
    int line = 0;       // ... the [sound] table's line
};
std::vector<SoundLevel> sound_levels();
// For a loader that lays the mods' folders over the game's data itself (the 64-bit and the last
// 32-bit PC pop'n): the folders to lay, in order (the first wins): each mod's [[files]] folders whose
// `when` holds (the first table's first), then the mod's own folder; and in each, the folders that
// aren't the game's files at their own paths (paths in it: the [[files]] folders, chosen or not)
struct Layer {
    std::string dir;
    std::vector<std::string> left_out;
};
std::vector<Layer> layers();

// [[text]]: a string of the game's (Shift-JIS here, converted from the mod's UTF-8; or UTF-16, unit
// 2) replaced wherever it is, as a whole string (a zero unit before and after it), by one that fits
// its room (the string, its zero and the zeros after it), the rest zeros; from, to (0: not given)
// where to look. The 64-bit PC loader's (module, refs; runtime/pc/textplan.h) also moves a longer one
struct TextPatch {
    std::string mod, line, label;   // the mod; its table's place in mod.toml; find as written
    std::vector<uint8_t> find, replace;
    uint64_t from = 0, to = 0;      // (the 64-bit loader's: offsets in the module, or its preferred base's addresses)
    bool every = false;   // each place it is; else it must be in one place only
    int unit = 1;         // 1 Shift-JIS (bytes), 2 UTF-16 (little-endian, its places 2-byte aligned)
    std::string module;   // the 64-bit loader's: the module it's in ("": the game's DLL)
    std::vector<uint64_t> refs;   // ... the code using it by a rip-relative operand, as the mod lists it (else found)
};
std::vector<TextPatch> text_patches();   // the core takes them (frame() then leaves them alone)
// Where `t` is in `mem` (n bytes, its first at address `base`): a patch for each place it can go.
// None and *why empty: not there; *why says why it can't go in (several places, no room)
std::vector<MemoryPatch> find_text(const TextPatch &t, const uint8_t *mem, size_t n, uint32_t base, std::string *why);
// A mod's UTF-8 as UTF-16LE bytes (no zero at the end); false: not UTF-8
bool to_utf16(const std::string &utf8, std::vector<uint8_t> &out);

// [[font]] (the 64-bit PC games, runtime/pc64/glyphs.c): letters the game's GDI face lacks drawn from
// a fallback face. fallback: its family; file: a font file of the mod's (absolute; "": an installed
// family); for_face: only the game's fonts of this face ("": all); weight 0: the game font's own;
// scale: its em against the game font's; rise: moved up by this part of the em; chars (UTF-8): only
// these letters ("": any the face lacks)
struct FontFallback {
    std::string mod, where, fallback, file, for_face, chars;
    int weight = 0;
    double scale = 1, rise = 0;
};
std::vector<FontFallback> font_fallbacks();

// ---- The mod API (docs/MODS.md, "Hooks, settings and actions") -------------------------------
// A mod saying `api = 1` may have [[hook]]s (run on the program's instructions, Core::mod_hook),
// [[setting]]s (kept per mod and game in the user's folder) and [[action]]s (a binding that moves a
// setting), and say what it needs (`requires`) and which program it was made for (`program`).
constexpr int API = 1;
// What a mod may need (requires = [...]): the core's and this build's (Core::mod_capabilities), the
// shell's ("settings"), and what main() offers (offer(): "actions" where the build has a window;
// "quiet", actions with notify = false, comes with it)
std::vector<std::string> capabilities();
void offer(const std::string &capability);
bool asked(const std::string &capability);   // a loaded mod's requires lists it
const std::string &game();                   // the game the mods were loaded for (load()'s)
// A mod's own folder of the player's files, beside its settings: <user data>/mod-settings/<game>/<folder>
// (a mod for every game's: .../all/<folder>); "" before load()
std::string data_dir(const std::string &folder);
// --mod-api's text: the version, the capabilities, the registers, the byte order, the program
std::string api_text(const std::string &root, const std::string &game);
// --mod-setting NAME=VALUE (or MOD/NAME=VALUE, MOD the mod's folder's name): this run's value,
// not saved (scripts, tests). Before load(), which refuses a name no mod has
void override_setting(const std::string &spec);
// load() refused a mod that needs what this build hasn't and another program of the core's has
// (Core::mod_other_program): that program, beside this one, is run in this one's place, with
// --game <game> and the same arguments (execv: nothing returns). False: it can't be (none is
// needed, no such program here, or Windows, where the message says which program to start)
bool hand_over(int argc, char **argv, const std::string &game);
// The actions' bindings (a bindings file's spelling, host/input.h), each action's number its place
std::vector<std::string> action_bindings();
// An action's binding pressed (repeat: a key held down) or let go: what it changed, as lines to show
// for a moment (the mod's name, the setting and its value); {} when nothing changed. A quiet action
// (notify = false) does the same but returns {}, save for a chosen-by setting it changed (its "from
// the game's next start", which the mod can't show)
std::vector<std::string> action(size_t id, bool down, bool repeat = false);
std::string action_name(size_t id);   // "mod: action", for the log
// An action by its name in its mod.toml, "FOLDER/NAME" (the mod's folder's name) or NAME alone where
// one mod has it: its number (above); -1 none, -2 more than one mod's (an input script's "Mod action
// NAME", host/script.h: a test fires an action without the key, which the game's window may not get)
int action_named(const std::string &name);
// The settings now ("folder/name", value), the counters ("folder/name", count)
std::vector<std::pair<std::string, int64_t>> settings();
std::vector<std::pair<std::string, uint64_t>> counters();
// For a mod's script (host/modscript.h): a setting of the mod whose folder's name is `folder` (false:
// it has none of that name); set, clamped to its ends and kept as an action keeps it (now: its
// value then); a [[hook]] counter's count (0: none of that name)
bool setting_value(const std::string &folder, const std::string &name, int64_t &value);
bool set_setting(const std::string &folder, const std::string &name, int64_t value, int64_t &now);
// ... a text setting's line (kind = "text"; false: none of that name; setting_value and set_setting
// take numbers only)
bool setting_text(const std::string &folder, const std::string &name, std::string &text);
uint64_t counter_value(const std::string &folder, const std::string &name);
// A core whose hooks run elsewhere (Core::mod_hooks_elsewhere: the PC games, in the game's process):
// the [[hook]]s as the core hands them over, in the order they run (the first mod's first, then each
// mod's in its file's order). A register by its number in Core::mod_registers, or memory (reg -1):
// an address of the program's and its size. follows: the operand is a setting's (hook_operand(i),
// now: it moves while playing), else `value` (scaled, rounded)
struct HookSpec {
    std::string mod, where;   // its mod's name, its table's place in mod.toml ("file:line")
    uint32_t at = 0;
    std::vector<uint8_t> original;   // the bytes it expects at `at` ("original"; empty: none)
    enum class Op { set, add, sub, count, call, none } op = Op::set;   // none: skips or returns only
    int reg = -1;
    uint32_t address = 0;
    int size = 4;
    int64_t value = 0;
    bool follows = false;
    bool when = false;   // only while when_reg (or memory: when_address, when_size) is from min to max, signed
    int when_reg = -1;
    uint32_t when_address = 0;
    int when_size = 4;
    int64_t min = INT64_MIN, max = INT64_MAX;
    uint32_t skip_to = 0;     // after the step, go on there (the program's address; 0: no)
    bool ret = false;         // ... or return from the function, eax as left, `pop` bytes of arguments off
    uint32_t pop = 0;
    int base = -1, when_base = -1;   // memory at this register (its number) plus `address` (an offset)
    std::string fn;           // a call: the game script's function
    std::string counter;      // a count: its name
    int script = -1;          // its mod's game script (game_scripts()'s), -1 none
    int find_at = -1, find_skip = -1;   // `at` / `skip_to` a [[find]]'s (find_specs()'s number)
    bool when_setting = false;          // its when is a setting's value (hook_when_value(i)), min to max
};
std::vector<HookSpec> hook_specs();
// The mods' game scripts (game_script = "...": Lua in the game's own process, the PC games), their
// order is their number (HookSpec::script); the file's path, and what the mod's requires lists
struct GameScript {
    std::string mod, folder, file;
    std::vector<std::string> needs;
};
std::vector<GameScript> game_scripts();
// The i-th's operand now: its setting's value times its scale, rounded (or its value)
int64_t hook_operand(size_t i);
// ... its when's setting's value now (when_setting)
int64_t hook_when_value(size_t i);
// The i-th (a count) has run n times in all so far: its counter moves on by what's new
void hook_counted(size_t i, uint64_t n);

void report();   // the counters and settings, in the log (at exit)
void clear();    // every mod forgotten (the tests; a core's hooks stay)

}  // namespace hk::mods
