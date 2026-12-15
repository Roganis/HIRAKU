// SPDX-License-Identifier: GPL-3.0-or-later
// The mod API's [[hook]]s and game scripts on the 64-bit PC games (runtime/pc/core.cpp answers for
// the 64-bit loader: x64 registers, hook, game-script, game-memory, game-call, find, store; docs/MODS.md
// "Hooks and game scripts on the 64-bit PC games"), on a made-up game: the x64 registers by name (and
// base = "r12"), `original` required, `pop` refused, rsp never written, a game script with "store", the
// list hiraku-pc writes for the loader (runtime/pc/hooklist.h: offsets, the registers' numbers), and a
// core without the store (an older build) refusing a mod that needs it. Made-up mods and offsets, no game.
//
//   test_mod_pc64hooks <scratch folder>      exit 0 when all hold
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "host/mods.h"
#include "pc/hooklist.h"
#include "shell/core.h"

namespace {

// a 64-bit PC game, as runtime/pc/core.cpp answers for one (hooks in the loader's process)
class Game final : public hk::Core {
public:
    bool store = true;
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
    std::vector<std::string> mod_capabilities() const override {
        std::vector<std::string> c{"fonts", "text-move", "hook", "game-script", "game-memory", "game-call", "find"};
        if (store) c.push_back("store");
        return c;
    }
    std::vector<std::string> mod_registers() const override {
        return {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "rflags"};
    }
    bool mod_memory() const override { return false; }
    bool mod_hook(uint32_t, ModHook, void *, const std::string &, std::string &err) override {
        err = "mod_hook called on a machine whose hooks run elsewhere";
        return false;
    }
    bool mod_hooks_elsewhere() const override { return true; }
    void mod_for(const std::string &, const std::string &) override {}
};
Game g_game;

int failed = 0;
void check(bool ok, const std::string &what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what.c_str());
    failed += !ok;
}

std::string g_root;
std::string mod(const char *name, const std::string &body) {
    const std::string dir = g_root + "/mods/" + name;
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/mod.toml") << body;
    return dir;
}
std::string load(const std::vector<std::string> &dirs) {
    hk::mods::clear();
    std::string err;
    return hk::mods::load(dirs, "test", g_root, err) ? std::string() : (err.empty() ? std::string("(refused, no message)") : err);
}
bool has(const std::string &s, const std::string &part) { return s.find(part) != std::string::npos; }

const char *HEAD = "game = \"test\"\napi = 1\n";

}  // namespace

