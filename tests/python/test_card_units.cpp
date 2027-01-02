// SPDX-License-Identifier: GPL-3.0-or-later
// GuitarFreaks and DrumMania's card units on Konami Python 2, spoken to as the games do it:
// V3's e-AMUSEMENT PASS readers (runtime/python/acioicca.h) and V and V2's magnetic units
// (runtime/python/gfdmcard.h), one a player, two on the guitar cabinet's bus.
#include <cstdio>
#include <string>
#include <vector>

#include "python/acioicca.h"
#include "python/gfdmcard.h"

static int failures = 0;
#define CHECK(c)                                                            \
    do {                                                                    \
        if (!(c)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
            failures++;                                                     \
        }                                                                   \
    } while (0)

using Bytes = std::vector<uint8_t>;

// a V3 packet: aa NODE HI LO SEQ LEN payload SUM, aa and ff after the first byte escaped
static Bytes v3(uint8_t node, uint16_t cmd, uint8_t seq, const Bytes &payload) {
    Bytes body = {node, uint8_t(cmd >> 8), uint8_t(cmd), seq, uint8_t(payload.size())};
    body.insert(body.end(), payload.begin(), payload.end());
    uint8_t sum = 0;
    for (uint8_t b : body) sum = uint8_t(sum + b);
    body.push_back(sum);
    Bytes out = {0xaa};
    for (uint8_t b : body) {
        if (b == 0xaa || b == 0xff) out.push_back(0xff), out.push_back(uint8_t(~b));
        else out.push_back(b);
    }
    return out;
}

// the reader's answer to one packet: unescaped, its sum checked, the header taken off
static Bytes ask(hk::py::AcioCardUnits &u, uint8_t node, uint16_t cmd, const Bytes &payload = {}) {
    static uint8_t seq = 0;
    Bytes reply;
    const Bytes p = v3(node, cmd, ++seq, payload);
    CHECK(u.write(p.data(), uint32_t(p.size()), reply));
    if (reply.empty()) return {};
    Bytes plain;
    for (size_t i = 0; i < reply.size(); i++) plain.push_back(i && reply[i] == 0xff && i + 1 < reply.size() ? uint8_t(~reply[++i]) : reply[i]);
    CHECK(plain.size() >= 7 && plain[0] == 0xaa && plain[1] == (node | 0x80) && plain[4] == seq);
    CHECK(plain.size() == 7u + plain[5]);
    uint8_t sum = 0;
    for (size_t i = 1; i + 1 < plain.size(); i++) sum = uint8_t(sum + plain[i]);
    CHECK(sum == plain.back());
    return Bytes(plain.begin() + 6, plain.end() - 1);
}

static void ic_readers() {
    // the second card's number holds an ff and an aa: they must cross the line escaped
    hk::py::AcioCardUnits u({"E004AB0000000101", "E004FFAA00000102"});
    CHECK(u.players() == 2 && !u.echoes());
    Bytes reply;
    const Bytes sync(15, 0xaa);
    CHECK(u.write(sync.data(), uint32_t(sync.size()), reply) && reply == sync);   // the sync comes back
    CHECK(ask(u, 0, 0x0001, {0}) == Bytes{2});                                    // two nodes
    const Bytes version = ask(u, 2, 0x0002);
    CHECK(version.size() == 0x2c && version[0] == 3 && std::string(version.begin() + 8, version.begin() + 12) == "ICCA");
    CHECK(ask(u, 3, 0x0002).empty());                                             // no third reader: no answer
    CHECK(ask(u, 1, 0x0003) == Bytes{0});
    Bytes st = ask(u, 1, 0x0134, {0x10});
    CHECK(st.size() == 0x18 && st[0] == 2 && st[1] == 0);                         // ready, no card
    // a card held to a closed slot waits there; the slot opened, it goes in, with its number
    u.card_button(1);
    st = ask(u, 2, 0x0134, {0x10});
    CHECK(st[1] == 0x10 && u.card_offered(1) && !u.card_offered(0));
    st = ask(u, 2, 0x0135, {0x10, 0x11});
    CHECK(st[1] == 0x30 && st[2] == 0xe0 && st[4] == 0xff && st[5] == 0xaa && st[9] == 0x02);
    st = ask(u, 2, 0x0131, {0x18});                                               // taken and read
    CHECK(st[0] == 2 && st[2] == 0xe0 && st[9] == 0x02);
    CHECK(ask(u, 1, 0x0131, {0x18})[0] == 4);                                     // player 1's reader: no card to read
    CHECK(u.state() == "P2 card in the reader");
    u.card_button(1);                                                             // the reader holds it
    CHECK(ask(u, 2, 0x0134, {0x10})[1] == 0x30);
    st = ask(u, 2, 0x0135, {0x10, 0x12});                                         // given back: out at the slot
    CHECK(st[1] == 0x10 && st[2] == 0);
    u.card_button(1);                                                             // taken by the player
    CHECK(ask(u, 2, 0x0134, {0x10})[1] == 0 && u.state().empty());
    // each reader's 10-key in its own state
    u.key(0, 0x69, true);   // 1
    CHECK(ask(u, 1, 0x0134, {0x10})[15] == 0x02 && ask(u, 2, 0x0134, {0x10})[15] == 0);
    u.key(0, 0x69, false);
    CHECK(ask(u, 1, 0x0134, {0x10})[15] == 0);
    // a packet in two writes; a packet with a wrong sum gets no answer
    Bytes p = v3(1, 0x0134, 0x7f, {0x10});
    reply.clear();
    CHECK(u.write(p.data(), 3, reply) && reply.empty());
    CHECK(u.write(p.data() + 3, uint32_t(p.size() - 3), reply) && reply.size() == 7 + 0x18);
    p.back() ^= 1;
    reply.clear();
    CHECK(u.write(p.data(), uint32_t(p.size()), reply) && reply.empty());
}

