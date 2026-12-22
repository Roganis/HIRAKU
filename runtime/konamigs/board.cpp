// SPDX-License-Identifier: GPL-3.0-or-later
// The Konami GS board (GSAN1): MAME's konamigs.cpp (BSD-3-Clause, MetalliC) as a device tree on the
// framework shim, with MAME's own devices. The driver class below follows gsan_state for the gsan
// machine (ddrkids); where it differs, a comment says so. The Q2SD renderer is the driver's own code.
#include "konamigs/board.h"

#include "shell/cabinet.h"
#include "shell/sys.h"

#include "emu.h"
#include "screen.h"
#include "speaker.h"

#include "bus/ata/ataintf.h"
#include "bus/ata/hdd.h"
#include "cpu/sh/sh3comn.h"
#include "cpu/sh/sh4.h"
#include "imagedev/harddriv.h"
#include "machine/s3520cf.h"
#include "sound/ymz280b.h"
#include "dirtc.h"

#include <cstdio>
#include <cstring>
#include <map>

namespace hk::konamigs {

namespace {

std::vector<u8> load_file(const std::string &path) {
    std::vector<u8> d;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return d;
    fseek(f, 0, SEEK_END);
    d.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    if (fread(d.data(), 1, d.size(), f) != d.size()) d.clear();
    fclose(f);
    return d;
}

// MAME's gsan_devices: the card on the ATA bus
void gsan_devices(device_slot_interface &device) {
    device.option_add("cfcard", ATA_CF);
}

class gsan_state : public device_t {
public:
    gsan_state(const machine_config &mconfig, const char *tag, device_t *owner, u32 clock = 0)
        : device_t(mconfig, GSAN_STATE, tag, owner, clock),
          m_maincpu(*this, "maincpu"),
          m_ymz(*this, "ymz"),
          m_ata(*this, "ata"),
          m_rtc(*this, "rtc"),
          m_ymzram(*this, "ymz_ram"),
          m_screen(*this, "screen") {}

    static const device_creator<gsan_state> GSAN_STATE;

    Config cfg;

    required_device<sh7709_device> m_maincpu;
    required_device<ymz280b_device> m_ymz;
    required_device<ata_interface_device> m_ata;
    required_device<rtc4553_device> m_rtc;
    required_shared_ptr<u8> m_ymzram;
    required_device<screen_device> m_screen;
    // MAME's memory_share_creator<u16> m_vram and m_gpuregs (little-endian u16s); video RAM with
    // spare words past its end for a command list that runs off it (do_render)
    std::vector<u16> m_vram = std::vector<u16>(0x800000 / 2 + 0x10000);
    std::vector<u16> m_gpuregs = std::vector<u16>(0x800 / 2);

    // inputs, as MAME's ports read (ddrkids' INPUT_PORTS): active low, every bit defined
    u8 m_port_f = 0xff;   // 0x04 Test, 0x08 Service, 0x10 Coin, 0x20 Start, 0x40 Select R, 0x80 Select L
    u8 m_port_l = 0xff;   // 0x01 S2, 0x02 S1, 0x10 Down, 0x20 Right, 0x40 Up, 0x80 Left
    u16 m_dsw = 0x0b03;
    // the RTCW port's output fields, each called when its bit changes (ioport_port::write)
    int m_rtcw_old[4] = {0, 0, 0, 0};

    u8 m_portc_data = 0xff;
    u8 m_porte_data = 0xff;
    // outputs, kept here (MAME shows none but the coin counter): each of cab::lamps(family)'s, 1 = lit
    // (reg 0 = port C, 1 = port E; all active low)
    std::vector<u8> m_lamps;
    u64 m_lamp_changes = 0;
    int m_coin_last = 0;
    u64 m_coins = 0;
    void update_lamps();

    void device_add_mconfig(machine_config &config) override;
    void device_start() override;                  // MAME's machine_start: after every other device
    void device_reset_after_children() override;   // machine_reset

    void main_map(address_map &map);
    void main_port(address_map &map);
    void ymz280b_map(address_map &map);

    // ---- handlers (konamigs.cpp) ----
    u8 ymzram_r(offs_t offset) { return m_ymzram[offset]; }
    void ymzram_w(offs_t offset, u8 data) { m_ymzram[offset] = data; }
    u16 cf_regs_r(offs_t offset, u16 mem_mask);
    void cf_regs_w(offs_t offset, u16 data, u16 mem_mask);
    u16 cf_data_r() { return m_ata->cs0_r(0); }
    void cf_data_w(u16 data) { m_ata->cs0_w(0, data); }
    u8 rtc_r() { return m_rtc->read_bit() & 1; }   // RTCR: the data line on bit 0, the rest 0 (IPT_UNKNOWN, active high)
    void rtc_w(u8 data);
    u64 portc_r() { return m_portc_data; }
    void portc_w(u64 data);
    u64 porte_r() { return m_porte_data; }
    void porte_w(u64 data) { m_porte_data = (u8)data; update_lamps(); }
    u64 portf_r() { return m_port_f; }
    u64 portl_r() { return m_port_l; }
    u16 dipsw_r() { return m_dsw; }

    // Q2SD GPU
    u16 gpu_r(offs_t offset) { return m_gpuregs[offset]; }
    void gpu_w(offs_t offset, u16 data, u16 mem_mask = 0xffff);
    u16 vram_r(offs_t offset) { return m_vram[offset]; }
    void vram_w(offs_t offset, u16 data, u16 mem_mask) { COMBINE_DATA(&m_vram[offset]); }
    void vblank(int state);
    void do_render(bool vbkem);
    void draw_quad_tex(u16 cmd, u16 *data);
    void draw_quad_bin(u16 cmd, u16 *data);
    void fill_quad(u16 cmd, u16 *data);
    void draw_line(u16 cmd, u16 *data);

