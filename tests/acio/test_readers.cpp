// SPDX-License-Identifier: GPL-3.0-or-later
// Real card readers (runtime/host/readers.h): the serial reader's dialogue against a pretend reader
// on a pseudo-terminal, which answers as spice2x's own reader emulation describes it: it numbers
// itself, says it is an ICCA, exchanges keys, and then gives its status encrypted. A card held there
// a while is read once; the 10-key's keys go to the game, the 00 key as Enter where it has no 00.
// `test_readers 2`: two readers on one port (a beatmania IIDX cabinet's, nodes 1 and 2 of one bus),
// each its own keys and card: the second's card is player 2's.
// `test_readers hold [nokeys]`: the reader's 10-key holds 5, 7 and 3 at known times (let go at 1 s,
// a reader that goes quiet with them down, answers that come late, then a whole 2.6 s), and the way
// out to the game menu (host/menukey.h) and the game's inputs are watched as readers_frame gives
// them, once a frame; `nokeys`: a game with no 10-key of its own (it refuses every key).
// `test_readers lag [WORDS]`: a cabinet's two readers as the hardware gives them (lag_test below):
// bytes paced at 57600 baud and handed on in clumps as a USB serial adapter does, answers 2-20 ms
// after the ask, PIN-entry taps on both 10-keys; how long each tap takes to reach the game, and
// whether any is missed or doubled. WORDS change the line and the readers (lag_test's list).
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "host/menukey.h"
#include "host/readers.h"

using hk::host::ReaderCrypt;

static int failures = 0;
#define CHECK(c)                                                       \
    do {                                                               \
        if (!(c)) {                                                    \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #c); \
            failures++;                                                \
        }                                                              \
    } while (0)

// `hold`: when the pretend reader was first asked its status (menukey::now()'s clock)
static std::atomic<double> g_t0{0};
// What its 10-key does then, by seconds since: 5, 7 and 3 down from 0.5 to 1.5, from 2.0 on with
// no answer at all from 2.6 to 3.4 (up again when it answers), and from 6.0 to 8.6; from 1.6 to 1.9
// one status answer in five comes 150 ms late (past readers.cpp's 100 ms wait for it)
static bool hold_keys(double t) { return (t >= 0.5 && t < 1.5) || (t >= 2.0 && t < 3.4) || (t >= 6.0 && t < 8.6); }
static bool hold_silent(double t) { return t >= 2.6 && t < 3.4; }

