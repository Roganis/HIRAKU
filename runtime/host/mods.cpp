// SPDX-License-Identifier: GPL-3.0-or-later
#include "host/mods.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <set>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#else
#include <iconv.h>
#include <unistd.h>
#endif

#include "host/messages.h"
#include "host/modscript.h"
#include "host/modsettings.h"
#include "host/png.h"
#include "host/pythondisk.h"
#include "host/ratestep.h"
#include "shell/core.h"
#include "shell/kvfile.h"
#include "shell/level.h"
#include "shell/overlay.h"
#include "shell/saves.h"
#include "shell/sha1.h"
#include "shell/sys.h"
#include "lang/lang.h"
#include "shell/userdir.h"
#include "shell/wordcond.h"

namespace hk::mods {

namespace {

// ---- mod.toml: the TOML a mod needs (docs/MODS.md): host/modsettings.h, shared with the launcher
using modsettings::Table;
using modsettings::parse;

struct Setting;
struct Patch {
    std::string mod;
    uint32_t address = 0;
    std::string module;   // the PC games' (a module of the program's, address an offset in it): not frame()'s
    std::vector<uint8_t> original, replace;
    // empty: every byte of 'original' carried; else one a byte, 1 carried and 0 not (a `??`: not
    // compared, and its byte, once the patch went in, the one read there: original's, kept)
    std::vector<uint8_t> mask;
    bool kept = false;   // (a mask's bytes read in as the patch went in: the original can go back)
    bool once = false, done = false, logged = false;
    bool under = false;   // left out: written every frame (no 'original') where a mod before it in the list patches
    bool while_rate = false;   // in place only while a [[rate]] is on; the original bytes otherwise
    // ... and then only on the frames between the cabinet's ticks: an increment made 0 there keeps
    // the cabinet's pace at any rate (pop'n music 14's objects' frame counters)
    bool between_ticks = false;
    // a float that holds one cabinet frame's time (a step a picture: the PC pop'n's animation time):
    // while the rate is on, the original times the cabinet's rate over the rate's (`replace` made so)
    bool per_picture = false;
    bool fits = false;   // its 'original' (or its 'replace') seen at its address: the program is the one it was made for
    // value = "setting:NAME": its bytes the setting's value times scale, vsize bytes in the machine's
    // order, made again as the setting moves (value: its number, patch_value())
    std::string value_name;
    Setting *value_setting = nullptr;
    double scale = 1;
    int vsize = 0, value = -1;
    std::string find_name;   // address = "find:NAME" (the PC games): find, its [[find]]'s number
    int find = -1;
};

// [[text]]: a string of the game's, found where it is (MemoryPatches once found)
struct Text {
    TextPatch t;
    bool done = false;
    uint64_t look_at = 0;   // the frame to look for it again (emulated cores: once a second)
};

// A mod's UTF-8 in the game's Shift-JIS (Windows' code page 932, as Konami's tools wrote it);
// plain ASCII as it is. false: a character Shift-JIS hasn't
bool to_sjis(const std::string &utf8, std::vector<uint8_t> &out) {
    out.clear();
    if (std::all_of(utf8.begin(), utf8.end(), [](char c) { return (unsigned char)c < 0x80; })) {
        out.assign(utf8.begin(), utf8.end());
        return true;
    }
#ifdef _WIN32
    const int nw = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (nw <= 0) return false;
    std::wstring w((size_t)nw, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), w.data(), nw);
    BOOL lost = FALSE;
    const int n = WideCharToMultiByte(932, 0, w.data(), nw, nullptr, 0, nullptr, &lost);
    if (n <= 0 || lost) return false;
    out.resize((size_t)n);
    WideCharToMultiByte(932, 0, w.data(), nw, (char *)out.data(), n, nullptr, nullptr);
    return true;
#else
    iconv_t cd = iconv_open("CP932", "UTF-8");
    if (cd == (iconv_t)-1) return false;
    std::string in = utf8;
    out.resize(in.size() * 2 + 4);
    char *ip = in.data(), *op = (char *)out.data();
    size_t il = in.size(), ol = out.size();
    const size_t r = iconv(cd, &ip, &il, &op, &ol);
    iconv_close(cd);
    if (r == (size_t)-1 || il) return false;
    out.resize(out.size() - ol);
    return true;
#endif
}

std::vector<std::pair<size_t, FontFallback>> g_fonts;   // the mods' [[font]]s, by their mod's place in the list

// [[rate]]: the machine's vsync at hz while a word of the game's memory changes from frame to
// frame (pop'n music 14's song clock: the notes are drawn from it, so they move smoothly); hz 0:
// the display's refresh rate
struct Rate {
    std::string mod;
    double hz = 0, now = 0;   // as asked; as set
    int times = 0;            // hz = "x2"...: that many times the machine's own rate (as it is: a PC IIDX's display type)
    WordCondition when;       // while_changing, while_equal (shell/wordcond.h)
    bool on = false, refused = false;
    int div = 1;           // the rate asked over this: a PC that can't keep it (host/ratestep.h)
    int chart_times = 0;  // chart_times: the game's chart files read with their times this many times (a PC IIDX's)
};

constexpr double kDisplayFallbackHz = 119.88;   // hz = "display" with no window, or not known
double g_display_hz = 0;
// Whether the coming frame ends a cabinet frame's worth of time (1/59.94 s): between_ticks
// patches are out then. Kept by frame() while a rate is on; always so otherwise
double g_owed = 0;
bool g_tick = true;

struct Mod {
    std::string dir, name, version;
    std::vector<std::string> folders, chosen;   // its [[files]] folders (paths in it); those laid this run, in order
    std::string says;   // the sentence of its description that names a program ("For the program JAD."), for the log
};

// A mod that changes the game's rate ([[rate]], patches tied to one) is made for one program, and
// half of it is worse than none: a PC IIDX's charts read in half frames by a game its patches
// didn't reach, left at its own rate, play at half speed. Such a mod goes in whole or not at all:
// its patches, its [[rate]] and its chart_times wait until each of its patches with an 'original'
// has been seen fitting (those bytes, or its 'replace', at its address) at least once - a packed
// program unpacks, a module loads, later. Seen by frame() in the machine's memory, or told by the
// core whose game runs as a program of its own (patch_fits; its DLL waits the same way, by group).
// When they haven't all been seen once the game has shown kGateSeconds of pictures, the log says
// so, once (and again if they come after all)
struct Gate {
    int group = 0;        // its number for the PC games' DLL (memory_patches)
    bool whole = false;   // all its patches seen fitting: in use
    bool said = false;    // the log told it wasn't
};
constexpr double kGateSeconds = 60;
std::map<std::string, Gate> g_gates;   // by the mod's name
uint64_t g_shown = 0;                  // frames with a picture of their own since load (frame_repeated: not)
std::string g_root, g_game;            // load()'s (the program's name for the log: Core::mod_program_file)

// The sentence of a mod's description that names a program ("... For the program JAD. ..."): what
// the mod itself says it was made for, free text, quoted as it is; empty when none does
std::string program_sentence(const std::string &d) {
    std::string low = d;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    const size_t at = low.find("program");
    if (at == std::string::npos) return {};
    const size_t from = d.rfind(". ", at), to = d.find(". ", at);
    std::string s = d.substr(from == std::string::npos ? 0 : from + 2, to == std::string::npos ? std::string::npos : to + 1 - (from == std::string::npos ? 0 : from + 2));
    while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
    return s.size() > 160 ? s.substr(0, 157) + "..." : s;
}

std::vector<Patch> g_patches;
std::vector<Text> g_texts;
std::vector<Rate> g_rates;
std::vector<Mod> g_mods;
std::vector<SoundLevel> g_sound_levels;   // the mods' [sound] level_db, as laid on (the last laid wins)
std::map<std::string, std::string> g_folder_files;   // a folder medium's file -> the mod's (folder_files())
// the files a mod adds to the folder medium "data" (added_files()): its path there in lower case ->
// (that path, the mod's file); one entry for two mods' spellings of one path, the first mod's
std::map<std::string, std::pair<std::string, std::string>> g_added_files;

// ---- the mod API's state (docs/MODS.md, "Hooks, settings and actions") ----------------------
struct Setting {
    std::string mod, folder, name, label;   // the mod's name, its folder's name; the setting's
    int64_t min = 0, max = 0, dflt = 0, step = 1;
    std::vector<std::string> choices;       // its values' names (0..n-1), if it has them
    bool chooses = false;                   // a `when` of its mod's names it: the files and patches chosen at start
    std::atomic<int64_t> value{0};          // (hooks read it on the machine's thread, actions set it)
    // kind = "text": its line of text (set at load, from the settings file or --mod-setting; never
    // changed while the game runs), not `value`
    bool text = false;
    std::string text_value, text_dflt, chars;
    int64_t max_length = 0;
};
struct Action {
    std::string mod, folder, name, label, binding;
    Setting *setting = nullptr;
    enum class Do { up, down, toggle, hold, call } what = Do::up;
    bool notify = true;   // false (notify = false, "quiet"): no box over the game, but for what the mod can't show
    std::string call;     // do = call: the game script's function (call = "...")
    int script = -1;      // ... its mod's game script
};
struct Counter {
    std::string mod, folder, name;
    std::atomic<uint64_t> n{0};
};
// where a hook reads or writes: a register (by the core's numbering) or `size` bytes of RAM
struct Place {
    int reg = -1;
    uint32_t addr = 0;
    int size = 4;
};
struct Hook {
    std::string mod, where;
    uint32_t at = 0;
    enum class Op { set, add, sub, count, call, none } op = Op::set;
    Place target;
    int64_t imm = 0;
    Setting *setting = nullptr;   // the operand: a setting's value, else imm
    double scale = 1;
    bool when = false;            // only while `when_at` is in [min, max] (signed)
    Place when_at;
    int64_t min = INT64_MIN, max = INT64_MAX;
    Counter *counter = nullptr;
    int script = -1, ref = 0;     // call: the mod's script's function (host/modscript.h)
    bool missed = false;          // its RAM wasn't there once (said once)
    std::vector<uint8_t> original;   // (hooks that run elsewhere, the PC games': the bytes it expects at `at`)
    uint64_t away_runs = 0;       // ... a count's runs as last told (hook_counted)
    uint32_t skip_to = 0;         // ... go on there after the step (0: no)
    bool ret = false;             // ... return from the function after it
    uint32_t pop = 0;             // ... (bytes of arguments)
    int base = -1, when_base = -1;   // ... memory at a register plus the address
    std::string fn, count_name;   // ... a call's function (the game script's); a count's name
    int game_script = -1;         // ... its mod's game script (game_scripts())
    std::string find_at, find_skip;   // ... `at` / `skip_to` a [[find]]'s (by name, then its number)
    int find_at_id = -1, find_skip_id = -1;
    Setting *when_setting = nullptr;  // when = "setting:NAME": that setting's value from min to max
};
// (deques: hooks and actions point into them, and the core holds the hooks)
std::deque<Setting> g_settings;
std::deque<Action> g_actions;
std::deque<Counter> g_counters;
std::deque<Hook> g_hooks;
std::deque<Hook> g_away;   // the hooks a core runs elsewhere (Core::mod_hooks_elsewhere), in the order they run
std::vector<GameScript> g_game_scripts;   // the mods' game scripts (game_script = "...")
std::vector<FindSpec> g_finds;            // [[find]]s (the PC games), in the order read
std::vector<std::pair<Setting *, double>> g_values;   // value patches: their setting and scale (patch_value)
std::vector<ActionCall> g_action_calls;   // [[action]] call = "...": pressed and let go, for the core to take
std::mutex g_action_calls_lock;
std::vector<std::string> g_offered;                       // offer(): the shell's own capabilities
std::vector<std::pair<std::string, std::string>> g_overrides;   // --mod-setting: name (or folder/name), value
std::string g_hand_over;                                  // the program to hand the run to (hand_over())
bool g_big_endian = false;                                // core().mem()'s byte order (cached at load)
std::string g_settings_dir;                               // <user data>/mod-settings/<game>
std::set<std::string> g_asked;                            // what the loaded mods' requires list (asked())
std::vector<std::pair<std::string, std::string>> g_listen;
std::vector<std::pair<int, std::string>> g_local;   // the local sources asked for: port, token   // the message sources the mods asked for: source, channel

uint32_t read_place(const Place &p, const uint32_t *regs, Hook &h, bool &ok) {
    ok = true;
    if (p.reg >= 0) return regs[p.reg];
    const uint8_t *m = core().mem(p.addr, (uint32_t)p.size);
    if (!m) {
        if (!h.missed) fprintf(stderr, "mods: %s: a hook's memory at 0x%08x isn't there (%s)\n", h.mod.c_str(), p.addr, h.where.c_str());
        h.missed = true;
        ok = false;
        return 0;
    }
    uint32_t v = 0;
    for (int i = 0; i < p.size; i++) v |= (uint32_t)m[i] << (8 * (g_big_endian ? p.size - 1 - i : i));
    return v;
}
int64_t signed_of(uint32_t v, int size) {
    return size == 1 ? (int64_t)(int8_t)v : size == 2 ? (int64_t)(int16_t)v : (int64_t)(int32_t)v;
}

// A [[hook]], run before its instruction (Core::mod_hook)
void run_hook(void *ctx, uint32_t *regs) {
    Hook &h = *static_cast<Hook *>(ctx);
    bool ok;
    if (h.when && h.when_setting) {
        const int64_t v = h.when_setting->value.load(std::memory_order_relaxed);
        if (v < h.min || v > h.max) return;
    } else if (h.when) {
        const int64_t v = signed_of(read_place(h.when_at, regs, h, ok), h.when_at.reg >= 0 ? 4 : h.when_at.size);
        if (!ok || v < h.min || v > h.max) return;
    }
    if (h.op == Hook::Op::count) {
        h.counter->n.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (h.op == Hook::Op::call) {
        modscript::call_hook(h.script, h.ref, regs, h.at);
        return;
    }
    int64_t operand = h.setting ? h.setting->value.load(std::memory_order_relaxed) : h.imm;
    if (h.scale != 1) operand = std::llround((double)operand * h.scale);
    const uint32_t now = read_place(h.target, regs, h, ok);
    if (!ok) return;
    const uint32_t v = h.op == Hook::Op::set ? (uint32_t)operand : h.op == Hook::Op::add ? now + (uint32_t)operand : now - (uint32_t)operand;
    if (h.target.reg >= 0) {
        regs[h.target.reg] = v;
        return;
    }
    auto *m = const_cast<uint8_t *>(core().mem(h.target.addr, (uint32_t)h.target.size));
    for (int i = 0; i < h.target.size; i++) m[i] = (uint8_t)(v >> (8 * (g_big_endian ? h.target.size - 1 - i : i)));
}

// a mod's settings file: <user data>/mod-settings/<game>/<the mod's folder's name>.txt, key=value
// lines (shell/kvfile.h): each setting's value, each action's binding as action.<name>
// A mod for every game (game = "*", docs/MODS.md "Mods for every game") keeps its settings once for
// all games: <user data>/mod-settings/all/<folder>.txt
std::string g_all_settings_dir;
std::set<std::string> g_any_game;   // the folders of the mods for every game loaded
std::string settings_dir_of(const std::string &folder) { return g_any_game.count(folder) ? g_all_settings_dir : g_settings_dir; }
std::string settings_file(const std::string &folder) { return settings_dir_of(folder) + "/" + folder + ".txt"; }

void save_settings(const std::string &folder) {
    std::string text = "# HIRAKU: a mod's settings and its actions' bindings (docs/MODS.md). Edit while the game isn't running\n";
    for (const Setting &s : g_settings)
        if (s.folder == folder) text += s.name + "=" + (s.text ? s.text_value : std::to_string(s.value.load())) + "\n";
    for (const Action &a : g_actions)
        if (a.setting && a.setting->folder == folder) text += "action." + a.name + "=" + a.binding + "\n";
    const std::string dir = settings_dir_of(folder);
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(std::u8string(dir.begin(), dir.end())), ec);
    saves::writer().write(dir, {{folder + ".txt", text}});
}

modsettings::Setting def_of(const Setting &s) {
    modsettings::Setting d;
    d.name = s.name, d.label = s.label, d.min = s.min, d.max = s.max, d.dflt = s.dflt, d.step = s.step, d.choices = s.choices;
    d.text = s.text, d.text_dflt = s.text_dflt, d.chars = s.chars, d.max_length = s.max_length;
    return d;
}

std::string shown(const Setting &s) { return s.text ? "\"" + s.text_value + "\"" : modsettings::shown(def_of(s), s.value.load()); }

// a setting that chooses files or patches changed while playing: from the next start (said)
const char *kNextStart = "from the game's next start";
// ... said on the screen (one text: translated where shown, host/notice.h)
const char *kNextStartSaid = HK_N("boxes", "Files and patches: from the game's next start");

std::string read_file(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// the media of dumps/<game>/machine.txt: key -> path (relative paths are the game's folder's)
std::map<std::string, std::string> media(const std::string &root, const std::string &game) {
    std::map<std::string, std::string> m;
    const std::string dir = root + "/dumps/" + game;
    std::istringstream in(read_file(dir + "/machine.txt"));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string v = line.substr(eq + 1);
        const bool absolute = !v.empty() && (v[0] == '/' || v[0] == '\\' || (v.size() > 1 && v[1] == ':'));
        std::string path = absolute ? v : dir + "/" + v;
        // a cue sheet's medium is the data file it names (its first FILE, as chdman extractcd
        // writes one): that's what the core reads
        if (path.size() > 4 && (path.substr(path.size() - 4) == ".cue" || path.substr(path.size() - 4) == ".CUE")) {
            std::istringstream cue(read_file(path));
            std::string l;
            while (std::getline(cue, l)) {
                const size_t q1 = l.find('"'), q2 = q1 == std::string::npos ? q1 : l.find('"', q1 + 1);
                if (l.find("FILE") == std::string::npos || q2 == std::string::npos) continue;
                const std::string f = l.substr(q1 + 1, q2 - q1 - 1);
                const size_t slash = path.find_last_of("/\\");
                path = (f.size() && (f[0] == '/' || (f.size() > 1 && f[1] == ':'))) ? f
                                                                                    : path.substr(0, slash == std::string::npos ? 0 : slash + 1) + f;
                break;
            }
        }
        m[line.substr(0, eq)] = path;
    }
    return m;
}

// [[file]]: a file on an ISO 9660 disc (docs/MODS.md), its data laid over the sectors it holds.
// The data track's sectors are told from where the volume descriptor is: 2048 bytes of data
// each (a cooked image), or 2352 with a 16-byte (mode 1) or 24-byte (mode 2 form 1) header.
// false when the image has no ISO 9660 volume.
bool iso_file(const std::string &image, const std::string &name, std::vector<uint8_t> data, const std::string &label,
              bool quiet = false) {
    struct Layout { uint64_t sector, header; };
    const Layout layouts[] = {{2048, 0}, {2352, 16}, {2352, 24}};
    const Layout *lay = nullptr;
    uint8_t pvd[2048];
    for (const Layout &l : layouts)
        if (overlay::read(image, 16 * l.sector + l.header, pvd, sizeof pvd) && pvd[0] == 1 && !memcmp(pvd + 1, "CD001", 5)) {
            lay = &l;
            break;
        }
    if (!lay) return false;
    auto u32 = [](const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; };
    auto read_sector = [&](uint32_t lba, uint8_t *out) {
        if (!overlay::read(image, (uint64_t)lba * lay->sector + lay->header, out, 2048))
            throw std::runtime_error(image + ": can't read sector " + std::to_string(lba));
    };
    uint32_t lba = u32(pvd + 156 + 2), size = u32(pvd + 156 + 10);   // the root directory
    bool dir = true;
    std::string rest = name;
    while (!rest.empty()) {
        const size_t slash = rest.find('/');
        const std::string part = rest.substr(0, slash);
        rest = slash == std::string::npos ? "" : rest.substr(slash + 1);
        if (part.empty()) continue;
        if (!dir) throw std::runtime_error(image + ": " + name + ": not a directory on the way");
        bool found = false;
        std::vector<uint8_t> sec(2048);
        for (uint32_t s = 0; s * 2048 < size && !found; s++) {
            read_sector(lba + s, sec.data());
            for (size_t at = 0; at < 2048 && sec[at];) {
                const uint8_t *r = &sec[at];
                // (a record is in its sector whole, its name in the record: a damaged disc's isn't read past)
                if (at + r[0] > 2048 || r[0] < 34 || 33u + r[32] > r[0]) break;
                std::string id((const char *)r + 33, r[32]);
                if (const size_t semi = id.find(';'); semi != std::string::npos) id.erase(semi);   // the version
                if (!id.empty() && id.back() == '.') id.pop_back();
                bool same = id.size() == part.size();
                for (size_t i = 0; same && i < id.size(); i++) same = std::toupper((unsigned char)id[i]) == std::toupper((unsigned char)part[i]);
                if (same && r[32] > 1) {
                    lba = u32(r + 2), size = u32(r + 10), dir = r[25] & 2;
                    found = true;
                    break;
                }
                at += r[0];
            }
        }
        if (!found) {
            if (quiet) return false;   // a mod's mirrored file that isn't on this disc
            throw std::runtime_error(image + ": no " + name + " on the disc");
        }
    }
    if (dir) {
        if (quiet) return false;
        throw std::runtime_error(image + ": " + name + " is a directory");
    }
    if (data.size() > size)
        throw std::runtime_error(name + ": the mod's file is " + std::to_string(data.size()) + " bytes, the disc's " +
                                 std::to_string(size) + " (a file can't grow yet)");
    data.resize(size, 0);   // shorter: the rest of the file's bytes are zeros
    if (lay->sector == 2048) {
        overlay::add(image, (uint64_t)lba * 2048, std::move(data), label);
        return true;
    }
    for (uint32_t s = 0; (uint64_t)s * 2048 < size; s++) {   // raw sectors: each one's 2048 data bytes
        const size_t from = (size_t)s * 2048, n = std::min<size_t>(2048, size - from);
        overlay::add(image, (uint64_t)(lba + s) * lay->sector + lay->header,
                     std::vector<uint8_t>(data.begin() + (long)from, data.begin() + (long)(from + n)), label);
    }
    return true;
}

// paths as UTF-8 std::strings, whatever the platform's (C++20's u8string is char8_t)
std::filesystem::path fs_path(const std::string &s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
std::string utf8(const std::filesystem::path &p, bool generic = false) {
    const std::u8string s = generic ? p.generic_u8string() : p.u8string();
    return std::string(s.begin(), s.end());
}

// The names a folder of the game's has (a folder medium's), read once a load: name_in() below
std::map<std::string, std::vector<std::string>> g_listed;

// The name `part` has in the folder `at` as the folder has it: `part` itself if that is there, else
// the one that differs from it in case only; "" when neither is. Never fs::exists(at / part): on
// Windows (a file system that ignores case) that holds for the mod's spelling too, and one game file
// would be two paths (hiraku-pc would hand the game both, and the DLL take the first in the list's
// order, not the first mod's)
std::string name_in(const std::filesystem::path &at, const std::string &part) {
    namespace fs = std::filesystem;
    auto [it, fresh] = g_listed.try_emplace(utf8(at));
    if (fresh) {
        std::error_code ec;
        for (auto d = fs::directory_iterator(at, ec); !ec && d != fs::directory_iterator(); d.increment(ec))
            it->second.push_back(utf8(d->path().filename()));
        std::sort(it->second.begin(), it->second.end());   // (the same one each time where two differ in case only)
    }
    std::string other;
    for (const std::string &name : it->second) {
        if (name == part) return name;
        bool same = other.empty() && name.size() == part.size();
        for (size_t i = 0; same && i < name.size(); i++) same = std::tolower((unsigned char)name[i]) == std::tolower((unsigned char)part[i]);
        if (same) other = name;
    }
    return other;
}

// `rel` in `folder` (a folder medium: the PC games' data), its name's case as the folder has it
// (the mod's may differ, as Windows doesn't mind), with '/' between its parts on every system;
// "" if it isn't there
std::string in_folder(const std::string &folder, const std::string &rel) {
    namespace fs = std::filesystem;
    fs::path at = fs_path(folder);
    std::string part, rest = rel;
    while (!rest.empty()) {
        const size_t slash = rest.find('/');
        part = rest.substr(0, slash);
        rest = slash == std::string::npos ? "" : rest.substr(slash + 1);
        if (part.empty() || part == "." || part == "..") return {};
        const std::string name = name_in(at, part);
        if (name.empty()) return {};
        at /= fs_path(name);
    }
    std::error_code ec;
    return fs::is_regular_file(at, ec) ? utf8(at, true) : std::string();
}

// `rel` new to `folder` (it isn't there): its path there, with the folder's case for the folders it
// has and the mod's for the rest, '/' between the parts; "" when it can't be (a part of the way is a
// file, or the path is a folder there)
std::string new_in_folder(const std::string &folder, const std::string &rel) {
    namespace fs = std::filesystem;
    fs::path at = fs_path(folder);
    std::string part, rest = rel;
    while (!rest.empty()) {
        const size_t slash = rest.find('/');
        part = rest.substr(0, slash);
        rest = slash == std::string::npos ? "" : rest.substr(slash + 1);
        if (part.empty() || part == "." || part == "..") return {};
        const std::string name = name_in(at, part);
        if (name.empty()) return utf8(at / fs_path(part), true) + (rest.empty() ? "" : "/" + rest);   // the rest is the mod's
        std::error_code ec;
        if (!fs::is_directory(at / fs_path(name), ec)) return {};
        at /= fs_path(name);
    }
    return {};   // (a folder of the game's)
}

void add_file(const std::string &game_file, const std::string &mod_file) {
    std::string low = game_file;
    for (char &c : low) c = (char)std::tolower((unsigned char)c);
    g_added_files[low] = {game_file, mod_file};   // (laid on from the last mod: the first's stays)
}

// A mod folder's files laid over the game's media by their paths, as ifs_layeredfs lays a mod's
// folder over a PC game's data: a file at image/kc/kc_001.gzz in the folder is that file on the
// game's disk (or a disc's DATA/TITLE.BIN on an ISO 9660 disc), and a PNG at image/kc/kc_001.png
// is that picture, converted (the size and kind of the game's own, 8-bit ones to its folder's
// palette). A file the game's data folder (the medium "data", the PC games') lacks is added to it
// (added_files(): whether the game can take it is the core's business). What isn't on any medium
// of the game's is left out (said once).
// `sub` "": the mod's own folder; else one of its [[files]] folders (a path in it), laid as the mod's
// own folder is. `files_folders`: all its [[files]] folders, chosen or not: a file in one is that folder's
// only (the deepest one's), never laid at its own path in the mod's
void lay_files(const std::string &dir, const std::string &name, const std::set<std::string> &named,
               const std::vector<std::string> &files_folders, const std::string &sub,
               const std::map<std::string, std::string> &medium_paths,
               std::map<std::string, std::unique_ptr<pythondisk::Files>> &python_disks) {
    namespace fs = std::filesystem;
    std::vector<std::string> files;
    const fs::path root = fs_path(sub.empty() ? dir : dir + "/" + sub);
    auto owner = [&](const std::string &in_mod) {   // the [[files]] folder a file of the mod's is in ("": none)
        std::string best;
        for (const std::string &f : files_folders)
            if (in_mod.size() > f.size() && in_mod[f.size()] == '/' && modsettings::same_name(in_mod.substr(0, f.size()), f) &&
                f.size() > best.size())
                best = f;
        return best;
    };
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
        const std::string leaf = utf8(it->path().filename());
        if (!leaf.empty() && leaf[0] == '.') {   // hidden: skipped, folders and all
            if (it->is_directory()) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file()) continue;
        std::string rel = utf8(fs::relative(it->path(), root), true);
        const std::string in_mod = sub.empty() ? rel : sub + "/" + rel;
        if (in_mod == "mod.toml" || in_mod == "macros.txt" || named.count(in_mod)) continue;   // (macros.txt: its codes, macro.h)
        if (!modsettings::same_name(owner(in_mod), sub)) continue;
        files.push_back(rel);
    }
    if (files.empty()) return;
    std::sort(files.begin(), files.end());
    // the game's media this can lay files over: Konami Python disks and ISO 9660 discs, and the PC
    // games' folders (their files taken by the game's process from the mod's folder instead)
    std::set<std::string> images, folders;
    std::string data_folder;   // the folder new files go to
    for (const auto &[key, path] : medium_paths) {
        std::error_code ec;
        if (std::filesystem::is_directory(fs_path(path), ec)) {
            folders.insert(path);
            if (key == "data") data_folder = path;
        } else {
            images.insert(path);
        }
    }
    for (const std::string &image : images)
        if (!python_disks.count(image))
            if (auto disk = pythondisk::Files::open(image)) python_disks[image] = std::move(disk);
    int left_out = 0;
    std::string first_left_out;
    for (const std::string &rel : files) {
        const std::string label = name + ": " + (sub.empty() ? rel : sub + "/" + rel);
        const std::string src = dir + "/" + (sub.empty() ? rel : sub + "/" + rel);   // the mod's file
        bool in_a_folder = false;
        for (const std::string &folder : folders)
            if (const std::string game_file = in_folder(folder, rel); !game_file.empty()) {
                g_folder_files[game_file] = src;
                in_a_folder = true;
                break;
            }
        if (in_a_folder) continue;
        if (!data_folder.empty()) {   // new to the game's data
            if (const std::string game_file = new_in_folder(data_folder, rel); !game_file.empty()) {
                add_file(game_file, src);
                continue;
            }
        }
        if (images.empty()) {
            if (!left_out++) first_left_out = rel;
            continue;
        }
        const std::string data = read_file(src);
        std::vector<uint8_t> bytes(data.begin(), data.end());
        bool laid = false;
        const bool is_png = rel.size() > 4 && (rel.substr(rel.size() - 4) == ".png" || rel.substr(rel.size() - 4) == ".PNG");
        for (auto &[image, disk] : python_disks) {
            if (is_png) {   // a picture: the .gzz of the same name
                const std::string target = rel.substr(0, rel.size() - 4) + ".gzz";
                if (!disk->has(target)) continue;
                int w, h;
                std::vector<uint8_t> rgba;
                std::string err;
                if (!png::decode(bytes, w, h, rgba, err)) throw std::runtime_error(src + ": " + err);
                const std::vector<uint8_t> like = disk->get(target);
                const size_t slash = target.find_last_of('/');
                const std::vector<uint8_t> idx = slash == std::string::npos ? std::vector<uint8_t>() : disk->get(target.substr(0, slash) + "/system.idx");
                try {
                    disk->put(target, pythondisk::picture(like, rgba.data(), w, h, idx), name + ": " + target + " (from " + rel + ")");
                } catch (const std::exception &e) {
                    throw std::runtime_error(src + ": " + e.what());
                }
                laid = true;
                break;
            }
            if (disk->has(rel)) {
                disk->put(rel, bytes, label);
                laid = true;
                break;
            }
        }
        for (const std::string &image : images) {
            if (laid || python_disks.count(image)) break;
            laid = iso_file(image, rel, bytes, label, true);
        }
        if (!laid && !left_out++) first_left_out = rel;
    }
    if (left_out)
        fprintf(stderr, "mods: %s: %d file%s%s on none of the game's media, left out (%s%s)\n", name.c_str(), left_out,
                left_out == 1 ? "" : "s", sub.empty() ? "" : (" of " + sub).c_str(), first_left_out.c_str(), left_out > 1 ? ", ..." : "");
}

}  // namespace

