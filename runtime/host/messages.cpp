// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' message feed and its sources (host/messages.h; docs/MODS.md, "Messages").
#include "host/messages.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>

#include "host/twitch.h"
#include "json.hpp"   // (third_party/nlohmann: the local source's JSON)
#include "shell/net.h"

namespace hk::messages {

namespace {

// a UTF-8 sequence at s[i]: its code point and length; false: broken (one byte taken)
bool point_at(const std::string &s, size_t i, uint32_t &cp, size_t &len) {
    const unsigned char c = (unsigned char)s[i];
    if (c < 0x80) {
        cp = c, len = 1;
        return true;
    }
    int more = (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : -1;
    if (more < 0 || i + (size_t)more >= s.size()) return false;   // (not a lead byte, or cut short)
    uint32_t p = more == 1 ? c & 0x1fu : more == 2 ? c & 0x0fu : c & 0x07u;
    for (int k = 1; k <= more; k++) {
        const unsigned char d = (unsigned char)s[i + (size_t)k];
        if ((d & 0xc0) != 0x80) return false;
        p = p << 6 | (d & 0x3fu);
    }
    // overlong forms, surrogates and beyond U+10FFFF are broken too
    static const uint32_t least[4] = {0, 0x80, 0x800, 0x10000};
    if (p < least[more] || (p >= 0xd800 && p <= 0xdfff) || p > 0x10ffff) return false;
    cp = p, len = (size_t)more + 1;
    return true;
}

void put(std::string &out, uint32_t cp) {
    if (cp < 0x80) out += (char)cp;
    else if (cp < 0x800) out += (char)(0xc0 | cp >> 6), out += (char)(0x80 | (cp & 0x3f));
    else if (cp < 0x10000) out += (char)(0xe0 | cp >> 12), out += (char)(0x80 | (cp >> 6 & 0x3f)), out += (char)(0x80 | (cp & 0x3f));
    else
        out += (char)(0xf0 | cp >> 18), out += (char)(0x80 | (cp >> 12 & 0x3f)), out += (char)(0x80 | (cp >> 6 & 0x3f)),
            out += (char)(0x80 | (cp & 0x3f));
}

bool unseen(uint32_t cp) {   // what turns text's direction or joins it without showing
    return (cp >= 0x200b && cp <= 0x200f) || (cp >= 0x202a && cp <= 0x202e) || (cp >= 0x2060 && cp <= 0x206f) || cp == 0xfeff;
}

}  // namespace

std::string plain(const std::string &s, size_t most) {
    std::string out;
    size_t n = 0;
    bool space = true;   // (leading spaces dropped)
    for (size_t i = 0; i < s.size();) {
        uint32_t cp;
        size_t len;
        if (!point_at(s, i, cp, len)) cp = 0xfffd, len = 1;
        i += len;
        if (cp == '\t' || cp == '\n' || cp == '\r') cp = ' ';
        if (cp < 0x20 || cp == 0x7f || (cp >= 0x80 && cp < 0xa0) || unseen(cp)) continue;
        if (cp == ' ') {
            if (space) continue;
            space = true;
        } else {
            space = false;
        }
        if (n == most) {   // one more than room for: cut, with an ellipsis
            while (!out.empty() && out.back() == ' ') out.pop_back();
            put(out, 0x2026);
            return out;
        }
        put(out, cp);
        n++;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// ---- the feed ---------------------------------------------------------------------------------

void Feed::push(Message m) {
    std::lock_guard<std::mutex> lock(m_);
    q_.push_back(std::move(m));
    pushed_++;
    while (q_.size() > kQueue) q_.pop_front(), dropped_++;
}
size_t Feed::take(std::vector<Message> &out, size_t most) {
    std::lock_guard<std::mutex> lock(m_);
    size_t n = 0;
    while (n < most && !q_.empty()) out.push_back(std::move(q_.front())), q_.pop_front(), n++;
    return n;
}
size_t Feed::waiting() const {
    std::lock_guard<std::mutex> lock(m_);
    return q_.size();
}
uint64_t Feed::pushed() const {
    std::lock_guard<std::mutex> lock(m_);
    return pushed_;
}
uint64_t Feed::dropped() const {
    std::lock_guard<std::mutex> lock(m_);
    return dropped_;
}
void Feed::clear() {
    std::lock_guard<std::mutex> lock(m_);
    q_.clear();
    pushed_ = dropped_ = 0;
}
Feed &feed() {
    static Feed *f = new Feed;   // (never destroyed: a reader thread may push into it at exit)
    return *f;
}

// ---- the sources ------------------------------------------------------------------------------

bool known_source(const std::string &source) { return source == "twitch" || source == "local"; }
std::string sources_list() { return "\"twitch\" and \"local\""; }

bool channel_ok(const std::string &source, std::string &channel, std::string &why) {
    if (source != "twitch") {
        why = "no message source \"" + source + "\" in this HIRAKU (it has " + sources_list() + ")";
        return false;
    }
    if (channel.find_first_not_of(" \t#") == std::string::npos) {
        why = "no channel given";
        return false;
    }
    if (!twitch::channel_name(channel)) {
        why = "\"" + plain(channel, 40) + "\" isn't a Twitch channel's name (1 to 25 letters, digits and _)";
        return false;
    }
    return true;
}

namespace {

using Clock = std::chrono::steady_clock;

std::mutex g_server_lock;
std::string g_server;   // set_twitch_server's

// A source's state, shared by its thread and the list (the thread may outlive stop() in a name
// lookup: it keeps this alive itself)
struct Reader {
    std::string source, channel;
    int port = 0;                 // local: its port
    std::string token;            // ... its token ("" none)
    std::atomic<bool> stop{false};
    std::atomic<bool> done{false};
    std::atomic<int> fd{-1};
    std::atomic<uint64_t> lines{0}, chat{0}, long_lines{0}, junk{0}, connects{0};
    std::atomic<uint64_t> refused{0};   // local: requests refused (status 4xx)
    std::string failed;                 // local: why it isn't listening (written once, before has_failed)
    std::atomic<bool> has_failed{false};
    std::thread thread;
};
std::mutex g_lock;
std::vector<std::shared_ptr<Reader>> g_readers;

void say(const Reader &r, const std::string &line) {
    fprintf(stderr, "messages: %s #%s: %s\n", r.source.c_str(), r.channel.c_str(), line.c_str());
}

// waits up to ms, a quarter of a second at a time; false: stopped meanwhile
bool wait_ms(const Reader &r, int ms) {
    for (int left = ms; left > 0; left -= 250) {
        if (r.stop) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(left, 250)));
    }
    return !r.stop;
}

bool send_line(int fd, const std::string &line) {
    const std::string l = line + "\r\n";
    size_t at = 0;
    while (at < l.size()) {
        const ssize_t n = net::send(fd, l.data() + at, l.size() - at);
        if (n <= 0) {
            if (n < 0 && net::interrupted()) continue;
            return false;
        }
        at += (size_t)n;
    }
    return true;
}

// The server to reach: set_twitch_server's, else HK_TWITCH_SERVER (the tests'), else Twitch's
// plain-text chat port. host and port; false when the text isn't host:port
bool server_of(std::string &host, std::string &port) {
    std::string s;
    {
        std::lock_guard<std::mutex> lock(g_server_lock);
        s = g_server;
    }
    if (s.empty())
        if (const char *e = getenv("HK_TWITCH_SERVER")) s = e;
    if (s.empty()) s = "irc.chat.twitch.tv:6667";
    const size_t colon = s.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= s.size()) return false;
    host = s.substr(0, colon), port = s.substr(colon + 1);
    return true;
}

// One connection: connect, log in as an anonymous reader, join, read until it ends. true: it was
// joined (the wait before the next one starts short again)
bool twitch_once(Reader &r, bool &said_join_missing) {
    std::string host, port;
    if (!server_of(host, port)) {
        say(r, "the server isn't host:port");
        return false;
    }
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (const int e = getaddrinfo(host.c_str(), port.c_str(), &hints, &res); e != 0 || !res) {
        say(r, "can't find " + host + ": " + net::resolve_error(e));
        return false;
    }
    int fd = -1;
    for (addrinfo *a = res; a && fd < 0 && !r.stop; a = a->ai_next) {
        fd = net::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        if (!net::connect_within(fd, a->ai_addr, (size_t)a->ai_addrlen, 5000)) {
            net::close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    if (fd < 0) {
        if (!r.stop) say(r, "can't reach " + host + ":" + port + " (" + net::error() + ")");
        return false;
    }
    r.fd = fd;
    r.connects++;
    // Read-only and anonymous: a "justinfan" nick and no password, which Twitch's chat server
    // takes as a reader who can't send. Only the channel's name goes out
    char nick[32];
    snprintf(nick, sizeof nick, "justinfan%u", (unsigned)(10000 + (uint64_t)Clock::now().time_since_epoch().count() % 89999));
    bool ok = send_line(fd, "CAP REQ :twitch.tv/tags twitch.tv/commands") && send_line(fd, std::string("NICK ") + nick) &&
              send_line(fd, "JOIN #" + r.channel);
    bool joined = false;
    const Clock::time_point start = Clock::now();
    Clock::time_point heard = start;
    std::string buf;
    bool skipping = false;   // a line past kLine: the rest of it dropped
    char chunk[4096];
    while (ok && !r.stop) {
        pollfd p = net::watch(fd, POLLIN);
        const int k = net::poll(&p, 1, 250);
        const Clock::time_point now = Clock::now();
        if (k < 0 && !net::interrupted()) break;
        if (!joined && !said_join_missing && now - start > std::chrono::seconds(20)) {
            say(r, "not joined after 20 s: no such channel? (no messages from it)");
            said_join_missing = true;
        }
        // Twitch's server asks PING about every five minutes: six minutes of nothing, the link is gone
        if (now - heard > std::chrono::minutes(6)) {
            say(r, "nothing heard for six minutes: connecting again");
            break;
        }
        if (k <= 0) continue;
        const ssize_t n = net::recv(fd, chunk, sizeof chunk);
        if (n <= 0) {
            if (n < 0 && net::interrupted()) continue;
            if (!r.stop) say(r, n == 0 ? "the server closed the connection" : "the connection broke (" + net::error() + ")");
            break;
        }
        heard = now;
        for (ssize_t i = 0; i < n; i++) {
            const char c = chunk[i];
            if (c != '\n') {
                if (skipping) continue;
                if (buf.size() >= twitch::kLine) {
                    skipping = true;
                    buf.clear();
                    r.long_lines++;
                    continue;
                }
                buf += c;
                continue;
            }
            if (skipping) {
                skipping = false;
                continue;
            }
            if (!buf.empty() && buf.back() == '\r') buf.pop_back();
            std::string line;
            line.swap(buf);
            r.lines++;
            twitch::Irc irc;
            if (!twitch::parse(line, irc)) {
                r.junk++;
                continue;
            }
            if (irc.command == "PING") {
                ok = send_line(fd, "PONG :" + (irc.params.empty() ? std::string("tmi.twitch.tv") : irc.params.back()));
            } else if (irc.command == "RECONNECT") {
                say(r, "the server asks to connect again");
                ok = false;
            } else if (irc.command == "366" || irc.command == "ROOMSTATE") {
                if (!joined) say(r, "joined: reading its chat");
                joined = true;
                said_join_missing = false;
            } else if (irc.command == "NOTICE" && !joined) {
                // (the server's own words: a refused login, a channel closed; said once each connection)
                say(r, "the server says: " + plain(irc.params.empty() ? std::string() : irc.params.back(), 120));
            } else if (irc.command == "PRIVMSG") {
                twitch::Chat c;
                if (!twitch::chat_of(irc, c)) {
                    r.junk++;
                    continue;
                }
                Message m;
                m.source = "twitch";
                m.channel = r.channel;   // (the one asked for: a line for another is a server's mistake)
                if (c.channel != r.channel) continue;
                m.author = plain(c.author, kAuthor);
                m.text = plain(c.text, kText);
                m.colour = c.colour, m.has_colour = c.has_colour, m.action = c.action;
                if (m.author.empty() || m.text.empty()) continue;
                r.chat++;
                feed().push(std::move(m));
            }
        }
    }
    r.fd = -1;
    net::close(fd);
    return joined;
}

void run_twitch(std::shared_ptr<Reader> r) {
    net::start();
    say(*r, "connecting (anonymously, read-only)");
    int wait = 1000;
    bool said_join_missing = false;
    while (!r->stop) {
        const Clock::time_point t0 = Clock::now();
        const bool joined = twitch_once(*r, said_join_missing);
        if (r->stop) break;
        // again after a wait: from a second, doubling to a minute; short again after a connection
        // that held a minute
        if (joined && Clock::now() - t0 > std::chrono::minutes(1)) wait = 1000;
        if (!wait_ms(*r, wait)) break;
        wait = std::min(wait * 2, 60000);
    }
    r->done = true;
}

// ---- the local source: HTTP POST on 127.0.0.1 -------------------------------------------------

// A request's answer: a status line, nothing else of the request echoed
void answer(int fd, int code) {
    const char *what = code == 204 ? "No Content" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 403 ? "Forbidden"
                     : code == 404 ? "Not Found" : code == 405 ? "Method Not Allowed" : code == 411 ? "Length Required"
                     : code == 413 ? "Content Too Large" : code == 429 ? "Too Many Requests" : "Error";
    char b[160];
    const int n = snprintf(b, sizeof b, "HTTP/1.1 %d %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", code, what);
    net::send(fd, b, (size_t)n);
}

std::string lower(std::string s) {
    for (char &c : s) c = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    return s;
}

// One message out of a JSON object: author and text (strings, needed), colour "#RRGGBB", action
// (true/false), service (a short word); false: not one
bool local_message(const nlohmann::json &o, Message &m) {
    if (!o.is_object()) return false;
    auto text_of = [&](const char *k, std::string &out) {
        auto it = o.find(k);
        if (it == o.end() || !it->is_string()) return false;
        out = it->get<std::string>();
        return true;
    };
    std::string author, text, colour, service;
    if (!text_of("author", author) || !text_of("text", text)) return false;
    m = Message{};
    m.source = "local";
    m.author = plain(author, kAuthor);
    m.text = plain(text, kText);
    if (m.author.empty() || m.text.empty()) return false;
    if (text_of("colour", colour) || text_of("color", colour)) m.has_colour = twitch::colour_of(colour, m.colour);
    if (auto it = o.find("action"); it != o.end() && it->is_boolean()) m.action = it->get<bool>();
    if (text_of("service", service)) {   // a short word: a-z 0-9 _ -, else none
        service = lower(service);
        bool ok = !service.empty() && service.size() <= 16;
        for (char c : service) ok &= (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (ok) m.service = service;
    }
    return true;
}

// One connection: its request read whole within the deadline, then answered and closed
void local_request(Reader &r, int fd, int &per_second, std::chrono::steady_clock::time_point &second) {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(kLocalDeadlineMs);
    std::string buf;
    size_t head_end = std::string::npos, want = 0;
    bool have_length = false;
    auto refuse = [&](int code) {
        r.refused++;
        answer(fd, code);
        // what the sender still sends read and dropped (64 KB, a quarter of a second at most): closed
        // with it unread, the connection would be reset (Windows), its answer lost before it's read
        char drop[4096];
        size_t dropped = 0;
        for (int k = 0; k < 5 && dropped < 65536; k++) {
            pollfd p = net::watch(fd, POLLIN);
            if (net::poll(&p, 1, 50) <= 0) break;
            const ssize_t n = net::recv(fd, drop, sizeof drop);
            if (n <= 0) break;
            dropped += (size_t)n;
        }
    };
    char chunk[4096];
    while (true) {
        const int left = (int)std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (left <= 0 || r.stop) return;   // (slow or half-open: dropped, no answer)
        pollfd p = net::watch(fd, POLLIN);
        const int k = net::poll(&p, 1, std::min(left, 250));
        if (k <= 0) continue;
        const ssize_t n = net::recv(fd, chunk, sizeof chunk);
        if (n <= 0) return;
        buf.append(chunk, (size_t)n);
        if (head_end == std::string::npos) {
            head_end = buf.find("\r\n\r\n");
            if (head_end == std::string::npos) {
                if (buf.size() > kLocalHead) return refuse(413);
                continue;
            }
            // the request line and the headers we look at
            const std::string head = buf.substr(0, head_end);
            const size_t eol = head.find("\r\n");
            const std::string line = head.substr(0, eol);
            const size_t sp1 = line.find(' '), sp2 = line.find(' ', sp1 == std::string::npos ? 0 : sp1 + 1);
            if (sp1 == std::string::npos || sp2 == std::string::npos) return refuse(400);
            const std::string method = line.substr(0, sp1), path = line.substr(sp1 + 1, sp2 - sp1 - 1);
            if (path != "/messages") return refuse(404);
            if (method != "POST") return refuse(405);
            std::string auth;
            bool chunked = false;
            for (size_t at = eol == std::string::npos ? head.size() : eol + 2; at < head.size();) {
                size_t e = head.find("\r\n", at);
                if (e == std::string::npos) e = head.size();
                const std::string h = head.substr(at, e - at);
                at = e + 2;
                const size_t colon = h.find(':');
                if (colon == std::string::npos) continue;
                const std::string name = lower(h.substr(0, colon));
                std::string value = h.substr(colon + 1);
                value.erase(0, value.find_first_not_of(" \t"));
                if (name == "origin") return refuse(403);   // a web page's request (a browser always says Origin on a POST)
                if (name == "content-length") {
                    char *end = nullptr;
                    const unsigned long long v = std::strtoull(value.c_str(), &end, 10);
                    if (value.empty() || *end) return refuse(400);
                    if (v > kLocalBody) return refuse(413);
                    want = (size_t)v, have_length = true;
                }
                if (name == "transfer-encoding") chunked = true;
                if (name == "authorization") auth = value;
                // (a name a web page could have pointed at 127.0.0.1: only this PC's own names taken)
                if (name == "host") {
                    const std::string v = lower(value), p = ":" + std::to_string(r.port);
                    if (v != "127.0.0.1" + p && v != "localhost" + p && v != "127.0.0.1" && v != "localhost") return refuse(403);
                }
            }
            if (chunked || !have_length) return refuse(411);
            if (!r.token.empty() && auth != "Bearer " + r.token) return refuse(401);
            // the requests a second (the rest: 429)
            const Clock::time_point now = Clock::now();
            if (now - second >= std::chrono::seconds(1)) second = now, per_second = 0;
            if (++per_second > kLocalPerSecond) return refuse(429);
        }
        if (buf.size() - (head_end + 4) > want) return refuse(400);
        if (buf.size() - (head_end + 4) < want) continue;
        break;
    }
    // the body: one message (an object) or a list of them
    const nlohmann::json j = nlohmann::json::parse(buf.substr(head_end + 4), nullptr, false);
    if (j.is_discarded()) return refuse(400);
    std::vector<Message> got;
    if (j.is_array()) {
        if (j.size() > kLocalPerRequest) return refuse(413);
        for (const auto &o : j) {
            Message m;
            if (!local_message(o, m)) return refuse(400);
            got.push_back(std::move(m));
        }
    } else {
        Message m;
        if (!local_message(j, m)) return refuse(400);
        got.push_back(std::move(m));
    }
    r.lines++;
    for (Message &m : got) {
        r.chat++;
        feed().push(std::move(m));
    }
    answer(fd, 204);
}

void run_local(std::shared_ptr<Reader> r) {
    net::start();
    const int fd = net::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // 127.0.0.1 only: never another interface
    a.sin_port = htons((uint16_t)r->port);
#ifndef _WIN32
    if (fd >= 0) net::set_int(fd, SOL_SOCKET, SO_REUSEADDR, 1);   // (Linux: a closed run's port again at once; Windows' would share it)
#else
    if (fd >= 0) net::set_int(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#endif
    if (fd < 0 || bind(fd, (sockaddr *)&a, sizeof a) != 0 || listen(fd, 8) != 0) {
        r->failed = "can't listen on 127.0.0.1:" + std::to_string(r->port) + " (" + net::error() + "; another program on it?)";
        r->has_failed = true;
        fprintf(stderr, "messages: local: %s: no messages from other programs this run\n", r->failed.c_str());
        if (fd >= 0) net::close(fd);
        r->done = true;
        return;
    }
    r->fd = fd;
    fprintf(stderr, "messages: local: listening on 127.0.0.1:%d for other programs' messages (POST /messages)%s\n", r->port,
            r->token.empty() ? "" : ", a token asked");
    int per_second = 0;
    std::chrono::steady_clock::time_point second = std::chrono::steady_clock::now();
    while (!r->stop) {
        pollfd p = net::watch(fd, POLLIN);
        if (net::poll(&p, 1, 250) <= 0) continue;
        sockaddr_in peer{};
        const int c = net::accept(fd, &peer);
        if (c < 0) continue;
        r->connects++;
        local_request(*r, c, per_second, second);
        net::close(c);
    }
    r->fd = -1;
    net::close(fd);
    r->done = true;
}

}  // namespace

void start_local(int port, const std::string &token) {
    std::lock_guard<std::mutex> lock(g_lock);
    for (const auto &r : g_readers)
        if (r->source == "local" && r->port == port) {
            if (r->token != token) fprintf(stderr, "messages: local: two mods ask for 127.0.0.1:%d with different tokens: the first's is kept\n", port);
            return;
        }
    auto r = std::make_shared<Reader>();
    r->source = "local", r->port = port, r->token = token;
    r->thread = std::thread(run_local, r);
    g_readers.push_back(std::move(r));
}

void start(const std::string &source, const std::string &channel) {
    std::lock_guard<std::mutex> lock(g_lock);
    for (const auto &r : g_readers)
        if (r->source == source && r->channel == channel) return;
    if (source != "twitch") return;
    auto r = std::make_shared<Reader>();
    r->source = source, r->channel = channel;
    r->thread = std::thread(run_twitch, r);
    g_readers.push_back(std::move(r));
}

void stop() {
    std::vector<std::shared_ptr<Reader>> readers;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        readers.swap(g_readers);
    }
    for (auto &r : readers) {
        r->stop = true;
        if (const int fd = r->fd; fd >= 0) net::shutdown(fd);
    }
    for (auto &r : readers) {
        // (a second and a half for it to see the stop; a name lookup can take longer: left to end alone)
        for (int k = 0; k < 30 && !r->done; k++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (r->done) r->thread.join();
        else r->thread.detach();
    }
}

size_t running() {
    std::lock_guard<std::mutex> lock(g_lock);
    return g_readers.size();
}

std::vector<std::string> report_lines() {
    std::vector<std::string> out;
    std::lock_guard<std::mutex> lock(g_lock);
    for (const auto &r : g_readers) {
        char b[256];
        if (r->source == "local") {
            if (r->has_failed) out.push_back("local: " + r->failed);
            else {
                snprintf(b, sizeof b, "local 127.0.0.1:%d: %llu connections, %llu requests taken, %llu messages, %llu refused", r->port,
                         (unsigned long long)r->connects.load(), (unsigned long long)r->lines.load(), (unsigned long long)r->chat.load(),
                         (unsigned long long)r->refused.load());
                out.push_back(b);
            }
            continue;
        }
        snprintf(b, sizeof b, "%s #%s: %llu connections, %llu lines, %llu chat messages (%llu too long, %llu not understood)", r->source.c_str(),
                 r->channel.c_str(), (unsigned long long)r->connects.load(), (unsigned long long)r->lines.load(), (unsigned long long)r->chat.load(),
                 (unsigned long long)r->long_lines.load(), (unsigned long long)r->junk.load());
        out.push_back(b);
    }
    if (!g_readers.empty()) {
        char b[128];
        snprintf(b, sizeof b, "the feed: %llu messages, %llu dropped (more than %zu waiting)", (unsigned long long)feed().pushed(),
                 (unsigned long long)feed().dropped(), kQueue);
        out.push_back(b);
    }
    return out;
}

void set_twitch_server(const std::string &host_port) {
    std::lock_guard<std::mutex> lock(g_server_lock);
    g_server = host_port;
}

// at exit: no thread left running (a std::thread still joinable would end the program)
namespace {
struct AtExit {
    ~AtExit() { stop(); }
} g_at_exit;
}  // namespace

}  // namespace hk::messages
