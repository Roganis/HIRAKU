// SPDX-License-Identifier: GPL-3.0-or-later
// Mods' scripts: Lua states, the sandbox, the hk table, the callbacks and what they draw
// (host/modscript.h; docs/MODS.md, "Scripts").
#include "host/modscript.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>

#include "core/prof.h"
#include "host/calltimes.h"
#include "host/macro.h"
#include "host/messages.h"
#include "host/mods.h"
#include "menu/font.h"
#include "shell/screens.h"
#include "shell/gamewords.h"
#include "shell/mixlevel.h"
#include "shell/core.h"

// (Lua compiled as C++: cmake/lua.cmake)
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

namespace hk::modscript {

namespace {

constexpr int kStep = 1000;              // the count hook's step (instructions)
constexpr size_t kPieces = 4096;         // pieces a layer may have a frame
constexpr size_t kPiecePixels = 1u << 22;   // a text's or a line's picture, at most
constexpr double kSlowMs = 1.0;          // a callback this long has a line in the log ("a slow callback")
constexpr int kSlowLines = 20;           // ... the first so many, then a count at exit

// What a kind of callback took (on_frame, ..., a hook's function): its times, and the bytes its Lua
// asked for (the collector's work follows them)
struct Timed {
    std::string name;   // "on_frame", or the hook's function's name
    CallTimes t;
    uint64_t bytes = 0;
    uint32_t places = 0;   // a hook function's: the [[hook]]s that call it
};
enum Kind { ON_FRAME, ON_INPUT, DRAW_GAME, DRAW_WINDOW, ON_MESSAGE, NKIND };
const char *const KIND_NAMES[NKIND] = {"on_frame", "on_input", "draw_game", "draw_window", "on_message"};

struct Script {
    std::string mod, folder, file, chunk;   // chunk: the file's name in messages (folder/mod.lua)
    lua_State *L = nullptr;
    bool alive = true;
    bool memory = false;           // requires "memory": hk.read*/write*
    bool volume = false;           // requires "volume": hk.volume, hk.level
    bool files = false;            // requires "files": hk.file
    bool press = false;            // requires "press": hk.press
    double volume_db = 0;          // hk.volume's: this script's adjustment (0 once it's stopped)
    double part_db[mixlevel::kParts] = {0, 0};   // ... and of each part of the sound (hk.volume(db, "music"/"se"))
    std::string dir;               // the mod's folder (hk.file)
    bool big = false;              // core().mem()'s byte order
    std::unordered_map<std::string, int> regs;   // the core's registers by name (a hook's call)
    int on_frame = 0, on_input = 0, draw_game = 0, draw_window = 0, on_message = 0;   // references, 0 none
    std::vector<std::pair<std::string, std::string>> listens;   // the message sources it gets (source, channel)
    int areas_ref[2] = {0, 0};          // w.areas as last made (game, window), and for what
    uint64_t areas_key[2] = {0, 0};
    int regs_ref = 0, game_ref = 0, window_ref = 0;
    uint32_t *hook_regs = nullptr;   // while a hook's call runs
    const char *in = "";             // the callback running, for messages
    bool drawing = false;            // in draw_game/draw_window: nothing but drawing
    int64_t budget = 0, left = 0;    // instructions: this callback's, left of it
    bool over_budget = false, over_memory = false;
    size_t used = 0, peak = 0;
    uint64_t calls = 0;
    int64_t most = 0;                // the most instructions one callback took
    std::string stopped;             // why the script was stopped
    // the callbacks' times (CallTimes: prof::ticks() around each call; never seen by the script)
    Timed kinds[NKIND];
    std::vector<Timed> hooks;                           // each hook function's, by its name
    std::vector<std::pair<int, size_t>> hook_refs;      // a hook's reference: its place in hooks
    uint64_t asked = 0;              // bytes its Lua asked for, run-long (alloc)
    CallTimes gc;                    // HK_MOD_GC=frame: the collector's step after each frame's callbacks
    uint64_t gc_asked = 0;           // ... asked at the last step
    bool refused = false;            // HK_MOD_GC=frame: the cap refused the last allocation (Lua collects and asks again)
    bool closing = false;            // its state being closed: hk does nothing (finalizers, __gc)