// The pretend reader: the far end of the pseudo-terminal
static void pretend_reader(int fd, std::atomic<bool> &stop, int nodes, bool hold) {
    ReaderCrypt crypts[3];
    int polls_of[3] = {0, 0, 0};
    std::vector<uint8_t> frame;
    size_t want = 0;
    bool escape = false, framed = false;
    auto reply = [&](const std::vector<uint8_t> &head, const std::vector<uint8_t> &payload) {
        std::vector<uint8_t> body = head;
        body.push_back((uint8_t)payload.size());
        body.insert(body.end(), payload.begin(), payload.end());
        uint8_t sum = 0;
        for (uint8_t b : body) sum += b;
        body.push_back(sum);
        std::vector<uint8_t> out = {0xaa};
        for (uint8_t b : body)
            if (b == 0xaa || b == 0xff) out.push_back(0xff), out.push_back((uint8_t)~b);
            else out.push_back(b);
        if (write(fd, out.data(), out.size()) != (ssize_t)out.size()) stop = true;
    };
    while (!stop) {
        pollfd p{fd, POLLIN, 0};
        if (poll(&p, 1, 50) <= 0) continue;
        uint8_t in[1024];
        ssize_t n = read(fd, in, sizeof in);
        if (n <= 0) continue;
        bool hello = false;
        for (ssize_t i = 0; i < n; i++) {
            uint8_t b = in[i];
            if (b == 0xaa && !escape) {
                hello = !framed;   // before the first message, a run of 0xaa is the handshake
                frame.clear();
                want = 6;
                continue;
            }
            if (!want) continue;
            if (b == 0xff && !escape) { escape = true; continue; }
            if (escape) b = (uint8_t)~b;
            escape = false;
            frame.push_back(b);
            if (frame.size() == 5) want = 6 + frame[4];
            if (frame.size() < want) continue;
            want = 0;
            framed = true;
            hello = false;
            const uint8_t node = frame[0], hi = frame[1], lo = frame[2], id = frame[3];
            const std::vector<uint8_t> req(frame.begin() + 5, frame.end() - 1);
            const std::vector<uint8_t> head = {uint8_t(node ? node | 0x80 : 0), hi, lo, id};
            switch (lo) {
            case 0x01: reply(head, {(uint8_t)nodes}); break;   // how many nodes
            case 0x02: {
                std::vector<uint8_t> v(44, 0);
                v[0] = 3;
                v[5] = 1, v[6] = 7;
                memcpy(&v[8], "ICCA", 4);
                memcpy(&v[12], "Oct 16 2026", 11);
                memcpy(&v[28], "12:00:00", 8);
                reply(head, v);
                break;
            }
            case 0x60: {
                const uint32_t mine = 0x12345678;
                crypts[node < 3 ? node : 0].set_keys(mine, (uint32_t)req[0] << 24 | req[1] << 16 | req[2] << 8 | req[3]);
                reply(head, {0x12, 0x34, 0x56, 0x78});
                break;
            }
            case 0x64: {
                // polls 3-8: a card; 10-11: the 1 key; 13: the 00 key (node 2: its own card, no keys)
                const int polls = ++polls_of[node < 3 ? node : 0];
                ReaderCrypt &crypt = crypts[node < 3 ? node : 0];
                uint8_t s[18] = {};
                s[0] = 4;
                double t = 0;
                if (hold) {
                    if (g_t0 == 0) g_t0 = hk::host::menukey::now();
                    t = hk::host::menukey::now() - g_t0;
                    if (hold_silent(t)) break;
                    if (t >= 1.6 && t < 1.9 && polls % 5 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(150));
                }
                if (!hold && polls >= 3 && polls <= 8) {
                    static const uint8_t uid[8] = {0xe0, 0x04, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
                    static const uint8_t uid2[8] = {0xe0, 0x04, 0x01, 0x02, 0x03, 0x04, 0x05, 0x07};
                    s[0] = 2;
                    memcpy(s + 2, node == 2 ? uid2 : uid, 8);
                }
                s[11] = 1;
                uint16_t keys = node == 2 ? 0 : polls == 10 || polls == 11 ? 0x0002 : polls == 13 ? 0x0010 : 0;   // a real reader's bits for 1 and 00
                if (hold) keys = hold_keys(t) ? 0x0248 : 0;   // 5, 7 and 3
                s[14] = keys >> 8, s[15] = keys & 0xff;
                const uint16_t crc = ReaderCrypt::crc(s, 16);
                s[16] = crc >> 8, s[17] = crc & 0xff;
                crypt.crypt(s, 18);
                reply(head, std::vector<uint8_t>(s, s + 18));
                break;
            }
            default: reply(head, {0}); break;   // start, reinitialise, read the card
            }
        }
        if (hello) {
            const uint8_t aa = 0xaa;
            if (write(fd, &aa, 1) != 1) stop = true;
        }
    }
}

static int hold_test(bool game_has_keys);
static int lag_test(int argc, char **argv);

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "hold") == 0) return hold_test(!(argc > 2 && strcmp(argv[2], "nokeys") == 0));
    if (argc > 1 && strcmp(argv[1], "lag") == 0) return lag_test(argc - 2, argv + 2);
    const int nodes = argc > 1 ? atoi(argv[1]) : 1;
    // CRC-16 (0x1021, from 0) as spice2x's table has it: one byte's CRC is its entry
    const uint8_t one = 0x01, ten = 0x10, ff = 0xff;
    CHECK(ReaderCrypt::crc(&one, 1) == 0x1021);
    CHECK(ReaderCrypt::crc(&ten, 1) == 0x1231);
    CHECK(ReaderCrypt::crc(&ff, 1) == 0x1ef0);
    // the stream undoes itself with the same keys
    uint8_t block[18], copy[18];
    for (int i = 0; i < 18; i++) block[i] = copy[i] = (uint8_t)(i * 37);
    ReaderCrypt a, b;
    a.set_keys(0xdeadbeef, 0x01020304);
    b.set_keys(0xdeadbeef, 0x01020304);
    a.crypt(block, 18);
    CHECK(memcmp(block, copy, 18) != 0);
    b.crypt(block, 18);
    CHECK(memcmp(block, copy, 18) == 0);

    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) || unlockpt(master)) {
        perror("posix_openpt");
        return 1;
    }
    const std::string slave = ptsname(master);
    std::atomic<bool> stop{false};
    std::thread fake(pretend_reader, master, std::ref(stop), nodes, false);

    std::string error;
    CHECK(hk::host::readers_option("--reader", [&] { return slave; }, &error) && error.empty());
    hk::host::readers_start();
    std::vector<std::string> cards, inputs;
    auto card = [&](int player, const std::string &n) {
        cards.push_back(std::to_string(player) + " " + n);
        return true;
    };
    auto input = [&](const std::string &name, int v) {
        if (name == "Keypad 00") return false;   // a game without the 00 key (pop'n 9-13, the 573)
        inputs.push_back(name + "=" + std::to_string(v));
        return true;
    };
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < until && inputs.size() < 4) {
        hk::host::readers_frame(card, input);
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    hk::host::readers_stop();
    stop = true;
    fake.join();
    close(master);

    if (nodes == 2) {   // both readers' cards, each its player's (in either order)
        CHECK(cards.size() == 2);
        CHECK(std::count(cards.begin(), cards.end(), "0 E004010203040506") == 1);
        CHECK(std::count(cards.begin(), cards.end(), "1 E004010203040507") == 1);
    } else {
        CHECK(cards.size() == 1);
        CHECK(!cards.empty() && cards[0] == "0 E004010203040506");
    }
    const std::vector<std::string> want = {"Keypad 1=1", "Keypad 1=0", "Keypad Enter=1", "Keypad Enter=0"};
    CHECK(inputs == want);
    for (auto &s : cards) printf("card %s\n", s.c_str());
    for (auto &s : inputs) printf("input %s\n", s.c_str());
    if (failures) fprintf(stderr, "%d failed\n", failures);
    else printf("readers: all passed\n");
    return failures ? 1 : 0;
}

