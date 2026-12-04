// SPDX-License-Identifier: GPL-3.0-or-later
// The mod API's [[hook]]s on a machine that runs them elsewhere (Core::mod_hooks_elsewhere: the PC
// games, in the game's own process; docs/MODS.md, "The PC games"), on a made-up 32-bit PC game:
// the x86 registers by name, `original`, esp read but never written, a call refused (not yet), the
// hooks kept in the mods' order for the core to hand over (mods::hook_specs) and the list it writes
// (runtime/pc/hooklist.h), an operand that follows a setting moved by an action, counts told back
// from the game's process, a machine without hooks (the 64-bit loader's) refusing them, and the
// words for each refusal. Made-up mods and addresses, no game.
//
//   test_mod_pchooks <scratch folder> [tests/mods/sample-game-script]      exit 0 when all hold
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

// a 32-bit PC game, as runtime/pc/core.cpp answers for one (hooks in its process)
class Game final : public hk::Core {
public:
    bool hooks = true, elsewhere = true;
    std::string told_game;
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
        return hooks ? std::vector<std::string>{"hook", "game-script", "game-memory", "game-call", "find"} : std::vector<std::string>{};
    }
    std::vector<std::string> mod_registers() const override { return {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "eflags"}; }
    bool mod_memory() const override { return false; }
    bool mod_hook(uint32_t, ModHook, void *, const std::string &, std::string &err) override {
        err = "mod_hook called on a machine whose hooks run elsewhere";
        return false;
    }
    bool mod_hooks_elsewhere() const override { return elsewhere; }
    void mod_for(const std::string &, const std::string &game) override { told_game = game; }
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
uint64_t counter(const std::string &name) {
    for (auto &[n, v] : hk::mods::counters())
        if (n == name) return v;
    return ~0ull;
}

const char *HEAD = "game = \"test\"\napi = 1\n";

}  // namespace

