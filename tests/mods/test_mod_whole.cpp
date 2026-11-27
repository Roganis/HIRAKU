// SPDX-License-Identifier: GPL-3.0-or-later
// A mod that changes the game's rate ([[rate]], patches tied to one) goes in whole or not at all
// (runtime/host/mods.cpp, Gate): made for another program (none of its patches' bytes there, or
// only some), nothing of it - no patch, no rate, no chart_times - until all fit; a mod without a
// rate waits patch by patch as before; a core whose game is a program of its own (the PC games)
// tells the patches its process saw fitting (patch_fits). Made-up mods and memory.
//
//   test_mod_whole      exit 0 when all hold
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "host/mods.h"
#include "shell/core.h"

namespace {

// 64 bytes of memory whose vsync rate a mod may change; `pc`: as a PC game's core, only the word
// at 0 (the [[rate]]'s) can be read, the patches being the game's process's
class Machine final : public hk::Core {
public:
    uint8_t ram[64] = {};
    double hz = -1;   // the rate asked for (0: its own)
    uint64_t frames = 0;
    bool pc = false;
    bool init(const Options &) override { return true; }
    const std::string &family() const override { static const std::string f = "test"; return f; }
    void set_frame_hook(FrameHook) override {}
    void set_audio_sink(AudioSink) override {}
    void set_on_fatal(std::function<void()>) override {}
    [[noreturn]] void run() override { abort(); }
    void shutdown() override {}
    void report() override {}
    double seconds() const override { return 0; }
    const uint8_t *mem(uint32_t addr, uint32_t len) const override {
        if (pc && (addr != 0 || len != 4)) return nullptr;
        return (uint64_t)addr + len <= sizeof ram ? ram + addr : nullptr;
    }
    bool mod_memory() const override { return !pc; }
    void code_changed(uint32_t, uint32_t) override {}
    uint64_t frame_count() const override { return frames; }
    bool set_input(const std::string &, int) override { return false; }
    void turntable_add(int, int) override {}
    const std::vector<uint8_t> &lamp_state() const override { static const std::vector<uint8_t> none; return none; }
    uint64_t lamp_changes() const override { return 0; }
    bool set_vsync_rate(double h) override { hz = h; return true; }
    double native_rate() const override { return 60.0; }
};
Machine g_machine;

int failed = 0;
void check(bool ok, const char *what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what);
    failed += !ok;
}

// frames with the word at 0 changing (a chart playing: the [[rate]] wants to be on)
void play(int n) {
    for (int i = 0; i < n; i++) g_machine.ram[0]++, g_machine.frames++, hk::mods::frame();
}

std::string mod(const std::string &root, const char *name, const std::string &body) {
    const std::string dir = root + "/" + name;
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/mod.toml", std::ios::trunc) << "name = \"" << name << "\"\ngame = \"test\"\ndescription = \"A test. For the program B.\"\n"
                                                      << body;
    return dir;
}

// a 120 Hz mod: its rate while the word at 0 changes, its charts in half frames, a patch always in
// (0x10: 11 22 -> aa bb) and one between the cabinet's ticks (0x20: 33 -> 44)
const char *kRateMod = "[[rate]]\nhz = \"x2\"\nwhile_changing = 0\nchart_times = 2\n"
                       "[[patch]]\naddress = 0x10\noriginal = \"1122\"\nreplace = \"aabb\"\n"
                       "[[patch]]\naddress = 0x20\noriginal = \"33\"\nreplace = \"44\"\nbetween_ticks = true\n";

void reset() {
    hk::mods::clear();
    memset(g_machine.ram, 0, sizeof g_machine.ram);
    g_machine.hz = -1, g_machine.frames = 0, g_machine.pc = false;
}

}  // namespace

hk::Core &hk::core() { return g_machine; }