// The 10-key held at known times (hold_keys above): what the game and the way out to the game
// menu are given, frame by frame, and when
static int hold_test(bool game_has_keys) {
    namespace mk = hk::host::menukey;
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) || unlockpt(master)) {
        perror("posix_openpt");
        return 1;
    }
    const std::string slave = ptsname(master);
    std::atomic<bool> stop{false};
    std::thread fake(pretend_reader, master, std::ref(stop), 1, true);
    std::string error;
    CHECK(hk::host::readers_option("--reader", [&] { return slave; }, &error) && error.empty());
    mk::set(true, 2.0);
    hk::host::readers_start();
    struct Seen {
        std::string what;
        double t;
    };
    std::vector<Seen> inputs;
    double fired = -1;
    auto rel = [] { return g_t0 == 0 ? -1.0 : mk::now() - g_t0; };
    auto card = [](int, const std::string &) { return true; };
    auto input = [&](const std::string &name, int v) {
        if (!game_has_keys) return false;
        inputs.push_back({name + "=" + std::to_string(v), rel()});
        return true;
    };
    const double until = mk::now() + 15;
    while (mk::now() < until && fired < 0 && (g_t0 == 0 || rel() < 9.5)) {
        hk::host::readers_frame(card, input);
        if (mk::frame(mk::now())) fired = rel();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    const std::string report = hk::host::readers_report(), hold = mk::report();
    hk::host::readers_stop();
    stop = true;
    fake.join();
    close(master);

    for (auto &s : inputs) printf("%.3f %s\n", s.t, s.what.c_str());
    printf("%s%s\ncompleted at %.3f\n", report.c_str(), hold.c_str(), fired);
    // completed once, 2 s after the last press (6.0); not by the press let go at 1.5, nor by the one
    // whose reader went quiet with the keys down
    CHECK(fired > 7.95 && fired < 8.25);
    CHECK(hold.find("3 holds begun, 2 let go") != std::string::npos);
    CHECK(hold.find("1 of them by a reader gone quiet") != std::string::npos);
    CHECK(hold.find("1 completed") != std::string::npos);
    // read often (a status each 16 ms: 40 and more a second, late answers and the quiet stretch's
    // unanswered ones counted in), the late answers taken in turn: never out of step, never lost
    const char *at = strstr(report.c_str(), " times, ");
    CHECK(at && atof(at + 8) > 40);
    CHECK(report.find(" 0 out of step") != std::string::npos);
    CHECK(report.find("lost 0 times") != std::string::npos);
    CHECK(report.find(" 0 unanswered") == std::string::npos);
    if (game_has_keys) {
        // the game: each key down within 60 ms of the reader's, up likewise, and up STALE_SECONDS
        // (and a frame or so) after the reader's last answer, a poll or so before it went quiet (the
        // answers from 1.6 to 1.9 that came late are caught up with: none taken a poll behind)
        auto when = [&](const std::string &what, int nth) {
            for (auto &s : inputs)
                if (s.what == what && nth-- == 0) return s.t;
            return -1.0;
        };
        const double d1 = when("Keypad 5=1", 0), u1 = when("Keypad 5=0", 0), d2 = when("Keypad 5=1", 1),
                     u2 = when("Keypad 5=0", 1), d3 = when("Keypad 5=1", 2);
        printf("Keypad 5 down %.3f up %.3f, down %.3f up %.3f, down %.3f\n", d1, u1, d2, u2, d3);
        CHECK(d1 >= 0.5 && d1 < 0.56);
        CHECK(u1 >= 1.5 && u1 < 1.56);
        CHECK(d2 >= 2.0 && d2 < 2.06);
        CHECK(u2 >= 2.6 - 0.03 + mk::STALE_SECONDS && u2 < 2.6 + mk::STALE_SECONDS + 0.08);
        CHECK(d3 >= 6.0 && d3 < 6.06);
        CHECK(std::count_if(inputs.begin(), inputs.end(), [](const Seen &s) { return s.what == "Keypad 7=1"; }) == 3);
    } else {
        CHECK(inputs.empty());
    }
    if (failures) fprintf(stderr, "%d failed\n", failures);
    else printf("readers (hold%s): all passed\n", game_has_keys ? "" : ", a game with no 10-key");
    return failures ? 1 : 0;
}

