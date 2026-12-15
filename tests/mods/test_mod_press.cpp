// SPDX-License-Identifier: GPL-3.0-or-later
// Mods pressing the game's controls (docs/MODS.md: "Pressing the game's controls", "Credits at
// start"), on a made-up machine: hk.press as a macro's press (down, up after its frames, presses
// apart), its refusals (no "press" in requires, a bad name, a bad length), hk.controls_read (nil
// where the core can't tell, the count where it can), and the credits-at-start mod
// (games/all/mods/credits-at-start): nothing before the game reads its controls nor before its
// wait, then credits x coins-a-credit coins once, nothing on a game that can't tell.
//
//   test_mod_press <scratch folder> <games/all/mods/credits-at-start>      exit 0 when all hold
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "host/macro.h"
#include "host/mods.h"
#include "host/modscript.h"
#include "shell/core.h"

namespace {

struct Given {
    uint64_t frame;
    std::string name;
    int value;
};

class Machine final : public hk::Core {
public:
    double now = 0;
    uint64_t frame = 0;
    int64_t reads = -1;   // controls_read()
    std::vector<Given> given;
    bool init(const Options &) override { return true; }
    const std::string &family() const override { static const std::string f = "test"; return f; }
    void set_frame_hook(FrameHook) override {}
    void set_audio_sink(AudioSink) override {}
    void set_on_fatal(std::function<void()>) override {}
    [[noreturn]] void run() override { abort(); }
    void shutdown() override {}
    void report() override {}
    double seconds() const override { return now; }
    const uint8_t *mem(uint32_t, uint32_t) const override { return nullptr; }
    uint64_t frame_count() const override { return frame; }
    bool set_input(const std::string &name, int value) override {
        if (name == "Nothing") return false;
        given.push_back({frame, name, value});
        return true;
    }
    void turntable_add(int, int) override {}
    const std::vector<uint8_t> &lamp_state() const override { static const std::vector<uint8_t> none; return none; }
    uint64_t lamp_changes() const override { return 0; }
    bool mod_memory() const override { return false; }
    int64_t controls_read() const override { return reads; }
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
std::string load(const std::vector<std::string> &dirs, const std::vector<std::string> &overrides = {}) {
    hk::mods::clear();
    for (const std::string &o : overrides) hk::mods::override_setting(o);
    g_machine.given.clear();
    std::string err;
    return hk::mods::load(dirs, "test", g_root, err) ? std::string() : (err.empty() ? std::string("(refused, no message)") : err);
}
// frames as the shell runs them (runtime/main.cpp): the macros' steps, then the scripts' on_frame
void frames(int n) {
    for (int i = 0; i < n; i++) {
        g_machine.frame++;
        g_machine.now += 1.0 / 60;
        hk::macro::frame(g_machine.frame);
        hk::modscript::frame(g_machine.frame, 16, 16, false);
    }
}
std::string stopped() {
    std::string s;
    for (const std::string &l : hk::modscript::stopped()) s += l + "\n";
    return s;
}
int downs(const std::string &name) {
    int n = 0;
    for (const Given &g : g_machine.given) n += g.name == name && g.value == 1;
    return n;
}
// each press let go `len` frames after it went down, and the presses at least `apart` frames apart
bool pressed_well(const std::string &name, uint64_t len, uint64_t apart) {
    uint64_t down_at = 0, last = 0;
    bool down = false;
    for (const Given &g : g_machine.given) {
        if (g.name != name) continue;
        if (g.value == 1) {
            if (down || (last && g.frame - last < apart)) return false;
            down = true, down_at = last = g.frame;
        } else {
            if (!down || g.frame - down_at != len) return false;
            down = false;
        }
    }
    return !down;
}
uint64_t g_loaded_at = 0;   // the frame the credits mod was loaded at
const std::string HEAD = "name = \"P\"\ngame = \"test\"\napi = 1\nscript = \"mod.lua\"\n";

}  // namespace

hk::Core &hk::core() { return g_machine; }

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    g_root = argc > 1 ? argv[1] : (fs::temp_directory_path() / "hk-mod-press-test").string();
    const std::string credits = argc > 2 ? argv[2] : "games/all/mods/credits-at-start";
    fs::remove_all(g_root);
    fs::create_directories(g_root + "/user");   // (a portable folder: the player's files in its user/data)

    const std::vector<std::string> caps = hk::mods::capabilities();
    check(std::find(caps.begin(), caps.end(), "press") != caps.end(), "every build offers \"press\"");

