// SPDX-License-Identifier: GPL-3.0-or-later
// A server URL's path for the PC games (runtime/shell/keyed.h, KeyForward with a path): the game's
// requests, made to a port on this computer, reach a made-up HTTP server on this computer with the
// path in front of their own and the URL's Host header; bodies and answers unchanged; two requests
// on one connection; a head that comes in pieces; the same behind a key; and without a path, the
// bytes as they were. First the head's change alone (shell/httphead.h, as eamuse/remote.cpp has it).
//
//   test_http_forward      exit 0 when all hold
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "shell/httphead.h"
#include "shell/keyed.h"
#include "shell/net.h"
#include "shell/sys.h"

using namespace hk::net;

static int failed = 0;
static void check(bool ok, const char *what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what);
    failed += !ok;
}

static void pause_ms(int ms) { hk::sys::sleep_for(std::chrono::milliseconds(ms)); }

static bool send_all(int fd, const std::string &s) {
    for (size_t at = 0; at < s.size();) {
        const ssize_t n = hk::net::send(fd, s.data() + at, s.size() - at);
        if (n <= 0) return false;
        at += (size_t)n;
    }
    return true;
}

// A listening socket on 127.0.0.1, any free port
static int listen_here(uint16_t *port) {
    const int ls = hk::net::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof sa;
    if (ls < 0 || bind(ls, (sockaddr *)&sa, sizeof sa) != 0 || listen(ls, 4) != 0 || getsockname(ls, (sockaddr *)&sa, &len) != 0) return -1;
    *port = ntohs(sa.sin_port);
    return ls;
}

// A made-up HTTP server: each request it reads whole (head, Content-Length's body) is kept as it
// came and answered "answer N: " and its body, on the same connection until the other side closes.
// With a key, the connection is behind it (Keyed, the server's side).
struct MadeUpServer {
    uint16_t port = 0;
    std::mutex m;
    std::vector<std::string> got;   // the requests, as they came
    std::thread t;
    int ls = -1;