hk::Core &hk::core() { return g_game; }

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    g_root = argc > 1 ? argv[1] : (fs::temp_directory_path() / "hk-mod-pchooks-test").string();
    fs::remove_all(g_root);
    fs::create_directories(g_root + "/user");
    hk::mods::offer("actions");
    hk::mods::offer("draw");

    // ---- accepted: x86 registers, memory, original, a setting's value, when, count --------------
    const std::string first = mod("first", std::string("name = \"First\"\n") + HEAD +
                                               "requires = [\"hook\", \"settings\", \"actions\"]\n"
                                               "[[setting]]\nname = \"offset\"\nmin = -100\nmax = 100\ndefault = 10\nstep = 5\n"
                                               "[[action]]\nname = \"later\"\nbinding = \"key:Keypad 8\"\nsetting = \"offset\"\ndo = \"up\"\n"
                                               "[[hook]]          # the judgement's time in esi, later by the setting\n"
                                               "at = 0x10012340\noriginal = \"8b 45 08 89 c1\"\nadd = \"esi\"\nvalue = \"setting:offset\"\nscale = 2\n"
                                               "[[hook]]\nat = 0x10023450\nset = \"eflags\"\nvalue = 0x40\nwhen = \"eax\"\nmin = 0\nmax = 0\n"
                                               "[[hook]]\nat = 0x10034560\nset = 0x10002000\nsize = 2\nvalue = -3\n"
                                               "[[hook]]\nat = 0x10034560\ncount = \"demo\"\nwhen = 0x10003000\nwhen_size = 1\nmin = 1\n"
                                               "[[hook]]\nat = 0x10045670\nsub = \"ecx\"\nvalue = 7\nwhen = \"esp\"\nmax = 0x7fffffff\n");
    const std::string second = mod("second", std::string("name = \"Second\"\n") + HEAD + "requires = [\"hook\"]\n"
                                                 "[[hook]]\nat = 0x10034560\ncount = \"demo\"\n");
    std::string e = load({first, second});
    check(e.empty(), "a mod's hooks with x86 registers, memory, original, a setting and conditions load" + (e.empty() ? "" : ": " + e));
    check(g_game.told_game == "test", "the core told which game first (mod_for)");
    const auto specs = hk::mods::hook_specs();
    check(specs.size() == 6, "six hooks kept for the core to hand over (" + std::to_string(specs.size()) + ")");
    using Op = hk::mods::HookSpec::Op;
    if (specs.size() == 6) {
        const auto &a = specs[0];
        check(a.at == 0x10012340 && a.op == Op::add && a.reg == 6 && a.follows && a.original == std::vector<uint8_t>{0x8b, 0x45, 0x08, 0x89, 0xc1},
              "add esi by a setting, its original bytes");
        check(specs[1].op == Op::set && specs[1].reg == 8 && specs[1].value == 0x40 && specs[1].when && specs[1].when_reg == 0 && specs[1].min == 0 &&
                  specs[1].max == 0,
              "set eflags while eax is 0");
        check(specs[2].reg == -1 && specs[2].address == 0x10002000 && specs[2].size == 2 && specs[2].value == -3, "set 2 bytes of memory to -3");
        check(specs[3].op == Op::count && specs[3].when_reg == -1 && specs[3].when_address == 0x10003000 && specs[3].when_size == 1 &&
                  specs[3].min == 1 && specs[3].max == INT64_MAX,
              "a count while a byte of memory is 1 or more");
        check(specs[4].op == Op::sub && specs[4].when_reg == 4, "esp read in a when");
        check(specs[5].mod == "Second" && specs[5].at == 0x10034560, "the second mod's hook after the first's");
        check(has(specs[0].where, "mod.toml:"), "each with its place in mod.toml for messages");
    }
    // the operand that follows its setting: 10 x 2 at start, moved by the action's step
    check(hk::mods::hook_operand(0) == 20 && hk::mods::hook_operand(2) == -3, "operands: the setting's 10 times 2; a number's -3");
    hk::mods::action(0, true);
    check(hk::mods::hook_operand(0) == 30, "an action moves the setting: the operand follows (15 x 2 = 30)");
    // the list hiraku-pc writes for the game's process
    const std::string list = hk::pc::hook_list(specs);
    const std::string want = "10012340 orig=8b450889c1 do=add reg=6 value=30 follow=1 mod=First\n"
                             "10023450 do=set reg=8 value=64 when=reg:0 min=0 max=0 mod=First\n"
                             "10034560 do=set mem=10002000/2 value=-3 mod=First\n"
                             "10034560 do=count when=mem:10003000/1 min=1 counter=demo mod=First\n"
                             "10045670 do=sub reg=1 value=7 when=reg:4 max=2147483647 mod=First\n"
                             "10034560 do=count counter=demo mod=Second\n";
    check(list == want, "the list for the game's process:\n" + list);
    // counts told back from the game's process: two hooks of one counter, only what's new
    hk::mods::hook_counted(3, 5);
    hk::mods::hook_counted(5, 2);
    hk::mods::hook_counted(3, 5);
    hk::mods::hook_counted(3, 8);
    check(counter("first/demo") == 8 && counter("second/demo") == 2, "counts from the game's process: each mod's own, what's new added");

    // ---- stage B: skip, return, base, a game script's calls -------------------------------------
    {
        const std::string dir = mod("scripted", std::string("name = \"Scripted\"\n") + HEAD +
                                                    "requires = [\"hook\", \"game-script\", \"game-memory\", \"game-call\", \"settings\"]\n"
                                                    "game_script = \"game.lua\"\n"
                                                    "[[setting]]\nname = \"speed\"\nmin = 1\nmax = 9\ndefault = 3\n"
                                                    "[[hook]]\nat = 0x10050000\ncall = \"on_result\"\noriginal = \"84 c0\"\n"
                                                    "[[hook]]\nat = 0x10050100\nskip_to = 0x10050180\nwhen = \"eax\"\nmin = 1\n"
                                                    "[[hook]]\nat = 0x10050200\nset = \"eax\"\nvalue = 1\nreturn = true\npop = 8\n"
                                                    "[[hook]]\nat = 0x10050300\nset = 2\nbase = \"eax\"\nsize = 1\nvalue = 3\n"
                                                    "[[hook]]\nat = 0x10050400\ncount = \"seen\"\nwhen = 0x18\nwhen_base = \"esi\"\nwhen_size = 2\nmin = 0x101\nmax = 0x101\n"
                                                    "[[hook]]\nat = 0x10050500\nreturn = true\n");
        std::ofstream(dir + "/game.lua") << "function on_result(r, at) end\n";
        e = load({dir});
        check(e.empty(), "a game script, its call, skip_to, return with pop, base, when_base, a hook that only returns: loaded" + (e.empty() ? "" : ": " + e));
        const auto gs = hk::mods::game_scripts();
        check(gs.size() == 1 && gs[0].mod == "Scripted" && gs[0].folder == "scripted" && has(gs[0].file, "game.lua") &&
                  std::find(gs[0].needs.begin(), gs[0].needs.end(), "game-call") != gs[0].needs.end(),
              "the game script handed over with its mod's folder and requires");
        const auto sp = hk::mods::hook_specs();
        const std::string l = hk::pc::hook_list(sp);
        const std::string w = "10050000 orig=84c0 do=call fn=on_result script=0 mod=Scripted\n"
                              "10050100 do=none when=reg:0 min=1 skip=10050180 script=0 mod=Scripted\n"
                              "10050200 do=set reg=0 value=1 ret=1 pop=8 script=0 mod=Scripted\n"
                              "10050300 do=set mem=00000002/1 base=0 value=3 script=0 mod=Scripted\n"
                              "10050400 do=count when=mem:00000018/2 when_base=6 min=257 max=257 script=0 counter=seen mod=Scripted\n"
                              "10050500 do=none ret=1 pop=0 script=0 mod=Scripted\n";
        check(l == w, "their list for the game's process:\n" + l);
        const std::string sl = hk::pc::game_script_list(gs, [](const std::string &f) { return "W:" + f.substr(f.rfind('/') + 1); });
        check(sl == "0\tscripted\tScripted\tW:game.lua\thook,game-script,game-memory,game-call,settings\n", "the game scripts' list: " + sl);
        const std::string nogs = mod("nogs", std::string("name = \"N\"\n") + HEAD + "requires = [\"hook\"]\ngame_script = \"game.lua\"\n");
        std::ofstream(nogs + "/game.lua") << "\n";
        e = load({nogs});
        check(has(e, "doesn't list \"game-script\""), "a game script not in requires: refused (" + e + ")");
        e = load({mod("nofile", std::string("name = \"N\"\n") + HEAD + "requires = [\"game-script\"]\ngame_script = \"none.lua\"\n")});
        check(has(e, "not found"), "a game script's file missing: refused (" + e + ")");
        g_game.hooks = false;   // (the 64-bit PC games: neither)
        e = load({dir});
        check(has(e, "this mod needs") && has(e, "game-script"), "game scripts where the core has none: refused (" + e + ")");
        g_game.hooks = true;
    }

    // ---- stage C: [[find]], value patches, actions calling the game script, the gaps ---------------
    {
        const std::string dir = mod("found", std::string("name = \"Found\"\n") + HEAD +
                                                 "requires = [\"hook\", \"find\", \"settings\", \"actions\", \"game-script\"]\n"
                                                 "game_script = \"game.lua\"\n"
                                                 "[[setting]]\nname = \"offset\"\nmin = -50\nmax = 50\ndefault = 5\n"
                                                 "[[setting]]\nname = \"retire\"\nmin = 0\nmax = 1\ndefault = 0\n"
                                                 "[[action]]\nname = \"leave\"\nbinding = \"key:Keypad 9\"\ncall = \"on_leave\"\n"
                                                 "[[action]]\nname = \"hold\"\nbinding = \"key:Keypad 8\"\nsetting = \"retire\"\ndo = \"hold\"\n"
                                                 "[[find]]\nname = \"loop\"\npattern = \"55 8b ec 83 e4 f8 ?? 83\"\n"
                                                 "[[find]]\nname = \"pressed\"\npattern = \"53 32 db e8\"\noffset = 3\nread = \"call\"\nnth = 2\n"
                                                 "[[find]]\nname = \"base\"\npattern = \"8b 34 fd ?? ?? ?? ?? c6\"\noffset = -3\nfrom = 0x10001000\nto = 0x10200000\n"
                                                 "[[patch]]\naddress = \"find:base\"\noriginal = \"00000000\"\nvalue = \"setting:offset\"\nscale = -1\n"
                                                 "[[hook]]\nat = \"find:loop\"\nset = \"eax\"\nvalue = 1\nreturn = true\nwhen = \"setting:retire\"\nmin = 1\n"
                                                 "[[hook]]\nat = 0x10060000\nskip_to = \"find:pressed\"\n");
        std::ofstream(dir + "/game.lua") << "function on_leave(down) end\n";
        e = load({dir});
        check(e.empty(), "[[find]]s, a value patch at a find, a hook at one, skip_to one, call and hold actions: loaded" + (e.empty() ? "" : ": " + e));
        const auto fs = hk::mods::find_specs();
        check(fs.size() == 3 && fs[0].name == "loop" && fs[0].mask[6] == 0 && fs[1].read == 1 && fs[1].nth == 2 && fs[1].offset == 3 &&
                  fs[2].offset == -3 && fs[2].from == 0x10001000 && fs[0].folder == "found",
              "the finds handed over: patterns with ??, read, nth, offset, from and to");
        const std::string fl = hk::pc::find_list(fs);
        check(fl.find("0\tloop\t55 8b ec 83 e4 f8 ?? 83\t0\t0\t0\t00000000\t00000000\tfound\tFound\n") == 0 && has(fl, "\t-3\t0\t0\t10001000\t10200000\t"),
              "the finds' list:\n" + fl);
        const auto mp = hk::mods::memory_patches();
        check(mp.size() == 1 && mp[0].find == 2 && mp[0].value >= 0 && hk::mods::patch_value(mp[0].value) == -5, "the value patch: at find 2, its value -5 (5 x -1)");
        const auto sp = hk::mods::hook_specs();
        const std::string l = hk::pc::hook_list(sp);
        check(l == "@0 do=set reg=0 value=1 when=set min=1 ret=1 pop=0 script=0 mod=Found\n10060000 do=none skip=@1 script=0 mod=Found\n",
              "the hooks' list: @0, when=set, skip=@1:\n" + l);
        check(hk::mods::hook_when_value(0) == 0, "when = \"setting:retire\": its value 0");
        hk::mods::action(1, true);
        check(hk::mods::hook_when_value(0) == 1, "... held (do = \"hold\"): 1");
        hk::mods::action(1, false);
        hk::mods::action(0, true);
        hk::mods::action(0, true, true);   // (held: once)
        hk::mods::action(0, false);
        const auto calls = hk::mods::take_action_calls();
        check(calls.size() == 2 && calls[0].fn == "on_leave" && calls[0].down && !calls[1].down && calls[0].script == 0 && hk::mods::take_action_calls().empty(),
              "an action's call: pressed and let go, for the game script (the repeat left out)");
        auto one_c = [&](const char *name, const std::string &body) {
            return load({mod(name, std::string("name = \"C\"\n") + HEAD + "requires = [\"hook\", \"find\", \"settings\", \"game-script\", \"actions\"]\n" + body)});
        };
        e = one_c("nofind", "[[hook]]\nat = \"find:nothing\"\ncount = \"n\"\n");
        check(has(e, "no [[find]] 'nothing'"), "a find the mod hasn't: refused (" + e + ")");
        e = one_c("badpat", "[[find]]\nname = \"x\"\npattern = \"?? 8b ec 83\"\n");
        check(has(e, "first one known"), "a pattern starting with ??: refused (" + e + ")");
        e = one_c("short", "[[find]]\nname = \"x\"\npattern = \"8b ?? ?? ec\"\n");
        check(has(e, "at least 4 known bytes"), "a pattern with fewer than 4 known bytes: refused (" + e + ")");
        e = one_c("valrep", "[[setting]]\nname = \"s\"\nmin = 0\nmax = 9\ndefault = 0\n[[patch]]\naddress = 0x10001000\noriginal = \"00\"\nreplace = \"01\"\nvalue = \"setting:s\"\nsize = 1\n");
        check(has(e, "takes the place of 'replace'"), "a value patch with replace: refused (" + e + ")");
        e = one_c("valsize", "[[setting]]\nname = \"s\"\nmin = 0\nmax = 9\ndefault = 0\n[[patch]]\naddress = 0x10001000\noriginal = \"0000\"\nvalue = \"setting:s\"\nsize = 4\n");
        check(has(e, "as many bytes as its 'size'"), "a value patch whose original isn't its size: refused (" + e + ")");
        e = one_c("callnogs", "[[action]]\nname = \"a\"\nbinding = \"key:Keypad 1\"\ncall = \"f\"\n");
        check(has(e, "has no game_script"), "an action's call without a game script: refused (" + e + ")");
        e = one_c("callset", "[[setting]]\nname = \"s\"\nmin = 0\nmax = 1\ndefault = 0\n[[action]]\nname = \"a\"\nbinding = \"key:Keypad 1\"\ncall = \"f\"\nsetting = \"s\"\n");
        check(has(e, "no 'do' or 'setting'"), "an action's call with a setting: refused (" + e + ")");
        // the gaps: two mods' patches over the same bytes
        const std::string a = mod("gap-a", std::string("name = \"A\"\n") + HEAD + "[[patch]]\naddress = 0x10001000\noriginal = \"0102\"\nreplace = \"0304\"\n");
        const std::string b = mod("gap-b", std::string("name = \"B\"\n") + HEAD + "[[patch]]\naddress = 0x10001001\noriginal = \"02\"\nreplace = \"05\"\n");
        e = load({a, b});
        check(e.empty() && hk::mods::memory_patches().size() == 2, "two mods' patches with original over the same bytes: both kept (the first goes in where both fit; a warning)");
        const std::string r = mod("gap-r", std::string("name = \"R\"\n") + HEAD + "[[rate]]\nhz = 120\n[[patch]]\naddress = 0x10001001\noriginal = \"02\"\nreplace = \"06\"\nbetween_ticks = true\n");
        e = load({a, r});
        check(e.empty() && hk::mods::memory_patches().size() == 1 && hk::mods::rate_patches().empty(),
              "a [[rate]]'s between_ticks patch over another mod's before it: left out");
        e = load({r, a});
        check(e.empty() && hk::mods::memory_patches().empty() && hk::mods::rate_patches().size() == 1,
              "... and a mod's patch over a rate patch before it: left out");
    }

    // the sample in tests/mods/sample-game-script loads as it is
    if (argc > 2) {
        e = load({argv[2]});
        const auto sp = hk::mods::hook_specs();
        const auto mp = hk::mods::memory_patches();
        check(e.empty() && sp.size() == 4 && hk::mods::game_scripts().size() == 1 && sp[2].ret && sp[2].find_at == 0 && sp[2].when_setting &&
                  sp[1].base == 0 && sp[3].fn == "on_result" && hk::mods::find_specs().size() == 1 && mp.size() == 1 && mp[0].value >= 0,
              "the sample game script mod loads: 4 hooks (one at a find, on a held key), a game script, a value patch" + (e.empty() ? "" : ": " + e));
    }

    // ---- refused ----------------------------------------------------------------------------------
    auto one = [&](const char *name, const std::string &hook) {
        return load({mod(name, std::string("name = \"X\"\n") + HEAD + "requires = [\"hook\", \"script\", \"game-script\"]\n[[hook]]\nat = 0x10001000\n" + hook)});
    };
    e = one("esp", "set = \"esp\"\nvalue = 0\n");
    check(has(e, "'esp' can be read") && has(e, "mod.toml:"), "esp written: refused (" + e + ")");
    e = one("r3", "set = \"r3\"\nvalue = 0\n");
    check(has(e, "no register 'r3'") && has(e, "eax ecx edx ebx esp ebp esi edi eflags"), "a register x86 hasn't: refused, naming them (" + e + ")");
    e = one("call", "call = \"on_hit\"\n");
    check(has(e, "has no game_script"), "a hook's call without a game script: refused (" + e + ")");
    e = one("skipret", "skip_to = 0x10001100\nreturn = true\n");
    check(has(e, "skips (skip_to) or returns (return), not both"), "skip and return together: refused (" + e + ")");
    e = one("pop", "set = \"eax\"\nvalue = 1\nreturn = true\npop = 6\n");
    check(has(e, "a multiple of 4"), "pop not a multiple of 4: refused (" + e + ")");
    e = one("popalone", "count = \"n\"\npop = 4\n");
    check(has(e, "'pop' goes with 'return'"), "pop without return: refused (" + e + ")");
    e = one("basereg", "set = \"eax\"\nvalue = 1\nbase = \"esi\"\n");
    check(has(e, "'base' goes with memory"), "base with a register target: refused (" + e + ")");
    e = one("basebad", "set = 8\nvalue = 1\nbase = \"eflags\"\n");
    check(has(e, "is a general register"), "base not a general register: refused (" + e + ")");
    e = one("nothing", "when = \"eax\"\nmin = 1\n");
    check(has(e, "a hook does one thing"), "a hook doing nothing at all: refused (" + e + ")");
    e = one("callskip", "call = \"f\"\nskip_to = 0x10001100\n");
    check(has(e, "hk.skip"), "a call with skip_to: refused (it skips by hk.skip) (" + e + ")");
    e = one("orig-odd", "count = \"n\"\noriginal = \"8b3\"\n");
    check(has(e, "odd number of hex digits"), "original: hex (" + e + ")");
    g_game.elsewhere = false;
    e = one("orig-here", "count = \"n\"\noriginal = \"8b\"\n");
    check(has(e, "'original' is for hooks over the program's own code"), "original on a machine whose hooks don't move code: refused (" + e + ")");
    e = one("skip-here", "skip_to = 0x10001100\n");
    check(has(e, "are the PC games' hooks'"), "skip_to on a machine whose hooks don't move code: refused (" + e + ")");
    g_game.elsewhere = true;
    g_game.hooks = false;   // (the 64-bit PC games' loader: no hooks yet)
    e = one("nohooks", "count = \"n\"\n");
    check(has(e, "this mod needs hook") && has(e, "has none"), "a machine without hooks: refused (" + e + ")");
    g_game.hooks = true;

    // ---- the game's side's answers in words -------------------------------------------------------
    check(hk::pc::hook_refusal(HK_PC_HOOK_IN).empty(), "in place: nothing to say");
    check(has(hk::pc::hook_refusal(HK_PC_HOOK_REFUSED + HK_PLACE_BRANCH_IN), "lands inside"), "a branch into its bytes, in words");
    check(has(hk::pc::hook_refusal(HK_PC_HOOK_REFUSED + HK_PLACE_OVERLAP_PATCH), "[[patch]]"), "a patch over its bytes, in words");
    check(has(hk::pc::hook_refusal(HK_PC_HOOK_WAITING), "original bytes"), "waiting for its bytes, in words");
    check(has(hk::pc::hook_refusal(HK_PC_HOOK_REFUSED + HK_PC_HOOK_WHY_MEMORY), "memory"), "its memory, in words");
    // --mod-api on such a machine
    const std::string api = hk::mods::api_text(g_root, "test");
    check(has(api, "registers: eax ecx edx ebx esp ebp esi edi eflags") && has(api, "memory: little-endian") && has(api, " hook"),
          "--mod-api: the x86 registers, little-endian, hook");

    printf(failed ? "FAILED\n" : "all ok\n");
    return failed != 0;
}
