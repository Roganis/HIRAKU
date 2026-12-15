// SPDX-License-Identifier: GPL-3.0-or-later
// Which mods' scripts keep the picture's pixels on the CPU (host/gpupicture.h MODS: the picture
// handed over on the GPU then comes the old way too), on a made-up machine: only a script that
// draws in the game layer (draw_game) does; one that presses controls (credits-at-start), reads
// memory or settings, or draws only in the window doesn't; a stopped one no longer counts; and
// need_names names the mods that do.
//
//   test_mod_pixels <scratch folder> <games/all/mods/credits-at-start>      exit 0 when all hold
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "host/gpupicture.h"
#include "host/mods.h"
#include "host/modscript.h"
#include "shell/core.h"

namespace {

class Machine final : public hk::Core {
public:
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
    const uint8_t *mem(uint32_t, uint32_t) const override { return nullptr; }
    uint64_t frame_count() const override { return frame; }
    bool set_input(const std::string &, int) override { return true; }
    void turntable_add(int, int) override {}
    const std::vector<uint8_t> &lamp_state() const override { static const std::vector<uint8_t> none; return none; }
    uint64_t lamp_changes() const override { return 0; }
    bool mod_memory() const override { return false; }
};
Machine g_machine;

int failed = 0;
void check(bool ok, const std::string &what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what.c_str());
    failed += !ok;
}

std::string g_root;
std::string mod(const std::string &where, const std::string &name, const std::string &requires_, const std::string &lua) {
    const std::string dir = g_root + "/" + where;
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/mod.toml") << "name = \"" << name << "\"\ngame = \"test\"\napi = 1\nscript = \"mod.lua\"\nrequires = [" << requires_ << "]\n";
    std::ofstream(dir + "/mod.lua") << lua;
    return dir;
}
// the mods loaded, then the need set as runtime/main.cpp sets it at start
std::string load(const std::vector<std::string> &dirs) {
    hk::mods::clear();
    hk::host::gpupic::g_need = 0;
    std::string err;
    const bool ok = hk::mods::load(dirs, "test", g_root, err);
    hk::host::gpupic::need_mods(hk::modscript::game_layer_mods());
    return ok ? std::string() : (err.empty() ? std::string("(refused, no message)") : err);
}
bool pixels() { return (hk::host::gpupic::g_need & hk::host::gpupic::MODS) != 0; }
void frames(int n) {
    for (int i = 0; i < n; i++) {
        g_machine.frame++;
        g_machine.now += 1.0 / 60;
        hk::modscript::frame(g_machine.frame, 64, 48, true);
    }
}

}  // namespace

hk::Core &hk::core() { return g_machine; }

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    g_root = argc > 1 ? argv[1] : (fs::temp_directory_path() / "hk-mod-pixels-test").string();
    const std::string credits = argc > 2 ? argv[2] : "games/all/mods/credits-at-start";
    fs::remove_all(g_root);
    fs::create_directories(g_root + "/user");
    hk::modscript::set_view(0, 0, 64, 48, 64, 48);
    hk::mods::offer("draw");   // (a program with a window offers it)

    std::string e = load({credits});
    check(e.empty() && hk::modscript::any() && !pixels(), "credits-at-start (a script pressing controls): no pixels wanted" + (e.empty() ? "" : ": " + e));

    const std::string reader = mod("reader", "Reader", "\"script\", \"settings\"", "function on_frame() local x = hk.screen() end\n");
    const std::string window = mod("window", "Window panel", "\"script\", \"draw\"", "function draw_window(w) w:rect(0, 0, 8, 8, 0xffffff) end\n");
    const std::string game = mod("game", "Game layer", "\"script\", \"draw\"", "function draw_game(g) g:rect(0, 0, 8, 8, 0xffffff) end\n");
    const std::string both = mod("both", "Both layers", "\"script\", \"draw\"",
                                 "function draw_game(g) end\nfunction draw_window(w) w:rect(0, 0, 8, 8, 0xffffff) end\n");

    e = load({reader, window});
    check(e.empty() && hk::modscript::game_layer_mods().empty() && !pixels(), "on_frame and draw_window only: no pixels wanted" + (e.empty() ? "" : ": " + e));

    e = load({credits, game, window});
    check(e.empty() && pixels() && hk::modscript::game_layer_mods() == std::vector<std::string>{"Game layer"},
          "a script with draw_game among others: the pixels wanted, for it alone" + (e.empty() ? "" : ": " + e));
    {
        const std::string names = hk::host::gpupic::need_names(hk::host::gpupic::g_need);
        check(names == "mods' scripts drawing in the game layer (Game layer)", "the log names the mod: \"" + names + "\"");
    }
    frames(1);
    check(!hk::modscript::game_pieces().empty() && !hk::modscript::window_pieces().empty(), "its drawing in the game layer from its first frame");

    e = load({both, game});
    {
        const std::string names = hk::host::gpupic::need_names(hk::host::gpupic::g_need | hk::host::gpupic::DIGEST);
        check(e.empty() && pixels() && (names == "a digest, mods' scripts drawing in the game layer (Both layers, Game layer)" ||
                                          names == "a digest, mods' scripts drawing in the game layer (Game layer, Both layers)"),
              "two such mods (one drawing nothing yet): both named: \"" + names + "\"");
    }

    e = load({credits});
    check(e.empty() && !pixels() && std::string(hk::host::gpupic::need_names(hk::host::gpupic::g_need)).empty(), "loaded again without them: none wanted");

    // a stopped script draws no more: it no longer counts
    const std::string bad = mod("bad", "Stops", "\"script\", \"draw\"", "function draw_game(g) error('no') end\n");
    e = load({bad});
    check(e.empty() && pixels(), "a script with draw_game: wanted at start");
    frames(1);
    check(hk::modscript::game_layer_mods().empty(), "once it is stopped: no longer among them");

    hk::mods::clear();
    fs::remove_all(g_root);
    printf("%s\n", failed ? "FAILED" : "all ok");
    return failed ? 1 : 0;
}
