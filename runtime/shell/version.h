// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// A release's number as people read it. A package's VERSION file (the release's tag less its v,
// tools/package.sh) is "1.0.0" for a stable release and "1.1.0-beta.2" for a beta (PLAN.md
// section 59); shown, a beta reads "1.1.0 beta 2". tools/update.py orders them (version_of).
// The launcher and the games' notice (runtime/host/notice.cpp) both show it this way.

#include <cctype>
#include <string>

namespace hk::version {

// "1.1.0-beta.2" or "v1.1.0-beta.2": 2; 0 for anything else (a stable release's number)
inline int beta_of(const std::string &v) {
    const size_t p = v.find("-beta.");
    if (p == std::string::npos || p + 6 >= v.size()) return 0;
    int n = 0;
    for (size_t i = p + 6; i < v.size(); i++) {
        if (!isdigit((unsigned char)v[i]) || n > 99999) return 0;
        n = n * 10 + (v[i] - '0');
    }
    return n;
}

// "v1.1.0-beta.2" -> "1.1.0 beta 2"; "v1.0.0" -> "1.0.0"; another text as it is (less a v before a digit)
inline std::string text(std::string v) {
    if (v.size() > 1 && (v[0] == 'v' || v[0] == 'V') && isdigit((unsigned char)v[1])) v.erase(0, 1);
    const int n = beta_of(v);
    if (n <= 0) return v;
    return v.substr(0, v.find("-beta.")) + " beta " + std::to_string(n);
}

}  // namespace hk::version