// ---- `lag`: readers as the hardware gives them ----
//
// The far end of the pseudo-terminal plays a bus of readers (two, or one with `one`) and the line
// between: each answer is made 2-20 ms after its ask (its reader's own time; a reader answers its
// asks in turn), goes on the wire at 57600 baud (0.17 ms a byte, one answer at a time) and is handed
// to the PC as the port would: `usb` (the default) in a clump every 16 ms, as a USB serial adapter's
// latency timer does; `fifo` 14 bytes at a time or when the line pauses, as a 16550; `byte` as each
// comes. Each 10-key is tapped every 0.25-0.6 s, a random key held 60-160 ms, as a PIN is typed.
// `late`: about one status in 40 answered 150 ms late (past readers.cpp's wait), one in 60 not at all.
// `busy`: a card read takes the reader 30-60 ms (looking for a card) before it answers anything.
// `blind`: for 120 ms after each card read the status says the 10-key isn't started (byte 11 0).
// `echo`: the line gives back what the PC sends. `quiet`: HK_READER_WAIT_QUIET=1.
// `check`: the case ctest runs (none out of step or lost, no tap doubled, most taps seen soon).
// `serve`: the readers' end only, for another program (the Windows build under Wine, its COM port
// mapped to the pseudo-terminal): says the terminal's name, then plays the readers for the seconds.
namespace lag {

using hk::host::menukey::now;

constexpr double kByte = 10.0 / 57600;   // a byte's time on the line
// The real reader's bits (readers.cpp's KEYS) and the names the game is given for them
constexpr uint16_t kBits[12] = {0x0001, 0x0002, 0x0020, 0x0200, 0x0004, 0x0040, 0x0400, 0x0008, 0x0080, 0x0800, 0x0100, 0x0010};
constexpr const char *kNames[12] = {"Keypad 0", "Keypad 1", "Keypad 2", "Keypad 3", "Keypad 4", "Keypad 5",
                                    "Keypad 6", "Keypad 7", "Keypad 8", "Keypad 9", "Keypad .", "Keypad 00"};

struct Tap {
    int node, key;
    double down, up;   // menukey::now()'s clock
};

struct Options {
    enum { USB, FIFO, BYTE } adapter = USB;
    bool late = false, busy = false, blind = false, echo = false, quiet = false, check = false, serve = false;
    int nodes = 2;
    double seconds = 12;
};

struct Pending {
    double due;   // when the reader starts sending it
    uint64_t order;
    std::vector<uint8_t> bytes;
};

class Bus {
public:
    Bus(int fd, const Options &o, const std::vector<Tap> &taps) : fd_(fd), o_(o), taps_(taps), rng_(7) {}

