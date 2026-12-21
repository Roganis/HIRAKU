// SPDX-License-Identifier: GPL-3.0-or-later
#include "input.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <vector>

#include "../shell/core.h"
#include "../shell/cabinet.h"
#include "axisturn.h"
#include "menukey.h"
#include "mods.h"
#include "modscript.h"
#include "notice.h"
#include "script.h"
#include "warp.h"

namespace hk::host {

namespace {

enum class Src { key, button, axis, axis_neg, axis_pos, hat };
struct Binding {
    Src src;
    int joy = 0, index = 0, hat_dir = 0;
    SDL_Keycode key = 0;
    std::string dev = {};  // the controller by name (joy[<dev>]), or "": by number (joy<N>)
    double scale = 1.0;    // an analog axis: its turntable counts times this (negative: reversed)
    // a controller's button, hat direction or axis direction: down now, by this binding. Each
    // binding counts once in g_held, by its own state: another binding of the same input (a key
    // held) isn't let go by this one's reports
    bool held = false;
};

std::map<std::string, std::vector<Binding>> g_bind;   // input name -> bindings
std::map<std::string, int> g_held;                    // input name -> number of bound sources down
std::vector<SDL_Joystick *> g_joys;
std::vector<std::string> g_joy_dev;                   // each one's name as bindings give it ("" once unplugged)
std::vector<std::string> g_joy_was;                   // ... and the name an unplugged one had (its slot is its again)
AxisTurn g_axis_turn[16][16];                         // each axis's turning, read as a turntable's (axisturn.h)
bool g_left[16];                                      // left out of the bindings (input_joystick_leave)
std::set<std::string> g_file_devs;                    // the controllers the bindings file names, by name
std::set<int> g_file_joys;                            // ... and by number
// Turntable counts per axis unit: one wrap of the axis is one turn of the game's 8-bit position
// (1024 counts), as INFINITAS and spice2x read an IIDX controller's axis and as HIRAKU reads a
// BIO2 board's position: a step of the controller's is a step of the game's. (Four times that
// before: a step's wobble as the turntable stops read as a turn back, the game's 2-step scratch.)
double g_tt_scale = 1024.0 / 65536.0;
double g_tt_frac[2][16][16];                          // each player's: what was under a count at the last poll

bool parse_binding(const std::string &b, Binding &out) {
    if (b.rfind("key:", 0) == 0) {
        // ',' separates bindings, so punctuation keys go by name
        static const std::map<std::string, std::string> alias = {
            {"Comma", ","}, {"Period", "."}, {"Slash", "/"}, {"Semicolon", ";"}, {"Minus", "-"}, {"Equals", "="}};
        std::string k = b.substr(4);
        if (auto a = alias.find(k); a != alias.end()) k = a->second;
        out.src = Src::key;
        out.key = SDL_GetKeyFromName(k.c_str());
        return out.key != SDLK_UNKNOWN;
    }
    // the controller: joy<N> by number (the order they were found), joy[<name>] by name
    int joy = 0, idx;
    std::string dev, r;
    if (b.rfind("joy[", 0) == 0) {
        size_t e = b.find("]:");
        if (e == std::string::npos) return false;
        dev = b.substr(4, e - 4);
        r = b.substr(e + 2);
    } else {
        size_t c = b.find(':');
        if (sscanf(b.c_str(), "joy%d:", &joy) != 1 || c == std::string::npos) return false;
        r = b.substr(c + 1);
    }
    // *<scale> at the end: a turntable's speed (an axis: negative to reverse it; a button, a hat's
    // direction or an axis's: how fast it turns the turntable while held)
    double scale = 1.0;
    if (size_t star = r.find('*'); star != std::string::npos) {
        char *end = nullptr;
        scale = strtod(r.c_str() + star + 1, &end);
        if (*end || scale == 0) return false;
        r.resize(star);
    }
    char rest[32] = {};
    if (sscanf(r.c_str(), "button%d", &idx) == 1 && r.rfind("button", 0) == 0) {
        out = {Src::button, joy, idx};
    } else if (sscanf(r.c_str(), "hat%d:%31s", &idx, rest) == 2) {
        std::string d = rest;
        int dir = d == "up" ? SDL_HAT_UP : d == "down" ? SDL_HAT_DOWN : d == "left" ? SDL_HAT_LEFT : d == "right" ? SDL_HAT_RIGHT : 0;
        out = {Src::hat, joy, idx, dir};
        if (!dir) return false;
    } else if (sscanf(r.c_str(), "axis%d%31s", &idx, rest) >= 1) {
        std::string x = rest;
        out = {x == "-" ? Src::axis_neg : x == "+" ? Src::axis_pos : Src::axis, joy, idx};
        if (!x.empty() && x != "-" && x != "+") return false;
    } else {
        return false;
    }
    if (out.src != Src::axis && scale < 0) return false;
    if (idx < 0) return false;
    out.scale = scale;
    out.dev = dev;
    return true;
}

void load_text(const std::string &text, const char *origin, bool file = false) {
    for (auto &en : cab::parse_list_file(text)) {
        std::vector<Binding> list;
        for (auto &b : en.items) {
            Binding bd{};
            if (parse_binding(b, bd)) {
                list.push_back(bd);
                if (file && bd.src != Src::key) bd.dev.empty() ? (void)g_file_joys.insert(bd.joy) : (void)g_file_devs.insert(bd.dev);
            } else fprintf(stderr, "%s:%d: cannot parse binding '%s'\n", origin, en.line, b.c_str());
        }
        g_bind[en.name] = list;   // a later definition replaces the default
    }
}

// A turntable's button, a hat's direction or an axis's as one: how fast it turns it while held (its
// binding's *<scale>), as the last one pressed for that input set it
std::map<std::string, double> g_press_speed;

// beatmania III's effector knobs turned by keys or buttons: "Effect 1 -" .. "Effect 7 +"
bool knob_key(const std::string &name) {
    return name.size() == 10 && name.rfind("Effect ", 0) == 0 && name[7] >= '1' && name[7] <= '7' && name[8] == ' ' &&
           (name[9] == '+' || name[9] == '-');
}

// A turntable's one button for both ways ("P1 Turntable +/-", bemanitools' and spice2x's "TT +/-"):
// each press turns it the other way from the last one, held at the +/- buttons' speed. The way is
// changed at the press (here, not in input_update), so a press let go before the next update still
// counts. -1: the first press of a run turns it the + way
int g_tt_way[2] = {-1, -1};
int tt_way_player(const std::string &name) {
    return name == "P1 Turntable +/-" ? 0 : name == "P2 Turntable +/-" ? 1 : -1;
}

// A turntable's keys ("P1 Turntable -", "+", "+/-": k 0, 1, 2), as presses rather than as what is
// held when input_update looks (issue 22: scratches made with keys now and then not taken).
// - The last of + and - pressed says the way while both are held, and the other one again once it
//   is let go. Fingers going from one key to the other at speed overlap: the two cancelled before
//   and the table stood still until the first was let go, the turn back late or, with the second
//   key let go first, not made at all.
// - A press turns the table as far as a key held kTurnPressMs, however soon it is let go: one let
//   go before the next update turned nothing, and one held a few milliseconds not enough for a game
//   to take as a turn (they read the table once a frame and want two counts or more of its 256).
const double kTurnPressMs = 1000.0 / 60.0;
double g_tt_owed[2][3];   // what is left of a press's kTurnPressMs, in ms
int g_tt_last[2];         // -1 or 1: which of - and + was pressed last (0: neither yet)
bool tt_key(const std::string &name, int &player, int &k) {
    const size_t n = name.size();
    if (n < 14 || name[0] != 'P' || (name[1] != '1' && name[1] != '2') || name.compare(2, 11, " Turntable ") != 0) return false;
    const std::string way = name.substr(13);
    k = way == "-" ? 0 : way == "+" ? 1 : way == "+/-" ? 2 : -1;
    player = name[1] - '1';
    return k >= 0;
}

void press(const std::string &name, bool down, double speed = 1.0) {
    if (down) g_press_speed[name] = speed;
    int &n = g_held[name];
    int before = n;
    n = std::max(0, n + (down ? 1 : -1));
    if ((before > 0) == (n > 0)) return;
    if (n > 0) warp::pressed();   // a player's: the fast start-up ends (host/warp.h)
    if (const int p = tt_way_player(name); p >= 0 && n > 0) g_tt_way[p] = -g_tt_way[p];   // (once a press, however many bindings)
    if (int p, k; n > 0 && tt_key(name, p, k)) {
        g_tt_owed[p][k] = kTurnPressMs;
        if (k < 2) g_tt_last[p] = k ? 1 : -1, g_tt_owed[p][1 - k] = 0;   // (a turn the other way ends what the last press had left)
    }
    if (name.find("Turntable") != std::string::npos) return;   // handled in input_update
    if (name.find(" Wheel Up") != std::string::npos || name.find(" Wheel Down") != std::string::npos) return;   // likewise
    if (name.rfind("Volume ", 0) == 0 && (name.find(" Up") != std::string::npos || name.find(" Down") != std::string::npos)) return;
    if (knob_key(name)) return;   // (beatmania III's effector knobs: likewise)
    menukey::input(name, n > 0 ? 1 : 0);   // (the way out to the game menu watches what the game is given)
    modscript::input(name, n > 0 ? 1 : 0);   // (... and mods' scripts, on_input)
    core().set_input(name, n > 0 ? 1 : 0);
}

// An analog control that takes a position (an axis's, from one end to the other): its highest
// value, as the core takes it; -1: not one (the turntables turn, handled in input_update)
int analog_max(const std::string &name) {
    if (name.size() > 6 && name.compare(name.size() - 6, 6, " Wheel") == 0) return 255;   // Keyboardmania's wheels
    if (name.find("Effect Knob") != std::string::npos) return 3;                            // GuitarFreaks
    if (name.rfind("Volume ", 0) == 0) return 15;                                            // IIDX's effector sliders
    if (name.size() == 8 && name.rfind("Effect ", 0) == 0) return 31;                      // beatmania III's effector knobs
    return -1;
}
std::map<std::string, double> g_analog;   // each such control's position (keys move it too)

// Each axis's state as a button (axisN+ / axisN-): an axis whose first report is already past a
// threshold rests there (a trigger, or an adapter's unused axis at one end), so it doesn't count
// as pressed that way until it has come back. Some USB controllers report an axis only once
// something changes: until then SDL gives 0, and the first key pressed brings the resting values.
bool g_axis_known[16][16], g_rest_neg[16][16], g_rest_pos[16][16];
// Buttons and hat directions held at a controller's first report, two or more of them: they rest
// there and aren't pressed until released once. A PS2 BEMANI controller (pop'n, IIDX, Keyboardmania)
// holds Left, Right and Down for good, its way of saying what it is to the PS2; through a USB
// adapter that is buttons (or a hat) down from the first report on, which the Controls capture took
// for the first key pressed and the game then read as held (Roganis/HIRAKU#10)
bool g_joy_seen[16];
std::set<std::pair<int, int>> g_button_rest;   // (joy, button)
uint8_t g_hat_rest[16][8];                     // SDL hat bits
const bool g_input_log = [] {
    const char *e = getenv("HK_INPUT_LOG");
    return e && *e && *e != '0';
}();

int joy_index(SDL_JoystickID id) {
    for (size_t k = 0; k < g_joys.size(); k++)
        if (g_joys[k] && SDL_GetJoystickID(g_joys[k]) == id) return (int)k;
    return -1;
}

// A controller's first report: what it holds then, if two or more, rests
void first_report(int j) {
    SDL_Joystick *js = g_joys[j];
    std::vector<int> buttons;
    int held = 0;
    for (int b = 0; b < SDL_GetNumJoystickButtons(js); b++)
        if (SDL_GetJoystickButton(js, b)) buttons.push_back(b), held++;
    const int hats = std::min(SDL_GetNumJoystickHats(js), 8);
    for (int h = 0; h < hats; h++)
        for (int bit = 1; bit < 16; bit <<= 1) held += (SDL_GetJoystickHat(js, h) & bit) != 0;
    if (held < 2) return;
    std::string list;
    for (int b : buttons) g_button_rest.insert({j, b}), list += " button" + std::to_string(b);
    for (int h = 0; h < hats; h++)
        if ((g_hat_rest[j][h] = SDL_GetJoystickHat(js, h) & 0x0f)) list += " hat" + std::to_string(h);
    fprintf(stderr, "input: joy%d holds%s at its first report: taken as at rest, not pressed until released once (a PS2 "
                    "BEMANI controller holds some for good)\n", j, list.c_str());
}

bool button_rests(const SDL_Event &e) {
    return g_button_rest.count({joy_index(e.jbutton.which), (int)e.jbutton.button}) != 0;
}
// a hat's value without the directions resting
uint8_t hat_value(const SDL_Event &e) {
    const int j = joy_index(e.jhat.which);
    return j >= 0 && j < 16 && e.jhat.hat < 8 ? e.jhat.value & ~g_hat_rest[j][e.jhat.hat] : e.jhat.value;
}

// Keyboardmania's wheels: moved last by keys (they spring back to the middle once let go, as MAME's
// paddle does with keys) or by an axis (it stays where the axis puts it)
std::set<std::string> g_wheel_by_keys;

// The joystick a binding means now, or -1 (a named one that isn't plugged in)
int bound_joy(const Binding &b) {
    if (b.dev.empty()) return b.joy;
    for (size_t k = 0; k < g_joy_dev.size(); k++)
        if (g_joy_dev[k] == b.dev) return (int)k;
    return -1;
}

bool from(const Binding &b, SDL_JoystickID id) {
    int j = joy_index(id);
    return j >= 0 && j == bound_joy(b);
}

// Slots stay as they were found (joy<N> keeps its meaning). An unplugged controller's slot is free:
// plugged back in (a cable knocked) it gets its slot and its name again, so joy<N> and joy[<name>]
// bindings both work as before; another controller takes the lowest free slot, a new one otherwise
void add_joystick(SDL_Joystick *j) {
    std::string name = cab::pad_name(SDL_GetJoystickName(j) ? SDL_GetJoystickName(j) : ""), dev;
    int slot = -1;
    for (size_t k = 0; k < g_joys.size() && slot < 0; k++)
        if (!g_joys[k] && (g_joy_was[k] == name || g_joy_was[k].rfind(name + "@", 0) == 0)) slot = (int)k, dev = g_joy_was[k];
    for (size_t k = 0; k < g_joys.size() && slot < 0; k++)
        if (!g_joys[k]) slot = (int)k;
    if (dev.empty()) {
        dev = name;
        int same = 1;
        for (auto &d : g_joy_dev)
            if (d == name || d.rfind(name + "@", 0) == 0) same++;
        if (same > 1) dev += "@" + std::to_string(same);
    }
    if (slot < 0) {
        slot = (int)g_joys.size();
        g_joys.push_back(nullptr);
        g_joy_dev.emplace_back();
        g_joy_was.emplace_back();
    }
    g_joys[slot] = j;
    g_joy_dev[slot] = dev;
    if (slot < 16) {   // what the slot's last controller rested at, and where its axes were, is not this one's
        g_joy_seen[slot] = false;
        g_left[slot] = false;
        memset(g_axis_known[slot], 0, sizeof g_axis_known[slot]);
        memset(g_rest_neg[slot], 0, sizeof g_rest_neg[slot]);
        memset(g_rest_pos[slot], 0, sizeof g_rest_pos[slot]);
        memset(g_hat_rest[slot], 0, sizeof g_hat_rest[slot]);
        for (AxisTurn &t : g_axis_turn[slot]) t = {};
        std::erase_if(g_button_rest, [slot](const std::pair<int, int> &b) { return b.first == slot; });
    }
    fprintf(stderr, "input: joy%d = joy[%s] (%d buttons, %d axes)\n", slot, dev.c_str(), SDL_GetNumJoystickButtons(j),
            SDL_GetNumJoystickAxes(j));
}

}  // namespace

void input_init(const std::string &file) {
    SDL_InitSubSystem(SDL_INIT_JOYSTICK);
    // a script's press of a turntable's key the core doesn't take itself: as the key held (input_update)
    script::set_key_input([](const std::string &name, int value) {
        const size_t n = name.size();
        if (knob_key(name)) {   // (and beatmania III's effector knobs' keys, likewise)
            press(name, value != 0);
            return true;
        }
        if (tt_way_player(name) >= 0) {   // (the one button for both ways: a press as a key's, the way changed)
            press(name, value != 0);
            return true;
        }
        if (n < 12 || (name.compare(n - 11, 11, "Turntable +") != 0 && name.compare(n - 11, 11, "Turntable -") != 0)) return false;
        press(name, value != 0);
        return true;
    });
    load_text(cab::default_bindings(core().family()), "defaults");
    if (!file.empty()) {
        std::ifstream in(file);
        if (in) load_text(std::string((std::istreambuf_iterator<char>(in)), {}), file.c_str(), true);
        else fprintf(stderr, "input: cannot read %s (using defaults)\n", file.c_str());
    }
    int n = 0;
    SDL_JoystickID *ids = SDL_GetJoysticks(&n);
    for (int k = 0; k < n; k++)
        if (SDL_Joystick *j = SDL_OpenJoystick(ids[k])) add_joystick(j);
    SDL_free(ids);
}

void input_joystick_added(unsigned int id) {
    for (auto *j : g_joys)
        if (j && SDL_GetJoystickID(j) == id) return;   // already open (enumerated at start)
    if (SDL_Joystick *j = SDL_OpenJoystick(id)) add_joystick(j);
}

void input_joystick_removed(unsigned int id) {
    int k = joy_index(id);
    if (k < 0 || g_joy_dev[k].empty()) return;
    fprintf(stderr, "input: joy%d = joy[%s] unplugged\n", k, g_joy_dev[k].c_str());
    // what it held is let go (no report will say so), its slot free for it to come back to
    for (auto &[name, list] : g_bind)
        for (Binding &b : list)
            if (b.held && b.src != Src::key && bound_joy(b) == k) b.held = false, press(name, false);
    g_joy_was[k] = g_joy_dev[k];
    g_joy_dev[k].clear();
    SDL_CloseJoystick(g_joys[k]);
    g_joys[k] = nullptr;
}

bool input_joystick_in_file(unsigned int id) {
    const int k = joy_index(id);
    return k >= 0 && (g_file_joys.count(k) || (!g_joy_dev[k].empty() && g_file_devs.count(g_joy_dev[k])));
}

void input_joystick_leave(unsigned int id, bool leave) {
    const int k = joy_index(id);
    if (k < 0 || k >= 16) return;
    if (leave && !g_left[k])   // what it holds is let go: no event of its will say so
        for (auto &[name, list] : g_bind)
            for (Binding &b : list)
                if (b.held && b.src != Src::key && bound_joy(b) == k) b.held = false, press(name, false);
    g_left[k] = leave;
}

namespace {
thread_local std::chrono::steady_clock::time_point g_event_time{};   // input_event's, while it runs
}

namespace {
std::atomic<bool> g_times_used{false};
}
bool input_times_used() { return g_times_used.load(std::memory_order_relaxed); }

std::chrono::steady_clock::time_point input_time() {
    g_times_used.store(true, std::memory_order_relaxed);
    return g_event_time != std::chrono::steady_clock::time_point{} ? g_event_time : std::chrono::steady_clock::now();
}

namespace {
// Whether one of the game's controls is bound to the key, button, hat or axis this event is from
bool game_bound(const SDL_Event &e) {
    for (const auto &[name, list] : g_bind)
        for (const Binding &b : list) {
            if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && b.src == Src::key && b.key == e.key.key) return true;
            if ((e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN || e.type == SDL_EVENT_JOYSTICK_BUTTON_UP) && b.src == Src::button &&
                from(b, e.jbutton.which) && e.jbutton.button == b.index)
                return true;
            if (e.type == SDL_EVENT_JOYSTICK_HAT_MOTION && b.src == Src::hat && from(b, e.jhat.which) && e.jhat.hat == b.index) return true;
            if (e.type == SDL_EVENT_JOYSTICK_AXIS_MOTION && (b.src == Src::axis || b.src == Src::axis_neg || b.src == Src::axis_pos) &&
                from(b, e.jaxis.which) && e.jaxis.axis == b.index)
                return true;
        }
    return false;
}

// A mod's action (host/mods.h) whose binding this event is: done, and what it changed shown for a
// moment. Not where one of the game's controls has the same key or button: the game keeps it (said
// once). True: the event was an action's
bool mod_action(const SDL_Event &e) {
    static const std::vector<std::string> bindings = mods::action_bindings();   // (loaded before the window opens)
    if (bindings.empty()) return false;
    static std::vector<char> held(bindings.size()), left(bindings.size());
    const bool key = e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP;
    bool any = false;
    for (size_t k = 0; k < bindings.size(); k++) {
        const int r = input_binding_event(bindings[k], e);
        if (!r) continue;
        if (game_bound(e)) {
            if (!left[k]) fprintf(stderr, "mods: %s: %s is one of the game's controls: left to the game\n", mods::action_name(k).c_str(), bindings[k].c_str());
            left[k] = 1;
            continue;
        }
        any = true;
        const bool repeat = r > 0 && (key ? e.key.repeat : held[k]);
        held[k] = r > 0;
        if (repeat && !key) continue;   // (a controller's axis or hat held: once)
        if (const std::vector<std::string> lines = mods::action(k, r > 0, repeat); !lines.empty()) notice::hint(lines, 2);
    }
    return any;
}
}  // namespace

