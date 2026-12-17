// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' message feed and what came with it (docs/MODS.md: "Messages", "Text settings", "Text in
// any language", "Where an overlay may sit", "Mods for every game"), on a made-up machine, with no
// network but this machine's own: Twitch's chat lines taken apart (tags, escapes, names, colours,
// actions, PING, junk, lines too long), messages made plain, the feed's queue, text settings (the
// mod.toml reader, the loader, scripts), the overlay areas of a game.toml and w.areas, a mod for
// every game, :font_text with a made-up font, and on_message end to end against a made-up chat
// server on 127.0.0.1 (made-up channel, names and lines). Nothing here is a real channel's.
//
//   test_mod_messages <scratch folder> [games/all/mods/twitch-chat]      exit 0 when all hold
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "host/messages.h"
#include "host/mods.h"
#include "host/modscript.h"
#include "host/modsettings.h"
#include "host/twitch.h"
#include "menu/font.h"
#include "shell/core.h"
#include "shell/net.h"
#include "shell/overlayarea.h"
#include "shell/screens.h"
#include "shell/gamewords.h"

namespace {

class Machine final : public hk::Core {
public:
    uint8_t ram[256] = {};
    double now = 0;
    uint64_t frame = 0;
    bool init(const Options &) override { return true; }
    const std::string &family() const override { static const std::string f = "test"; return f; }
    void set_frame_hook(FrameHook) override {}
    void set_audio_sink(AudioSink) override {}
    void set_on_fatal(std::function<void()>) override {}
    [[noreturn]] void run() override { abort(); }
    void shutdown() override {}
    void report() override {}
    double seconds() const override { return now; }
    const uint8_t *mem(uint32_t addr, uint32_t len) const override { return (uint64_t)addr + len <= sizeof ram ? ram + addr : nullptr; }
    uint64_t frame_count() const override { return frame; }
    bool set_input(const std::string &, int) override { return true; }
    void turntable_add(int, int) override {}
    const std::vector<uint8_t> &lamp_state() const override { static const std::vector<uint8_t> none; return none; }
    uint64_t lamp_changes() const override { return 0; }
    std::vector<std::string> mod_capabilities() const override { return {}; }
    std::vector<std::string> mod_registers() const override { return {}; }
    bool mod_big_endian() const override { return false; }
    bool mod_hook(uint32_t, ModHook, void *, const std::string &, std::string &) override { return true; }
};
Machine g_machine;

int failed = 0;
void check(bool ok, const std::string &what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what.c_str());
    failed += !ok;
}
bool has(const std::string &s, const std::string &part) { return s.find(part) != std::string::npos; }

std::string g_root;
// a mod of its own folder (its mod.toml whole, and mod.lua)
std::string mod(const std::string &where, const std::string &toml, const std::string &lua) {
    const std::string dir = g_root + "/" + where;
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/mod.toml") << toml;
    if (!lua.empty()) std::ofstream(dir + "/mod.lua") << lua;
    return dir;
}
std::string load(const std::vector<std::string> &dirs, const std::string &game = "test") {
    hk::mods::clear();
    memset(g_machine.ram, 0, sizeof g_machine.ram);
    g_machine.now = 0, g_machine.frame = 0;
    std::string err;
    return hk::mods::load(dirs, game, g_root, err) ? std::string() : (err.empty() ? std::string("(refused, no message)") : err);
}
void frames(int n, bool draw = true) {
    for (int i = 0; i < n; i++) {
        g_machine.frame++;
        g_machine.now += 1.0 / 60;
        hk::modscript::frame(g_machine.frame, 16, 16, draw);
    }
}
std::string stopped() {
    std::string s;
    for (const std::string &l : hk::modscript::stopped()) s += l + "\n";
    return s;
}

// ---- a made-up chat server on 127.0.0.1 -----------------------------------------------------------
// Answers as Twitch's does (the welcome, the join's 366), then sends `lines`; a PING and the PONG it
// gets back; closes when told, and counts the connections and what the client said
struct Server {
    int listen_fd = -1, port = 0;
    std::atomic<bool> stop{false}, close_now{false};
    std::atomic<int> connections{0}, pongs{0};
    std::vector<std::string> lines;
    std::string heard;   // all the client sent (the first connection)
    std::mutex heard_lock;
    std::thread t;
    bool start() {
        hk::net::start();
        listen_fd = hk::net::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd < 0) return false;
        hk::net::set_int(listen_fd, SOL_SOCKET, SO_REUSEADDR, 1);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (bind(listen_fd, (sockaddr *)&a, sizeof a) != 0 || listen(listen_fd, 4) != 0) return false;
        socklen_t len = sizeof a;
        getsockname(listen_fd, (sockaddr *)&a, &len);
        port = ntohs(a.sin_port);
        t = std::thread([this] { run(); });
        return true;
    }
    void send_all(int fd, const std::string &s) {
        for (size_t at = 0; at < s.size();) {
            const ssize_t n = hk::net::send(fd, s.data() + at, s.size() - at);
            if (n <= 0) return;
            at += (size_t)n;
        }
    }
    void run() {
        while (!stop) {
            pollfd p = hk::net::watch(listen_fd, POLLIN);
            if (hk::net::poll(&p, 1, 100) <= 0) continue;
            const int fd = hk::net::accept(listen_fd);
            if (fd < 0) continue;
            const int n = ++connections;
            std::string got;
            char b[2048];
            // its login and JOIN, then the welcome, the join, the lines, a PING
            for (int k = 0; k < 50 && !has(got, "JOIN"); k++) {
                pollfd q = hk::net::watch(fd, POLLIN);
                if (hk::net::poll(&q, 1, 100) > 0) {
                    const ssize_t r = hk::net::recv(fd, b, sizeof b);
                    if (r <= 0) break;
                    got.append(b, (size_t)r);
                }
            }
            if (n == 1) {
                std::lock_guard<std::mutex> lock(heard_lock);
                heard = got;
            }
            send_all(fd, ":tmi.twitch.tv 001 justinfan1 :Welcome, GLHF!\r\n:tmi.twitch.tv 376 justinfan1 :>\r\n");
            send_all(fd, ":justinfan1!justinfan1@justinfan1.tmi.twitch.tv JOIN #madeupchannel\r\n"
                         ":justinfan1.tmi.twitch.tv 366 justinfan1 #madeupchannel :End of /NAMES list\r\n");
            if (n == 1)
                for (const std::string &l : lines) send_all(fd, l);
            send_all(fd, "PING :tmi.twitch.tv\r\n");
            // read until told to close (or stopped), counting PONGs
            std::string more;
            while (!stop && !(close_now && n == 1)) {
                pollfd q = hk::net::watch(fd, POLLIN);
                if (hk::net::poll(&q, 1, 50) <= 0) continue;
                const ssize_t r = hk::net::recv(fd, b, sizeof b);
                if (r <= 0) break;
                more.append(b, (size_t)r);
                for (size_t at; (at = more.find("PONG")) != std::string::npos;) more.erase(0, at + 4), pongs++;
            }
            hk::net::close(fd);
        }
        hk::net::close(listen_fd);
    }
    ~Server() {
        stop = true;
        if (t.joinable()) t.join();
    }
};