    int m_dbmode = 0;
    bool m_fg16bit = false;
    bool m_bg16bit = false;
    bool m_rend16bit = false;
    bool m_width1024 = false;
    bool m_rsae = false;
    bool m_vbkem = false;
    s16 m_xo = 0;
    s16 m_yo = 0;
    s16 m_uxmin = 0;
    s16 m_uxmax = 0;
    s16 m_uymin = 0;
    s16 m_uymax = 0;
    s16 m_sxmax = 0;
    s16 m_symax = 0;

    u32 get_rend_offset() {
        u16 val = m_rsae ? m_gpuregs[0x098 / 2] : m_gpuregs[0x014 / 2 + (BIT(m_gpuregs[0x002 / 2], 8) ? 0 : 1)];
        return (val & 0x7f) << 16;
    }
    u16 get_color(u8 col) {
        return ((m_gpuregs[0x100 + col * 2] & 0x00f8) << 8) | ((m_gpuregs[0x101 + col * 2] & 0xfc00) >> 5) |
               ((m_gpuregs[0x101 + col * 2] & 0x00f8) >> 3);
    }
    u16 get_pixel(u32 offset, u16 x, u16 y, bool bits16) {
        if (bits16) {
            if (!m_width1024)
                offset += ((x & 0xf) << 1) + ((y & 0xf) << 5) + ((x & 0x01f0) << 5) + ((y & 0x1ff0) << 10);
            else
                offset += ((x & 0xf) << 1) + ((y & 0xf) << 5) + ((x & 0x03f0) << 5) + ((y & 0x0ff0) << 11);
            offset &= 0x7fffff;
            return m_vram[offset / 2];
        } else {
            if (!m_width1024)
                offset += ((x & 0x1f) << 0) + ((y & 0xf) << 5) + ((x & 0x01e0) << 4) + ((y & 0x3ff0) << 9);
            else
                offset += ((x & 0x1f) << 0) + ((y & 0xf) << 5) + ((x & 0x03e0) << 4) + ((y & 0x1ff0) << 10);
            offset &= 0x7fffff;
            return (m_vram[offset / 2] >> ((offset & 1) * 8)) & 0xff;
        }
    }
    void put_pixel(u32 offset, u16 x, u16 y, u16 color, bool bits16) {
        if (bits16) {
            if (!m_width1024)
                offset += ((x & 0xf) << 1) + ((y & 0xf) << 5) + ((x & 0x01f0) << 5) + ((y & 0x1ff0) << 10);
            else
                offset += ((x & 0xf) << 1) + ((y & 0xf) << 5) + ((x & 0x03f0) << 5) + ((y & 0x0ff0) << 11);
            offset &= 0x7fffff;
            m_vram[offset / 2] = color;
        } else {
            if (!m_width1024)
                offset += ((x & 0x1f) << 0) + ((y & 0xf) << 5) + ((x & 0x01e0) << 4) + ((y & 0x3ff0) << 9);
            else
                offset += ((x & 0x1f) << 0) + ((y & 0xf) << 5) + ((x & 0x03e0) << 4) + ((y & 0x1ff0) << 10);
            offset &= 0x7fffff;
            u8 shift = (offset & 1) * 8;
            m_vram[offset / 2] = (m_vram[offset / 2] & (0xff00 >> shift)) | (color << shift);
        }
    }
    u32 screen_update(screen_device &screen, bitmap_rgb32 &bitmap, const rectangle &cliprect);
};

const device_creator<gsan_state> gsan_state::GSAN_STATE("gsan", "Konami GSAN1");

// ---- configuration: gsan() ---------------------------------------------------------------------
void gsan_state::device_add_mconfig(machine_config &config) {
    // SH7709 is earlier version of SH7709S (cv1k), not exact same, have minor differences
    SH7709(config, m_maincpu, 32_MHz_XTAL * 2, ENDIANNESS_BIG);
    m_maincpu->set_md(0, 0);
    m_maincpu->set_md(1, 0);
    m_maincpu->set_md(2, 0);
    m_maincpu->set_md(3, 0);
    m_maincpu->set_md(4, 0);
    m_maincpu->set_md(5, 1);
    m_maincpu->set_md(6, 0);
    m_maincpu->set_md(7, 1);
    m_maincpu->set_md(8, 0);
    m_maincpu->set_sh4_clock(32_MHz_XTAL * 2);
    m_maincpu->set_addrmap(AS_PROGRAM, address_map_constructor(&gsan_state::main_map, this));
    m_maincpu->set_addrmap(AS_IO, address_map_constructor(&gsan_state::main_port, this));

    // misc
    ATA_INTERFACE(config, m_ata).options(gsan_devices, "cfcard", nullptr, true);
    RTC4553(config, "rtc");

    // video hardware
    SCREEN(config, m_screen);
    m_screen->set_screen_update(*this, &gsan_state::screen_update);
    m_screen->set_raw(XTAL(36'000'000) / 3, 500, 0, 400, 400, 0, 300);
    m_screen->screen_vblank().set(*this, &gsan_state::vblank);

    // sound hardware
    SPEAKER(config, "mono").front_center();

    YMZ280B(config, m_ymz, 16.9344_MHz_XTAL);
    m_ymz->set_addrmap(0, address_map_constructor(&gsan_state::ymz280b_map, this));
    m_ymz->add_route(ALL_OUTPUTS, "mono", 1.0);
}

void gsan_state::main_map(address_map &map) {
    // main_map_common
    map(0x00000000, 0x0000ffff).rom().region("maincpu", 0);
    map(0x0c000000, 0x0c3fffff).ram().share("main_ram");
    map(0x10000000, 0x100007ff).rw(&gsan_state::gpu_r, &gsan_state::gpu_w);
    // misc I/O
    map(0x14000800, 0x14000807).rw(&gsan_state::cf_regs_r, &gsan_state::cf_regs_w);
    map(0x14000c00, 0x14000c03).rw(&gsan_state::cf_data_r, &gsan_state::cf_data_w);
    map(0x14001000, 0x14001001).r(&gsan_state::dipsw_r);   // write: pixel clock divider control, 1: /2, 2: /3, 4: /5
    map(0x14001019, 0x14001019).w(&gsan_state::rtc_w);
    map(0x14001039, 0x14001039).r(&gsan_state::rtc_r);
    map(0x18000000, 0x18000001).rw("ymz", &ymz280b_device::read, &ymz280b_device::write);
    map(0x1f000000, 0x1f000fff).ram();   // cache RAM-mode (SH3 internal)
    // main_map
    map(0x08000000, 0x087fffff).rw(&gsan_state::vram_r, &gsan_state::vram_w);
    map(0x18800000, 0x18ffffff).rw(&gsan_state::ymzram_r, &gsan_state::ymzram_w);
}

// MAME's main_port: PORT_F and PORT_L are portr() of the input ports; here handlers that read them
void gsan_state::main_port(address_map &map) {
    map(SH3_PORT_C, SH3_PORT_C + 7).rw(&gsan_state::portc_r, &gsan_state::portc_w);
    map(SH3_PORT_E, SH3_PORT_E + 7).rw(&gsan_state::porte_r, &gsan_state::porte_w);
    map(SH3_PORT_F, SH3_PORT_F + 7).r(&gsan_state::portf_r);
    map(SH3_PORT_L, SH3_PORT_L + 7).r(&gsan_state::portl_r);
}

void gsan_state::ymz280b_map(address_map &map) {
    map.global_mask(0x7fffff);
    map(0x000000, 0x7fffff).ram().share("ymz_ram");
}

void gsan_state::device_start() {
    m_dsw = cfg.dsw;
    update_lamps();
    m_lamp_changes = 0;
}

void gsan_state::device_reset_after_children() {
    std::fill(m_gpuregs.begin(), m_gpuregs.end(), 0);
    m_gpuregs[0x000 / 2] = 0xc000;
    m_gpuregs[0x002 / 2] = 0x0044;
    m_gpuregs[0x00a / 2] = 0x0088;
    m_gpuregs[0x072 / 2] = 0xc000;

    m_dbmode = 0;
    m_fg16bit = m_bg16bit = m_rend16bit = m_width1024 = m_rsae = m_vbkem = false;
    m_xo = m_yo = m_uxmin = m_uxmax = m_uymin = m_uymax = m_sxmax = m_symax = 0;
}

// ---- handlers --------------------------------------------------------------------------------
// CF interface, looks like standard memory-mapped ATA layout
u16 gsan_state::cf_regs_r(offs_t offset, u16 mem_mask) {
    offset *= 2;
    u16 data = 0;
    if (ACCESSING_BITS_0_7) data |= m_ata->cs0_r(offset) & 0xff;
    if (ACCESSING_BITS_8_15) data |= (m_ata->cs0_r(offset + 1) << 8);
    return data;
}

void gsan_state::cf_regs_w(offs_t offset, u16 data, u16 mem_mask) {
    offset *= 2;
    if (ACCESSING_BITS_0_7) m_ata->cs0_w(offset, data & 0xff);
    if (ACCESSING_BITS_8_15) m_ata->cs0_w(offset + 1, data >> 8);
}

// MAME's RTCW port: its IPT_OUTPUT fields in the order MAME keeps them (by mask: clock, data, chip
// select, direction), each written when its bit changes from the last value written
void gsan_state::rtc_w(u8 data) {
    for (int b = 0; b < 4; b++) {
        const int v = (data >> b) & 1;
        if (v == m_rtcw_old[b]) continue;
        m_rtcw_old[b] = v;
        switch (b) {
        case 0: m_rtc->set_clock_line(v); break;
        case 1: m_rtc->write_bit(v); break;
        case 2: m_rtc->set_cs_line(v); break;
        case 3: m_rtc->set_dir_line(v); break;
        }
    }
}

// SH-3 GPIO output ports
//  port C: ---- x--- /Coin counter, --x- ---- Start button lamp, -x-- ---- Right button lamp,
//          x--- ---- Left button lamp
//  port E: ---- -x-- Lamp R3, ---- x--- Lamp R2, ---x ---- Lamp R1, --x- ---- Lamp L3,
//          -x-- ---- Lamp L2, x--- ---- Lamp L1
void gsan_state::portc_w(u64 data) {
    m_portc_data = (u8)data;
    // MAME: machine().bookkeeping().coin_counter_w(0, BIT(~data, 3)): a count on each rising edge
    const int on = BIT(~data, 3);
    if (on && !m_coin_last) m_coins++;
    m_coin_last = on;
    update_lamps();
}

void gsan_state::update_lamps() {
    const std::vector<cab::Lamp> &defs = cab::lamps(cfg.family);
    if (m_lamps.size() != defs.size()) m_lamps.assign(defs.size(), 0);
    for (size_t k = 0; k < defs.size(); k++) {
        const u8 reg = defs[k].reg == 0 ? m_portc_data : m_porte_data;
        const u8 lit = (u8)(((reg >> defs[k].bit) & 1) ^ (defs[k].active_low ? 1 : 0));
        if (m_lamps[k] != lit) m_lamps[k] = lit, m_lamp_changes++;
    }
}

// Q2SD GPU
void gsan_state::gpu_w(offs_t offset, u16 data, u16 mem_mask) {
    u16 prevval = m_gpuregs[offset];
    COMBINE_DATA(&m_gpuregs[offset]);
    data = m_gpuregs[offset];

    switch (offset) {
    case 0x000:   // System control
        if (BIT(data, 15)) {   // reset
            m_gpuregs[0x000 / 2] &= ~(1 << 10);
            m_gpuregs[0x002 / 2] &= ~0x1680;
        }
        if (BIT(data, 14)) {   // display reset
            m_gpuregs[0x002 / 2] &= ~(1 << 15);   // TVR
            m_gpuregs[0x002 / 2] &= ~(1 << 14);   // FRM
            m_gpuregs[0x002 / 2] &= ~(1 << 11);   // VBK
        }
        if (BIT(data, 10)) {   // render break
            if (m_vbkem) {
                m_gpuregs[0x002 / 2] |= 1 << 7;
                m_vbkem = false;
            }
        }
        if (BIT(data, 8)) {   // start render
            m_gpuregs[0x000 / 2] &= ~(1 << 8);
            do_render(false);
        }
        m_dbmode = (data >> 6) & 3;
        break;
    case 0x004 / 2:   // Status register clear
        m_gpuregs[0x002 / 2] &= ~(data & 0xff80);
        break;
    case 0x006 / 2:   // Interrupt enable
        if (data) logerror("Q2SD interrupts not implemented! enabled %04\n", data);
        break;
    case 0x00c / 2:   // Rendering mode
        m_fg16bit = BIT(data, 0);
        m_bg16bit = BIT(data, 1) ^ BIT(data, 0);
        m_rend16bit = BIT(data, 2) ^ BIT(data, 0);
        m_width1024 = BIT(data, 6);
        m_rsae = BIT(data, 15);
        break;
    // R/O registers
    case 0x002 / 2:   // Status
    case 0x03e / 2: case 0x040 / 2:
    case 0x080 / 2: case 0x082 / 2:
    case 0x084 / 2: case 0x086 / 2:
    case 0x088 / 2: case 0x08a / 2: case 0x08c / 2: case 0x08e / 2:
    case 0x090 / 2: case 0x092 / 2:
        m_gpuregs[offset] = prevval;
        break;
    }
}

void gsan_state::vblank(int state) {
    if (state) {
        switch (m_dbmode) {
        case 0:   // Auto display
            m_gpuregs[0x002 / 2] ^= 1 << 8;   // DBF (display buffer)
            m_vbkem = false;                   // kind of abort drawing
            break;
        case 1:   // Auto render mode
            if (m_vbkem) {
                m_vbkem = false;
                do_render(true);
            } else
                m_gpuregs[0x002 / 2] ^= 1 << 8;   // DBF (display buffer)
            break;
        case 2:   // Manual mode
        case 3:
            if (BIT(m_gpuregs[0x000 / 2], 9)) {   // DC (manual display area change)
                m_gpuregs[0x000 / 2] &= ~(1 << 9);
                m_gpuregs[0x002 / 2] ^= 1 << 8;   // DBF (display buffer)
            }
            if (m_vbkem) {
                m_vbkem = false;
                do_render(true);
            }
            break;
        }
        m_gpuregs[0x002 / 2] |= 1 << 11;   // VBK (vblank)
    }
}

// The clip window of a command: the user clip (bit 7) within the system clip, else the system clip
#define Q2SD_CLIP                                                   \
    s16 sclipx, sclipy, eclipx, eclipy;                             \
    if (BIT(cmd, 7)) {                                              \
        sclipx = m_uxmin;                                           \
        sclipy = m_uymin;                                           \
        eclipx = std::min(m_uxmax, m_sxmax);                        \
        eclipy = std::min(m_uymax, m_symax);                        \
    } else {                                                        \
        sclipx = 0; sclipy = 0;                                     \
        eclipx = m_sxmax; eclipy = m_symax;                         \
    }

void gsan_state::draw_quad_tex(u16 cmd, u16 *data) {
    if (cmd & 0x57f) logerror("Q2SD unhandled draw tex mode %04X\n", cmd);
    u32 ssx = data[0] & 0x3ff;
    u32 ssy = data[1] & 0x3ff;
    s16 sdx = data[4];
    s16 sdy = data[5];
    s16 edx = data[8];
    s16 edy = data[9];

    sdx += m_xo;
    edx += m_xo;
    sdy += m_yo;
    edy += m_yo;

    Q2SD_CLIP
    u32 fg_offs = get_rend_offset();

    s16 ddx = (edx >= sdx) ? 1 : -1;
    s16 ddy = (edy >= sdy) ? 1 : -1;
    edx += ddx;
    edy += ddy;

    u32 src_offs = ((m_gpuregs[0x01c / 2] & 0x7f) << 16) | (m_gpuregs[0x01c / 2] & 0xe000);

    bool opaque = !BIT(cmd, 9);

    for (int y = sdy, sy = 0; y != edy; y += ddy, sy++)
        for (int x = sdx, sx = 0; x != edx; x += ddx, sx++)
            if (x >= sclipx && x <= eclipx && y >= sclipy && y <= eclipy) {
                u16 pix = get_pixel(src_offs, ssx + sx, ssy + sy, m_rend16bit);
                if (pix || opaque) put_pixel(fg_offs, x, y, pix, m_rend16bit);
            }
}

void gsan_state::draw_quad_bin(u16 cmd, u16 *data) {
    if (cmd & 0x57f) logerror("Q2SD unhandled draw bin mode %04X\n", cmd);

    u32 src_offs = ((data[0] & 0x03ff) << 13) | (data[1] & 0x1fff);
    u32 tdx = data[2];
    s16 sdx = data[4];
    s16 sdy = data[5];
    s16 edx = data[8];
    s16 edy = data[9];
    u16 color0 = data[0xc];
    u16 color1 = data[0xd];

    sdx += m_xo;
    edx += m_xo;
    sdy += m_yo;
    edy += m_yo;

    Q2SD_CLIP
    u32 fg_offs = get_rend_offset();

    s16 ddx = (edx >= sdx) ? 1 : -1;
    s16 ddy = (edy >= sdy) ? 1 : -1;
    edx += ddx;
    edy += ddy;

    bool opaque = !BIT(cmd, 9);
    if (!m_rend16bit) {
        color0 &= 0xff;
        color1 &= 0xff;
    }

    for (int y = sdy, sy = 0; y != edy; y += ddy, sy++)
        for (int x = sdx, sx = 0; x != edx; x += ddx, sx++)
            if (x >= sclipx && x <= eclipx && y >= sclipy && y <= eclipy) {
                u32 pixidx = sx + sy * tdx + src_offs * 8;
                // (MAME indexes its share unchecked; the index can't leave the 8 MiB: the top 2
                // bits of src_offs * 8 fall off a u32 only past 512 MiB)
                bool pix = (m_vram[(pixidx / 16) & (0x800000 / 2 - 1)] >> (pixidx % 16)) & 1;
                if (opaque || pix) put_pixel(fg_offs, x, y, pix ? color1 : color0, m_rend16bit);
            }
}

void gsan_state::fill_quad(u16 cmd, u16 *data) {
    if (cmd & 0x77f) logerror("Q2SD unhandled draw mode %04X\n", cmd);
    s16 sdx = data[0];
    s16 sdy = data[1];
    s16 edx = data[4];
    s16 edy = data[5];
    u16 color = data[8];

    sdx += m_xo;
    edx += m_xo;
    sdy += m_yo;
    edy += m_yo;

    Q2SD_CLIP
    u32 fg_offs = get_rend_offset();
    if (!m_rend16bit) color &= 0xff;

    s16 ddx = (edx >= sdx) ? 1 : -1;
    s16 ddy = (edy >= sdy) ? 1 : -1;
    edx += ddx;
    edy += ddy;

    for (int y = sdy; y != edy; y += ddy)
        for (int x = sdx; x != edx; x += ddx)
            if (x >= sclipx && x <= eclipx && y >= sclipy && y <= eclipy) put_pixel(fg_offs, x, y, color, m_rend16bit);
}

void gsan_state::draw_line(u16 cmd, u16 *data) {
    if (cmd & 0x77f) logerror("Q2SD unhandled line mode %04X\n", cmd);

    Q2SD_CLIP
    u32 fg_offs = get_rend_offset();

    u16 color = *data++;
    if (!m_rend16bit) color &= 0xff;

    u16 count = *data++;
    while (count > 1) {
        s16 x0 = *data++ + m_xo;
        s16 y0 = *data++ + m_yo;
        s16 x1 = data[0] + m_xo;
        s16 y1 = data[1] + m_yo;
        --count;

        int dx = abs(x1 - x0);
        int dy = -abs(y1 - y0);
        int sx = x0 < x1 ? 1 : -1;
        int sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;

        while (true) {
            if (x0 >= sclipx && x0 <= eclipx && y0 >= sclipy && y0 <= eclipy) put_pixel(fg_offs, x0, y0, color, m_rend16bit);

            if (x0 == x1 && y0 == y1) break;

            int e2 = 2 * err;
            if (e2 >= dy) {
                err += dy;
                x0 += sx;
            }
            if (e2 <= dx) {
                err += dx;
                y0 += sy;
            }
        }
    }
}

void gsan_state::do_render(bool vbkem) {
    u32 listoffs = (vbkem ? ((m_gpuregs[0x03e / 2] << 16) | m_gpuregs[0x040 / 2]) : ((m_gpuregs[0x018 / 2] << 16) | m_gpuregs[0x01a / 2])) / 2;
    bool end_of_list = false;
    // (a list running off the end of video RAM reads past it in MAME; here into m_vram's spare
    // words, zeros: a fault of the game's either way)
    do {
        u16 cmd = m_vram[listoffs++];
        switch (cmd >> 11) {
        case 0x00:   // POLYGON4A
            draw_quad_tex(cmd, &m_vram[listoffs]);
            listoffs += 12;
            break;
        case 0x01:   // POLYGON4B
            draw_quad_bin(cmd, &m_vram[listoffs]);
            listoffs += 14;
            break;
        case 0x02:   // POLYGON4C
            fill_quad(cmd, &m_vram[listoffs]);
            listoffs += 9;
            break;
        case 0x0c:   // LINE
            draw_line(cmd, &m_vram[listoffs]);
            listoffs += m_vram[listoffs + 1] * 2 + 2;
            break;
        case 0x12:   // LCOFS
            m_xo = m_gpuregs[0x84 / 2] = m_vram[listoffs++];
            m_yo = m_gpuregs[0x86 / 2] = m_vram[listoffs++];
            break;
        case 0x15:   // UCLIP
            m_uxmin = m_gpuregs[0x88 / 2] = m_vram[listoffs++];
            m_uymin = m_gpuregs[0x8a / 2] = m_vram[listoffs++];
            m_uxmax = m_gpuregs[0x8c / 2] = m_vram[listoffs++];
            m_uymax = m_gpuregs[0x8e / 2] = m_vram[listoffs++];
            break;
        case 0x16:   // WPR
            gpu_w(m_vram[listoffs] & 0x3ff, m_vram[listoffs + 1]);
            listoffs += 2;
            break;
        case 0x17:   // SCLIP
            m_sxmax = m_gpuregs[0x90 / 2] = m_vram[listoffs++];
            m_symax = m_gpuregs[0x92 / 2] = m_vram[listoffs++];
            break;
        case 0x1a:   // VBKEM
            listoffs += 2;
            // remember current address and wait until vblank
            m_gpuregs[0x03e / 2] = (listoffs * 2) >> 16;
            m_gpuregs[0x040 / 2] = (listoffs * 2) & 0xffff;
            m_vbkem = true;
            end_of_list = true;
            break;
        case 0x1e:   // NOP3
            listoffs += 2;
            break;
        case 0x1f:   // TRAP
            m_gpuregs[0x000 / 2] &= ~(1 << 10);
            m_gpuregs[0x002 / 2] |= 1 << 10;
            end_of_list = true;
            break;
        default:
            logerror("Q2SD not implemented command %04X addr %08X\n", cmd, (listoffs - 1) * 2);
            end_of_list = true;
            break;
        }
    } while (!end_of_list);
}

// MAME's pal565(col, 11, 5, 0)
inline u32 pal565(u16 c) {
    const u8 r = (c >> 11) & 0x1f, gg = (c >> 5) & 0x3f, b = c & 0x1f;
    return 0xff000000u | (u32)((r << 3) | (r >> 2)) << 16 | (u32)((gg << 2) | (gg >> 4)) << 8 | ((b << 3) | (b >> 2));
}

u32 gsan_state::screen_update(screen_device &screen, bitmap_rgb32 &bitmap, const rectangle &cliprect) {
    if (BIT(m_gpuregs[0x000 / 2], 13)) {
        u32 fg_offs = (m_gpuregs[0x014 / 2 + BIT(m_gpuregs[0x002 / 2], 8)] & 0x7f) << 16;
        bool fg_en = !BIT(m_gpuregs[0x056 / 2], 3);
        bool bg_en = BIT(m_gpuregs[0x00a / 2], 10);

        int bgsx = m_gpuregs[0x04c / 2];
        int bgsy = m_gpuregs[0x04e / 2];

        // (as MAME's, with the palette's 256 colours and the RGB565 conversion looked up)
        static const std::vector<u32> rgb = [] {
            std::vector<u32> t(65536);
            for (u32 c = 0; c < 65536; c++) t[c] = pal565((u16)c);
            return t;
        }();
        u16 pal[256];
        for (int c = 0; c < 256; c++) pal[c] = get_color((u8)c);
        for (int y = cliprect.min_y; y <= cliprect.max_y; y++) {
            u32 *row = &bitmap.pix(y, 0);
            for (int x = cliprect.min_x; x <= cliprect.max_x; x++) {
                u16 col = 0;
                if (fg_en) {
                    col = get_pixel(fg_offs, x, y, m_fg16bit);
                    if (!m_fg16bit) col = pal[col & 0xff];
                }
                if (bg_en && col == 0) {
                    col = get_pixel(0, x + bgsx, y + bgsy, m_bg16bit);
                    if (!m_bg16bit) col = pal[col & 0xff];
                }
                row[x] = rgb[col];
            }
        }
    } else
        bitmap.fill(rgb_t::black(), cliprect);
    return 0;
}

// ---- the oracle-format trace (oracle/trace.py): the groups of oracle/lua/hiraku.lua ----------------
struct Tracer {
    FILE *f = nullptr;
    bool have = false;
    u8 kind = 0, group = 0;
    u32 addr = 0, mask = 0, data = 0, hash = 0, frame = 0, pc = 0;
    u16 n = 0;
    bool varied = false;
    double time = 0;
    static u32 fnv(u32 h, u32 v) {
        for (int sh = 0; sh <= 24; sh += 8) h = (h ^ ((v >> sh) & 0xff)) * 0x01000193u;
        return h;
    }
    void emit() {
        if (!have || !f) return;
        u8 rec[32];
        auto put32 = [&](int o, u32 v) { memcpy(rec + o, &v, 4); };
        put32(0, frame);
        memcpy(rec + 4, &time, 8);
        put32(12, pc);
        put32(16, addr);
        put32(20, varied ? hash : data);
        put32(24, mask);
        rec[28] = kind | (varied ? 2 : 0);
        rec[29] = group;
        memcpy(rec + 30, &n, 2);
        fwrite(rec, 1, 32, f);
        have = false;
    }
    void record(u8 k, u8 g, u32 a, u32 d, u32 m, u32 cur_pc, u32 cur_frame, double t) {
        if (have && n < 0xffff && k == kind && a == addr && m == mask && g == group) {
            n++;
            hash = fnv(hash, d);
            if (d != data) varied = true;
            return;
        }
        emit();
        have = true;
        kind = k; group = g; addr = a; mask = m; data = d; n = 1;
        hash = fnv(0x811c9dc5u, d);
        varied = false;
        frame = cur_frame;
        time = t;
        pc = cur_pc;
    }
} g_trace;

u8 trace_group(u32 a) {
    if (a >= 0x10000000 && a <= 0x100007ff) return 41;   // gpu: the Q2SD's registers
    if (a >= 0x14000800 && a <= 0x14000c07) return 42;   // cf
    if (a >= 0x14001000 && a <= 0x1400103f) return 43;   // io: DIP switches, RTC
    if (a >= 0x18000000 && a <= 0x18000007) return 44;   // ymz
    return 0;
}

// ---- the machine --------------------------------------------------------------------------
struct Board {
    std::unique_ptr<running_machine> machine;
    gsan_state *state = nullptr;
    Config cfg;
    FrameHook frame_hook;
    PresentHook present_hook;
    std::vector<u32> present_rgb;
    AudioSink audio_sink;
    u64 frames = 0;
    bool frame_picture = true;
    float sound_peak = 0;
    u64 sound_over = 0, sound_samples = 0;
    std::vector<u32> frame_rgb;
    u8 *ram = nullptr;                   // main RAM: 64-bit bus words, host order (guest byte a at a ^ 7)
    mutable std::vector<u8> mem_be;      // mem()'s copy in the guest's byte order
} g;

}  // namespace

void picture(screen_device &screen, const bitmap_rgb32 &bm, std::vector<u32> &out, int &w, int &h) {
    const rectangle &vis = screen.visible_area();
    w = vis.width(), h = vis.height();
    out.resize((size_t)w * h);
    u32 *__restrict dst = out.data();
    for (int y = 0; y < h; y++) {
        const u32 *__restrict src = &bm.pix(vis.top() + y, vis.left());
        for (int x = 0; x < w; x++) dst[x] = src[x] | 0xff000000u;
        dst += w;
    }
}

bool init(const Config &cfg) {
    g.cfg = cfg;
    g.machine = std::make_unique<running_machine>();
    running_machine &m = *g.machine;
    m.m_exact = true;
    m.m_base_time = cfg.rtc_time;
    if (!cfg.nvram_dir.empty()) { sys::make_dir(cfg.nvram_dir); m.m_nvram_dir = cfg.nvram_dir; }

    std::vector<u8> prog = load_file(cfg.rom_dir + "/" + cfg.program), rtc = load_file(cfg.rom_dir + "/" + cfg.rtc);
    if (prog.empty() || prog.size() > 0x10000 || rtc.size() != 15) {
        fprintf(stderr, "Konami GS needs %s (up to 64 KiB) and %s (15 bytes) in %s\n", cfg.program.c_str(), cfg.rtc.c_str(),
                cfg.rom_dir.c_str());
        return false;
    }
    if (cfg.cf.empty() || !cfg.cf_cylinders) {
        fprintf(stderr, "Konami GS needs the CompactFlash card's CHD and its geometry\n");
        return false;
    }
    // the SH-3's ROM (ROM_LOAD into a big-endian 64-bit CPU's region: MAME keeps such regions in
    // the bus's order, as the shim's space holds its 64-bit words on this host: each 8 bytes reversed)
    prog.resize(0x10000, 0);   // (ddrkids' is the region's whole 64 KiB)
    for (size_t i = 0; i < prog.size(); i += 8) std::reverse(prog.begin() + i, prog.begin() + i + 8);
    m.add_region(":maincpu", std::move(prog));
    m.add_region(":rtc", std::move(rtc));   // the RTC's default memory (nvram_default)
    harddisk_image_device::hk_set_disk(":ata:0:cfcard:image", cfg.cf, cfg.cf_cylinders, cfg.cf_heads, cfg.cf_sectors);

    gsan_state &st = gsan_state::GSAN_STATE(m.config(), "");
    g.state = &st;
    st.cfg = cfg;
    st.m_screen->m_hk_frame = [](screen_device &screen) {
        g.frames++;
        if (!g.frame_hook) return;
        int w, h;
        if (!g.frame_picture) {
            g.frame_hook(g.frames, nullptr, screen.visible_area().width(), screen.visible_area().height());
            return;
        }
        picture(screen, screen.m_bitmap, g.frame_rgb, w, h);
        g.frame_hook(g.frames, g.frame_rgb.data(), w, h);
    };
    m.m_after_nvram_load = [&m] {
        // MAME's set_rtc_datetime: battery-backed RTCs get the power-on time
        for (device_rtc_interface *rtc : device_interface_enumerator<device_rtc_interface>(*m.m_devices.front()))
            if (rtc->has_battery()) rtc->set_current_time(system_time(m.m_base_time));
    };
    m.start();
    // MAME's masks for handlers narrower than the bus (shim/emu.h): video RAM is written a byte at a time
    st.m_maincpu->space(AS_PROGRAM).m_unit_access_mask = true;
    m.reset();
    g.ram = st.m_maincpu->space(AS_PROGRAM).mem_ptr(0x0c000000, false);

    // HK_GS_WATCH=ADDR (a test switch): each write that reaches the byte at ADDR (a physical address)
    // other than a whole bus word into RAM, with the frame and the instruction's address, on stderr
    if (const char *e = getenv("HK_GS_WATCH")) {
        static u32 watch = (u32)strtoul(e, nullptr, 0) & 0x1fffffff;
        address_space &ms = st.m_maincpu->space(AS_PROGRAM);
        cpu_device *main = st.m_maincpu.target();
        ms.m_write_tap = [main](offs_t a, u64 d, u64 mask) {
            if ((a & 0x1ffffff8) != (watch & ~7u)) return;
            const int sh = (7 - (watch & 7)) * 8;   // the byte's lane on the big-endian bus
            if ((mask >> sh) & 0xff)
                fprintf(stderr, "watch f%llu pc %08x: %02x (word %016llx mask %016llx)\n", (unsigned long long)g.frames,
                        (unsigned)main->pc(), (unsigned)((d >> sh) & 0xff), (unsigned long long)d, (unsigned long long)mask);
        };
    }
    // HK_GS_ITRACE=FROM:TO[:FILE] (a test switch): every instruction's address from frame FROM to TO
    // (as a script's frames count) into FILE (default itrace.txt), one a line, as MAME's debugger
    // trace without loop folding, to find where a run leaves MAME's
    if (const char *e = getenv("HK_GS_ITRACE")) {
        static u64 from = 0, to = 0;
        static FILE *tf = nullptr;
        char path[512] = "itrace.txt";
        sscanf(e, "%llu:%llu:%511s", (unsigned long long *)&from, (unsigned long long *)&to, path);
        tf = fopen(path, "w");
        if (tf)
            st.m_maincpu->m_hk_trace = [](offs_t pc) {
                if (g.frames >= from && g.frames < to) fprintf(tf, "%08X\n", (unsigned)pc);
                else if (g.frames >= to && tf) fflush(tf);
            };
    }

    if (!cfg.trace_dir.empty()) {
        g_trace.f = fopen((cfg.trace_dir + "/mmio.bin").c_str(), "wb");
        if (!g_trace.f) { fprintf(stderr, "cannot write %s/mmio.bin\n", cfg.trace_dir.c_str()); return false; }
        address_space &ms = st.m_maincpu->space(AS_PROGRAM);
        cpu_device *main = st.m_maincpu.target();
        auto tap = [&m, main](u8 kind) {
            return [&m, main, kind](offs_t a, u64 d, u64 mask) {
                const u32 pa = a & 0x1fffffff;
                if (u8 gr = trace_group(pa)) g_trace.record(kind, gr, pa, (u32)d, (u32)mask, main->pc(), (u32)g.frames, m.time().as_double());
            };
        };
        ms.m_read_tap = tap(0);
        ms.m_write_tap = tap(1);
    }
    // Waiting loops taken whole (hiraku-edits.py, sh4.h m_hk_idle_on): the game waits for the video
    // chip's status in its registers, which only return what was stored (gpu_r) and so are quiet.
    // Not with a trace (it would miss the turns taken); HK_GS_IDLE=0 (a test switch) runs every turn
    {
        address_space &ms = st.m_maincpu->space(AS_PROGRAM);
        ms.m_hk_quiet_lo = 0x10000000, ms.m_hk_quiet_hi = 0x10000800;
        const char *e = getenv("HK_GS_IDLE");
        st.m_maincpu->m_hk_idle_on = !(e && *e == '0') && !getenv("HK_GS_ITRACE") && cfg.trace_dir.empty();
    }
    return true;
}

void set_frame_hook(FrameHook h) { g.frame_hook = std::move(h); }
void set_present_hook(PresentHook h) {
    g.present_hook = std::move(h);
    g.state->m_screen->m_hk_vblank_end = [](screen_device &screen, bitmap_rgb32 &bm) {
        int w, h;
        picture(screen, bm, g.present_rgb, w, h);
        g.present_hook(g.present_rgb.data(), w, h);
    };
}
void frame_picture_unused() { g.frame_picture = false; }
void set_audio_sink(AudioSink s) { g.audio_sink = std::move(s); }

[[noreturn]] void run() {
    running_machine &m = *g.machine;
    sound_stream *ymz = nullptr;
    for (sound_stream *s : m.m_streams)
        if (s->m_device == g.state->m_ymz.target()) ymz = s;
    for (;;) {
        m.timeslice();
        if (!g.audio_sink || !ymz) {
            for (sound_stream *s : m.m_streams) for (auto &o : s->m_out) o.clear();
            continue;
        }
        // MAME's speaker: one channel ("mono"), the YMZ280B's two outputs routed to it at 1.0, so
        // their sum; both of the host's channels get it. The chip's stream runs at twice its
        // 44.1 kHz (clock / 384 x 2, as MAME's): each two samples averaged to one, an odd one kept
        auto &l = ymz->m_out[0], &r = ymz->m_out[1];
        const size_t n = std::min(l.size(), r.size()) & ~size_t(1);
        if (!n) continue;
        std::vector<float> lr(n);
        for (size_t i = 0; i < n; i += 2) {
            const float v = 0.5f * (l[i] + r[i] + l[i + 1] + r[i + 1]);
            lr[i] = lr[i + 1] = v;
            const float a = std::fabs(v);
            if (a > g.sound_peak) g.sound_peak = a;
            if (a > 1.0f) g.sound_over++;
        }
        l.erase(l.begin(), l.begin() + n);
        r.erase(r.begin(), r.begin() + n);
        g.sound_samples += n / 2;
        g.audio_sink(lr.data(), (int)(n / 2));
    }
}

void save_nvram() {
    if (g_trace.f) { g_trace.emit(); fclose(g_trace.f); g_trace.f = nullptr; }
    if (g.machine) g.machine->nvram_save();
}

void save_nvram_now() {
    if (g.machine) g.machine->nvram_save_now();
}

double seconds() { return g.machine ? g.machine->m_basetime.as_double() : 0.0; }
uint64_t frame_count() { return g.frames; }
const std::string &family() { return g.cfg.family; }

bool set_input(const std::string &name, int value) {
    gsan_state &st = *g.state;
    // by MAME's names (INPUT_PORTS ddrkids), with short ones for the cabinet; active low
    static const std::map<std::string, std::pair<int, u8>> bits = {
        {"Service Mode", {0, 0x04}}, {"Test", {0, 0x04}},
        {"Service", {0, 0x08}}, {"Service 1", {0, 0x08}},
        {"Coin 1", {0, 0x10}}, {"Coin", {0, 0x10}},
        {"1 Player Start", {0, 0x20}}, {"Start", {0, 0x20}}, {"P1 Start", {0, 0x20}},
        {"Select R", {0, 0x40}}, {"Select L", {0, 0x80}}, {"P1 Select R", {0, 0x40}}, {"P1 Select L", {0, 0x80}},
        {"S2", {1, 0x01}}, {"S1", {1, 0x02}},
        {"P1 Down", {1, 0x10}}, {"P1 Right", {1, 0x20}}, {"P1 Up", {1, 0x40}}, {"P1 Left", {1, 0x80}},
        {"Down", {1, 0x10}}, {"Right", {1, 0x20}}, {"Up", {1, 0x40}}, {"Left", {1, 0x80}},
    };
    if (auto it = bits.find(name); it != bits.end()) {
        u8 &port = it->second.first == 0 ? st.m_port_f : st.m_port_l;
        if (value) port &= (u8)~it->second.second; else port |= it->second.second;
        return true;
    }
    if (name == "DSW") { st.m_dsw = (u16)value; return true; }
    return false;
}

const std::vector<uint8_t> &lamp_state() { return g.state->m_lamps; }
uint64_t lamp_changes() { return g.state->m_lamp_changes; }
uint64_t coins() { return g.state->m_coins; }

std::string sound_report() {
    if (!g.sound_samples) return {};
    char b[160];
    snprintf(b, sizeof b, "sound: mix peak %.2f of full scale, %.3f %% of samples over it", g.sound_peak,
             100.0 * (double)g.sound_over / (double)g.sound_samples);
    return b;
}

std::string disk_report() {
    auto *img = g.state ? g.state->subdevice<harddisk_image_device>("ata:0:cfcard:image") : nullptr;
    if (!img) return {};
    char b[160];
    snprintf(b, sizeof b, "card: %zu sectors written this run", img->hk_written());
    return b;
}

const uint8_t *mem(uint32_t addr, uint32_t len) {
    // main RAM (0x0c000000-0x0c3fffff, through the SH-3's 29-bit areas), big-endian as the guest
    // sees it: the shim keeps each 64-bit bus word in host order, so a copy with each 8 bytes
    // reversed (a script's poke into it doesn't reach the machine)
    const u32 phys = addr & 0x1fffffff;
    // video RAM (0x08000000-0x087fffff), the Q2SD's 16-bit words, high byte first as the bus reads it
    if (g.state && phys >= 0x08000000 && (uint64_t)phys + len <= 0x08800000) {
        const u32 off = phys - 0x08000000;
        const u32 lo = off & ~1u, hi = (off + len + 1) & ~1u;
        g.mem_be.resize(hi - lo);
        for (u32 a = lo; a < hi; a += 2) {
            const u16 w = g.state->m_vram[a / 2];
            g.mem_be[a - lo] = (u8)(w >> 8), g.mem_be[a - lo + 1] = (u8)w;
        }
        return g.mem_be.data() + (off - lo);
    }
    if (!g.ram || phys < 0x0c000000 || (uint64_t)phys + len > 0x0c400000) return nullptr;
    const u32 off = phys - 0x0c000000;
    const u32 lo = off & ~7u, hi = (off + len + 7) & ~7u;
    g.mem_be.resize(hi - lo);
    for (u32 a = lo; a < hi; a += 8) {
        u64 v;
        memcpy(&v, g.ram + a, 8);
        v = __builtin_bswap64(v);
        memcpy(g.mem_be.data() + (a - lo), &v, 8);
    }
    return g.mem_be.data() + (off - lo);
}

uint32_t pc() { return g.state ? static_cast<cpu_device &>(*g.state->m_maincpu).pc() : 0; }

}  // namespace hk::konamigs
