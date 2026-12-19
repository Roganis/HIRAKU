// SPDX-License-Identifier: GPL-3.0-or-later
// Where a PC game's whole drive is on this machine (runtime/pc/core.cpp, map_drive=1), from its
// real data folder and the names the game gives the drive and the data. The real folders at the
// end must be the ones data_as names below the drive (contents\data, case ignored): a dump kept
// without one of them would otherwise put the drive in the folder above the dump, where the game
// could read and write whatever is there. Anything else is "" (no guess).
#pragma once
#include <cctype>
#include <string>

namespace hk::pc {

inline std::string drive_root(std::string data, const std::string &data_as, const std::string &drive) {
    auto plain = [](std::string p) {
        for (char &c : p) c = c == '/' ? '\\' : (char)std::tolower((unsigned char)c);
        while (p.size() > 3 && p.back() == '\\') p.pop_back();
        return p;
    };
    const std::string as = plain(data_as), drv = plain(drive);
    if (as.size() <= drv.size() || as.compare(0, drv.size(), drv) || as[drv.size()] != '\\') return "";
    const std::string tail = as.substr(drv.size() + 1);
    while (data.size() > 1 && (data.back() == '/' || data.back() == '\\')) data.pop_back();
    const std::string real = plain(data);
    if (real.size() <= tail.size() || real.compare(real.size() - tail.size(), tail.size(), tail) ||
        real[real.size() - tail.size() - 1] != '\\')
        return "";
    int up = 1;
    for (char c : tail) up += c == '\\';
    for (int i = 0; i < up; i++) {
        const size_t p = data.find_last_of("/\\");
        if (p == std::string::npos || p == 0) return "";
        data = data.substr(0, p);
    }
    return data;
}

}  // namespace hk::pc
