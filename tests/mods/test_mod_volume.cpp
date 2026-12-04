// SPDX-License-Identifier: GPL-3.0-or-later
// The game's volume for mods (docs/MODS.md: "The game's volume", "Words a game shows its mods",
// "Song volume"), on a made-up machine: [[word]] read from a game.toml and refused when wrong,
// hk.word, hk.volume's limits, two mods' adjustments summed, a stopped script's released, the
// window's ramp (no step larger than the change over 30 ms), hk.level's measure, hk.file's places and
// refusals, and the song-volume mod (games/all/mods/song-volume) following a made-up song word and
// screen. Made-up addresses and song numbers.
//
//   test_mod_volume <scratch folder> <games/all/mods/song-volume>      exit 0 when all hold
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "host/mods.h"
#include "host/modscript.h"
#include "shell/core.h"
#include "shell/gamewords.h"
#include "shell/mixlevel.h"
#include "shell/screens.h"

namespace {

class Machine final : public hk::Core {
public:
    uint8_t ram[256] = {};
    double now = 0;
    uint64_t frame = 0;
    bool init(const Options &) override { return true; }
    const std::string &family() const override { static const std::string f = "test"; return f; }
    void set_frame_hook(FrameHook) override {}
    void set_audio_sink(AudioSink) override {}
    void set_on_fatal(std::function<void()>) override {}
    [[noreturn]] void run() override { abort(); }
    void shutdown() override {}
    void report() override {}
    double seconds() const override { return now; }
    const uint8_t *mem(uint32_t addr, uint32_t len) const override { return (uint64_t)addr + len <= sizeof ram ? ram + addr : nullptr; }
    uint64_t frame_count() const override { return frame; }
    bool set_input(const std::string &, int) override { return true; }
    void turntable_add(int, int) override {}
    const std::vector<uint8_t> &lamp_state() const override { static const std::vector<uint8_t> none; return none; }
    uint64_t lamp_changes() const override { return 0; }
    std::vector<std::string> mod_capabilities() const override { return {}; }
    std::vector<std::string> mod_registers() const override { return {}; }
    bool mod_big_endian() const override { return true; }
    bool mod_hook(uint32_t, ModHook, void *, const std::string &, std::string &) override { return true; }
};
Machine g_machine;

int failed = 0;
void check(bool ok, const std::string &what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what.c_str());
    failed += !ok;
}
bool has(const std::string &s, const std::string &part) { return s.find(part) != std::string::npos; }

std::string g_root;
std::string mod(const std::string &where, const std::string &toml, const std::string &lua) {
    const std::string dir = g_root + "/" + where;
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/mod.toml") << toml;
    if (!lua.empty()) std::ofstream(dir + "/mod.lua") << lua;
    return dir;
}
std::string load(const std::vector<std::string> &dirs, const std::string &game = "test") {
    hk::mods::clear();
    memset(g_machine.ram, 0, sizeof g_machine.ram);
    std::string err;
    return hk::mods::load(dirs, game, g_root, err) ? std::string() : (err.empty() ? std::string("(refused, no message)") : err);
}
void frames(int n) {
    for (int i = 0; i < n; i++) {
        g_machine.frame++;
        g_machine.now += 1.0 / 60;
        hk::modscript::frame(g_machine.frame, 16, 16, false);
    }
}
std::string stopped() {
    std::string s;
    for (const std::string &l : hk::modscript::stopped()) s += l + "\n";
    return s;
}
const std::string VOL = "name = \"V\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"volume\", \"memory\"]\nscript = \"mod.lua\"\n";

}  // namespace