bool load(const std::vector<std::string> &dirs, const std::string &game, const std::string &root, std::string &err) {
    g_root = root, g_game = game;
    core().mod_for(root, game);
    try {
        const auto medium_paths = media(root, game);
        std::map<std::string, std::unique_ptr<pythondisk::Files>> python_disks;   // [[file]]s on Konami Python disks
        g_big_endian = core().mod_big_endian();
        g_listed.clear();   // (the game's folders as they are now)
        g_settings_dir = user_data_dir(root) + "/mod-settings/" + game;
        g_all_settings_dir = user_data_dir(root) + "/mod-settings/" + kAnyGameFolder;
        std::vector<std::vector<Hook>> mod_hooks;   // each mod's [[hook]]s, last mod first (put in at the end)
        // The first mod in the list wins where two change the same thing, as with ifs_layeredfs: a
        // later range, file or patch wins, so the list is laid on from its last mod to its first
        for (auto d = dirs.rbegin(); d != dirs.rend(); ++d) {
            const std::string &dir = *d;
            const size_t patches_before = g_patches.size();
            if (!std::filesystem::is_directory(fs_path(dir))) throw std::runtime_error(dir + ": no such mod folder");
            const std::string file = dir + "/mod.toml";
            const std::string text = read_file(file);
            // no mod.toml: a folder of files laid over the game's (below), named after the folder
            const std::vector<Table> tables = text.empty() ? std::vector<Table>(1) : parse(text, file);
            Mod mod{dir, utf8(fs_path(dir).filename()), "", {}, {}, ""};
            const std::string folder = mod.name;
            std::set<std::string> named;   // the files its tables name (not laid over the game's)
            // the mod API's (docs/MODS.md, "Hooks, settings and actions"): what the mod says of
            // itself, and its tables, put in once the whole file is read
            int api = 0;
            std::vector<std::string> needs;
            bool needs_given = false;
            std::string program, script, game_script;
            bool any_game = false;                       // game = "*": a mod for every game
            std::vector<modsettings::Messages> sources;  // its [[messages]]
            std::map<std::string, std::string> used;   // capability -> the first table of it ("[[hook]]")
            struct PendingHook { Hook h; std::string setting, count, call, when_setting; };
            std::vector<FindSpec> finds;   // its [[find]]s
            struct PendingAction { Action a; std::string setting, where; };
            std::vector<PendingHook> hooks;
            std::vector<PendingAction> actions;
            // [[files]]: its folders (paths in the mod's), each "folder (when)", and those whose `when`
            // holds this run, in the file's order (the first wins)
            std::vector<std::string> files_folders;
            std::vector<std::pair<std::string, std::string>> chosen;
            int left_by_when = 0;   // tables whose `when` doesn't hold: read and checked, not used
            // Its top and its [[setting]]s are read first, then its settings as kept and --mod-setting's
            // (settings_as_kept), then the rest: a `when` sees the values this run plays with
            std::vector<const Table *> order;
            for (const Table &t : tables)
                if (t.kind.empty() || t.kind == "setting") order.push_back(&t);
            const size_t rest = order.size();
            for (const Table &t : tables)
                if (!t.kind.empty() && t.kind != "setting") order.push_back(&t);
            std::map<std::string, std::string> kv;   // its settings file's lines
            std::string kept;
            bool kept_read = false;
            auto settings_as_kept = [&] {
                if (kept_read) return;
                kept_read = true;
                if (!used.count("settings")) return;
                // its settings as last kept (<user data>/mod-settings/<game>/<folder>.txt): a number,
                // or a choice's name
                kept = settings_file(folder);
                kv = read_kv(kept);
                for (Setting &s : g_settings) {
                    if (s.folder != folder) continue;
                    auto it = kv.find(s.name);
                    const char *from = "the mod's default";
                    int64_t v;
                    if (s.text) {   // a line of text: as kept where it's still one the setting takes
                        std::string t = it == kv.end() ? std::string() : it->second, why;
                        if (it != kv.end() && modsettings::text_value(def_of(s), t, why)) s.text_value = t, from = "kept";
                        else if (it != kv.end()) fprintf(stderr, "mods: %s: the kept %s isn't taken (%s): the default\n", mod.name.c_str(), s.name.c_str(), why.c_str());
                    } else if (it != kv.end() && modsettings::value_of(def_of(s), it->second, v)) {
                        s.value = std::clamp<int64_t>(v, s.min, s.max);
                        from = "kept";
                    }
                    fprintf(stderr, "mods: %s: %s = %s (%s)\n", mod.name.c_str(), s.name.c_str(), shown(s).c_str(), from);
                }
                if (!kv.empty()) fprintf(stderr, "mods: %s: settings from %s\n", mod.name.c_str(), kept.c_str());
                // --mod-setting: this run's values (checked once all mods are read, below)
                for (const auto &[name, value] : g_overrides)
                    for (Setting &s : g_settings) {
                        if (s.folder != folder || (s.name != name && s.folder + "/" + s.name != name)) continue;
                        if (s.text) {
                            std::string t = value, why;
                            if (!modsettings::text_value(def_of(s), t, why)) throw std::runtime_error("--mod-setting " + name + "=" + value + ": " + why);
                            s.text_value = t;
                            fprintf(stderr, "mods: %s: %s = %s (--mod-setting, this run's)\n", s.mod.c_str(), s.name.c_str(), shown(s).c_str());
                            continue;
                        }
                        int64_t v;
                        if (value.empty() || !modsettings::value_of(def_of(s), value, v))
                            throw std::runtime_error("--mod-setting " + name + "=" + value + ": a whole number" +
                                                     (s.choices.empty() ? std::string() : " or one of its choices"));
                        s.value = std::clamp<int64_t>(v, s.min, s.max);
                        fprintf(stderr, "mods: %s: %s = %s (--mod-setting, this run's)\n", s.mod.c_str(), s.name.c_str(), shown(s).c_str());
                    }
            };
            for (size_t k = 0; k < order.size(); k++) {
                if (k == rest) settings_as_kept();
                const Table &t = *order[k];
                const std::string where = file + (t.line ? ":" + std::to_string(t.line) : std::string());
                auto fail = [&](const std::string &why) { throw std::runtime_error(where + ": " + why); };
                auto str = [&](const char *k, bool need) -> std::string {
                    auto it = t.values.find(k);
                    if (it == t.values.end()) {
                        if (need) fail(std::string("'") + k + "' is missing");
                        return {};
                    }
                    if (!t.is_string.at(k)) fail(std::string("'") + k + "' is a string (in quotes)");
                    return it->second;
                };
                auto num = [&](const char *k) -> uint64_t {
                    auto it = t.values.find(k);
                    if (it == t.values.end()) fail(std::string("'") + k + "' is missing");
                    std::string v;
                    for (char c : it->second) if (c != '_') v += c;
                    char *end = nullptr;
                    const uint64_t r = std::strtoull(v.c_str(), &end, 0);
                    if (v.empty() || *end) fail(std::string("'") + k + "' isn't a number");
                    return r;
                };
                auto inum = [&](const char *k) -> int64_t {   // a signed number
                    auto it = t.values.find(k);
                    if (it == t.values.end()) fail(std::string("'") + k + "' is missing");
                    if (t.is_string.at(k)) fail(std::string("'") + k + "' is a number (no quotes)");
                    std::string v;
                    for (char c : it->second) if (c != '_') v += c;
                    char *end = nullptr;
                    errno = 0;
                    const long long r = std::strtoll(v.c_str(), &end, 0);
                    if (v.empty() || *end || errno) fail(std::string("'") + k + "' isn't a whole number");
                    return r;
                };
                auto ident = [&](const char *k) {   // a name: letters, digits, _ and -
                    const std::string s = str(k, true);
                    if (s.empty() || !std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '-'; }))
                        fail(std::string("'") + k + "' is a name of letters, digits, _ and - (\"" + s + "\")");
                    return s;
                };
                // an address by a [[find]] of the mod's ("find:NAME", the PC games'), else "" (a number)
                auto find_ref = [&](const char *k) -> std::string {
                    if (!t.values.count(k) || !t.is_string.at(k)) return {};
                    const std::string v = t.values.at(k);
                    if (v.rfind("find:", 0) != 0 || v.size() == 5) fail(std::string("'") + k + "' is an address, or \"find:NAME\" (one of the mod's [[find]]s)");
                    if (!core().mod_hooks_elsewhere())
                        fail(std::string("'") + k + "' by a [[find]] is the PC games' for now (their program is searched in the game's process)");
                    used.try_emplace("find", "a \"find:\" address");
                    return v.substr(5);
                };
                // a register by the machine's own name ("r3"), or memory: an address and its size
                auto place = [&](const char *k, const char *size_key) {
                    Place p;
                    if (t.is_string.at(k)) {
                        const std::string name = t.values.at(k);
                        const std::vector<std::string> regs = core().mod_registers();
                        for (size_t i = 0; i < regs.size(); i++)
                            if (regs[i] == name) p.reg = (int)i;
                        if (p.reg < 0) {
                            std::string all;
                            for (const std::string &r : regs) all += (all.empty() ? "" : " ") + r;
                            fail("no register '" + name + "' on this machine" + (all.empty() ? std::string(" (its core names none)") : " (" + all + ")"));
                        }
                        if (t.values.count(size_key)) fail(std::string("'") + size_key + "' is for memory, not a register");
                        return p;
                    }
                    p.addr = (uint32_t)num(k);
                    if (t.values.count(size_key)) {
                        p.size = (int)inum(size_key);
                        if (p.size != 1 && p.size != 2 && p.size != 4) fail(std::string("'") + size_key + "' is 1, 2 or 4 (bytes)");
                    }
                    return p;
                };
                auto real = [&](const char *k) -> double {
                    auto it = t.values.find(k);
                    if (it == t.values.end()) fail(std::string("'") + k + "' is missing");
                    char *end = nullptr;
                    const double r = std::strtod(it->second.c_str(), &end);
                    if (it->second.empty() || *end) fail(std::string("'") + k + "' isn't a number");
                    return r;
                };
                auto flag = [&](const char *k) {
                    auto it = t.values.find(k);
                    if (it == t.values.end()) return false;
                    if (it->second != "true" && it->second != "false") fail(std::string("'") + k + "' is true or false");
                    return it->second == "true";
                };
                auto hex = [&](const char *k) {
                    std::vector<uint8_t> b;
                    std::string h;
                    for (char c : str(k, true))
                        if (!std::isspace((unsigned char)c)) h += c;
                    if (h.size() % 2) fail(std::string("'") + k + "' has an odd number of hex digits");
                    for (size_t i = 0; i < h.size(); i += 2) {
                        if (h[i] == '?' || h[i + 1] == '?')
                            fail(std::string("'") + k + "' has a ?: only a [[patch]]'s 'original' leaves bytes out (\"??\")");
                        if (!std::isxdigit((unsigned char)h[i]) || !std::isxdigit((unsigned char)h[i + 1])) fail(std::string("'") + k + "' isn't hex");
                        b.push_back((uint8_t)std::stoul(h.substr(i, 2), nullptr, 16));
                    }
                    return b;
                };
                // ... a [[patch]]'s 'original': "??" a byte not carried (not compared; mask 0 there, and
                // the byte 0). mask empty when every byte is carried; with a "??", at least 4 carried
                auto hex_masked = [&](const char *k, std::vector<uint8_t> &mask) {
                    std::vector<uint8_t> b;
                    std::string h;
                    for (char c : str(k, true))
                        if (!std::isspace((unsigned char)c)) h += c;
                    if (h.size() % 2) fail(std::string("'") + k + "' has an odd number of hex digits");
                    mask.clear();
                    size_t carried = 0;
                    for (size_t i = 0; i < h.size(); i += 2) {
                        if (h[i] == '?' && h[i + 1] == '?') {
                            b.push_back(0), mask.push_back(0);
                            continue;
                        }
                        if (!std::isxdigit((unsigned char)h[i]) || !std::isxdigit((unsigned char)h[i + 1]))
                            fail(std::string("'") + k + "' isn't hex (and \"??\" for a byte not carried)");
                        b.push_back((uint8_t)std::stoul(h.substr(i, 2), nullptr, 16)), mask.push_back(1), carried++;
                    }
                    if (carried == b.size()) mask.clear();
                    else if (carried < 4)
                        fail(std::string("'") + k + "' carries " + std::to_string(carried) +
                             " of its bytes: with \"??\" in it, at least 4 (the bytes that recognise its place)");
                    return b;
                };
                auto known = [&](std::initializer_list<const char *> keys) {
                    for (const auto &[k, v] : t.values) {
                        bool ok = false;
                        for (const char *x : keys) ok |= k == x;
                        if (!ok) fail("unknown key '" + k + "'");
                    }
                };
                auto from = [&]() {
                    const std::string f = str("from", true);
                    if (f.find("..") != std::string::npos) fail("'from' is a file inside the mod's folder");
                    named.insert(f);
                    std::string data = read_file(dir + "/" + f);
                    if (data.empty()) fail("'from' file " + f + " not found (or empty)");
                    return std::vector<uint8_t>(data.begin(), data.end());
                };
                // `when = "SETTING=VALUE"` (not a [[hook]]'s, whose `when` is a register): the table is
                // read and checked as any, and used only while the mod's setting has that value at start
                bool off = false;
                if (!t.kind.empty() && t.kind != "hook" && t.kind != "setting" && t.kind != "action" && t.kind != "find" && t.values.count("when")) {
                    used.try_emplace("choose", "'when'");
                    std::vector<modsettings::Setting> defs;
                    std::vector<Setting *> mine;
                    for (Setting &s : g_settings)
                        if (s.folder == folder) defs.push_back(def_of(s)), mine.push_back(&s);
                    size_t which = 0;
                    int64_t value = 0;
                    std::string why;
                    if (!modsettings::condition(defs, str("when", true), which, value, why)) fail(why);
                    mine[which]->chooses = true;
                    off = mine[which]->value.load() != value;
                    left_by_when += off;
                }
                if (t.kind.empty()) {
                    if (text.empty()) continue;
                    known({"name", "version", "game", "author", "description", "api", "requires", "program", "script", "game_script"});
                    mod.name = str("name", true);
                    mod.version = str("version", false);
                    mod.says = program_sentence(str("description", false));
                    if (const std::string g = str("game", true); g == "*") {
                        any_game = true;   // its settings kept once for all games (settings_file)
                        g_any_game.insert(folder);
                    } else if (g != game) {
                        fail("this mod is for " + g + ", not " + game);
                    }
                    if (t.values.count("api")) {
                        api = (int)inum("api");
                        if (api > API) fail("this mod is for mod API " + std::to_string(api) + ", this HIRAKU's is " + std::to_string(API) + " (a newer HIRAKU's?)");
                        if (api < 1) fail("'api' is 1");
                    }
                    if (t.values.count("requires")) {   // ["hook", "settings"]: strings in a list, on one line
                        if (!api) fail("'requires' is the mod API's: api = 1 goes with it");
                        if (t.is_string.at("requires")) fail("'requires' is a list: [\"hook\", \"settings\"]");
                        std::string v = t.values.at("requires");
                        if (v.size() < 2 || v.front() != '[' || v.back() != ']') fail("'requires' is a list on one line: [\"hook\", \"settings\"]");
                        v = v.substr(1, v.size() - 2);
                        for (size_t at = 0;;) {
                            at = v.find_first_not_of(" \t,", at);
                            if (at == std::string::npos) break;
                            const size_t close = v[at] == '"' ? v.find('"', at + 1) : std::string::npos;
                            if (close == std::string::npos) fail("'requires' is a list of names in quotes: [\"hook\", \"settings\"]");
                            needs.push_back(v.substr(at + 1, close - at - 1));
                            at = close + 1;
                        }
                        needs_given = true;
                    }
                    if (t.values.count("script")) {   // its Lua script (host/modscript.h): a file in its folder
                        if (!api) fail("'script' is the mod API's: api = 1 goes with it");
                        script = str("script", true);
                        const std::filesystem::path sp = fs_path(script);
                        if (script.empty() || sp.is_absolute() || sp.has_root_name() || script.find("..") != std::string::npos ||
                            script.find(':') != std::string::npos)
                            fail("'script' is a file in the mod's folder (\"mod.lua\")");
                        std::error_code ec;
                        if (!std::filesystem::is_regular_file(fs_path(dir + "/" + script), ec)) fail("'script' file " + script + " not found");
                        named.insert(script);
                        used.try_emplace("script", "script = \"" + script + "\"");
                    }
                    if (t.values.count("game_script")) {   // its Lua script inside the game's own process (the PC games)
                        if (!api) fail("'game_script' is the mod API's: api = 1 goes with it");
                        game_script = str("game_script", true);
                        const std::filesystem::path sp = fs_path(game_script);
                        if (game_script.empty() || sp.is_absolute() || sp.has_root_name() || game_script.find("..") != std::string::npos ||
                            game_script.find(':') != std::string::npos)
                            fail("'game_script' is a file in the mod's folder (\"game.lua\")");
                        std::error_code ec;
                        if (!std::filesystem::is_regular_file(fs_path(dir + "/" + game_script), ec)) fail("'game_script' file " + game_script + " not found");
                        named.insert(game_script);
                        used.try_emplace("game-script", "game_script = \"" + game_script + "\"");
                    }
                    if (t.values.count("program")) {   // the SHA-1 of the program it was made for
                        if (!api) fail("'program' is the mod API's: api = 1 goes with it");
                        program = str("program", true);
                        std::transform(program.begin(), program.end(), program.begin(), [](unsigned char c) { return (char)std::tolower(c); });
                        if (program.size() != 40 || !std::all_of(program.begin(), program.end(), [](unsigned char c) { return std::isxdigit(c); }))
                            fail("'program' is a SHA-1: 40 hex digits (the program image's, as games/" + game + "/game.toml's [program] sha1)");
                    }
                } else if (t.kind == "setting") {
                    used.try_emplace("settings", "[[setting]]");
                    if (t.values.count("choices")) used.try_emplace("choose", "'choices'");
                    const modsettings::Setting d = modsettings::setting(t, where);   // (the launcher's reader too)
                    for (const Setting &s : g_settings)
                        if (s.folder == folder && s.name == d.name) fail("a second setting '" + d.name + "'");
                    Setting &s = g_settings.emplace_back();
                    s.mod = mod.name, s.folder = folder, s.name = d.name, s.label = d.label;
                    s.min = d.min, s.max = d.max, s.dflt = d.dflt, s.step = d.step, s.choices = d.choices;
                    s.value = s.dflt;
                    s.text = d.text, s.text_dflt = s.text_value = d.text_dflt, s.chars = d.chars, s.max_length = d.max_length;
                } else if (t.kind == "messages") {   // a message source HIRAKU reads for it (host/messages.h)
                    used.try_emplace("messages", "[[messages]]");
                    const modsettings::Messages m = modsettings::messages(t, where);
                    if (!off) sources.push_back(m);   // (a `when` that doesn't hold: not read this run)
                } else if (t.kind == "action") {
                    used.try_emplace("actions", "[[action]]");
                    const modsettings::Action d = modsettings::action(t, where);
                    if (!d.notify) used.try_emplace("quiet", "an [[action]] with notify = false");
                    PendingAction p;
                    p.a.mod = mod.name;
                    p.a.folder = folder;
                    p.a.name = d.name;
                    for (const PendingAction &q : actions)
                        if (q.a.name == p.a.name) fail("a second action '" + p.a.name + "'");
                    p.a.label = d.label;
                    p.a.binding = d.binding;
                    p.a.what = d.what == "up" ? Action::Do::up : d.what == "down" ? Action::Do::down : Action::Do::toggle;
                    p.a.notify = d.notify;
                    p.setting = d.setting;
                    p.where = where;
                    if (d.what == "hold") p.a.what = Action::Do::hold;
                    if (!d.call.empty()) {   // the game script's function, at the game's next picture
                        if (!core().mod_hooks_elsewhere()) fail("an action's 'call' is a game script's: the PC games' for now");
                        p.a.what = Action::Do::call;
                        p.a.call = d.call;
                        used.try_emplace("game-script", "an [[action]] with call");
                    }
                    actions.push_back(std::move(p));
                } else if (t.kind == "hook") {
                    used.try_emplace("hook", "[[hook]]");
                    known({"at", "set", "add", "sub", "count", "call", "value", "size", "scale", "when", "when_size", "min", "max", "original",
                           "skip_to", "return", "pop", "base", "when_base"});
                    PendingHook p;
                    Hook &h = p.h;
                    h.mod = mod.name;
                    h.where = where;
                    h.find_at = find_ref("at");
                    if (h.find_at.empty()) h.at = (uint32_t)num("at");
                    const char *does = nullptr;
                    for (const char *k : {"set", "add", "sub", "count", "call"})
                        if (t.values.count(k)) {
                            if (does) fail("a hook does one thing: set, add, sub, count or call");
                            does = k;
                        }
                    // (the PC games': after the step, go on elsewhere or return from the function; alone too)
                    const bool skips = t.values.count("skip_to"), returns = t.values.count("return");
                    if ((skips || returns || t.values.count("pop") || t.values.count("base") || t.values.count("when_base")) && !core().mod_hooks_elsewhere())
                        fail("'skip_to', 'return', 'pop', 'base' and 'when_base' are the PC games' hooks' (this core's hooks don't move code)");
                    if (skips && returns) fail("a hook skips (skip_to) or returns (return), not both");
                    if (skips) {
                        h.find_skip = find_ref("skip_to");
                        if (h.find_skip.empty()) h.skip_to = (uint32_t)num("skip_to");
                        else h.skip_to = 1;   // (a find's: given when it's found)
                    }
                    if (returns) {
                        h.ret = flag("return");
                        if (!h.ret) fail("'return' is true (or left out)");
                    }
                    // the 64-bit PC games (x64 registers: runtime/pc64/hooks.c): no callee-popped arguments,
                    // and every hook says the bytes it was made for (a 64-bit DLL's code is all there once
                    // loaded: a hook whose bytes aren't there is another program's, left out)
                    const std::vector<std::string> all_regs = core().mod_registers();
                    const bool x64 = std::find(all_regs.begin(), all_regs.end(), "rax") != all_regs.end();
                    if (x64 && core().mod_hooks_elsewhere() && !t.values.count("original"))
                        fail("a hook in a 64-bit game has its 'original': the bytes at 'at' it was made for (hex), as a disassembler shows them");
                    if (t.values.count("pop")) {
                        if (!returns) fail("'pop' goes with 'return'");
                        if (x64) fail("'pop' isn't the 64-bit games': their functions take no arguments off the stack (return alone)");
                        const int64_t n = inum("pop");
                        if (n < 0 || n > 1024 || n % 4) fail("'pop' is the bytes of arguments the function's ret takes off: 0 to 1024, a multiple of 4");
                        h.pop = (uint32_t)n;
                    }
                    if (!does && (skips || returns)) does = "none";
                    if (!does) fail("a hook does one thing: set, add, sub (a register or memory, by a value), count or call (a function of the mod's script)");
                    if (t.values.count("original")) {   // the bytes it expects at `at` (the PC games': its code is moved)
                        if (!core().mod_hooks_elsewhere())
                            fail("'original' is for hooks over the program's own code (the PC games'); this core's hooks don't move code");
                        h.original = hex("original");
                        if (h.original.empty() || h.original.size() > 64) fail("'original' is 1 to 64 bytes");
                    }
                    auto base_reg = [&](const char *k) {   // a register's name, its number in mod_registers
                        const std::string name = str(k, true);
                        const std::vector<std::string> regs = core().mod_registers();
                        const size_t general = x64 ? 16 : 8;   // (the flags register after them)
                        for (size_t i = 0; i < regs.size() && i < general; i++)
                            if (regs[i] == name) return (int)i;
                        fail("'" + std::string(k) + "' is a general register (" +
                             (x64 ? std::string("rax rcx rdx rbx rsp rbp rsi rdi r8-r15") : std::string("eax ecx edx ebx esp ebp esi edi")) + "), not '" + name + "'");
                        return -1;
                    };
                    if (!strcmp(does, "none")) {
                        h.op = Hook::Op::none;
                        for (const char *k : {"value", "scale", "size", "base"})
                            if (t.values.count(k)) fail(std::string("'") + k + "' goes with set, add or sub");
                    } else if (!strcmp(does, "call")) {
                        h.op = Hook::Op::call;
                        p.call = ident("call");
                        if (core().mod_hooks_elsewhere()) {   // the game script's (in the game's process)
                            h.fn = p.call;
                            used.try_emplace("game-script", "[[hook]] with call");
                            if (skips || returns) fail("a call skips or returns from its function (hk.skip, hk.ret), not by 'skip_to' or 'return'");
                        } else {
                            used.try_emplace("script", "[[hook]] with call");
                        }
                        for (const char *k : {"value", "scale", "size", "base"})
                            if (t.values.count(k)) fail(std::string("'") + k + "' isn't a call's");
                    } else if (!strcmp(does, "count")) {
                        h.op = Hook::Op::count;
                        p.count = ident("count");
                        h.count_name = p.count;
                        for (const char *k : {"value", "scale", "size", "base"})
                            if (t.values.count(k)) fail(std::string("'") + k + "' isn't a counter's");
                    } else {
                        h.op = !strcmp(does, "set") ? Hook::Op::set : !strcmp(does, "add") ? Hook::Op::add : Hook::Op::sub;
                        h.target = place(does, "size");
                        if (h.target.reg >= 0) {   // the stack pointer: read (when), never changed (the hook's own frame is on it)
                            const std::string r = core().mod_registers()[(size_t)h.target.reg];
                            if (r == "esp" || r == "rsp") fail("'" + r + "' can be read (a hook's when), not changed: the stack is the game's and the hook's");
                        }
                        if (!t.values.count("value")) fail("'value' is missing (a number, or \"setting:NAME\")");
                        if (t.is_string.at("value")) {
                            const std::string v = t.values.at("value");
                            if (v.rfind("setting:", 0) != 0 || v.size() == 8) fail("'value' is a number, or \"setting:NAME\" (one of the mod's [[setting]]s)");
                            p.setting = v.substr(8);
                        } else {
                            h.imm = inum("value");
                        }
                        if (t.values.count("scale")) {
                            h.scale = real("scale");
                            if (!std::isfinite(h.scale)) fail("'scale' is a number");
                        }
                        if (t.values.count("base")) {   // memory at a register plus the address (an offset)
                            if (h.target.reg >= 0) fail("'base' goes with memory (an address: the offset from the register)");
                            h.base = base_reg("base");
                        }
                    }
                    if (t.values.count("when") && t.is_string.at("when") && t.values.at("when").rfind("setting:", 0) == 0) {
                        // a setting's value from min to max (an action's do = "hold" holds it at its max)
                        h.when = true;
                        p.when_setting = t.values.at("when").substr(8);
                        if (p.when_setting.empty()) fail("'when' is a register, an address or \"setting:NAME\"");
                        if (!t.values.count("min") && !t.values.count("max")) fail("'when' goes with 'min', 'max' or both");
                        if (t.values.count("min")) h.min = inum("min");
                        if (t.values.count("max")) h.max = inum("max");
                        for (const char *k : {"when_size", "when_base"})
                            if (t.values.count(k)) fail(std::string("'") + k + "' goes with a 'when' of memory");
                        used.try_emplace("settings", "a hook's when = \"setting:\"");
                    } else if (t.values.count("when")) {
                        h.when = true;
                        h.when_at = place("when", "when_size");
                        if (!t.values.count("min") && !t.values.count("max")) fail("'when' goes with 'min', 'max' or both");
                        if (t.values.count("min")) h.min = inum("min");
                        if (t.values.count("max")) h.max = inum("max");
                        if (t.values.count("when_base")) {
                            if (h.when_at.reg >= 0) fail("'when_base' goes with a 'when' of memory (an address: the offset from the register)");
                            h.when_base = base_reg("when_base");
                        }
                    } else if (t.values.count("min") || t.values.count("max") || t.values.count("when_size") || t.values.count("when_base")) {
                        fail("'min', 'max', 'when_size' and 'when_base' go with 'when'");
                    }
                    hooks.push_back(std::move(p));
                } else if (t.kind == "patch") {
                    known({"address", "module", "original", "replace", "once", "while_rate", "between_ticks", "per_picture", "when", "value", "size",
                           "scale"});
                    Patch p;
                    p.mod = mod.name;
                    p.find_name = find_ref("address");
                    if (p.find_name.empty()) p.address = (uint32_t)num("address");
                    p.module = str("module", false);
                    if (!p.module.empty() && (p.while_rate || flag("while_rate") || flag("between_ticks") || flag("per_picture")))
                        fail("a patch in a module (the PC games) can't be tied to a [[rate]]");
                    if (t.values.count("original")) p.original = hex_masked("original", p.mask);   // none: written every frame (a cheat)
                    p.per_picture = flag("per_picture");
                    if (t.values.count("value")) {   // its bytes a setting's value (the machine's order)
                        const std::string v = t.values.at("value");
                        if (!t.is_string.at("value") || v.rfind("setting:", 0) != 0 || v.size() == 8)
                            fail("a patch's 'value' is \"setting:NAME\" (one of the mod's [[setting]]s): its bytes that setting's value");
                        if (t.values.count("replace") || flag("per_picture") || flag("while_rate") || flag("between_ticks"))
                            fail("a patch's 'value' takes the place of 'replace' (and isn't tied to a [[rate]])");
                        p.value_name = v.substr(8);
                        p.vsize = t.values.count("size") ? (int)inum("size") : 4;
                        if (p.vsize != 1 && p.vsize != 2 && p.vsize != 4) fail("'size' is 1, 2 or 4 (bytes)");
                        if (t.values.count("scale")) {
                            p.scale = real("scale");
                            if (!std::isfinite(p.scale)) fail("'scale' is a number");
                        }
                        if (p.original.size() != (size_t)p.vsize) fail("a value patch has its 'original', as many bytes as its 'size'");
                        if (!p.mask.empty()) fail("a value patch's 'original' is every byte (no \"??\")");
                        p.replace = p.original;   // (made from the setting once the mod's settings are known)
                        used.try_emplace("settings", "a patch's value = \"setting:\"");
                    } else if (t.values.count("size") || t.values.count("scale")) {
                        fail("'size' and 'scale' go with 'value'");
                    } else if (p.per_picture) {   // its replace is the rate's: made as the rate comes on
                        if (p.original.size() != 4 || !p.mask.empty() || t.values.count("replace") || flag("between_ticks"))
                            fail("a per_picture patch is a float (4 bytes of 'original', no \"??\"), without 'replace' or between_ticks");
                        p.replace = p.original;
                    } else
                        p.replace = hex("replace");
                    p.once = flag("once");
                    p.between_ticks = flag("between_ticks");
                    p.while_rate = flag("while_rate") || p.between_ticks || p.per_picture;
                    if (p.while_rate && (p.once || !t.values.count("original")))
                        fail("a while_rate patch has its 'original' (put back when the rate is off) and isn't 'once'");
                    if (p.replace.empty()) fail("'replace' is empty");
                    if (!p.original.empty() && p.original.size() != p.replace.size()) fail("'original' and 'replace' are as long as each other");
                    if (!off) g_patches.push_back(std::move(p));
                } else if (t.kind == "text") {
                    known({"find", "replace", "from", "to", "every", "when", "encoding", "module", "refs"});
                    Text x;
                    x.t.mod = mod.name;
                    x.t.line = where;
                    x.t.label = str("find", true);
                    const std::vector<std::string> caps = core().mod_capabilities();
                    const bool moves = std::find(caps.begin(), caps.end(), "text-move") != caps.end();   // (the 64-bit PC loader's)
                    const std::string enc = str("encoding", false);
                    if (enc == "utf-16") {
                        x.t.unit = 2;
                        if (!to_utf16(str("find", true), x.t.find) || !to_utf16(str("replace", true), x.t.replace)) fail("a text isn't UTF-8");
                    } else if (enc.empty() || enc == "shift-jis") {
                        if (!to_sjis(str("find", true), x.t.find)) fail("'find' has a character Shift-JIS hasn't");
                        if (!to_sjis(str("replace", true), x.t.replace)) fail("'replace' has a character Shift-JIS hasn't");
                    } else {
                        fail("'encoding' is \"shift-jis\" (the default) or \"utf-16\"");
                    }
                    if (x.t.find.empty()) fail("'find' is empty");
                    for (size_t i = 0; i + x.t.unit <= x.t.find.size(); i += x.t.unit)
                        if (!x.t.find[i] && (x.t.unit == 1 || !x.t.find[i + 1])) fail("a text has no zero character in it");
                    for (size_t i = 0; i + x.t.unit <= x.t.replace.size(); i += x.t.unit)
                        if (!x.t.replace[i] && (x.t.unit == 1 || !x.t.replace[i + 1])) fail("a text has no zero character in it");
                    if (t.values.count("from") != t.values.count("to")) fail("'from' and 'to' go together");
                    if (t.values.count("from")) {
                        x.t.from = num("from"), x.t.to = num("to");
                        if (x.t.to <= x.t.from) fail("'to' is after 'from'");
                        if (!moves && x.t.to > 0xffffffffull) fail("'from' and 'to' are 32-bit addresses on this machine");
                    }
                    x.t.every = flag("every");
                    if (t.values.count("module") || t.values.count("refs")) {
                        if (!moves) fail("'module' and 'refs' are the 64-bit PC games' (their loader moves a longer text)");
                        x.t.module = str("module", false);
                        if (t.values.count("refs")) {   // [0x1234, 0x5678]: numbers on one line
                            std::string v = t.values.at("refs");
                            if (t.is_string.at("refs") || v.size() < 2 || v.front() != '[' || v.back() != ']')
                                fail("'refs' is a list of addresses on one line: [0x34a1f2, 0x34a2c0]");
                            v = v.substr(1, v.size() - 2);
                            for (size_t at = 0;;) {
                                at = v.find_first_not_of(" \t,", at);
                                if (at == std::string::npos) break;
                                const size_t end = v.find_first_of(" \t,", at);
                                std::string n;
                                for (char c : v.substr(at, end == std::string::npos ? std::string::npos : end - at)) if (c != '_') n += c;
                                char *stop = nullptr;
                                const uint64_t r = std::strtoull(n.c_str(), &stop, 0);
                                if (n.empty() || *stop) fail("'refs' is a list of addresses on one line: [0x34a1f2, 0x34a2c0]");
                                x.t.refs.push_back(r);
                                if (end == std::string::npos) break;
                                at = end;
                            }
                            if (x.t.refs.empty()) fail("'refs' is empty");
                        }
                    }
                    if (!off) g_texts.push_back(std::move(x));
                } else if (t.kind == "font") {   // a fallback face for the letters the game's faces lack
                    known({"fallback", "file", "for", "weight", "scale", "rise", "chars", "when"});
                    const std::vector<std::string> caps = core().mod_capabilities();
                    if (std::find(caps.begin(), caps.end(), "fonts") == caps.end())
                        fail("[[font]] is the 64-bit PC games' (their loader draws the game's letters through Windows' GDI)");
                    FontFallback f;
                    f.mod = mod.name, f.where = where;
                    f.fallback = str("fallback", true);
                    if (f.fallback.empty() || f.fallback.size() > 31 * 3) fail("'fallback' is a font family's name (\"Noto Sans\")");
                    if (t.values.count("file")) {
                        const std::string fl = str("file", true);
                        const std::filesystem::path fp = fs_path(fl);
                        std::error_code ec;
                        if (fl.empty() || fp.is_absolute() || fp.has_root_name() || fl.find("..") != std::string::npos || fl.find(':') != std::string::npos)
                            fail("'file' is a font file in the mod's folder (\"fonts/MyFace.ttf\")");
                        if (!std::filesystem::is_regular_file(fs_path(dir + "/" + fl), ec)) fail("'file' " + fl + " not found");
                        named.insert(fl);
                        f.file = dir + "/" + fl;
                    }
                    f.for_face = str("for", false);
                    if (t.values.count("weight")) {
                        f.weight = (int)inum("weight");
                        if (f.weight < 100 || f.weight > 900) fail("'weight' is 100 to 900 (400 regular, 700 bold)");
                    }
                    if (t.values.count("scale")) {
                        f.scale = real("scale");
                        if (!(f.scale >= 0.5 && f.scale <= 2)) fail("'scale' is 0.5 to 2 (the em against the game font's)");
                    }
                    if (t.values.count("rise")) {
                        f.rise = real("rise");
                        if (!(f.rise >= -0.5 && f.rise <= 0.5)) fail("'rise' is -0.5 to 0.5 (a part of the em, up)");
                    }
                    f.chars = str("chars", false);
                    if (f.fallback.find('\t') != std::string::npos || f.for_face.find('\t') != std::string::npos || f.chars.find('\t') != std::string::npos)
                        fail("no tab in a [[font]]'s names");
                    if (!off) g_fonts.emplace_back((size_t)(dirs.rend() - d) - 1, std::move(f));
                } else if (t.kind == "sound") {   // the game's sound level with the mod (shell/level.h)
                    known({"level_db", "when"});
                    double db = 0;
                    if (!t.values.count("level_db")) fail("[sound] has level_db = N (dB)");
                    if (t.is_string.at("level_db") || !hk::level::db_value(t.values.at("level_db"), db))
                        fail("level_db is a number of dB, -20 to 20");
                    if (!off) g_sound_levels.push_back({db, mod.name, file, t.line});
                } else if (t.kind == "rate") {
                    known({"hz", "while_changing", "while_equal", "value", "chart_times", "when"});
                    Rate r;
                    r.mod = mod.name;
                    if (t.values.count("hz") && t.is_string.at("hz")) {
                        const std::string h = str("hz", true);
                        if (h.size() == 2 && h[0] == 'x' && h[1] >= '2' && h[1] <= '8') r.times = h[1] - '0';
                        else if (h != "display")
                            fail("'hz' is a number, \"display\" (the display's refresh rate) or \"x2\" to \"x8\" (times the machine's own)");
                    } else {
                        r.hz = real("hz");
                        if (r.hz < 30 || r.hz > 1000) fail("'hz' is between 30 and 1000");
                    }
                    if (t.values.count("while_changing")) r.when.address = (uint32_t)num("while_changing");
                    else r.when.always = true;
                    if (t.values.count("while_equal") || t.values.count("value")) {
                        r.when.gated = true;
                        r.when.gate = (uint32_t)num("while_equal");
                        r.when.value = (uint32_t)num("value");
                    }
                    if (t.values.count("chart_times")) {
                        r.chart_times = (int)num("chart_times");
                        if (r.chart_times < 2 || r.chart_times > 8 || r.chart_times != r.times)
                            fail("'chart_times' is the rate's \"x\" (2 to 8): the charts counted in frames as many times shorter");
                    }
                    if (!off) g_rates.push_back(r);
                } else if (t.kind == "bytes") {
                    known({"medium", "offset", "from", "when"});
                    const std::string medium = str("medium", true);
                    auto it = medium_paths.find(medium);
                    if (it == medium_paths.end()) fail("no medium '" + medium + "' in dumps/" + game + "/machine.txt");
                    std::error_code ec;
                    if (std::filesystem::is_directory(fs_path(it->second), ec))
                        fail("'" + medium + "' is a folder: its files are changed whole ([[file]], or the files at their paths)");
                    char what[64];
                    snprintf(what, sizeof what, ": %s bytes at 0x%llx", medium.c_str(), (unsigned long long)num("offset"));
                    auto data = from();
                    if (!off) overlay::add(it->second, num("offset"), std::move(data), mod.name + what);
                } else if (t.kind == "file") {
                    known({"medium", "path", "from", "when"});
                    const std::string medium = str("medium", true);
                    auto it = medium_paths.find(medium);
                    if (it == medium_paths.end()) fail("no medium '" + medium + "' in dumps/" + game + "/machine.txt");
                    std::error_code ec;
                    if (std::filesystem::is_directory(fs_path(it->second), ec)) {   // a PC game's folder: the file, whole
                        std::string path = str("path", true);
                        for (char &c : path)
                            if (c == '\\') c = '/';
                        const std::string game_file = in_folder(it->second, path);
                        // a path the game's data folder lacks: a new file there (new_in_folder: none
                        // with an empty, "." or ".." part, nor over a folder of the game's)
                        const std::string new_file = game_file.empty() && medium == "data" ? new_in_folder(it->second, path) : "";
                        if (game_file.empty() && new_file.empty()) fail("no " + str("path", true) + " in " + it->second);
                        const std::string f = str("from", true);
                        if (f.find("..") != std::string::npos) fail("'from' is a file inside the mod's folder");
                        if (!std::filesystem::is_regular_file(fs_path(dir + "/" + f), ec)) fail("'from' file " + f + " not found");
                        named.insert(f);
                        if (off) continue;
                        if (game_file.empty()) add_file(new_file, dir + "/" + f);
                        else g_folder_files[game_file] = dir + "/" + f;
                        continue;
                    }
                    try {
                        const std::string label = mod.name + ": " + str("path", true);
                        auto data = from();
                        if (off) continue;
                        if (!python_disks.count(it->second) && !iso_file(it->second, str("path", true), data, label)) {
                            auto disk = pythondisk::Files::open(it->second);
                            if (!disk) throw std::runtime_error(it->second + ": neither an ISO 9660 disc nor a disk whose file system HIRAKU knows");
                            python_disks[it->second] = std::move(disk);
                        }
                        if (python_disks.count(it->second)) python_disks[it->second]->put(str("path", true), data, label);
                    } catch (const std::exception &e) {
                        fail(e.what());
                    }
                } else if (t.kind == "files") {
                    // a folder of the mod's laid over the game's files as the mod's own folder is, its
                    // files winning over the mod's own; never laid at its own path in the mod's
                    known({"folder", "when"});
                    used.try_emplace("choose", "[[files]]");
                    std::string f = str("folder", true);
                    for (char &c : f)
                        if (c == '\\') c = '/';
                    while (!f.empty() && f.back() == '/') f.pop_back();
                    const std::filesystem::path fp = fs_path(f);
                    if (f.empty() || f[0] == '/' || f[0] == '.' || fp.has_root_name() || f.find("..") != std::string::npos ||
                        f.find(':') != std::string::npos || f.find("/.") != std::string::npos)
                        fail("'folder' is a folder inside the mod's, not hidden (\"alt/ps2-timing\")");
                    std::error_code ec;
                    if (!std::filesystem::is_directory(fs_path(dir + "/" + f), ec)) fail("'folder' " + f + " isn't a folder in the mod's");
                    for (const std::string &o : files_folders)
                        if (modsettings::same_name(o, f)) fail("a second [[files]] for " + f);
                    files_folders.push_back(f);
                    if (!off) chosen.emplace_back(f, t.values.count("when") ? t.values.at("when") : std::string());
                } else if (t.kind == "find") {
                    // a place in the program by its bytes (the PC games: looked for in the game's process)
                    known({"name", "pattern", "offset", "nth", "read", "from", "to"});
                    if (!core().mod_hooks_elsewhere()) fail("[[find]] is the PC games' for now (their program is searched in the game's process)");
                    used.try_emplace("find", "[[find]]");
                    FindSpec f;
                    f.mod = mod.name, f.folder = folder, f.where = where, f.name = ident("name");
                    for (const FindSpec &o : finds)
                        if (o.name == f.name) fail("a second [[find]] '" + f.name + "'");
                    std::string pat = str("pattern", true);
                    for (size_t i = 0; i < pat.size();) {
                        if (std::isspace((unsigned char)pat[i])) {
                            i++;
                            continue;
                        }
                        if (i + 1 >= pat.size()) fail("'pattern' is bytes in hex, and ?? for any byte (\"84 c0 74 ?? 80\")");
                        if (pat[i] == '?' && pat[i + 1] == '?') f.bytes.push_back(0), f.mask.push_back(0);
                        else if (std::isxdigit((unsigned char)pat[i]) && std::isxdigit((unsigned char)pat[i + 1]))
                            f.bytes.push_back((uint8_t)std::stoul(pat.substr(i, 2), nullptr, 16)), f.mask.push_back(0xff);
                        else fail("'pattern' is bytes in hex, and ?? for any byte (\"84 c0 74 ?? 80\")");
                        i += 2;
                    }
                    size_t sure = 0;
                    for (uint8_t m : f.mask) sure += m != 0;
                    if (f.bytes.size() > 256 || sure < 4 || !f.mask.front())
                        fail("'pattern' has at least 4 known bytes, the first one known, 256 at most");
                    if (t.values.count("offset")) f.offset = inum("offset");
                    if (t.values.count("nth")) {
                        f.nth = (int)inum("nth");
                        if (f.nth < 1) fail("'nth' is 1 or more (the n-th place found; left out: it must be the only one)");
                    }
                    const std::string rd = str("read", false);
                    if (rd == "call") f.read = 1;
                    else if (rd == "u32") f.read = 2;
                    else if (!rd.empty()) fail("'read' is \"call\" (where the call or jump there goes) or \"u32\" (the address there)");
                    if (t.values.count("from") != t.values.count("to")) fail("'from' and 'to' go together");
                    if (t.values.count("from")) {
                        f.from = (uint32_t)num("from"), f.to = (uint32_t)num("to");
                        if (f.to <= f.from) fail("'to' is after 'from'");
                    }
                    finds.push_back(std::move(f));
                } else {
                    fail("unknown table [[" + t.kind + "]]");
                }
            }
            settings_as_kept();   // (a mod of settings alone)
            // the mod API: what the mod needs, against what this build has; the program it's for
            auto fail = [&](const std::string &why) { throw std::runtime_error(file + ": " + why); };
            if (!used.empty() && !api)
                fail(used.begin()->second + " is the mod API's: the mod says api = 1 at its top (and requires = [\"" + used.begin()->first + "\"])");
            for (const auto &[cap, table] : used)
                if (std::find(needs.begin(), needs.end(), cap) == needs.end())
                    fail("this mod has " + table + " but its 'requires' doesn't list \"" + cap + "\"" + (needs_given ? "" : " (it has no 'requires')"));
            {
                const std::vector<std::string> have = capabilities();
                std::string missing, all;
                for (const std::string &n : needs)
                    if (std::find(have.begin(), have.end(), n) == have.end()) missing += (missing.empty() ? "" : ", ") + n;
                for (const std::string &h : have) all += (all.empty() ? "" : ", ") + h;
                if (!missing.empty()) {
                    std::string why = "this mod needs " + missing + "; this core/build has none (it has: " + (all.empty() ? "nothing of the mod API" : all) + ")";
                    if (const std::string other = core().mod_other_program(); !other.empty()) {
                        why += ". " + other + " has it: start that one, with --game " + game;
                        g_hand_over = other;
                    }
                    fail(why);
                }
            }
            if (!program.empty()) {
                const std::string path = core().mod_program_file(root, game);
                if (path.empty()) fail("this machine's core doesn't say which program it runs, so 'program' can't be checked");
                std::ifstream f(fs_path(path), std::ios::binary);
                if (!f) fail("can't read the program " + path + " ('program')");
                Sha1 sha;
                char buf[65536];
                while (f.read(buf, sizeof buf) || f.gcount()) sha.add(buf, (size_t)f.gcount());
                const std::string have = sha.hex();
                if (have != program) fail("this mod is for the program whose SHA-1 is " + program + "; this run's (" + path + ") is " + have);
            }
            // A mod for every game changes nothing of any game's: no patch, file, hook or memory (it
            // can't know their addresses or files); it draws, reads the controls, keeps settings and
            // reads messages. So it shares the game's saves (the launcher keeps them so)
            if (any_game) {
                for (const Table &t : tables)
                    if (!t.kind.empty() && t.kind != "setting" && t.kind != "action" && t.kind != "messages")
                        throw std::runtime_error(file + ":" + std::to_string(t.line) + ": a mod for every game (game = \"*\") has [[setting]]s, "
                                                 "[[action]]s and [[messages]] only: it changes nothing of a game's own (" +
                                                 (t.kind == "sound" ? std::string("[sound]") : "[[" + t.kind + "]]") + ")");
                for (const char *cap : {"hook", "memory", "game-script", "game-memory", "game-call", "find"})
                    if (std::find(needs.begin(), needs.end(), cap) != needs.end())
                        fail(std::string("a mod for every game (game = \"*\") can't need \"") + cap + "\": it changes nothing of a game's own");
                if (!program.empty()) fail("a mod for every game (game = \"*\") is for no one program: no 'program'");
            }
            // its hooks' and actions' settings and counters, by name (numbers: a text setting is read
            // by the mod's script and its [[messages]] only)
            auto setting_of = [&](const std::string &name, const std::string &where) -> Setting * {
                for (Setting &s : g_settings)
                    if (s.folder == folder && s.name == name) {
                        if (s.text) throw std::runtime_error(where + ": '" + name + "' is a text setting: this takes a number's or a choice's");
                        return &s;
                    }
                throw std::runtime_error(where + ": no [[setting]] '" + name + "' in this mod");
            };
            // its message sources: the channel as written, or its text setting's value now
            std::vector<std::pair<std::string, std::string>> listen;   // source, channel (made plain)
            for (const modsettings::Messages &m : sources) {
                if (m.source == "local") {   // other programs on this PC: a port (and a token) of the mod's
                    int64_t port = m.port;
                    std::string token;
                    for (const Setting &x : g_settings) {
                        if (x.folder != folder) continue;
                        if (x.name == m.port_setting && !x.text) port = x.value.load();
                        if (x.name == m.token_setting && x.text) token = x.text_value;
                    }
                    if (port < 1024 || port > 65535) {
                        fprintf(stderr, "mods: %s: no local messages: the port %lld isn't from 1024 to 65535\n", mod.name.c_str(), (long long)port);
                        continue;
                    }
                    listen.emplace_back("local", "");
                    g_local.emplace_back((int)port, token);
                    continue;
                }
                std::string channel = m.channel;
                if (!m.setting.empty()) {
                    const Setting *s = nullptr;
                    for (const Setting &x : g_settings)
                        if (x.folder == folder && x.name == m.setting) s = &x;
                    if (!s || !s->text) throw std::runtime_error(m.where + ": 'channel': no text [[setting]] '" + m.setting + "' in this mod (kind = \"text\")");
                    channel = s->text_value;
                }
                std::string why;
                if (!messages::channel_ok(m.source, channel, why)) {
                    // (no feed, one line: the game plays on, the mod with it)
                    fprintf(stderr, "mods: %s: no %s messages: %s%s\n", mod.name.c_str(), m.source.c_str(), why.c_str(),
                            m.setting.empty() ? "" : (" (its setting '" + m.setting + "')").c_str());
                    continue;
                }
                listen.emplace_back(m.source, channel);
            }
            // its script: run once now (its functions defined), refused with the mod if it fails
            int script_id = -1;
            if (!script.empty()) {
                std::string why;
                script_id = modscript::load(mod.name, folder, dir + "/" + script, needs, why);
                if (script_id < 0) fail(why);
            } else if (used.count("script")) {
                fail("a [[hook]] calls a function of the mod's script, and the mod has no script = \"...\"");
            }
            if (!sources.empty() && (script_id < 0 || !modscript::has_on_message(script_id)))
                fail("[[messages]] are given to the mod's script's on_message(m): the mod has " +
                     std::string(script_id < 0 ? "no script = \"...\"" : "no on_message in its script"));
            for (const auto &[source, channel] : listen) {
                modscript::listen(script_id, source, channel);
                g_listen.emplace_back(source, channel);
            }
            int game_script_id = -1;
            if (!game_script.empty()) {
                game_script_id = (int)g_game_scripts.size();
                g_game_scripts.push_back({mod.name, folder, dir + "/" + game_script, needs});
            } else {
                for (const PendingHook &p : hooks)
                    if (!p.h.fn.empty()) fail("a [[hook]] calls a function of the mod's game script, and the mod has no game_script = \"...\"");
            }
            mod_hooks.emplace_back();
            for (PendingHook &p : hooks) {
                p.h.game_script = game_script_id;
                if (!p.call.empty() && !p.h.fn.empty()) {   // (a game script's: looked for in the game's process)
                } else if (!p.call.empty()) {
                    p.h.script = script_id;
                    p.h.ref = modscript::function_ref(script_id, p.call);
                    if (!p.h.ref) throw std::runtime_error(p.h.where + ": its script has no function " + p.call + " (a global one)");
                }
                if (!p.setting.empty()) p.h.setting = setting_of(p.setting, p.h.where);
                if (!p.when_setting.empty()) p.h.when_setting = setting_of(p.when_setting, p.h.where);
                if (!p.count.empty()) {
                    for (Counter &c : g_counters)
                        if (c.folder == folder && c.name == p.count) p.h.counter = &c;
                    if (!p.h.counter) {
                        Counter &c = g_counters.emplace_back();
                        c.mod = mod.name, c.folder = folder, c.name = p.count;
                        p.h.counter = &c;
                    }
                }
                mod_hooks.back().push_back(std::move(p.h));
            }
            for (PendingAction &p : actions) {
                if (p.a.what == Action::Do::call) {
                    if (game_script_id < 0) throw std::runtime_error(p.where + ": an action's call is a function of the mod's game script, and the mod has no game_script = \"...\"");
                    p.a.script = game_script_id;
                    if (!p.setting.empty()) p.a.setting = setting_of(p.setting, p.where);
                } else {
                    p.a.setting = setting_of(p.setting, p.where);
                }
                if (p.a.label.empty()) p.a.label = p.a.name;
                g_actions.push_back(std::move(p.a));
            }
            // its [[find]]s, numbered among all mods', and the tables naming them
            const int find_base = (int)g_finds.size();
            for (FindSpec &f : finds) g_finds.push_back(f);
            auto find_id = [&](const std::string &name, const std::string &where) {
                for (size_t k = 0; k < finds.size(); k++)
                    if (finds[k].name == name) return find_base + (int)k;
                throw std::runtime_error(where + ": no [[find]] '" + name + "' in this mod");
            };
            for (Hook &h : mod_hooks.back()) {
                if (!h.find_at.empty()) h.find_at_id = find_id(h.find_at, h.where);
                if (!h.find_skip.empty()) h.find_skip_id = find_id(h.find_skip, h.where);
            }
            for (size_t k = patches_before; k < g_patches.size(); k++) {
                Patch &q = g_patches[k];
                if (!q.find_name.empty()) q.find = find_id(q.find_name, file);
                if (!q.value_name.empty()) {   // its bytes from its setting, now; and its number for the core
                    q.value_setting = setting_of(q.value_name, file);
                    q.value = (int)g_values.size();
                    g_values.emplace_back(q.value_setting, q.scale);
                    const int64_t v = patch_value(q.value);
                    for (int i = 0; i < q.vsize; i++) q.replace[(size_t)i] = (uint8_t)(v >> (8 * (g_big_endian ? q.vsize - 1 - i : i)));
                }
            }
            // the actions' bindings as the player changed them in its settings file
            for (Action &a : g_actions)
                if (a.setting && a.setting->folder == folder)
                    if (auto it = kv.find("action." + a.name); it != kv.end() && !it->second.empty()) a.binding = it->second;
            // its files: its own folder's, then its chosen [[files]] folders' over them (the first last: it wins)
            if (!any_game) lay_files(dir, mod.name, named, files_folders, "", medium_paths, python_disks);   // (every game's: its folder is its own)
            for (auto c = chosen.rbegin(); c != chosen.rend(); ++c) {
                fprintf(stderr, "mods: %s: the files of %s%s\n", mod.name.c_str(), c->first.c_str(),
                        c->second.empty() ? "" : (" (" + c->second + ")").c_str());
                lay_files(dir, mod.name, named, files_folders, c->first, medium_paths, python_disks);
            }
            if (left_by_when)
                fprintf(stderr, "mods: %s: %d table%s left out by %s 'when'\n", mod.name.c_str(), left_by_when, left_by_when == 1 ? "" : "s",
                        left_by_when == 1 ? "its" : "their");
            for (const std::string &f : files_folders) mod.folders.push_back(f);
            for (const auto &c : chosen) mod.chosen.push_back(c.first);
            g_mods.insert(g_mods.begin(), mod);   // in the list's order
            g_asked.insert(needs.begin(), needs.end());
            // ... and its memory patches before those of the mods after it: patches go in in their
            // order, and the one that finds its 'original' bytes there first is the one in place
            std::rotate(g_patches.begin(), g_patches.begin() + (ptrdiff_t)patches_before, g_patches.end());
        }
        // A patch with no 'original' is written every frame whatever is there: over a patch of a mod
        // before it in the list it would win (and the two be written in turn, the code translated
        // again each time). It is left out, and said
        // Two with 'original' over the same bytes: the first that finds its bytes goes in (said, as a
        // warning). One of them tied to a [[rate]] (put in and taken out each picture): the two would
        // undo each other every picture, so the one after is left out, and said
        for (size_t i = 0; i < g_patches.size(); i++)
            for (size_t j = 0; j < i && !g_patches[i].under; j++) {
                Patch &a = g_patches[j], &b = g_patches[i];
                if (a.mod == b.mod || a.module != b.module || a.under || a.find >= 0 || b.find >= 0) continue;
                if (!((uint64_t)a.address < (uint64_t)b.address + b.replace.size() && (uint64_t)b.address < (uint64_t)a.address + a.replace.size()))
                    continue;
                if (b.original.empty()) {
                    b.under = true;
                    fprintf(stderr, "mods: %s: its patch at 0x%08x is left out: %s, before it in the list, changes the same bytes\n",
                            b.mod.c_str(), b.address, a.mod.c_str());
                } else if (a.while_rate || b.while_rate) {
                    b.under = true;
                    fprintf(stderr, "mods: %s: its patch at 0x%08x is left out: %s, before it in the list, changes the same bytes and one of the two "
                                    "is put in and taken out with a [[rate]] (they would undo each other every picture)\n",
                            b.mod.c_str(), b.address, a.mod.c_str());
                } else {
                    fprintf(stderr, "mods: %s: its patch at 0x%08x overlaps %s's (before it in the list): where both fit, %s's goes in\n", b.mod.c_str(),
                            b.address, a.mod.c_str(), a.mod.c_str());
                }
            }
        // the mods that change the game's rate: each goes in whole or not at all (Gate)
        auto gate = [](const std::string &name) {
            if (g_gates.count(name)) return;
            const int n = (int)g_gates.size();
            g_gates[name].group = n;
        };
        for (const Rate &r : g_rates) gate(r.mod);
        for (const Patch &p : g_patches)
            if (p.while_rate) gate(p.mod);
        for (auto &d : python_disks) d.second->finish();
        // the hooks, in the list's order (its first mod's first): several at one instruction run so.
        // Where the core runs them elsewhere (the PC games' process), kept for it (hook_specs)
        if (!mod_hooks.empty() && core().mod_hooks_elsewhere())
            for (auto m = mod_hooks.rbegin(); m != mod_hooks.rend(); ++m)
                for (Hook &h : *m) g_away.emplace_back(std::move(h));
        else if (!mod_hooks.empty())
            for (auto m = mod_hooks.rbegin(); m != mod_hooks.rend(); ++m)
                for (Hook &h : *m) {
                    Hook &kept = g_hooks.emplace_back(std::move(h));
                    std::string why;
                    if (!core().mod_hook(kept.at, run_hook, &kept, kept.where, why)) throw std::runtime_error(kept.where + ": " + why);
                }
        // --mod-setting: this run's values, each set as its mod was read (before its `when`s): here,
        // a name no mod has, or two mods have, refuses the run
        for (const auto &[name, value] : g_overrides) {
            int n = 0;
            for (Setting &s : g_settings) n += s.name == name || s.folder + "/" + s.name == name;
            if (!n) throw std::runtime_error("--mod-setting " + name + ": no mod here has a setting of that name");
            if (n > 1) throw std::runtime_error("--mod-setting " + name + ": two mods have one: give it as FOLDER/" + name);
        }
    } catch (const std::exception &e) {
        err = e.what();
        g_listen.clear();
        g_local.clear();
        return false;
    }
    // the message sources the mods asked for, read from now on (each once, whichever mods asked)
    for (const auto &[source, channel] : g_listen)
        if (source != "local") messages::start(source, channel);
    for (const auto &[port, token] : g_local) messages::start_local(port, token);
    return true;
}