    Script() = default;
    Script(const Script &) = delete;
    Script &operator=(const Script &) = delete;
    ~Script();   // its state closed (clear(), and at exit: g_scripts' own end)
};

std::deque<Script> g_scripts;   // (a deque: the Lua states' extra space points at them)
const uint8_t (*g_font)[8] = nullptr;
std::function<void(const std::vector<std::string> &)> g_notice;
std::vector<Piece> g_game, g_window;
int g_view[6] = {0, 0, 0, 0, 0, 0};   // x, y, w, h, ww, wh
std::vector<uint32_t> g_frame_copy, g_between_copy;
uint64_t g_compose_n = 0, g_compose_ticks = 0;   // game-layer pictures composed, and their time (prof::ticks)
std::vector<FontSource> g_fonts;   // :font_text's fonts, in order (set_fonts)
std::vector<Area> g_areas;         // the game's overlay areas (set_areas)
uint64_t g_areas_gen = 1;          // ... changed: each script's w.areas made again
bool g_wants_messages = false;     // a script listens to a message source
hk::screens::Follow g_follow;      // the game's screens (set_screens), followed once a frame

// Texts drawn, kept as pictures while they are drawn again frame after frame (a panel's rows): the
// same text, colour and scale is the same picture, made once (and the same pixels for the window's
// kept textures, host/window.cpp). Those not drawn this frame or the last are let go
uint64_t fnv(uint64_t h, const void *p, size_t n) {
    const auto *b = static_cast<const uint8_t *>(p);
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001b3ull;
    return h;
}
constexpr uint64_t kFnv = 0xcbf29ce484222325ull;
struct KeptText {
    std::string glyphs;
    uint32_t colour = 0;
    int scale = 0;
    std::shared_ptr<const std::vector<uint32_t>> px;
    uint64_t used = 0;   // the frame (g_gen) it was last drawn in
};
std::unordered_map<uint64_t, KeptText> g_texts;
uint64_t g_gen = 0;

// on_input: the controls given since the last frame, each an edge
struct Event {
    std::string name;
    bool down;
    double time;
};
std::mutex g_input_lock;
std::vector<Event> g_events;
std::unordered_map<std::string, bool> g_down;   // each control's last state
bool g_wants_input = false;                     // a script has on_input (set at load)
uint64_t g_dropped = 0;

// The callbacks' time, all scripts (the window's slow-frame lines: host/window.cpp), and the slow ones
uint64_t g_ticks = 0;
uint64_t g_slow_more = 0;
int g_slow_said = 0;
// HK_MOD_GC=frame: each script's collector stopped, and run a step after each frame's callbacks (timed,
// on the work its allocations owe, as it would have run inside them): what the collector costs, said
// apart from the callbacks' own time. Changes when finalizers (__gc) run (still at the same points every
// run); otherwise the collector runs inside the callbacks as Lua has it, its time in theirs
const bool g_gc_frame = [] {
    const char *e = getenv("HK_MOD_GC");
    return e && strcmp(e, "frame") == 0;
}();
// prof::ticks() to ns, measured again now and then (ns_per_tick reads the clock each time)
double tick_ns() {
    static double r = 0;
    static unsigned n = 0;
    if ((n++ & 4095) == 0) r = prof::ns_per_tick();
    return r;
}

Script &of(lua_State *L) { return **static_cast<Script **>(lua_getextraspace(L)); }
// ... for hk's functions: an error while the state is being closed (a __gc finalizer then: at exit
// the machine and the mods' settings may be gone already)
Script &live(lua_State *L) {
    Script &s = of(L);
    if (s.closing) luaL_error(L, "the script is being closed");
    return s;
}

void *alloc(void *ud, void *ptr, size_t osize, size_t nsize) {
    Script &s = *static_cast<Script *>(ud);
    const size_t old = ptr ? osize : 0;
    if (nsize == 0) {
        free(ptr);
        s.used -= old;
        return nullptr;
    }
    if (nsize > old && s.used - old + nsize > kMemory) {
        // (HK_MOD_GC=frame: the collector stopped, so Lua's own full collection on a refusal, and its
        // second asking, decide: over only when that's refused too)
        if (!g_gc_frame || s.refused) s.over_memory = true;
        s.refused = true;
        return nullptr;
    }
    void *p = realloc(ptr, nsize);
    if (p) {
        s.used = s.used - old + nsize;
        s.peak = std::max(s.peak, s.used);
        if (nsize > old) s.asked += nsize - old;
        s.refused = false;
    }
    return p;
}

void count_hook(lua_State *L, lua_Debug *) {
    Script &s = of(L);
    s.left -= kStep;
    if (s.left < 0) {
        s.over_budget = true;
        lua_sethook(L, count_hook, LUA_MASKCOUNT, 1);   // (a pcall in the script that caught it: again at once)
        luaL_error(L, "over its budget of %d instructions", (int)s.budget);
    }
}

void say(Script &s, const std::string &line) {
    fprintf(stderr, "mods: %s: %s\n", s.mod.c_str(), line.c_str());
    if (g_notice) g_notice({s.mod, line.substr(0, 60)});
}

// The script's Lua state closed and freed: whatever it holds, through alloc (which frees whatever
// the cap), its finalizers run with hk refused and a budget of their own
void close_state(Script &s) {
    if (!s.L) return;
    s.closing = true;
    s.budget = s.left = kBudget;
    s.over_budget = false;
    lua_sethook(s.L, count_hook, LUA_MASKCOUNT, kStep);
    lua_close(s.L);
    s.L = nullptr;
}

// the scripts' adjustments summed, for the window's volume stage (shell/mixlevel.h); a stopped
// script's counts no more
void volume_again() {
    double sum = 0, parts[mixlevel::kParts] = {0, 0};
    for (const Script &x : g_scripts)
        if (x.alive) {
            sum += x.volume_db;
            for (int p = 0; p < mixlevel::kParts; p++) parts[p] += x.part_db[p];
        }
    mixlevel::set_adjust(sum);
    for (int p = 0; p < mixlevel::kParts; p++) mixlevel::set_part((mixlevel::Part)p, parts[p]);
}

void stop(Script &s, const std::string &why) {
    if (!s.alive) return;
    s.volume_db = 0;
    for (double &d : s.part_db) d = 0;
    s.alive = false;
    volume_again();
    s.stopped = why + " (in " + s.in + ")";
    fprintf(stderr, "mods: %s: its script is stopped, the game goes on: %s\n", s.mod.c_str(), s.stopped.c_str());
    if (g_notice) g_notice({s.mod, "Its script stopped: see the log"});
    close_state(s);
}

// A callback's time, into `t` (and a line when it is slow)
void timed(Script &s, Timed &t, uint64_t ticks, uint64_t asked) {
    g_ticks += ticks;
    const double ns = (double)ticks * tick_ns();
    t.t.add(ns);
    t.bytes += asked;
    if (ns >= kSlowMs * 1e6) {
        if (g_slow_said < kSlowLines)
            fprintf(stderr, "mods: %s: a slow callback: %s took %.2f ms (frame %llu)%s\n", s.mod.c_str(), t.name.c_str(), ns / 1e6,
                    (unsigned long long)core().frame_count(), ++g_slow_said == kSlowLines ? "; no more of these lines, a count at exit" : "");
        else g_slow_more++;
    }
}

// The function on the stack with the nargs values above it, in a protected call with `budget`
// instructions, its time into `t` (none: the file's first run). false, with why: it failed (an
// error, over its budget or its memory)
bool protected_call(Script &s, int nargs, const char *what, int64_t budget, std::string &why, Timed *t = nullptr) {
    lua_State *L = s.L;
    s.in = what;
    s.budget = s.left = budget;
    s.over_budget = s.over_memory = false;
    lua_sethook(L, count_hook, LUA_MASKCOUNT, kStep);
    const uint64_t asked0 = s.asked, t0 = prof::ticks();
    const int status = lua_pcall(L, nargs, 0, 0);
    if (t) timed(s, *t, prof::ticks() - t0, s.asked - asked0);
    s.calls++;
    s.most = std::max(s.most, budget - s.left);
    if (status == LUA_OK && !s.over_budget && !s.over_memory) return true;
    why = status != LUA_OK && lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "an error";
    if (s.over_budget) why = "over its budget of " + std::to_string(budget) + " instructions";
    else if (s.over_memory) why = "over its memory, " + std::to_string(kMemory >> 20) + " MB";
    if (status != LUA_OK) lua_pop(L, 1);
    return false;
}
// ... a callback: the script stopped if it fails
bool call(Script &s, int nargs, const char *what, int64_t budget, Timed &t) {
    std::string why;
    if (protected_call(s, nargs, what, budget, why, &t)) return true;
    stop(s, why);
    return false;
}

// ---- the sandbox --------------------------------------------------------------------------------

int l_print(lua_State *L) {
    Script &s = of(L);
    std::string line;
    for (int i = 1, n = lua_gettop(L); i <= n; i++) {
        size_t len;
        const char *t = luaL_tolstring(L, i, &len);
        line += (i > 1 ? "\t" : "") + std::string(t, len);
        lua_pop(L, 1);
    }
    fprintf(stderr, "mods: %s: %s\n", s.mod.c_str(), line.c_str());
    return 0;
}

int l_collectgarbage(lua_State *L) {
    const char *opt = luaL_optstring(L, 1, "");
    if (strcmp(opt, "count") != 0) return luaL_error(L, "collectgarbage: only \"count\" in a mod's script");
    const int k = lua_gc(L, LUA_GCCOUNT, 0), b = lua_gc(L, LUA_GCCOUNTB, 0);
    lua_pushnumber(L, (lua_Number)k + (lua_Number)b / 1024);
    return 1;
}

// load(chunk [, name [, mode [, env]]]): text only (no precompiled chunks)
int l_load(lua_State *L) {
    const int n = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushvalue(L, 1);
    if (n >= 2) lua_pushvalue(L, 2);
    else lua_pushnil(L);
    lua_pushliteral(L, "t");
    int args = 3;
    if (n >= 4) lua_pushvalue(L, 4), args++;
    lua_call(L, args, LUA_MULTRET);
    return lua_gettop(L) - n;
}

// math.randomseed(x [, y]): with a seed only (none would be the clock's)
int l_randomseed(lua_State *L) {
    luaL_checkinteger(L, 1);
    const int n = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, n, LUA_MULTRET);
    return lua_gettop(L);
}

// ---- hk -----------------------------------------------------------------------------------------

// The PC games' shared store with their game scripts (set_shared): hk.shared.get/set by the mod's
// folder and the name
std::function<bool(const std::string &, int64_t &)> g_shared_get;
std::function<bool(const std::string &, int64_t)> g_shared_set;
int l_shared_get(lua_State *L) {
    Script &s = live(L);
    int64_t v = 0;
    if (g_shared_get && g_shared_get(s.folder + "/" + luaL_checkstring(L, 1), v)) lua_pushinteger(L, (lua_Integer)v);
    else lua_pushnil(L);
    return 1;
}
int l_shared_set(lua_State *L) {
    Script &s = live(L);
    const std::string key = s.folder + "/" + luaL_checkstring(L, 1);
    const lua_Integer v = luaL_checkinteger(L, 2);
    if (s.drawing) return luaL_error(L, "hk.shared.set: not while drawing");
    if (!g_shared_set || !g_shared_set(key, (int64_t)v)) return luaL_error(L, "hk.shared.set: the store is full");
    return 0;
}

void need_memory(lua_State *L, Script &s, const char *fn) {
    if (!s.memory) luaL_error(L, "hk.%s: the mod's requires doesn't list \"memory\"", fn);
}

int read_n(lua_State *L, int size, const char *fn) {
    Script &s = live(L);
    need_memory(L, s, fn);
    const uint32_t a = (uint32_t)luaL_checkinteger(L, 1);
    const bool sign = lua_toboolean(L, 2);
    const uint8_t *m = core().mem(a, (uint32_t)size);
    if (!m) {
        lua_pushnil(L);
        return 1;
    }
    uint32_t v = 0;
    for (int i = 0; i < size; i++) v |= (uint32_t)m[i] << (8 * (s.big ? size - 1 - i : i));
    lua_pushinteger(L, sign ? (size == 1 ? (lua_Integer)(int8_t)v : size == 2 ? (lua_Integer)(int16_t)v : (lua_Integer)(int32_t)v) : (lua_Integer)v);
    return 1;
}
int write_n(lua_State *L, int size, const char *fn) {
    Script &s = live(L);
    need_memory(L, s, fn);
    if (s.drawing) return luaL_error(L, "hk.%s: not while drawing (draw_game, draw_window only draw)", fn);
    const uint32_t a = (uint32_t)luaL_checkinteger(L, 1);
    const uint32_t v = (uint32_t)luaL_checkinteger(L, 2);
    auto *m = const_cast<uint8_t *>(core().mem(a, (uint32_t)size));
    if (!m) {
        lua_pushboolean(L, 0);
        return 1;
    }
    for (int i = 0; i < size; i++) m[i] = (uint8_t)(v >> (8 * (s.big ? size - 1 - i : i)));
    core().code_changed(a, (uint32_t)size);
    lua_pushboolean(L, 1);
    return 1;
}
int l_read8(lua_State *L) { return read_n(L, 1, "read8"); }
int l_read16(lua_State *L) { return read_n(L, 2, "read16"); }
int l_read32(lua_State *L) { return read_n(L, 4, "read32"); }
int l_write8(lua_State *L) { return write_n(L, 1, "write8"); }
int l_write16(lua_State *L) { return write_n(L, 2, "write16"); }
int l_write32(lua_State *L) { return write_n(L, 4, "write32"); }

int l_setting(lua_State *L) {
    Script &s = live(L);
    const char *name = luaL_checkstring(L, 1);
    if (std::string text; mods::setting_text(s.folder, name, text)) {   // (kind = "text": its line)
        lua_pushlstring(L, text.data(), text.size());
        return 1;
    }
    int64_t v;
    if (!mods::setting_value(s.folder, name, v)) return luaL_error(L, "hk.setting: the mod has no [[setting]] '%s'", name);
    lua_pushinteger(L, (lua_Integer)v);
    return 1;
}
int l_set_setting(lua_State *L) {
    Script &s = live(L);
    if (s.drawing) return luaL_error(L, "hk.set_setting: not while drawing");
    const char *name = luaL_checkstring(L, 1);
    if (std::string text; mods::setting_text(s.folder, name, text))
        return luaL_error(L, "hk.set_setting: '%s' is a text setting: the player sets it (the launcher's mod settings)", name);
    const lua_Integer v = luaL_checkinteger(L, 2);
    int64_t now;
    if (!mods::set_setting(s.folder, name, v, now)) return luaL_error(L, "hk.set_setting: the mod has no [[setting]] '%s'", name);
    lua_pushinteger(L, (lua_Integer)now);
    return 1;
}
int l_counter(lua_State *L) {
    Script &s = live(L);
    lua_pushinteger(L, (lua_Integer)mods::counter_value(s.folder, luaL_checkstring(L, 1)));
    return 1;
}
int l_frame(lua_State *L) {
    live(L);
    lua_pushinteger(L, (lua_Integer)core().frame_count());
    return 1;
}
int l_time(lua_State *L) {
    live(L);
    lua_pushnumber(L, core().seconds());
    return 1;
}
int l_log(lua_State *L) {
    Script &s = live(L);
    fprintf(stderr, "mods: %s: %s\n", s.mod.c_str(), luaL_checkstring(L, 1));
    return 0;
}
int l_notice(lua_State *L) {
    Script &s = live(L);
    say(s, luaL_checkstring(L, 1));
    return 0;
}
int byte_of(lua_State *L, int i) {
    const lua_Integer v = luaL_checkinteger(L, i);
    luaL_argcheck(L, v >= 0 && v <= 255, i, "0 to 255");
    return (int)v;
}
// hk.has(name): this core and build have that capability (mods::capabilities(): what `requires` may list)
int l_has(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    const std::vector<std::string> have = mods::capabilities();
    lua_pushboolean(L, std::find(have.begin(), have.end(), name) != have.end());
    return 1;
}
// ---- the game's volume, its words, the mod's files ----------------------------------------------

// hk.volume(db): this mod's adjustment of the game's output level, in dB (-24..+6; summed with the
// other mods'), ramped by the window; its adjustment back (hk.volume() without one: as it is).
// hk.volume(db, part) / hk.volume(nil, part): the same for a part of the game's sound, "music" or "se",
// on a core that has them ("volume-parts", hk.has): applied in the core's own mix (shell/mixlevel.h)
int l_volume(lua_State *L) {
    Script &s = live(L);
    if (!s.volume) return luaL_error(L, "hk.volume: the mod's requires doesn't list \"volume\"");
    if (!lua_isnoneornil(L, 2)) {
        const char *name = luaL_checkstring(L, 2);
        int p = 0;
        while (p < mixlevel::kParts && strcmp(name, mixlevel::kPartNames[p]) != 0) p++;
        if (p == mixlevel::kParts) return luaL_error(L, "hk.volume: no part '%s' (the parts: \"music\", \"se\")", name);
        const std::vector<std::string> have = mods::capabilities();
        if (std::find(have.begin(), have.end(), "volume-parts") == have.end())
            return luaL_error(L, "hk.volume: this core can't set a part of the sound apart (hk.has(\"volume-parts\") says whether it can)");
        if (!lua_isnoneornil(L, 1)) {
            const lua_Number db = luaL_checknumber(L, 1);
            luaL_argcheck(L, std::isfinite(db), 1, "a number of dB");
            s.part_db[p] = std::clamp<double>(db, mixlevel::kMin, mixlevel::kMax);
            volume_again();
        }
        lua_pushnumber(L, s.part_db[p]);
        return 1;
    }
    if (!lua_isnoneornil(L, 1)) {
        const lua_Number db = luaL_checknumber(L, 1);
        luaL_argcheck(L, std::isfinite(db), 1, "a number of dB");
        s.volume_db = std::clamp<double>(db, mixlevel::kMin, mixlevel::kMax);
        volume_again();
    }
    lua_pushnumber(L, s.volume_db);
    return 1;
}
// hk.level(): the game's own mix since the last call, before any volume: its peak and its mean
// level (RMS) in dBFS, the seconds it covers, and the samples the clamp held at full scale after the
// volumes; nil the first time (the measuring starts then) and when nothing came
int l_level(lua_State *L) {
    Script &s = live(L);
    if (!s.volume) return luaL_error(L, "hk.level: the mod's requires doesn't list \"volume\"");
    if (!mixlevel::g_metering.exchange(true)) {
        mixlevel::take();
        lua_pushnil(L);
        return 1;
    }
    const mixlevel::Measure m = mixlevel::take();
    if (!m.samples) {
        lua_pushnil(L);
        return 1;
    }
    auto db = [](double v) { return v > 0 ? 20.0 * std::log10(v) : -200.0; };
    lua_pushnumber(L, db(m.peak));
    lua_pushnumber(L, db(std::sqrt(m.sum_squares / (double)m.samples)));
    lua_pushnumber(L, (double)m.samples / 2.0 / std::max(1, core().audio_rate()));
    lua_pushinteger(L, (lua_Integer)m.clipped);
    return 4;
}
// hk.word(name): a word the game's game.toml shows its mods ([[word]]: "song", "cursor_song"...),
// now; nil when the game has none of that name or it can't be read now
std::vector<gamewords::Word> g_words;
int l_word(lua_State *L) {
    live(L);
    const char *name = luaL_checkstring(L, 1);
    for (const gamewords::Word &w : g_words) {
        if (w.name != name) continue;
        const uint8_t *m = core().mem(w.address, (uint32_t)w.size);
        if (!m) break;
        const bool big = core().mod_big_endian();
        uint32_t v = 0;
        for (int i = 0; i < w.size; i++) v |= (uint32_t)m[i] << (8 * (big ? w.size - 1 - i : i));
        v &= w.mask;
        if (v > w.max) break;   // (something else for a moment: none)
        lua_pushinteger(L, (lua_Integer)v);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}
// hk.file(name): a text file of the mod's: the player's (mods::data_dir: beside its settings), else
// the mod's own folder's; nil when neither has it, or it isn't text. A plain name (letters, digits,
// _ - and .), 256 KB at most
constexpr size_t kFileMost = 256u << 10;
int l_file(lua_State *L) {
    Script &s = live(L);
    if (!s.files) return luaL_error(L, "hk.file: the mod's requires doesn't list \"files\"");
    const std::string name = luaL_checkstring(L, 1);
    bool ok = !name.empty() && name.size() <= 64 && name[0] != '.' && name.find("..") == std::string::npos;
    for (char c : name) ok &= std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.';
    if (!ok) return luaL_error(L, "hk.file: '%s' isn't a plain file name (letters, digits, _ - and .)", name.c_str());
    for (const std::string &dir : {mods::data_dir(s.folder), s.dir}) {
        if (dir.empty()) continue;
        const std::string path = dir + "/" + name;
        std::ifstream f(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
        if (!f) continue;
        std::string text(kFileMost + 1, '\0');
        f.read(text.data(), (std::streamsize)text.size());
        text.resize((size_t)f.gcount());
        if (text.size() > kFileMost || text.find('\0') != std::string::npos) {
            fprintf(stderr, "mods: %s: hk.file: %s is over %zu KB or not text: not read\n", s.mod.c_str(), path.c_str(), kFileMost >> 10);
            break;
        }
        lua_pushlstring(L, text.data(), text.size());
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

// hk.press(name [, frames]): one of the game's controls (its name in the cabinet's table: "Coin 1")
// pressed for `frames` frames (1-600, default 8) and let go, as a macro's press (host/macro.h: from
// the next frame, after a macro or press already going, at least 16 frames apart). Requires "press"
int l_press(lua_State *L) {
    Script &s = live(L);
    if (!s.press) return luaL_error(L, "hk.press: the mod's requires doesn't list \"press\"");
    if (s.drawing) return luaL_error(L, "hk.press: not while drawing");
    size_t n = 0;
    const char *name = luaL_checklstring(L, 1, &n);
    bool ok = n >= 1 && n <= 64;
    for (size_t i = 0; i < n; i++) ok &= name[i] >= 0x20 && name[i] < 0x7f && name[i] != '"';
    luaL_argcheck(L, ok, 1, "a control's name (1-64 plain characters, no quote)");
    const lua_Integer frames = luaL_optinteger(L, 2, 8);
    luaL_argcheck(L, frames >= 1 && frames <= 600, 2, "1 to 600 frames");
    const bool queued = macro::post(s.mod + ": " + name, "press \"" + std::string(name, n) + "\" " + std::to_string(frames));
    lua_pushboolean(L, queued);
    return 1;
}
// hk.controls_read(): how many times the game has read its controls since it started (Core::
// controls_read: a PC game's board polls), 0 before its first; nil where the core can't tell
int l_controls_read(lua_State *L) {
    live(L);
    const int64_t n = core().controls_read();
    if (n < 0) lua_pushnil(L);
    else lua_pushinteger(L, (lua_Integer)n);
    return 1;
}

// hk.screen(): the game's screen now (its game.toml's [[screen]]s), nil when none is known
int l_screen(lua_State *L) {
    live(L);
    const std::string &n = g_follow.name();
    if (n.empty()) lua_pushnil(L);
    else lua_pushlstring(L, n.data(), n.size());
    return 1;
}
int l_rgb(lua_State *L) {
    const int r = byte_of(L, 1), g = byte_of(L, 2), b = byte_of(L, 3), a = lua_isnoneornil(L, 4) ? 255 : byte_of(L, 4);
    lua_pushinteger(L, (lua_Integer)((uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b));
    return 1;
}

// a hook's registers: regs.r3, regs.lr = ... (the core's names)
int regs_index(lua_State *L) {
    Script &s = live(L);
    const char *name = luaL_checkstring(L, 2);
    if (!s.hook_regs) return luaL_error(L, "the registers are a hook's, while its call runs");
    auto it = s.regs.find(name);
    if (it == s.regs.end()) return luaL_error(L, "no register '%s' on this machine", name);
    lua_pushinteger(L, (lua_Integer)s.hook_regs[it->second]);
    return 1;
}
int regs_newindex(lua_State *L) {
    Script &s = live(L);
    const char *name = luaL_checkstring(L, 2);
    if (!s.hook_regs) return luaL_error(L, "the registers are a hook's, while its call runs");
    auto it = s.regs.find(name);
    if (it == s.regs.end()) return luaL_error(L, "no register '%s' on this machine", name);
    s.hook_regs[it->second] = (uint32_t)luaL_checkinteger(L, 3);
    return 0;
}

// ---- drawing ------------------------------------------------------------------------------------

int coord(lua_State *L, int i) {
    const lua_Number v = luaL_checknumber(L, i);
    return (int)std::clamp<lua_Number>(std::floor(v), -1e6, 1e6);
}
uint32_t colour(lua_State *L, int i) {
    const lua_Integer c = luaL_checkinteger(L, i);
    luaL_argcheck(L, c >= 0 && c <= 0xffffffffll, i, "a colour: 0xRRGGBB, 0xAARRGGBB or hk.rgb(...)");
    const uint32_t v = (uint32_t)c;
    return v <= 0xffffff ? 0xff000000u | v : v;   // (no alpha given: opaque)
}
// the layer a drawing method is for (its upvalue), and its first argument past the object
std::vector<Piece> &layer(lua_State *L, int &base) {
    Script &s = live(L);
    if (!s.drawing) luaL_error(L, "drawing is for draw_game and draw_window");
    base = lua_istable(L, 1) ? 2 : 1;   // (g:rect(...) or g.rect(...))
    std::vector<Piece> &out = lua_tointeger(L, lua_upvalueindex(1)) ? g_window : g_game;
    if (out.size() >= kPieces) luaL_error(L, "more than %d drawings a frame", (int)kPieces);
    return out;
}
void rect_piece(std::vector<Piece> &out, int x, int y, int w, int h, uint32_t c) {
    if (w <= 0 || h <= 0 || !(c >> 24)) return;
    Piece p;
    p.x = x, p.y = y, p.dw = w, p.dh = h, p.w = p.h = 1;
    p.px = std::make_shared<const std::vector<uint32_t>>(1, c);
    p.key = fnv(fnv(kFnv, "rect", 4), &c, 4);
    out.push_back(std::move(p));
}
int d_rect(lua_State *L) {
    int b;
    std::vector<Piece> &out = layer(L, b);
    rect_piece(out, coord(L, b), coord(L, b + 1), coord(L, b + 2), coord(L, b + 3), colour(L, b + 4));
    return 0;
}
int d_box(lua_State *L) {
    int b;
    std::vector<Piece> &out = layer(L, b);
    const int x = coord(L, b), y = coord(L, b + 1), w = coord(L, b + 2), h = coord(L, b + 3);
    const uint32_t c = colour(L, b + 4);
    const int t = std::clamp((int)luaL_optinteger(L, b + 5, 1), 1, 64);
    if (w <= 0 || h <= 0) return 0;
    if (w <= 2 * t || h <= 2 * t) {
        rect_piece(out, x, y, w, h, c);
        return 0;
    }
    rect_piece(out, x, y, w, t, c);
    rect_piece(out, x, y + h - t, w, t, c);
    rect_piece(out, x, y + t, t, h - 2 * t, c);
    rect_piece(out, x + w - t, y + t, t, h - 2 * t, c);
    return 0;
}
int d_line(lua_State *L) {
    int b;
    std::vector<Piece> &out = layer(L, b);
    int x0 = coord(L, b), y0 = coord(L, b + 1), x1 = coord(L, b + 2), y1 = coord(L, b + 3);
    const uint32_t c = colour(L, b + 4);
    const int t = std::clamp((int)luaL_optinteger(L, b + 5, 1), 1, 64);
    if (y0 == y1 || x0 == x1) {   // across or down: a rectangle
        rect_piece(out, std::min(x0, x1), std::min(y0, y1), std::abs(x1 - x0) + t, std::abs(y1 - y0) + t, c);
        return 0;
    }
    Piece p;
    p.x = std::min(x0, x1), p.y = std::min(y0, y1);
    p.w = p.dw = std::abs(x1 - x0) + t, p.h = p.dh = std::abs(y1 - y0) + t;
    if ((size_t)p.w * (size_t)p.h > kPiecePixels) return luaL_error(L, "a line too long to draw");
    auto px = std::make_shared<std::vector<uint32_t>>((size_t)p.w * p.h, 0);
    const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    for (int err = dx + dy;;) {   // Bresenham's, a t x t square at each point
        for (int j = 0; j < t; j++)
            for (int i = 0; i < t; i++) (*px)[(size_t)(y0 - p.y + j) * p.w + (x0 - p.x + i)] = c;
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) err += dy, x0 += sx;
        if (e2 <= dx) err += dx, y0 += sy;
    }
    p.key = fnv(fnv(fnv(kFnv, "line", 4), &p.w, sizeof p.w), px->data(), px->size() * 4);
    p.px = std::move(px);
    out.push_back(std::move(p));
    return 0;
}
// a text's characters as the 8x8 font has them: ASCII, '?' for anything else (a UTF-8 sequence one)
std::string glyphs_of(const char *t, size_t n) {
    std::string out;
    for (size_t i = 0; i < n && out.size() < 256; i++) {
        const unsigned char c = (unsigned char)t[i];
        if (c >= 0x80 && c < 0xc0) continue;   // (the rest of a character)
        out += c >= 32 && c < 127 ? (char)c : '?';
    }
    return out;
}
int d_text(lua_State *L) {
    int b;
    std::vector<Piece> &out = layer(L, b);
    const int x = coord(L, b), y = coord(L, b + 1);
    size_t n;
    const char *t = luaL_checklstring(L, b + 2, &n);
    const uint32_t c = colour(L, b + 3);
    const int k = std::clamp((int)luaL_optinteger(L, b + 4, 1), 1, 16);
    const std::string g = glyphs_of(t, n);
    lua_pushinteger(L, (lua_Integer)(g.size() * 8 * k));
    if (g.empty() || !g_font || !(c >> 24)) return 1;
    Piece p;
    p.x = x, p.y = y, p.w = p.dw = (int)g.size() * 8 * k, p.h = p.dh = 8 * k;
    p.key = fnv(fnv(fnv(fnv(kFnv, "text", 4), &c, 4), &k, sizeof k), g.data(), g.size());
    KeptText &kept = g_texts[p.key];
    if (kept.px && kept.glyphs == g && kept.colour == c && kept.scale == k) {   // (drawn before: the same picture)
        kept.used = g_gen;
        p.px = kept.px;
        out.push_back(std::move(p));
        return 1;
    }
    auto px = std::make_shared<std::vector<uint32_t>>((size_t)p.w * p.h, 0);
    for (size_t i = 0; i < g.size(); i++) {
        const uint8_t *rows = g_font[(unsigned char)g[i] - 32];
        for (int gy = 0; gy < 8; gy++)
            for (int gx = 0; gx < 8; gx++)
                if (rows[gy] >> gx & 1)
                    for (int j = 0; j < k; j++)
                        for (int q = 0; q < k; q++) (*px)[(size_t)(gy * k + j) * p.w + (int)i * 8 * k + gx * k + q] = c;
    }
    p.px = px;
    if (!kept.px) kept = {g, c, k, px, g_gen};   // (another text with the same key, rarer than rare: not kept)
    else p.key = 0;
    out.push_back(std::move(p));
    return 1;
}
int d_text_width(lua_State *L) {
    const int b = lua_istable(L, 1) ? 2 : 1;
    size_t n;
    const char *t = luaL_checklstring(L, b, &n);
    const int k = std::clamp((int)luaL_optinteger(L, b + 1, 1), 1, 16);
    lua_pushinteger(L, (lua_Integer)(glyphs_of(t, n).size() * 8 * k));
    return 1;
}

// ---- text in any language (:font_text): the launcher's fonts (set_fonts) at any height -----------
// Each character from the first font that has it, its ink scaled from the font's line height to the
// one asked (the area under each pixel averaged; enlarged: between its four nearest); a character
// none has (an emoji...) a hollow box as wide as a narrow letter. No font at all: the 8x8 font.
constexpr int kMaxCodepoints = 512;   // characters a :font_text draws, at most
constexpr uint32_t kEllipsis = 0x2026;

struct Laid {
    hk::menu::Font::Ink ink;   // px null: none (a space) or the stand-in box (box true)
    double scale = 1;          // the ink's pixels to the height asked
    double advance = 0;        // at the height asked
    bool box = false;
};
// A character at height h: its ink and advance
Laid lay(uint32_t c, int h) {
    Laid l;
    for (const FontSource &f : g_fonts) {
        if (!f.font || !f.font->has(f.size) || !f.font->ink(f.size, c, l.ink)) continue;
        l.scale = (double)h / f.font->line(f.size);
        l.advance = l.ink.advance * l.scale;
        return l;
    }
    if (c == ' ' || c == 0x3000) {   // (a space no font had: a third of the height; the wide one, the height)
        l.advance = c == ' ' ? h / 3.0 : h;
        return l;
    }
    l.box = true;
    l.advance = h * 0.6;
    return l;
}
bool real_fonts() {
    for (const FontSource &f : g_fonts)
        if (f.font && f.font->has(f.size)) return true;
    return false;
}
// the 8x8 font's scale for height h (no real font)
int eight_scale(int h) { return std::clamp((h + 4) / 8, 1, 16); }

std::vector<uint32_t> points_of(const char *t, size_t n) {
    std::vector<uint32_t> cps = hk::menu::utf8_points(std::string(t, n));
    if (cps.size() > (size_t)kMaxCodepoints) cps.resize(kMaxCodepoints);
    return cps;
}
// a text's width at height h, in whole pixels (as drawn: the advances summed, then rounded up)
int width_of(const std::vector<uint32_t> &cps, int h) {
    if (!real_fonts()) return (int)cps.size() * 8 * eight_scale(h);
    double w = 0;
    for (uint32_t c : cps) w += lay(c, h).advance;
    return (int)std::ceil(w - 1e-9);
}
// the first characters that fit in `width` with an ellipsis after them (all when they fit as they are)
std::vector<uint32_t> fitted(std::vector<uint32_t> cps, int h, int width) {
    if (width_of(cps, h) <= width) return cps;
    const bool real = real_fonts();
    const double dots = real ? lay(kEllipsis, h).advance : 3.0 * 8 * eight_scale(h);
    std::vector<uint32_t> out;
    double w = 0;
    for (uint32_t c : cps) {
        const double a = real ? lay(c, h).advance : 8.0 * eight_scale(h);
        if (w + a + dots > width) break;
        out.push_back(c), w += a;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (real) out.push_back(kEllipsis);
    else out.insert(out.end(), {'.', '.', '.'});
    return out;
}
// the ink's coverage (0-255) of the target pixel's square [x0, x1) x [y0, y1) in ink pixels
int coverage(const hk::menu::Font::Ink &k, double x0, double x1, double y0, double y1, bool smaller) {
    if (!smaller) {   // enlarged: between the four nearest ink pixels, at the square's middle
        const double sx = (x0 + x1) / 2 - 0.5, sy = (y0 + y1) / 2 - 0.5;
        const int ix = (int)std::floor(sx), iy = (int)std::floor(sy);
        const double fx = sx - ix, fy = sy - iy;
        auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= k.w || y >= k.h ? 0.0 : (double)k.px[(size_t)y * k.w + x]; };
        const double v = (at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) + (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy;
        return (int)std::lround(v);
    }
    double sum = 0;
    const int ya = std::max(0, (int)std::floor(y0)), yb = std::min(k.h, (int)std::ceil(y1));
    const int xa = std::max(0, (int)std::floor(x0)), xb = std::min(k.w, (int)std::ceil(x1));
    for (int y = ya; y < yb; y++) {
        const double wy = std::min(y1, y + 1.0) - std::max(y0, (double)y);
        if (wy <= 0) continue;
        const uint8_t *row = k.px + (size_t)y * k.w;
        for (int x = xa; x < xb; x++) {
            const double wx = std::min(x1, x + 1.0) - std::max(x0, (double)x);
            if (wx > 0) sum += row[x] * wx * wy;
        }
    }
    return (int)std::lround(sum / ((x1 - x0) * (y1 - y0)));
}
// The text's picture at height h in colour c (argb, straight alpha): w x h
std::shared_ptr<std::vector<uint32_t>> font_picture(const std::vector<uint32_t> &cps, int h, uint32_t c, int &w) {
    w = width_of(cps, h);
    auto px = std::make_shared<std::vector<uint32_t>>((size_t)std::max(w, 1) * h, 0);
    if (w <= 0) return px;
    std::vector<uint8_t> a((size_t)w * h, 0);
    double pen = 0;
    for (uint32_t cp : cps) {
        const Laid l = lay(cp, h);
        if (l.box) {   // a character no font has: a hollow box
            const int bx = (int)std::lround(pen + l.advance * 0.15), bw = std::max(2, (int)std::lround(l.advance * 0.7));
            const int by = (int)std::lround(h * 0.2), bh = std::max(2, (int)std::lround(h * 0.65));
            const int t = std::max(1, h / 14);
            for (int y = by; y < by + bh && y < h; y++)
                for (int x = bx; x < bx + bw && x < w; x++)
                    if (y < by + t || y >= by + bh - t || x < bx + t || x >= bx + bw - t) a[(size_t)y * w + x] = 200;
        } else if (l.ink.px) {
            const double s = l.scale, gx = pen + l.ink.left * s, gy = l.ink.top * s;
            const int x0 = std::max(0, (int)std::floor(gx)), x1 = std::min(w, (int)std::ceil(gx + l.ink.w * s));
            const int y0 = std::max(0, (int)std::floor(gy)), y1 = std::min(h, (int)std::ceil(gy + l.ink.h * s));
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    const int v = coverage(l.ink, (x - gx) / s, (x + 1 - gx) / s, (y - gy) / s, (y + 1 - gy) / s, s < 1);
                    uint8_t &d = a[(size_t)y * w + x];
                    d = (uint8_t)std::min(255, d + v);
                }
        }
        pen += l.advance;
    }
    const uint32_t alpha = c >> 24, rgb = c & 0xffffff;
    for (size_t i = 0; i < a.size(); i++)
        if (a[i]) (*px)[i] = (uint32_t)((a[i] * alpha + 127) / 255) << 24 | rgb;
    return px;
}
// the 8x8 font's picture of a text (no real font): '?' for what isn't ASCII
std::shared_ptr<std::vector<uint32_t>> eight_picture(const std::vector<uint32_t> &cps, int h, uint32_t c, int &w, int &ph) {
    const int k = eight_scale(h);
    w = (int)cps.size() * 8 * k, ph = 8 * k;
    auto px = std::make_shared<std::vector<uint32_t>>((size_t)std::max(w, 1) * ph, 0);
    if (!g_font) return px;
    for (size_t i = 0; i < cps.size(); i++) {
        const uint32_t ch = cps[i] >= 32 && cps[i] < 127 ? cps[i] : '?';
        const uint8_t *rows = g_font[ch - 32];
        for (int gy = 0; gy < 8; gy++)
            for (int gx = 0; gx < 8; gx++)
                if (rows[gy] >> gx & 1)
                    for (int j = 0; j < k; j++)
                        for (int q = 0; q < k; q++) (*px)[(size_t)(gy * k + j) * w + (int)i * 8 * k + gx * k + q] = c;
    }
    return px;
}
int height_arg(lua_State *L, int i) { return std::clamp((int)luaL_optinteger(L, i, 16), 6, 128); }

// :font_text(x, y, text, colour [, height [, max_width]]): its width back
int d_font_text(lua_State *L) {
    int b;
    std::vector<Piece> &out = layer(L, b);
    const int x = coord(L, b), y = coord(L, b + 1);
    size_t n;
    const char *t = luaL_checklstring(L, b + 2, &n);
    const uint32_t c = colour(L, b + 3);
    const int h = height_arg(L, b + 4);
    std::vector<uint32_t> cps = points_of(t, n);
    if (!lua_isnoneornil(L, b + 5)) cps = fitted(std::move(cps), h, std::max(0, coord(L, b + 5)));
    const int width = width_of(cps, h);
    lua_pushinteger(L, width);
    if (cps.empty() || !(c >> 24) || width <= 0) return 1;
    const std::string key_text((const char *)cps.data(), cps.size() * 4);
    Piece p;
    p.x = x, p.y = y;
    p.key = fnv(fnv(fnv(fnv(kFnv, "ftext", 5), &c, 4), &h, sizeof h), key_text.data(), key_text.size());
    KeptText &kept = g_texts[p.key];
    if (kept.px && kept.glyphs == key_text && kept.colour == c && kept.scale == -h) {   // (drawn before: the same picture)
        kept.used = g_gen;
        p.px = kept.px;
        const bool real = real_fonts();
        p.w = p.dw = width;
        p.h = p.dh = real ? h : 8 * eight_scale(h);
        out.push_back(std::move(p));
        return 1;
    }
    int w = 0, ph = h;
    std::shared_ptr<std::vector<uint32_t>> px = real_fonts() ? font_picture(cps, h, c, w) : eight_picture(cps, h, c, w, ph);
    if ((size_t)w * ph > kPiecePixels) return luaL_error(L, "a text too large to draw");
    p.w = p.dw = w, p.h = p.dh = ph;
    p.px = px;
    if (!kept.px) kept = {key_text, c, -h, px, g_gen};   // (scale -h: a :font_text's, not a :text's)
    else p.key = 0;
    out.push_back(std::move(p));
    return 1;
}
// :font_width(text [, height])
int d_font_width(lua_State *L) {
    const int b = lua_istable(L, 1) ? 2 : 1;
    size_t n;
    const char *t = luaL_checklstring(L, b, &n);
    lua_pushinteger(L, width_of(points_of(t, n), height_arg(L, b + 1)));
    return 1;
}
void push_utf8(lua_State *L, const std::vector<uint32_t> &cps) {
    std::string s;
    for (uint32_t c : cps) {
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) s += (char)(0xc0 | c >> 6), s += (char)(0x80 | (c & 0x3f));
        else if (c < 0x10000) s += (char)(0xe0 | c >> 12), s += (char)(0x80 | (c >> 6 & 0x3f)), s += (char)(0x80 | (c & 0x3f));
        else s += (char)(0xf0 | c >> 18), s += (char)(0x80 | (c >> 12 & 0x3f)), s += (char)(0x80 | (c >> 6 & 0x3f)), s += (char)(0x80 | (c & 0x3f));
    }
    lua_pushlstring(L, s.data(), s.size());
}
// :font_wrap(text, height, width [, max_lines]): the text's lines, each `width` wide at most, broken
// after a space where the line has one, else between characters (Japanese, a long word); past
// max_lines (1-64, default 64) the last line ends with an ellipsis
int d_font_wrap(lua_State *L) {
    const int b = lua_istable(L, 1) ? 2 : 1;
    size_t n;
    const char *t = luaL_checklstring(L, b, &n);
    const int h = height_arg(L, b + 1), width = std::max(1, coord(L, b + 2));
    const int most = (int)std::clamp<lua_Integer>(luaL_optinteger(L, b + 3, 64), 1, 64);
    const std::vector<uint32_t> cps = points_of(t, n);
    std::vector<std::vector<uint32_t>> lines(1);
    bool cut = false;
    // (each character's advance once; a line's width their sum, as width_of rounds it)
    const bool real = real_fonts();
    auto adv = [&](uint32_t c) { return real ? lay(c, h).advance : 8.0 * eight_scale(h); };
    auto fits = [&](double w) { return (int)std::ceil(w - 1e-9) <= width; };
    double lw = 0;
    for (size_t i = 0; i < cps.size() && !cut; i++) {
        std::vector<uint32_t> &line = lines.back();
        if (line.empty() && cps[i] == ' ') continue;   // (no line starts with a space)
        line.push_back(cps[i]);
        lw += adv(cps[i]);
        if (line.size() == 1 || fits(lw)) continue;
        // over: back to after the line's last space, else this character starts the next line
        size_t sp = line.size() - 1;
        while (sp > 0 && line[sp - 1] != ' ') sp--;
        std::vector<uint32_t> next;
        if (sp > 0) next.assign(line.begin() + (ptrdiff_t)sp, line.end()), line.resize(sp);
        else next.push_back(line.back()), line.pop_back();
        while (!line.empty() && line.back() == ' ') line.pop_back();
        if ((int)lines.size() == most) cut = true;   // no room for another: the rest cut
        else {
            lw = 0;
            for (uint32_t c : next) lw += adv(c);
            lines.push_back(std::move(next));
        }
    }
    if (cut) {   // the last line with an ellipsis, as it fits
        std::vector<uint32_t> &last = lines.back();
        const std::vector<uint32_t> dots = real_fonts() ? std::vector<uint32_t>{kEllipsis} : std::vector<uint32_t>{'.', '.', '.'};
        auto with = [&] {
            std::vector<uint32_t> v = last;
            v.insert(v.end(), dots.begin(), dots.end());
            return v;
        };
        while (!last.empty() && (width_of(with(), h) > width || last.back() == ' ')) last.pop_back();
        last = with();
    }
    lua_createtable(L, (int)lines.size(), 0);
    int k = 0;
    for (const std::vector<uint32_t> &l : lines) {
        if (l.empty()) continue;
        push_utf8(L, l);
        lua_rawseti(L, -2, ++k);
    }
    return 1;
}

// the object a draw callback gets: its methods for `which` layer (0 game, 1 window)
int make_canvas(lua_State *L, int which) {
    lua_newtable(L);
    const luaL_Reg methods[] = {{"rect", d_rect}, {"box", d_box}, {"line", d_line}, {"text", d_text}, {"font_text", d_font_text}, {nullptr, nullptr}};
    for (const luaL_Reg *m = methods; m->name; m++) {
        lua_pushinteger(L, which);
        lua_pushcclosure(L, m->func, 1);
        lua_setfield(L, -2, m->name);
    }
    lua_pushcfunction(L, d_text_width);
    lua_setfield(L, -2, "text_width");
    lua_pushcfunction(L, d_font_width);
    lua_setfield(L, -2, "font_width");
    lua_pushcfunction(L, d_font_wrap);
    lua_setfield(L, -2, "font_wrap");
    return luaL_ref(L, LUA_REGISTRYINDEX);
}
void set_int(lua_State *L, const char *k, int v) {
    lua_pushinteger(L, v);
    lua_setfield(L, -2, k);
}

// The sandbox and hk, as the script's file first runs (in a protected call)
int open(lua_State *L) {
    Script &s = live(L);
    const luaL_Reg libs[] = {{LUA_GNAME, luaopen_base}, {LUA_STRLIBNAME, luaopen_string}, {LUA_TABLIBNAME, luaopen_table},
                             {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8}};
    for (const luaL_Reg &l : libs) {
        luaL_requiref(L, l.name, l.func, 1);
        lua_pop(L, 1);
    }
    for (const char *gone : {"dofile", "loadfile", "require"}) {
        lua_pushnil(L);
        lua_setglobal(L, gone);
    }
    lua_pushcfunction(L, l_print);
    lua_setglobal(L, "print");
    lua_pushcfunction(L, l_collectgarbage);
    lua_setglobal(L, "collectgarbage");
    lua_getglobal(L, "load");
    lua_pushcclosure(L, l_load, 1);
    lua_setglobal(L, "load");
    // math.random from a fixed seed; math.randomseed only with one
    lua_getglobal(L, "math");
    lua_getfield(L, -1, "randomseed");
    lua_pushvalue(L, -1);
    lua_pushinteger(L, 0x484b);
    lua_call(L, 1, 0);
    lua_pushcclosure(L, l_randomseed, 1);
    lua_setfield(L, -2, "randomseed");
    lua_pop(L, 1);
    // string.dump's chunks can't be loaded here: gone with them
    lua_getglobal(L, "string");
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);

    lua_newtable(L);
    const luaL_Reg hk[] = {{"read8", l_read8},   {"read16", l_read16},   {"read32", l_read32},           {"write8", l_write8},
                           {"write16", l_write16}, {"write32", l_write32}, {"setting", l_setting},     {"set_setting", l_set_setting},
                           {"counter", l_counter}, {"frame", l_frame},     {"time", l_time},           {"log", l_log},
                           {"notice", l_notice},   {"rgb", l_rgb},         {"has", l_has},             {"screen", l_screen},
                           {"volume", l_volume},   {"level", l_level},     {"word", l_word},           {"file", l_file},
                           {"press", l_press},     {"controls_read", l_controls_read},
                           {nullptr, nullptr}};
    luaL_setfuncs(L, hk, 0);
    lua_pushinteger(L, mods::API);
    lua_setfield(L, -2, "api");
    {   // the game's id ("iidx16"): a mod for every game tells them apart by it
        const std::string &g = mods::game();
        lua_pushlstring(L, g.data(), g.size());
        lua_setfield(L, -2, "game");
    }
    if (g_shared_get) {   // (the PC games: the store shared with the game scripts)
        lua_newtable(L);
        lua_pushcfunction(L, l_shared_get);
        lua_setfield(L, -2, "get");
        lua_pushcfunction(L, l_shared_set);
        lua_setfield(L, -2, "set");
        lua_setfield(L, -2, "shared");
    }
    lua_setglobal(L, "hk");

    // a hook's registers: one object, its registers those of the call running
    lua_newuserdatauv(L, 1, 0);
    lua_newtable(L);
    lua_pushcfunction(L, regs_index);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, regs_newindex);
    lua_setfield(L, -2, "__newindex");
    lua_pushliteral(L, "registers");
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    s.regs_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    s.game_ref = make_canvas(L, 0);
    s.window_ref = make_canvas(L, 1);

    // the file, as text
    const std::string *text = static_cast<const std::string *>(lua_touserdata(L, 1));
    if (luaL_loadbufferx(L, text->data(), text->size(), ("@" + s.chunk).c_str(), "t") != LUA_OK) return lua_error(L);
    lua_call(L, 0, 0);
    return 0;
}

int global_function(lua_State *L, const char *name) {
    lua_getglobal(L, name);
    if (lua_type(L, -1) != LUA_TFUNCTION) {
        lua_pop(L, 1);
        return 0;
    }
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

void blend(uint32_t &d, uint32_t s) {
    const uint32_t a = s >> 24;
    if (a == 255) {
        d = (d & 0xff000000u) | (s & 0xffffff);
        return;
    }
    if (!a) return;
    uint32_t o = d & 0xff000000u;
    for (int sh = 0; sh < 24; sh += 8) {
        const uint32_t sc = s >> sh & 0xff, dc = d >> sh & 0xff;
        o |= ((sc * a + dc * (255 - a) + 127) / 255) << sh;
    }
    d = o;
}

Script::~Script() { close_state(*this); }

}  // namespace

int load(const std::string &mod, const std::string &folder, const std::string &file, const std::vector<std::string> &needs,
         std::string &err) {
    std::string text;
    {
        std::ifstream f(std::filesystem::path(std::u8string(file.begin(), file.end())), std::ios::binary);
        if (!f) {
            err = file + ": can't be read";
            return -1;
        }
        std::stringstream ss;
        ss << f.rdbuf();
        text = ss.str();
    }
    Script &s = g_scripts.emplace_back();
    s.mod = mod, s.folder = folder, s.file = file;
    {
        const size_t slash = file.find_last_of("/\\");
        s.chunk = folder + "/" + (slash == std::string::npos ? file : file.substr(slash + 1));
    }
    auto has = [&](const char *c) { return std::find(needs.begin(), needs.end(), c) != needs.end(); };
    s.memory = has("memory");
    s.volume = has("volume");
    s.files = has("files");
    s.press = has("press");
    {
        const size_t slash = file.find_last_of("/\\");
        s.dir = slash == std::string::npos ? "." : file.substr(0, slash);
    }
    for (int k = 0; k < NKIND; k++) s.kinds[k].name = KIND_NAMES[k];
    s.big = core().mod_big_endian();
    const std::vector<std::string> regs = core().mod_registers();
    for (size_t i = 0; i < regs.size(); i++) s.regs[regs[i]] = (int)i;
    s.L = lua_newstate(alloc, &s);
    if (!s.L) {
        g_scripts.pop_back();
        err = file + ": Lua couldn't start";
        return -1;
    }
    *static_cast<Script **>(lua_getextraspace(s.L)) = &s;
    lua_pushcfunction(s.L, open);
    lua_pushlightuserdata(s.L, (void *)&text);
    if (std::string why; !protected_call(s, 1, "the file, as it first runs", kLoadBudget, why)) {
        err = why.rfind(s.chunk, 0) == 0 ? why : s.chunk + ": " + why;   // (Lua's own messages name the file and line)
        close_state(s);
        g_scripts.pop_back();
        return -1;
    }
    lua_State *L = s.L;
    s.on_frame = global_function(L, "on_frame");
    s.on_input = global_function(L, "on_input");
    s.draw_game = global_function(L, "draw_game");
    s.draw_window = global_function(L, "draw_window");
    s.on_message = global_function(L, "on_message");
    std::string refused;
    if (s.on_input && !has("input")) refused = "it has on_input: its requires lists \"input\" with it";
    else if (s.on_message && !has("messages")) refused = "it has on_message: its requires lists \"messages\" with it (and a [[messages]] table)";
    else if ((s.draw_game || s.draw_window) && !has("draw")) refused = "it has draw_game or draw_window: its requires lists \"draw\" with it";
    if (!refused.empty()) {
        err = s.chunk + ": " + refused;
        close_state(s);
        g_scripts.pop_back();
        return -1;
    }
    if (s.on_input) g_wants_input = true;
    if (g_gc_frame) lua_gc(L, LUA_GCSTOP), s.gc_asked = s.asked;
    std::string has_fns;
    for (auto [ref, fn] : {std::pair{s.on_frame, "on_frame"}, {s.on_input, "on_input"}, {s.draw_game, "draw_game"}, {s.draw_window, "draw_window"},
                           {s.on_message, "on_message"}})
        if (ref) has_fns += (has_fns.empty() ? "" : ", ") + std::string(fn);
    fprintf(stderr, "mods: %s: script %s (%s), %zu KB\n", mod.c_str(), s.chunk.c_str(), has_fns.empty() ? "no callbacks" : has_fns.c_str(),
            s.used >> 10);
    return (int)g_scripts.size() - 1;
}

int function_ref(int id, const std::string &name) {
    if (id < 0 || (size_t)id >= g_scripts.size() || !g_scripts[(size_t)id].L) return 0;
    Script &s = g_scripts[(size_t)id];
    const int ref = global_function(s.L, name.c_str());
    if (!ref) return 0;
    // its times kept by the function's name (two [[hook]]s calling one function: one line)
    size_t i = 0;
    while (i < s.hooks.size() && s.hooks[i].name != name) i++;
    if (i == s.hooks.size()) s.hooks.emplace_back().name = name;
    s.hooks[i].places++;
    s.hook_refs.emplace_back(ref, i);
    return ref;
}

void call_hook(int id, int ref, uint32_t *regs, uint32_t at) {
    Script &s = g_scripts[(size_t)id];
    if (!s.alive) return;
    lua_State *L = s.L;
    size_t i = 0;   // (a few hooks: a look along them)
    while (i < s.hook_refs.size() && s.hook_refs[i].first != ref) i++;
    if (i == s.hook_refs.size()) {   // (a reference function_ref didn't give: timed under a name of its own)
        s.hooks.emplace_back().name = "a hook's function";
        s.hook_refs.emplace_back(ref, s.hooks.size() - 1);
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_rawgeti(L, LUA_REGISTRYINDEX, s.regs_ref);
    lua_pushinteger(L, (lua_Integer)at);
    s.hook_regs = regs;
    call(s, 2, "a hook's call", kHookBudget, s.hooks[s.hook_refs[i].second]);
    s.hook_regs = nullptr;
}

void input(const std::string &name, int value) {
    if (!g_wants_input || (value != 0 && value != 1)) return;   // (buttons only)
    const double t = core().seconds();
    std::lock_guard<std::mutex> lock(g_input_lock);
    bool &was = g_down[name];
    if (was == (value != 0)) return;
    was = value != 0;
    if (g_events.size() >= 1024) {
        g_dropped++;
        return;
    }
    g_events.push_back({name, value != 0, t});
}

bool any() { return !g_scripts.empty(); }
std::vector<std::string> game_layer_mods() {
    std::vector<std::string> out;
    for (const Script &s : g_scripts)
        if (s.alive && s.draw_game && std::find(out.begin(), out.end(), s.mod) == out.end()) out.push_back(s.mod);
    return out;
}

void draw_layers(int w, int h);   // (below: draw_game and draw_window)

void frame(uint64_t, int w, int h, bool draw) {
    if (g_scripts.empty()) return;
    std::vector<Event> events;
    if (g_wants_input) {
        std::lock_guard<std::mutex> lock(g_input_lock);
        events.swap(g_events);
    }
    // the game's screen (its [[screen]]s), from the words it declares, before the callbacks
    if (g_follow.any()) {
        const bool big = core().mod_big_endian();
        const std::string was = g_follow.name();
        g_follow.step([big](uint32_t a, int size, uint32_t &v) {
            const uint8_t *m = core().mem(a, (uint32_t)size);
            if (!m) return false;
            v = 0;
            for (int i = 0; i < size; i++) v |= (uint32_t)m[i] << (8 * (big ? size - 1 - i : i));
            return true;
        });
        // (the first changes said in the log: which screen when, for whoever declares or checks them)
        static int said = 0;
        if (g_follow.name() != was && said < 200)
            fprintf(stderr, "mods: the game's screen: %s (frame %llu)%s\n", g_follow.name().empty() ? "none known" : g_follow.name().c_str(),
                    (unsigned long long)core().frame_count(), ++said == 200 ? "; no more of these lines" : "");
    }
    // the message feed's waiting messages (host/messages.h), to the scripts listening to their
    // source: nothing looked at when no script listens
    if (g_wants_messages) {
        std::vector<messages::Message> got;
        messages::feed().take(got, kMessagesAFrame);
        const double now = core().seconds();
        for (const messages::Message &m : got)
            for (Script &s : g_scripts) {
                if (!s.alive || !s.on_message) continue;
                bool wants = false;
                for (const auto &[source, channel] : s.listens) wants |= source == m.source && channel == m.channel;
                if (!wants) continue;
                lua_State *L = s.L;
                lua_rawgeti(L, LUA_REGISTRYINDEX, s.on_message);
                lua_createtable(L, 0, 8);
                lua_pushlstring(L, m.source.data(), m.source.size());
                lua_setfield(L, -2, "source");
                lua_pushlstring(L, m.channel.data(), m.channel.size());
                lua_setfield(L, -2, "channel");
                lua_pushlstring(L, m.author.data(), m.author.size());
                lua_setfield(L, -2, "author");
                lua_pushlstring(L, m.text.data(), m.text.size());
                lua_setfield(L, -2, "text");
                if (m.has_colour) {
                    lua_pushinteger(L, (lua_Integer)m.colour);
                    lua_setfield(L, -2, "colour");
                }
                lua_pushboolean(L, m.action);
                lua_setfield(L, -2, "action");
                if (!m.service.empty()) {   // (the local source's: the service its sender names)
                    lua_pushlstring(L, m.service.data(), m.service.size());
                    lua_setfield(L, -2, "service");
                }
                lua_pushnumber(L, now);
                lua_setfield(L, -2, "time");
                call(s, 1, "on_message", kBudget, s.kinds[ON_MESSAGE]);
            }
    }
    for (Script &s : g_scripts) {
        for (const Event &e : events) {
            if (!s.alive || !s.on_input) break;
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.on_input);
            lua_pushstring(s.L, e.name.c_str());
            lua_pushboolean(s.L, e.down);
            lua_pushnumber(s.L, e.time);
            call(s, 3, "on_input", kBudget, s.kinds[ON_INPUT]);
        }
        if (s.alive && s.on_frame) {
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.on_frame);
            call(s, 0, "on_frame", kBudget, s.kinds[ON_FRAME]);
        }
    }
    g_game.clear();
    g_window.clear();
    g_gen++;
    if (draw) draw_layers(w, h);
    // the texts not drawn this frame or the last let go
    for (auto it = g_texts.begin(); it != g_texts.end();) it = it->second.used + 1 < g_gen ? g_texts.erase(it) : std::next(it);
    // HK_MOD_GC=frame: the collector's step, on what the frame's callbacks (and hooks since) asked for
    if (g_gc_frame)
        for (Script &s : g_scripts) {
            if (!s.alive) continue;
            // (whole KB of it: a step for less would be a step of its own size, more than the collector does)
            const uint64_t owed = (s.asked - s.gc_asked) & ~(uint64_t)1023;
            if (!owed) continue;
            s.gc_asked += owed;
            s.in = "the collector";   // (finalizers run in it: a budget of their own)
            s.budget = s.left = kBudget;
            lua_sethook(s.L, count_hook, LUA_MASKCOUNT, kStep);
            const uint64_t t0 = prof::ticks();
            lua_gc(s.L, LUA_GCSTEP, (int)std::min<uint64_t>(owed >> 10, 1u << 20));
            const uint64_t dt = prof::ticks() - t0;
            g_ticks += dt;
            s.gc.add((double)dt * tick_ns());
        }
}

// w.areas (which 0: the game's picture w x h; 1: the window, its picture at g_view): the game's
// declared areas in its pixels, then (the window) the bars beside the picture; the table made again
// only when they or the window's picture moved
void set_areas_field(Script &s, int which, int w, int h) {
    lua_State *L = s.L;
    const std::string &screen = g_follow.name();
    const uint64_t key = fnv(fnv(fnv(fnv(kFnv, &g_areas_gen, sizeof g_areas_gen), g_view, sizeof g_view), &w, sizeof w), screen.data(), screen.size()) ^
                         (uint64_t)h << 32;
    if (!s.areas_ref[which] || s.areas_key[which] != key) {
        if (s.areas_ref[which]) luaL_unref(L, LUA_REGISTRYINDEX, s.areas_ref[which]);
        lua_newtable(L);
        int n = 0;
        const int px = which ? g_view[0] : 0, py = which ? g_view[1] : 0, pw = which ? g_view[2] : w, ph = which ? g_view[3] : h;
        auto add = [&](const std::string &name, int x, int y, int aw, int ah, bool bar) {
            if (aw <= 0 || ah <= 0) return;
            lua_createtable(L, 0, 6);
            lua_pushlstring(L, name.data(), name.size());
            lua_setfield(L, -2, "name");
            set_int(L, "x", x), set_int(L, "y", y), set_int(L, "w", aw), set_int(L, "h", ah);
            lua_pushboolean(L, bar);
            lua_setfield(L, -2, "bar");
            lua_rawseti(L, -2, ++n);
        };
        // (the screen's own areas where it has some, else those for any screen)
        std::vector<const Area *> now, any;
        for (const Area &a : g_areas) {
            if (a.screens.empty()) any.push_back(&a);
            else if (!g_follow.name().empty() && std::find(a.screens.begin(), a.screens.end(), g_follow.name()) != a.screens.end()) now.push_back(&a);
        }
        for (const Area *ap : now.empty() ? any : now) {
            const Area &a = *ap;
            const int x0 = px + (int)std::lround(a.x * pw), y0 = py + (int)std::lround(a.y * ph);
            add(a.name, x0, y0, px + (int)std::lround((a.x + a.w) * pw) - x0, py + (int)std::lround((a.y + a.h) * ph) - y0, false);
        }
        if (which) {   // the bars beside the picture, where the window has them
            add("left bar", 0, 0, g_view[0], g_view[5], true);
            add("right bar", g_view[0] + g_view[2], 0, g_view[4] - g_view[0] - g_view[2], g_view[5], true);
            add("top bar", g_view[0], 0, g_view[2], g_view[1], true);
            add("bottom bar", g_view[0], g_view[1] + g_view[3], g_view[2], g_view[5] - g_view[1] - g_view[3], true);
        }
        s.areas_ref[which] = luaL_ref(L, LUA_REGISTRYINDEX);
        s.areas_key[which] = key;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, s.areas_ref[which]);
    lua_setfield(L, -2, "areas");
    lua_pushboolean(L, real_fonts());
    lua_setfield(L, -2, "fonts");
    if (screen.empty()) lua_pushnil(L);
    else lua_pushlstring(L, screen.data(), screen.size());
    lua_setfield(L, -2, "screen");
}

void draw_layers(int w, int h) {
    for (Script &s : g_scripts) {
        s.drawing = true;
        if (s.alive && s.draw_game && w > 0 && h > 0) {
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.draw_game);
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.game_ref);
            set_int(s.L, "width", w);
            set_int(s.L, "height", h);
            set_areas_field(s, 0, w, h);
            call(s, 1, "draw_game", kBudget, s.kinds[DRAW_GAME]);
        }
        if (s.alive && s.draw_window && g_view[4] > 0 && g_view[5] > 0) {
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.draw_window);
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.window_ref);
            set_int(s.L, "width", g_view[4]);
            set_int(s.L, "height", g_view[5]);
            set_int(s.L, "picture_x", g_view[0]);
            set_int(s.L, "picture_y", g_view[1]);
            set_int(s.L, "picture_w", g_view[2]);
            set_int(s.L, "picture_h", g_view[3]);
            set_int(s.L, "unit", std::max(1, g_view[5] / 360));
            set_areas_field(s, 1, g_view[4], g_view[5]);
            call(s, 1, "draw_window", kBudget, s.kinds[DRAW_WINDOW]);
        }
        s.drawing = false;
    }
}

