// SPDX-License-Identifier: GPL-3.0-only
#include "k573msu_routing.h"

#include <array>
#include <cstdio>

namespace {
int failures = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #c); ++failures; } } while (0)

using namespace k573msu_routing;

struct fixture
{
    std::uint32_t shadow[0x100]{};

    void write(unsigned addr, std::uint16_t value)
    {
        CHECK(is_register(addr));
        shadow[addr / 2] = value;
    }

    state current() const { return decode(read_registers(shadow)); }
};

void expect(const state &s, std::array<std::uint8_t, 4> modes,
            std::array<std::uint8_t, 4> sources, unsigned fifo_mask,
            std::array<std::uint8_t, 4> candidates)
{
    for (unsigned i = 0; i < s.channels.size(); ++i) {
        CHECK(s.channels[i].routing_fields[0] == modes[i]);
        CHECK(s.channels[i].source == sources[i]);
        CHECK(s.channels[i].fifo_enabled == ((fifo_mask & (1U << i)) != 0));
    }
    CHECK(s.candidate_groups == candidates);
}

void test_register_layout()
{
    fixture f;
    expect(f.current(), {0, 0, 0, 0}, {0, 0, 0, 0}, 0, {});

    f.write(0x40, 0xfff0);
    f.write(0x50, 0x1be4);
    f.write(0x52, 0x6c93);
    f.write(0x5e, 0xfedc); // reserved nibble bits do not change 2-bit sources
    f.write(0x4c, 0x010c);
    f.write(0x4e, 0x0008);
    f.write(0x54, 0x0164);
    f.write(0x56, 0x0200); // bit 9 is not FIFO enable
    const auto regs = read_registers(f.shadow);
    CHECK(regs.status == 0xfff0);
    CHECK((regs.routing == std::array<std::uint16_t, 2>{0x1be4, 0x6c93}));
    CHECK((regs.control == std::array<std::uint16_t, 4>{0x010c, 0x0008, 0x0164, 0x0200}));
    const auto s = f.current();
    expect(s, {0, 3, 1, 2}, {3, 2, 1, 0}, 0x5, {});
    CHECK((s.channels[0].routing_fields == std::array<std::uint8_t, 4>{0, 1, 2, 3}));
    CHECK((s.channels[1].routing_fields == std::array<std::uint8_t, 4>{3, 2, 1, 0}));
    CHECK((s.channels[2].routing_fields == std::array<std::uint8_t, 4>{1, 2, 3, 0}));
    CHECK((s.channels[3].routing_fields == std::array<std::uint8_t, 4>{2, 1, 0, 3}));
    CHECK(!is_register(0x24));
    CHECK(!is_register(0x60));
}

void test_observed_transitions()
{
    fixture f;
    // Condensed snapshots of the observed start, single/two/three-cabinet and
    // teardown patterns. Only public register values, no disc/firmware.
    f.write(0x40, 0xfff0);
    f.write(0x50, 0x95c5);
    f.write(0x52, 0xd1d4);
    f.write(0x5e, 0x0123);
    expect(f.current(), {2, 3, 3, 3}, {0, 1, 2, 3}, 0, {});

    f.write(0x50, 0x5555);
    f.write(0x52, 0x51d4);
    f.write(0x54, 0x0004);
    expect(f.current(), {1, 1, 1, 3}, {0, 1, 2, 3}, 0, {});

    // Solo decoding does not form a candidate group.
    f.write(0x50, 0xd555);
    f.write(0x4c, 0x0100);
    expect(f.current(), {3, 1, 1, 3}, {0, 1, 2, 3}, 1, {});

    // Two cabinets, with the receiver FIFO disabled. A selector write
    // alone does not form a group before the receiver mode changes.
    f.write(0x50, 0xc555);
    f.write(0x5e, 0x0023);
    expect(f.current(), {3, 1, 1, 3}, {0, 0, 2, 3}, 1, {});
    f.write(0x50, 0xc595);
    expect(f.current(), {3, 2, 1, 3}, {0, 0, 2, 3}, 1, {3, 0, 0, 0});

    // Three cabinets with the third decoder also active.
    f.write(0x50, 0xc191);
    f.write(0x5e, 0x0003);
    expect(f.current(), {3, 2, 1, 3}, {0, 0, 0, 3}, 1, {3, 0, 0, 0});
    f.write(0x52, 0x91d4);
    f.write(0x52, 0x81d4);
    f.write(0x4c, 0x010c);
    f.write(0x4e, 0x0008);
    f.write(0x54, 0x0164);
    expect(f.current(), {3, 2, 2, 3}, {0, 0, 0, 3}, 5, {7, 0, 0, 0});

    // The source leaves before the receivers. Do not keep a group merely
    // because receiver modes, FIFOs and selectors have not changed yet.
    f.write(0x50, 0x4191);
    expect(f.current(), {1, 2, 2, 3}, {0, 0, 0, 3}, 5, {});
    // Selectors remain stale after playback; no candidate group remains.
    f.write(0x50, 0x5555);
    f.write(0x52, 0x51d4);
    f.write(0x4c, 0x0000);
    f.write(0x4e, 0x0000);
    f.write(0x54, 0x0004);
    expect(f.current(), {1, 1, 1, 3}, {0, 0, 0, 3}, 0, {});
}

void test_candidate_constraints()
{
    // Synthetic configuration for each possible source. Do not assume index
    // zero is always the source, or that a FIFO identifies a group.
    for (unsigned source = 0; source < 4; ++source) {
        registers r{};
        const unsigned member = (source + 1) % 4;
        r.routing[source / 2] |= static_cast<std::uint16_t>(3U << (source % 2 ? 6 : 14));
        r.routing[member / 2] |= static_cast<std::uint16_t>(2U << (member % 2 ? 6 : 14));
        r.sources = static_cast<std::uint16_t>((source << (12 - 4 * source)) |
                                               (source << (12 - 4 * member)));
        std::array<std::uint8_t, 4> expected{};
        expected[source] = static_cast<std::uint8_t>((1U << source) | (1U << member));
        CHECK(decode(r).candidate_groups == expected);
        // Receiver selects itself instead.
        r.sources ^= static_cast<std::uint16_t>((source ^ member) << (12 - 4 * member));
        CHECK((decode(r).candidate_groups == std::array<std::uint8_t, 4>{}));
    }
}
}

int main()
{
    test_register_layout();
    test_observed_transitions();
    test_candidate_constraints();
    printf("MSU routing state: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