    explicit MadeUpServer(const Key &key) {
        ls = listen_here(&port);
        t = std::thread([this, key] {
            const int fd = hk::net::accept(ls);
            if (fd < 0) return;
            set_timeouts(fd, 5000);
            Keyed k;
            if (key.set()) {
                char first[4];
                size_t have = 0;
                while (have < 4) {
                    const ssize_t n = hk::net::recv(fd, first + have, 4 - have);
                    if (n <= 0) break;
                    have += (size_t)n;
                }
                if (have < 4 || !k.accept(fd, key, (const uint8_t *)first)) { hk::net::close(fd); return; }
            }
            auto in = [&](char *p, size_t n) -> ssize_t { return key.set() ? (ssize_t)k.recv(p, n) : hk::net::recv(fd, p, n); };
            auto out = [&](const std::string &s) { return key.set() ? k.send(s.data(), s.size()) : send_all(fd, s); };
            std::string raw;
            for (int count = 1;; count++) {
                size_t he;
                char buf[4096];
                while ((he = raw.find("\r\n\r\n")) == std::string::npos) {
                    const ssize_t n = in(buf, sizeof buf);
                    if (n <= 0) { hk::net::close(fd); return; }
                    raw.append(buf, (size_t)n);
                }
                const size_t total = he + 4 + (size_t)http_body_size(raw.substr(0, he + 4));
                while (raw.size() < total) {
                    const ssize_t n = in(buf, sizeof buf);
                    if (n <= 0) { hk::net::close(fd); return; }
                    raw.append(buf, (size_t)n);
                }
                const std::string req = raw.substr(0, total), body = req.substr(he + 4);
                raw.erase(0, total);
                {
                    std::lock_guard<std::mutex> l(m);
                    got.push_back(req);
                }
                const std::string a = "answer " + std::to_string(count) + ": " + body;
                if (!out("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(a.size()) + "\r\n\r\n" + a)) break;
            }
            hk::net::close(fd);
        });
    }
    void wait() {
        if (t.joinable()) t.join();
    }
    ~MadeUpServer() {
        wait();
        if (ls >= 0) hk::net::close(ls);
    }
};

// A client's connection to 127.0.0.1:port
static int connect_here(uint16_t port) {
    std::string why;
    return connect_to("127.0.0.1", port, 5, &why);
}

// n bytes from fd, or what came before it closed or was quiet for 5 seconds
static std::string read_bytes(int fd, size_t n) {
    std::string s;
    char buf[4096];
    while (s.size() < n) {
        const ssize_t k = hk::net::recv(fd, buf, n - s.size() < sizeof buf ? n - s.size() : sizeof buf);
        if (k <= 0) break;
        s.append(buf, (size_t)k);
    }
    return s;
}

static std::string answer(int count, const std::string &body) {
    const std::string a = "answer " + std::to_string(count) + ": " + body;
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(a.size()) + "\r\n\r\n" + a;
}

// A request as the PC games send theirs: a POST with a binary body
static std::string request(const std::string &query, const std::string &host, const std::string &body) {
    return "POST /?model=XYZ:J:A:A:2000010100&" + query + " HTTP/1.1\r\nX-Eamuse-Info: 1-12345678-9abc\r\nContent-Type: application/octet-stream\r\n" +
           "X-Compress: none\r\nHost: " + host + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: Keep-Alive\r\n\r\n" + body;
}

// Two requests on one connection through a forward to a made-up server: the first one's head sent in
// two pieces a moment apart, the second's body holding what looks like a head. What arrives, and
// what comes back.
static void through(const char *name, const Key &key, const std::string &path, const std::string &host_header) {
    MadeUpServer server(key);
    KeyForward forward;
    std::string why;
    if (!forward.start("127.0.0.1", server.port, key, &why, path, host_header)) {
        check(false, (std::string(name) + ": the forward starts: " + why).c_str());
        hk::net::close(connect_here(server.port));   // (the server's thread, waiting for a connection, ends)
        return;
    }
    const std::string body1("\x01\x02\x00\x03\r\n\r\nbinary", 14);
    const std::string body2 = "\r\n\r\nPOST /not-a-head HTTP/1.1\r\nHost: no\r\n\r\n";
    const std::string r1 = request("f=services.get", "services.example", body1);
    const std::string r2 = request("module=pcbtracker&method=alive", "services.example", body2);
    const int fd = connect_here(forward.port());
    if (fd < 0) {
        check(false, (std::string(name) + ": a connection to the forward").c_str());
        hk::net::close(connect_here(server.port));
        return;
    }
    const size_t cut = r1.find("Host:") + 3;   // the head cut in its Host header
    send_all(fd, r1.substr(0, cut));
    pause_ms(100);
    send_all(fd, r1.substr(cut));
    const std::string a1 = read_bytes(fd, answer(1, body1).size());
    send_all(fd, r2.substr(0, r2.find("\r\n\r\n") + 2));   // ... and the second's cut in its empty line
    pause_ms(100);
    send_all(fd, r2.substr(r2.find("\r\n\r\n") + 2));
    const std::string a2 = read_bytes(fd, answer(2, body2).size());
    hk::net::close(fd);
    server.wait();   // (the forward closes its connection to the server when the client's closes)
    std::string w1 = r1, w2 = r2;
    http_head_rewrite(w1, path, host_header);
    http_head_rewrite(w2, path, host_header);
    const std::string n = name;
    check(server.got.size() == 2, (n + ": two requests on one connection reach the server").c_str());
    check(server.got.size() >= 1 && server.got[0] == w1, (n + ": the first, its head in two pieces: " + (server.got.empty() ? "" : server.got[0].substr(0, server.got[0].find("\r\n")))).c_str());
    check(server.got.size() >= 2 && server.got[1] == w2, (n + ": the second, its body as it was").c_str());
    if (!host_header.empty())
        check(server.got.size() >= 1 && server.got[0].find("\r\nHost: " + host_header + "\r\n") != std::string::npos, (n + ": the URL's Host header").c_str());
    if (!path.empty())
        check(server.got.size() >= 1 && server.got[0].compare(0, 6 + path.size(), "POST " + path + "/") == 0, (n + ": the path in front").c_str());
    else
        check(server.got.size() >= 2 && server.got[0] == r1 && server.got[1] == r2, (n + ": the bytes as the client sent them").c_str());
    check(a1 == answer(1, body1) && a2 == answer(2, body2), (n + ": the answers unchanged").c_str());
}

int main() {
    hk::net::start();

    // --- the head's change, as eamuse/remote.cpp has made it ---
    {
        std::string h = "POST /?f=services.get HTTP/1.1\r\nhOsT: services.example\r\nContent-Length: 2\r\n\r\nab";
        http_head_rewrite(h, "/some/prefix", "192.0.2.5:8080");
        check(h == "POST /some/prefix/?f=services.get HTTP/1.1\r\nHost: 192.0.2.5:8080\r\nContent-Length: 2\r\n\r\nab",
              "the path in front of the request line's, the Host header the URL's (its name in any case)");
        std::string n = "POST / HTTP/1.0\r\nContent-Length: 0\r\n\r\n";
        http_head_rewrite(n, "", "192.0.2.5");
        check(n == "POST / HTTP/1.0\r\nContent-Length: 0\r\n\r\n", "no Host header: none added; no path: the line as it was");
        std::string b = "POST / HTTP/1.0\r\nContent-Length: 15\r\n\r\nHost: not-this\r\n";
        http_head_rewrite(b, "/p", "192.0.2.5");
        check(b == "POST /p/ HTTP/1.0\r\nContent-Length: 15\r\n\r\nHost: not-this\r\n", "a Host line in the body is the body's");
        std::string k = "POST / HTTP/1.1\r\nHost: services.example\r\n\r\n";
        http_head_rewrite(k, "/p", "");
        check(k == "POST /p/ HTTP/1.1\r\nHost: services.example\r\n\r\n", "no host given: the Host header left as it is");
        check(http_body_size("POST / HTTP/1.1\r\ncontent-LENGTH:  42\r\n\r\n") == 42, "Content-Length read in any case");
        check(http_body_size("POST / HTTP/1.1\r\nHost: x\r\n\r\n") == 0, "no Content-Length: no body");
        check(http_body_size("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n") == -1, "a chunked body is said");
    }

    // --- requests as they come off a connection, a byte at a time ---
    {
        const std::string r1 = "POST /?f=a HTTP/1.1\r\nHost: services.example\r\nContent-Length: 9\r\n\r\n\r\n\r\nPOST ";
        const std::string r2 = "GET /message HTTP/1.1\r\nHost: services.example\r\n\r\n";
        HttpHeads heads("/x/y", "192.0.2.5");
        std::string out;
        const std::string in = r1 + r2;
        for (char c : in) out += heads.take(&c, 1);
        out += heads.rest();
        check(out == "POST /x/y/?f=a HTTP/1.1\r\nHost: 192.0.2.5\r\nContent-Length: 9\r\n\r\n\r\n\r\nPOST "
                     "GET /x/y/message HTTP/1.1\r\nHost: 192.0.2.5\r\n\r\n",
              "two requests a byte at a time: each head changed, the body (with an empty line in it) not");
        HttpHeads whole("/x", "");
        check(whole.take(in.data(), in.size()) == "POST /x/?f=a HTTP/1.1\r\nHost: services.example\r\nContent-Length: 9\r\n\r\n\r\n\r\nPOST "
                                                     "GET /x/message HTTP/1.1\r\nHost: services.example\r\n\r\n",
              "two requests in one piece");
        HttpHeads cut("/x", "");
        std::string c = cut.take("POST / HTTP/1.1\r\nHost: a\r\n", 26);
        check(c.empty(), "a head not yet ended: nothing sent on");
        check(cut.rest() == "POST / HTTP/1.1\r\nHost: a\r\n", "... and at the close, as it came");
        HttpHeads chunked("/x", "");
        const std::string ch = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\nPOST / HTTP/1.1\r\n\r\n";
        check(chunked.take(ch.data(), ch.size()) == "POST /x/ HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\nPOST / HTTP/1.1\r\n\r\n",
              "a chunked body: its head changed, the rest as it is");
    }

    // --- through the forward, over this computer's network ---
    through("no key", Key(), "/some/prefix", "192.0.2.5:8080");
    through("a key", Key("test-key-one-two-three"), "/some/prefix", "");
    through("no path", Key(), "", "");

    printf("%s\n", failed ? "SOME FAILED" : "all hold");
    return failed ? 1 : 0;
}