void paint(const std::vector<Piece> &pieces, uint32_t *px, int cw, int ch) {
    for (const Piece &p : pieces) {
        const int x0 = std::max(0, p.x), y0 = std::max(0, p.y), x1 = std::min(cw, p.x + p.dw), y1 = std::min(ch, p.y + p.dh);
        const uint32_t *argb = p.argb();
        if (p.w == 1 && p.h == 1) {
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) blend(px[(size_t)y * cw + x], argb[0]);
            continue;
        }
        for (int y = y0; y < y1; y++) {
            const int sy = (int)((int64_t)(y - p.y) * p.h / p.dh);
            for (int x = x0; x < x1; x++) blend(px[(size_t)y * cw + x], argb[(size_t)sy * p.w + (size_t)((int64_t)(x - p.x) * p.w / p.dw)]);
        }
    }
}

const uint32_t *compose(const uint32_t *rgb, int w, int h, std::vector<uint32_t> &out) {
    if (!rgb || g_game.empty() || w <= 0 || h <= 0) return rgb;
    const uint64_t t0 = prof::ticks();
    out.assign(rgb, rgb + (size_t)w * h);
    paint(g_game, out.data(), w, h);
    g_compose_n++, g_compose_ticks += prof::ticks() - t0;
    return out.data();
}
const uint32_t *compose_frame(const uint32_t *rgb, int w, int h) { return compose(rgb, w, h, g_frame_copy); }
const uint32_t *compose_between(const uint32_t *rgb, int w, int h) { return compose(rgb, w, h, g_between_copy); }