    // ---- hk.press: down, up after its frames, queued presses apart; hk.controls_read ---------------
    std::string e = load({mod("press", HEAD + "requires = [\"script\", \"press\"]\n",
                              "local n = 0\n"
                              "function on_frame()\n"
                              "  n = n + 1\n"
                              "  if n == 1 then assert(hk.controls_read() == nil, 'nil where the core cannot tell') end\n"
                              "  if n == 2 then assert(hk.controls_read() == 7, 'the count') end\n"
                              "  if n == 3 then assert(hk.press('Coin 1') == true); hk.press('Coin 1', 30); hk.press('Test', 1) end\n"
                              "end\n")});
    frames(1);
    g_machine.reads = 7;
    frames(200);
    g_machine.reads = -1;
    check(e.empty() && stopped().empty(), "a script with \"press\" loads and runs" + (e.empty() ? "" : ": " + e) + stopped());
    check(downs("Coin 1") == 2 && downs("Test") == 1, "three presses queued in one frame: each given once");
    check(!g_machine.given.empty() && g_machine.given[0].frame == 4 && g_machine.given[0].name == "Coin 1",
          "the first goes down the frame after the script asked (frame 4)");
    {
        bool ok = g_machine.given.size() == 6;
        if (ok) {
            const Given *g = g_machine.given.data();
            ok = g[1].frame == g[0].frame + 8 && g[1].value == 0                                // 8 frames by default
                 && g[2].frame >= g[1].frame + 8 && g[3].frame == g[2].frame + 30 && g[3].value == 0   // 30 asked
                 && g[4].name == "Test" && g[5].frame == g[4].frame + 1 && g[4].frame - g[2].frame >= 31;
        }
        check(ok, "each let go after its frames (8 by default, 30, 1), one after the other, at least 16 frames apart");
    }

    struct Bad { const char *lua, *says; };
    for (const Bad &b : {Bad{"hk.press('Coin \"1')", "a control's name"}, Bad{"hk.press('')", "a control's name"},
                         Bad{"hk.press('Coin 1', 0)", "1 to 600 frames"}, Bad{"hk.press('Coin 1', 601)", "1 to 600 frames"}}) {
        e = load({mod("bad", HEAD + "requires = [\"script\", \"press\"]\n", std::string("function on_frame() ") + b.lua + " end\n")});
        frames(40);
        check(e.empty() && has(stopped(), b.says) && g_machine.given.empty(), std::string("refused, nothing pressed: ") + b.lua + " (" + stopped() + ")");
    }
    e = load({mod("unasked", HEAD + "requires = [\"script\"]\n", "function on_frame() hk.press('Coin 1') end\n")});
    frames(40);
    check(e.empty() && has(stopped(), "requires doesn't list \"press\"") && g_machine.given.empty(), "hk.press without \"press\" in requires: the script stopped");
    e = load({mod("nothing", HEAD + "requires = [\"script\", \"press\"]\n", "local once\nfunction on_frame() if not once then once = hk.press('Nothing') end end\n")});
    frames(40);
    check(e.empty() && stopped().empty() && g_machine.given.empty(), "a control the game hasn't: said in the log, nothing given, the script goes on");

    // ---- the credits-at-start mod ------------------------------------------------------------------
    auto run = [&](const std::vector<std::string> &overrides, int64_t reads_at_start, int before, int after) {
        g_machine.reads = reads_at_start;
        std::string err = load({credits}, overrides);
        g_loaded_at = g_machine.frame;
        frames(before);
        if (g_machine.reads >= 0) g_machine.reads += 100;   // the game reads its controls from now on
        const int before_n = downs("Coin 1");
        frames(after);
        return std::pair{err.empty() ? before_n : -1, downs("Coin 1")};
    };
    // the default: 99, 10 s after the first read (600 frames here), 20 frames apart
    auto [b0, n0] = run({}, 0, 900, 600 + 20 * 98 + 60);
    check(b0 == 0 && n0 == 99 && pressed_well("Coin 1", 8, 20) && stopped().empty(),
          "the default: no coin before the game reads its controls, then 99 coins, 20 frames apart (" + std::to_string(n0) + ")" + stopped());
    {
        const uint64_t first = g_machine.given.empty() ? 0 : g_machine.given.front().frame - g_loaded_at;
        check(first >= 900 + 601 && first <= 900 + 604, "the first coin 10 s after the game first read its controls (frame " + std::to_string(first) + ")");
    }
    frames(3000);
    check(downs("Coin 1") == 99, "once a run: none after");
    auto [b1, n1] = run({"credits=5", "coins_per_credit=2", "wait=0"}, 0, 300, 400);
    check(b1 == 0 && n1 == 10 && pressed_well("Coin 1", 8, 20), "5 credits at 2 coins each, no wait: 10 coins (" + std::to_string(n1) + ")");
    auto [b2, n2] = run({"credits=5", "wait=3"}, 0, 300, 179);
    check(b2 == 0 && n2 == 0, "wait = 3 s: nothing in its first 3 s");
    auto [b3, n3] = run({"credits=0", "wait=0"}, 0, 100, 2000);
    check(b3 == 0 && n3 == 0, "0 credits: no coin");
    auto [b4, n4] = run({"wait=0"}, -1, 100, 3000);
    check(b4 == 0 && n4 == 0 && stopped().empty(), "a game that can't tell when it reads its controls: no coin, the script not stopped");

    hk::mods::clear();
    printf(failed ? "%d FAILED\n" : "all hold\n", failed);
    return failed ? 1 : 0;
}