void input_event(const SDL_Event &e) {
    // SDL's event times are its own clock's (SDL_GetTicksNS), taken from the system's input event
    // where it has one: on the steady clock, as long ago as that. One from the future, or older than a
    // quarter of a second (a clock that isn't the same), is taken as now
    const auto now = std::chrono::steady_clock::now();
    const Uint64 ticks = SDL_GetTicksNS();
    const Uint64 ago = e.common.timestamp && e.common.timestamp <= ticks ? ticks - e.common.timestamp : 0;
    g_event_time = ago < 250000000ull ? now - std::chrono::nanoseconds(ago) : now;
    struct Clear {
        ~Clear() { g_event_time = {}; }
    } clear;
    if (e.type == SDL_EVENT_JOYSTICK_AXIS_MOTION || e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN ||
        e.type == SDL_EVENT_JOYSTICK_BUTTON_UP || e.type == SDL_EVENT_JOYSTICK_HAT_MOTION) {
        // a controller someone else reads (the game menu's plain gamepad): not the bindings'
        if (const int j = joy_index(e.jbutton.which); j >= 0 && j < 16 && g_left[j]) return;
    }
    if (e.type == SDL_EVENT_JOYSTICK_AXIS_MOTION) {
        const int j = joy_index(e.jaxis.which), a = e.jaxis.axis;
        if (j >= 0 && j < 16 && a < 16) {
            const int v = e.jaxis.value;
            if (!g_axis_known[j][a]) {
                g_axis_known[j][a] = true;
                g_rest_neg[j][a] = v < -16384, g_rest_pos[j][a] = v > 16384;
                if (g_rest_neg[j][a] || g_rest_pos[j][a])
                    fprintf(stderr, "input: joy%d axis %d first reads %d: it rests there (not pressed as axis%d%c)\n", j, a, v, a,
                            v < 0 ? '-' : '+');
            } else {
                if (v >= -16384) g_rest_neg[j][a] = false;
                if (v <= 16384) g_rest_pos[j][a] = false;
            }
        }
    }
    if (e.type == SDL_EVENT_JOYSTICK_AXIS_MOTION || e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN ||
        e.type == SDL_EVENT_JOYSTICK_BUTTON_UP || e.type == SDL_EVENT_JOYSTICK_HAT_MOTION) {
        // (the same field for each kind)
        const int j = joy_index(e.jbutton.which);
        if (j >= 0 && j < 16 && !g_joy_seen[j]) {
            g_joy_seen[j] = true;
            first_report(j);
        }
    }
    if (g_input_log && (e.type == SDL_EVENT_JOYSTICK_AXIS_MOTION || e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN ||
                        e.type == SDL_EVENT_JOYSTICK_BUTTON_UP || e.type == SDL_EVENT_JOYSTICK_HAT_MOTION)) {
        if (e.type == SDL_EVENT_JOYSTICK_AXIS_MOTION)
            fprintf(stderr, "input log: joy%d axis%d %d\n", joy_index(e.jaxis.which), e.jaxis.axis, e.jaxis.value);
        else if (e.type == SDL_EVENT_JOYSTICK_HAT_MOTION)
            fprintf(stderr, "input log: joy%d hat%d 0x%x\n", joy_index(e.jhat.which), e.jhat.hat, e.jhat.value);
        else
            fprintf(stderr, "input log: joy%d button%d %s\n", joy_index(e.jbutton.which), e.jbutton.button,
                    e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN ? "down" : "up");
    }
    if (e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN && button_rests(e)) return;
    if (mod_action(e)) return;   // a mod's actions (host/mods.h): not on the game's controls
    if (e.type == SDL_EVENT_JOYSTICK_BUTTON_UP && button_rests(e)) {   // let go: pressed from now on
        g_button_rest.erase({joy_index(e.jbutton.which), (int)e.jbutton.button});
        return;
    }
    if (e.type == SDL_EVENT_JOYSTICK_HAT_MOTION) {
        const int j = joy_index(e.jhat.which);
        if (j >= 0 && j < 16 && e.jhat.hat < 8) g_hat_rest[j][e.jhat.hat] &= e.jhat.value;
    }
    for (auto &[name, list] : g_bind)
        for (auto &b : list) {
            switch (e.type) {
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
                if (b.src == Src::key && !e.key.repeat && e.key.key == b.key) press(name, e.type == SDL_EVENT_KEY_DOWN);
                break;
            case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
            case SDL_EVENT_JOYSTICK_BUTTON_UP:
                if (b.src == Src::button && from(b, e.jbutton.which) && e.jbutton.button == b.index) {
                    const bool down = e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN;
                    if (down != b.held) b.held = down, press(name, down, b.scale);
                }
                break;
            case SDL_EVENT_JOYSTICK_HAT_MOTION:
                if (b.src == Src::hat && from(b, e.jhat.which) && e.jhat.hat == b.index) {
                    bool down = (hat_value(e) & b.hat_dir) != 0;
                    if (down != b.held) b.held = down, press(name, down, b.scale);
                }
                break;
            case SDL_EVENT_JOYSTICK_AXIS_MOTION:
                if ((b.src == Src::axis_neg || b.src == Src::axis_pos) && from(b, e.jaxis.which) && e.jaxis.axis == b.index) {
                    const int j = joy_index(e.jaxis.which), a = e.jaxis.axis;
                    const bool rests = j >= 0 && j < 16 && a < 16 && (b.src == Src::axis_neg ? g_rest_neg[j][a] : g_rest_pos[j][a]);
                    bool down = !rests && (b.src == Src::axis_neg ? e.jaxis.value < -16384 : e.jaxis.value > 16384);
                    if (down != b.held) b.held = down, press(name, down, b.scale);
                }
                // an analog control's position: the axis from one end to the other (reversed with a
                // negative speed)
                if (b.src == Src::axis && from(b, e.jaxis.which) && e.jaxis.axis == b.index) {
                    if (const int max = analog_max(name); max > 0) {
                        int v = (int)(((long)e.jaxis.value + 32768) * (max + 1) / 65536);
                        v = std::clamp(b.scale < 0 ? max - v : v, 0, max);
                        if (g_analog.count(name) == 0 || (int)std::lround(g_analog[name]) != v) core().set_input(name, v);
                        g_analog[name] = v;
                        g_wheel_by_keys.erase(name);
                    }
                }
                break;
            default: break;
            }
        }
}