    void run(std::atomic<bool> &stop) {
        while (!stop) {
            take_in();
            send_out();
            timespec ts{0, 200000};
            pollfd p{fd_, POLLIN, 0};
            ppoll(&p, 1, &ts, nullptr);
        }
    }
    uint64_t asks = 0, late_sent = 0, dropped = 0, card_reads = 0;

private:
    double rnd(double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng_); }

    uint16_t keys_at(int node, double t, uint8_t &event) const {
        uint16_t k = 0;
        int presses = 0, last = 0;
        for (const Tap &tap : taps_) {
            if (tap.node != node || tap.down > t) continue;
            presses++, last = __builtin_ctz(kBits[tap.key]);   // (a key's number in the event is its bit's)
            if (t < tap.up) k |= kBits[tap.key];
        }
        event = presses ? (uint8_t)(0x80 | (presses & 7) << 4 | last) : 0;
        return k;
    }

    void answer(const std::vector<uint8_t> &head, const std::vector<uint8_t> &payload, double due) {
        std::vector<uint8_t> body = head;
        body.push_back((uint8_t)payload.size());
        body.insert(body.end(), payload.begin(), payload.end());
        uint8_t sum = 0;
        for (uint8_t b : body) sum += b;
        body.push_back(sum);
        std::vector<uint8_t> out = {0xaa};
        for (uint8_t b : body)
            if (b == 0xaa || b == 0xff) out.push_back(0xff), out.push_back((uint8_t)~b);
            else out.push_back(b);
        queue_.push_back({due, order_++, out});
    }

