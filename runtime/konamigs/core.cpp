// SPDX-License-Identifier: GPL-3.0-or-later
// The Konami GS core (runtime/shell/core.h): the board in runtime/konamigs/board.cpp. The machine
// comes from dumps/<game>/machine.txt: the boot ROM and the RTC's memory of MAME's set (rom/),
// and the CompactFlash card's CHD, read where it is. After MAME's konamigs.cpp (MetalliC).
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

#include "konamigs/board.h"
#include "shell/core.h"
#include "shell/kvfile.h"

namespace hk {
namespace {

class KonamiGsCore final : public Core {
public:
    bool option(const std::string &name, const std::function<std::string()> &value) override {
        if (name == "--rtc") { rtc_ = std::stoll(value()); return true; }
        if (name == "--dsw") { dsw_ = (int)std::stoul(value(), nullptr, 0); return true; }
        // --dip DSW1=0xNN: a bank of the board's switches as the game reads it, as DJ Main's (the
        // launcher's DIP switches, from games/<id>/dips.txt). MAME's one 16-bit DSW port is SW1 in
        // its low byte (DSW1) and SW2 in its high byte (DSW2): the launcher's banks are bytes
        if (name != "--dip") return false;
        const std::string v = value();
        const size_t eq = v.find('=');
        char *end = nullptr;
        const unsigned long byte = eq == std::string::npos ? 256 : strtoul(v.c_str() + eq + 1, &end, 0);
        const std::string bank = v.substr(0, eq);
        if (byte > 255 || (end && *end) || (bank != "DSW1" && bank != "DSW2"))
            fprintf(stderr, "--dip %s: not DSW1 or DSW2 = a byte (1 = on)\n", v.c_str());
        else
            dips_.push_back({bank == "DSW2" ? 8 : 0, (uint8_t)byte});
        return true;
    }
    std::string options_help() const override {
        return "  --rtc SECONDS     the RTC's time at power-on (default: now), seconds since 1970\n"
               "  --dsw VALUE       the 16 DIP switches (default: machine.txt's dsw, else MAME's 0x0b03)\n"
               "  --dip BANK=VALUE  a bank of them: DSW1 (SW1, the low byte) or DSW2 (SW2), 1 = on;\n"
               "                    games/<id>/dips.txt names the switches\n";
    }

    bool init(const Options &o) override {
        auto machine = read_kv(o.root + "/dumps/" + o.game + "/machine.txt");
        if (machine.empty() || machine["core"] != "konamigs") {
            fprintf(stderr, "no Konami GS dumps/%s/machine.txt (core=konamigs, the ROM files in rom/, cf=, cf_chs=)\n",
                    o.game.c_str());
            return false;
        }
        konamigs::Config cfg;
        cfg.game = o.game;
        cfg.family = machine["family"];
        cfg.rom_dir = o.root + "/dumps/" + o.game + "/rom";
        if (!machine["program"].empty()) cfg.program = machine["program"];
        if (!machine["rtc"].empty()) cfg.rtc = machine["rtc"];
        cfg.cf = o.data_path(machine["cf"]);
        unsigned c = 0, h = 0, s = 0;
        if (sscanf(machine["cf_chs"].c_str(), "%u,%u,%u", &c, &h, &s) != 3) {
            fprintf(stderr, "dumps/%s/machine.txt has no cf_chs (the card's geometry, from its CHD)\n", o.game.c_str());
            return false;
        }
        cfg.cf_cylinders = c;
        cfg.cf_heads = h;
        cfg.cf_sectors = s;
        // the DIP switches: MAME's defaults (Medium, 1 coin 1 credit, free play off, demo sounds on
        // and loud, 3 stages), unless machine.txt or --dsw says otherwise
        if (!machine["dsw"].empty()) cfg.dsw = (uint16_t)std::stoul(machine["dsw"], nullptr, 0);
        if (dsw_ >= 0) cfg.dsw = (uint16_t)dsw_;
        for (const auto &[shift, byte] : dips_) {
            cfg.dsw = (uint16_t)((cfg.dsw & ~(0xff << shift)) | (byte << shift));
            printf("DIP switches: %s = 0x%02x\n", shift ? "DSW2" : "DSW1", byte);
        }
        cfg.nvram_dir = o.nvram_dir;
        cfg.rtc_time = rtc_ >= 0 ? rtc_ : (int64_t)time(nullptr);
        if (o.trace) cfg.trace_dir = o.out;
        if (!konamigs::init(cfg)) return false;
        printf("hiraku %s: Konami GS, MAME's SH-3 (interpreted), YMZ280B and RTC-4553\n", o.game.c_str());
        return true;
    }

    const std::string &family() const override { return konamigs::family(); }
    int monitor_khz() const override { return 24; }   // 400x300 of 500x400 at 12 MHz: medium resolution
    void set_frame_hook(FrameHook h) override { konamigs::set_frame_hook(std::move(h)); }
    bool set_present_hook(PresentHook h) override { konamigs::set_present_hook(std::move(h)); return true; }
    void frame_picture_unused() override { konamigs::frame_picture_unused(); }
    void set_audio_sink(AudioSink s) override { konamigs::set_audio_sink(std::move(s)); }
    void set_on_fatal(std::function<void()> f) override { on_fatal_ = std::move(f); }
    [[noreturn]] void run() override { konamigs::run(); }
    void shutdown() override { konamigs::save_nvram(); }
    void save_now() override { konamigs::save_nvram_now(); }
    void report() override {
        printf("frames %llu, virtual time %.3f s, pc %08x, %llu lamp changes, %llu coins counted\n",
               (unsigned long long)konamigs::frame_count(), konamigs::seconds(), konamigs::pc(),
               (unsigned long long)konamigs::lamp_changes(), (unsigned long long)konamigs::coins());
        if (std::string s = konamigs::sound_report(); !s.empty()) printf("%s\n", s.c_str());
        if (std::string s = konamigs::disk_report(); !s.empty()) printf("%s\n", s.c_str());
    }
    void debug_line(uint64_t f) override { printf("f%llu pc %08x\n", (unsigned long long)f, konamigs::pc()); }

    double seconds() const override { return konamigs::seconds(); }
    double native_rate() const override { return 12e6 / (500.0 * 400.0); }   // MAME's screen: 12 MHz, 500 x 400
    const uint8_t *mem(uint32_t addr, uint32_t len) const override { return konamigs::mem(addr, len); }
    bool mod_big_endian() const override { return true; }
    bool mod_memory() const override { return false; }   // mem() is a copy (board.cpp): pokes don't reach RAM
    uint64_t frame_count() const override { return konamigs::frame_count(); }
    bool set_input(const std::string &name, int value) override { return konamigs::set_input(name, value); }
    int script_button_delay() const override { return 1; }   // MAME latches digital inputs a frame late
    void turntable_add(int, int) override {}
    const std::vector<uint8_t> &lamp_state() const override { return konamigs::lamp_state(); }
    uint64_t lamp_changes() const override { return konamigs::lamp_changes(); }

private:
    std::function<void()> on_fatal_;
    long long rtc_ = -1;
    int dsw_ = -1;
    std::vector<std::pair<int, uint8_t>> dips_;   // --dip: the bank's shift in the DSW port, its byte
};

}  // namespace

Core &core() {
    static KonamiGsCore c;
    return c;
}

}  // namespace hk
