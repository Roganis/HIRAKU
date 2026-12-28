// SPDX-License-Identifier: GPL-3.0-or-later
// What a device sees of a byte or half stored on a 32-bit bus (the shim's write_dword with a mask,
// which the R3000's sb and sh use): as in MAME, the processor's whole register, with the lanes
// stored as the mask. Memory and byte devices take the lanes alone. beatmania IIDX on Twinkle
// writes its 14 key lamps with one sb: with the byte alone, 2P's keys 2 to 7 never lit. No game needed.
#include "emu.h"

#include <cstdio>
#include <vector>

namespace {

int g_failed = 0;
#define CHECK(c) \
    do { \
        if (!(c)) printf("test_bus_lanes.cpp:%d: CHECK failed: %s\n", __LINE__, #c), g_failed++; \
    } while (0)

struct Write {
    offs_t offset;
    u32 data, mask;
    bool operator==(const Write &) const = default;
};

class board : public device_t {
public:
    board(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock = 0)
        : device_t(mconfig, TYPE, tag, owner, clock),
          m_config("program", ENDIANNESS_LITTLE, 32, 32, 0, address_map_constructor(&board::map, this)) {}
    static const device_creator<board> TYPE;
    std::vector<Write> lamps, masked, wide, bytes;

    void lamps_w(u16 data) { lamps.push_back({0, data, 0}); }   // no mask: Twinkle's key lamps
    void masked_w(offs_t offset, u16 data, u16 mem_mask) { masked.push_back({offset, data, mem_mask}); }
    void wide_w(offs_t offset, u32 data, u32 mem_mask) { wide.push_back({offset, data, mem_mask}); }
    void bytes_w(offs_t offset, u8 data) { bytes.push_back({offset, data, 0}); }
    void map(address_map &map) {
        map(0x0000, 0x0fff).ram();
        map(0x2000, 0x2001).w(&board::lamps_w);
        map(0x3000, 0x3003).w(&board::masked_w);
        map(0x4000, 0x4007).w(&board::wide_w);
        map(0x5000, 0x5007).w(&board::bytes_w).umask32(0x00ff00ff);
    }
    space_config_vector memory_space_config() const override { return {std::make_pair(0, &m_config)}; }
    void device_start() override {}

private:
    address_space_config m_config;
};
const device_creator<board> board::TYPE("board", "a 32-bit bus with devices on it");

// as psxcpu_device stores: the register shifted to its lanes, with their mask
void sb(address_space &s, offs_t a, u32 v) { s.write_dword(a, v << (8 * (a & 3)), 0xffu << (8 * (a & 3))); }
void sh(address_space &s, offs_t a, u32 v) { s.write_dword(a, v << (8 * (a & 2)), 0xffffu << (8 * (a & 2))); }

}  // namespace

int main() {
    running_machine m;
    board *b = &board::TYPE(m.config(), "");
    m.start();
    m.reset();
    address_space &s = b->space(0);

    // the lamps: every one of the 14 bits, by a byte store
    for (int k = 0; k < 14; k++) sb(s, 0x2000, 1u << k);
    CHECK(b->lamps.size() == 14);
    for (size_t k = 0; k < b->lamps.size(); k++) CHECK(b->lamps[k].data == 1u << k);
    b->lamps.clear();
    sh(s, 0x2000, 0xffff3fff);
    CHECK(b->lamps == (std::vector<Write>{{0, 0x3fff, 0}}));

    // a 16-bit device that takes the mask: the lanes stored are told from the rest
    sb(s, 0x3000, 0x1234);
    sb(s, 0x3001, 0x56);
    sb(s, 0x3002, 0x789a);
    sh(s, 0x3002, 0xbcde);
    CHECK(b->masked == (std::vector<Write>{{0, 0x1234, 0x00ff}, {0, 0x5600, 0xff00}, {1, 0x789a, 0x00ff}, {1, 0xbcde, 0xffff}}));

    // one as wide as the bus; a whole word as ever
    sb(s, 0x4004, 0xaabbccdd);
    s.write_dword(0x4000, 0x11223344);
    CHECK(b->wide == (std::vector<Write>{{1, 0xaabbccdd, 0x000000ff}, {0, 0x11223344, 0xffffffff}}));

    // byte devices on lanes 0 and 2: their own byte, and nothing for a store on another lane
    sb(s, 0x5000, 0x1ff12);
    sb(s, 0x5001, 0x34);
    sb(s, 0x5006, 0xff56);
    CHECK(b->bytes == (std::vector<Write>{{0, 0x12, 0}, {3, 0x56, 0}}));

    // memory: the bytes stored and no others
    s.write_dword(0x100, 0x11223344);
    sb(s, 0x101, 0xffffffaa);
    CHECK(s.read_dword(0x100) == 0x1122aa44);
    sh(s, 0x102, 0xffffbbcc);
    CHECK(s.read_dword(0x100) == 0xbbccaa44);

    printf(g_failed ? "test_bus_lanes: %d FAILED\n" : "test_bus_lanes: a device sees the register whole and the lanes stored\n", g_failed);
    return g_failed ? 1 : 0;
}