const std::vector<Piece> &window_pieces() { return g_window; }
Stats stats() { return {g_ticks, g_compose_n, g_compose_ticks}; }
const std::vector<Piece> &game_pieces() { return g_game; }

void set_view(int x, int y, int w, int h, int ww, int wh) {
    g_view[0] = x, g_view[1] = y, g_view[2] = w, g_view[3] = h, g_view[4] = ww, g_view[5] = wh;
}

void set_font(const uint8_t (*glyphs)[8]) { g_font = glyphs; }
void set_fonts(const std::vector<FontSource> &fonts) {
    g_fonts = fonts;
    g_texts.clear();   // (texts drawn before: drawn again with these)
}
void set_areas(const std::vector<Area> &areas) {
    g_areas = areas;
    g_areas_gen++;
}
void set_screens(const std::vector<hk::screens::Screen> &screens) { g_follow.set(screens); }
const std::string &screen() { return g_follow.name(); }
bool has_on_message(int id) { return id >= 0 && (size_t)id < g_scripts.size() && g_scripts[(size_t)id].on_message; }
void listen(int id, const std::string &source, const std::string &channel) {
    if (!has_on_message(id)) return;
    g_scripts[(size_t)id].listens.emplace_back(source, channel);
    g_wants_messages = true;
}
void set_shared(std::function<bool(const std::string &, int64_t &)> get, std::function<bool(const std::string &, int64_t)> set) {
    g_shared_get = std::move(get), g_shared_set = std::move(set);
}