void display_rate(double hz) { g_display_hz = hz; }

namespace {

// A patch's 'original' at m, its carried bytes (mask: docs/MODS.md, "??")
bool carried_match(const uint8_t *m, const Patch &p) {
    const size_t n = p.original.size();
    if (p.mask.empty()) return memcmp(m, p.original.data(), n) == 0;
    for (size_t k = 0; k < n; k++)
        if (p.mask[k] && m[k] != p.original[k]) return false;
    return true;
}

// A mod waiting to go in whole (Gate): nothing of it in place yet
bool held(const std::string &mod) {
    if (g_gates.empty()) return false;
    const auto it = g_gates.find(mod);
    return it != g_gates.end() && !it->second.whole;
}

// The program a mod's patches are looked for in, as the log names it: its folder and file
// ("JAA/bm2dx.exe": a PC game's revision is its folder's name); empty when the core doesn't say
std::string program_label() {
    const std::string path = core().mod_program_file(g_root, g_game);
    if (path.empty()) return {};
    std::string p = path;
    for (char &c : p)
        if (c == '\\') c = '/';
    const size_t last = p.find_last_of('/');
    const size_t before = last == std::string::npos || last == 0 ? std::string::npos : p.find_last_of('/', last - 1);
    return before == std::string::npos ? p : p.substr(before + 1);
}

// Each frame, before the rates and patches: the gated mods' patches seen fitting in the machine's
// memory (a core whose memory mods can't reach tells them: patch_fits), each mod whole once all
// are; and the log's line for a mod still not whole once the game has shown kGateSeconds of pictures
void gates_frame() {
    if (g_gates.empty()) return;
    if (!core().frame_repeated()) g_shown++;
    const bool look = core().mod_memory();
    for (auto &[name, g] : g_gates) {
        if (g.whole) continue;
        size_t n = 0, fit = 0;
        for (Patch &p : g_patches) {
            if (p.mod != name || p.under || p.original.empty()) continue;
            n++;
            if (!p.fits && look && p.module.empty()) {
                const size_t k = p.original.size();
                const uint8_t *m = core().mem(p.address, (uint32_t)k);
                p.fits = m && (carried_match(m, p) || memcmp(m, p.replace.data(), k) == 0);
            }
            fit += p.fits;
        }
        if (fit == n) {
            g.whole = true;
            if (g.said)
                fprintf(stderr, "mods: %s: all its patches' bytes found at last (frame %llu): in use from here on\n", name.c_str(),
                        (unsigned long long)core().frame_count());
            else
                fprintf(stderr, "mods: %s: its %zu patches' bytes all found (frame %llu): in use\n", name.c_str(), n,
                        (unsigned long long)core().frame_count());
            continue;
        }
        if (g.said || (double)g_shown < kGateSeconds * core().native_rate()) continue;
        g.said = true;
        std::string says;
        for (const Mod &m : g_mods)
            if (m.name == name && !m.says.empty()) says = "the mod says \"" + m.says + "\"";
        const std::string prog = program_label();
        const std::string why = prog.empty() && says.empty() ? "" : " (" + prog + (prog.empty() || says.empty() ? "" : "; ") + says + ")";
        if (!fit)
            fprintf(stderr, "mods: %s: made for another program: its %zu patches' bytes not found in this one%s: left out, the game as it is\n",
                    name.c_str(), n, why.c_str());
        else
            fprintf(stderr,
                    "mods: %s: only %zu of its %zu patches' bytes found in this program%s, the rest not found in %.0f seconds: "
                    "left out as a whole until they are (made for another program?)\n",
                    name.c_str(), fit, n, why.c_str(), kGateSeconds);
    }
}

}  // namespace