bool wait_for(const std::function<bool()> &ok, int ms) {
    for (int k = 0; k < ms / 10; k++) {
        if (ok()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return ok();
}

// a made-up font file (menu/font.h, one size, line 10): 'A' a 4 x 8 block (advance 5), U+3042 (a
// Japanese letter) an 8 x 8 block (advance 10), the space (advance 3), and the ellipsis (advance 6)
std::vector<uint8_t> made_up_font() {
    std::vector<uint8_t> f;
    auto u32 = [&](uint32_t v) { for (int k = 0; k < 4; k++) f.push_back((uint8_t)(v >> (8 * k))); };
    auto u16 = [&](int v) { f.push_back((uint8_t)(v & 0xff)), f.push_back((uint8_t)(v >> 8 & 0xff)); };
    const char head[8] = {'H', 'K', 'M', 'F', '1', 0, 0, 0};
    f.insert(f.end(), head, head + 8);
    u32(1), u32(10), u32(4);
    struct G { uint32_t c; int adv, w, h; };
    const G gs[] = {{'A', 5, 4, 8}, {0x3042, 10, 8, 8}, {' ', 3, 0, 0}, {0x2026, 6, 4, 1}};
    uint32_t at = 0;
    for (const G &g : gs) {
        u32(g.c), u16(g.adv), u16(0), u16(1), u16(g.w), u16(g.h), u32(at);
        at += (uint32_t)(g.w * g.h);
    }
    u32(at);
    for (uint32_t i = 0; i < at; i++) f.push_back(255);
    return f;
}


// two TCP ports in a row nothing listens on: the first for the mod's local server, probed as
// runtime/host/messages.cpp takes it (127.0.0.1; SO_REUSEADDR on Linux, SO_EXCLUSIVEADDRUSE on
// Windows), the second for the one held here as another program's, probed as it is held (a plain
// bind). 28000-31999: below 32768, outside the ports Linux (32768-60999) and Windows (49152-65535)
// give outgoing connections, so no connection of another program's can hold one, and apart from
// test_room's 20000-27999; from the clock, so two runs side by side start apart; a pair taken: the
// next pair. 0 if none is free
int free_ports() {
    constexpr int first = 28000, pairs = 2000;
    const int start = (int)(std::chrono::steady_clock::now().time_since_epoch().count() / 1000 % pairs);
    auto free_one = [](int port, bool as_server) {
        const int fd = hk::net::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return false;
        if (as_server) {
#ifndef _WIN32
            hk::net::set_int(fd, SOL_SOCKET, SO_REUSEADDR, 1);
#else
            hk::net::set_int(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#endif
        }
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons((uint16_t)port);
        const bool ok = bind(fd, (sockaddr *)&a, sizeof a) == 0 && listen(fd, 1) == 0;
        hk::net::close(fd);
        return ok;
    };
    for (int i = 0; i < pairs; i++) {
        const int port = first + (start + i) % pairs * 2;
        if (free_one(port, true) && free_one(port + 1, false)) return port;
    }
    return 0;
}

// A raw HTTP request to 127.0.0.1:port: the status it answers (0: none, the connection dropped)
int http(int port, const std::string &raw, int wait_ms = 3000) {
    const int fd = hk::net::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    if (fd < 0 || !hk::net::connect_within(fd, (sockaddr *)&a, sizeof a, 1000)) {
        if (fd >= 0) hk::net::close(fd);
        return -1;
    }
    hk::net::send(fd, raw.data(), raw.size());
    std::string got;
    char b[512];
    for (int k = 0; k < wait_ms / 50; k++) {
        pollfd p = hk::net::watch(fd, POLLIN);
        if (hk::net::poll(&p, 1, 50) <= 0) continue;
        const ssize_t n = hk::net::recv(fd, b, sizeof b);
        if (n <= 0) break;
        got.append(b, (size_t)n);
    }
    hk::net::close(fd);
    return got.rfind("HTTP/1.1 ", 0) == 0 ? atoi(got.c_str() + 9) : 0;
}
std::string post(const std::string &body, const std::string &extra = "", const std::string &path = "/messages") {
    return "POST " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
           "\r\n" + extra + "\r\n" + body;
}
}  // namespace

hk::Core &hk::core() { return g_machine; }

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    g_root = argc > 1 ? argv[1] : (fs::temp_directory_path() / "hk-mod-messages-test").string();
    fs::remove_all(g_root);
    fs::create_directories(g_root + "/user");   // (a portable folder: the settings in its user/data)
    static uint8_t font8[96][8];
    for (int c = 1; c < 96; c++)
        for (int y = 0; y < 8; y++) font8[c][y] = 0xff;
    hk::modscript::set_font(font8);
    hk::mods::offer("draw");
    hk::mods::offer("actions");
    hk::mods::offer("fonts");

    // ---- Twitch's lines ---------------------------------------------------------------------------
    using namespace hk::twitch;
    Irc irc;
    Chat chat;
    check(parse("@badge-info=;color=#1E90FF;display-name=Made\\sUp\\:Name\\\\x;emotes= :madeup!madeup@madeup.tmi.twitch.tv PRIVMSG #somechan :hello there",
                irc) && chat_of(irc, chat),
          "a PRIVMSG with tags is a chat message");
    check(chat.channel == "somechan" && chat.text == "hello there", "... its channel and text");
    check(chat.author == "Made Up;Name\\x", "... its display name, IRCv3 escapes undone (\\s \\: \\\\) (" + chat.author + ")");
    check(chat.has_colour && chat.colour == 0x1E90FF, "... its colour");
    check(parse(":nick!nick@nick.tmi.twitch.tv PRIVMSG #somechan :no tags here", irc) && chat_of(irc, chat) && chat.author == "nick" && !chat.has_colour,
          "no tags: the nick is the author, no colour");
    check(parse("@color=;display-name= :nick2!nick2@h PRIVMSG #c :x", irc) && chat_of(irc, chat) && chat.author == "nick2" && !chat.has_colour,
          "empty display-name and colour: the nick, no colour");
    check(parse("@color=#12345G;display-name=a :a!a@h PRIVMSG #c :x", irc) && chat_of(irc, chat) && !chat.has_colour, "a colour that isn't one: none");
    check(parse(":a!a@h PRIVMSG #c :\x01" "ACTION waves\x01", irc) && chat_of(irc, chat) && chat.action && chat.text == "waves", "/me: an action, its text");
    check(parse("PING :tmi.twitch.tv", irc) && irc.command == "PING" && irc.params.size() == 1 && irc.params[0] == "tmi.twitch.tv", "PING and its word");
    check(parse(":tmi.twitch.tv 366 justinfan1 #c :End of /NAMES list", irc) && irc.command == "366" && irc.params[1] == "#c", "366 (joined)");
    check(!parse("", irc) && !parse("@only-tags", irc) && !parse(":prefix-only", irc) && !parse("lower case", irc), "junk lines refused");
    check(!parse(std::string(kLine + 1, 'A'), irc), "a line over " + std::to_string(kLine) + " bytes refused");
    check(parse(":a!a@h PRIVMSG c :x", irc) && !chat_of(irc, chat), "a PRIVMSG not to a #channel isn't chat");
    check(parse("@display-name=x\\ :a!a@h PRIVMSG #c :y", irc) && chat_of(irc, chat) && chat.author == "x", "a lone \\ at a tag's end dropped");
    std::string ch = " #Made_Up9 ";
    check(channel_name(ch) && ch == "made_up9", "a channel's name: # and spaces dropped, lower case (" + ch + ")");
    for (const char *bad : {"", "#", "bad name", "bad-name", "a234567890123456789012345x", "caf\xc3\xa9"}) {
        std::string b = bad;
        check(!channel_name(b), std::string("not a channel's name: \"") + bad + "\"");
    }

    // ---- plain text ------------------------------------------------------------------------------
    using hk::messages::plain;
    check(plain("a\tb\nc\rd\x01" "e\x7f" "f", 100) == "a b c de" "f", "control characters dropped, tab and line ends a space");
    check(plain("  many    spaces  ", 100) == "many spaces", "spaces run together, none at the ends");
    check(plain("x\xe2\x80\xaey\xe2\x80\x8bz\xef\xbb\xbf", 100) == "xyz", "direction overrides and unseen joiners dropped");
    check(plain("\xc3\xa9t\xc3\xa9 \xe3\x81\x82", 100) == "\xc3\xa9t\xc3\xa9 \xe3\x81\x82", "accents and Japanese kept");
    check(plain("a\xff" "b\xc3", 100) == "a\xef\xbf\xbd" "b\xef\xbf\xbd", "broken UTF-8: U+FFFD");
    check(plain("\xc0\xaf", 100) == "\xef\xbf\xbd\xef\xbf\xbd", "an overlong form: U+FFFD");
    check(plain("abcdef", 3) == "abc\xe2\x80\xa6", "cut to its length, an ellipsis after");
    check(plain("abc", 3) == "abc", "at its length: as it is");

    // ---- the feed ---------------------------------------------------------------------------------
    hk::messages::Feed feed;
    for (int i = 0; i < 70; i++) {
        hk::messages::Message m;
        m.source = "twitch", m.channel = "c", m.author = "a", m.text = std::to_string(i);
        feed.push(m);
    }
    std::vector<hk::messages::Message> got;
    check(feed.waiting() == hk::messages::kQueue && feed.dropped() == 6, "the queue keeps the newest 64, the 6 oldest dropped");
    check(feed.take(got, 10) == 10 && got.front().text == "6" && got.back().text == "15", "taken oldest first, as many as asked");
    got.clear();
    feed.take(got, 100);
    check(got.size() == 54 && got.back().text == "69" && feed.waiting() == 0, "the rest");

    // ---- text settings: the reader --------------------------------------------------------------
    using namespace hk::modsettings;
    auto defs = [](const std::string &toml, std::string &err) {
        try {
            return read(toml, "x/mod.toml");
        } catch (const std::exception &e) {
            err = e.what();
            return Defs{};
        }
    };
    std::string err;
    Defs d = defs("[[setting]]\nname = \"chan\"\nkind = \"text\"\nmax_length = 10\nchars = \"a-z0-9_\"\ndefault = \"abc\"\n", err);
    check(err.empty() && d.settings.size() == 1 && d.settings[0].text && d.settings[0].text_dflt == "abc" && d.settings[0].max_length == 10,
          "a text setting: kind, default, max_length, chars" + (err.empty() ? "" : ": " + err));
    std::string v = " ok_1 ", why;
    check(text_value(d.settings[0], v, why) && v == "ok_1", "a value in its characters, spaces around dropped");
    v = "Upper";
    check(!text_value(d.settings[0], v, why) && has(why, "a-z0-9_"), "a character chars doesn't allow: refused (" + why + ")");
    v = "a234567890x";
    check(!text_value(d.settings[0], v, why) && has(why, "10 characters"), "over max_length: refused");
    Defs free_text = defs("[[setting]]\nname = \"t\"\nkind = \"text\"\n", err);
    v = "caf\xc3\xa9 \xe3\x81\x82";
    check(text_value(free_text.settings[0], v, why) && free_text.settings[0].max_length == 64, "no chars: any text (accents, Japanese), 64 characters by default");
    v = "a\x01" "b";
    check(!text_value(free_text.settings[0], v, why), "a control character: refused");
    err.clear();
    defs("[[setting]]\nname = \"t\"\nkind = \"text\"\nmin = 1\n", err);
    check(has(err, "unknown key 'min'"), "a text setting has no min (" + err + ")");
    err.clear();
    defs("[[setting]]\nname = \"t\"\nkind = \"text\"\n[[action]]\nname = \"a\"\nbinding = \"key:F1\"\nsetting = \"t\"\ndo = \"up\"\n", err);
    check(has(err, "text setting"), "an action on a text setting: refused (" + err + ")");
    err.clear();
    defs("[[setting]]\nname = \"t\"\nkind = \"text\"\ndefault = \"x\x01\"\n", err);
    check(has(err, "control character"), "a default it doesn't take: refused");
    err.clear();
    Defs md = defs("game = \"*\"\nrequires = [\"messages\"]\n[[setting]]\nname = \"c\"\nkind = \"text\"\n[[messages]]\nsource = \"twitch\"\nchannel = \"setting:c\"\n", err);
    check(err.empty() && md.messages.size() == 1 && md.messages[0].setting == "c" && md.game == "*" && md.needs.size() == 1,
          "[[messages]] read: its source and setting, the mod's game and requires" + (err.empty() ? "" : ": " + err));
    err.clear();
    defs("[[messages]]\nsource = \"elsewhere\"\nchannel = \"x\"\n", err);
    check(has(err, "no message source"), "a source HIRAKU hasn't: refused (" + err + ")");
    err.clear();
    defs("[[setting]]\nname = \"c\"\nmin = 0\nmax = 1\ndefault = 0\n[[messages]]\nsource = \"twitch\"\nchannel = \"setting:c\"\n", err);
    check(has(err, "no text [[setting]]"), "a channel from a number setting: refused (" + err + ")");

    // ---- overlay areas (game.toml) --------------------------------------------------------------
    std::vector<hk::overlayarea::Area> areas;
    check(hk::overlayarea::parse("id = \"x\"\n[pc]\nexe = \"a\"\n", areas, err) && areas.empty(), "a game.toml with none: none");
    check(hk::overlayarea::parse("[roms]\na = 1\n[[overlay_area]]\nname = \"movie\"   # its movie\nx = 0.27\ny = 0\nw = 0.46\nh = 0.66\n"
                                 "[[overlay_area]]\nx = 0.8\ny = 0.1\nw = 0.2\nh = 0.5\n[other]\nx = 5\n",
                                 areas, err) &&
              areas.size() == 2 && areas[0].name == "movie" && areas[0].x == 0.27 && areas[0].h == 0.66 && areas[1].name == "area 2",
          "two areas, a name and none, other tables left alone" + (err.empty() ? "" : ": " + err));
    check(!hk::overlayarea::parse("[[overlay_area]]\nx = 0.5\ny = 0\nw = 0.6\nh = 1\n", areas, err) && has(err, "inside the picture"),
          "an area past the picture's edge: refused (" + err + ")");
    check(!hk::overlayarea::parse("[[overlay_area]]\nx = 0.5\ny = 0\nw = 0.2\n", areas, err) && has(err, "needs x, y, w and h"), "an area without h: refused");
    check(!hk::overlayarea::parse("[[overlay_area]]\nx = 1.5\n", areas, err) && has(err, "0 to 1"), "a number outside 0..1: refused");
    check(!hk::overlayarea::parse("[[overlay_area]]\nx = 0\ny = 0\nw = 1\nh = 1\nz = 0\n", areas, err) && has(err, "unknown key"), "an unknown key: refused");

    // ---- which screen the game is on (game.toml [[screen]]) ---------------------------------------
    {
        using namespace hk::screens;
        std::vector<Screen> sc;
        const std::string toml = "id = \"x\"\n[[screen]]\nname = \"song\"\naddress = 0x10\nsize = 1\nvalue = 3\n"
                                 "[[screen]]\nname = \"select\"\naddress = 0x10\nsize = 1\nvalues = [1, 2]\n"
                                 "[[screen]]\nname = \"result\"\naddress = 0x14\nsize = 2\nmin = 0x100\nmax = 0x1ff\nmask = 0xffff\n"
                                 "[[screen]]\nname = \"song\"\naddress = 0x18\nchanging = true\n"
                                 "[[overlay_area]]\nx = 0\ny = 0\nw = 0.5\nh = 0.5\nscreen = \"song\"\n"
                                 "[[overlay_area]]\nname = \"menus\"\nx = 0.5\ny = 0\nw = 0.5\nh = 0.5\nscreen = [\"select\", \"result\"]\n"
                                 "[[overlay_area]]\nname = \"corner\"\nx = 0.8\ny = 0.8\nw = 0.2\nh = 0.2\n";
        check(parse(toml, sc, err) && sc.size() == 4 && sc[0].values == std::vector<uint32_t>{3} && sc[1].values.size() == 2 && sc[2].has_min && sc[3].changing,
              "[[screen]]s read: value, values, min/max with a mask, changing" + (err.empty() ? "" : ": " + err));
        check(words(sc) == std::vector<uint32_t>{0x10, 0x14, 0x18}, "the words they look at, each once");
        std::vector<hk::overlayarea::Area> ar;
        check(hk::overlayarea::parse(toml, ar, err) && ar.size() == 3 && ar[0].screens == std::vector<std::string>{"song"} && ar[1].screens.size() == 2 && ar[2].screens.empty(),
              "areas' screen: one, a list, none");
        check(hk::overlayarea::check_screens(ar, {"song", "select", "result"}, err), "... each a screen declared");
        check(!hk::overlayarea::check_screens(ar, {"song"}, err) && has(err, "\"select\", which no [[screen]] declares"), "an area for a screen not declared: refused (" + err + ")");
        check(hk::overlayarea::for_screen(ar, "song").size() == 1 && hk::overlayarea::for_screen(ar, "song")[0]->x == 0, "on the song: its own area");
        check(hk::overlayarea::for_screen(ar, "title").size() == 1 && hk::overlayarea::for_screen(ar, "title")[0]->name == "corner" &&
                  hk::overlayarea::for_screen(ar, "")[0]->name == "corner",
              "on a screen with none of its own, or none known: the areas for any screen");
        struct Bad { const char *toml, *says; };
        for (const Bad &b : {Bad{"[[screen]]\nname = \"s\"\nvalue = 1\n", "needs an address"},
                             Bad{"[[screen]]\naddress = 1\nvalue = 1\n", "needs a name"},
                             Bad{"[[screen]]\nname = \"s\"\naddress = 1\n", "needs one of"},
                             Bad{"[[screen]]\nname = \"s\"\naddress = 1\nvalue = 1\nchanging = true\n", "needs one of"},
                             Bad{"[[screen]]\nname = \"two words\"\naddress = 1\nvalue = 1\n", "'name' is a name"},
                             Bad{"[[screen]]\nname = \"s\"\naddress = 1\nsize = 3\nvalue = 1\n", "'size' is 1, 2 or 4"},
                             Bad{"[[screen]]\nname = \"s\"\naddress = 1\nsize = 1\nvalue = 300\n", "larger than its size"},
                             Bad{"[[screen]]\nname = \"s\"\naddress = 1\nvalue = -1\n", "'value' is a number"},
                             Bad{"[[screen]]\nname = \"s\"\naddress = 1\nwhen = 1\n", "unknown key 'when'"}}) {
            check(!parse(b.toml, sc, err) && has(err, b.says) && has(err, "game.toml:"), std::string("a bad [[screen]] refused: ") + err);
        }
        // followed frame by frame: a result holds 3 frames before it is the screen
        parse(toml, sc, err);
        uint8_t mem[32] = {};
        auto read = [&](uint32_t a, int size, uint32_t &v) {
            v = 0;
            for (int i = 0; i < size; i++) v |= (uint32_t)mem[a + i] << (8 * i);
            return true;
        };
        Follow g;
        g.set(sc);
        std::vector<std::string> got;
        auto run = [&](int n) {
            for (int k = 0; k < n; k++) got.push_back(g.step(read));
        };
        mem[0x10] = 2;
        run(3);
        check(got[0].empty() && got[1].empty() && got[2] == "select", "select after its third frame running");
        got.clear();
        mem[0x10] = 3;
        run(1);
        mem[0x10] = 2;
        run(2);
        check(got[0] == "select" && got[2] == "select", "a value held for one frame only doesn't move it");
        got.clear();
        mem[0x10] = 0;
        mem[0x14] = 0x50, mem[0x15] = 0x01;
        run(3);
        check(got[2] == "result", "a halfword in its min..max: result");
        got.clear();
        mem[0x14] = mem[0x15] = 0;
        for (int k = 0; k < 12; k++) {
            mem[0x18] = (uint8_t)k;   // (a clock: changing each frame)
            run(1);
        }
        std::string g12;
        for (const std::string &x : got) g12 += (x.empty() ? std::string("-") : x) + " ";
        check(got[1] != "song" && got[4] == "song" && got[11] == "song", "a word changing frame after frame: song (" + g12 + ")");
        got.clear();
        run(12);
        check(got[3] == "song" && got[11].empty(), "... it stops: no screen, a few frames on");
    }

    // ---- the loader: a mod for every game, a text setting, the feed only when asked ----------------
    const std::string chat_lua =
        "got = {}\n"
        "function on_message(m) got[#got + 1] = m; hk.log('got ' .. #got) end\n"
        "function on_frame()\n"
        "  assert(hk.setting('channel') == 'MadeUpChannel', 'the text setting: ' .. tostring(hk.setting('channel')))\n"
        "  assert(not pcall(hk.set_setting, 'channel', 1), 'a text setting is not set by a script')\n"
        "end\n"
        "function draw_window(w)\n"
        "  areas = w.areas\n"
        "  fonts = w.fonts\n"
        "  for i, m in ipairs(got) do w:font_text(0, i * 10, m.author .. ': ' .. m.text, m.colour or 0xffffff, 10, 30) end\n"
        "end\n";
    const std::string chat_toml = "name = \"Chat\"\ngame = \"*\"\napi = 1\nrequires = [\"script\", \"draw\", \"fonts\", \"settings\", \"choose\", \"messages\"]\n"
                                  "script = \"mod.lua\"\n[[messages]]\nsource = \"twitch\"\nchannel = \"setting:channel\"\n"
                                  "[[setting]]\nname = \"channel\"\nkind = \"text\"\nmax_length = 25\nchars = \"a-zA-Z0-9_\"\n"
                                  "[[setting]]\nname = \"size\"\nchoices = [\"Small\", \"Large\"]\n";
    const std::string all_mod = mod("games/all/mods/chat", chat_toml, chat_lua);
    // no channel set: loads, no source started, one line said
    std::string e = load({all_mod}, "anygame");
    check(e.empty(), "a mod for every game loads for any game (\"anygame\")" + (e.empty() ? "" : ": " + e));
    check(hk::messages::running() == 0, "no channel set: no source read (no thread, no socket)");
    // a mod without [[messages]]: nothing read either
    e = load({mod("plain", "name = \"P\"\ngame = \"test\"\napi = 1\nrequires = [\"script\"]\nscript = \"mod.lua\"\n", "function on_frame() end\n")});
    check(e.empty() && hk::messages::running() == 0, "a mod that doesn't ask: no source read");
    e = load({mod("no-msgs", "name = \"N\"\ngame = \"test\"\napi = 1\nrequires = [\"script\"]\nscript = \"mod.lua\"\n", "function on_message(m) end\n")});
    check(has(e, "\"messages\""), "on_message without \"messages\" in requires: refused (" + e + ")");
    e = load({mod("msgs-no-fn", "name = \"N\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"messages\"]\nscript = \"mod.lua\"\n"
                                "[[messages]]\nsource = \"twitch\"\nchannel = \"abc\"\n", "function on_frame() end\n")});
    check(has(e, "no on_message"), "[[messages]] and no on_message: refused (" + e + ")");
    e = load({mod("games/all/mods/patcher", "name = \"X\"\ngame = \"*\"\napi = 1\n[[patch]]\naddress = 0x10\noriginal = \"00\"\nreplace = \"01\"\n", "")});
    check(has(e, "changes nothing of a game's own"), "a mod for every game with a [[patch]]: refused (" + e + ")");
    e = load({mod("games/all/mods/memory", "name = \"X\"\ngame = \"*\"\napi = 1\nrequires = [\"script\", \"memory\"]\nscript = \"mod.lua\"\n", "function on_frame() end\n")});
    check(has(e, "can't need \"memory\""), "a mod for every game needing memory: refused (" + e + ")");
    e = load({mod("other", "name = \"O\"\ngame = \"othergame\"\n", "")}, "anygame");
    check(has(e, "this mod is for othergame"), "a mod for another game is still refused");
    // the channel kept in the mods-for-every-game settings: <data>/mod-settings/all/chat.txt
    fs::create_directories(g_root + "/user/data/mod-settings/all");
    std::ofstream(g_root + "/user/data/mod-settings/all/chat.txt") << "channel=MadeUpChannel\n";
    hk::messages::set_twitch_server("127.0.0.1:1");   // (nothing listens: it fails, waits, tries again; stopped below)
    e = load({all_mod}, "anygame");
    check(e.empty() && hk::messages::running() == 1, "the channel kept in mod-settings/all: its source read" + (e.empty() ? "" : ": " + e));
    {
        const auto t0 = std::chrono::steady_clock::now();
        hk::mods::clear();   // (stops it)
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        check(hk::messages::running() == 0 && ms < 2000, "stopped at once while it waits to try again (" + std::to_string((int)ms) + " ms)");
    }
    hk::mods::clear();
    hk::mods::override_setting("channel=bad name");
    e.clear();
    if (std::string why; !hk::mods::load({all_mod}, "anygame", g_root, why)) e = why;
    check(has(e, "--mod-setting channel=bad name") && has(e, "a-zA-Z0-9_"), "--mod-setting: a text it doesn't take refuses the run (" + e + ")");

    // ---- on_message end to end, against a made-up chat server -------------------------------------
    Server srv;
    const std::string big(9000, 'x');
    srv.lines = {
        "@color=#FF0000;display-name=Made\\sUp :madeup!madeup@madeup.tmi.twitch.tv PRIVMSG #madeupchannel :first line\r\n",
        "@color=;display-name=accent_user :accent_user!accent_user@h PRIVMSG #madeupchannel :caf\xc3\xa9 \xc3\xa0 la cr\xc3\xa8me\r\n",
        "@color=#00FF00;display-name=\xe3\x81\x82\xe3\x81\x84 :jp_user!jp_user@h PRIVMSG #madeupchannel :\xe3\x81\x93\xe3\x82\x93\xe3\x81\xab\xe3\x81\xa1\xe3\x81\xaf\r\n",
        "this is not irc\r\n",
        "@x=" + big + " :a!a@h PRIVMSG #madeupchannel :too long\r\n",
        ":ctl!ctl@h PRIVMSG #madeupchannel :bell\x07 and\x1b[31m escape\r\n",
        ":other!other@h PRIVMSG #anotherchannel :not ours\r\n",
        ":act!act@h PRIVMSG #madeupchannel :\x01" "ACTION dances\x01\r\n",
    };
    check(srv.start(), "a made-up chat server on 127.0.0.1:" + std::to_string(srv.port));
    hk::messages::set_twitch_server("127.0.0.1:" + std::to_string(srv.port));
    hk::modscript::set_view(0, 0, 40, 20, 40, 20);
    std::vector<hk::modscript::Area> given = {{"movie", 0.25, 0, 0.5, 0.5}};
    hk::modscript::set_areas(given);
    // a second mod, the game's own, listening to the same channel: it checks each message's fields
    // into the machine's RAM (byte 0: messages, 1: fields as expected)
    const std::string check_mod = mod("checker", "name = \"Checker\"\ngame = \"anygame\"\napi = 1\n"
        "requires = [\"script\", \"memory\", \"messages\"]\nscript = \"mod.lua\"\n[[messages]]\nsource = \"twitch\"\nchannel = \"#MadeUpChannel\"\n",
        "local want = {\n"
        "  {author = 'Made Up', text = 'first line', colour = 0xFF0000},\n"
        "  {author = 'accent_user', text = 'caf\u{e9} \u{e0} la cr\u{e8}me'},\n"
        "  {author = '\u{3042}\u{3044}', text = '\u{3053}\u{3093}\u{306b}\u{3061}\u{306f}', colour = 0x00FF00},\n"
        "  {author = 'ctl', text = 'bell and[31m escape'},\n"
        "  {author = 'act', text = 'dances', action = true},\n"
        "}\n"
        "local n, ok = 0, 0\n"
        "function on_message(m)\n"
        "  n = n + 1\n"
        "  local w = want[n]\n"
        "  if w and m.source == 'twitch' and m.channel == 'madeupchannel' and m.author == w.author and m.text == w.text\n"
        "     and m.colour == w.colour and m.action == (w.action or false) and type(m.time) == 'number' then ok = ok + 1\n"
        "  else hk.log('message ' .. n .. ' not as expected') end\n"
        "  hk.write8(0, n) hk.write8(1, ok)\n"
        "end\n");
    e = load({all_mod, check_mod}, "anygame");
    check(e.empty() && hk::messages::running() == 1, "with the channel set: its source read, once for two mods" + (e.empty() ? "" : ": " + e));
    // the frames go on while the messages come (never waited for)
    const bool came = wait_for([] {
        frames(1);
        return hk::messages::feed().pushed() >= 5;
    }, 5000);
    frames(2);
    check(came, "the server's chat lines came while the frames ran (" + std::to_string(hk::messages::feed().pushed()) + ")");
    {
        std::lock_guard<std::mutex> lock(srv.heard_lock);
        check(has(srv.heard, "NICK justinfan") && has(srv.heard, "JOIN #madeupchannel\r\n") && has(srv.heard, "CAP REQ :twitch.tv/tags"),
              "it logged in anonymously (justinfan), asked for tags and joined the channel, lower case");
        check(!has(srv.heard, "PASS") && !has(srv.heard, "PRIVMSG"), "it sent no password and no message");
    }
    check(wait_for([&] { return srv.pongs > 0; }, 2000), "PING answered with PONG");
    check(stopped().empty(), "the script runs on" + (stopped().empty() ? "" : ": " + stopped()));
    // what on_message got: read back through the script's own table, via a callback of its own
    {
        std::string all;
        for (const std::string &l : hk::modscript::report_lines()) all += l + "\n";
        check(has(all, "on_message: 5 calls"), "on_message called five times: the junk, the long line and another channel's left out");
    }
    check(g_machine.ram[0] == 5 && g_machine.ram[1] == 5, "each message as sent: author, text (accents, Japanese, controls dropped), colour, action (" +
                                                           std::to_string(g_machine.ram[1]) + " of " + std::to_string(g_machine.ram[0]) + ")");
    // the window layer: the texts drawn (8x8 font: no real font yet), each cut to 30 pixels
    {
        const auto &pieces = hk::modscript::window_pieces();
        int texts = 0;
        for (const auto &p : pieces) texts += p.h == 8 && p.w <= 30;
        check(texts >= 5, "five texts drawn, cut to their width (" + std::to_string(texts) + ")");
    }
    // the connection closed: the source connects again
    srv.close_now = true;
    check(wait_for([&] { return srv.connections >= 2; }, 6000), "the connection closed: connected again after a wait (" + std::to_string(srv.connections.load()) + ")");
    std::string report;
    for (const std::string &l : hk::messages::report_lines()) report += l + "\n";
    check(has(report, "1 too long") && has(report, "chat messages"), "the counts: the line too long said (" + report + ")");
    hk::mods::clear();
    check(hk::messages::running() == 0, "stopped with the mods");

    // ---- the local source: other programs' messages over HTTP on 127.0.0.1 ---------------------------
    {
        const int port = free_ports();   // (and port + 1: the one taken below)
        check(port != 0, "two free TCP ports in a row found in 28000-31999");
        if (port == 0) {
            printf("FAILED\n");   // (the local source not tried: nothing to point it at)
            return 1;
        }
        printf("      ports %d and %d\n", port, port + 1);
        const std::string toml = "name = \"Local\"\ngame = \"*\"\napi = 1\nrequires = [\"script\", \"memory\", \"settings\", \"choose\", \"messages\"]\n"
                                 "script = \"mod.lua\"\n[[messages]]\nsource = \"local\"\nport = \"setting:port\"\ntoken = \"setting:token\"\nwhen = \"on=1\"\n"
                                 "[[setting]]\nname = \"on\"\nmin = 0\nmax = 1\ndefault = 1\n"
                                 "[[setting]]\nname = \"port\"\nmin = 1024\nmax = 65535\ndefault = " + std::to_string(port) + "\n"
                                 "[[setting]]\nname = \"token\"\nkind = \"text\"\nchars = \"a-zA-Z0-9_-\"\n";
        const std::string lua = "n = 0\nfunction on_message(m)\n  n = n + 1\n  if m.source == 'local' and m.author == 'Made Up' and m.text == 'caf\u{e9} \u{3042}' and m.colour == 0x112233\n"
                                "     and m.service == 'tiktok' and m.action == false then hk.write8(0x41, hk.read8(0x41) + 1) end\n"
                                "  hk.write8(0x40, n)\nend\n";
        // (the mod reads RAM to count: a game's own mod here, "memory" isn't for every game)
        const std::string dir = mod("games/test/mods/local", std::string(toml).replace(toml.find("game = \"*\""), 10, "game = \"test\""), lua);
        e = load({dir});
        check(e.empty() && hk::messages::running() == 1, "the local source listens (when on=1 holds)" + (e.empty() ? "" : ": " + e));
        wait_for([&] { return http(port, post("{}")) > 0; }, 2000);
        const std::string one = "{\"author\": \"Made Up\", \"text\": \"caf\xc3\xa9 \xe3\x81\x82\", \"colour\": \"#112233\", \"service\": \"TikTok\"}";
        check(http(port, post(one)) == 204, "a message: 204");
        check(http(port, post("[" + one + "," + one + "]")) == 204, "a list of two: 204");
        frames(2);
        check(g_machine.ram[0x40] == 3 && g_machine.ram[0x41] == 3, "on_message: three, each as sent (author, text, colour, service lower case) (" +
                                                                       std::to_string(g_machine.ram[0x40]) + ", " + std::to_string(g_machine.ram[0x41]) + ")");
        check(http(port, post("{\"author\": \"x\", \"text\": ")) == 400, "bad JSON: 400");
        check(http(port, post("{\"author\": \"x\"}")) == 400, "no text: 400");
        check(http(port, post("{\"author\": 1, \"text\": \"y\"}")) == 400, "an author that isn't a string: 400");
        check(http(port, post(std::string(20000, ' '))) == 413, "a body over 16 KB: 413");
        std::string many = "[";
        for (int k = 0; k < 51; k++) many += std::string(k ? "," : "") + "{\"author\": \"a\", \"text\": \"b\"}";
        check(http(port, post(many + "]")) == 413, "51 messages in one request: 413");
        check(http(port, post(one, "Origin: http://page.example\r\n")) == 403, "a web page's request (Origin): 403, no message");
        check(http(port, post(one, "", "/other")) == 404, "another path: 404");
        check(http(port, "GET /messages HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n") == 405, "GET: 405");
        check(http(port, "POST /messages HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n") == 411, "no Content-Length: 411");
        {
            std::string rebound = post(one);
            rebound.replace(rebound.find("Host: 127.0.0.1"), 15, "Host: evil.example");
            check(http(port, rebound) == 403, "a Host that isn't this PC's own name: 403");
        }
        {   // half a request: dropped after the deadline, no answer; the next one is served
            const auto t0 = std::chrono::steady_clock::now();
            const int code = http(port, "POST /messages HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 50\r\n\r\n{\"aut", 4000);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            check(code == 0 && ms >= 1500 && ms < 3500, "half a request: dropped after 2 s, no answer (" + std::to_string((int)ms) + " ms)");
            check(http(port, post(one)) == 204, "... then the next served");
        }
        frames(1);
        {   // a flood: past 20 a second, 429
            std::this_thread::sleep_for(std::chrono::milliseconds(1100));
            int ok = 0, slow = 0;
            for (int k = 0; k < 30; k++) {
                const int c = http(port, post(one));
                ok += c == 204, slow += c == 429;
            }
            check(ok <= 21 && slow >= 9, "a flood: 20 a second taken, the rest 429 (" + std::to_string(ok) + " taken, " + std::to_string(slow) + " refused)");
        }
        frames(4);
        check(hk::messages::feed().waiting() == 0 && g_machine.ram[0x40] > 3, "... and nothing echoed: only statuses (the messages went to on_message)");
        // with a token: a request without it, or with another, 401
        hk::mods::clear();
        hk::mods::override_setting("local/token=made-up-token");
        std::string why2;
        check(hk::mods::load({dir}, "test", g_root, why2), "with a token set" + why2);
        wait_for([&] { return http(port, post("{}")) > 0; }, 2000);
        check(http(port, post(one)) == 401 && http(port, post(one, "Authorization: Bearer other\r\n")) == 401, "no token, or another: 401");
        check(http(port, post(one, "Authorization: Bearer made-up-token\r\n")) == 204, "its token: 204");
        // the port taken by another program: one line, the game goes on
        {
            const int other = hk::net::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = htons((uint16_t)(port + 1));
            const bool held = bind(other, (sockaddr *)&a, sizeof a) == 0 && listen(other, 1) == 0;
            hk::mods::clear();
            hk::mods::override_setting("local/port=" + std::to_string(port + 1));
            std::string why3;
            const bool loaded = hk::mods::load({dir}, "test", g_root, why3);
            wait_for([] {
                for (const std::string &l : hk::messages::report_lines())
                    if (l.find("can't listen") != std::string::npos) return true;
                return false;
            }, 2000);
            std::string rep;
            for (const std::string &l : hk::messages::report_lines()) rep += l;
            check(held && loaded && has(rep, "can't listen on 127.0.0.1:" + std::to_string(port + 1)), "the port taken: said, the mod and game go on (" + rep + ")");
            hk::net::close(other);
        }
        // switched off (when = "on=0"): nothing listens
        hk::mods::clear();
        hk::mods::override_setting("local/on=0");
        std::string why4;
        check(hk::mods::load({dir}, "test", g_root, why4) && hk::messages::running() == 0, "its switch off: nothing listens" + why4);
        hk::mods::clear();
        // the reader: a local source needs a port; a token a text setting
        err.clear();
        defs("[[messages]]\nsource = \"local\"\n", err);
        check(has(err, "'port' is missing"), "local without a port: refused (" + err + ")");
        err.clear();
        defs("[[messages]]\nsource = \"local\"\nport = 80\n", err);
        check(has(err, "1024 to 65535"), "a port under 1024: refused");
        err.clear();
        defs("[[messages]]\nsource = \"local\"\nport = 5000\ntoken = \"abc\"\n", err);
        check(has(err, "setting:NAME"), "a token written in the mod: refused (the player's own)");
        err.clear();
        defs("[[messages]]\nsource = \"local\"\nport = 5000\nchannel = \"x\"\n", err);
        check(has(err, "unknown key 'channel'"), "a local source has no channel");
    }

    // ---- a script's text in a made-up font -------------------------------------------------------
    hk::menu::Font font;
    const std::vector<uint8_t> ff = made_up_font();
    check(font.parse(ff.data(), ff.size(), err, 1) && font.glyphs(0) == 4, "a one-size font file read (" + err + ")");
    check(!font.parse(ff.data(), ff.size(), err), "... which the menu's reader (three sizes) refuses");
    font.parse(ff.data(), ff.size(), err, 1);
    hk::modscript::set_fonts({{&font, 0}});
    e = load({mod("fonttest", "name = \"F\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"draw\"]\nscript = \"mod.lua\"\n",
                  "function draw_window(w)\n"
                  "  assert(w.fonts == true, 'w.fonts')\n"
                  "  assert(w:font_width('A', 10) == 5 and w:font_width('A', 20) == 10, 'widths: ' .. w:font_width('A', 20))\n"
                  "  assert(w:font_width('\\u{3042}A', 10) == 15, 'Japanese and ASCII')\n"
                  "  assert(w:font_width('\\u{1F600}', 10) == 6, 'an emoji: a box as wide as a narrow letter')\n"
                  "  local lines = w:font_wrap('AA AA AA', 10, 13)\n"
                  "  assert(#lines == 3 and lines[1] == 'AA' and lines[3] == 'AA', 'wrapped at the spaces: ' .. #lines)\n"
                  "  local jp = w:font_wrap(string.rep('\\u{3042}', 5), 10, 25)\n"
                  "  assert(#jp == 3, 'Japanese wrapped between characters: ' .. #jp)\n"
                  "  local cut = w:font_wrap('AA AA AA AA', 10, 13, 2)\n"
                  "  assert(#cut == 2 and cut[2]:find('\\u{2026}'), 'two lines at most, the second with an ellipsis: ' .. tostring(cut[2]))\n"
                  "  w:font_text(1, 2, 'A\\u{3042}', 0xff0000, 20)\n"
                  "  w:font_text(1, 30, 'AAAAAAAAAA', 0x00ff00, 10, 20)\n"
                  "  areas = w.areas\n"
                  "end\n"
                  "function on_frame() if areas then hk.log('areas ' .. #areas .. ' ' .. areas[1].name .. ' ' .. areas[1].x .. ' ' .. areas[1].w .. ' ' ..\n"
                  "  tostring(areas[2] and areas[2].bar)) end end\n")});
    check(e.empty(), "a script drawing :font_text loads" + (e.empty() ? "" : ": " + e));
    hk::modscript::set_view(20, 0, 40, 30, 80, 30);   // an 80 x 30 window, the picture 40 wide in its middle: bars of 20
    frames(2);
    check(stopped().empty(), "its asserts hold (widths, a stand-in box, wrapping, an ellipsis)" + (stopped().empty() ? "" : ": " + stopped()));
    {
        std::vector<uint32_t> win(80 * 30, 0xff000000u);
        hk::modscript::paint(hk::modscript::window_pieces(), win.data(), 80, 30);
        // 'A' at height 20: its 4 x 8 ink twice as large, from (1, 2 + 2): solid red inside
        check((win[(4 + 6) * 80 + 1 + 3] & 0xffffff) == 0xff0000, "'A' drawn twice its font's size, red");
        // U+3042 after it (pen 10): an 8 x 8 block at 2x from x 11
        check((win[(4 + 8) * 80 + 11 + 8] & 0xffffff) == 0xff0000, "the Japanese letter after it");
        check((win[(4 + 8) * 80 + 30] & 0xffffff) == 0, "nothing past the text");
        // the green row cut to 20 pixels with an ellipsis: 2 'A's (10) + the ellipsis (6) = 16
        size_t green = 0;
        for (const auto &p : hk::modscript::window_pieces())
            if (p.y == 30) green = (size_t)p.w;
        check(green == 16, "cut to 20 pixels: two letters and the ellipsis, 16 wide (" + std::to_string(green) + ")");
    }
    // w.areas: the game's (in the window's pixels: 20 + 0.25 x 40 = 30, 0.5 x 40 = 20 wide), then the bars
    {
        bool said = false;
        // (on_frame logged it; the log isn't kept here: read the table through a second script run)
        hk::modscript::set_areas({{"movie", 0.25, 0, 0.5, 0.5}});
        e = load({mod("areastest", "name = \"A\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"draw\", \"memory\"]\nscript = \"mod.lua\"\n",
                      "function draw_window(w)\n"
                      "  local a = w.areas\n"
                      "  hk_ok = #a == 3 and a[1].name == 'movie' and a[1].x == 30 and a[1].w == 20 and a[1].h == 15 and not a[1].bar\n"
                      "    and a[2].name == 'left bar' and a[2].bar and a[2].w == 20 and a[3].name == 'right bar' and a[3].x == 60\n"
                      "end\n"
                      "function draw_game(g) game_ok = #g.areas == 1 and g.areas[1].x == 4 and g.areas[1].w == 8 end\n"
                      "function on_frame() hk.write8(0, (hk_ok and 1 or 0) + (game_ok and 2 or 0)) end\n")});
        frames(3);
        said = g_machine.ram[0] == 3;
        check(e.empty() && said, "w.areas: the game's area in the window's pixels, then the bars; g.areas in the game's (" +
                                     std::to_string(g_machine.ram[0]) + ")" + (e.empty() ? "" : ": " + e));
    }
    // the script's view of the screens: w.screen, hk.screen() and w.areas following them
    {
        std::vector<hk::screens::Screen> sc;
        hk::screens::parse("[[screen]]\nname = \"song\"\naddress = 0x20\nsize = 1\nvalue = 7\n"
                           "[[screen]]\nname = \"select\"\naddress = 0x20\nsize = 1\nvalue = 1\n", sc, err);
        hk::modscript::set_screens(sc);
        hk::modscript::set_areas({{"song area", 0.25, 0, 0.5, 0.5, {"song"}}, {"anywhere", 0, 0.5, 0.25, 0.5, {}}});
        auto view = [&](uint8_t v, int n) {
            g_machine.ram[0x20] = v;
            frames(n);
        };
        const std::string none = stopped();
        // read the view through a draw: the script draws one text naming it
        e = load({mod("screentest2", "name = \"S2\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"draw\", \"memory\"]\nscript = \"mod.lua\"\n",
                       "function draw_window(w)\n"
                       "  local k = (w.screen == 'song' and 1 or w.screen == 'select' and 2 or w.screen == nil and 3 or 9)\n"
                       "  local a = w.areas[1]\n"
                       "  local which = a and (a.name == 'song area' and 10 or a.name == 'anywhere' and 20 or 90) or 0\n"
                       "  view = k + which + ((hk.screen() == w.screen) and 0 or 100)\n"
                       "end\n"
                       "function on_frame() if view then hk.write8(0x30, view) end end\n")});
        view(0, 4);
        const int at_none = g_machine.ram[0x30];
        view(7, 4);
        const int at_song = g_machine.ram[0x30];
        view(1, 4);
        const int at_select = g_machine.ram[0x30];
        check(e.empty() && none.empty() && at_none == 23 && at_song == 11 && at_select == 22,
              "the script's view: no screen: nil and the areas for any screen; the song: its own area; select (none of its own): those for any (" +
                  std::to_string(at_none) + " " + std::to_string(at_song) + " " + std::to_string(at_select) + ")" + (e.empty() ? "" : ": " + e));
        hk::modscript::set_screens({});
        hk::modscript::set_areas({});
    }

    // no fonts: :font_text falls back to the 8x8 font ('?' for what isn't ASCII), whole times its size
    hk::modscript::set_fonts({});
    e = load({mod("nofont", "name = \"N\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"draw\"]\nscript = \"mod.lua\"\n",
                  "function draw_window(w)\n"
                  "  assert(w.fonts == false, 'no fonts')\n"
                  "  assert(w:font_width('A\\u{3042}', 16) == 32, 'two 8x8 letters at twice: ' .. w:font_width('A\\u{3042}', 16))\n"
                  "  w:font_text(0, 0, '\\u{3042}', 0xffffff, 8)\n"
                  "end\n")});
    frames(1);
    check(e.empty() && stopped().empty(), "no fonts: the 8x8 font stands in" + (stopped().empty() ? "" : ": " + stopped()));

    // every game.toml's screens and areas as the shell reads them (games/, beside games/all/mods/...)
    if (argc > 2) {
        const fs::path games = fs::path(argv[2]).parent_path().parent_path().parent_path();
        int with = 0, all = 0;
        std::string bad;
        for (const auto &d : fs::directory_iterator(games)) {
            std::ifstream f(d.path() / "game.toml");
            if (!f) continue;
            all++;
            const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            std::vector<hk::screens::Screen> sc;
            std::vector<hk::overlayarea::Area> ar;
            std::vector<std::string> names;
            std::string why;
            std::vector<hk::gamewords::Word> wd;
            bool ok = hk::screens::parse(text, sc, why) && hk::overlayarea::parse(text, ar, why) && hk::gamewords::parse(text, wd, why);
            for (const auto &x : sc) names.push_back(x.name);
            ok = ok && hk::overlayarea::check_screens(ar, names, why);
            if (!ok) bad += d.path().filename().string() + ": " + why + "; ";
            with += !ar.empty();
        }
        check(bad.empty() && all > 100, "every game.toml's [[screen]]s, [[overlay_area]]s and [[word]]s read (" + std::to_string(with) + " of " + std::to_string(all) +
                                            " games with areas)" + (bad.empty() ? "" : ": " + bad));
    }
    // the chat mod HIRAKU ships (games/all/mods/twitch-chat): it loads for any game, no channel set
    // yet: nothing read; its script draws nothing without messages
    if (argc > 2) {
        e = load({argv[2]}, "anygame");
        frames(2);
        check(e.empty() && hk::messages::running() == 0 && stopped().empty(), "the shipped chat mod loads for any game, reads nothing without a channel" +
                                                                                  (e.empty() ? "" : ": " + e));
    }
    hk::mods::clear();
    printf("%s\n", failed ? "FAILED" : "all hold");
    return failed ? 1 : 0;
}
