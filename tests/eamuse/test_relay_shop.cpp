// SPDX-License-Identifier: GPL-3.0-or-later
// NET TAISEN's relay as a shop's LAN (runtime/eamuse/netrelay.h, shop_lan; hiraku-eamuse --shop-lan,
// the launcher's rooms): in-process, on a port the system gives.
//   - with a key and shop_lan: a broadcast (10.57.255.255, 255.255.255.255, 10.57.0.255) from one
//     cabinet reaches the other cabinets behind the key, from its address and port, and not itself;
//     a machine's own key (hiraku-server's) is a shop of its own; a stranger's key gets no
//     connection at all; the lobby answers only its asker, as before; datagrams between cabinets as before
//   - without shop_lan: a broadcast reaches nobody (as before)
//   - without a key, shop_lan: the cabinets in clear are one shop
//   - no cabinet is given an address that ends in .0 or .255
//
//   test_relay_shop      exit 0 when all hold
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "eamuse/netrelay.h"
#include "shell/keyed.h"

using namespace hk;
using ea::Packet;
using ea::RelayClient;
using ea::RelayServer;

static int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) g_failed++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
        else fprintf(stderr, "ok    %s\n", #x); \
    } while (0)

// What came in `ms` (all of it)
static std::vector<Packet> wait_in(RelayClient &r, int ms) {
    std::vector<Packet> got, out, in;
    for (int t = 0; t < ms; t += 20) {
        r.exchange(out, in);
        got.insert(got.end(), in.begin(), in.end());
        in.clear();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return got;
}

static void send(RelayClient &r, uint32_t dst, uint16_t sport, uint16_t dport, const std::string &text) {
    std::vector<Packet> out{{0, dst, sport, dport, std::vector<uint8_t>(text.begin(), text.end())}}, in;
    r.exchange(out, in);
}

static bool got(const std::vector<Packet> &in, uint32_t src, uint16_t dport, const std::string &text) {
    for (const Packet &p : in)
        if (p.src == src && p.dport == dport && std::string(p.data.begin(), p.data.end()) == text) return true;
    return false;
}

static uint16_t crc16(const uint8_t *p, size_t n) {
    uint32_t c = 0xffff;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int b = 0; b < 8; b++) c = c & 1 ? c >> 1 ^ 0x8408 : c >> 1;
    }
    return (uint16_t)~c;
}

// pop'n 15's lobby participate (lobby.h), for the address `me`
static std::string participate(uint32_t me) {
    std::string d(0x28, '\0');
    memcpy(d.data(), "lob0", 4);
    d[5] = 0x28, d[9] = 1, d[10] = 3, d[15] = 1;
    d[16] = (char)(me >> 24), d[17] = (char)(me >> 16), d[18] = (char)(me >> 8), d[19] = (char)me;
    d[20] = (char)(5700 >> 8), d[21] = (char)(5700 & 255), d[23] = 120;
    const uint16_t c = crc16((const uint8_t *)d.data(), d.size());
    d[6] = (char)(c >> 8), d[7] = (char)c;
    return d;
}

int main() {
    const std::string room = "room-abcdefghjkmnp", machine = net::Key::make_for("0123456789ABCDEF0123");
    std::string why;
    {   // a room: the key, shop_lan
        RelayServer &s = *new RelayServer;   // (its thread runs on till the end: never destroyed)
        s.key = net::Key(room);
        s.shop_lan = true;
        s.machine_key = [&](const std::string &pcbid, net::Key &k) {
            if (pcbid != net::Key::id_in(machine)) return false;
            k = net::Key(machine);
            return true;
        };
        CHECK(s.start("127.0.0.1", 0));
        RelayClient a, b, c, m, stranger;
        CHECK(a.open("127.0.0.1", s.port(), 3, &why, net::Key(room)));
        CHECK(b.open("127.0.0.1", s.port(), 3, &why, net::Key(room)));
        CHECK(c.open("127.0.0.1", s.port(), 3, &why, net::Key(room)));
        CHECK(m.open("127.0.0.1", s.port(), 3, &why, net::Key(machine)));
        CHECK(!stranger.open("127.0.0.1", s.port(), 3, &why, net::Key("room-anotherkey1234")));   // a stranger: no connection
        fprintf(stderr, "      a stranger: %s\n", why.c_str());
        for (const uint32_t bc : {0x0a39ffffu, 0xffffffffu, 0x0a3900ffu}) {
            send(a, bc, 2096, 2096, "local search");
            const auto inb = wait_in(b, 400), inc = wait_in(c, 100), inm = wait_in(m, 100), ina = wait_in(a, 100);
            CHECK(got(inb, a.address(), 2096, "local search") && got(inc, a.address(), 2096, "local search"));
            CHECK(inm.empty());   // a machine's own key: another shop
            CHECK(ina.empty());   // not back to the sender
        }
        // the reply and what follows: to the cabinet's own address, as any datagram
        send(b, a.address(), 2096, 2096, "here");
        CHECK(got(wait_in(a, 400), b.address(), 2096, "here"));
        wait_in(c, 100);
        // the lobby: answered to its asker only
        send(a, 0x0a39fffe, 30000, 5741, participate(a.address()));
        const auto ina = wait_in(a, 400), inb = wait_in(b, 200);
        CHECK(ina.size() == 1 && ina[0].data.size() == 12 && ina[0].dport == 30000);
        CHECK(inb.empty());
        // the machine's own shop broadcasts to nobody else
        send(m, 0x0a39ffff, 2096, 2096, "machine");
        CHECK(wait_in(a, 300).empty() && wait_in(b, 100).empty());
        // no address a broadcast goes to, nor .0
        for (RelayClient *r : {&a, &b, &c, &m}) CHECK((r->address() & 255) != 0 && (r->address() & 255) != 255 && !RelayServer::broadcast(r->address()));
    }
    {   // a key without shop_lan: broadcasts go nowhere, as before
        RelayServer &s = *new RelayServer;   // (its thread runs on till the end: never destroyed)
        s.key = net::Key(room);
        CHECK(s.start("127.0.0.1", 0));
        RelayClient a, b;
        CHECK(a.open("127.0.0.1", s.port(), 3, &why, net::Key(room)) && b.open("127.0.0.1", s.port(), 3, &why, net::Key(room)));
        send(a, 0x0a39ffff, 2096, 2096, "local search");
        CHECK(wait_in(b, 400).empty());
        send(a, b.address(), 2096, 2096, "direct");
        CHECK(got(wait_in(b, 400), a.address(), 2096, "direct"));
    }
    {   // no key, shop_lan: the cabinets in clear are one shop
        RelayServer &s = *new RelayServer;   // (its thread runs on till the end: never destroyed)
        s.shop_lan = true;
        CHECK(s.start("127.0.0.1", 0));
        RelayClient a, b;
        CHECK(a.open("127.0.0.1", s.port(), 3, &why) && b.open("127.0.0.1", s.port(), 3, &why));
        send(a, 0xffffffff, 5700, 5700, "LOCALVS");
        CHECK(got(wait_in(b, 400), a.address(), 5700, "LOCALVS"));
    }
    fprintf(stderr, g_failed ? "%d FAILED\n" : "all ok\n", g_failed);
    return g_failed ? 1 : 0;
}