void patch_fits(const MemoryPatch &mp) {
    for (Patch &p : g_patches)
        if (p.mod == mp.mod && p.address == mp.address && p.module == mp.module) p.fits = true;
}

void frame() {
    gates_frame();
    for (Rate &r : g_rates) {
        if (r.refused || core().frame_repeated()) continue;
        bool known;
        bool want = r.when.step(r.on, [](uint32_t a) { return core().mem(a, 4); }, known);
        if (!known) continue;
        if (held(r.mod)) want = false;   // (its mod not whole: Gate)
        // hz = "display": follow the display (a window moved to another one)
        const double asked = r.times ? r.times * core().native_rate() : r.hz > 0 ? r.hz : g_display_hz > 30 ? g_display_hz : kDisplayFallbackHz;
        // ... at a whole fraction of it while the game's pictures take longer than its refreshes
        // (host/ratestep.h; not hz = "x2": its game counts its charts in its frames), for the run
        if (want && r.on && !r.times)
            if (const double ms = core().picture_ms(); ms > 0) {
                const int k = hk::host::rate_divisor(asked, ms, core().native_rate());
                if (k > r.div) {
                    r.div = k;
                    char a[16], b[16];
                    snprintf(a, sizeof a, "%.0f", asked / k), snprintf(b, sizeof b, "%.1f", ms);
                    fprintf(stderr, "mods: %s: the game's pictures take %s ms, too long for %.0f Hz: at %s Hz (%.0f / %d) from here on\n",
                            r.mod.c_str(), b, asked / (k - 1), a, asked, k);
                    modscript::notice({r.mod, hk::lang::later(HK_N("boxes", "This PC draws the game at %1 Hz, not %2: its pictures take %3 ms"),
                                                              {a, std::to_string((int)std::lround(asked)), b})});
                }
            }
        const double hz = r.times ? asked : asked / r.div;
        if (want == r.on && (!want || hz == r.now)) continue;
        if (!core().set_vsync_rate(want ? hz : 0)) {
            fprintf(stderr, "mods: %s: this machine's core can't change its vsync rate ([[rate]] ignored)\n", r.mod.c_str());
            r.refused = true;
            continue;
        }
        r.on = want;
        r.now = want ? hz : 0;
        fprintf(stderr, "mods: %s: frame %llu, vsync at %s\n", r.mod.c_str(), (unsigned long long)core().frame_count(),
                want ? (std::to_string(hz) + " Hz").c_str() : "the machine's own rate");
    }
    bool rate_on = false;
    double rate_hz = 0;
    for (const Rate &r : g_rates)
        if (r.on) rate_on = true, rate_hz = r.now;
    // the coming frame: a cabinet tick when the time owed reaches a cabinet frame
    if (rate_on) {
        g_owed += core().native_rate() / rate_hz;
        g_tick = g_owed >= 1 - 1e-9;
        if (g_tick) g_owed -= 1;
    } else {
        g_owed = 0;
        g_tick = true;
    }
    // [[text]]: looked for once a second until found, then patches as any
    const uint64_t f = core().frame_count();
    for (Text &x : g_texts) {
        if (x.done || f < x.look_at) continue;
        x.look_at = f + 60;
        if (!x.t.to) {
            fprintf(stderr, "mods: %s: a [[text]] on this machine needs 'from' and 'to' (where to look) (%s)\n", x.t.mod.c_str(),
                    x.t.line.c_str());
            x.done = true;
            continue;
        }
        const uint8_t *m = core().mem((uint32_t)x.t.from, (size_t)(x.t.to - x.t.from));
        if (!m) continue;
        std::string why;
        const auto found = find_text(x.t, m, (size_t)(x.t.to - x.t.from), (uint32_t)x.t.from, &why);
        if (found.empty() && why.empty()) continue;   // not loaded yet
        x.done = true;
        if (!why.empty()) {
            fprintf(stderr, "mods: %s: %s\n", x.t.mod.c_str(), why.c_str());
            continue;
        }
        for (const MemoryPatch &mp : found) {
            Patch p;
            p.mod = mp.mod, p.address = mp.address, p.original = mp.original, p.replace = mp.replace;
            g_patches.push_back(std::move(p));
        }
    }
    for (Patch &p : g_patches) {
        if (p.done || p.under || !p.module.empty()) continue;   // (a module's: the PC games' process puts it in)
        if (held(p.mod)) continue;                              // its mod not whole yet (Gate): nothing of it
        if (p.find >= 0) continue;                              // (a find's: the PC games' process)
        if (p.value >= 0) {   // its setting moved: its bytes made again, rewritten where the old ones are
            const int64_t v = patch_value(p.value);
            std::vector<uint8_t> now(p.replace.size());
            for (int i = 0; i < p.vsize; i++) now[(size_t)i] = (uint8_t)(v >> (8 * (g_big_endian ? p.vsize - 1 - i : i)));
            if (now != p.replace) {
                auto *m = const_cast<uint8_t *>(core().mem(p.address, (uint32_t)p.vsize));
                if (m && memcmp(m, p.replace.data(), p.replace.size()) == 0) {
                    memcpy(m, now.data(), now.size());
                    core().code_changed(p.address, (uint32_t)p.vsize);
                }
                p.replace = now;
            }
        }
        if (p.per_picture && rate_on) {   // a cabinet frame's time: the rate's picture's
            float f;
            memcpy(&f, p.original.data(), 4);
            f = (float)(f * core().native_rate() / rate_hz);
            if (memcmp(&f, p.replace.data(), 4) != 0) {   // a new rate: the last one's value out first
                auto *m = const_cast<uint8_t *>(core().mem(p.address, 4));
                if (m && memcmp(m, p.replace.data(), 4) == 0 && memcmp(p.replace.data(), p.original.data(), 4) != 0) {
                    memcpy(m, p.original.data(), 4);
                    core().code_changed(p.address, 4);
                }
                memcpy(p.replace.data(), &f, 4);
            }
        }
        if (p.while_rate && (!rate_on || (p.between_ticks && g_tick))) {   // the original back, if the patch is there
            const size_t n = p.original.size();
            auto *m = const_cast<uint8_t *>(core().mem(p.address, (uint32_t)n));
            // (with "??": only once it went in here, those bytes kept as they were; never the pattern's 0s)
            if (m && memcmp(m, p.replace.data(), n) == 0 && (p.mask.empty() || p.kept)) {
                memcpy(m, p.original.data(), n);
                core().code_changed(p.address, (uint32_t)n);
            }
            continue;
        }
        const size_t n = p.replace.size();
        auto *m = const_cast<uint8_t *>(core().mem(p.address, (uint32_t)n));
        if (!m || memcmp(m, p.replace.data(), n) == 0) continue;   // not mapped, or in place
        if (!p.original.empty() && !carried_match(m, p)) continue;   // not loaded (yet): wait
        for (size_t k = 0; k < p.mask.size(); k++)   // the bytes at its "??" as they are: what goes back
            if (!p.mask[k]) p.original[k] = m[k], p.kept = true;
        memcpy(m, p.replace.data(), n);
        core().code_changed(p.address, (uint32_t)n);
        if (!p.logged) {
            fprintf(stderr, "mods: %s: patch at 0x%08x (%zu bytes) in place\n", p.mod.c_str(), p.address, n);
            p.logged = true;
        }
        if (p.once) p.done = true;
    }
}

