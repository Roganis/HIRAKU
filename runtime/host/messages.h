// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The mods' message feed (docs/MODS.md, "Messages"): chat lines from a source HIRAKU has built in
// (Twitch's chat, for now), read by HIRAKU itself on a thread of its own, only while a loaded mod
// asks for that source ([[messages]], "messages" in its requires), and handed to the mods' scripts
// as on_message(m) on the machine's thread (host/modscript.h). Scripts never get a socket: what
// they see is a message's plain text.
//
// The feed is a short queue: the newest kQueue messages wait for the next frame, older ones are
// dropped (counted). A message's text and author are untrusted: made plain (plain()) before they
// are kept: valid UTF-8, no control characters, no direction overrides, cut to a length.
//
// Nothing runs and nothing is opened when no mod asks: no thread, no socket.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace hk::messages {

constexpr size_t kQueue = 64;     // messages waiting for the scripts, at most
constexpr size_t kText = 500;     // characters of a message's text kept (Twitch's own limit is 500)
constexpr size_t kAuthor = 40;    // ... of its author's name

struct Message {
    std::string source;    // "twitch", or "local" (another program on this PC sent it)
    std::string channel;   // twitch: the channel it was said in (as the mod asked for it); local: ""
    std::string service;   // local: the service the sending program names ("tiktok"...: a-z 0-9 _ -, 16 at most), else ""
    std::string author;    // its author's name as the source shows it
    std::string text;
    uint32_t colour = 0;   // 0xRRGGBB, the author's colour where the source gives one
    bool has_colour = false;
    bool action = false;   // said as an action (Twitch's /me)
};

// `s` made plain for drawing: valid UTF-8 (a broken sequence U+FFFD), without control characters
// (C0 but tab, which becomes a space; DEL; C1), without the characters that turn text's direction
// or join it unseen (U+200B-U+200F, U+202A-U+202E, U+2060-U+206F, U+FEFF), spaces run together,
// cut to `most` characters (an ellipsis at the end when cut)
std::string plain(const std::string &s, size_t most);

class Feed {
public:
    void push(Message m);   // any thread; the oldest dropped past kQueue
    // the oldest `most` waiting, into out (appended); how many
    size_t take(std::vector<Message> &out, size_t most);
    size_t waiting() const;
    uint64_t pushed() const;
    uint64_t dropped() const;
    void clear();

private:
    mutable std::mutex m_;
    std::deque<Message> q_;
    uint64_t pushed_ = 0, dropped_ = 0;
};
Feed &feed();

// The sources HIRAKU has: "twitch", "local"
bool known_source(const std::string &source);
std::string sources_list();   // "twitch", for messages
// A channel's name for a source, made as the source takes it; false with why when it can't be one
bool channel_ok(const std::string &source, std::string &channel, std::string &why);
// The source read into feed() from now on (once a source and channel: asked again, nothing new);
// its own thread. The channel as channel_ok made it. Said in the log
void start(const std::string &source, const std::string &channel);
// The local source (docs/MODS.md, "Messages from other programs on this PC"): an HTTP listener on
// 127.0.0.1:port only, taking POST /messages with a JSON body (one message or a list), refusing a
// request with an Origin header (a web page's), and, with a token, one without
// "Authorization: Bearer TOKEN". Its own thread; a port already taken is said in the log, once
constexpr size_t kLocalBody = 16384;      // a request's body, bytes at most
constexpr size_t kLocalHead = 8192;       // ... its request line and headers
constexpr int kLocalPerSecond = 20;       // requests a second, at most (more: 429)
constexpr size_t kLocalPerRequest = 50;   // messages in one request, at most
constexpr int kLocalDeadlineMs = 2000;    // a connection's whole request within this, else dropped
void start_local(int port, const std::string &token);
// Every source stopped and its thread ended (at exit; tests). A thread still in a name lookup is
// left to end on its own a moment later, holding nothing of the caller's
void stop();
size_t running();   // sources started (and not stopped)
std::vector<std::string> report_lines();   // each source's counts, for the log at exit
// The tests: Twitch's server (host:port) for this run, in place of irc.chat.twitch.tv:6667 and of
// HK_TWITCH_SERVER (which the tests' runs set the same way); "" back to that
void set_twitch_server(const std::string &host_port);

}  // namespace hk::messages