hk::Core &hk::core() { return g_machine; }

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    g_root = argc > 1 ? argv[1] : (fs::temp_directory_path() / "hk-mod-volume-test").string();
    fs::remove_all(g_root);
    fs::create_directories(g_root + "/user");   // (a portable folder: the player's files in its user/data)
    hk::mods::offer("volume");
    std::string err;

    // ---- [[word]] ---------------------------------------------------------------------------------
    std::vector<hk::gamewords::Word> words;
    check(hk::gamewords::parse("id = \"x\"\n[[word]]\nname = \"song\"\naddress = 0x10\nsize = 2\n[[word]]\nname = \"cursor_song\"\naddress = 0x14\nmask = 0xfff\n"
                               "[[screen]]\nname = \"song\"\naddress = 0x20\nsize = 1\nvalue = 1\n", words, err) &&
              words.size() == 2 && words[0].size == 2 && words[1].size == 4 && words[1].mask == 0xfff,
          "[[word]]s read: name, address, size, mask; other tables left alone" + (err.empty() ? "" : ": " + err));
    struct Bad { const char *toml, *says; };
    for (const Bad &b : {Bad{"[[word]]\naddress = 1\n", "needs a name"}, Bad{"[[word]]\nname = \"song\"\n", "needs an address"},
                         Bad{"[[word]]\nname = \"song\"\naddress = 1\nsize = 3\n", "'size' is 1, 2 or 4"},
                         Bad{"[[word]]\nname = \"two words\"\naddress = 1\n", "'name' is a name"},
                         Bad{"[[word]]\nname = \"song\"\naddress = 1\nvalue = 2\n", "unknown key 'value'"},
                         Bad{"[[word]]\nname = \"song\"\naddress = 1\n[[word]]\nname = \"song\"\naddress = 2\n", "declared twice"}})
        check(!hk::gamewords::parse(b.toml, words, err) && has(err, b.says) && has(err, "game.toml:"), std::string("a bad [[word]] refused: ") + err);

    // ---- hk.word: by name, the machine's byte order, nil for none ---------------------------------
    hk::gamewords::parse("[[word]]\nname = \"song\"\naddress = 0x10\nsize = 2\n[[word]]\nname = \"low\"\naddress = 0x12\nsize = 1\nmask = 0x0f\n"
                         "[[word]]\nname = \"capped\"\naddress = 0x10\nsize = 2\nmax = 1000\n", words, err);
    hk::modscript::set_words(words);
    std::string e = load({mod("words", "name = \"W\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"memory\"]\nscript = \"mod.lua\"\n",
                              "function on_frame()\n"
                              "  local s, l = hk.word('song'), hk.word('low')\n"
                              "  hk.write16(0x40, s or 0xffff)\n"
                              "  hk.write8(0x42, l or 0xff)\n"
                              "  hk.write8(0x43, hk.word('none') == nil and 1 or 0)\n"
                              "  hk.write8(0x44, hk.game == 'test' and 1 or 0)\n"
                              "  hk.write8(0x45, hk.word('capped') == nil and 1 or 0)\n"
                              "end\n")});
    g_machine.ram[0x10] = 0x03, g_machine.ram[0x11] = 0xe9, g_machine.ram[0x12] = 0xa7;   // (big-endian: 1001)
    frames(1);
    check(e.empty() && g_machine.ram[0x40] == 0x03 && g_machine.ram[0x41] == 0xe9 && g_machine.ram[0x42] == 7 && g_machine.ram[0x43] == 1 &&
              g_machine.ram[0x44] == 1 && g_machine.ram[0x45] == 1,
          "hk.word: a halfword in the machine's order (1001), a masked byte, nil for a name the game hasn't and above its max; hk.game" + (e.empty() ? "" : ": " + e));

    // ---- hk.volume: limits, two mods summed, released ---------------------------------------------
    const std::string a = mod("vol-a", VOL, "function on_frame() local v = hk.read8(0x80); if v ~= 0 then hk.volume(v - 128) end; if hk.read8(0x81) == 1 then error('stop') end end\n");
    const std::string b = mod("vol-b", VOL, "function on_frame() local v = hk.read8(0x90); if v ~= 0 then hk.volume(v - 128) end end\n");
    e = load({a, b});
    check(e.empty() && hk::mixlevel::adjust() == 0, "two mods with \"volume\" load; no adjustment yet" + (e.empty() ? "" : ": " + e));
    g_machine.ram[0x80] = 128 - 6;
    frames(1);
    check(hk::mixlevel::adjust() == -6, "a mod's -6 dB");
    g_machine.ram[0x90] = 128 - 4;
    frames(1);
    check(hk::mixlevel::adjust() == -10, "two mods' adjustments summed: -6 and -4, -10");
    g_machine.ram[0x80] = 128 + 20;
    frames(1);
    check(std::fabs(hk::mixlevel::adjust() - 2) < 1e-9, "a mod over +6 held to +6 (+6 - 4 = +2: " + std::to_string(hk::mixlevel::adjust()) + ")");
    g_machine.ram[0x80] = 128 - 100;
    g_machine.ram[0x90] = 128 - 20;
    frames(1);
    check(hk::mixlevel::adjust() == -24, "the sum held to -24 (-24 and -20)");
    g_machine.ram[0x80] = 128 - 6, g_machine.ram[0x90] = 128 - 4;
    frames(1);
    g_machine.ram[0x81] = 1;   // the first script stops (an error): its adjustment goes
    frames(1);
    check(!stopped().empty() && hk::mixlevel::adjust() == -4, "a stopped script's adjustment released: the other's -4 left");
    hk::mods::clear();
    check(hk::mixlevel::adjust() == 0, "every mod gone: back to 0 dB");
    e = load({mod("vol-none", "name = \"N\"\ngame = \"test\"\napi = 1\nrequires = [\"script\"]\nscript = \"mod.lua\"\n",
                  "function on_frame() if not pcall(hk.volume, -3) then hk_err = true end end\n")});
    frames(1);
    check(e.empty() && hk::mixlevel::adjust() == 0 && stopped().empty(), "hk.volume without \"volume\" in requires: an error the script can catch, no change");

    // ---- the window's ramp ------------------------------------------------------------------------
    {
        hk::mixlevel::Ramp r;
        const int rate = 48000, n = (int)(rate * hk::mixlevel::kRampMs / 1000);
        for (int i = 0; i < 10; i++) r.next();
        r.to(-6, rate);
        const float target = (float)std::pow(10.0, -6 / 20.0);
        float last = 1.0f, most = 0;
        int frames_to = -1;
        for (int i = 0; i < 2 * n; i++) {
            const float g = r.next();
            most = std::max(most, std::fabs(g - last));
            last = g;
            if (frames_to < 0 && g == target) frames_to = i + 1;
        }
        check(frames_to == n, "-6 dB reached in a straight line over 30 ms (" + std::to_string(frames_to) + " frames at 48 kHz)");
        check(most <= (1.0f - target) / (float)n * 1.01f, "no step larger than the change over the ramp's frames (" + std::to_string(most) + ")");
        r.to(-6, rate);
        check(r.next() == target, "the same adjustment again: no new ramp");
        r.to(0, rate);
        for (int i = 0; i < n / 2; i++) r.next();
        r.to(-12, rate);   // (changed again halfway: from where it is)
        const float mid = r.gain, next = r.next();
        check(std::fabs(next - mid) < 0.01f, "a change halfway through a ramp starts from where the gain is (no jump)");
    }

    // ---- hk.level: the game's mix measured, since the last call -----------------------------------
    e = load({mod("meter", VOL, "function on_frame()\n  local p, m, s, c = hk.level()\n"
                                "  if p then hk.write8(0x50, math.floor(-p + 0.5)); hk.write8(0x51, math.floor(-m + 0.5)); hk.write8(0x52, math.floor(s * 10 + 0.5)); hk.write8(0x53, c) end\n"
                                "  hk.write8(0x54, hk.read8(0x54) + 1)\nend\n")});
    frames(1);
    check(e.empty() && hk::mixlevel::g_metering.load(), "hk.level's first call: nil, the window measures from then on");
    {   // as the window adds: a half-scale sine-ish block (peak 0.5, RMS 0.25), 0.5 s at 44.1 kHz, 3 clipped
        hk::mixlevel::Measure m;
        m.peak = 0.5, m.sum_squares = 0.0625 * 44100, m.samples = 44100, m.clipped = 3;
        hk::mixlevel::add(m);
    }
    frames(1);
    check(g_machine.ram[0x50] == 6 && g_machine.ram[0x51] == 12 && g_machine.ram[0x52] == 5 && g_machine.ram[0x53] == 3,
          "hk.level: peak -6 dBFS, mean -12 dBFS, 0.5 s, 3 clipped (" + std::to_string(g_machine.ram[0x50]) + " " +
              std::to_string(g_machine.ram[0x51]) + " " + std::to_string(g_machine.ram[0x52]) + " " + std::to_string(g_machine.ram[0x53]) + ")");
    g_machine.ram[0x50] = 0;
    frames(1);
    check(g_machine.ram[0x50] == 0, "... and nothing since: nil");
    hk::mods::clear();
    check(!hk::mixlevel::g_metering.load(), "the mods gone: no measuring");

    // ---- hk.file: the player's beside its settings, else the mod's own; plain names, text, 256 KB ------
    {
        const std::string fdir = mod("filemod", "name = \"F\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"files\", \"memory\"]\nscript = \"mod.lua\"\n",
                                     "function on_frame()\n"
                                     "  hk.write8(0x60, hk.file('t.txt') == 'player' and 1 or hk.file('t.txt') == 'mod' and 2 or 0)\n"
                                     "  hk.write8(0x61, hk.file('only.txt') == 'mod only' and 1 or 0)\n"
                                     "  hk.write8(0x62, hk.file('missing.txt') == nil and 1 or 0)\n"
                                     "  hk.write8(0x63, (not pcall(hk.file, '../x') and not pcall(hk.file, 'a/b') and not pcall(hk.file, '.hidden')) and 1 or 0)\n"
                                     "  hk.write8(0x64, hk.file('big.txt') == nil and hk.file('bin.dat') == nil and 1 or 0)\n"
                                     "end\n");
        std::ofstream(fdir + "/t.txt") << "mod";
        std::ofstream(fdir + "/only.txt") << "mod only";
        std::ofstream(fdir + "/big.txt") << std::string(300 * 1024, 'x');
        std::ofstream(fdir + "/bin.dat", std::ios::binary) << std::string("a\0b", 3);
        e = load({fdir});
        frames(1);
        check(e.empty() && g_machine.ram[0x60] == 2 && g_machine.ram[0x61] == 1 && g_machine.ram[0x62] == 1, "hk.file: the mod's own" + (e.empty() ? "" : ": " + e));
        check(g_machine.ram[0x63] == 1, "hk.file: a path, .. or a hidden name refused (an error)");
        check(g_machine.ram[0x64] == 1, "hk.file: over 256 KB, or not text: nil");
        const std::string pdir = hk::mods::data_dir("filemod");
        check(has(pdir, "/user/data/mod-settings/test/filemod"), "the player's place: beside the mod's settings (" + pdir + ")");
        fs::create_directories(pdir);
        std::ofstream(pdir + "/t.txt") << "player";
        frames(1);
        check(g_machine.ram[0x60] == 1, "hk.file: the player's wins over the mod's");
        e = load({mod("nofiles", "name = \"N\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"memory\"]\nscript = \"mod.lua\"\n",
                      "function on_frame() hk.write8(0x65, pcall(hk.file, 't.txt') and 0 or 1) end\n")});
        frames(1);
        check(g_machine.ram[0x65] == 1, "hk.file without \"files\" in requires: an error");
    }

    // ---- the song-volume mod, on a made-up game: its song and screen words, a table ------------------
    if (argc > 2) {
        std::vector<hk::screens::Screen> sc;
        hk::screens::parse("[[screen]]\nname = \"song\"\naddress = 0x20\nsize = 1\nvalue = 2\n[[screen]]\nname = \"select\"\naddress = 0x20\nsize = 1\nvalue = 1\n", sc, err);
        hk::modscript::set_screens(sc);
        hk::gamewords::parse("[[word]]\nname = \"song\"\naddress = 0x10\nsize = 2\n[[word]]\nname = \"cursor_song\"\naddress = 0x14\nsize = 2\n", words, err);
        hk::modscript::set_words(words);
        const std::string table_dir = g_root + "/user/data/mod-settings/all/song-volume";
        fs::create_directories(table_dir);
        std::ofstream(table_dir + "/test.txt") << "# made-up\n1001  -6\n1002 +1.5   # a comment\n  1003 -40\nnot a line\n";
        hk::mods::override_setting("measure=1");
        std::string why;
        hk::mods::clear();
        hk::mods::override_setting("measure=1");
        const bool ok = hk::mods::load({argv[2]}, "test", g_root, why);
        memset(g_machine.ram, 0, sizeof g_machine.ram);
        auto at = [&](int screen, int song, int cursor) {
            g_machine.ram[0x20] = (uint8_t)screen;
            g_machine.ram[0x10] = (uint8_t)(song >> 8), g_machine.ram[0x11] = (uint8_t)song;
            g_machine.ram[0x14] = (uint8_t)(cursor >> 8), g_machine.ram[0x15] = (uint8_t)cursor;
            frames(4);   // (a screen counts after 3 frames)
            return hk::mixlevel::adjust();
        };
        check(ok && at(0, 1001, 1001) == 0, "song-volume loads; on a screen that is neither: 0 dB" + (ok ? "" : ": " + why));
        check(at(1, 0, 1002) == 1.5, "the select: the song under the cursor's (+1.5)");
        check(at(1, 0, 1004) == 0, "a song the table hasn't: 0");
        check(at(2, 1001, 1004) == -6, "in the song: the song's (-6), not the cursor's");
        check(at(2, 1003, 0) == -24, "a table's value past -24: held to -24");
        at(2, 1001, 0);
        hk::gamewords::parse("[[word]]\nname = \"song\"\naddress = 0x10\nsize = 2\nmax = 2000\n[[word]]\nname = \"cursor_song\"\naddress = 0x14\nsize = 2\nmax = 2000\n", words, err);
        hk::modscript::set_words(words);
        check(at(2, 0xfff0, 0) == -6, "in the song, the word above its max for a moment (none): the song's adjustment held");
        check(at(0, 1001, 1001) == 0, "out of the song: released");
        check(stopped().empty(), "its script runs on" + (stopped().empty() ? "" : ": " + stopped()));
        hk::mods::clear();
    }

    printf("%s\n", failed ? "FAILED" : "all hold");
    return failed ? 1 : 0;
}