namespace {
int gate_group(const std::string &mod) {
    const auto it = g_gates.find(mod);
    return it == g_gates.end() ? -1 : it->second.group;
}
}  // namespace

std::vector<MemoryPatch> memory_patches() {
    std::vector<MemoryPatch> out;
    for (const Patch &p : g_patches)
        if (!p.while_rate && !p.under) out.push_back({p.mod, p.address, p.module, p.original, p.replace, p.once, gate_group(p.mod), p.find, p.value, p.mask});
    return out;
}

std::vector<RatePatch> rate_patches() {
    std::vector<RatePatch> out;
    for (const Patch &p : g_patches)
        if (p.while_rate && p.module.empty() && !p.under)
            out.push_back({{p.mod, p.address, p.module, p.original, p.replace, false, gate_group(p.mod), -1, -1, p.mask}, p.between_ticks, p.per_picture});
    return out;
}

std::vector<uint32_t> rate_words() {
    std::vector<uint32_t> out;
    for (const Rate &r : g_rates) {
        if (!r.when.always) out.push_back(r.when.address);
        if (r.when.gated) out.push_back(r.when.gate);
    }
    return out;
}

int chart_times(int *group) {
    int k = 1;
    if (group) *group = -1;
    for (const Rate &r : g_rates)
        if (r.chart_times > k) {
            k = r.chart_times;
            if (group) *group = gate_group(r.mod);
        }
    return k;
}