    // An ask, whole, at time t
    void ask(const std::vector<uint8_t> &frame, const std::vector<uint8_t> &raw, double t) {
        const uint8_t node = frame[0], hi = frame[1], lo = frame[2], id = frame[3];
        const int n = node < 3 ? node : 0;
        const std::vector<uint8_t> req(frame.begin() + 5, frame.end() - 1);
        const std::vector<uint8_t> head = {uint8_t(node ? node | 0x80 : 0), hi, lo, id};
        if (o_.echo) queue_.push_back({t, order_++, raw});
        asks++;
        double due = std::max(t, free_[n]) + rnd(0.002, 0.020);
        switch (lo) {
        case 0x01: answer(head, {(uint8_t)o_.nodes}, due); break;
        case 0x02: {
            std::vector<uint8_t> v(44, 0);
            v[0] = 3, v[5] = 1, v[6] = 7;
            memcpy(&v[8], "ICCA", 4);
            answer(head, v, due);
            break;
        }
        case 0x60:
            crypt_[n].set_keys(0x12345678u + n, (uint32_t)req[0] << 24 | req[1] << 16 | req[2] << 8 | req[3]);
            answer(head, {0x12, 0x34, 0x56, uint8_t(0x78 + n)}, due);
            break;
        case 0x61:
            card_reads++;
            if (o_.busy) due += rnd(0.030, 0.060);
            blind_until_[n] = due + 0.120;
            answer(head, {0}, due);
            break;
        case 0x64: {
            if (o_.late && rnd(0, 1) < 1.0 / 60) {
                dropped++;
                break;   // never answered (its status never made: the reader's stream stays where it is)
            }
            if (o_.late && rnd(0, 1) < 1.0 / 40) due += 0.150, late_sent++;
            uint8_t s[18] = {};
            s[0] = 1;
            uint8_t event = 0;
            const uint16_t keys = keys_at(n, due, event);
            s[11] = o_.blind && due < blind_until_[n] ? 0 : 3;
            s[12] = event;
            s[14] = keys >> 8, s[15] = keys & 0xff;
            const uint16_t crc = ReaderCrypt::crc(s, 16);
            s[16] = crc >> 8, s[17] = crc & 0xff;
            crypt_[n].crypt(s, 18);
            answer(head, std::vector<uint8_t>(s, s + 18), due);
            break;
        }
        default: answer(head, {0}, due); break;   // start, reinitialise
        }
        free_[n] = std::max(free_[n], due);
    }

    void take_in() {
        uint8_t in[1024];
        pollfd p{fd_, POLLIN, 0};
        if (poll(&p, 1, 0) <= 0) return;
        const ssize_t got = read(fd_, in, sizeof in);
        if (got <= 0) {   // (the terminal's other end not open yet, or closed while the readers connect again)
            timespec ts{0, 1000000};
            nanosleep(&ts, nullptr);
            return;
        }
        const double t = now();
        bool hello_seen = false;
        for (ssize_t i = 0; i < got; i++) {
            const uint8_t b = in[i];
            raw_.push_back(b);
            if (hello_ && b != 0xaa) {   // the first byte after the handshake's run of aa: an ask begun
                hello_ = false;
                zeros_ = 0;
                frame_.clear();
                raw_.assign({0xaa, b});
                want_ = 6;
                escape_ = false;
            } else if (b == 0x00 && !want_) {
                zeros_++;
                continue;
            } else if (b == 0xaa && (hello_ || zeros_ >= 64)) {   // the handshake: zeros, then aa; answer aa, start over
                hello_seen = true;
                hello_ = true;
                want_ = 0;
                queue_.clear();
                for (double &f : free_) f = 0;
                continue;
            } else if (b == 0xaa && !escape_) {
                frame_.clear();
                raw_.assign(1, 0xaa);
                want_ = 6;
                continue;
            } else {
                zeros_ = 0;
            }
            if (!want_) continue;
            if (b == 0xff && !escape_) {
                escape_ = true;
                continue;
            }
            frame_.push_back(escape_ ? (uint8_t)~b : b);
            escape_ = false;
            if (frame_.size() == 5) want_ = 6 + frame_[4];
            if (frame_.size() < want_) continue;
            want_ = 0;
            // the ask reaches the reader once its bytes have crossed the line
            ask(frame_, raw_, t + (double)raw_.size() * kByte);
        }
        if (hello_seen) {
            const uint8_t aa = 0xaa;
            if (write(fd_, &aa, 1) != 1) return;
        }
    }

