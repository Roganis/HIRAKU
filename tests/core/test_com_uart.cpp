// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdio>
#include <utility>
#include <vector>

#include "firebeat/com_uart.h"

using namespace hk;
using hk::fb::ComUart;

namespace {
int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #c); ++fails; } } while (0)

void configure(ComUart &u, uint8_t divisor) {
    u.write(3, 0x80);
    u.write(0, divisor);
    u.write(1, 0);
    u.write(3, 3);
    u.write(2, 0x8f);
    u.write(1, 1);
}

void exchange(ComUart &sender, ComUart &receiver, uint64_t character) {
    const std::vector<uint8_t> pattern = {0xc0, 0x00, 0x01, 0x02, 0x09, 0x47, 0x43, 0x41, 0xff};
    std::vector<uint8_t> completed;
    std::vector<uint64_t> times;
    sender.on_tx = [&](uint8_t b) { completed.push_back(b); times.push_back(now()); };
    sender.write(1, 3);
    CHECK(sender.read(2) == 0xc2);
    for (uint8_t b : pattern) sender.write(0, b);
    CHECK(!(sender.read(5) & 0x20));
    sched_idle(character * 8);
    CHECK(receiver.read(2) == 0xc4);
    for (size_t i = 0; i < 8; ++i) CHECK(receiver.read(0) == pattern[i]);
    CHECK(receiver.read(2) == 0xc1);
    sched_idle(character * 2);
    CHECK(completed == pattern);
    CHECK(times.size() == pattern.size());
    if (times.size() == pattern.size())
        for (size_t i = 1; i < times.size(); ++i) CHECK(times[i] - times[i - 1] == character);
    CHECK(sender.read(5) == 0x60);
    CHECK(sender.read(2) == 0xc2);
    CHECK(receiver.read(2) == 0xc1);
    CHECK(receiver.read(5) & 1);
    sched_idle(character * 5);
    CHECK(receiver.read(2) == 0xcc);
    CHECK(receiver.read(0) == pattern.back());
    CHECK(receiver.read(2) == 0xc1);
    sender.write(1, 1);
    sender.on_tx = {};
}
// A CPU poll after two wire edges were due: the start bit must still be
// visible to the receiver's sample between them.
void late_wire(unsigned first, unsigned last) {
    sched_reset();
    ComUart receiver("late-rx");
    configure(receiver, 11);
    constexpr uint8_t byte = 0x55;
    constexpr uint64_t start = 100, character = 5729;
    const auto deadline = [&](unsigned i) { return start + (character * i + 5) / 10; };
    unsigned bit = 0;
    Timer wire("late-wire", [&] {
        const int level = bit == 0 ? 0 : bit == 9 ? 1 : (byte >> (bit - 1)) & 1;
        receiver.write_rxd_at(level, wire.fired_at());
        if (++bit < 10) wire.at_ordered(deadline(bit));
    });
    wire.at_ordered(start);
    sched_idle(deadline(first) - 1);
    charge(deadline(last) + 1 - now());
    sched_sync();
    CHECK(now() == deadline(last) + 1);
    sched_idle(character * 2);
    CHECK((receiver.read(5) & 0x1f) == 1);
    CHECK(receiver.read(0) == byte);
}
// A poll late enough to move the first data edge past the MSU's sample
// centre, but not late enough to collapse two outgoing edges.
void late_transmit(uint64_t late_poll) {
    sched_reset();
    ComUart sender("late-tx");
    configure(sender, 11);
    const std::vector<uint8_t> pattern = {0x55, 0xc0};
    std::vector<std::pair<uint64_t, int>> wire;
    sender.on_txd = [&](int level, uint64_t tick) { wire.emplace_back(tick, level); };
    const uint64_t start = now();
    for (uint8_t b : pattern) sender.write(0, b);
    charge(late_poll);
    sched_sync();
    CHECK(now() == start + late_poll);
    sched_idle(5908 * 3);
    CHECK(wire.size() == pattern.size() * 10);
    if (wire.size() != pattern.size() * 10) return;
    const auto sample = [&](uint64_t tick) {
        int level = 1;
        for (const auto &[time, state] : wire) {
            if (time > tick) break;
            level = state;
        }
        return level;
    };
    for (size_t frame = 0; frame < pattern.size(); ++frame) {
        const uint64_t t = start + frame * 5908;
        for (unsigned bit = 0; bit < 10; ++bit) {
            constexpr uint64_t clock = 19'660'800;
            const uint64_t offset = (CPU_HZ * 16 * 11 * bit + clock / 2) / clock;
            CHECK(wire[frame * 10 + bit].first == t + offset);
        }
        const auto center = [&](unsigned bit) {
            return t + (CPU_HZ * (2 * bit + 1) + 115200) / (2 * 115200);
        };
        uint8_t received = 0;
        for (unsigned i = 0; i < 8; ++i)
            received |= static_cast<uint8_t>(sample(center(i + 1)) << i);
        CHECK(sample(center(0)) == 0);
        CHECK(received == pattern[frame]);
        CHECK(sample(center(9)) == 1);
    }
}
}

