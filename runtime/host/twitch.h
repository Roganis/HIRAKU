// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Twitch chat's lines (IRC with IRCv3 tags, as irc.chat.twitch.tv sends them), read for the mods'
// message feed (host/messages.h): a line taken apart, a chat message (PRIVMSG) out of it. Pure
// functions, no sockets: tests feed them made-up lines.
//
//   @badge-info=;color=#1E90FF;display-name=Some\sName;... :nick!nick@nick.tmi.twitch.tv PRIVMSG #chan :hello
//
// A line is never trusted: it's cut to kLine bytes before it gets here (messages.cpp), a tag
// value's escapes are undone as IRCv3 says (\: ; \s space \\ \ \r CR \n LF, any other \x x, a
// lone \ at the end dropped), and what is kept of a message is made plain by messages::plain.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace hk::twitch {

constexpr size_t kLine = 8192;   // a line's bytes at most (Twitch's tags run to ~1-2 KB; longer: dropped)

struct Irc {
    std::vector<std::pair<std::string, std::string>> tags;   // as they came, values unescaped
    std::string prefix;                                      // nick!user@host, or the server's name
    std::string command;                                     // PRIVMSG, PING, 366...
    std::vector<std::string> params;                         // the last one the trailing (after " :")
    const std::string *tag(const char *k) const {
        for (const auto &t : tags)
            if (t.first == k) return &t.second;
        return nullptr;
    }
};

inline std::string unescape(const std::string &v) {
    std::string out;
    out.reserve(v.size());
    for (size_t i = 0; i < v.size(); i++) {
        if (v[i] != '\\') {
            out += v[i];
            continue;
        }
        if (++i >= v.size()) break;   // (a lone \ at the end: dropped)
        const char e = v[i];
        out += e == ':' ? ';' : e == 's' ? ' ' : e == 'r' ? '\r' : e == 'n' ? '\n' : e;
    }
    return out;
}

// A line (without its CR LF) taken apart; false: not an IRC line (empty, no command, too long)
inline bool parse(const std::string &line, Irc &out) {
    out = Irc{};
    if (line.empty() || line.size() > kLine) return false;
    size_t at = 0;
    auto word = [&]() {   // up to the next space
        const size_t sp = line.find(' ', at);
        std::string w = line.substr(at, sp == std::string::npos ? std::string::npos : sp - at);
        at = sp == std::string::npos ? line.size() : sp;
        while (at < line.size() && line[at] == ' ') at++;
        return w;
    };
    if (line[0] == '@') {
        at = 1;
        const std::string tags = word();
        for (size_t p = 0; p <= tags.size();) {
            size_t semi = tags.find(';', p);
            if (semi == std::string::npos) semi = tags.size();
            const std::string kv = tags.substr(p, semi - p);
            if (!kv.empty()) {
                const size_t eq = kv.find('=');
                if (out.tags.size() < 64)
                    out.tags.emplace_back(kv.substr(0, eq), eq == std::string::npos ? std::string() : unescape(kv.substr(eq + 1)));
            }
            p = semi + 1;
        }
    }
    if (at < line.size() && line[at] == ':') {
        at++;
        out.prefix = word();
    }
    out.command = word();
    if (out.command.empty()) return false;
    for (char c : out.command)
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    while (at < line.size() && out.params.size() < 16) {
        if (line[at] == ':') {
            out.params.push_back(line.substr(at + 1));
            break;
        }
        out.params.push_back(word());
    }
    return true;
}

// The nick in a prefix (nick!user@host)
inline std::string nick_of(const std::string &prefix) { return prefix.substr(0, prefix.find('!')); }

// "#1E90FF" as 0x1E90FF; false: none (Twitch leaves it empty for one never set) or not a colour
inline bool colour_of(const std::string &v, uint32_t &rgb) {
    if (v.size() != 7 || v[0] != '#') return false;
    uint32_t c = 0;
    for (size_t i = 1; i < 7; i++) {
        const char h = v[i];
        const int d = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
        if (d < 0) return false;
        c = c << 4 | (uint32_t)d;
    }
    rgb = c;
    return true;
}

struct Chat {
    std::string channel;   // without its #, as the line had it
    std::string author;    // the display name, else the nick
    std::string text;      // as sent (not yet made plain: messages::plain)
    uint32_t colour = 0;
    bool has_colour = false;
    bool action = false;   // "/me ...": the text without its \x01ACTION ... \x01
};

// A chat message out of a line taken apart; false: it isn't one
inline bool chat_of(const Irc &l, Chat &out) {
    out = Chat{};
    if (l.command != "PRIVMSG" || l.params.size() < 2) return false;
    const std::string &target = l.params[0];
    if (target.size() < 2 || target[0] != '#') return false;
    out.channel = target.substr(1);
    if (const std::string *d = l.tag("display-name"); d && !d->empty()) out.author = *d;
    else out.author = nick_of(l.prefix);
    if (out.author.empty()) return false;
    if (const std::string *c = l.tag("color")) out.has_colour = colour_of(*c, out.colour);
    out.text = l.params.back();
    static const std::string kAction = "\x01" "ACTION ";
    if (out.text.compare(0, kAction.size(), kAction) == 0) {
        out.action = true;
        out.text = out.text.substr(kAction.size());
        if (!out.text.empty() && out.text.back() == '\x01') out.text.pop_back();
    }
    return true;
}

// A Twitch channel's name as the chat server takes it: its login name, 1-25 of a-z 0-9 _ (letters
// folded to lower case, a leading # and the spaces around it dropped); false: it can't be one
inline bool channel_name(std::string &name) {
    std::string n, t = name;
    t.erase(0, t.find_first_not_of(" \t"));
    t.erase(t.find_last_not_of(" \t") + 1);
    if (!t.empty() && t[0] == '#') t.erase(0, 1);
    for (char c : t) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
        n += c;
    }
    if (n.empty() || n.size() > 25) return false;
    name = n;
    return true;
}

}  // namespace hk::twitch