int input_binding_event(const std::string &binding, const SDL_Event &e) {
    switch (e.type) {   // (a mouse's motion, a window's events: no binding is read for those)
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
    case SDL_EVENT_JOYSTICK_BUTTON_UP:
    case SDL_EVENT_JOYSTICK_HAT_MOTION:
    case SDL_EVENT_JOYSTICK_AXIS_MOTION: break;
    default: return 0;
    }
    Binding b;
    if (!parse_binding(binding, b)) return 0;
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        return b.src == Src::key && e.key.key == b.key ? (e.type == SDL_EVENT_KEY_DOWN ? 1 : -1) : 0;
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
    case SDL_EVENT_JOYSTICK_BUTTON_UP:
        if (b.src == Src::button && from(b, e.jbutton.which) && e.jbutton.button == b.index && !button_rests(e))
            return e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN ? 1 : -1;
        return 0;
    case SDL_EVENT_JOYSTICK_HAT_MOTION:
        if (b.src == Src::hat && from(b, e.jhat.which) && e.jhat.hat == b.index) return (hat_value(e) & b.hat_dir) ? 1 : -1;
        return 0;
    case SDL_EVENT_JOYSTICK_AXIS_MOTION:
        if ((b.src == Src::axis_neg || b.src == Src::axis_pos) && from(b, e.jaxis.which) && e.jaxis.axis == b.index)
            return (b.src == Src::axis_neg ? e.jaxis.value < -16384 : e.jaxis.value > 16384) ? 1 : -1;
        return 0;
    default: return 0;
    }
}