int main() {
    sched_reset();
    ComUart firebeat("fb"), msu("msu", 18'432'000);
    bool irq = false;
    firebeat.irq = [&](bool on) { irq = on; };
    firebeat.on_txd = [&](int state, uint64_t tick) { msu.write_rxd_at(state, tick); };
    msu.on_txd = [&](int state, uint64_t tick) { firebeat.write_rxd_at(state, tick); };
    firebeat.on_rts = [&](int state) { msu.write_cts(state); };
    msu.on_rts = [&](int state) { firebeat.write_cts(state); };
    firebeat.on_dtr = [&](int state) { msu.write_dsr(state); };
    msu.on_dtr = [&](int state) { firebeat.write_dsr(state); };
    configure(firebeat, 11);
    configure(msu, 10);
    exchange(firebeat, msu, 5908);
    exchange(msu, firebeat, 5729);

    // Active-low modem lines, with deltas acknowledged by reading MSR.
    firebeat.write(1, 8);
    msu.write(4, 3);
    CHECK(irq);
    CHECK(firebeat.read(2) == 0xc0);
    CHECK(firebeat.read(6) == 0x33);
    CHECK(!irq);
    CHECK(firebeat.read(6) == 0x30);
    msu.write(4, 0);
    CHECK(firebeat.read(6) == 3);

    // A full receive FIFO retains its first sixteen bytes and signals overrun.
    firebeat.write(1, 5);
    for (unsigned i = 0; i < 17; ++i) msu.write(0, i);
    sched_idle(5729 * 18);
    CHECK(firebeat.read(2) == 0xc6);
    CHECK(firebeat.read(5) & 2);
    CHECK(firebeat.read(2) == 0xc4);
    for (unsigned i = 0; i < 16; ++i) CHECK(firebeat.read(0) == i);
    CHECK(firebeat.read(2) == 0xc1);

    // Resetting the transmit FIFO must not discard a byte already in the shifter.
    std::vector<uint8_t> completed;
    msu.on_tx = [&](uint8_t b) { completed.push_back(b); };
    msu.write(0, 0x33);
    msu.write(0, 0x44);
    msu.write(2, 0x85);
    sched_idle(5729 * 3);
    CHECK(completed.size() == 1 && completed[0] == 0x33);
    CHECK(firebeat.read(0) == 0x33);

    late_wire(0, 1);   // late start pulse
    late_wire(2, 3);   // late data pulse while the receiver is active
    late_wire(0, 9);   // a whole character is due at the same CPU poll

    late_transmit(1000);  // one late edge, without collapsing the waveform
    late_transmit(6500);  // catch up through a complete character and the next start

    printf("FireBeat COM UART: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
