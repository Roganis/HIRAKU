// SPDX-License-Identifier: GPL-3.0-or-later
// The folders and images machine.txt names outside HIRAKU's folder (a PC game's program, data or
// contents folder; a disc's or disk's image left where it was when the game was added) that aren't
// there now: the game's folder moved, renamed, or on a drive that isn't connected. Looked at before a
// game starts (hiraku-pc, the launcher), so the player is told that, not what failed later because of
// it (2026-11-27: a PC game's folder had been moved; the messages spoke of missing movies and a link
// that couldn't be made).
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <system_error>
#include <vector>

namespace hk {

struct GonePath {
    std::string key;    // machine.txt's (program, data, contents, cd...)
    std::string path;   // as machine.txt names it
};

// machine.txt's values that are paths outside HIRAKU's folder and aren't there. Not: the relative
// ones (files in dumps/<id>/, HIRAKU's own), the drives the PC games are told of (drive, save_drive,
// data_as: Windows names in the game's world), nor the install discs (only read by an install run)
inline std::vector<GonePath> gone_paths(const std::map<std::string, std::string> &machine) {
    std::vector<GonePath> gone;
    for (const auto &[key, p] : machine) {
        if (key.find("drive") != std::string::npos || key == "data_as" || key.find("install") != std::string::npos ||
            key == "hdd_cd")
            continue;
        const bool absolute = !p.empty() && (p[0] == '/' || p[0] == '\\' || (p.size() > 2 && p[1] == ':' && (p[2] == '\\' || p[2] == '/')));
        if (!absolute) continue;
        // (not there: an answer of "no such file"; one that can't be looked at, no rights to its
        // folder, is there: what opens it says why)
        std::error_code ec;
        const bool there = std::filesystem::exists(std::filesystem::path(std::u8string(p.begin(), p.end())), ec);
        if (!there && (!ec || ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory))
            gone.push_back({key, p});
    }
    return gone;
}

// What a player is told (English: a log line, PROGRAM's, "hiraku-pc"): what isn't where it was, and
// the two ways out. Empty when nothing is gone
inline std::string gone_paths_message(const std::string &program, const std::vector<GonePath> &gone) {
    if (gone.empty()) return {};
    const auto what = [](const std::string &key) -> std::string {
        if (key == "program") return "program";
        if (key == "data") return "data";
        if (key == "contents") return "folder";
        if (key.rfind("update", 0) == 0) return "update folder";
        if (key.find("cd") != std::string::npos) return "disc image";
        if (key.find("dvd") != std::string::npos) return "DVD image";
        if (key.find("hdd") != std::string::npos) return "disk image";
        if (key == "cf") return "CompactFlash card's image";   // (Konami GS: its CHD, read where it is)
        return key;
    };
    bool folders = false;
    std::string names, paths;
    for (size_t i = 0; i < gone.size(); i++) {
        const char *sep = i == 0 ? "" : i + 1 == gone.size() ? " and " : ", ";
        names += sep + what(gone[i].key);
        paths += sep + gone[i].path;
        folders = folders || gone[i].key == "program" || gone[i].key == "data" || gone[i].key == "contents" ||
                  gone[i].key.rfind("update", 0) == 0;
    }
    const bool one = gone.size() == 1;
    return program + ": the game's " + names + (one ? " isn't" : " aren't") + " where " + (one ? "it was" : "they were") +
           " when the game was added: " + paths + (one ? " is" : " are") +
           " missing (moved, renamed, or on a drive that isn't connected?). Put " + (one ? "it" : "them") +
           " back, or add the game again from where " + (folders ? "its folder is" : one ? "it is" : "they are") + " now (the launcher: File > " +
           (folders ? "Add a game folder..." : "Add game files...") + ")";
}

}  // namespace hk