    // The answers onto the line in turn, and what has crossed it handed to the PC as the adapter would
    void send_out() {
        const double t = now();
        for (;;) {
            if (wire_.empty()) {
                auto it = std::min_element(queue_.begin(), queue_.end(), [](const Pending &a, const Pending &b) {
                    return a.due != b.due ? a.due < b.due : a.order < b.order;
                });
                if (it == queue_.end() || it->due > t) break;
                wire_start_ = std::max(it->due, wire_end_);
                wire_ = std::move(it->bytes);
                queue_.erase(it);
                wire_sent_ = 0;
            }
            while (wire_sent_ < wire_.size() && wire_start_ + (double)(wire_sent_ + 1) * kByte <= t) {
                crossed_.push_back(wire_[wire_sent_]);
                last_cross_ = wire_start_ + (double)(wire_sent_ + 1) * kByte;
                wire_sent_++;
            }
            if (wire_sent_ < wire_.size()) break;
            wire_end_ = wire_start_ + (double)wire_.size() * kByte;
            wire_.clear();
        }
        if (crossed_.empty()) return;
        bool hand = false;
        switch (o_.adapter) {
        case Options::BYTE: hand = true; break;
        case Options::FIFO: hand = crossed_.size() >= 14 || t - last_cross_ >= 4 * kByte; break;
        case Options::USB:   // its latency timer: every 16 ms, or a full 62-byte packet
            hand = crossed_.size() >= 62 || t >= next_tick_;
            break;
        }
        if (t >= next_tick_) next_tick_ = t - std::fmod(t, 0.016) + 0.016;
        if (!hand) return;
        if (write(fd_, crossed_.data(), crossed_.size()) < 0) return;
        crossed_.clear();
    }

    int fd_;
    const Options &o_;
    const std::vector<Tap> &taps_;
    std::mt19937 rng_;
    ReaderCrypt crypt_[3];
    double free_[3] = {0, 0, 0}, blind_until_[3] = {0, 0, 0};
    std::vector<uint8_t> frame_, raw_;
    size_t want_ = 0;
    bool escape_ = false, hello_ = false;
    int zeros_ = 0;
    std::vector<Pending> queue_;
    uint64_t order_ = 0;
    std::vector<uint8_t> wire_, crossed_;
    size_t wire_sent_ = 0;
    double wire_start_ = 0, wire_end_ = 0, last_cross_ = 0, next_tick_ = 0;
};

}  // namespace lag

