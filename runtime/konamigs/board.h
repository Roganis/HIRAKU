// SPDX-License-Identifier: GPL-3.0-or-later
// Konami's GSAN1 board (Dance Dance Revolution Kids): a Hitachi SH-3 (HD6417709) at 64 MHz, 4 MiB
// of RAM, a Q2SD 2D renderer (HD64413AF) with 8 MiB of video RAM, a YMZ280B with 8 MiB of sample
// RAM, an RTC-4553 with 15 bytes of backup memory, and a CompactFlash card on an ATA bus with the
// game's program and data.
//
// Every device is MAME's own code (third_party/mame, through the framework shim: the SH-3 is MAME's
// interpreter, its recompiler cut out) and the board is a port of MAME's konamigs.cpp driver
// (BSD-3-Clause, MetalliC), so that it runs cycle for cycle as MAME does.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace hk::konamigs {

struct Config {
    std::string game;                      // MAME set name
    std::string family;                    // ddrkids
    std::string rom_dir;                   // dumps/<game>/rom
    std::string program = "gqan4-a.u17";   // the SH-3's boot ROM (64 KiB)
    std::string rtc = "nvram.u9";          // the RTC-4553's backup memory as the set has it (15 bytes)
    std::string cf;                        // the CompactFlash card: its CHD, read in place
    uint32_t cf_cylinders = 0, cf_heads = 0, cf_sectors = 0;   // its geometry (the CHD's GDDD)
    uint16_t dsw = 0x0b03;                 // the DIP switches (MAME's defaults: see core.cpp)
    std::string nvram_dir;                 // the RTC's memory, the card's written sectors ("" = none)
    int64_t rtc_time = 0;                  // the RTC's time at power-on (seconds since 1970)
    std::string trace_dir;                 // --trace: an oracle-format MMIO trace there (mmio.bin)
};

bool init(const Config &cfg);              // false: a message was printed

using FrameHook = std::function<void(uint64_t frame, const uint32_t *rgb, int w, int h)>;
using AudioSink = std::function<void(const float *lr, int frames)>;   // 44.1 kHz stereo
void set_frame_hook(FrameHook h);
using PresentHook = std::function<void(const uint32_t *rgb, int w, int h)>;
void set_present_hook(PresentHook h);
void frame_picture_unused();
void set_audio_sink(AudioSink s);
[[noreturn]] void run();
void save_nvram();
void save_nvram_now();

double seconds();
uint64_t frame_count();
const std::string &family();
bool set_input(const std::string &name, int value);
const std::vector<uint8_t> &lamp_state();  // cab::lamps(family)'s, in its order: 1 = lit
uint64_t lamp_changes();
uint64_t coins();                          // the coin counter's pulses
std::string sound_report();
std::string disk_report();                 // the card's sectors written this run
const uint8_t *mem(uint32_t addr, uint32_t len);
uint32_t pc();

}  // namespace hk::konamigs
