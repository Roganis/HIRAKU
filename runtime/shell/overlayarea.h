// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// A game's declared overlay areas (docs/MODS.md, "Where an overlay may sit"): the parts of its
// picture a mod may draw over while a song is played without hiding what the player needs (IIDX's
// movie between the two lane fields...), in its games/<id>/game.toml:
//
//     [[overlay_area]]
//     name = "movie"     # (optional) what it is, for the mods' scripts
//     x = 0.27           # its left, top, width and height as fractions of the game's picture
//     y = 0.0            #   (0 to 1: the same at any window size and picture mode)
//     w = 0.46
//     h = 0.66
//     screen = "song"    # (optional) only on this screen, or ["select", "result"] (shell/screens.h)
//
// Read by the shell at start and given to the mods' scripts (host/modscript.h set_areas: w.areas).
// Any number of tables up to kMost, in the order a mod should prefer them. An area with `screen` is
// given while the game is on one of its screens; the areas without are given on a screen that has
// none of its own, and whenever no screen is known (docs/MODS.md, "Which screen the game is on").
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace hk::overlayarea {

constexpr size_t kMost = 24;

struct Area {
    std::string name;
    double x = 0, y = 0, w = 0, h = 0;
    std::vector<std::string> screens;   // the screens it is for (none: any)
};

// The [[overlay_area]] tables of a game.toml's text; false with err ("game.toml:LINE: why") when one
// can't be used (none is a game with none: true, empty)
inline bool parse(const std::string &text, std::vector<Area> &out, std::string &err) {
    out.clear();
    bool in = false;
    int seen = 0;   // keys of the area being read: x 1, y 2, w 4, h 8
    int head = 0;   // its table's line
    auto done = [&]() {
        if (!in) return true;
        Area &a = out.back();
        if (seen != 15) {
            err = "game.toml:" + std::to_string(head) + ": [[overlay_area]] needs x, y, w and h (fractions of the picture)";
            return false;
        }
        if (a.w <= 0 || a.h <= 0 || a.x + a.w > 1 + 1e-9 || a.y + a.h > 1 + 1e-9) {
            err = "game.toml:" + std::to_string(head) + ": [[overlay_area]] is inside the picture (x + w and y + h at most 1, w and h above 0)";
            return false;
        }
        if (a.name.empty()) a.name = "area " + std::to_string(out.size());
        return true;
    };
    size_t at = 0;
    for (int n = 1; at < text.size(); n++) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        bool str = false;
        for (size_t i = 0; i < line.size(); i++) {   // (a comment, outside a string)
            if (line[i] == '"') str = !str;
            else if (line[i] == '#' && !str) {
                line.erase(i);
                break;
            }
        }
        const size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a == std::string::npos) continue;
        line = line.substr(a, b - a + 1);
        if (line[0] == '[') {
            if (!done()) return false;
            in = line == "[[overlay_area]]";
            if (in) {
                if (out.size() == kMost) {
                    err = "game.toml:" + std::to_string(n) + ": more than " + std::to_string(kMost) + " [[overlay_area]]s";
                    return false;
                }
                out.emplace_back();
                seen = 0, head = n;
            }
            continue;
        }
        if (!in) continue;
        const size_t eq = line.find('=');
        auto fail = [&](const std::string &why) {
            err = "game.toml:" + std::to_string(n) + ": [[overlay_area]]: " + why;
            return false;
        };
        if (eq == std::string::npos) return fail("expected key = value");
        std::string key = line.substr(0, eq), val = line.substr(eq + 1);
        key.erase(key.find_last_not_of(" \t") + 1);
        val.erase(0, val.find_first_not_of(" \t"));
        Area &ar = out.back();
        if (key == "name") {
            if (val.size() < 2 || val.front() != '"' || val.back() != '"' || val.size() > 34) return fail("'name' is a short text in quotes");
            ar.name = val.substr(1, val.size() - 2);
            continue;
        }
        if (key == "screen") {   // "song", or ["select", "result"]
            std::string list = val;
            if (!list.empty() && list.front() == '[' && list.back() == ']') list = list.substr(1, list.size() - 2);
            for (size_t p = 0; p <= list.size();) {
                size_t c = list.find(',', p);
                if (c == std::string::npos) c = list.size();
                std::string item = list.substr(p, c - p);
                item.erase(0, item.find_first_not_of(" \t"));
                item.erase(item.find_last_not_of(" \t") + 1);
                if (!item.empty()) {
                    if (item.size() < 3 || item.front() != '"' || item.back() != '"')
                        return fail("'screen' is a screen's name in quotes, or a list of them: [\"select\", \"result\"]");
                    ar.screens.push_back(item.substr(1, item.size() - 2));
                }
                p = c + 1;
            }
            if (ar.screens.empty()) return fail("'screen' names a screen");
            continue;
        }
        char *e = nullptr;
        const double v = std::strtod(val.c_str(), &e);
        if (val.empty() || *e || !std::isfinite(v) || v < 0 || v > 1) return fail("'" + key + "' is a fraction of the picture, 0 to 1");
        if (key == "x") ar.x = v, seen |= 1;
        else if (key == "y") ar.y = v, seen |= 2;
        else if (key == "w") ar.w = v, seen |= 4;
        else if (key == "h") ar.h = v, seen |= 8;
        else return fail("unknown key '" + key + "' (name, x, y, w, h, screen)");
    }
    return done();
}

// Each area's screens among the declared ones (names: the [[screen]]s'); false with err when one
// names a screen the game.toml doesn't declare
inline bool check_screens(const std::vector<Area> &areas, const std::vector<std::string> &names, std::string &err) {
    for (const Area &a : areas)
        for (const std::string &s : a.screens) {
            bool found = false;
            for (const std::string &n : names) found |= n == s;
            if (!found) {
                err = "game.toml: [[overlay_area]] \"" + a.name + "\" is for the screen \"" + s + "\", which no [[screen]] declares";
                return false;
            }
        }
    return true;
}

// The areas given on `screen` ("" none known): its own where it has some, else those for any screen
inline std::vector<const Area *> for_screen(const std::vector<Area> &areas, const std::string &screen) {
    std::vector<const Area *> own, any;
    for (const Area &a : areas) {
        if (a.screens.empty()) any.push_back(&a);
        else if (!screen.empty())
            for (const std::string &s : a.screens)
                if (s == screen) {
                    own.push_back(&a);
                    break;
                }
    }
    return own.empty() ? any : own;
}

}  // namespace hk::overlayarea