hk::Core &hk::core() { return g_game; }

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    g_root = argc > 1 ? argv[1] : (fs::temp_directory_path() / "hk-mod-pc64hooks-test").string();
    fs::remove_all(g_root);
    fs::create_directories(g_root + "/user");
    hk::mods::offer("actions");

    // ---- accepted: a game script's call at a call instruction, fixed steps on x64 registers --------
    const std::string dir = mod("last-song", std::string("name = \"Last song\"\n") + HEAD +
                                                 "requires = [\"hook\", \"game-script\", \"game-memory\", \"game-call\", \"store\"]\n"
                                                 "game_script = \"game.lua\"\n"
                                                 "[[hook]]\nat = 0x1234560\noriginal = \"e8 aa bb cc dd\"\ncall = \"on_chosen\"\n"
                                                 "[[hook]]\nat = 0x1234600\noriginal = \"48 89 c8 90 90\"\nset = \"r9\"\nvalue = -1\n"
                                                 "[[hook]]\nat = 0x1234700\noriginal = \"4c 8b 04 24 90\"\nadd = 0x10\nbase = \"r12\"\nsize = 4\nvalue = 2\n"
                                                 "when = \"rsp\"\nmin = 0\n"
                                                 "[[hook]]\nat = 0x1234800\noriginal = \"48 31 c0 90 90\"\nset = \"rax\"\nvalue = 1\nreturn = true\n");
    std::ofstream(dir + "/game.lua") << "function on_chosen(r, at) end\n";
    std::string e = load({dir});
    check(e.empty(), "a 64-bit mod's hooks (x64 registers, base r12, return) and its game script needing the store load" + (e.empty() ? "" : ": " + e));
    const auto specs = hk::mods::hook_specs();
    check(specs.size() == 4 && specs[1].reg == 9 && specs[2].base == 12 && specs[2].when_reg == 4 && specs[3].reg == 0,
          "the registers by their numbers: r9 9, r12 12, rsp 4, rax 0");
    const std::string list = hk::pc::hook_list(specs);
    const std::string want = "01234560 orig=e8aabbccdd do=call fn=on_chosen script=0 mod=Last song\n"
                             "01234600 orig=4889c89090 do=set reg=9 value=-1 script=0 mod=Last song\n"
                             "01234700 orig=4c8b042490 do=add mem=00000010/4 base=12 value=2 when=reg:4 min=0 script=0 mod=Last song\n"
                             "01234800 orig=4831c09090 do=set reg=0 value=1 ret=1 pop=0 script=0 mod=Last song\n";
    check(list == want, "the list for the 64-bit loader (runtime/pc64/hooks.c reads it):\n" + list);
    const auto gs = hk::mods::game_scripts();
    check(gs.size() == 1 && std::find(gs[0].needs.begin(), gs[0].needs.end(), "store") != gs[0].needs.end(),
          "the game script handed over with \"store\" among its needs (the scripts' DLL opens its store by it)");

    // ---- refused, with words a mod's author can act on -------------------------------------------
    e = load({mod("no-original", std::string("name = \"N\"\n") + HEAD + "requires = [\"hook\"]\n[[hook]]\nat = 0x1000\ncount = \"x\"\n")});
    check(has(e, "has its 'original'"), "a 64-bit hook without its original bytes: refused (" + e + ")");
    e = load({mod("popped", std::string("name = \"P\"\n") + HEAD + "requires = [\"hook\"]\n"
                                                                    "[[hook]]\nat = 0x1000\noriginal = \"90\"\nreturn = true\npop = 8\n")});
    check(has(e, "'pop' isn't the 64-bit games'"), "a 64-bit hook's pop: refused (" + e + ")");
    e = load({mod("rsp", std::string("name = \"R\"\n") + HEAD + "requires = [\"hook\"]\n[[hook]]\nat = 0x1000\noriginal = \"90\"\nset = \"rsp\"\nvalue = 0\n")});
    check(has(e, "'rsp' can be read"), "rsp written: refused (" + e + ")");
    e = load({mod("eax", std::string("name = \"E\"\n") + HEAD + "requires = [\"hook\"]\n[[hook]]\nat = 0x1000\noriginal = \"90\"\nset = \"eax\"\nvalue = 0\n")});
    check(has(e, "no register 'eax'") && has(e, "r15"), "a 32-bit register's name in a fixed hook: refused, the machine's listed (" + e + ")");
    e = load({mod("badbase", std::string("name = \"B\"\n") + HEAD + "requires = [\"hook\"]\n"
                                                                     "[[hook]]\nat = 0x1000\noriginal = \"90\"\nset = 4\nbase = \"rflags\"\nvalue = 0\n")});
    check(has(e, "r8-r15"), "base on rflags: refused, the general registers listed (" + e + ")");
    e = load({mod("nostore", std::string("name = \"S\"\n") + HEAD + "requires = [\"store\"]\n")});
    check(e.empty(), "a mod needing the store where the loader has it: loaded" + (e.empty() ? "" : ": " + e));
    g_game.store = false;   // (an older build)
    e = load({mod("nostore", std::string("name = \"S\"\n") + HEAD + "requires = [\"store\"]\n")});
    check(has(e, "this mod needs store"), "a mod needing the store on a build without it: refused (" + e + ")");
    g_game.store = true;
    // the refusal's words hiraku-pc logs for a hook the loader left out
    check(has(hk::pc::hook_refusal(HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_PROGRAM), "isn't the program"), "a hook made for other bytes: its words");
    check(has(hk::pc::hook_refusal(HK_PC_HOOK_REFUSED + HK_PLACE_CALL_MOVE), "returns into the game's code") &&
              has(hk::pc::hook_refusal(HK_PC_HOOK_REFUSED + HK_PLACE_REACH), "2 GB"),
          "a call that can't be moved, an operand out of reach: their words");

    hk::mods::clear();
    fs::remove_all(g_root);
    printf("%s\n", failed ? "test_mod_pc64hooks: FAILED" : "test_mod_pc64hooks: all passed");
    return failed != 0;
}