std::vector<TextPatch> text_patches() {
    std::vector<TextPatch> out;
    for (Text &x : g_texts) out.push_back(x.t), x.done = true;   // the core's to look for now, not frame()'s
    return out;
}

std::vector<MemoryPatch> find_text(const TextPatch &t, const uint8_t *mem, size_t n, uint32_t base, std::string *why) {
    std::vector<MemoryPatch> out;
    const size_t len = t.find.size(), u = t.unit == 2 ? 2 : 1;
    auto zero = [&](size_t at) { return !mem[at] && (u == 1 || !mem[at + 1]); };   // a zero unit at `at`
    size_t places = 0, tight = SIZE_MAX;
    for (size_t i = (u - (base % u)) % u; i + len + u <= n; i += u) {
        if (mem[i] != t.find[0] || (i >= u && !zero(i - u)) || !zero(i + len) || memcmp(mem + i, t.find.data(), len)) continue;
        places++;
        // its room: the string, its zero and the zeros after it (up to the next string), a zero kept
        size_t room = len;
        while (i + room + u <= n && zero(i + room) && room < len + 256) room += u;
        const size_t w = std::max(len, t.replace.size() + u);
        if (w > room) {
            tight = std::min(tight, room - u);
            continue;
        }
        MemoryPatch p;
        p.mod = t.mod, p.address = base + (uint32_t)i;
        p.original.assign(mem + i, mem + i + w);
        p.replace = t.replace;
        p.replace.resize(w, 0);
        out.push_back(std::move(p));
    }
    char a[96];
    if (places > 1 && !t.every) {
        snprintf(a, sizeof a, "found in %zu places (give 'from' and 'to', or every = true)", places);
        *why = "\"" + t.label + "\" " + a + " (" + t.line + ")";
        out.clear();
    } else if (out.empty() && places) {
        snprintf(a, sizeof a, "has room for %zu bytes, the replacement is %zu", tight, t.replace.size());
        *why = "\"" + t.label + "\" " + a + " (" + t.line + ")";
    }
    return out;
}

