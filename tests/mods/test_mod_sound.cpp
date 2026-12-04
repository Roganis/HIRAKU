// SPDX-License-Identifier: GPL-3.0-or-later
// A mod's sound level (runtime/host/mods.h sound_levels, host/modsettings.h; docs/MODS.md, "The game's
// sound level"): mod.toml's [sound] level_db read as a table of its own, the first mod in the list
// winning over the others (which are still listed), `when` choosing it, the values and keys refused
// with their line, [sound] twice or another plain table refused, a mod for every game refused with
// one, the launcher's reading (modsettings::read) passing over it, and the mods in games/ that state
// one parsing to a level --even-volume takes. Made-up mods, no game.
//
//   test_mod_sound <scratch folder> <games folder>      exit 0 when all hold
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "host/mods.h"
#include "host/modsettings.h"
#include "shell/core.h"
#include "shell/level.h"

namespace {

class Machine final : public hk::Core {
public:
    bool init(const Options &) override { return true; }
    const std::string &family() const override { static const std::string f = "test"; return f; }
    void set_frame_hook(FrameHook) override {}
    void set_audio_sink(AudioSink) override {}
    void set_on_fatal(std::function<void()>) override {}
    [[noreturn]] void run() override { abort(); }
    void shutdown() override {}
    void report() override {}
    double seconds() const override { return 0; }
    const uint8_t *mem(uint32_t, uint32_t) const override { return nullptr; }
    uint64_t frame_count() const override { return 0; }
    bool set_input(const std::string &, int) override { return false; }
    void turntable_add(int, int) override {}
    const std::vector<uint8_t> &lamp_state() const override { static const std::vector<uint8_t> none; return none; }
    uint64_t lamp_changes() const override { return 0; }
};
Machine g_machine;

int failed = 0;
void check(bool ok, const std::string &what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what.c_str());
    failed += !ok;
}
bool has(const std::string &s, const std::string &part) { return s.find(part) != std::string::npos; }

std::string g_root;
void put(const std::string &path, const std::string &text) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << text;
}
std::string read(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
// a mod folder under the scratch's mods/ with this mod.toml
std::string mod(const std::string &folder, const std::string &toml) {
    const std::string d = g_root + "/mods/" + folder;
    put(d + "/mod.toml", toml);
    return d;
}
std::string load(const std::vector<std::string> &dirs, const std::vector<std::string> &overrides = {}) {
    hk::mods::clear();
    for (const std::string &o : overrides) hk::mods::override_setting(o);
    std::string err;
    return hk::mods::load(dirs, "test", g_root, err) ? std::string() : (err.empty() ? std::string("(refused, no message)") : err);
}
std::string top(const std::string &name) { return "name = \"" + name + "\"\ngame = \"test\"\n"; }
// the mod refused, its message naming `part`
void refused(const std::string &folder, const std::string &toml, const std::string &part, const std::string &what) {
    const std::string e = load({mod(folder, toml)});
    check(!e.empty() && has(e, part), what + (e.empty() ? " (loaded)" : ": " + e));
}

}  // namespace