static int lag_test(int argc, char **argv) {
    lag::Options o;
    for (int i = 0; i < argc; i++) {
        const std::string w = argv[i];
        if (w == "usb") o.adapter = lag::Options::USB;
        else if (w == "fifo") o.adapter = lag::Options::FIFO;
        else if (w == "byte") o.adapter = lag::Options::BYTE;
        else if (w == "late") o.late = true;
        else if (w == "busy") o.busy = true;
        else if (w == "blind") o.blind = true;
        else if (w == "echo") o.echo = true;
        else if (w == "quiet") o.quiet = true;
        else if (w == "check") o.check = true;
        else if (w == "serve") o.serve = true;
        else if (w == "one") o.nodes = 1;
        else if (atof(w.c_str()) > 0) o.seconds = atof(w.c_str());
        else {
            fprintf(stderr, "lag: unknown word %s\n", w.c_str());
            return 2;
        }
    }
    if (o.quiet) setenv("HK_READER_WAIT_QUIET", "1", 1);
    // the taps, from 2 s on (after the readers have been connected)
    const double t0 = lag::now() + 2.0;
    std::vector<lag::Tap> taps;
    std::mt19937 rng(11);
    auto rnd = [&](double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng); };
    for (int node = 1; node <= o.nodes; node++)
        for (double t = t0 + rnd(0, 0.3); t < t0 + o.seconds - 0.5; t += rnd(0.25, 0.6)) {
            const double held = rnd(0.060, 0.160);
            taps.push_back({node, (int)(rng() % 12), t, t + held});
            t += held;
        }

    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) || unlockpt(master)) {
        perror("posix_openpt");
        return 1;
    }
    const std::string slave = ptsname(master);
    std::atomic<bool> stop{false};
    lag::Bus bus(master, o, taps);
    std::thread fake([&] { bus.run(stop); });
    if (o.serve) {
        printf("serving %s\n", slave.c_str());
        fflush(stdout);
        while (lag::now() < t0 + o.seconds) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        stop = true;
        fake.join();
        close(master);
        size_t made[2] = {0, 0};
        for (const lag::Tap &tap : taps) made[tap.node - 1]++;
        printf("the line: %llu asks, %llu card reads, %llu statuses late, %llu never answered; taps made %zu and %zu\n",
               (unsigned long long)bus.asks, (unsigned long long)bus.card_reads, (unsigned long long)bus.late_sent,
               (unsigned long long)bus.dropped, made[0], made[1]);
        return 0;
    }
    std::string error;
    CHECK(hk::host::readers_option("--reader", [&] { return slave; }, &error) && error.empty());
    hk::host::readers_start();
    struct Seen {
        std::string what;
        double t;
    };
    std::vector<Seen> inputs;
    auto card = [](int, const std::string &) { return true; };
    auto input = [&](const std::string &name, int v) {
        inputs.push_back({name + "=" + std::to_string(v), lag::now()});
        return true;
    };
    // the game's frames, 60 a second
    auto next = std::chrono::steady_clock::now();
    while (lag::now() < t0 + o.seconds) {
        hk::host::readers_frame(card, input);
        next += std::chrono::microseconds(16667);
        std::this_thread::sleep_until(next);
    }
    const std::string report = hk::host::readers_report();
    hk::host::readers_stop();
    stop = true;
    fake.join();
    close(master);

    // each tap: the game's first press of its key from its going down to the next tap of that key
    std::vector<double> lags;
    int missed = 0, doubled = 0;
    for (size_t i = 0; i < taps.size(); i++) {
        const lag::Tap &tap = taps[i];
        const std::string want = std::string(tap.node == 2 ? "P2 " : "") + lag::kNames[tap.key] + "=1";
        double until = 1e300;
        for (size_t j = i + 1; j < taps.size(); j++)
            if (taps[j].node == tap.node && taps[j].key == tap.key) {
                until = taps[j].down;
                break;
            }
        int presses = 0;
        double first = -1;
        for (const Seen &s : inputs)
            if (s.what == want && s.t >= tap.down && s.t < until) {
                if (!presses++) first = s.t;
            }
        if (!presses) missed++;
        else lags.push_back((first - tap.down) * 1000);
        if (presses > 1) doubled++;
    }
    std::sort(lags.begin(), lags.end());
    auto at = [&](double q) { return lags.empty() ? -1.0 : lags[std::min(lags.size() - 1, (size_t)(q * (double)lags.size()))]; };
    double mean = 0;
    for (double l : lags) mean += l;
    mean = lags.empty() ? -1 : mean / (double)lags.size();
    printf("%s", report.c_str());
    printf("the line: %llu asks, %llu card reads, %llu statuses late, %llu never answered\n", (unsigned long long)bus.asks,
           (unsigned long long)bus.card_reads, (unsigned long long)bus.late_sent, (unsigned long long)bus.dropped);
    printf("taps: %zu, missed %d, doubled %d; to the game (ms): mean %.1f, median %.1f, 90%% %.1f, worst %.1f\n", taps.size(),
           missed, doubled, mean, at(0.5), at(0.9), lags.empty() ? -1.0 : lags.back());
    if (o.check) {
        // with `late`: answers that come after their wait were taken (by their reader's next ask), and
        // neither reader went out of step or was lost for them (0.15.0 took one reader's late status
        // for the other's: out of step, connecting again, a second and more of keys not read)
        CHECK(!o.late || (bus.late_sent > 0 && report.find(" 0 taken late") == std::string::npos));
        CHECK(report.find(" 1 out of step") == std::string::npos);
        CHECK(report.find(" 0 out of step") != std::string::npos);
        CHECK(report.find("lost 0 times") != std::string::npos);
        CHECK(doubled == 0);
        CHECK(lags.size() * 4 >= taps.size() * 3);   // (a tap shorter than a gap between readings is missed: the held keys are read, not the key events)
        CHECK(at(0.9) < 150);
    }
    if (failures) fprintf(stderr, "%d failed\n", failures);
    else printf("readers (lag): all passed\n");
    return failures ? 1 : 0;
}
