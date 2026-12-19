// SPDX-License-Identifier: GPL-3.0-or-later
// An HTTP request's head as a game sends it to its e-AMUSEMENT server, changed on its way to a
// server given as a URL (-url): the URL's path put in front of the request line's, its Host header
// the URL's. The emulated cores' calls are changed so (eamuse/remote.cpp), and the PC games'
// connections through a port on this computer (shell/keyed.h, KeyForward).
#pragma once

#include <cstddef>
#include <cstdlib>
#include <string>

namespace hk::net {

// head: a request's head (its line, its headers, and the empty line after them if it has come).
// path ("" none): put in front of the request line's path ("/some/prefix", no '/' at its end).
// host ("" none): the first Host header's value, if it has one.
inline void http_head_rewrite(std::string &head, const std::string &path, const std::string &host) {
    const size_t line_end = head.find("\r\n");
    if (line_end == std::string::npos) return;
    if (!path.empty()) {
        const size_t sp = head.find(' ');
        if (sp != std::string::npos && sp < line_end) head.insert(sp + 1, path);
    }
    if (host.empty()) return;
    const size_t head_end = head.find("\r\n\r\n");
    for (size_t at = head.find("\r\n"); at != std::string::npos && at < head_end; at = head.find("\r\n", at + 2)) {
        static const char name[] = "host:";
        bool same = head.size() >= at + 2 + 5;
        for (size_t i = 0; same && i < 5; i++) {
            const char c = head[at + 2 + i];
            same = (c >= 'A' && c <= 'Z' ? (char)(c + 32) : c) == name[i];
        }
        if (!same) continue;
        const size_t e = head.find("\r\n", at + 2);
        head.replace(at + 2, e - at - 2, "Host: " + host);
        break;
    }
}

// The Content-Length a head gives (0 if none); -1 if it says the body is chunked, whose end this
// doesn't find
inline long long http_body_size(const std::string &head) {
    std::string low = head;
    for (char &c : low) c = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    if (const size_t te = low.find("\r\ntransfer-encoding:"); te != std::string::npos && low.find("chunked", te) < low.find("\r\n", te + 2))
        return -1;
    const size_t cl = low.find("\r\ncontent-length:");
    const long long n = cl == std::string::npos ? 0 : std::strtoll(low.c_str() + cl + 17, nullptr, 10);
    return n > 0 ? n : 0;
}

}  // namespace hk::net