bool input_key_bound(const SDL_Event &e) {
    if (e.type != SDL_EVENT_KEY_DOWN && e.type != SDL_EVENT_KEY_UP) return false;
    for (const auto &[name, list] : g_bind)
        for (const Binding &b : list)
            if (b.src == Src::key && b.key == e.key.key) return true;   // (as input_event matches them)
    return false;
}

void input_update(double ms) {
    // Keyboardmania's wheels on keys or buttons: up and down move it (about MAME's KEYDELTA, 10 a
    // 60 Hz frame); let go, it goes back to the middle as fast (MAME's paddle with keys: its
    // CENTERDELTA is the KEYDELTA), or the game reads it as still pushed and keeps scrolling
    for (const char *w : {"P1 Wheel", "P2 Wheel"}) {
        const std::string n = w;
        const int dir = (g_held[n + " Up"] > 0 ? 1 : 0) - (g_held[n + " Down"] > 0 ? 1 : 0);
        if (dir) g_wheel_by_keys.insert(n);
        else if (!g_wheel_by_keys.count(n)) continue;
        double &pos = g_analog.try_emplace(n, 128.0).first->second;
        const int before = (int)std::lround(pos);
        if (dir) pos = std::clamp(pos + dir * ms * 0.6, 0.0, 255.0);
        else if (pos > 128.0) pos = std::max(pos - ms * 0.6, 128.0);
        else pos = std::min(pos + ms * 0.6, 128.0);
        if (!dir && pos == 128.0) g_wheel_by_keys.erase(n);
        if ((int)std::lround(pos) != before) core().set_input(n, (int)std::lround(pos));
    }
    // IIDX's effector sliders on keys or buttons (a digital "+" and "-"): a press moves one step of
    // the 16, from where the slider is; held, another after 0.3 s and then each 0.08 s
    for (int k = 0; k < 5; k++) {
        static int was[5];
        static double t[5];
        const std::string n = "Volume " + std::to_string(k + 1);
        const int dir = (g_held[n + " Up"] > 0 ? 1 : 0) - (g_held[n + " Down"] > 0 ? 1 : 0);
        int steps = 0;
        if (dir && dir != was[k]) steps = 1, t[k] = -220;
        else if (dir)
            for (t[k] += ms; t[k] >= 80; t[k] -= 80) steps++;
        was[k] = dir;
        if (!steps) continue;
        int now = core().input_position(n);
        if (now < 0) now = g_analog.count(n) ? (int)std::lround(g_analog[n]) : 8;
        const int to = std::clamp(now + dir * steps, 0, 15);
        if (to != now) core().set_input(n, to);
        g_analog[n] = to;
    }
    // beatmania III's effector knobs on keys or buttons ("Effect N -"/"+"). The game reads each knob
    // once a frame and takes the change of its 5-bit count (a count a PARAM's unit, PROGRAM's effect,
    // a notch of the ELEMENT switch). A press turns it one count at once; held, on after 0.3 s:
    // a PARAM 50 counts a second (its 0-100 in two seconds), PROGRAM and ELEMENT 5 (an effect at a
    // time). From where the knob is (an axis, a cabinet board); at most 8 counts at a time, so a late
    // update can't turn it past half its count, which the game would take the other way
    if (core().family() == "bm3") {
        static int was[7];
        static double t[7];
        for (int k = 0; k < 7; k++) {
            const std::string n = "Effect " + std::to_string(k + 1);
            const int dir = (g_held[n + " +"] > 0 ? 1 : 0) - (g_held[n + " -"] > 0 ? 1 : 0);
            const double every = (k == 2 || k == 3 || k == 6) ? 200.0 : 20.0;   // ms a count, held
            int steps = 0;
            if (dir && dir != was[k]) steps = 1, t[k] = -300.0;
            else if (dir)
                for (t[k] += ms; t[k] >= every; t[k] -= every) steps++;
            was[k] = dir;
            if (!steps) continue;
            int now = core().input_position(n);
            if (now < 0) now = g_analog.count(n) ? (int)std::lround(g_analog[n]) : 0;
            const int to = (now + dir * std::min(steps, 8)) & 31;
            core().set_input(n, to);
            g_analog[n] = to;
        }
    }
    // keys: the family's counts per 60 Hz frame (cab::dial_keys_per_frame: about MAME's KEYDELTA, 15,
    // for all but ee'MALL's dial), as counts a millisecond
    static std::string keys_family;
    static double keys_per_ms = 0.9;
    if (core().family() != keys_family) {
        keys_family = core().family();
        keys_per_ms = cab::dial_keys_per_frame(keys_family) * 60.0 / 1000.0;   // (15: 0.9 exactly, as before)
    }
    for (int p = 0; p < 2; p++) {
        std::string base = p == 0 ? "P1 Turntable" : "P2 Turntable";
        // keys: a button's speed times the family's (a digital turntable, as a PS2 controller's, sends
        // a button held while it turns)
        static double frac[2] = {0, 0};
        // how far a key turns it in this update: its speed times the time it counts as held, the
        // whole of the update while it is down (as before), what its press has left once let go
        auto turn = [&](int k, const char *way) {
            const std::string n = base + way;
            auto it = g_press_speed.find(n);
            double &owed = g_tt_owed[p][k];
            const double t = g_held[n] > 0 ? ms : std::min(ms, owed);
            owed = std::max(0.0, owed - ms);
            return t * (it == g_press_speed.end() ? 1.0 : it->second);
        };
        const double minus = turn(0, " -"), plus = turn(1, " +"), both = turn(2, " +/-");
        // + and - together: the last one pressed (they cancelled before). The one button for both
        // ways: its press's way, unless + or - turns it too (they say the way themselves, the one
        // button gives way; its presses still change its way)
        double v = plus && minus ? (g_tt_last[p] > 0 ? plus : -minus) : plus - minus;
        if (plus == 0 && minus == 0) v = g_tt_way[p] * both;
        frac[p] += v * keys_per_ms;
        int whole = (int)frac[p];
        frac[p] -= whole;
        if (whole) core().turntable_add(p, whole);
        // analog axis: follow its motion (wrapping, as turntable encoders do)
        for (auto &b : g_bind[base]) {
            int j = bound_joy(b);
            if (b.src != Src::axis || j < 0 || j >= (int)g_joys.size() || !g_joys[j] || j >= 16 || b.index >= 16 || g_left[j]) continue;
            // (an 8-bit axis by its steps, 255 to 0 one of them: axisturn.h. Not before the axis has said
            // where it is: SDL gives 0 until a controller's first report, which is no 8-bit value (the
            // axis taken for 16 bits for good) and made the first report a turn from the middle)
            Sint16 first;
            if (!SDL_GetJoystickAxisInitialState(g_joys[j], b.index, &first)) continue;
            if (const int d = g_axis_turn[j][b.index].turn(SDL_GetJoystickAxis(g_joys[j], b.index))) {
                double &f = g_tt_frac[p][j][b.index];
                f += d * g_tt_scale * b.scale;
                const int whole = (int)std::trunc(f);
                f -= whole;
                if (whole) core().turntable_add(p, whole);
            }
        }
    }
}

