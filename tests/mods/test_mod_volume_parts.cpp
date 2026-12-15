// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of the game's sound for mods (docs/MODS.md: "The game's volume"; shell/mixlevel.h
// set_part/part): hk.volume(db, "music"/"se") and hk.volume(nil, part) on a made-up machine that
// has "volume-parts" and on one that hasn't. Each part set and read apart from the whole, two mods
// summed, held to -24..+6, a stopped script's released, every mod gone back to 0; a part that isn't
// one, and a core without parts, an error the script can catch (naming the parts, and
// hk.has("volume-parts")); hk.has; the one-argument form as before; "volume-parts" in requires
// refused on a core without it.
//
//   test_mod_volume_parts <scratch folder>      exit 0 when all hold
#include <algorithm>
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
#include "shell/mixlevel.h"

namespace {

class Machine final : public hk::Core {
public:
    uint8_t ram[256] = {};
    uint64_t frame = 0;
    bool parts = true;   // the core says "volume-parts"
    bool init(const Options &) override { return true; }
    const std::string &family() const override { static const std::string f = "test"; return f; }
    void set_frame_hook(FrameHook) override {}
    void set_audio_sink(AudioSink) override {}
    void set_on_fatal(std::function<void()>) override {}
    [[noreturn]] void run() override { abort(); }
    void shutdown() override {}
    void report() override {}
    double seconds() const override { return (double)frame / 60; }
    const uint8_t *mem(uint32_t addr, uint32_t len) const override { return (uint64_t)addr + len <= sizeof ram ? ram + addr : nullptr; }
    uint64_t frame_count() const override { return frame; }
    bool set_input(const std::string &, int) override { return true; }
    void turntable_add(int, int) override {}
    const std::vector<uint8_t> &lamp_state() const override { static const std::vector<uint8_t> none; return none; }
    uint64_t lamp_changes() const override { return 0; }
    std::vector<std::string> mod_capabilities() const override {
        return parts ? std::vector<std::string>{"volume-parts"} : std::vector<std::string>{};
    }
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
    std::ofstream(dir + "/mod.lua") << lua;
    return dir;
}
std::string load(const std::vector<std::string> &dirs) {
    hk::mods::clear();
    memset(g_machine.ram, 0, sizeof g_machine.ram);
    std::string err;
    return hk::mods::load(dirs, "test", g_root, err) ? std::string() : (err.empty() ? std::string("(refused, no message)") : err);
}
void frames(int n) {
    for (int i = 0; i < n; i++) hk::modscript::frame(++g_machine.frame, 16, 16, false);
}
std::string stopped() {
    std::string s;
    for (const std::string &l : hk::modscript::stopped()) s += l + "\n";
    return s;
}
double music() { return hk::mixlevel::part(hk::mixlevel::Music); }
double se() { return hk::mixlevel::part(hk::mixlevel::Se); }
const std::string VOL = "name = \"V\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"volume\", \"memory\"]\nscript = \"mod.lua\"\n";

// a script driven by bytes: 0x80/0x81 (music/se, 128 + dB; 0 leaves it), 0x82 (the whole), 0x83 = 1 stops it;
// it writes back what hk.volume returned (0x84 music, 0x85 se, 0x86 the whole: 128 + dB)
std::string driven(int at) {
    char lua[1200];
    snprintf(lua, sizeof lua,
             "local b = 0x%x\n"
             "function on_frame()\n"
             "  local m, s, w = hk.read8(b), hk.read8(b + 1), hk.read8(b + 2)\n"
             "  if m ~= 0 then hk.volume(m - 128, 'music') end\n"
             "  if s ~= 0 then hk.volume(s - 128, 'se') end\n"
             "  if w ~= 0 then hk.volume(w - 128) end\n"
             "  hk.write8(b + 4, math.floor(hk.volume(nil, 'music') + 128.5))\n"
             "  hk.write8(b + 5, math.floor(hk.volume(nil, 'se') + 128.5))\n"
             "  hk.write8(b + 6, math.floor(hk.volume() + 128.5))\n"
             "  if hk.read8(b + 3) == 1 then error('stop') end\n"
             "end\n",
             at);
    return lua;
}

}  // namespace