void set_notice(std::function<void(const std::vector<std::string> &)> fn) { g_notice = std::move(fn); }
void notice(const std::vector<std::string> &lines) {
    if (g_notice) g_notice(lines);
}

namespace {
std::string ms_or_us(double ns) {
    char b[32];
    if (ns >= 1e6) snprintf(b, sizeof b, "%.2f ms", ns / 1e6);
    else snprintf(b, sizeof b, "%.1f us", ns / 1e3);
    return b;
}
std::string bytes_said(uint64_t n) {
    char b[32];
    if (n >= 10u << 20) snprintf(b, sizeof b, "%.0f MB", (double)n / (1 << 20));
    else if (n >= 1u << 20) snprintf(b, sizeof b, "%.1f MB", (double)n / (1 << 20));
    else snprintf(b, sizeof b, "%llu KB", (unsigned long long)(n >> 10));
    return b;
}
// "on_frame: 5040 calls, 31.2 ms in all (mean 6.2 us, p99 under 14.0 us, longest 0.31 ms), 2.1 MB asked for"
std::string time_line(const Timed &t) {
    const CallTimes &c = t.t;
    char b[320];
    snprintf(b, sizeof b, "%llu calls, %.1f ms in all (mean %s, p99 under %s, longest %s), %s asked for", (unsigned long long)c.calls,
             c.total_ns / 1e6, ms_or_us(c.mean_ns()).c_str(), ms_or_us(c.percentile_ns(0.99)).c_str(), ms_or_us(c.max_ns).c_str(),
             bytes_said(t.bytes).c_str());
    return b;
}

// A script's lines of times: each callback kind's and hook function's, the collector's, the sum
std::vector<std::string> time_lines(const Script &s) {
    std::vector<std::string> out;
    double all = 0;
    for (const Timed &t : s.kinds)
        if (t.t.calls) out.push_back("script time: " + t.name + ": " + time_line(t)), all += t.t.total_ns;
    for (const Timed &t : s.hooks)
        if (t.t.calls)
            out.push_back("script time: hook " + t.name + (t.places > 1 ? " (" + std::to_string(t.places) + " [[hook]]s)" : std::string()) +
                          ": " + time_line(t)),
                all += t.t.total_ns;
    if (out.empty()) return out;
    char b[400];
    if (g_gc_frame && s.gc.calls) {
        snprintf(b, sizeof b, "script time: the collector (HK_MOD_GC=frame: a step after each frame's callbacks): %llu steps, %.1f ms in all "
                 "(mean %s, p99 under %s, longest %s)", (unsigned long long)s.gc.calls, s.gc.total_ns / 1e6, ms_or_us(s.gc.mean_ns()).c_str(),
                 ms_or_us(s.gc.percentile_ns(0.99)).c_str(), ms_or_us(s.gc.max_ns).c_str());
        all += s.gc.total_ns;
    } else {
        snprintf(b, sizeof b, "script time: the collector ran inside the callbacks as they asked for memory, its time in theirs "
                 "(%s asked for in all; HK_MOD_GC=frame times it apart)", bytes_said(s.asked).c_str());
    }
    out.push_back(b);
    const uint64_t frames = s.kinds[ON_FRAME].t.calls ? s.kinds[ON_FRAME].t.calls : core().frame_count();
    snprintf(b, sizeof b, "script time: %.1f ms in all, %.3f ms a frame over %llu frames", all / 1e6, frames ? all / 1e6 / (double)frames : 0.0,
             (unsigned long long)frames);
    out.push_back(b);
    return out;
}
}  // namespace