std::string input_describe() {
    std::string s;
    for (auto &[name, list] : g_bind) {
        s += "  " + name + " =";
        for (auto &b : list) {
            char buf[64];
            const std::string pad = b.dev.empty() ? "joy" + std::to_string(b.joy) : "joy[" + b.dev + "]";
            const char *P = pad.c_str();
            switch (b.src) {
            case Src::key: snprintf(buf, sizeof buf, " key:%s", SDL_GetKeyName(b.key)); break;
            case Src::button: snprintf(buf, sizeof buf, " %s:button%d", P, b.index); break;
            case Src::axis:
                if (b.scale != 1.0) snprintf(buf, sizeof buf, " %s:axis%d*%g", P, b.index, b.scale);
                else snprintf(buf, sizeof buf, " %s:axis%d", P, b.index);
                break;
            case Src::axis_neg: snprintf(buf, sizeof buf, " %s:axis%d-", P, b.index); break;
            case Src::axis_pos: snprintf(buf, sizeof buf, " %s:axis%d+", P, b.index); break;
            case Src::hat:
                snprintf(buf, sizeof buf, " %s:hat%d:%s", P, b.index,
                         b.hat_dir == SDL_HAT_UP ? "up" : b.hat_dir == SDL_HAT_DOWN ? "down" : b.hat_dir == SDL_HAT_LEFT ? "left" : "right");
                break;
            }
            s += buf;
            if (b.src != Src::axis && b.src != Src::key && b.scale != 1.0) s += "*" + std::to_string(b.scale).erase(std::to_string(b.scale).find_last_not_of('0') + 1);
        }
        s += "\n";
    }
    return s;
}

}  // namespace hk::host