hk::Core &hk::core() { return g_machine; }

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    g_root = argc > 1 ? argv[1] : (fs::temp_directory_path() / "hk-mod-sound-test").string();
    const std::string games = argc > 2 ? argv[2] : "";
    fs::remove_all(g_root);
    fs::create_directories(g_root + "/user");   // a portable folder: the settings in <root>/user/data
    put(g_root + "/dumps/test/machine.txt", "core=pc\n");

    // ---- the table as read ----------------------------------------------------------------------
    {
        const auto t = hk::modsettings::parse(top("a") + "\n[sound]   # the mode's mix\nlevel_db = -3.5\n[[patch]]\naddress = 1\n", "m.toml");
        check(t.size() == 3 && t[1].kind == "sound" && t[1].line == 4 && t[1].values.at("level_db") == "-3.5" && !t[1].is_string.at("level_db"),
              "parse: [sound] is a table of kind \"sound\" with its line, its keys its own");
        bool threw = false;
        std::string why;
        try { hk::modsettings::parse(top("a") + "[sound]\nlevel_db = 1\n[sound]\nlevel_db = 2\n", "m.toml"); } catch (const std::exception &e) { threw = true, why = e.what(); }
        check(threw && has(why, "m.toml:5") && has(why, "twice"), "parse: [sound] twice refused at the second (" + why + ")");
        threw = false;
        try { hk::modsettings::parse(top("a") + "[roms]\nx = 1\n", "m.toml"); } catch (const std::exception &e) { threw = true, why = e.what(); }
        check(threw && has(why, "m.toml:3") && has(why, "[sound]"), "parse: another plain table still refused, the message naming [sound] (" + why + ")");
        // the launcher's reading (its settings panel) passes over it
        const hk::modsettings::Defs d = hk::modsettings::read(top("a") + "[sound]\nlevel_db = 2\n", "m.toml");
        check(d.game == "test" && d.settings.empty() && d.actions.empty(), "modsettings::read (the launcher's): a mod with [sound] reads, nothing taken from it");
    }

    // ---- loaded -----------------------------------------------------------------------------------
    const std::string none = mod("none", top("No level"));
    const std::string loud = mod("loud", top("Loud mode") + "\n[sound]\nlevel_db = 1   # dB: a measured song\n");
    const std::string quiet = mod("quiet", top("Quiet mode") + "[sound]\nlevel_db = +6.5\n");
    std::string e = load({none});
    check(e.empty() && hk::mods::sound_levels().empty(), "a mod without [sound]: no level (the game's own stays)" + e);
    e = load({loud});
    auto l = hk::mods::sound_levels();
    check(e.empty() && l.size() == 1 && l[0].db == 1 && l[0].mod == "Loud mode" && l[0].file == loud + "/mod.toml" && l[0].line == 4,
          "a mod's [sound] level_db: its level, its name, its file and the table's line" + e);
    e = load({quiet, none, loud});
    l = hk::mods::sound_levels();
    check(e.empty() && l.size() == 2 && l[0].db == 6.5 && l[0].mod == "Quiet mode" && l[1].mod == "Loud mode" && l[1].db == 1,
          "two mods with one: the first in the list used, the other listed after it" + e);
    e = load({loud, quiet});
    l = hk::mods::sound_levels();
    check(e.empty() && l.size() == 2 && l[0].mod == "Loud mode", "... the other way round: the other one" + e);
    hk::mods::clear();
    check(hk::mods::sound_levels().empty(), "clear(): no level");

    // ---- chosen by a setting ----------------------------------------------------------------------
    const std::string chosen = mod("chosen", top("Mix pick") + "api = 1\nrequires = [\"settings\", \"choose\"]\n"
                                   "[[setting]]\nname = \"mix\"\nchoices = [\"Plain\", \"Loud\"]\ndefault = \"Plain\"\n"
                                   "[sound]\nlevel_db = -4\nwhen = \"mix=Loud\"\n");
    e = load({chosen});
    check(e.empty() && hk::mods::sound_levels().empty(), "[sound] with a when that doesn't hold: no level" + e);
    e = load({chosen}, {"mix=Loud"});
    l = hk::mods::sound_levels();
    check(e.empty() && l.size() == 1 && l[0].db == -4, "... and with it holding (--mod-setting mix=Loud): its level" + e);

    // ---- refused, with the line -------------------------------------------------------------------
    refused("text", top("t") + "[sound]\nlevel_db = \"3\"\n", "mod.toml:3", "level_db as a text refused at its table's line");
    refused("far", top("f") + "[sound]\nlevel_db = 21\n", "-20 to 20", "level_db past 20 dB refused");
    refused("nan", top("n") + "[sound]\nlevel_db = nan\n", "-20 to 20", "level_db nan refused");
    refused("word", top("w") + "[sound]\nlevel_db = loud\n", "-20 to 20", "level_db not a number refused");
    refused("missing", top("m") + "[sound]\n", "level_db = N", "[sound] without level_db refused");
    refused("key", top("k") + "[sound]\nlevel_db = 2\nvolume = 3\n", "unknown key 'volume'", "[sound] with another key refused");
    refused("when", top("wh") + "[sound]\nlevel_db = 2\nwhen = \"mix=1\"\n", "mod.toml:3", "[sound] with a when in a mod without the mod API refused as other tables are");
    refused("all", "name = \"Every game\"\ngame = \"*\"\n[sound]\nlevel_db = 2\n", "[sound]", "a mod for every game with [sound] refused (it changes nothing of a game's own)");

    // ---- the mods in games/ that state one --------------------------------------------------------
    int seen = 0;
    if (!games.empty() && fs::is_directory(games))
        for (const auto &g : fs::directory_iterator(games)) {
            const fs::path mods = g.path() / "mods";
            if (!fs::is_directory(mods)) continue;
            for (const auto &m : fs::directory_iterator(mods)) {
                const std::string f = (m.path() / "mod.toml").string();
                if (!fs::is_regular_file(f)) continue;
                const std::string text = read(f);
                std::vector<hk::modsettings::Table> tables;
                try {
                    tables = hk::modsettings::parse(text, f);
                } catch (const std::exception &x) {
                    check(false, std::string("parse ") + x.what());
                    continue;
                }
                for (const auto &t : tables) {
                    if (t.kind != "sound") continue;
                    seen++;
                    double db = 0;
                    const bool ok = t.values.size() == 1 && t.values.count("level_db") && !t.is_string.at("level_db") &&
                                    hk::level::db_value(t.values.at("level_db"), db);
                    check(ok, f.substr(games.size() + 1) + ": [sound] level_db " + (ok ? std::to_string(db) + " dB" : "not a level"));
                }
            }
        }
    printf("(%d mods in the games folder with a level of their own)\n", seen);

    printf(failed ? "%d FAILED\n" : "all hold\n", failed);
    return failed ? 1 : 0;
}