hk::Core &hk::core() { return g_machine; }

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    g_root = argc > 1 ? argv[1] : (fs::temp_directory_path() / "hk-mod-volume-parts-test").string();
    fs::remove_all(g_root);
    fs::create_directories(g_root + "/user");
    hk::mods::offer("volume");

    // ---- a core with parts -------------------------------------------------------------------------
    {
        const std::vector<std::string> caps = hk::mods::capabilities();
        check(std::find(caps.begin(), caps.end(), "volume-parts") != caps.end(), "the core's \"volume-parts\" in the capabilities (--mod-api, hk.has)");
    }
    std::string e = load({mod("a", VOL, driven(0x80)), mod("b", VOL, driven(0xa0))});
    frames(1);
    check(e.empty() && music() == 0 && se() == 0 && hk::mixlevel::adjust() == 0 && g_machine.ram[0x84] == 128 && g_machine.ram[0x85] == 128,
          "two mods load; parts at 0, read back 0" + (e.empty() ? "" : ": " + e));
    g_machine.ram[0x80] = 128 - 12;
    frames(1);
    check(music() == -12 && se() == 0 && hk::mixlevel::adjust() == 0 && g_machine.ram[0x84] == 116 && g_machine.ram[0x85] == 128,
          "hk.volume(-12, 'music'): music -12, se and the whole untouched, read back -12");
    g_machine.ram[0xa1] = 128 - 5;
    frames(1);
    check(music() == -12 && se() == -5 && g_machine.ram[0xa5] == 123, "the other mod's se -5: apart from music");
    g_machine.ram[0xa0] = 128 - 4;
    frames(1);
    check(music() == -16, "two mods' music summed: -12 and -4, -16");
    g_machine.ram[0x82] = 128 - 3;
    frames(1);
    check(hk::mixlevel::adjust() == -3 && music() == -16 && se() == -5 && g_machine.ram[0x86] == 125,
          "the one-argument form as before: the whole -3, the parts untouched");
    g_machine.ram[0x80] = 128 + 40;
    frames(1);
    check(g_machine.ram[0x84] == 134 && std::fabs(music() - 2) < 1e-9, "a mod's part over +6 held to +6 (+6 - 4 = +2)");
    g_machine.ram[0x80] = 128 - 100, g_machine.ram[0xa0] = 128 - 20;
    frames(1);
    check(g_machine.ram[0x84] == 104 && music() == -24, "a mod's part held to -24, and the sum (-24 and -20) to -24");
    g_machine.ram[0x80] = 128 - 6, g_machine.ram[0xa0] = 128 - 4;
    frames(1);
    g_machine.ram[0x83] = 1;   // the first script stops: its adjustments go
    frames(1);
    check(!stopped().empty() && music() == -4 && se() == -5 && hk::mixlevel::adjust() == 0,
          "a stopped script's parts and whole released: the other's music -4, se -5 left");
    hk::mods::clear();
    check(music() == 0 && se() == 0 && hk::mixlevel::adjust() == 0, "every mod gone: the parts back to 0 dB");

    // errors the script can catch: a part that isn't one; without "volume" in requires
    e = load({mod("bad", VOL,
                  "function on_frame()\n"
                  "  local ok, why = pcall(hk.volume, -3, 'voices')\n"
                  "  hk.write8(0x10, ok and 0 or 1)\n"
                  "  if not ok and why:find('\"music\", \"se\"', 1, true) then hk.write8(0x11, 1) end\n"
                  "  hk.write8(0x12, hk.has('volume-parts') and 1 or 0)\n"
                  "end\n"),
              mod("novol", "name = \"N\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"memory\"]\nscript = \"mod.lua\"\n",
                  "function on_frame() hk.write8(0x20, pcall(hk.volume, -3, 'music') and 0 or 1) end\n")});
    frames(1);
    check(e.empty() && g_machine.ram[0x10] == 1 && g_machine.ram[0x11] == 1 && music() == 0 && se() == 0 && stopped().empty(),
          "hk.volume(-3, 'voices'): an error naming the parts, caught; nothing changed" + (e.empty() ? "" : ": " + e));
    check(g_machine.ram[0x12] == 1, "hk.has('volume-parts'): true on a core with parts");
    check(g_machine.ram[0x20] == 1 && music() == 0, "the two-argument form without \"volume\" in requires: an error, no change");
    e = load({mod("req", "name = \"R\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"volume\", \"volume-parts\"]\nscript = \"mod.lua\"\n",
                  "function on_frame() hk.volume(-2, 'se') end\n")});
    frames(1);
    check(e.empty() && se() == -2, "\"volume-parts\" in requires on a core with it: loads, works" + (e.empty() ? "" : ": " + e));
    hk::mods::clear();

    // ---- a core without parts ------------------------------------------------------------------------
    g_machine.parts = false;
    e = load({mod("fallback", VOL,
                  "function on_frame()\n"
                  "  hk.write8(0x30, hk.has('volume-parts') and 1 or 0)\n"
                  "  local ok, why = pcall(hk.volume, -12, 'music')\n"
                  "  hk.write8(0x31, ok and 0 or 1)\n"
                  "  if not ok and why:find('hk.has(\"volume-parts\")', 1, true) then hk.write8(0x32, 1) end\n"
                  "  if not hk.has('volume-parts') then hk.volume(-6) end\n"
                  "end\n")});
    frames(1);
    check(e.empty() && g_machine.ram[0x30] == 0, "hk.has('volume-parts'): false on a core without" + (e.empty() ? "" : ": " + e));
    check(g_machine.ram[0x31] == 1 && g_machine.ram[0x32] == 1 && music() == 0,
          "the two-argument form there: an error naming hk.has(\"volume-parts\"), caught, no change");
    check(hk::mixlevel::adjust() == -6 && stopped().empty(), "... and the mod's fallback to the whole works (-6)");
    e = load({mod("req2", "name = \"R\"\ngame = \"test\"\napi = 1\nrequires = [\"script\", \"volume\", \"volume-parts\"]\nscript = \"mod.lua\"\n",
                  "function on_frame() end\n")});
    check(!e.empty() && has(e, "volume-parts"), "\"volume-parts\" in requires on a core without it: refused (" + e + ")");
    hk::mods::clear();

    printf("%s\n", failed ? "FAILED" : "all ok");
    return failed ? 1 : 0;
}