int main() {
    namespace fs = std::filesystem;
    const std::string root = (fs::temp_directory_path() / "hk-mod-whole-test").string();
    fs::remove_all(root);
    std::string err;

    // 1. the program it was made for: as before - the patch in, the rate on while the word changes
    reset();
    g_machine.ram[0x10] = 0x11, g_machine.ram[0x11] = 0x22, g_machine.ram[0x20] = 0x33;
    const std::string m = mod(root, "m", kRateMod);
    check(hk::mods::load({m}, "test", root, err), "the rate mod loads");
    play(4);
    check(g_machine.ram[0x10] == 0xaa && g_machine.ram[0x11] == 0xbb, "its program: the patch in place");
    check(g_machine.hz == 120.0, "its program: the rate on with the word changing");
    int group = -2;
    check(hk::mods::chart_times(&group) == 2 && group == 0, "its chart_times, with its group (0)");
    {
        const auto mp = hk::mods::memory_patches();
        const auto rp = hk::mods::rate_patches();
        check(mp.size() == 1 && mp[0].group == 0 && rp.size() == 1 && rp[0].patch.group == 0, "its patches carry its group");
    }

    // 2. another program: none of its bytes there - nothing of it, ever, and the game's rate its own
    reset();
    g_machine.ram[0x10] = 0x55, g_machine.ram[0x20] = 0x66;
    check(hk::mods::load({m}, "test", root, err), "the rate mod loads (another program)");
    play(61 * 60);   // (past the minute after which the log says so)
    check(g_machine.ram[0x10] == 0x55 && g_machine.ram[0x20] == 0x66, "none fit: no patch put in");
    check(g_machine.hz == -1, "none fit: the rate never asked for, the word changing a minute");

    // 3. only some fit (0x10's, not 0x20's): none of it either, the fitting patch included
    reset();
    g_machine.ram[0x10] = 0x11, g_machine.ram[0x11] = 0x22, g_machine.ram[0x20] = 0x66;
    check(hk::mods::load({m}, "test", root, err), "the rate mod loads (some fit)");
    play(61 * 60);
    check(g_machine.ram[0x10] == 0x11 && g_machine.hz == -1, "some fit: the fitting patch held back, the rate off");
    // ... the rest come (a module loaded, a program unpacked): the whole mod then
    g_machine.ram[0x20] = 0x33;
    play(4);
    check(g_machine.ram[0x10] == 0xaa && g_machine.hz == 120.0, "all fit at last: the patch in, the rate on");

    // 4. a patch already in place counts as fitting (its 'replace' there: a second start, a restored state)
    reset();
    g_machine.ram[0x10] = 0xaa, g_machine.ram[0x11] = 0xbb, g_machine.ram[0x20] = 0x33;
    check(hk::mods::load({m}, "test", root, err), "the rate mod loads (its patch already there)");
    play(4);
    check(g_machine.hz == 120.0, "the replace there counts: the rate on");

    // 5. a mod without a rate: each patch on its own, as before (one fits, one waits)
    reset();
    g_machine.ram[0x10] = 0x11, g_machine.ram[0x11] = 0x22, g_machine.ram[0x20] = 0x66;
    const std::string plain = mod(root, "plain", "[[patch]]\naddress = 0x10\noriginal = \"1122\"\nreplace = \"aabb\"\n"
                                                 "[[patch]]\naddress = 0x20\noriginal = \"33\"\nreplace = \"44\"\n");
    check(hk::mods::load({plain}, "test", root, err), "a mod without a rate loads");
    play(2);
    check(g_machine.ram[0x10] == 0xaa && g_machine.ram[0x20] == 0x66, "no rate: the fitting patch in, the other waiting");
    check(hk::mods::memory_patches().size() == 2 && hk::mods::memory_patches()[0].group == -1, "no rate: no group");
    // ... beside a rate mod made for another program: that one left out, this one in
    reset();
    g_machine.ram[0x10] = 0x11, g_machine.ram[0x11] = 0x22, g_machine.ram[0x30] = 0x77;
    const std::string other = mod(root, "other", "[[rate]]\nhz = \"x2\"\nwhile_changing = 0\n"
                                                 "[[patch]]\naddress = 0x30\noriginal = \"99\"\nreplace = \"98\"\n");
    check(hk::mods::load({plain, other}, "test", root, err), "a plain mod and a rate mod for another program load");
    play(4);
    check(g_machine.ram[0x10] == 0xaa && g_machine.ram[0x30] == 0x77 && g_machine.hz == -1, "the plain mod in, the other left out");

    // 6. a PC game: frame() can't see the patches; the core tells those its process saw fitting
    reset();
    g_machine.pc = true;
    check(hk::mods::load({m}, "test", root, err), "the rate mod loads (a PC game)");
    play(4);
    check(g_machine.hz == -1, "a PC game, nothing told yet: the rate off");
    const auto mp = hk::mods::memory_patches();
    const auto rp = hk::mods::rate_patches();
    hk::mods::patch_fits(mp[0]);
    play(4);
    check(g_machine.hz == -1, "a PC game, one of two told: the rate off");
    hk::mods::patch_fits(rp[0].patch);
    play(4);
    check(g_machine.hz == 120.0, "a PC game, both told: the rate on");

    // 7. a rate mod with no patch to check (a rate alone): whole at once
    reset();
    const std::string alone = mod(root, "alone", "[[rate]]\nhz = \"x2\"\nwhile_changing = 0\n");
    check(hk::mods::load({alone}, "test", root, err), "a rate alone loads");
    play(4);
    check(g_machine.hz == 120.0, "a rate alone: on as before");

    // 8. a mod whose patches are all tied to the rate (pop'n's smooth-notes: between_ticks only): they
    // are put in only while the rate is on, and the rate waits for them to fit - their 'original'
    // there while the rate is off is enough (no chicken and egg)
    const std::string ticks = mod(root, "ticks", "[[rate]]\nhz = \"x2\"\nwhile_changing = 0\n"
                                                 "[[patch]]\naddress = 0x20\noriginal = \"33\"\nreplace = \"44\"\nbetween_ticks = true\n"
                                                 "[[patch]]\naddress = 0x21\noriginal = \"55\"\nreplace = \"66\"\nwhile_rate = true\n");
    reset();
    g_machine.ram[0x20] = 0x33, g_machine.ram[0x21] = 0x55;
    check(hk::mods::load({ticks}, "test", root, err), "a mod of rate-tied patches only loads");
    g_machine.frames++, hk::mods::frame();   // (the word still: the rate off)
    check(g_machine.hz == -1 && g_machine.ram[0x21] == 0x55, "rate-tied only, the word still: nothing in, the rate off");
    play(4);
    check(g_machine.hz == 120.0 && g_machine.ram[0x21] == 0x66, "rate-tied only, the word changing: the rate on, its patch in");
    // ... the same on a PC game: the process tells them fitting while the rate is off (patch_done 2)
    reset();
    g_machine.pc = true;
    check(hk::mods::load({ticks}, "test", root, err), "a mod of rate-tied patches only loads (a PC game)");
    for (const auto &r : hk::mods::rate_patches()) hk::mods::patch_fits(r.patch);
    play(4);
    check(g_machine.hz == 120.0, "rate-tied only, a PC game told they fit: the rate on");

    if (!err.empty()) printf("      last error: %s\n", err.c_str());
    fs::remove_all(root);
    printf(failed ? "%d failed\n" : "all hold\n", failed);
    return failed ? 1 : 0;
}
