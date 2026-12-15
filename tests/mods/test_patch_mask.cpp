// SPDX-License-Identifier: GPL-3.0-or-later
// Mods' [[patch]] with "??" in its 'original' (runtime/host/mods.h, docs/MODS.md): a byte the mod
// doesn't carry, not compared; the patch goes in where its carried bytes are there, not where one
// differs; taken out (a while_rate patch, the rate off), the bytes put back at its ?? are the ones
// found there as it went in; fewer than 4 carried bytes refused; plain patches as before; the mask
// handed on to the PC games' process (memory_patches). Made-up mods and memory.
//
//   test_patch_mask      exit 0 when all hold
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

// a machine of 128 bytes of memory whose vsync rate a mod may change
class Machine final : public hk::Core {
public:
    uint8_t ram[128] = {};
    double hz = -1;
    bool init(const Options &) override { return true; }
    const std::string &family() const override { static const std::string f = "test"; return f; }
    void set_frame_hook(FrameHook) override {}
    void set_audio_sink(AudioSink) override {}
    void set_on_fatal(std::function<void()>) override {}
    [[noreturn]] void run() override { abort(); }
    void shutdown() override {}
    void report() override {}
    double seconds() const override { return 0; }
    const uint8_t *mem(uint32_t addr, uint32_t len) const override { return (uint64_t)addr + len <= sizeof ram ? ram + addr : nullptr; }
    void code_changed(uint32_t, uint32_t) override {}
    uint64_t frame_count() const override { return 0; }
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

std::string mod(const std::string &root, const char *name, const std::string &body) {
    const std::string dir = root + "/" + name;
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/mod.toml", std::ios::trunc) << "name = \"" << name << "\"\ngame = \"test\"\n" << body;
    return dir;
}

bool ram_is(uint32_t at, std::initializer_list<uint8_t> b) { return memcmp(g_machine.ram + at, b.begin(), b.size()) == 0; }

}  // namespace

hk::Core &hk::core() { return g_machine; }

int main() {
    namespace fs = std::filesystem;
    const std::string root = (fs::temp_directory_path() / "hk-patch-mask-test").string();
    fs::remove_all(root);
    std::string err;

    // the program's bytes: a plain patch's at 0x10, a masked one's at 0x20 (other bytes at its ??),
    // one whose carried byte differs at 0x30
    const uint8_t at10[] = {0x11, 0x22, 0x33, 0x44}, at20[] = {0x01, 0x77, 0x03, 0x04, 0x88, 0x06}, at30[] = {0xc1, 0x00, 0xc3, 0xc4, 0x99};
    memcpy(g_machine.ram + 0x10, at10, sizeof at10);
    memcpy(g_machine.ram + 0x20, at20, sizeof at20);
    memcpy(g_machine.ram + 0x30, at30, sizeof at30);
    const std::string a = mod(root, "a",
                              "[[patch]]\naddress = 0x10\noriginal = \"11223344\"\nreplace = \"aabbccdd\"\n"
                              "[[patch]]\naddress = 0x20\noriginal = \"01 ?? 03 04 ?? 06\"\nreplace = \"a0a1a2a3a4a5\"\n"
                              "[[patch]]\naddress = 0x30\noriginal = \"c1 ?? c3 c4 c5\"\nreplace = \"e0e1e2e3e4\"\n");
    check(hk::mods::load({a}, "test", root, err), "a mod with ?? in its patches' originals loads");
    if (!err.empty()) printf("      %s\n", err.c_str());
    hk::mods::frame();
    check(ram_is(0x10, {0xaa, 0xbb, 0xcc, 0xdd}), "a plain patch (every byte carried): in place, as before");
    check(ram_is(0x20, {0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5}), "its carried bytes there, others at its ??: in place");
    check(ram_is(0x30, {0xc1, 0x00, 0xc3, 0xc4, 0x99}), "a carried byte that differs: not put in");
    g_machine.ram[0x34] = 0xc5;
    hk::mods::frame();
    check(ram_is(0x30, {0xe0, 0xe1, 0xe2, 0xe3, 0xe4}), "... until that byte is the mod's (the program loaded)");
    {
        const auto mp = hk::mods::memory_patches();
        check(mp.size() == 3 && mp[0].mask.empty() && mp[1].mask == std::vector<uint8_t>({1, 0, 1, 1, 0, 1}),
              "the mask handed on to a PC game's process (empty: every byte carried)");
    }

    // a while_rate patch with ??: in while the rate is on; out, the bytes put back at its ?? the ones
    // found there as it went in (never the pattern's zeros)
    memset(g_machine.ram, 0, sizeof g_machine.ram);
    const uint8_t at40[] = {0x51, 0x5a, 0x53, 0x54, 0x5b, 0x56};
    memcpy(g_machine.ram + 0x40, at40, sizeof at40);
    const std::string r = mod(root, "r",
                              "[[rate]]\nhz = \"x2\"\nwhile_changing = 0\n"
                              "[[patch]]\naddress = 0x40\noriginal = \"51 ?? 53 54 ?? 56\"\nreplace = \"f0f1f2f3f4f5\"\nwhile_rate = true\n");
    check(hk::mods::load({r}, "test", root, err), "a while_rate patch with ?? loads");
    if (!err.empty()) printf("      %s\n", err.c_str());
    hk::mods::frame();
    check(ram_is(0x40, {0x51, 0x5a, 0x53, 0x54, 0x5b, 0x56}), "the rate off: the program's bytes");
    for (int i = 0; i < 3; i++) g_machine.ram[0]++, hk::mods::frame();
    check(g_machine.hz == 120.0 && ram_is(0x40, {0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5}), "the rate on: in place");
    for (int i = 0; i < 3; i++) hk::mods::frame();
    check(g_machine.hz == 0 && ram_is(0x40, {0x51, 0x5a, 0x53, 0x54, 0x5b, 0x56}),
          "the rate off again: the original back, its ?? bytes the ones found there");

    // refused: fewer than 4 carried bytes; ?? in a replace, in a value patch's original
    std::string e;
    check(!hk::mods::load({mod(root, "few", "[[patch]]\naddress = 0x10\noriginal = \"11 ?? 33 ?? 55\"\nreplace = \"0000000000\"\n")}, "test",
                          root, e) &&
              e.find("at least 4") != std::string::npos,
          "3 carried bytes: refused, saying at least 4");
    if (!e.empty()) printf("      %s\n", e.c_str());
    e.clear();
    check(!hk::mods::load({mod(root, "rep", "[[patch]]\naddress = 0x10\noriginal = \"11223344\"\nreplace = \"?? bbccdd\"\n")}, "test", root, e),
          "?? in a replace: refused");
    if (!e.empty()) printf("      %s\n", e.c_str());
    e.clear();
    check(hk::mods::load({mod(root, "four", "[[patch]]\naddress = 0x10\noriginal = \"11 ?? 33 44 55\"\nreplace = \"0000000000\"\n")}, "test", root,
                         e),
          "4 carried bytes: taken");
    e.clear();
    check(hk::mods::load({mod(root, "cheat", "[[patch]]\naddress = 0x10\nreplace = \"01\"\n")}, "test", root, e),
          "a patch without an original (a cheat): as before");
    fs::remove_all(root);
    printf(failed ? "%d failed\n" : "all hold\n", failed);
    return failed ? 1 : 0;
}