// a V/V2 packet: aa CMD NODE SUB LEN data SUM (the length byte: 0, or a power of two's number)
static Bytes v1(uint8_t cmd, uint8_t node, uint8_t sub, const Bytes &data = {}) {
    Bytes p = {0xaa, cmd, node, sub, uint8_t(data.empty() ? 0 : 1)};
    p.insert(p.end(), data.begin(), data.end());
    uint8_t sum = 0;
    for (size_t i = 1; i < p.size(); i++) sum = uint8_t(sum + p[i]);
    p.push_back(sum);
    return p;
}

static void magnetic_units() {
    hk::py::GfdmCardUnit u({"", ""});   // two units, no card files
    CHECK(u.echoes());
    Bytes reply;
    for (const Bytes &s : {Bytes{0xaa, 0xaa, 0xaa, 0x55}, Bytes{0xaa, 0xaa, 0x00, 0x00}}) {
        reply.clear();
        CHECK(u.write(s.data(), uint32_t(s.size()), reply) && reply == s);
    }
    auto send = [&](const Bytes &p) {
        reply.clear();
        CHECK(u.write(p.data(), uint32_t(p.size()), reply));
        return reply;
    };
    Bytes r = send(v1(0xaa, 0, 0x01, {0}));
    CHECK(r.size() == 7 && r[5] == 2);                               // the count: two nodes
    r = send(v1(0xaa, 2, 0x02));                                     // node 2's version, after the echo
    CHECK(r.size() == 6 + 22 && std::string(r.begin() + 6 + 13, r.begin() + 6 + 17) == "ICCA");
    // a card in player 2's unit only
    u.card_button(1);
    r = send(v1(0x00, 2, 0x12));
    CHECK(r.size() == 6 + 7 && r[6 + 5] == (2 | 64 | 128));
    r = send(v1(0x00, 1, 0x12));
    CHECK(r[6 + 5] == 0);
    CHECK(u.state() == "P2 card in the reader" && !u.card_offered());
    r = send(v1(0x00, 2, 0x14, {2}));                                // given out
    CHECK(u.state().empty());
    // each unit's 10-key: a new press once, as its scan code
    u.key(1, 0x69, true);
    r = send(v1(0x00, 2, 0x26));
    CHECK(r[6 + 5] == 0x69);
    r = send(v1(0x00, 2, 0x26));
    CHECK(r[6 + 5] == 0);
    r = send(v1(0x00, 1, 0x26));
    CHECK(r[6 + 5] == 0);
    CHECK(send(v1(0x00, 3, 0x12)).empty());                          // no third unit
    // one unit, as on the drum cabinet: the count is 1
    hk::py::GfdmCardUnit one({""});
    for (const Bytes &s : {Bytes{0xaa, 0xaa, 0xaa, 0x55}, Bytes{0xaa, 0xaa, 0x00, 0x00}}) {
        reply.clear();
        one.write(s.data(), uint32_t(s.size()), reply);
    }
    reply.clear();
    const Bytes count = v1(0xaa, 0, 0x01, {0});
    one.write(count.data(), uint32_t(count.size()), reply);
    CHECK(reply.size() == 7 && reply[5] == 1);
}

int main() {
    ic_readers();
    magnetic_units();
    if (failures) return 1;
    printf("card units: ok\n");
    return 0;
}