std::vector<std::string> report_lines() {
    std::vector<std::string> out;
    for (const Script &s : g_scripts) {
        // (instructions are counted kStep at a time, by the count hook, each call afresh: a call
        // under kStep never reaches a count, so what's known is "under kStep", else to kStep)
        char most[64];
        if (s.most <= 0) snprintf(most, sizeof most, "under %d", kStep);
        else snprintf(most, sizeof most, "%lld to %lld", (long long)s.most, (long long)(s.most + kStep - 1));
        char b[256];
        snprintf(b, sizeof b, "script: %llu calls, the most instructions in one %s, memory at most %zu KB", (unsigned long long)s.calls, most,
                 s.peak >> 10);
        out.push_back(s.mod + ": " + b + (s.alive ? "" : "; stopped: " + s.stopped));
        for (const std::string &l : time_lines(s)) out.push_back(s.mod + ": " + l);
    }
    return out;
}

void report() {
    for (const std::string &l : report_lines()) fprintf(stderr, "mods: %s\n", l.c_str());
    if (g_dropped) fprintf(stderr, "mods: %llu controls not given to on_input (over 1024 in a frame)\n", (unsigned long long)g_dropped);
    if (g_slow_more) fprintf(stderr, "mods: %llu more slow callbacks (1 ms or more) after the first %d said\n", (unsigned long long)g_slow_more, kSlowLines);
}

std::vector<std::string> stopped() {
    std::vector<std::string> out;
    for (const Script &s : g_scripts)
        if (!s.alive) out.push_back(s.mod + ": " + s.stopped);
    return out;
}

void set_words(const std::vector<gamewords::Word> &words) { g_words = words; }

void clear() {
    g_scripts.clear();   // (each closes its state)
    mixlevel::set_adjust(0);   // (the mods' volume: none)
    for (int p = 0; p < mixlevel::kParts; p++) mixlevel::set_part((mixlevel::Part)p, 0);
    mixlevel::g_metering = false;
    g_game.clear();
    g_window.clear();
    g_texts.clear();
    g_ticks = g_slow_more = 0;
    g_slow_said = 0;
    g_compose_n = g_compose_ticks = 0;
    std::lock_guard<std::mutex> lock(g_input_lock);
    g_events.clear();
    g_down.clear();
    g_wants_input = false;
    g_wants_messages = false;
    g_dropped = 0;
}

}  // namespace hk::modscript