bool to_utf16(const std::string &utf8, std::vector<uint8_t> &out) {
    out.clear();
    for (size_t i = 0; i < utf8.size();) {
        const unsigned char c = (unsigned char)utf8[i];
        const int n = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
        if (!n || i + (size_t)n > utf8.size()) return false;
        uint32_t cp = n == 1 ? c : n == 2 ? c & 0x1f : n == 3 ? c & 0x0f : c & 0x07;
        for (int k = 1; k < n; k++) {
            const unsigned char x = (unsigned char)utf8[i + (size_t)k];
            if ((x & 0xc0) != 0x80) return false;
            cp = cp << 6 | (x & 0x3f);
        }
        static const uint32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
        if (cp < least[n] || cp > 0x10ffff || (cp >= 0xd800 && cp < 0xe000)) return false;   // overlong, past Unicode, a surrogate
        auto put = [&](uint32_t w) { out.push_back((uint8_t)w), out.push_back((uint8_t)(w >> 8)); };
        if (cp >= 0x10000) put(0xd800 + ((cp - 0x10000) >> 10)), put(0xdc00 + ((cp - 0x10000) & 0x3ff));
        else put(cp);
        i += (size_t)n;
    }
    return true;
}

std::vector<FontFallback> font_fallbacks() {
    std::vector<std::pair<size_t, FontFallback>> v = g_fonts;
    std::stable_sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<FontFallback> out;
    for (auto &[k, f] : v) out.push_back(std::move(f));
    return out;
}

std::vector<std::pair<std::string, std::string>> folder_files() {
    return {g_folder_files.begin(), g_folder_files.end()};
}

std::vector<std::pair<std::string, std::string>> added_files() {
    std::vector<std::pair<std::string, std::string>> v;
    for (const auto &[low, file] : g_added_files) v.push_back(file);
    return v;
}

std::vector<std::string> folders() {
    std::vector<std::string> f;
    for (const Mod &m : g_mods) f.push_back(m.dir);
    return f;
}

std::vector<SoundLevel> sound_levels() { return {g_sound_levels.rbegin(), g_sound_levels.rend()}; }

std::vector<Layer> layers() {
    std::vector<Layer> out;
    for (const Mod &m : g_mods) {
        for (const std::string &c : m.chosen) {
            Layer l{m.dir + "/" + c, {}};
            for (const std::string &f : m.folders)   // (a [[files]] folder inside this one)
                if (f.size() > c.size() && f[c.size()] == '/' && modsettings::same_name(f.substr(0, c.size()), c)) l.left_out.push_back(f.substr(c.size() + 1));
            out.push_back(std::move(l));
        }
        out.push_back({m.dir, m.folders});
    }
    return out;
}

std::vector<std::string> describe() {
    std::vector<std::string> d;
    for (const Mod &m : g_mods) d.push_back(m.name + (m.version.empty() ? "" : " " + m.version) + " (" + m.dir + ")");
    return d;
}

// ---- the mod API ----------------------------------------------------------------------------

std::vector<std::string> capabilities() {
    std::vector<std::string> c = core().mod_capabilities();
    c.push_back("settings");   // (the shell's: settings files, read by hooks)
    c.push_back("script");     // ... a script (host/modscript.h), the controls the game is given
    c.push_back("input");
    c.push_back("choose");     // ... files and patches chosen by a setting (`when`, [[files]], `choices`)
    c.push_back("messages");   // ... a message source read for the mod's script ([[messages]], host/messages.h)
    c.push_back("files");      // ... a script's text files (hk.file: its own folder's, the player's beside its settings)
    c.push_back("press");      // ... the game's controls pressed by a script (hk.press, as a macro's; hk.controls_read)
    if (core().mod_memory()) c.push_back("memory");   // ... and the machine's memory, where it's its own
    for (const std::string &o : g_offered)
        if (std::find(c.begin(), c.end(), o) == c.end()) {
            c.push_back(o);
            if (o == "actions") c.push_back("quiet");   // ... and with them, actions that show no box (notify = false)
        }
    return c;
}

bool asked(const std::string &capability) { return g_asked.count(capability) > 0; }

const std::string &game() { return g_game; }

std::string data_dir(const std::string &folder) {
    if (g_settings_dir.empty() || folder.empty()) return {};
    return settings_dir_of(folder) + "/" + folder;
}

void offer(const std::string &capability) {
    if (std::find(g_offered.begin(), g_offered.end(), capability) == g_offered.end()) g_offered.push_back(capability);
}

std::string api_text(const std::string &root, const std::string &game) {
    core().mod_for(root, game);
    std::string s = "mod API " + std::to_string(API) + "\ncapabilities:";
    for (const std::string &c : capabilities()) s += " " + c;
    std::string regs;
    for (const std::string &r : core().mod_registers()) regs += " " + r;
    s += "\nregisters:" + (regs.empty() ? std::string(" none") : regs);
    s += std::string("\nmemory: ") + (core().mod_big_endian() ? "big-endian" : "little-endian");
    const std::string path = core().mod_program_file(root, game);
    if (!path.empty()) {
        std::ifstream f(fs_path(path), std::ios::binary);
        if (f) {
            Sha1 sha;
            char buf[65536];
            while (f.read(buf, sizeof buf) || f.gcount()) sha.add(buf, (size_t)f.gcount());
            s += "\nprogram: " + sha.hex() + " (" + path + ")";
        } else {
            s += "\nprogram: " + path + " (not there)";
        }
    }
    if (const std::string other = core().mod_other_program(); !other.empty()) s += "\nanother program of this core's: " + other;
    return s + "\n";
}

void override_setting(const std::string &spec) {
    const size_t eq = spec.find('=');
    g_overrides.emplace_back(spec.substr(0, eq), eq == std::string::npos ? std::string() : spec.substr(eq + 1));
}

bool hand_over(int argc, char **argv, const std::string &game) {
    if (g_hand_over.empty()) return false;
#ifdef _WIN32
    (void)argc, (void)argv, (void)game;
    return false;
#else
    const std::string exe = sys::exe_path();
    if (exe.empty()) return false;
    const std::string path = exe.substr(0, exe.rfind('/') + 1) + g_hand_over;
    if (access(path.c_str(), X_OK) != 0) return false;
    std::vector<std::string> args = {path};
    bool has_game = false;
    for (int k = 1; k < argc; k++) has_game |= !strcmp(argv[k], "--game") || !strcmp(argv[k], "-game");
    if (!has_game) args.insert(args.end(), {"--game", game});
    for (int k = 1; k < argc; k++) args.push_back(argv[k]);
    std::vector<char *> a;
    for (std::string &s : args) a.push_back(s.data());
    a.push_back(nullptr);
    fprintf(stderr, "mods: the run goes on in %s\n", path.c_str());
    fflush(stdout);
    fflush(stderr);
    execv(path.c_str(), a.data());
    fprintf(stderr, "mods: %s couldn't be started: %s\n", path.c_str(), strerror(errno));
    return false;
#endif
}

std::vector<std::string> action_bindings() {
    std::vector<std::string> b;
    for (const Action &a : g_actions) b.push_back(a.binding);
    return b;
}

std::string action_name(size_t id) { return id < g_actions.size() ? g_actions[id].mod + ": " + g_actions[id].name : std::string(); }

int action_named(const std::string &name) {
    int found = -1, n = 0;
    for (size_t k = 0; k < g_actions.size(); k++) {
        if (g_actions[k].folder + "/" + g_actions[k].name == name) return (int)k;
        if (g_actions[k].name == name) found = (int)k, n++;
    }
    return n == 1 ? found : n ? -2 : -1;
}

std::vector<std::string> action(size_t id, bool down, bool repeat) {
    if (id >= g_actions.size()) return {};
    const Action &a = g_actions[id];
    if (a.what == Action::Do::call) {   // the game script's fn(down), at the game's next picture
        if (repeat) return {};
        std::lock_guard<std::mutex> lock(g_action_calls_lock);
        if (g_action_calls.size() < 64) g_action_calls.push_back({a.script, a.call, down});
        return {};
    }
    if (!down && a.what != Action::Do::hold) return {};
    Setting &s = *a.setting;
    const int64_t was = s.value.load();
    int64_t v = was;
    switch (a.what) {
    case Action::Do::hold:
        if (repeat) return {};
        v = down ? s.max : s.min;
        break;
    case Action::Do::call: break;
    case Action::Do::up: v = std::min(s.max, was + s.step); break;
    case Action::Do::down: v = std::max(s.min, was - s.step); break;
    case Action::Do::toggle:
        if (repeat) return {};
        v = was == s.min ? s.max : s.min;
        break;
    }
    if (v != was) {
        s.value = v;
        save_settings(s.folder);
        fprintf(stderr, "mods: %s: %s = %s (%s)%s\n", s.mod.c_str(), s.name.c_str(), shown(s).c_str(), a.name.c_str(),
                s.chooses ? (std::string(": the files and patches it chooses change ") + kNextStart).c_str() : "");
    }
    // (said even when it's at its end: the player sees where it is)
    if (s.chooses) {
        // a quiet action (notify = false) still says this once it changed: no mod can show that the
        // files and patches change only at the next start (as hk.set_setting's change says it)
        if (!a.notify && v == was) return {};
        return {s.mod, s.label + ": " + shown(s), kNextStartSaid};
    }
    if (!a.notify) return {};   // the mod shows its values itself
    return {s.mod, s.label + ": " + shown(s)};
}

std::vector<std::pair<std::string, int64_t>> settings() {
    std::vector<std::pair<std::string, int64_t>> out;
    for (const Setting &s : g_settings) out.emplace_back(s.folder + "/" + s.name, s.value.load());
    return out;
}

std::vector<std::pair<std::string, uint64_t>> counters() {
    std::vector<std::pair<std::string, uint64_t>> out;
    for (const Counter &c : g_counters) out.emplace_back(c.folder + "/" + c.name, c.n.load());
    return out;
}

bool setting_value(const std::string &folder, const std::string &name, int64_t &value) {
    for (const Setting &s : g_settings)
        if (s.folder == folder && s.name == name && !s.text) {
            value = s.value.load();
            return true;
        }
    return false;
}

bool setting_text(const std::string &folder, const std::string &name, std::string &text) {
    for (const Setting &s : g_settings)
        if (s.folder == folder && s.name == name && s.text) {
            text = s.text_value;
            return true;
        }
    return false;
}

bool set_setting(const std::string &folder, const std::string &name, int64_t value, int64_t &now) {
    for (Setting &s : g_settings)
        if (s.folder == folder && s.name == name && !s.text) {
            now = std::clamp(value, s.min, s.max);
            if (s.value.exchange(now) != now) {
                save_settings(folder);
                fprintf(stderr, "mods: %s: %s = %s (its script)%s\n", s.mod.c_str(), s.name.c_str(), shown(s).c_str(),
                        s.chooses ? (std::string(": the files and patches it chooses change ") + kNextStart).c_str() : "");
                if (s.chooses) modscript::notice({s.mod, s.label + ": " + shown(s), kNextStartSaid});
            }
            return true;
        }
    return false;
}

uint64_t counter_value(const std::string &folder, const std::string &name) {
    for (const Counter &c : g_counters)
        if (c.folder == folder && c.name == name) return c.n.load();
    return 0;
}

std::vector<HookSpec> hook_specs() {
    std::vector<HookSpec> out;
    for (const Hook &h : g_away) {
        HookSpec s;
        s.mod = h.mod, s.where = h.where, s.at = h.at, s.original = h.original;
        s.op = h.op == Hook::Op::add ? HookSpec::Op::add : h.op == Hook::Op::sub ? HookSpec::Op::sub : h.op == Hook::Op::count ? HookSpec::Op::count
                                                                                                                                  : HookSpec::Op::set;
        s.reg = h.target.reg, s.address = h.target.addr, s.size = h.target.size;
        s.follows = h.setting != nullptr;
        s.value = h.setting ? 0 : (h.scale != 1 ? std::llround((double)h.imm * h.scale) : h.imm);
        s.when = h.when;
        s.when_reg = h.when_at.reg, s.when_address = h.when_at.addr, s.when_size = h.when_at.size;
        s.min = h.min, s.max = h.max;
        if (h.op == Hook::Op::call) s.op = HookSpec::Op::call;
        if (h.op == Hook::Op::none) s.op = HookSpec::Op::none;
        s.skip_to = h.skip_to, s.ret = h.ret, s.pop = h.pop, s.base = h.base, s.when_base = h.when_base;
        s.fn = h.fn, s.counter = h.count_name, s.script = h.game_script;
        s.find_at = h.find_at_id, s.find_skip = h.find_skip_id, s.when_setting = h.when_setting != nullptr;
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<GameScript> game_scripts() { return g_game_scripts; }

std::vector<FindSpec> find_specs() { return g_finds; }

int64_t patch_value(int value) {
    if (value < 0 || (size_t)value >= g_values.size()) return 0;
    const auto &[s, scale] = g_values[(size_t)value];
    const int64_t v = s->value.load(std::memory_order_relaxed);
    return scale != 1 ? std::llround((double)v * scale) : v;
}

std::vector<ActionCall> take_action_calls() {
    std::lock_guard<std::mutex> lock(g_action_calls_lock);
    std::vector<ActionCall> out;
    out.swap(g_action_calls);
    return out;
}

int64_t hook_when_value(size_t i) {
    if (i >= g_away.size() || !g_away[i].when_setting) return 0;
    return g_away[i].when_setting->value.load(std::memory_order_relaxed);
}

int64_t hook_operand(size_t i) {
    if (i >= g_away.size()) return 0;
    const Hook &h = g_away[i];
    const int64_t v = h.setting ? h.setting->value.load(std::memory_order_relaxed) : h.imm;
    return h.scale != 1 ? std::llround((double)v * h.scale) : v;
}

void hook_counted(size_t i, uint64_t n) {
    if (i >= g_away.size() || !g_away[i].counter || n <= g_away[i].away_runs) return;
    g_away[i].counter->n.fetch_add(n - g_away[i].away_runs, std::memory_order_relaxed);
    g_away[i].away_runs = n;
}

void report() {
    modscript::report();
    for (const std::string &l : messages::report_lines()) fprintf(stderr, "mods: messages: %s\n", l.c_str());
    messages::stop();   // (at exit: the sources' threads ended)
    for (const Counter &c : g_counters)
        fprintf(stderr, "mods: %s: count %s = %llu\n", c.mod.c_str(), c.name.c_str(), (unsigned long long)c.n.load());
    for (const Setting &s : g_settings) fprintf(stderr, "mods: %s: %s = %s at the end\n", s.mod.c_str(), s.name.c_str(), shown(s).c_str());
    for (const Rate &r : g_rates)   // (a rate stepped down: the log answers why the game ran slower than the display)
        if (r.div > 1)
            fprintf(stderr, "mods: %s: the rate stepped down to a %s of the asked rate (the game's pictures took too long for it)\n",
                    r.mod.c_str(), r.div == 2 ? "half" : r.div == 3 ? "third" : r.div == 4 ? "quarter" : "fraction");
}

void clear() {
    g_patches.clear();
    g_texts.clear();
    g_fonts.clear();
    g_rates.clear();
    g_mods.clear();
    g_sound_levels.clear();
    g_folder_files.clear();
    g_added_files.clear();
    g_listed.clear();
    g_actions.clear();
    g_counters.clear();
    g_settings.clear();
    g_overrides.clear();
    g_hand_over.clear();
    g_gates.clear();
    g_away.clear();
    g_game_scripts.clear();
    g_finds.clear();
    g_values.clear();
    {
        std::lock_guard<std::mutex> lock(g_action_calls_lock);
        g_action_calls.clear();
    }
    g_shown = 0;
    messages::stop();
    messages::feed().clear();
    g_listen.clear();
    g_local.clear();
    g_any_game.clear();
    g_asked.clear();
    modscript::clear();
    // (g_hooks: the core may still hold them; kept)
}

}  // namespace hk::mods
