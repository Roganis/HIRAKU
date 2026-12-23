// SPDX-License-Identifier: GPL-3.0-or-later
// The PC games' core (PLAN.md section 30): pop'n music 15 on, Konami's own Windows programs, run as
// they are (on Linux under Wine, on Windows directly) as a machine for HIRAKU's shell
// (runtime/main.cpp: hiraku-pc --game ID). HIRAKU's ezusb.dll and libacio.dll (runtime/pc/) take
// the place of Konami's in a copy of the program folder, and this core is the cabinet they talk to
// through a shared file (runtime/pc/link.h): the controls in, the lamps and the game's pictures out.
// The pictures come in lockstep: the game draws one and waits; the shell shows it in HIRAKU's window
// (scale, full screen, the CRT pictures, the beam simulator) and lets the next one start when its
// pacing says so, as for an emulated machine: the game reads its controls as the shell's frame
// starts and its picture goes to the next refresh. The game's own window stays hidden. Its sound
// is mixed by HIRAKU's DirectSound in the DLL (runtime/pc/dsound.c), 735 frames (44.1 kHz) with
// each picture, and played through HIRAKU's sound output like an emulated machine's.
//
// Options of its own: --wine PROGRAM (Linux: the Wine to run it with, default `wine` from the PATH),
// --game-ahead (the game draws its next picture while the shell shows this one: a frame's more
// time to draw, a frame later on the screen), and e-AMUSEMENT's, as spice2x's (shell/eaoptions.h): -url, -card0 / -card1. Without -url the
// e-AMUSEMENT server is HIRAKU's own (runtime/eamuse/server.h, pop'n 9-14's), on this machine,
// with the pop'n games' shared folder (one card for all); the DLL leads the game's network library
// to it (runtime/pc/net.c). HK_PC_EA_LOG=1 prints each call in clear.
//
// dumps/<ID>/machine.txt (tools/ingest.py) says where the game is:
//   core=pc, family=pcpopn
//   exe=popn15.exe          the program
//   program=PATH            its folder (prog/<date>), copied into the save folder to run
//   data=PATH               the game's data, read where it is
//   drive=D:\popn15         where the game looks for its folders (program: <drive>\prog\<date>)
//   save_drive=E:\          its backup drive, a folder in the save folder
//   save_drive2=F:\         a second backup drive (beatmania IIDX 9th style), another folder there
//   data_as=..\data         the name the game gives its data folder (default <drive>\data)
//   board=c02               the C02 cabinet's board (runtime/pc/ezusb_c02.c, IIDX: family=iidx), not pop'n's
//   board=c02-driver        the same board under its driver (runtime/pc/ezusb_dev.c, IIDX RED: PLAN.md
//                           section 36), started from HIRAKU's RtEffect.dll; Konami's ezusb.dll kept
//   board=c33               the C33 cabinet's boards and touch panel (runtime/pc/ezusb_c33.c: Konami's ee'MALL
//                           1st Avenue station, family=eemall): HIRAKU's ezusb.dll and ezusb_video.dll
//   security=MODEL A:B:C    its security plug: the game's model code and the boot's seeds
//   sidcode=E11:J:A:D       the cabinet's software id, written as ..\sidcode.txt from the program
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <ctime>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

// (before windows.h: its near and far macros)
#include "hiraku/scroll_guess.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#else
#include <cerrno>
#include <csignal>
#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

#include "host/directsound.h"
#include "host/effector.h"
#include "host/input.h"
#include "host/macro.h"
#include "host/mods.h"
#include "shell/screens.h"
#include "shell/gamewords.h"
#include "host/modscript.h"
#include "host/pacing.h"
#include "host/window.h"
#include "host/gpupicture.h"
#include "host/popnio.h"
#include "host/readers.h"
#include "host/script.h"
#include "pc/link.h"
#include "pc/hooklist.h"
#include "pc/c33.h"
#include "pc/owed.h"
#include "pc/process.h"
#include "pc/drivepath.h"
#include "pc/readahead.h"
#include "pc/textplan.h"
#include "shell/logall.h"
#include "eamuse/server.h"
#include "eamuse/lobby.h"
#include "eamuse/netrelay.h"
#include "pc/gamepath.h"
#include "shell/cabinet.h"
#include "shell/core.h"
#include "eamuse/remote.h"
#include "shell/eaoptions.h"
#include "shell/gonepaths.h"
#include "shell/keyed.h"
#include "shell/net.h"
#include "shell/kvfile.h"
#include "shell/popn9card.h"
#include "shell/sys.h"
#include "shell/userdir.h"

namespace {

using hk::sys::copy_file;
inline void mkdirs(const std::string &path) { hk::sys::make_dirs(path); }

// The files (not folders) in a folder
std::vector<std::string> list_files(const std::string &dir) {
    std::vector<std::string> out;
#ifdef _WIN32
    WIN32_FIND_DATAA d;
    HANDLE h = FindFirstFileA((dir + "/*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return out;
    do
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.push_back(d.cFileName);
    while (FindNextFileA(h, &d));
    FindClose(h);
#else
    if (DIR *d = opendir(dir.c_str())) {
        while (dirent *e = readdir(d)) {
            struct stat st;
            if (stat((dir + "/" + e->d_name).c_str(), &st) == 0 && S_ISREG(st.st_mode)) out.push_back(e->d_name);
        }
        closedir(d);
    }
#endif
    return out;
}

uint64_t file_size(const std::string &p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    return f ? (uint64_t)f.tellg() : UINT64_MAX;
}

// MD5 (RFC 1321), of a file: the games' lists of their files (dat.bin) hold their files' MD5s
std::string md5_file(const std::string &path) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af,
        0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
        0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
        0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97,
        0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int R[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    auto block = [&](const uint8_t *b) {
        uint32_t m[16], a = h[0], bb = h[1], c = h[2], d = h[3];
        for (int i = 0; i < 16; i++) m[i] = (uint32_t)b[4 * i] | (uint32_t)b[4 * i + 1] << 8 | (uint32_t)b[4 * i + 2] << 16 | (uint32_t)b[4 * i + 3] << 24;
        for (int i = 0; i < 64; i++) {
            uint32_t f;
            int g;
            if (i < 16) f = (bb & c) | (~bb & d), g = i;
            else if (i < 32) f = (d & bb) | (~d & c), g = (5 * i + 1) % 16;
            else if (i < 48) f = bb ^ c ^ d, g = (3 * i + 5) % 16;
            else f = c ^ (bb | ~d), g = 7 * i % 16;
            const uint32_t t = d, x = a + f + K[i] + m[g];
            const int r = R[i / 16 * 4 + i % 4];
            d = c, c = bb, bb = bb + (x << r | x >> (32 - r)), a = t;
        }
        h[0] += a, h[1] += bb, h[2] += c, h[3] += d;
    };
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::vector<uint8_t> buf(1 << 16);
    uint64_t total = 0;
    size_t have = 0;
    for (;;) {
        f.read((char *)buf.data() + have, (std::streamsize)(buf.size() - have));
        const size_t got = (size_t)f.gcount();
        total += got;
        have += got;
        const size_t whole = have / 64 * 64;
        for (size_t i = 0; i < whole; i += 64) block(&buf[i]);
        memmove(buf.data(), buf.data() + whole, have - whole);
        have -= whole;
        if (!got) break;
    }
    uint8_t tail[128] = {};
    memcpy(tail, buf.data(), have);
    tail[have] = 0x80;
    const size_t len = have < 56 ? 64 : 128;
    for (int i = 0; i < 8; i++) tail[len - 8 + i] = (uint8_t)((total * 8) >> (8 * i));
    for (size_t i = 0; i < len; i += 64) block(tail + i);
    std::string out(16, '\0');
    for (int i = 0; i < 16; i++) out[i] = (char)(h[i / 4] >> (8 * (i % 4)));
    return out;
}

// The DLLs a Windows program file imports (its import table's names), and whether it is 64-bit;
// false when it isn't a PE file
[[maybe_unused]] bool pe_imports(const std::string &path, std::vector<std::string> &names, bool &pe64) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto u16 = [&](size_t o) { return o + 2 <= d.size() ? (uint32_t)(d[o] | d[o + 1] << 8) : 0u; };
    auto u32 = [&](size_t o) { return o + 4 <= d.size() ? (uint32_t)(u16(o) | u16(o + 2) << 16) : 0u; };
    if (u16(0) != 0x5a4d) return false;
    const size_t nt = u32(0x3c), opt = nt + 24;
    if (u32(nt) != 0x4550) return false;
    pe64 = u16(opt) == 0x20b;
    const size_t dirs = opt + (pe64 ? 112 : 96), sections = opt + u16(nt + 20);
    const uint32_t imports = u32(dirs + 8), count = u16(nt + 6);
    auto offset = [&](uint32_t rva) -> size_t {   // a virtual address's place in the file
        for (uint32_t i = 0; i < count; i++) {
            const size_t s = sections + 40 * i;
            const uint32_t va = u32(s + 12), size = std::max(u32(s + 8), u32(s + 16));
            if (rva >= va && rva < va + size) return rva - va + u32(s + 20);
        }
        return 0;
    };
    if (!imports) return true;
    for (size_t e = offset(imports); e && e + 20 <= d.size() && u32(e + 12); e += 20) {
        size_t n = offset(u32(e + 12));
        std::string name;
        while (n && n < d.size() && d[n]) name += (char)d[n++];
        if (!name.empty()) names.push_back(name);
    }
    return true;
}

// Windows' name for a path of this machine, which the game's side can write whatever its code
// page is (the game and HIRAKU's DLLs in it open files by names in that page: a folder it can't
// write, "ゲーム" on a western PC, left the game at an empty screen). Wine: Z: is the root, and a
// folder with letters outside ASCII is reached through a link in Wine's own folder (gamepath.h;
// start_game makes them). Windows: such a folder's short name, or a link (hk::sys::plain_path).
#ifndef _WIN32
hk::pc::WinePaths g_wine_paths;
#endif
// A game.toml's [pc] table says `key = true` (read as it is when the game starts: a game added
// before the key existed has it too, its machine.txt left alone)
bool toml_pc_true(const std::string &toml, const char *key) {
    FILE *f = fopen(toml.c_str(), "r");
    if (!f) return false;
    const size_t n = strlen(key);
    char line[512];
    bool in_pc = false, yes = false;
    while (fgets(line, sizeof line, f)) {
        const char *p = line + strspn(line, " \t");
        if (*p == '[') {
            in_pc = !strncmp(p, "[pc]", 4);
            continue;
        }
        if (!in_pc || strncmp(p, key, n)) continue;
        p += n;
        p += strspn(p, " \t");
        if (*p != '=') continue;
        p++;
        p += strspn(p, " \t");
        yes = !strncmp(p, "true", 4);
    }
    fclose(f);
    return yes;
}

bool g_plain_letters = false;   // the games under HIRAKU's loaders (AVS2 reads names its own way): ASCII names
std::string win_path(std::string p) {
#ifdef _WIN32
    bool ok = true;
    if (g_plain_letters) p = hk::sys::plain_path(p, &ok, 7);
    if (!g_plain_letters || !ok) p = hk::sys::plain_path(p, &ok);   // (at least one the code page can write, as before)
    static std::set<std::string> said;
    if (!ok && said.insert(p).second)
        fprintf(stderr, "hiraku-pc: the game can't be given %s: this PC's code page for programs that aren't Unicode ones (%u) "
                        "can't write that name, Windows keeps no short name for it on that drive, and no link to it could be made. "
                        "The game won't find what is there: move it to a folder named in plain letters\n", p.c_str(),
                hk::sys::ansi_code_page());
    for (char &c : p)
        if (c == '/') c = '\\';
    return p;
#else
    (void)g_plain_letters;   // (every such folder gets plain letters there, whatever the game)
    return g_wine_paths.name(p);
#endif
}

// Text the game's side reads as bytes from a file (a list of paths): in the PC's own code page,
// which the game and HIRAKU's DLLs inside it open files by. hiraku-pc's own strings are UTF-8, on
// Windows too (cmake/windows/utf8.manifest). What goes through the environment needs none of
// this: Windows hands each process its variables in that process's code page.
std::string game_side(const std::string &utf8) {
#ifdef _WIN32
    const UINT page = hk::sys::ansi_code_page();
    if (page == CP_UTF8) return utf8;
    const int wn = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    std::wstring wide((size_t)wn, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), wide.data(), wn);
    const int n = WideCharToMultiByte(page, 0, wide.data(), wn, nullptr, 0, nullptr, nullptr);
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(page, 0, wide.data(), wn, out.data(), n, nullptr, nullptr);
    return out;
#else
    return utf8;
#endif
}

void set_env(const char *k, const std::string &v) {
#ifdef _WIN32
    SetEnvironmentVariableA(k, v.c_str());
#else
    setenv(k, v.c_str(), 1);
#endif
}

class PcCore : public hk::Core {
public:
    bool option(const std::string &name, const std::function<std::string()> &value) override {
        if (name == "--wine") {
            wine_ = value();
            return true;
        }
        if (name == "--game-ahead") {
            ahead_ = true;
            return true;
        }
        if (name == "--gpu-picture") {
            gpu_picture_ = true;
            return true;
        }
        if (name == "--no-gpu-picture") {   // (a game whose game.toml asks for it: read back as before)
            gpu_no_ = true;
            return true;
        }
        if (name == "--gpu-picture-nowait") {   // (the loader's copy not waited for: HK_PC64_GPU_NOWAIT=1)
            gpu_picture_ = true;
            set_env("HK_PC64_GPU_NOWAIT", "1");
            return true;
        }
        if (name == "--gpu-picture-flip") {   // (the window's copy the other way up: HK_GPU_PICTURE_FLIP=1)
            gpu_picture_ = true;
            hk::host::gpupic::g_flip = true;
            return true;
        }
        if (name == "--single-screen") {
            crt_ = true;
            return true;
        }
        if (name == "--cameras") {   // (the 64-bit loader's HK_PC64_CAMERA)
            cameras_ = true;
            return true;
        }
        if (name == "--market") {
            market_ = value();
            for (char &c : market_) c = (char)std::toupper((unsigned char)c);
            if (market_ != "J" && market_ != "A" && market_ != "K" && market_ != "U") {
                fprintf(stderr, "--market: J (Japan), A (Asia), K (Korea) or U (the USA), not '%s'\n", market_.c_str());
                exit(2);
            }
            return true;
        }
        if (name == "--press-time") {
            press_time_ = true;
            return true;
        }
        if (name == "--skip-tutorial") {
            skip_tutorial_ = true;
            return true;
        }
        if (name == "--judge-offset") {
            const std::string v = value();
            char *end = nullptr;
            judge_offset_ = strtod(v.c_str(), &end);
            if (v.empty() || *end || judge_offset_ < -200 || judge_offset_ > 200) {
                fprintf(stderr, "--judge-offset: milliseconds, -200 to 200 (not '%s')\n", v.c_str());
                exit(2);
            }
            return true;
        }
        std::string error;
        if (ea_.option(name, value, &error)) {
            if (!error.empty()) {
                fprintf(stderr, "%s\n", error.c_str());
                exit(2);
            }
            return true;
        }
        return false;
    }
    std::string options_help() const override {
        return std::string("  --wine PROGRAM       Linux: the Wine that runs the game (default: wine, from the PATH)\n"
                           "  --game-ahead         the game draws its next picture while this one is shown: a frame\n"
                           "                       later from the controls to the screen, for a PC too slow otherwise\n"
                           "  --gpu-picture        Windows, the 64-bit PC games: the game's picture handed to the window\n"
                           "                       on the graphics card, not read back (HK_PC_GPU_PICTURE=1 too). A game\n"
                           "                       whose game.toml says [pc] gpu_picture = true has it without asking:\n"
                           "                       --no-gpu-picture (HK_PC_GPU_PICTURE=0) reads its picture back as before;\n"
                           "                       --gpu-picture-nowait: the card's copy not waited for, --gpu-picture-flip:\n"
                           "                       the picture turned the other way up (tests)\n"
                           "  --single-screen      the 64-bit PC games on one 4:3 screen with nine buttons (an older\n"
                           "                       cabinet's): the main screen's middle at 640x480, no touch screen\n"
                           "  --cameras            the 64-bit PC beatmania IIDX on a cabinet with its two cameras: the\n"
                           "                       game uses them (without both, it stops at start-up with its I/O error)\n"
                           "  --market J|A|K|U     the 64-bit PC games: the cabinet's market (Japan, Asia, Korea, the\n"
                           "                       USA) in place of the game's prop/ea3-config.xml's\n"
                           "  --press-time         pop'n 15-18: each press judged by when it happened, not by the frame\n"
                           "                       the game read it in (as the game does: up to a frame later); IIDX\n"
                           "                       EMPRESS: in the frame it happened in, however late the game read it\n"
                           "  --judge-offset MS    pop'n 15-18, IIDX EMPRESS: each press judged MS milliseconds earlier\n"
                           "                       (positive: for a display or sound that comes late), -200 to 200\n"
                           "  --skip-tutorial      the 32-bit PC pop'n on AVS2 2.15: its guidance and long-note\n"
                           "                       tutorials skipped, a guest's and a new player's\n") +
               hk::EaOptions::help();
    }

    bool init(const Options &o) override {
        game_ = o.game;
        window_ = o.window;
        const std::string dumps = o.root + "/dumps/" + game_;
        auto m = hk::read_kv(dumps + "/machine.txt");
        auto path_of = [&](const std::string &key) {
            const std::string p = m[key];
            return p.empty() || p[0] == '/' || (p.size() > 1 && p[1] == ':') ? p : dumps + "/" + p;
        };
        exe_ = m["exe"];
        program_ = path_of("program");
        // its folders where machine.txt names them, before anything is copied or linked: a folder
        // moved since the game was added is said so, not as what fails without it (2026-11-27: "no
        // movies" and a link that couldn't be made; the program's copy from the last start had hidden
        // that the program's folder was gone too)
        if (const std::string gone = hk::gone_paths_message("hiraku-pc", hk::gone_paths(m)); !gone.empty()) {
            fprintf(stderr, "%s\n", gone.c_str());
            return false;
        }
        // the controllers go on when a window of the game's takes the focus from HIRAKU's (a touch
        // screen's clicked; the game's own hidden one, on Windows): SDL drops their presses then,
        // while the keyboard still reaches the game (cabinet.c reads its keys itself)
        set_env("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
        if (m["loader"] == "pc64") return init_pc64(o, m, path_of("contents"));
        if (m["loader"] == "pc32") return init_pc32(o, m, path_of("contents"));
        const std::string data = path_of("data");
        const std::string drive = m.count("drive") ? m["drive"] : "D:\\" + game_;
        const std::string save_drive = m.count("save_drive") ? m["save_drive"] : "E:\\";
        if (m["core"] != "pc" || exe_.empty() || program_.empty() || data.empty()) {
            fprintf(stderr, "hiraku-pc: %s/machine.txt doesn't describe a PC game (core=pc, exe, program, data)\n", dumps.c_str());
            return false;
        }
        if (m.count("family")) family_ = m["family"];
        cab_hz_ = cabinet_rate(), hz_ = cab_hz_;
        c02_ = m["board"] == "c02" || m["board"] == "c02-driver";
        c02_driver_ = m["board"] == "c02-driver";
        c33_ = m["board"] == "c33";
        iidx_pad_ = c02_;
        data_as_ = m.count("data_as") ? m["data_as"] : drive + "\\data";

        // The save folder: the program's copy (HIRAKU's DLLs for Konami's), the backup drive (e/)
        save_ = o.nvram_dir.empty() ? hk::user_data_dir(o.root) + "/" + game_ : o.nvram_dir;
        if (!take_save_folder()) return false;
        const std::string prog_name = program_.substr(program_.find_last_of("/\\") + 1);
        run_prog_ = save_ + "/prog/" + prog_name;
        run_e_ = save_ + "/e";
        mkdirs(run_prog_);
        mkdirs(run_e_);
        if (m.count("save_drive2")) mkdirs(save_ + "/f");
        if (!copy_program(program_, run_prog_)) return false;
        if (c02_driver_ && !set_up_driver_board(m)) return false;
        if (!link_data(data)) return false;
        if (!hand_mods(drive, data, prog_name)) return false;
        std::string error;
        ea_.read_card_files(save_, &error);
        if (!error.empty()) fprintf(stderr, "%s\n", error.c_str());
        if (!start_eamuse(o.root)) return false;
        if (c02_) {
            // the C02 cabinet's e-AMUSEMENT (PLAN.md section 33): its domain, which its library
            // asks "services." of (runtime/pc/net.c), and the board's PCB id (-p's, else HIRAKU's)
            set_env("HK_PC_EA_DOMAIN", "eamuse.konami.fun");
            set_env("HK_PC_PCBID", ea_.pcbid.empty() ? "01201000000000C02001" : ea_.pcbid);
            // the magnetic cards (ezusb_c02.c, ezusb_dev.c): each real card's its own, in cards/; the
            // slots' one file each (before: every card's) for a card with no number
            mkdirs(save_ + "/cards");
            set_env("HK_PC_CARDS", win_path(save_ + "/cards"));
            set_env("HK_PC_CARD1", win_path(save_ + "/card.bin"));
            set_env("HK_PC_CARD2", win_path(save_ + "/card2.bin"));
        } else if (c33_) {
            // the ee'MALL station (runtime/pc/ezusb_c33.c): its library asks services.<its domain>,
            // which it takes from the reverse lookup of its own address (runtime/pc/net.c), the
            // board's PCB id, and the video board's flash, kept in the save folder
            set_env("HK_PC_EA_DOMAIN", "eamuse.konami.fun");
            set_env("HK_PC_EA_RDNS", "1");
            set_env("HK_PC_PCBID", ea_.pcbid.empty() ? "01201000000000C33001" : ea_.pcbid);
            set_env("HK_PC_VIDEO_FLASH", win_path(save_ + "/video-flash.bin"));
            // its card slot (c33_card): the card held to it, as the station sees it, in cards/
            mkdirs(save_ + "/cards");
            set_env("HK_PC_CARDS", win_path(save_ + "/cards"));
            set_env("HK_PC_CARD1", win_path(save_ + "/card.bin"));
            c33_saves_ = hk::user_data_dir(o.root);
        } else if (!ea_.pcbid.empty()) {
            // pop'n 15-18: the e-AMUSEMENT plug's id, which the game sends as its PCBID (runtime/pc/ezusb.c)
            set_env("HK_PC_PCBID", ea_.pcbid);
        }
        // a bare pop'n board's firmware: the game's own ezusb.dll, unless --popn-io-dll gave one
        if (!c02_ && !c33_) hk::host::popnio_default_dll(program_ + "/ezusb.dll");

        if (!make_link()) return false;

        // A game that names its whole drive (map_drive=1: the IIDX China games, D:/JDZ-001/contents
        // in the program, its data only a folder in it): the drive itself, last, so the data, the
        // program's copy and the backup drives above it still win (cabinet.c takes the first match).
        // Where the drive is here comes from the data folder and the name the game gives it
        // (D:\JDZ-001\contents\data under D:\JDZ-001: two folders up). Only when asked for, and
        // only when that name really is under the drive: the other PC games are as they were, and a
        // dump whose real folders are not in the drive's shape gets no guess (pc/drivepath.h).
        const std::string drive_root = m["map_drive"] == "1" ? hk::pc::drive_root(data, data_as_, drive) : "";
        if (m["map_drive"] == "1" && drive_root.empty())
            fprintf(stderr, "hiraku-pc: map_drive=1, but %s is not under %s: the drive itself is not mapped\n", data_as_.c_str(), drive.c_str());

        // What the DLLs are told (runtime/pc/cabinet.h)
        set_env("HK_PC_MAP", data_as_ + "=" + win_path(data) + ";" + drive + "\\prog=" + win_path(save_ + "/prog") + ";" +
                                 save_drive + "=" + win_path(run_e_) + "\\" +
                                 (m.count("save_drive2") ? ";" + m["save_drive2"] + "=" + win_path(save_ + "/f") + "\\" : "") +
                                 (drive_root.empty() ? "" : ";" + drive + "=" + win_path(drive_root)));
        set_env("HK_PC_HZ", "0");   // the shell paces
        set_env("HK_PC_PRESS_TIME", press_time_ ? "1" : "");
        set_env("HK_PC_JUDGE_OFFSET", judge_offset_ ? std::to_string(judge_offset_) : "");
        set_env("HK_PC_KEYS", c02_ ? "iidx" : c33_ ? "c33" : "");   // the pad's keys: IIDX's 14, else pop'n's 9 (cabinet.c)
        set_env("HK_PC_LOG", win_path(save_ + "/pc.log"));
        { std::ofstream(save_ + "/pc.log", std::ios::trunc); }
        printf("hiraku-pc: %s, %s from %s; saves in %s\n", game_.c_str(), exe_.c_str(), program_.c_str(), save_.c_str());
        fflush(stdout);
        return true;
    }

    // The program's folder copied into the save folder (FROM to TO), HIRAKU's DLLs in place of
    // Konami's board and reader: the game's files once, HIRAKU's each time (a new HIRAKU brings new
    // ones)
    static std::string bin_dir() { return hk::sys::exe_path().substr(0, hk::sys::exe_path().rfind('/')); }
    bool copy_program(const std::string &from_dir, const std::string &to_dir) {
        for (const std::string &f : list_files(from_dir)) {
            std::string lower = f;
            for (char &c : lower) c = (char)std::tolower((unsigned char)c);
            std::string from = from_dir + "/" + f;
            if (lower == "rteffect.dll" && c02_driver_) continue;   // HIRAKU's, below
            if ((lower == "ezusb.dll" && !c02_driver_) || lower == "libacio.dll")
                from = bin_dir() + "/pc/" + (c02_ && lower == "ezusb.dll" ? "c02/" : "") + (c33_ && lower == "ezusb.dll" ? "c33/" : "") + lower;
            if (lower == "libacio_old.dll" && c02_driver_) from = bin_dir() + "/pc/libacio.dll";   // IIDX 20 China imports it by that name
            if (lower == "ezusb_video.dll" && c33_) from = bin_dir() + "/pc/c33/" + lower;   // the C33 cabinet's video board
            if (!copy_in(from, to_dir + "/" + f)) return false;
        }
        return true;
    }

    // A 64-bit game's program for a version made of updates over a base (machine.txt's update=):
    // the base program's modules/ and prop/ with each update's files over them (the later update's
    // winning), as files in TO for the loader. A file is copied again when its size or date differs
    // from the one it comes from; one none of them has now is taken away. The folders are only read
    bool merge_program(const std::string &base, const std::vector<std::string> &updates, const std::string &to) {
        namespace fs = std::filesystem;
        const auto path = [](const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); };
        const auto text = [](const fs::path &p) { const std::u8string u = p.generic_u8string(); return std::string(u.begin(), u.end()); };
        const auto lower = [](std::string t) { for (char &c : t) c = (char)std::tolower((unsigned char)c); return t; };
        std::map<std::string, std::pair<std::string, fs::path>> wins;   // (Windows' case-blind name) -> (the name, the file)
        std::vector<std::string> roots{base};
        roots.insert(roots.end(), updates.begin(), updates.end());
        std::error_code ec;
        for (const std::string &r : roots)
            for (const char *sub : {"modules", "prop"}) {
                const fs::path top = path(r) / sub;
                if (!fs::is_directory(top, ec)) continue;
                for (fs::recursive_directory_iterator it(top, ec), end; !ec && it != end; it.increment(ec))
                    if (it->is_regular_file(ec)) {
                        const std::string rel = text(fs::path(sub) / fs::relative(it->path(), top, ec));
                        wins[lower(rel)] = {rel, it->path()};
                    }
                if (ec) {
                    fprintf(stderr, "hiraku-pc: can't read %s: %s\n", text(top).c_str(), ec.message().c_str());
                    return false;
                }
            }
        int copied = 0, dropped = 0;
        for (const auto &[key, w] : wins) {
            const fs::path dest = path(to) / path(w.first), &from = w.second;
            const auto when = fs::last_write_time(from, ec);
            if (ec) return fprintf(stderr, "hiraku-pc: can't read %s\n", text(from).c_str()), false;
            std::error_code e2;
            if (fs::exists(dest, e2) && fs::file_size(dest, e2) == fs::file_size(from, ec) && !e2 && fs::last_write_time(dest, e2) == when && !e2)
                continue;
            fs::create_directories(dest.parent_path(), ec);
            fs::permissions(dest, fs::perms::owner_write, fs::perm_options::add, e2);   // (a copy of a read-only file is read-only)
            if (!fs::copy_file(from, dest, fs::copy_options::overwrite_existing, ec) || (fs::last_write_time(dest, when, ec), ec))
                return fprintf(stderr, "hiraku-pc: can't copy %s to %s: %s\n", text(from).c_str(), text(dest).c_str(), ec.message().c_str()), false;
            copied++;
        }
        for (const char *sub : {"modules", "prop"}) {   // what none has now (or by another case)
            const fs::path top = path(to) / sub;
            std::vector<fs::path> gone;
            if (fs::is_directory(top, ec))
                for (fs::recursive_directory_iterator it(top, ec), end; !ec && it != end; it.increment(ec)) {
                    const std::string rel = text(fs::path(sub) / fs::relative(it->path(), top, ec));
                    const auto w = wins.find(lower(rel));
                    if (it->is_regular_file(ec) && (w == wins.end() || w->second.first != rel)) gone.push_back(it->path());
                }
            for (const fs::path &g : gone) dropped += fs::remove(g, ec) ? 1 : 0;
        }
        printf("hiraku-pc: the program: %s's modules/ and prop/ with the update%s over them, in %s (%d file%s copied, %d taken away)\n",
               base.c_str(), updates.size() == 1 ? "'s" : "s'", to.c_str(), copied, copied == 1 ? "" : "s", dropped);
        return true;
    }

    // The C02 board under its driver (IIDX RED): HIRAKU's RtEffect.dll in the program's copy (the
    // game imports it: HIRAKU's way in, ezusb_dev.c and rteffect.c), the plug's code for it, and the
    // cabinet's software id beside the program folders, which the cabinet's install writes (without it:
    // HDD DATA ERROR (SID))
    bool set_up_driver_board(std::map<std::string, std::string> &m) {
        // GOLD on imports no RtEffect.dll: the board starts from HIRAKU's libacio.dll instead
        bool rteffect = false;
        for (const std::string &f : list_files(program_)) {
            std::string lower = f;
            for (char &c : lower) c = (char)std::tolower((unsigned char)c);
            rteffect = rteffect || lower == "rteffect.dll";
        }
        if (rteffect && !copy_in(bin_dir() + "/pc/c02/RtEffect.dll", run_prog_ + "/RtEffect.dll")) return false;
        // 10th style checks its folder's files against bm2dx.sdx (else HDD DATA ERROR (PROG CHKSUM)):
        // Konami's RtEffect.dll is kept beside HIRAKU's, and what the game reads as a file (cabinet.c)
        if (rteffect) {
            std::string konami;
            for (const std::string &f : list_files(program_)) {
                std::string lower = f;
                for (char &c : lower) c = (char)std::tolower((unsigned char)c);
                if (lower == "rteffect.dll") konami = program_ + "/" + f;
            }
            if (!copy_in(konami, run_prog_ + "/RtEffect.konami")) return false;
            set_env("HK_PC_RTEFFECT_FILE", win_path(run_prog_ + "/RtEffect.konami"));
        }
        set_env("HK_PC_BOARD_IN_ACIO", rteffect ? "" : "1");
        set_env("HK_PC_SECURITY", m["security"]);
        set_env("HK_PC_BOARD", m["io"] == "fx2" ? "fx2" : "d01");   // io=fx2: the later IO2 board (DJ TROOPERS on)
        set_env("HK_PC_GPU_ID", "1002:7146");   // the cabinets' graphics card (EMPRESS checks it: cabinet.c)
        if (!m["sidcode"].empty()) {
            std::ofstream(save_ + "/prog/sidcode.txt", std::ios::binary | std::ios::trunc) << m["sidcode"] << "\n";
        }
        return true;
    }
    bool copy_in(const std::string &from, const std::string &to) {
        if (file_size(from) == UINT64_MAX) {
            fprintf(stderr, "hiraku-pc: no %s (HIRAKU's PC DLLs belong in a pc folder beside hiraku-pc)\n", from.c_str());
            return false;
        }
        // again when it isn't the same size, or was changed since it was copied (a program repaired
        // or edited in place is as long as it was); HIRAKU's own files every time
        std::error_code ec;
        const auto changed = std::filesystem::last_write_time(from, ec);
        const bool newer = !ec && changed > std::filesystem::last_write_time(to, ec) && !ec;
        if (file_size(to) != file_size(from) || newer || from.rfind(bin_dir(), 0) == 0)
            if (!copy_file(from, to)) {
                fprintf(stderr, "hiraku-pc: can't copy %s to %s\n", from.c_str(), to.c_str());
                return false;
            }
        return true;
    }

    // The game's data where the game names it from its program folder (data_as=..\data, IIDX 9th
    // style), beside the program's copy: HIRAKU's path map (HK_PC_MAP) sees only the game's own
    // modules, and Windows' DirectShow opens the movies itself
    bool link_data(const std::string &data) {
        data_dir_ = data;
        if (data_as_.rfind("..\\", 0) != 0) return true;
        if (family_ == "iidx") movies_note(data);
        return link_folder(save_ + "/prog/" + data_as_.substr(3), data, data_as_);
    }
    // The IIDX games' movies: Windows' DirectShow (Wine's) opens them by name in the data's `movie`
    // folder. Data without them: 10th style, which opens one as it starts, stops there with a box
    // ("Could not create source filter to graph!  hr=0x80040216", DirectShow's "not found": checked on
    // Windows 11, where a file that is there, even an empty one, passes that step); the other games'
    // stages stay black. Said in the log, where a report shows it
    static void movies_note(const std::string &data) {
        if (!hk::sys::is_dir(data)) return;   // (no data folder to look in: link_folder says why)
        std::string folder = data + "/movie";
#ifndef _WIN32
        if (DIR *d = opendir(data.c_str())) {   // (whatever its letters' case: Wine finds it so)
            while (const dirent *e = readdir(d))
                if (!strcasecmp(e->d_name, "movie")) folder = data + "/" + e->d_name;
            closedir(d);
        }
#endif
        if (!list_files(folder).empty()) return;
        fprintf(stderr, "hiraku-pc: the game's data (%s) has no movies (no files in its movie folder): the stages' movies will "
                        "be missing, and beatmania IIDX 10th style stops as it starts with \"Could not create source filter "
                        "to graph\". The game's disk has them in data\\movie: this copy of the data is incomplete\n",
                data.c_str());
    }
    // A folder AT that is the folder TO (made again each time: TO may have moved). Linux: a symbolic
    // link; Windows: a junction (no rights needed)
    static bool link_folder(const std::string &at, const std::string &to, const std::string &what) {
        // why it failed, when it did: the link made but leading nowhere (its target can't be opened),
        // or no link (the system's reason) (2026-11-27: one message for both had named the link, not
        // the game's folder, which had moved)
        std::string why;
#ifdef _WIN32
        const bool made = hk::sys::make_junction(at, to);   // (made again each time; never over a real folder)
        if (!made) {
            const DWORD e = GetLastError();
            char text[256] = {};
            if (!FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, text, sizeof text, nullptr))
                text[0] = 0;
            why = text;
            while (!why.empty() && (why.back() == '\n' || why.back() == '\r' || why.back() == ' ' || why.back() == '.')) why.pop_back();
            why = "Windows error " + std::to_string(e) + (why.empty() ? "" : ": " + why);
        }
#else
        std::error_code ec;
        if (std::filesystem::is_symlink(at, ec)) std::filesystem::remove(at, ec);
        else if (hk::sys::is_dir(at))   // never removed (it may be someone's): said, as the game will miss what isn't in it
            fprintf(stderr, "hiraku-pc: %s is a folder, not a link to the game's data (%s): the game sees only what is in it; "
                            "move it away to have the link made again\n", at.c_str(), to.c_str());
        std::filesystem::create_directory_symlink(to, at, ec);
        const bool made = !ec || std::filesystem::is_symlink(at);
        if (!made) why = ec.message();
#endif
        errno = 0;
        if (!hk::sys::is_dir(at)) {
            if (made) {
                const int e = errno;   // (is_dir's stat through the link: its target's reason)
                fprintf(stderr, "hiraku-pc: the game's data (%s) can't be opened (%s): the link to it where the game looks for it "
                                "(%s), %s, was made but leads nowhere\n",
                        to.c_str(), e ? strerror(e) : "not a folder", what.c_str(), at.c_str());
            } else {
                fprintf(stderr, "hiraku-pc: can't make %s, the link to the game's data (%s) where the game looks for it (%s): %s\n",
                        at.c_str(), to.c_str(), what.c_str(), why.c_str());
            }
            return false;
        }
        return true;
    }

    // The save folder is one game's at a time: Konami's program writes its backup there as it runs, and
    // hiraku-pc its copy of the program, so a second start of the same game on the same folder (by
    // hand, or a second launcher) would have two games overwriting each other's saves. Its file
    // `lock` is this process's until it ends, however it ends (a hiraku-pc killed leaves nothing held)
    bool take_save_folder() {
        mkdirs(save_);
        if (hk::sys::lock_file(save_ + "/lock") != hk::sys::Lock::Held) return true;
        fprintf(stderr, "hiraku-pc: %s is already running with these saves (%s): two games on one set of saves would overwrite "
                        "each other's. Close the other one first, or give this one a save folder of its own with --nvram FOLDER\n",
                game_.c_str(), save_.c_str());
        return false;
    }

    // The link: a file both map. Linux: in /dev/shm (memory); Windows: in the save folder
    bool make_link() {
#ifdef _WIN32
        link_path_ = save_ + "/link.bin";
        HANDLE lf = CreateFileA(link_path_.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        HANDLE lm = lf != INVALID_HANDLE_VALUE ? CreateFileMappingA(lf, nullptr, PAGE_READWRITE, 0, HK_PC_LINK_SIZE, nullptr) : nullptr;
        link_ = lm ? (hk_pc_link *)MapViewOfFile(lm, FILE_MAP_ALL_ACCESS, 0, 0, HK_PC_LINK_SIZE) : nullptr;
#else
        // the links of hiraku-pcs that ended without removing theirs (no such process now)
        if (DIR *d = opendir("/dev/shm")) {
            while (const dirent *e = readdir(d)) {
                char *end = nullptr;
                const long pid = strncmp(e->d_name, "hiraku-pc-", 10) ? 0 : strtol(e->d_name + 10, &end, 10);
                if (pid > 0 && !*end && kill((pid_t)pid, 0) != 0 && errno == ESRCH) unlink((std::string("/dev/shm/") + e->d_name).c_str());
            }
            closedir(d);
        }
        link_path_ = "/dev/shm/hiraku-pc-" + std::to_string(getpid());
        process_.remove_too(link_path_);   // ... which this one's watcher does, should it end so
        const int lfd = open(link_path_.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
        if (lfd >= 0 && ftruncate(lfd, HK_PC_LINK_SIZE) == 0) {
            void *p = mmap(nullptr, HK_PC_LINK_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, lfd, 0);
            link_ = p == MAP_FAILED ? nullptr : (hk_pc_link *)p;
        }
        if (lfd >= 0) close(lfd);
#endif
        if (!link_) {
            fprintf(stderr, "hiraku-pc: can't make the link file %s\n", link_path_.c_str());
            return false;
        }
        memset((void *)link_, 0, sizeof *link_);
        link_->host_shows = 1;
#ifdef _WIN32
        // The two events that end the waits for a picture and for a go early (link.h v19), unless
        // HK_PC_PICTURE_EVENT=0 (the waits as before: a nap, then a look)
        if (const char *e = getenv("HK_PC_PICTURE_EVENT"); !(e && *e == '0')) {
            const std::string pid = std::to_string(GetCurrentProcessId());
            const std::string pn = "Local\\hiraku-pc-picture-" + pid, gn = "Local\\hiraku-pc-go-" + pid;
            if (!picture_event_) picture_event_ = CreateEventA(nullptr, FALSE, FALSE, pn.c_str());
            if (!go_event_) go_event_ = CreateEventA(nullptr, FALSE, FALSE, gn.c_str());
            if (picture_event_ && go_event_ && pn.size() < sizeof link_->picture_event && gn.size() < sizeof link_->go_event) {
                memcpy((void *)link_->picture_event, pn.c_str(), pn.size() + 1);
                memcpy((void *)link_->go_event, gn.c_str(), gn.size() + 1);
            }
        }
#endif
        if (ea_.card[0].size() == 16)   // player 1's card, for a card key the game's DLL sees itself
            for (int i = 0; i < 8; i++) link_->card_uid[i] = (uint8_t)std::stoul(ea_.card[0].substr(2 * i, 2), nullptr, 16);
        if (ea_.card[1].size() == 16)   // and player 2's (-card1), for a second reader
            for (int i = 0; i < 8; i++) link_->card_uid2[i] = (uint8_t)std::stoul(ea_.card[1].substr(2 * i, 2), nullptr, 16);
        // the words the mods' [[rate]]s watch: the DLL copies them in before each picture (mem())
        // ... and those the game's [[screen]]s look at (shell/screens.h: the mods' scripts' w.screen)
        std::vector<uint32_t> words = hk::mods::rate_words();
        for (uint32_t w : hk::screens::words(hk::screens::declared()))
            if (std::find(words.begin(), words.end(), w) == words.end()) words.push_back(w);
        for (const hk::gamewords::Word &w : hk::gamewords::declared())   // (and the words it shows its mods: shell/gamewords.h)
            if (std::find(words.begin(), words.end(), w.address) == words.end()) words.push_back(w.address);
        if (words.size() > HK_PC_WATCHES) fprintf(stderr, "mods: %zu words for [[rate]]s, [[screen]]s and [[word]]s; a PC game watches %u (the first ones only)\n", words.size(), HK_PC_WATCHES);
        for (size_t i = 0; i < words.size() && i < HK_PC_WATCHES; i++) link_->watch_addr[i] = words[i];
        link_->game_hz_milli = (uint32_t)std::lround(ghz() * 1000);
        // IIDX's effector sliders start where the effector changes nothing (a controller without
        // them): the EQs flat (8), the filter open (15), the play volume as usual (7); VEFX at the bottom
        link_->slider[1] = 8;
        link_->slider[2] = 8;
        link_->slider[3] = 15;
        link_->slider[4] = 7;
        hook_values();   // (the mods' hooks' operands, before the game starts: hand_hooks may come first)
        link_->version = HK_PC_LINK_VERSION;
        link_->magic = HK_PC_LINK_MAGIC;
        black_.assign(640 * 480, 0);
        set_env("HK_PC_LINK", win_path(link_path_));
        return true;
    }

    // The 64-bit PC pop'n (PLAN.md section 32): hiraku-pc64.exe (runtime/pc64/) starts Konami's AVS2
    // and the game's DLL from the game's folder (contents=PATH, only read) and runs it in the save
    // folder's run/; the same link. machine.txt: core=pc, loader=pc64, contents=PATH, family=pcpopnhc
    bool init_pc64(const Options &o, std::map<std::string, std::string> &m, const std::string &contents) {
        pc64_ = true;
        gpu_default_ = toml_pc_true(o.root + "/games/" + game_ + "/game.toml", "gpu_picture");
        // their readers take FeliCa cards: a card reader's FeliCa number goes to the game as read, so a
        // server outside HIRAKU finds the card's player (HK_READER_FELICA=fix: made E00401... as before)
        if (const char *e = getenv("HK_READER_FELICA"); !(e && !strcmp(e, "fix"))) hk::host::readers_felica_as_read(true);
        hk::host::window_set_audio_own_clock(true);   // (its sound: the loader's device, by the PC's clock)
        // their cabinet's rate is their own 120 a second (not a 60 Hz cabinet's at a mod's rate: none
        // of the [[rate]] conditions, ghz() > cab_hz(), apply to them)
        cab_hz_ = hz_ = 120.0;
        printf("hiraku-pc: the game's hold-ups over %.0f ms are its own pauses, nothing made up after them (HK_PC_OWED_MS=N: N ms)\n",
               owed_ms());
        g_plain_letters = true;   // (win_path)
        contents_ = contents;
        // program=PATH beside contents=: the program's folder (modules/, prop/: an older version's) run
        // on the data of another contents folder (a later installed version's, only read); else both
        // are contents=
        pc64_program_ = m["program"].empty() ? contents_ : program_;
        if (pc64_program_ != contents_ && (contents_.empty() || !hk::sys::is_dir(contents_ + "/data"))) {
            fprintf(stderr, "hiraku-pc: %s isn't a game's folder with its data (data/): the program's data isn't there\n", contents_.c_str());
            return false;
        }
        if (pc64_program_.empty() || !hk::sys::is_dir(pc64_program_ + "/modules")) {
            fprintf(stderr, "hiraku-pc: %s isn't the game's folder (modules/, prop/, its data)\n", pc64_program_.c_str());
            return false;
        }
        family_ = m.count("family") ? m["family"] : "pcpopnhc";
        iidx_pad_ = family_ == "iidx";   // a 64-bit game of this family takes the series' control names
        // its sound by a thread of its own while display sync paces (feeder_run; HK_AUDIO_DIRECT=0: as
        // before); the 64-bit pop'n's (10 ms blocks in shared mode) not yet: not tried with it
        const char *d = getenv("HK_AUDIO_DIRECT");
        direct_ = iidx_pad_ && !(d && strcmp(d, "0") == 0);
        if (crt_) set_env("HK_PC64_OUTPUT", "crt");   // the loader's single-screen mode (runtime/pc64/crt.c)
        set_env("HK_PC64_MARKET", market_);           // (runtime/pc64/main.c)
        if (cameras_) set_env("HK_PC64_CAMERA", "1");  // (runtime/pc64/main.c)
        save_ = o.nvram_dir.empty() ? hk::user_data_dir(o.root) + "/" + game_ : o.nvram_dir;
        if (!take_save_folder()) return false;
        mkdirs(save_ + "/run");
        // update=PATH (update2=, update3=...: in order): a version made of the base's folders with
        // updates over them, each a contents folder holding only what it changes (modules/, prop/,
        // data/), only read. Their data is laid over the base's by the loader (HK_PC64_UPDATE, under
        // the mods); their program over the base's program in the save folder's program/
        // (merge_program: the loader knows one program folder)
        std::vector<std::string> updates;
        for (int i = 1; i < 10; i++) {
            const std::string key = i == 1 ? "update" : "update" + std::to_string(i), p = m[key];
            if (p.empty()) break;
            const std::string dumps = o.root + "/dumps/" + game_;
            updates.push_back(p[0] == '/' || (p.size() > 1 && p[1] == ':') ? p : dumps + "/" + p);
            if (!hk::sys::is_dir(updates.back())) {
                fprintf(stderr, "hiraku-pc: %s (machine.txt's %s=) isn't a folder: the update isn't there\n", updates.back().c_str(), key.c_str());
                return false;
            }
        }
        std::string update_list;
        if (!updates.empty()) {
            if (!merge_program(pc64_program_, updates, save_ + "/program")) return false;
            for (const std::string &u : updates) {
                update_list += (update_list.empty() ? "" : ";") + win_path(u);
                printf("hiraku-pc: the update %s over %s\n", u.c_str(), contents_.c_str());
            }
            pc64_program_ = save_ + "/program";
        }
        set_env("HK_PC64_UPDATE", update_list);          // (runtime/pc64/files.c)
        set_env("HK_PC64_SOFT", m.count("soft") ? m["soft"] : "");   // the program's own soft ID (runtime/pc64/main.c)
        const std::string bin_dir = hk::sys::exe_path().substr(0, hk::sys::exe_path().rfind('/'));
        loader_ = bin_dir + "/pc/hiraku-pc64.exe";
        if (file_size(loader_) == UINT64_MAX) {
            fprintf(stderr, "hiraku-pc: no %s\n", loader_.c_str());
            return false;
        }
        std::string error;
        ea_.read_card_files(save_, &error);
        if (!error.empty()) fprintf(stderr, "%s\n", error.c_str());
        if (!start_eamuse(o.root)) return false;
        if (!make_link()) return false;
        set_env("HK_PC64_SAVE", win_path(save_ + "/run"));
        set_env("HK_PC64_LOG", win_path(save_ + "/pc.log"));
        set_env("HK_PC64_DATA_ROOT", pc64_program_ != contents_ ? win_path(contents_) : "");   // (runtime/pc64/main.c)
        if (!ea_.pcbid.empty()) set_env("HK_PC64_PCBID", ea_.pcbid);   // (-p: the cabinet's own, not ea3-config's)
        // --single-screen: the save folder's single-screen/ (the game's files rearranged for one 4:3
        // screen, made from the player's own) read before the game's (the loader's HK_PC64_OVERLAY)
        if (crt_ && hk::sys::is_dir(save_ + "/single-screen")) {
            set_env("HK_PC64_OVERLAY", win_path(save_ + "/single-screen"));
            printf("hiraku-pc: the single-screen layout from %s/single-screen\n", save_.c_str());
        }
        // the mods (docs/MODS.md): each folder the game's data folder's files laid over it, new ones
        // too (a file at <mod>/a/b is the game's data/a/b), and the songs its music data describes
        // (the loader's HK_PC64_DATA: runtime/pc64/files.c, songs.c)
        const std::vector<std::string> mods = hk::mods::folders();
        const std::string data_mods = mod_layers();
        if (!data_mods.empty()) {
            set_env("HK_PC64_DATA", data_mods);
            printf("hiraku-pc: %zu mod%s over the game's data\n", mods.size(), mods.size() == 1 ? "" : "s");
        }
        // their memory patches ([[patch]], with module = "popn.dll" at an offset in it): the loader
        // puts them in (runtime/pc64/patches.c), a line each: "WHERE ONCE ORIGINAL REPLACE"
        patches_ = hk::mods::memory_patches();
        // ... and their [[text]]s, found in the module's file: in place (patches, after the mods'
        // own) or moved by the loader (runtime/pc/textplan.h, the loader's HK_PC64_TEXTS)
        const std::string game_dll = !m["exe"].empty() ? m["exe"] : "popn.dll";
        if (!pc64_texts(game_dll)) return false;
        // ... and their [[font]]s (runtime/pc64/glyphs.c, HK_PC64_FONTS: a line each, "FALLBACK<tab>FILE
        // <tab>FOR<tab>WEIGHT<tab>SCALE<tab>RISE<tab>CHARS", "-" for none)
        std::string flist;
        for (const auto &f : hk::mods::font_fallbacks()) {
            char nums[64];
            snprintf(nums, sizeof nums, "\t%d\t%.4f\t%.4f\t", f.weight, f.scale, f.rise);
            flist += f.fallback + "\t" + (f.file.empty() ? "-" : win_path(f.file)) + "\t" + (f.for_face.empty() ? "-" : f.for_face) + nums +
                     (f.chars.empty() ? "-" : f.chars) + "\n";
        }
        std::ofstream(save_ + "/mods-fonts.txt", std::ios::trunc) << flist;
        set_env("HK_PC64_FONTS", flist.empty() ? "" : win_path(save_ + "/mods-fonts.txt"));
        if (!flist.empty()) printf("mods: %zu fallback face%s for the game's letters\n", hk::mods::font_fallbacks().size(),
                                   hk::mods::font_fallbacks().size() == 1 ? "" : "s");
        std::string plist;
        for (size_t i = patches_.size(); i-- > 0;)   // (the 64-bit loader's patches go by module and offset)
            if (patches_[i].find >= 0) {
                fprintf(stderr, "mods: %s: a [[patch]] at a [[find]]'s place isn't the 64-bit games' yet (left out; a [[hook]]'s at can be one)\n",
                        patches_[i].mod.c_str());
                patches_.erase(patches_.begin() + (long)i);
            }
        for (const auto &p : patches_) {
            char a[96];
            snprintf(a, sizeof a, "%s%s%08x %d ", p.module.c_str(), p.module.empty() ? "" : "+", p.address, p.once ? 1 : 0);
            std::string o, r;
            char x[3];
            for (size_t k = 0; k < p.original.size(); k++)   // ("??": a byte the mod doesn't carry, patches.c)
                if (!p.mask.empty() && !p.mask[k]) o += "??";
                else snprintf(x, sizeof x, "%02x", p.original[k]), o += x;
            for (uint8_t v : p.replace) snprintf(x, sizeof x, "%02x", v), r += x;
            plist += a + (o.empty() ? std::string("-") : o) + " " + r + "\n";
        }
        // (no limit to their number: the loader reads them all; the link tells of the first 256)
        std::ofstream(save_ + "/mods-patches.txt", std::ios::trunc) << plist;
        set_env("HK_PC_PATCHES", plist.empty() ? "" : win_path(save_ + "/mods-patches.txt"));
        if (!plist.empty()) printf("mods: %zu memory patches go to the game\n", patches_.size());
        // ... and their [[find]]s, [[hook]]s and game scripts (runtime/pc64/hooks.c, hiraku-lua64.dll)
        finds_ = hk::mods::find_specs();
        if (finds_.size() > HK_PC_FINDS) {
            fprintf(stderr, "mods: %zu [[find]]s; a PC game takes %u\n", finds_.size(), HK_PC_FINDS);
            return false;
        }
        const std::string fl = hk::pc::find_list(finds_);
        std::ofstream(save_ + "/mods-finds.txt", std::ios::trunc) << fl;
        set_env("HK_PC_FINDS", fl.empty() ? "" : win_path(save_ + "/mods-finds.txt"));
        if (!hand_hooks("hiraku-lua64.dll")) return false;
        { std::ofstream(save_ + "/pc.log", std::ios::trunc); }
        if (pc64_program_ != contents_)
            printf("hiraku-pc: %s from %s, its data from %s; saves in %s\n", game_.c_str(), pc64_program_.c_str(), contents_.c_str(), save_.c_str());
        else
            printf("hiraku-pc: %s from %s; saves in %s\n", game_.c_str(), contents_.c_str(), save_.c_str());
        fflush(stdout);
        return true;
    }

    // The mods' folders for a loader that lays them over the game's data itself (pc64, pc32: their
    // HK_PC64_DATA, HK_PC32_DATA, "DIR;DIR"): each mod's chosen [[files]] folders, then its own; and
    // HK_PC_DATA_SKIP, "N:PATH;N:PATH", the folders in the N-th of them that aren't the game's files at
    // their paths (its [[files]] folders), which their music data's search leaves out
    std::string mod_layers() {
        std::string dirs, skip;
        const std::vector<hk::mods::Layer> layers = hk::mods::layers();
        for (size_t i = 0; i < layers.size(); i++) {
            dirs += (dirs.empty() ? "" : ";") + win_path(layers[i].dir);
            for (std::string f : layers[i].left_out) {
                for (char &c : f)
                    if (c == '/') c = '\\';
                skip += (skip.empty() ? "" : ";") + std::to_string(i) + ":" + f;
            }
        }
        set_env("HK_PC_DATA_SKIP", skip);
        return dirs;
    }

    // The last 32-bit PC pop'n (PLAN.md section 35): hiraku-pc32.exe (runtime/pc32/) starts Konami's
    // AVS2 and popn22.dll. The save folder's run/ is AVS2's root, as the cabinet's contents folder:
    // modules/ copied with HIRAKU's DLLs in place of Konami's board and reader and the loader beside
    // them (the DLLs take the modules in the program's folder as the game's: runtime/pc/cabinet.c),
    // prop/ copied (the game's settings start from its defaults there), data/ the game's (a link),
    // dev/ the cabinet's NVRAM. machine.txt: core=pc, loader=pc32, contents=PATH, family=pcpopn
    bool init_pc32(const Options &o, std::map<std::string, std::string> &m, const std::string &contents) {
        pc32_ = true;
        g_plain_letters = true;   // (win_path)
        contents_ = contents;
        if (contents_.empty() || !hk::sys::is_dir(contents_ + "/modules") || !hk::sys::is_dir(contents_ + "/data")) {
            fprintf(stderr, "hiraku-pc: %s isn't the game's folder (modules/, prop/, data/)\n", contents_.c_str());
            return false;
        }
        if (m.count("family")) family_ = m["family"];
        exe_ = "hiraku-pc32.exe";
        program_ = contents_ + "/modules";
        save_ = o.nvram_dir.empty() ? hk::user_data_dir(o.root) + "/" + game_ : o.nvram_dir;
        if (!take_save_folder()) return false;
        const std::string run = save_ + "/run";
        run_prog_ = run + "/modules";
        mkdirs(run_prog_);
        mkdirs(run + "/prop/defaults");
        if (!copy_program(program_, run_prog_) || !copy_in(bin_dir() + "/pc/" + exe_, run_prog_ + "/" + exe_)) return false;
        for (const char *dir : {"prop", "prop/defaults"})
            for (const std::string &f : list_files(contents_ + "/" + dir))
                if (!copy_in(contents_ + "/" + dir + "/" + f, run + "/" + dir + "/" + f)) return false;
        if (!link_folder(run + "/data", contents_ + "/data", "data")) return false;
        // On a hard disk: what the song list reads on the game's frame thread as it moves, ahead
        // (runtime/pc/readahead.h): the songs' banners whole, and each song's preview, in the last
        // 768 KB of its sound pack (0.47 to 0.70 MB from its end in a sample of 30) and the pack's header
        if (hk::pc::on_hard_disk(contents_ + "/data")) {
            std::vector<std::pair<std::string, uint64_t>> ahead = {{contents_ + "/data/tex/system/kc.ifs", 0}};
            std::error_code ec;
            for (const auto &d : std::filesystem::directory_iterator(contents_ + "/data/sd", ec))
                for (const std::string &f : list_files(d.path().string()))
                    if (f.size() > 4 && f.compare(f.size() - 4, 4, ".ifs") == 0) ahead.push_back({d.path().string() + "/" + f, 768 << 10});
            hk::pc::read_ahead(std::move(ahead), "the song list's previews");
        }
        // DXVK's 32-bit Direct3D 9 when it is in bin/pc/dxvk32/ (Wine's own draws the game's pictures
        // after its start-up checks magnified into a corner, as the 64-bit game's: PLAN.md section 32)
        const std::string dxvk = bin_dir() + "/pc/dxvk32/d3d9.dll";
        dxvk32_ = file_size(dxvk) != UINT64_MAX && copy_in(dxvk, run_prog_ + "/d3d9.dll");
        std::string error;
        ea_.read_card_files(save_, &error);
        if (!error.empty()) fprintf(stderr, "%s\n", error.c_str());
        if (!start_eamuse(o.root)) return false;
        hk::host::popnio_default_dll(program_ + "/ezusb.dll");
        if (!make_link()) return false;
        set_env("HK_PC_HZ", "0");   // the shell paces
        set_env("HK_PC_PRESS_TIME", press_time_ ? "1" : "");
        set_env("HK_PC_JUDGE_OFFSET", judge_offset_ ? std::to_string(judge_offset_) : "");
        set_env("HK_PC_LOG", win_path(save_ + "/pc.log"));
        set_env("HK_PC32_LOG", win_path(save_ + "/pc.log"));
        if (!ea_.pcbid.empty()) set_env("HK_PC32_PCBID", ea_.pcbid);   // (-p: the cabinet's own, not ea3-config's)
        set_env("HK_PC32_SKIP_TUTORIAL", skip_tutorial_ ? "1" : "");
        code_ = m.count("exe") ? m["exe"] : "popn22.dll";
        set_env("HK_PC_PROGRAM", code_);   // the game's own code: the DLL, not the loader
        if (!hand_patches()) return false;   // its [[rate]]s and memory patches (in the DLL)
        if (!patches_.empty()) printf("mods: %zu memory patches go to the game\n", patches_.size());
        // the mods (docs/MODS.md): each folder laid over the game's data folder, new files too, and
        // inside its packs (<pack>_ifs/<member>), as ifs_layeredfs (the loader's HK_PC32_DATA: files.c)
        const std::vector<std::string> mods = hk::mods::folders();
        set_env("HK_PC32_DATA", mod_layers());
        if (!mods.empty()) printf("hiraku-pc: %zu mod%s over the game's data\n", mods.size(), mods.size() == 1 ? "" : "s");
        { std::ofstream(save_ + "/pc.log", std::ios::trunc); }
        printf("hiraku-pc: %s from %s; saves in %s\n", game_.c_str(), contents_.c_str(), save_.c_str());
        fflush(stdout);
        return true;
    }

    const std::string &family() const override { return family_; }
    void set_frame_hook(FrameHook h) override { frame_hook_ = std::move(h); }
    void set_audio_sink(AudioSink s) override { audio_sink_ = std::move(s); }
    int audio_rate() const override { return HK_PC_AUDIO_RATE; }
    bool audio_per_frame() const override { return true; }   // each picture brings its frame's sound
    void set_on_fatal(std::function<void()> f) override { on_fatal_ = std::move(f); }
    double native_rate() const override { return pc64_ ? 120.0 : cab_hz(); }   // the cabinet's (a [[rate]]'s ticks)
    int monitor_khz() const override { return 31; }   // a PC's VGA monitor
    // the 64-bit PC pop'n: 1920x1080, square pixels; IIDX's 640x480 shown on its cabinet's widescreen
    // monitor (as Twinkle's IIDX)
    double display_aspect() const override { return pc64_ ? 0.0 : family_ == "iidx" ? 16.0 / 9.0 : c33_ ? 0.0 : 4.0 / 3.0; }
    // the C33 cabinet's frame (c33.h): its main screen and its touch panel with the small display
    // side by side, square pixels, each half a screen of its own (runtime/pc/ezusb_c33.c)
    int screens() const override { return c33_ ? 2 : 1; }
    double seconds() const override { return sec0_ + (double)(tick_ - t0_) / ghz(); }
    // The game's memory is its own process's: only the words a mod's [[rate]] watches, as the DLL
    // last copied them (link.h, v9)
    const uint8_t *mem(uint32_t addr, uint32_t len) const override {
        if (!link_ || len > 4) return nullptr;
        for (uint32_t i = 0; i < HK_PC_WATCHES; i++)
            if (link_->watch_addr[i] == addr && addr) {
                watch_copy_[i] = link_->watch_val[i];
                return (const uint8_t *)&watch_copy_[i];
            }
        return nullptr;
    }
    // A mod's [[rate]] (docs/MODS.md): the game draws hz pictures a second from the next shown frame
    // (0: the cabinet's own again). Its clock, its sound's samples and the shell's time go on
    // without a jump; the DLL counts the cabinet's ticks for the patches tied to the rate
    bool frame_repeated() const override { return repeating_; }
    bool mod_memory() const override { return false; }   // (mem(): the watched words only)
    // Hooks ([[hook]], docs/MODS.md, "The PC games"): in the game's own process, HIRAKU's DLL there
    // putting each in place (runtime/pc/hooks.c); the 32-bit games' (x86) registers; the 64-bit
    // loader's (x64: runtime/pc64/hooks.c) since 2026-12-07
    void mod_for(const std::string &root, const std::string &game) override {
        auto m = hk::read_kv(root + "/dumps/" + game + "/machine.txt");
        mods_pc64_ = m["loader"] == "pc64";
        // the host scripts' hk.shared: the store the game scripts share (link.h v20), read and
        // written in the link (none before it's made: nil, and a set fails)
        hk::modscript::set_shared([this](const std::string &key, int64_t &v) { return shared_get(key, v); },
                                  [this](const std::string &key, int64_t v) { return shared_set(key, v); });
    }
    // a slot of the shared store by its name (made when `make`), as gamescript.c takes one
    hk_pc_slot *shared_slot(const std::string &key, bool make) const {
        hk_pc_mods *m = link_mods();
        if (!m || key.size() >= sizeof m->shared[0].name) return nullptr;
        for (hk_pc_slot &s : m->shared)
            if (__atomic_load_n(&s.state, __ATOMIC_ACQUIRE) == 2 && key == s.name) return &s;
        if (!make) return nullptr;
        for (hk_pc_slot &s : m->shared) {
            uint32_t free_ = 0;
            if (__atomic_compare_exchange_n(&s.state, &free_, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                snprintf(s.name, sizeof s.name, "%s", key.c_str());
                __atomic_store_n(&s.value, 0, __ATOMIC_RELAXED);
                __atomic_store_n(&s.state, 2u, __ATOMIC_RELEASE);
                return &s;
            }
        }
        return nullptr;
    }
    bool shared_get(const std::string &key, int64_t &v) const {
        const hk_pc_slot *s = shared_slot(key, false);
        if (s) v = __atomic_load_n(&s->value, __ATOMIC_ACQUIRE);
        return s != nullptr;
    }
    bool shared_set(const std::string &key, int64_t v) {
        hk_pc_slot *s = shared_slot(key, true);
        if (s) __atomic_store_n(&s->value, v, __ATOMIC_RELEASE);
        return s != nullptr;
    }
    // hooks and game scripts (in the game's process): the 32-bit games
    std::vector<std::string> mod_capabilities() const override {
        // (the 64-bit loader's: [[font]], and [[text]]s moved when longer than their room; its hooks and
        // game scripts since 2026-12-07, runtime/pc64/hooks.c; the kept store both, runtime/pc/modstore.h)
        return mods_pc64_ ? std::vector<std::string>{"fonts", "text-move", "hook", "game-script", "game-memory", "game-call", "find", "store"}
                          : std::vector<std::string>{"hook", "game-script", "game-memory", "game-call", "find", "store"};
    }
    std::vector<std::string> mod_registers() const override {
        if (mods_pc64_)   // (runtime/pc64/hooks.c's numbers: their places here)
            return {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "rflags"};
        return {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "eflags"};   // (hooks.c's numbers: their places here)
    }
    bool mod_hooks_elsewhere() const override { return true; }
    // The program the mods' patches are for (a mod's 'program' SHA-1, the log's name for it): the
    // game's own, where machine.txt names it (not the loaders' games, whose code is in a DLL)
    std::string mod_program_file(const std::string &root, const std::string &game) const override {
        const std::string dumps = root + "/dumps/" + game;
        auto m = hk::read_kv(dumps + "/machine.txt");
        // the loaders' games: their code is the DLL the loader starts (popn22.dll, popn.dll), in the
        // game's folder's modules/
        if (m.count("loader") && !m["contents"].empty()) {
            // (a 64-bit game's program from another folder than its data's: program=)
            const std::string c = m["loader"] == "pc64" && !m["program"].empty() ? m["program"] : m["contents"];
            const std::string dll = !m["exe"].empty() ? m["exe"] : m["loader"] == "pc64" ? "popn.dll" : "popn22.dll";
            const auto full = [&](const std::string &p) { return p[0] == '/' || (p.size() > 1 && p[1] == ':') ? p : dumps + "/" + p; };
            // (a version made of updates over a base: the last update's DLL when it has one)
            for (int i = 9; i >= 1 && m["loader"] == "pc64"; i--) {
                const std::string u = m[i == 1 ? "update" : "update" + std::to_string(i)];
                if (!u.empty() && file_size(full(u) + "/modules/" + dll) != UINT64_MAX) return full(u) + "/modules/" + dll;
            }
            return full(c) + "/modules/" + dll;
        }
        if (m.count("loader") || m["program"].empty() || m["exe"].empty()) return {};
        const std::string p = m["program"];
        return (p[0] == '/' || (p.size() > 1 && p[1] == ':') ? p : dumps + "/" + p) + "/" + m["exe"];
    }
    bool set_vsync_rate(double hz) override {
        if (pc64_) return false;
        want_hz_ = hz > 0 ? hz : cab_hz();
        rate_pics_.clear();
        return true;
    }
    // The game's time to a picture drawn and read back, from its frame's start: the 108th of the last
    // 120 at the rate set (a [[rate]] steps down when it doesn't fit: host/ratestep.h)
    double picture_ms() const override {
        if (rate_pics_.size() < 120) return 0;
        std::vector<float> v = rate_pics_;
        std::nth_element(v.begin(), v.begin() + 107, v.end());
        return v[107];
    }
    uint64_t frame_count() const override { return frame_; }
    // the game's polls of its board (link.h's game_alive: the DLL's or the loader's count), 0 before
    // the game is linked
    int64_t controls_read() const override { return link_ ? (int64_t)link_->game_alive : 0; }

    // No in-between pictures at all (render_between below): the loaders' games, whose Direct3D the DLL
    // doesn't replay, and --game-ahead
    bool makes_in_between() const override { return !(ahead_ || pc64_ || pc32_); }

    // In-between pictures for a display faster than the game (--smooth-motion, docs/SMOOTH.md). The
    // PC IIDX games count everything in frames, so their notes can't be drawn more often by the game
    // itself: the game's own Direct3D draws its last frame again (runtime/pc/d3d8.c), with what goes
    // with the scroll (the notes, the bar lines) moved on along the scroll's steady line, and nothing
    // else (the movie, the gauge, the effects as the game drew them). The quads of the frame are paired
    // with the frame before's (the same texture and size, hiraku/scroll_guess.h votes the scroll).
    // Only while the game waits for its next frame (not with --game-ahead).
    const uint32_t *render_between(double t, int &w, int &h) override {
        if (!link_ || !makes_in_between()) return nullptr;
        if (!link_->smooth) {   // the DLL records from the next frame on
            link_->smooth = 1;
            return nullptr;
        }
        // the frame shown: the last picture counted (once its batch is drawn the game has gone on,
        // and may count the next while this one's refreshes are shown)
        const uint32_t seq = shown_seq_;
        if (seq != batch_seq_ && (link_->quads_seq != seq || link_->frame_go == seq)) return nullptr;
        if (seq != between_seq_) {   // a new frame: its quads paired with the frame before's
            const bool follows = seq == between_seq_ + 1;
            between_seq_ = seq;
            prev_quads_.swap(quads_);
            if (!follows) prev_quads_.clear();
            const auto *q = (const hk_pc_quad *)((const char *)link_ + HK_PC_QUAD_LIST);
            quads_.assign(q, q + std::min<uint32_t>((uint32_t)link_->quads_n, HK_PC_QUADS));
            // Only what can be a note: the IIDX games' fall straight down, so a quad is paired with a
            // look-alike at the same x above it (a menu's hundreds of letters and tiles of one texture,
            // each paired with all the others, made a million candidates: 20 ms a frame), or with
            // itself where it was: what stands still doesn't vote (a screen of text paired each letter
            // with the same letter a line up, all of it "falling" 24 pixels a frame)
            std::vector<hk::ScrollGuess::Candidate> cands;
            for (int i = 0; i < (int)quads_.size() && cands.size() < 20000; i++)
                for (int j = 0; j < (int)prev_quads_.size(); j++) {
                    const hk_pc_quad &c = quads_[(size_t)i], &p = prev_quads_[(size_t)j];
                    const int dy = c.y - p.y;
                    if (c.tex != p.tex || c.x != p.x || c.w != p.w || c.h != p.h || dy < 0 || dy > hk::ScrollGuess::REACH) continue;
                    cands.push_back({i, j, 0, dy, 0, true});
                }
            const std::vector<int> paired = scroll_.pair(seq, (int)quads_.size(), cands, true);
            std::vector<int> from(quads_.size(), -1);
            prev_falls_.swap(falls_);
            prev_moves_.swap(moves_);
            moves_.assign(quads_.size(), {0, 0});
            falls_.assign(quads_.size(), 0);
            for (size_t i = 0; i < quads_.size(); i++)
                if (paired[i] >= 0) {
                    const auto &c = cands[(size_t)paired[i]];
                    moves_[i] = {c.dx, c.dy}, from[i] = c.from;
                    // falling as it fell the frame before (a step 2 or 3 pixels: within one): a note. A
                    // blinking line of text paired with the same letters a line above moved once only
                    const size_t f = (size_t)c.from;
                    const bool same = f < prev_falls_.size() && std::abs(prev_moves_[f].second - c.dy) <= 1;
                    falls_[i] = same ? prev_falls_[f] + 1 : 1;
                }
            scroll_.frame(seq, moves_, from);
            // play under way: something has fallen steadily for half a second without a break (the
            // notes, at least the bar lines). A result screen's digits counting up fell a few frames
            bool falling = false;
            for (const int f : falls_) falling |= f >= 3;
            falling_for_ = falling && follows ? falling_for_ + 1 : 0;
            // The lanes: where a bar line (wide, a pixel or two tall) has fallen in the last 5
            // seconds; only what falls inside them is moved (a panel's rolling text below them fell at
            // the notes' speed too)
            for (size_t i = 0; i < quads_.size(); i++) {
                const hk_pc_quad &q = quads_[i];
                if (falls_[i] < 3 || q.h > 3 || q.w < 60) continue;
                bool known = false;
                for (Lane &l : lanes_)
                    if (std::abs(l.x0 - q.x) <= 2 && std::abs(l.x1 - (q.x + q.w)) <= 2) l.seen = seq, known = true;
                if (!known) lanes_.push_back({q.x, q.x + q.w, seq});
            }
            std::erase_if(lanes_, [&](const Lane &l) { return seq - l.seen > 300; });
        }
        // All the frame's refreshes' pictures at once, while the game waits for its next frame (its
        // go stays where display sync puts it, just in time: given early, its controls were read a
        // frame sooner); the window then asks for each by its moment (pacing::phase).
        if (batch_seq_ != seq) {
            batch_seq_ = seq;
            batch_.clear();
            const int k = std::max(1, hk::host::pacing::refreshes_per_frame());
            std::vector<double> ts;
            for (int i = 0; i < k; i++) ts.push_back(hk::host::pacing::phase(i));
            if (std::none_of(ts.begin(), ts.end(), [&](double x) { return std::fabs(x - t) < 1e-9; })) ts.push_back(t);
            for (const double bt : ts) {
                Between b{bt, {}};
                const uint64_t late = between_late_;
                draw_between(bt, b.pixels);
                batch_.push_back(std::move(b));
                // the game didn't draw it in time (it isn't waiting any more): the frame's others
                // would each be waited for as long, for nothing
                if (between_late_ != late) break;
            }
        }
        const Between *best = nullptr;
        for (const Between &b : batch_)
            if (!best || std::fabs(b.t - t) < std::fabs(best->t - t)) best = &b;
        if (!best || best->pixels.empty()) return nullptr;
        w = (int)link_->frame_w, h = (int)link_->frame_h;
        return best->pixels.data();
    }
    // One in-between picture, `t` of a frame on, drawn by the game (empty: nothing moved a whole
    // pixel, or it couldn't)
    void draw_between(double t, std::vector<uint32_t> &out) {
        out.clear();
        auto *move = (int16_t(*)[2])((char *)link_ + HK_PC_QUAD_MOVE);
        bool any = false;
        for (size_t i = 0; i < quads_.size(); i++) {
            int ox = 0, oy = 0;
            if (falling_for_ >= 30 && falls_[i] >= 3 && in_lanes(quads_[i]) && scroll_.scrolls(moves_[i].first, moves_[i].second))
                scroll_.offset(moves_[i].first, moves_[i].second, t, ox, oy, (int)i);
            move[i][0] = (int16_t)ox, move[i][1] = (int16_t)oy;
            any |= ox || oy;
        }
        if (!any) return;
        std::atomic_thread_fence(std::memory_order_release);
        const uint32_t req = link_->between_req + 1;
        link_->between_req = req;
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
        while (link_->between_done != req) {
            if (std::chrono::steady_clock::now() > until) {
                between_late_++;
                return;
            }
            std::this_thread::yield();
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (!link_->between_ok) return;
        const auto *px = (const uint32_t *)((const char *)link_ + HK_PC_BETWEEN);
        out.assign(px, px + (size_t)link_->frame_w * link_->frame_h);
        between_drawn_++;
    }
    struct Between {
        double t;
        std::vector<uint32_t> pixels;
    };
    std::vector<Between> batch_;
    uint32_t batch_seq_ = ~0u, shown_seq_ = ~0u;   // shown_seq_: the picture being shown
    hk::ScrollGuess scroll_;
    uint32_t between_seq_ = ~0u;
    std::vector<hk_pc_quad> quads_, prev_quads_;
    std::vector<std::pair<int, int>> moves_, prev_moves_;
    std::vector<int> falls_, prev_falls_;   // the frames each quad has fallen steadily
    int falling_for_ = 0;                    // the frames something has
    struct Lane { int x0, x1; uint32_t seen; };
    std::vector<Lane> lanes_;
    // a quad a note could be: no wider than the lanes, no taller than a few notes, no narrower than a
    // key's (a result screen's falling sparks, 6 pixels, came after a stage), inside them
    bool in_lanes(const hk_pc_quad &q) const {
        if (q.w < 12 || q.w > 160 || q.h > 64) return false;
        for (const Lane &l : lanes_)
            if (q.x >= l.x0 - 2 && q.x + q.w <= l.x1 + 2) return true;
        return false;
    }
    uint64_t between_drawn_ = 0, between_late_ = 0;
    // The C02 cabinet's turntables: the host's counts (1024 a turn) to the board's 0-255
    void turntable_add(int player, int delta) override {
        if (!(iidx_pad_ || c33_) || !link_ || player < 0 || player > 1) return;
        tt_frac_[player] += delta;
        const int whole = tt_frac_[player] / 4;
        tt_frac_[player] -= whole * 4;
        link_->turntable[player] = (uint8_t)(link_->turntable[player] + whole);
    }
    // The C02 cabinet's 16-segment ticker; and a 64-bit game of the family "iidx"'s, in the older
    // cabinet's mode (its BI2A board's, runtime/pc64/bi2a.c: the newer cabinet's board has none, the
    // ticker stays empty)
    std::string display_text() const override {
        if (!(c02_ || (pc64_ && iidx_pad_)) || !link_) return {};
        std::string t((const char *)link_->ticker, 9);
        t.erase(std::find(t.begin(), t.end(), '\0'), t.end());
        return t;
    }
    // The performance overlay's lines (host/statsview.h): how the game keeps up, in its own process
    void overlay_lines(std::vector<std::string> &lines) override {
        if (!link_) return;
        const auto now = std::chrono::steady_clock::now();
        const double sec = std::chrono::duration<double>(now - ov_.at).count();
        const uint32_t seq = link_->frame_seq, cpu = link_->cpu_ms, cpu_at = link_->cpu_at_ms;
        char b[96];
        if (ov_.set && sec > 0.2 && seq >= ov_.seq) {
            snprintf(b, sizeof b, "the game drew %.1f pictures a second", (seq - ov_.seq) / sec);
            lines.push_back(b + (repeats_ != ov_.repeats ? ", " + std::to_string(repeats_ - ov_.repeats) + " shown again" : std::string()));
        }
        if (cpu_at != ov_.cpu_at) {   // the DLL's reading, about once a second: the share between two
            if (ov_.cpu_at && cpu >= ov_.cpu) ov_.share = 100.0 * (cpu - ov_.cpu) / (double)(uint32_t)(cpu_at - ov_.cpu_at);
            ov_.cpu = cpu, ov_.cpu_at = cpu_at;
        }
        if (ov_.share >= 0) {
            snprintf(b, sizeof b, "the game's process: %.0f %% of one processor", ov_.share);
            lines.push_back(b);
        }
        if (!go_to_shell_.empty()) {   // the last second's frames: from each one's start
            const size_t n = std::min<size_t>(60, go_to_shell_.size());
            double read = 0, here = 0;
            for (size_t i = go_to_shell_.size() - n; i < go_to_shell_.size(); i++) read += pad_read_[i], here += go_to_shell_[i];
            snprintf(b, sizeof b, "its frame: controls read +%.1f ms, picture +%.1f", read / (double)n, here / (double)n);
            lines.push_back(b);
        }
        if (!late_runs_.empty()) {
            snprintf(b, sizeof b, "hold-ups: %zu, the last at %.0f s of the run", late_runs_.size(), late_runs_.back().t);
            lines.push_back(b);
        }
        if (between_drawn_ || between_late_) {
            snprintf(b, sizeof b, "in-between pictures: %llu, %llu not answered", (unsigned long long)between_drawn_,
                     (unsigned long long)between_late_);
            lines.push_back(b);
        }
        ov_.set = true, ov_.at = now, ov_.seq = seq, ov_.repeats = repeats_;
    }
    void report() override {
        printf("hiraku-pc: %llu frames shown, %llu of them again while the game drew none\n", (unsigned long long)frame_,
               (unsigned long long)repeats_);
        if (made_up_ || not_made_up_)
            printf("hiraku-pc: the game late for %llu frames and drew them at once after (its notes kept with its music)%s\n",
                   (unsigned long long)made_up_,
                   not_made_up_ ? (", " + std::to_string(not_made_up_) + " more in pauses (as they came)").c_str() : "");
        if (frame_padded_ || frame_dropped_)
            printf("hiraku-pc: the 64-bit loader's sound a frame's at a time (no display sync): %.2f s of silence where it had "
                   "none yet, %.2f s dropped to stay within a frame and a half of it\n", frame_padded_ / (double)HK_PC_AUDIO_RATE,
                   frame_dropped_ / (double)HK_PC_AUDIO_RATE);
        if (not_made_up_rate_)
            printf("hiraku-pc: at the mod's rate (in a song), %llu pictures late by more than half a second together were not made "
                   "up: the game couldn't keep the rate (the rate steps down when its pictures take too long)\n",
                   (unsigned long long)not_made_up_rate_);
        if (!late_runs_.empty()) {   // when (a loading screen's is the game's own; one in a song shows)
            // (HK_LOG_ALL_SLOW=1: all of them, kept up to logall::kMost, 50 to a line: shell/logall.h)
            const bool all = hk::logall::on();
            const size_t kept = all ? (size_t)hk::logall::kMost : 400;
            std::string l;
            size_t shown = 0;
            for (const LateRun &r : late_runs_) {
                if (!all && shown == 60) {
                    l += " ...";
                    break;
                }
                if (all && shown && shown % 50 == 0) {
                    printf("hiraku-pc: the game's hold-ups (the second of the run: frames shown again): %s,\n", l.c_str());
                    l.clear();
                }
                shown++;
                char b[48];
                if (r.made) snprintf(b, sizeof b, "%s%.1f s: %u (%u made up)", l.empty() ? "" : ", ", r.t, r.n, r.made);
                else snprintf(b, sizeof b, "%s%.1f s: %u", l.empty() ? "" : ", ", r.t, r.n);
                l += b;
            }
            char first[48] = "";
            if (late_runs_.size() >= kept) snprintf(first, sizeof first, " (the first %zu kept)", kept);
            printf("hiraku-pc: the game's hold-ups (the second of the run: frames shown again): %s%s\n", l.c_str(), first);
        }
        if (late_short_) {   // (late_picture_line)
            static const char *gaps[GAP_BINS] = {"<1", "1-2", "2-2.5", "2.5-3", "3-3.5", "3.5-5", "5-5.5", "5.5-6", "6-8", "8-10", "10-20", "20+"};
            std::string l;
            for (int i = 0; i < GAP_BINS; i++)
                if (late_gaps_[i]) l += (l.empty() ? "" : ", ") + std::string(gaps[i]) + " s: " + std::to_string(late_gaps_[i]);
            printf("hiraku-pc: the game's moments late once its sound started (1-12 frames shown again): %llu; its go seen late (the loader "
                   "waiting for it) %llu, its own frame long %llu (the go's lateness measured for %llu of them, inferred for the rest); the "
                   "time from one to the next: %s\n", (unsigned long long)late_short_, (unsigned long long)late_go_seen_,
                   (unsigned long long)late_own_, (unsigned long long)late_measured_, l.empty() ? "-" : l.c_str());
        }
        if (feeder_starts_)   // (stop_feeder has run: shutdown comes first)
            printf("hiraku-pc: the sound by a thread of its own: started %llu time%s, %.2f s of CPU in %.0f s (%.2f %% of a core)%s\n",
                   (unsigned long long)feeder_starts_, feeder_starts_ == 1 ? "" : "s", feeder_cpu_ms_ / 1000, feeder_wall_s_,
                   feeder_wall_s_ > 0 ? feeder_cpu_ms_ / 10 / feeder_wall_s_ : 0.0,
                   fed_lost_ ? (", " + std::to_string(fed_lost_) + " samples lost to the main thread's consumers (held up 6 s)").c_str() : "");
        gpu_picture_report();
        if (hooks_n_ || !scripts_.empty()) {   // the hooks' last counts (mods::report says them), and those never in place
            hooks_said();
            const auto specs = hk::mods::hook_specs();
            for (size_t i = 0; i < hooks_n_ && i < specs.size(); i++)
                if (hook_said_[i] == HK_PC_HOOK_NONE)
                    fprintf(stderr, "mods: %s: its hook at 0x%08x was never put in: %s\n", specs[i].mod.c_str(), specs[i].at,
                            hk::pc::hook_refusal(HK_PC_HOOK_NONE).c_str());
        }
        if (between_drawn_ || between_late_)   // --smooth-motion (render_between)
            printf("hiraku-pc: smooth motion: %llu in-between pictures drawn by the game, %llu asked for and not answered\n",
                   (unsigned long long)between_drawn_, (unsigned long long)between_late_);
        // Where a frame's time goes, from the game's start (frame_go) to its picture in the shell's
        // hands; the shell's "video:" line goes on from its frame start (here: the same moment,
        // unless --game-ahead) to the display
        auto stat = [](std::vector<float> v) {
            if (v.empty()) return std::string("-");
            std::sort(v.begin(), v.end());
            double sum = 0;
            for (float x : v) sum += x;
            char b[64];
            snprintf(b, sizeof b, "mean %.2f ms, p99 %.2f", sum / (double)v.size(), (double)v[v.size() * 99 / 100]);
            return std::string(b);
        };
        if (!go_to_shell_.empty())
            printf("hiraku-pc: the game's frame (%s), from its start: its controls read %s; its picture drawn and read back %s; "
                   "in the shell's hands %s\n",
                   ahead_ ? "drawn ahead" : "started with the shell's", stat(pad_read_).c_str(), stat(drawn_).c_str(),
                   stat(go_to_shell_).c_str());
        if (noticed_[1] || noticed_[2])
            printf("hiraku-pc: the pictures noticed: by the game's signal %llu, at the end of a 1 ms wait %llu, by looking %llu, "
                   "after a nap %llu\n",
                   (unsigned long long)noticed_[1], (unsigned long long)noticed_[2], (unsigned long long)noticed_[0],
                   (unsigned long long)noticed_[3]);
        else if (noticed_[0] || noticed_[3])
            printf("hiraku-pc: the pictures noticed by looking %llu, after a nap %llu (no signal from the game%s)\n",
                   (unsigned long long)noticed_[0], (unsigned long long)noticed_[3],
                   picture_event_ ? "" : ": HK_PC_PICTURE_EVENT=0, or not Windows");
        // the 64-bit loader's: "drawn and read back" above in its parts, and its wait for the go
        if (!rb_get_.empty())
            printf("hiraku-pc: the 64-bit loader's frame (%zu pictures): from the go, the game's own drawing %s, then the read-back: "
                   "the GPU's picture to system memory (GetRenderTargetData + LockRect: the wait for the GPU and the transfer) %s, "
                   "its copy into the link %s; the game's wait for its next go %s; pictures shown straight from the link %llu, "
                   "copied first %llu, copied later to be shown again %llu\n",
                   rb_get_.size(), stat(own_draw_).c_str(), stat(rb_get_).c_str(), stat(rb_copy_).c_str(), stat(go_wait_).c_str(),
                   (unsigned long long)pictures_direct_, (unsigned long long)pictures_copied_, (unsigned long long)pictures_kept_);
        if (!key_to_sound_.empty() && getenv("HK_PC_KEYLOG"))   // rough: the next sound the game starts after a press
            printf("hiraku-pc: a button down to its sound handed to the sound output (%zu presses): %s\n", key_to_sound_.size(),
                   stat(key_to_sound_).c_str());
    }

    // The game runs; each picture it draws goes to the shell, which shows it and paces. While it
    // draws none (starting, loading), the last is shown again a 60th of a second on, so the window
    // keeps answering.
    [[noreturn]] void run() override {
        // smooth motion: the Direct3D 8 games' vertex buffers kept in copies from the start (d3d8.c)
        set_env("HK_PC_SMOOTH", hk::host::window_smooth_motion() ? "1" : "");
        gpu_picture_start();
        if (!start_game()) fatal();
        // A new save folder: the game makes its backup files and asks to be switched off and on
        // (BACKUP ERROR 5-1502); that is done for it, once, when they've been there a few seconds
        bool first_boot = !c02_ && !c33_ && !pc32_ && !pc64_ && list_files(run_e_ + "/settings").empty();
        auto backup_made = std::chrono::steady_clock::time_point{};
        // last: when the frame shown last began; the frame after it is shown again when the game
        // hasn't drawn its picture a period after that. At a mod's [[rate]], on a steady grid of the
        // frames' period (never ahead of the time each was shown at): a picture late by less than a
        // period, frame after frame (a game that can't quite keep the rate), added up when each
        // late frame began its period anew, and the shell's frames, and with them the game's music
        // (a frame's sound each), fell behind its song clock without end (2026-11-23: pop'n 18 at
        // 240 Hz, the music 25 s behind its notes 54 s into a song). A pause longer than a quarter of
        // a second (loading) starts the grid again
        auto last = std::chrono::steady_clock::now(), rate_from = last;
        auto next_slot = [&](std::chrono::steady_clock::time_point at, bool shown) {
            // (the grid only with HK_PC_RATE_GRID=1 for now: it was proven with the sound pacing, not
            // yet with display sync, where the frames' real period is the display's and not the
            // rate's own (a 120.07 Hz game on a 240.00 Hz display) and a grid of the rate's period
            // would creep away from the frames shown; until then a rate that doesn't fit steps down)
            static const bool grid = getenv("HK_PC_RATE_GRID") != nullptr && atoi(getenv("HK_PC_RATE_GRID")) == 1;
            if (!grid || ghz() < cab_hz() + 0.5) {   // the cabinet's own rate: as it was
                last = at;
                return;
            }
            if (!shown) return;   // (a picture between two shown, or one made up: still the frame's)
            const auto period = std::chrono::nanoseconds((long long)(1e9 * per_frame_ / ghz()));
            last = std::clamp(last + period, at - std::chrono::milliseconds(250), at);
        };
        uint32_t seen = link_->frame_seq, rate_pictures = seen;
        uint64_t rate_repeats = 0, rate_frames = frame_;
        for (;;) {
            if (!game_running()) {
                printf("hiraku-pc: the game ended%s\n", exit_note().c_str());
                fatal();
            }
            feeder_check();
            if (first_boot && !list_files(run_e_ + "/settings").empty()) {
                const auto now = std::chrono::steady_clock::now();
                if (backup_made == std::chrono::steady_clock::time_point{}) backup_made = now;
                else if (now - backup_made > std::chrono::seconds(5)) {
                    printf("hiraku-pc: the game has set up its backup: starting it again, as it asks\n");
                    fflush(stdout);
                    first_boot = false;
                    keep_link_picture(now, true);
                    stop_feeder();
                    stop_game();
                    link_->frame_seq = 0;
                    link_->frame_go = 0;
                    link_->events_open = 0;   // (the loader that starts again opens them again)
                    gpu_picture_restart();
                    link_->sound_on = 0;   // the game's sound starts again
                    link_->audio_frame_end = 0;
                    sound_on_ = false;
                    seen = 0;
                    pics_ = 0;
                    owed_ = 0;
                    if (!start_game()) fatal();
                }
            }
            const uint32_t seq = link_->frame_seq;
            const auto now = std::chrono::steady_clock::now();
            if (seq != seen) {
                std::atomic_thread_fence(std::memory_order_acquire);
                late_picture_line(seq, now);   // (the log's: a picture after a moment's hold-up, where its time went)
                in_pause_ = false;
                noticed_[last_wait_]++;   // (how this picture was noticed, for the report)
                last_wait_ = 0;
                seen = seq;
                shown_seq_ = seq;
                picture_timed();
                // a picture for a frame already gone by, shown again without it (the game was late):
                // not shown, and the game's next frame started at once. It times its notes by its
                // frames, its music by its sound (the shell's, a frame's for every frame shown): a
                // frame never made up leaves the notes a frame behind the music, for the song
                // ... unless its own frame took a period or more (pc/owed.h): a game that is not
                // keeping its rate, its pictures shown as they come (still owed: made up if it gets
                // quicker, else given up as in a pause), and the game's next frame started at once all
                // the same, before the show: a game whose every frame took a little over a period, its
                // go after the shell's next frame, ran at half its rate or less (pc/owed.h)
                // (the frame's time as the game's side stamped it, from its go to its picture: not the
                // time this loop came to look, which with --game-ahead holds the shell's own frame)
                const double took_ms = go_at_ == std::chrono::steady_clock::time_point{} ? 0.0   // (no go yet: as before)
                                       : link_->drawn_us / 1000.0;
                const hk::pc::OwedPicture owed = hk::pc::owed_picture(owed_, took_ms, 1e3 / ghz());
                if (!owed.show) {
                    owed_--;
                    made_up_++;
                    if (!late_runs_.empty()) late_runs_.back().made++;   // (the report: after which hold-up)
                    slow_run_ = 0;
                    keep_before_go();
                    go(seq);
                    next_slot(std::chrono::steady_clock::now(), false);
                    continue;
                }
                if (owed_ > 0 && ++slow_run_ == 120 && !slow_said_) {   // (a second's worth, none made up: not a hold-up's)
                    slow_said_ = true;
                    printf("hiraku-pc: the game is not keeping its rate: %.1f ms a frame for a %.1f ms frame: its pictures shown "
                           "as they come, its notes will fall behind its music\n", took_ms, 1e3 / ghz());
                    fflush(stdout);
                }
                if (++pics_ < per_frame_) {   // a picture between two shown (a 120 Hz game, a slower display): the next at once
                    keep_before_go();
                    go(seq);
                    next_slot(std::chrono::steady_clock::now(), false);
                    continue;
                }
                pics_ = 0;
                const int w = (int)link_->frame_w, h = (int)link_->frame_h;
                const bool ok = w > 0 && h > 0 && (uint32_t)w <= HK_PC_MAX_W && (uint32_t)h <= HK_PC_MAX_H;
                // (the picture handed over on the GPU: in one of the loader's textures, nothing read back;
                // the pixels shown with it are the last read back, and only if the window can't take it)
                const int gpu = ok ? gpu_picture_frame(w, h) : -1;
                gpu_this_ = gpu;
                // The 64-bit loader's picture shown where it is in the link, not copied first (8 MB a
                // frame at 1920x1080), when the game can't write the link while it's in use: its next
                // go comes after the show. What is shown again later (the game late) is copied then,
                // if it's still there (keep_link_picture). HK_PC_COPY_PICTURE=1: copied as before
                static const bool copy_always = getenv("HK_PC_COPY_PICTURE") && *getenv("HK_PC_COPY_PICTURE") == '1';
                const bool direct = ok && gpu < 0 && pc64_ && !ahead_ && !owed.go_at_once && !copy_always;
                if (ok && gpu < 0 && !direct) {
                    picture_.assign(link_pixels(), link_pixels() + (size_t)w * h);
                    from_link_ = false;
                    pictures_copied_++;
                } else if (ok && gpu >= 0) {
                    if (picture_.size() < (size_t)w * h) picture_.resize((size_t)w * h, 0);
                    from_link_ = false;
                }
                timed(now);
                // the next picture drawn while this one is shown, for the frame after (--game-ahead), or
                // at once while frames are owed
                if (ahead_ || owed.go_at_once) go(seq, true);
                last_gpu_ = ok ? gpu : -1;
                hk::host::gpupic::frame(last_gpu_, w, h);
                if (direct) {
                    from_link_gen_ = link_->pixels_gen;   // (even: the game waits for its go)
                    from_link_ = true;
                    keep_wait_from_ = {};
                    pictures_direct_++;
                    show(link_pixels(), w, h);
                } else if (ok) show(picture_.data(), w, h);
                else show(nullptr, 0, 0);
                hk::host::gpupic::frame(-1, 0, 0);
                gpu_picture_shown();
                // Without display sync the sound paces, as for the emulated machines; until the game's
                // sound starts, and with no window at all, the game's own rate on a steady grid
                if (!hk::host::pacing::active() && (!link_->audio_made || !window_)) {
                    const auto period = std::chrono::nanoseconds((long long)(1e9 * per_frame_ / ghz()));
                    const auto t = std::chrono::steady_clock::now();
                    due_ = due_ == std::chrono::steady_clock::time_point{} || t - due_ > std::chrono::milliseconds(100) ? t : due_ + period;
                    if (due_ > t) hk::sys::sleep_until(due_);
                }
                per_frame_ = pictures_per_frame();
                // the shell's next frame starts: the game's too (it reads its controls, draws)
                if (!ahead_ && !owed.go_at_once) go(seq);
                next_slot(std::chrono::steady_clock::now(), true);
            } else if (now - last > std::chrono::microseconds((long long)(1e6 * per_frame_ / ghz())) && keep_link_picture(now)) {
                // no picture (starting, loading): the last again (kept out of the link first, if it
                // was shown from there: else the game is writing its next, which comes in a moment)
                repeating_ = true;
                hk::host::gpupic::frame(last_rgb_ ? last_gpu_ : -1, last_w_, last_h_);   // (the same texture again)
                show(last_rgb_ ? last_rgb_ : black_.data(), last_w_, last_h_);
                hk::host::gpupic::frame(-1, 0, 0);
                repeating_ = false;
                repeats_++;
                // once the game's sound has started: owed (above), as long as it's a moment's
                // hold-up; a longer pause (loading) is the game's own, its frames as they come
                // (owed_limit: half a second's, MAX_OWED cabinet frames, more pictures at a mod's rate;
                // a 64-bit PC game's 100 ms)
                // A pause stays a pause to its end: past that limit nothing more is owed until the game's
                // next picture (else the rest of a long loading, its length less a multiple of the limit,
                // was made up after it: the next screen's first frames drawn and never shown, a jump
                // into its animation after the wait; HK_PC_PAUSE_OWES=1: as before)
                // (HK_PC_MAKE_UP=0, to compare: nothing ever owed, every picture shown as it comes)
                static const bool pause_owes = getenv("HK_PC_PAUSE_OWES") && *getenv("HK_PC_PAUSE_OWES") == '1';
                static const bool never_owe = getenv("HK_PC_MAKE_UP") && *getenv("HK_PC_MAKE_UP") == '0';
                if ((in_pause_ && !pause_owes) || (never_owe && sound_on_)) {
                    not_made_up_ += per_frame_;
                } else if (sound_on_ && (owed_ += per_frame_) > owed_limit()) {
                    not_made_up_ += owed_;
                    if (ghz() > cab_hz() + 0.5) not_made_up_rate_ += owed_;
                    owed_ = 0;
                    in_pause_ = true;
                }
                // when, for the report: a run of frames shown again, from the moment the game was
                // told to go on (its sound started: not its start-up)
                if (sound_on_) {
                    const double t = std::chrono::duration<double>(now - run_start_).count();
                    if (!late_runs_.empty() && late_runs_.back().last + 1 == frame_) late_runs_.back().last = frame_, late_runs_.back().n++;
                    else if (late_runs_.size() < (hk::logall::on() ? (size_t)hk::logall::kMost : 400)) late_runs_.push_back({t, frame_, frame_, 1});
                }
                next_slot(std::chrono::steady_clock::now(), true);
            } else if (sound_on_ && !feeder_on_ && !ahead_ && now - go_at_ > std::chrono::microseconds((long long)(5e5 * per_frame_ / ghz())) &&
                       (sound_by_frame() ? !frame_sound_ahead_ : (int32_t)(sound_for(tick_ + per_frame_) - link_->audio_made) > 0)) {
                // the picture is late (half a frame): its frame's sound goes on without it, before
                // the sound output runs dry (the game's sounds of this frame come with the next)
                if (sound_by_frame()) {   // (the 64-bit loader's: the frame's share, once)
                    frame_sound((uint32_t)(samples_at(tick_ + per_frame_) - samples_at(tick_)));
                    frame_sound_ahead_ = true;
                } else {
                    sound_until(sound_for(tick_ + per_frame_));
                    take_sound();
                }
            } else if (feeder_on_ ? !drain_direct() : sound_by_frame() || !take_sound()) {
                wait_for_picture();
            }
            if (!patches_.empty()) patches_said();
            if (hooks_n_ || !scripts_.empty() || !finds_.empty() || !patches_.empty()) hooks_said();
            if (getenv("HK_PC_RATE") && now - rate_from > std::chrono::seconds(10)) {   // how the game keeps up
                const double sec = std::chrono::duration<double>(now - rate_from).count();
                fprintf(stderr, "hiraku-pc: the game drew %.2f pictures a second, %.2f a second shown, %llu shown again\n",
                        (seq - rate_pictures) / sec, (double)(frame_ - rate_frames - (repeats_ - rate_repeats)) / sec,
                        (unsigned long long)(repeats_ - rate_repeats));
                rate_from = now, rate_pictures = seq, rate_repeats = repeats_, rate_frames = frame_;
            }
        }
    }

    void shutdown() override {
        stop_feeder();   // (what it handed on to the main thread's consumers first: --wav whole)
        stop_game();
#ifndef _WIN32
        if (!link_path_.empty()) unlink(link_path_.c_str());
#endif
    }

    int input_position(const std::string &name) const override {
        int k;
        if (link_ && name.rfind("Volume ", 0) == 0 && (k = std::atoi(name.c_str() + 7)) >= 1 && k <= 5) return link_->slider[k - 1];
        // the C33 cabinet: the window's mouse is its touch panel's ("Pointer"), and while the program
        // reads its touch keyboard the PC keyboard types ("Typing": 1)
        if (c33_ && link_ && name == "Pointer") return 0;
        if (c33_ && link_ && name == "Typing") return link_->typing ? 1 : 0;
        return -1;
    }

    bool set_input(const std::string &name, int value) override {
        if (!link_) return false;
        auto bit = [&](volatile uint32_t &w, uint32_t b) {
            if (value) w = w | b;
            else w = w & ~b;
        };
        if (c02_) return c02_input(name, value, bit);
        if (c33_) return c33_input(name, value, bit);
        // a 64-bit game of the family "iidx": the series' control names go the C02 way (its keys,
        // starts, VEFX/Effect, turntables, sliders, both players' 10-keys with Clear onto the link's
        // keypad/keypad2) - but its card stays this core's own (below: the reader, not the old
        // magnetic card)
        if (iidx_pad_ && name != "Card" && name != "P2 Card") return c02_input(name, value, bit);
        if (name.rfind("P1 Button ", 0) == 0) {
            const int k = std::atoi(name.c_str() + 10);
            if (k < 1 || k > 9) return false;
            if (value && !(link_->pad & HK_PC_PAD_BUTTON(k))) pressed_at_.store(std::chrono::steady_clock::now());
            const uint32_t was = link_->pad;
            bit(link_->pad, HK_PC_PAD_BUTTON(k));
            pad_changed(was);
        } else if (name == "P1 Big Red") {
            bit(link_->pad, HK_PC_PAD_RED);
        } else if (name == "P1 Big Blue") {
            bit(link_->pad, HK_PC_PAD_BLUE);
        } else if (name == "Test") {
            bit(link_->pad, HK_PC_PAD_TEST);
        } else if (name == "Service") {
            bit(link_->pad, HK_PC_PAD_SERVICE);
        } else if (name == "Coin 1") {
            if (value) link_->coins = link_->coins + 1;
        } else if (name == "Card") {
            if (value) present_card(ea_.card[0]);
        } else if (name == "Keypad 00" || name == "Keypad Enter") {
            bit(link_->keypad, HK_PC_KEY_00);
        } else if (name == "Keypad .") {
            bit(link_->keypad, HK_PC_KEY_DECIMAL);
        } else if (name.rfind("Keypad ", 0) == 0 && name.size() == 8 && name[7] >= '0' && name[7] <= '9') {
            bit(link_->keypad, 1u << (name[7] - '0'));
        } else {
            return false;
        }
        return true;
    }

    // A real reader's card: held to the game's reader
    // A real reader's card: player 1's, or player 2's (a second reader: the IIDX games with two,
    // the link's card_uid2 and card_seq2)
    bool card_read(int player, const std::string &number) override {
        if (player == 0) {
            present_card(number);
            return true;
        }
        if (player != 1 || number.size() != 16) return false;
        claim_magnetic(1, number);
        for (int i = 0; i < 8; i++) link_->card_uid2[i] = (uint8_t)std::stoul(number.substr(2 * i, 2), nullptr, 16);
        link_->card_seq2 = link_->card_seq2 + 1;
        printf("e-AMUSEMENT: card %s held to player 2's reader\n", number.c_str());
        return true;
    }

    // usbLamp's bits in the family's lamp order (shell/cabinet.cpp): the buttons' bits 23-31, the
    // top (HI-LAMP 1-5) bits 0-4, the sides (LEFT 1-2, RIGHT 1-2) bits 8-11, as spice2x has them.
    // The C02 cabinet's: the keys in usbLamp's bits 0-13 (player 1's first), the starts, VEFX and
    // Effect in usbLed's bits 0-3, the spotlights in the top unit's lamps, its neon
    const std::vector<uint8_t> &lamp_state() const override {
        const auto &l = hk::cab::lamps(family_);
        lamps_.resize(l.size());
        const uint32_t b = link_ ? link_->lamps : 0;
        if (c33_) {   // usbLamp's bits 2 and 3 (runtime/pc/ezusb_c33.c)
            for (size_t i = 0; i < l.size(); i++) lamps_[i] = l[i].name == "Lamp 1" ? (b >> 2 & 1) : l[i].name == "Lamp 2" ? (b >> 3 & 1) : 0;
            if (b != last_lamps_) last_lamps_ = b, changes_++;
            return lamps_;
        }
        if (iidx_pad_) {   // the C02 cabinet's, or a 64-bit game of the family "iidx" (runtime/pc64/board_iidx.c)
            const uint32_t led = link_ ? link_->led : 0, top = link_ ? link_->top_lamp : 0, neon = link_ ? link_->top_neon : 0;
            const uint32_t all = b | led << 16 | top << 20 | neon << 28;
            for (size_t i = 0; i < l.size(); i++) {
                const std::string &n = l[i].name;
                const int k = std::atoi(n.c_str() + n.find_last_of(' ') + 1);
                int v = 0;
                if (n.rfind("P1 Key Lamp", 0) == 0) v = b >> (k - 1) & 1;
                else if (n.rfind("P2 Key Lamp", 0) == 0) v = b >> (6 + k) & 1;
                else if (n == "P1 Start Lamp") v = led & 1;
                else if (n == "P2 Start Lamp") v = led >> 1 & 1;
                else if (n == "VEFX Lamp") v = led >> 2 & 1;
                else if (n == "Effect Lamp") v = led >> 3 & 1;
                else if (n.rfind("Spotlight", 0) == 0) v = top >> (k - 1) & 1;
                else if (n == "Neon") v = neon != 0;
                lamps_[i] = (uint8_t)v;
            }
            if (all != last_lamps_) last_lamps_ = all, changes_++;
            return lamps_;
        }
        for (size_t i = 0; i < l.size(); i++) {
            const std::string &n = l[i].name;
            const int k = std::atoi(n.c_str() + n.find_last_of(' ') + 1);
            int at = -1;
            if (n.rfind("Button Lamp", 0) == 0) at = 22 + k;
            else if (n.rfind("Top Lamp", 0) == 0) at = k - 1;
            else if (n.rfind("Side Lamp", 0) == 0) at = 7 + k;
            lamps_[i] = at >= 0 && (b >> at & 1);
        }
        if (b != last_lamps_) last_lamps_ = b, changes_++;
        return lamps_;
    }
    uint64_t lamp_changes() const override {
        lamp_state();
        return changes_;
    }

private:
    // The cabinet's rate: a PC's 60 Hz, or for beatmania IIDX the one its music keeps with its notes.
    // The IIDX games count everything in frames, their notes' times too, while their music plays by
    // the clock, so the game must run at the rate its charts were counted in, or the music and the
    // notes and keysounds drift apart through each song (0.1 s in two minutes at 60). Measured from
    // the charts (their bar lines against their tempo, all songs): 9th style to DistorteD count
    // frames of 59.939 Hz, GOLD of 60.034 Hz; DJ TROOPERS and EMPRESS keep milliseconds (0.99975 of
    // the music's) and count them in frames of their monitor check's result (60.05 Hz, or 59.95 with a
    // 59.94 Hz monitor: the operator's output mode VGA or S-VIDEO, or with AUTO the start-up's timing
    // of 3000 frames; the DLL says which, chart_frame_ns), so 60.035 Hz or 59.935; GOLD shortens its
    // charts by 59.94/60.05 with the result 1 (GOLD_SLOW). HIRAKU's cabinet set-up puts AUTO to the
    // digital mode (c02_setup.c), so no check runs. Display sync shows them at 60 on a 120 Hz display
    // (0.1 % faster or slower), the sound with them
    double cab_hz() const { return cab_hz_; }
    double cabinet_rate() const {
        if (family_ != "iidx" || pc64_ || pc32_) return 60.0;
        const int n = atoi(game_.c_str() + std::min<size_t>(4, game_.size()));   // iidx<N>
        return n >= 15 ? 60.05 * CHART_MS : n == 14 ? 60.034 : 59.939;
    }
    static constexpr double CHART_MS = 0.99975;   // DJ TROOPERS' and EMPRESS's chart milliseconds, in the music's
    static constexpr double GOLD_SLOW = 0.998172;  // GOLD's charts with a 59.94 Hz monitor (its own factor)

    // The C02 cabinet's controls (the family iidx's names, shell/cabinet.cpp) to its pad (link.h)
    // A key's change, with when it happened (link.h: pad_ev): presses judged by their time (press.c)
    void pad_changed(uint32_t was) {
        if (link_->pad == was) return;
        const uint32_t n = link_->pad_ev_seq;
        link_->pad_ev[n % HK_PC_PAD_EVENTS].us = host_us(hk::host::input_time());
        link_->pad_ev[n % HK_PC_PAD_EVENTS].pad = link_->pad;
        std::atomic_thread_fence(std::memory_order_release);
        link_->pad_ev_seq = n + 1;
        if (lat_log()) {   // HK_PC_LAT_LOG (a test switch): a key's way to the picture, frame by frame
            lat_until_ = frame_ + 12;
            static const uint64_t from = getenv("HK_PC_LAT_FROM") ? strtoull(getenv("HK_PC_LAT_FROM"), nullptr, 10) : 0;
            if ((link_->pad & ~was) && lat_snaps_ < 40 && frame_ >= from) lat_snap_from_ = frame_, lat_snaps_++;
            fprintf(stderr, "lat: pad %08x -> %08x at frame %llu, host %u us\n", was, link_->pad, (unsigned long long)frame_,
                    host_us(std::chrono::steady_clock::now()));
        }
    }
    // HK_PC_LAT_LOG=1: the shell's side of a key press's way to the picture (pad change, go, show);
    // HK_PC_LAT_SNAP=DIR: the pictures shown from the frame before a key press to 8 after, half size
    static bool lat_log() {
        static const bool on = getenv("HK_PC_LAT_LOG") != nullptr;
        return on;
    }
    uint64_t lat_until_ = 0, lat_snap_from_ = UINT64_MAX;
    int lat_snaps_ = 0;
    std::vector<uint32_t> lat_last_;
    int lat_last_w_ = 0, lat_last_h_ = 0;
    void lat_snap(const uint32_t *rgb, int w, int h) {
        static const char *dir = getenv("HK_PC_LAT_SNAP");
        if (!dir || !rgb || w <= 0 || h <= 0) return;
        auto write = [&](const uint32_t *p, int pw, int ph, uint64_t f) {
            char path[512];
            snprintf(path, sizeof path, "%s/p%02d-f%06llu.ppm", dir, lat_snaps_, (unsigned long long)f);
            FILE *o = fopen(path, "wb");
            if (!o) return;
            fprintf(o, "P6 %d %d 255\n", pw / 2, ph / 2);
            for (int y = 0; y < ph / 2 * 2; y += 2)
                for (int x = 0; x < pw / 2 * 2; x += 2) {
                    const uint32_t c = p[(size_t)y * pw + x];
                    const unsigned char b[3] = {(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c};
                    fwrite(b, 1, 3, o);
                }
            fclose(o);
        };
        // (the press came in frame F's hook, after F was shown: F's picture, then F+1 to F+9)
        if (lat_snap_from_ != UINT64_MAX && frame_ > lat_snap_from_ && frame_ <= lat_snap_from_ + 9) {
            if (frame_ == lat_snap_from_ + 1 && !lat_last_.empty()) write(lat_last_.data(), lat_last_w_, lat_last_h_, frame_ - 1);
            write(rgb, w, h, frame_);
        }
        lat_last_.assign(rgb, rgb + (size_t)w * h), lat_last_w_ = w, lat_last_h_ = h;
    }

    template <class Bit> bool c02_input(const std::string &name, int value, Bit &bit) {
        int k = 0;
        if ((name.rfind("P1 Button ", 0) == 0 || name.rfind("P2 Button ", 0) == 0) && (k = std::atoi(name.c_str() + 10)) >= 1 && k <= 7) {
            const uint32_t was = link_->pad;
            bit(link_->pad, HK_PC_C02_KEY(name[1] - '0', k));
            pad_changed(was);
        }
        else if (name == "1 Player Start") bit(link_->pad, HK_PC_C02_START(1));
        else if (name == "2 Players Start") bit(link_->pad, HK_PC_C02_START(2));
        else if (name == "VEFX") bit(link_->pad, HK_PC_C02_VEFX);
        else if (name == "Effect") bit(link_->pad, HK_PC_C02_EFFECT);
        else if (name == "Test") bit(link_->pad, HK_PC_C02_TEST);
        else if (name == "Service") bit(link_->pad, HK_PC_C02_SERVICE);
        else if (name == "Coin 1") {
            if (value) link_->coins = link_->coins + 1;
        } else if (name == "Card") {   // player 1's card held to the slot (-card0's, the link's card_uid)
            if (value && ea_.card[0].size() == 16) claim_magnetic(0, ea_.card[0]);
            if (value) link_->card_seq = link_->card_seq + 1;
        } else if (name == "P2 Card") {
            if (value && ea_.card[1].size() == 16) claim_magnetic(1, ea_.card[1]);
            if (value) link_->card_seq2 = link_->card_seq2 + 1;
        } else if (name.rfind("Keypad ", 0) == 0 || name.rfind("P2 Keypad ", 0) == 0) {   // the 10-keys
            const bool two = name[0] == 'P';
            volatile uint32_t &pad = two ? link_->keypad2 : link_->keypad;
            const std::string k = name.substr(two ? 10 : 7);
            if (k.size() == 1 && k[0] >= '0' && k[0] <= '9') bit(pad, 1u << (k[0] - '0'));
            else if (k == "Enter" || k == "00") bit(pad, HK_PC_KEY_00);
            else if (k == ".") bit(pad, HK_PC_KEY_DECIMAL);
            else if (k == "Clear") bit(pad, HK_PC_KEY_CLEAR);
            else return false;
        } else if (name == "P1 Turntable" || name == "P2 Turntable") {   // a position (scripts' `set`)
            link_->turntable[name[1] - '1'] = (uint8_t)value;
        } else if (name.rfind("Volume ", 0) == 0 && (k = std::atoi(name.c_str() + 7)) >= 1 && k <= 5)
            link_->slider[k - 1] = (uint8_t)std::clamp(value, 0, 15);
        else
            return false;
        return true;
    }

    // The C33 cabinet's controls (the family eemall's names, shell/cabinet.cpp) to its pad (c33.h): the
    // dial is the link's player 1 turntable
    template <class Bit> bool c33_input(const std::string &name, int value, Bit &bit) {
        if (name == "A") bit(link_->pad, HK_PC_C33_A);
        else if (name == "B") bit(link_->pad, HK_PC_C33_B);
        else if (name == "Test") bit(link_->pad, HK_PC_C33_TEST);
        else if (name == "Service") bit(link_->pad, HK_PC_C33_SERVICE);
        else if (name == "Coin 1") {
            if (value) link_->coins = link_->coins + 1;
        } else if (name == "Card") {   // the card slot: -card0's card put in (c33_card)
            if (value) present_card(ea_.card[0]);
        } else if (name == "P1 Turntable") link_->turntable[0] = (uint8_t)value;   // a position (scripts' `set`)
        // The touch panel (link.h v15): "Touch X"/"Touch Y" a place on it in TouchPanel.dll's own units
        // (0-228 across, 0-300 down, as the test mode's TOUCH PANEL CHECK draws it; scripts' `set`),
        // "Touch" held there. "Pointer X"/"Pointer Y"/"Pointer": the window's mouse, in the frame's
        // pixels (the panel is drawn on its right half, c33.h). "Type": a key typed for the program's
        // touch keyboard (its character)
        else if (name == "Touch X" || name == "Touch Y") {
            (name == "Touch X" ? link_->touch_x : link_->touch_y) = value;
            link_->touch_seq = link_->touch_seq + 1;
        } else if (name == "Touch") {
            link_->touch_down = value ? 1 : 0;
            link_->touch_seq = link_->touch_seq + 1;
        } else if (name == "Pointer X") pointer_x_ = value;
        else if (name == "Pointer Y") pointer_y_ = value;
        else if (name == "Pointer") {
            const int cx = (pointer_x_ - HK_PC_C33_PANEL_X) * HK_PC_C33_CTR / HK_PC_C33_PX;
            const int cy = pointer_y_ * HK_PC_C33_CTR / HK_PC_C33_PX;
            const bool on_panel = pointer_x_ >= HK_PC_C33_PANEL_X && cx <= HK_PC_C33_CTR_W && cy >= 0 && cy <= HK_PC_C33_CTR_H;
            if (value && !on_panel && !link_->touch_down) return true;   // (a click beside the panel: no touch)
            link_->touch_x = std::clamp(cx, 0, HK_PC_C33_CTR_W);
            link_->touch_y = std::clamp(cy, 0, HK_PC_C33_CTR_H);
            link_->touch_down = value ? 1 : 0;
            link_->touch_seq = link_->touch_seq + 1;
        } else if (name == "Type") {
            if (value > 0 && value < 128) {
                const uint32_t k = link_->type_seq;
                link_->type_ring[k % 16] = (uint8_t)value;
                link_->type_seq = k + 1;
            }
        } else return false;
        return true;
    }
    int pointer_x_ = -1, pointer_y_ = -1;   // the C33 cabinet: the mouse's last place in the frame

    // The ee'MALL station's card slot (runtime/pc/ezusb_c33.c reads the card from cards/NUMBER.bin).
    // The station takes only a magnetic card already played on a game (pop'n music 9's layout, its
    // header saying so), and its player is that card's in every HIRAKU game (one card for all). So
    // the card put in is pop'n music 9's own card of that number, as pop'n 9 left it in its save
    // folder (read, never written: the station never writes a card in play). A number pop'n 9 has
    // never had is a fresh, never-played pop'n 9 card, which the station itself turns away with its
    // own message: the owner's one choice, here (a station that let any card in would make the card
    // as pop'n 9 registers one: header 68 23 41 01, the number in bytes 6-13 backwards)
    std::string c33_saves_;   // the saves' folder: pop'n music 9's cards are in <saves>/popn9/cards, and
                              // in <saves>/popn9+<mod>/cards when it is played with mods
    // pop'n music 9's file of a card: the one written last among its save folders (the clean game's
    // and each set of mods': a card registered in a game with mods is a never-played one in the
    // clean game's folder, which the station turns away). The launcher reads it by the same rule
    // (shell/popn9card.h) to tell the player before a visit
    std::string c33_popn9_card(const std::string &number) const { return hk::popn9card::file(c33_saves_, number); }
    void c33_card(const std::string &number) {
        static const uint8_t FRESH[4] = {0x28, 0x23, 0x41, 0x01};   // a new pop'n 9 card's header
        std::vector<uint8_t> card;
        if (number.size() == 16) {
            const std::string from = c33_popn9_card(number);
            hk::popn9card::load(from, card);
            if (card.empty()) printf("e-AMUSEMENT: pop'n music 9 has no card %s: the station is given a card never played\n", number.c_str());
            else printf("e-AMUSEMENT: card %s: pop'n music 9's card (%s)\n", number.c_str(), from.c_str());
        }
        if (card.empty()) {   // fresh: its header and CRC-8, blank data and its CRC-16 (as python/cardunit.cpp)
            card.assign(128, 0);
            for (int i = 0; i < 4; i++) card[i] = FRESH[i];
            uint8_t c8 = 0xff;
            for (int i = 0; i < 4; i++) {
                c8 ^= card[i];
                for (int b = 0; b < 8; b++) c8 = (c8 & 1) ? (c8 >> 1) ^ 0x8c : c8 >> 1;
            }
            card[4] = (uint8_t)~c8;
            uint16_t c16 = 0xffff;
            for (int i = 5; i < 0x3f; i++) {
                c16 ^= card[i];
                for (int b = 0; b < 8; b++) c16 = (c16 & 1) ? (c16 >> 1) ^ 0x8408 : c16 >> 1;
            }
            c16 = (uint16_t)~c16;
            card[0x3f] = (uint8_t)c16, card[0x40] = (uint8_t)(c16 >> 8);
        }
        const std::string mine = save_ + (number.size() == 16 ? "/cards/" + number + ".bin" : "/card.bin");
        if (FILE *f = fopen(mine.c_str(), "wb")) {
            fwrite(card.data(), 1, card.size(), f);
            fclose(f);
        }
        for (int i = 0; i < 8; i++) link_->card_uid[i] = number.size() == 16 ? (uint8_t)std::stoul(number.substr(2 * i, 2), nullptr, 16) : 0;
        link_->card_seq = link_->card_seq + 1;
        printf("e-AMUSEMENT: card %s put in the slot\n", number.size() == 16 ? number.c_str() : "(no number)");
    }

    // e-AMUSEMENT: -url's server, or HIRAKU's own on this machine; the DLL is told where (HK_PC_EA)
    bool start_eamuse(const std::string &root) {
        hk::net::start();
        set_env("HK_EA_KEY", "");   // (read into ea_ already: not the game's process's to have)
        if (const std::string note = ea_.follow_key(); !note.empty()) printf("%s\n", note.c_str());   // (-p follows a machine's key)
        if (ea_.online()) {   // host:port[/path] or http://host:port[/path]: its IPv4 address
            std::string url = ea_.http_url().substr(ea_.http_url().find("://") + 3);
            // the URL's path ("" none: a trailing '/' is none), which the DLL can't put in the game's calls
            std::string path = url.find('/') == std::string::npos ? "" : url.substr(url.find('/'));
            while (!path.empty() && path.back() == '/') path.pop_back();
            url = url.substr(0, url.find('/'));
            const std::string host = url.substr(0, url.find(':'));
            const std::string port = url.find(':') == std::string::npos ? "80" : url.substr(url.find(':') + 1);
            addrinfo hints{}, *res = nullptr;
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
                fprintf(stderr, "e-AMUSEMENT: can't find %s\n", host.c_str());
                return false;
            }
            char ip[INET_ADDRSTRLEN] = "";
            const sockaddr_in *in = (const sockaddr_in *)res->ai_addr;
            inet_ntop(AF_INET, &in->sin_addr, ip, sizeof ip);
            const uint16_t ea_port = ntohs(in->sin_port);
            freeaddrinfo(res);
            // A server with a key (-eakey; shell/keyed.h): the game makes its own connections, in its
            // own process, so they are made to two ports on this computer, which pass them on behind
            // the key, the calls' and the relay's
            // A URL with a path (http://HOST/some/prefix): the game's calls are made to a port on this
            // computer too, which puts the path in front of each call's own on its way, as the emulated
            // cores' calls have it (eamuse/remote.cpp), and the Host header the URL's (a server behind a
            // web server that serves several names finds its own). With a key, the Host header is left as
            // the game wrote it: a HIRAKU server, the only kind with a key, names the services it hands out
            // after it, and they must lead back here, behind the key, not to the server itself.
            const std::string with_path = path.empty() ? "" : ", its path " + path + " put in front of each call's";
            if (const hk::net::Key key(ea_.key); key.set()) {
                std::string why;
                if (!ea_forward_.start(ip, ea_port, key, &why, path) || !relay_forward_.start(ip, (uint16_t)ea_.relay_port, key, &why)) {
                    fprintf(stderr, "e-AMUSEMENT: %s\n", why.c_str());
                    return false;
                }
                set_env("HK_PC_EA", "127.0.0.1:" + std::to_string(ea_forward_.port()));
                set_env("HK_PC_RELAY", "127.0.0.1:" + std::to_string(relay_forward_.port()));
                // said now if the server's key is another (the game would only show a network error)
                if (!hk::ea::Remote(ea_.http_url(), key).reachable(&why))
                    printf("e-AMUSEMENT: online, %s, which doesn't answer yet: %s\n", ea_.http_url().c_str(), why.c_str());
                else
                    printf("e-AMUSEMENT: online, %s, behind the server's key%s\n", ea_.http_url().c_str(), with_path.c_str());
                return true;
            }
            if (!path.empty()) {
                std::string why;
                if (!ea_forward_.start(ip, ea_port, hk::net::Key(), &why, path, port == "80" ? host : host + ":" + port)) {
                    fprintf(stderr, "e-AMUSEMENT: %s\n", why.c_str());
                    return false;
                }
                set_env("HK_PC_EA", "127.0.0.1:" + std::to_string(ea_forward_.port()));
            } else {
                set_env("HK_PC_EA", std::string(ip) + ":" + std::to_string(ea_port));
            }
            // NET TAISEN: hiraku-eamuse's relay, at its lobby's port unless -earelay says another (runtime/pc/vsock.c)
            set_env("HK_PC_RELAY", std::string(ip) + ":" + std::to_string(ea_.relay_port));
            printf("e-AMUSEMENT: online, %s%s\n", ea_.http_url().c_str(), with_path.c_str());
            return true;
        }
        // the server's files: the pop'n games' shared folder beside the saves (in the saves' default
        // place), so a card's player carries from one to the next; with --nvram elsewhere, its own
        const std::string saves = hk::user_data_dir(root);
        // (a game with mods keeps its saves beside the clean game's, <game>+<mod>: its players are the
        // network's, the same; however its path is spelled: userdir.h)
        const std::string dir = hk::default_saves(root, game_, save_) ? saves + "/eamuse" : save_ + "/eamuse";
        hk::sys::make_dir(dir);
        server_ = std::make_unique<hk::ea::Server>(dir);
        server_->now = [] { return (int64_t)time(nullptr) + 9 * 3600; };   // the cabinet's clock: Japan's
        if (getenv("HK_PC_EA_LOG")) server_->log = [](const std::string &s) { fprintf(stderr, "%s\n", s.c_str()); };
        server_->on_call = [](const std::string &call) { hk::script::event("ea:" + call); };   // for scripts' `on` lines
        // -autopin: the PIN screen comes 4 seconds after the card is read at the most, and wants Enter
        if (ea_.autopin)
            server_->on_card_pin = [](const std::string &pin) { hk::macro::post("PIN", hk::EaOptions::pin_steps(pin, 240, true)); };
        listen_ = hk::net::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t len = sizeof sa;
        if (listen_ < 0 || bind(listen_, (sockaddr *)&sa, sizeof sa) != 0 || listen(listen_, 16) != 0 ||
            getsockname(listen_, (sockaddr *)&sa, &len) != 0) {
            fprintf(stderr, "e-AMUSEMENT: no server: %s\n", hk::net::error().c_str());
            return false;
        }
        set_env("HK_PC_EA", "127.0.0.1:" + std::to_string(ntohs(sa.sin_port)));
        // NET TAISEN's lobby and relay, this cabinet's own (with nobody else there, the game waits
        // for others, then plays the credit in CHALLENGE mode); HK_PC_RELAY=HOST:PORT another's
        // (hiraku-eamuse's, port 5740: cabinets with servers of their own meeting there, as tests do)
        if (const char *r = getenv("HK_PC_RELAY"); r && *r) printf("NET TAISEN: the relay at %s\n", r);
        else if (relay_.start("127.0.0.1", 0)) set_env("HK_PC_RELAY", "127.0.0.1:" + std::to_string(relay_.port()));
        ea_dir_ = dir;
        printf("e-AMUSEMENT: HIRAKU's server, data in %s\n", dir.c_str());
        // the ee'MALL station without a shop (tools/eemall_catalogue.py makes it from pop'n music 12 or
        // 13): what that closes, said once, so it isn't taken for a fault (docs/PLAY.md)
        if (c33_ && exe_ == "eemall.exe" && !hk::sys::exists(server_->eemall_shop + "/sum/file.xml"))   // (1st Avenue's: 2nd avenue's shop is a later step)
            printf("ee'MALL: no shop in %s/eemall-shop (it is made from pop'n music 12 or 13, when added): RECORDS and POLICE BOX "
                   "stay closed, and test mode's SHOP SERVER CHECK says FAILED\n", dir.c_str());
        // 2nd avenue's catalogue (D33/downdata.xml) was Konami's shop server's and is lost: without one
        // the station starts only through the cabinet DLL's guards (runtime/pc/ezusb_c33.c), with
        // nothing for sale; the avatar's item pictures (items\malls_a, malls_b, icon) came with the
        // catalogue too, and the cabinet DLL writes empty ones where there are none (a card's avatar
        // set-up loads them after its password); the avatar's parts are the catalogue's rows, so a
        // new resident's avatar has none to choose (the DLL ends the parts menu's empty list)
        if (c33_ && exe_ == "eemall2.exe" && !hk::sys::exists(server_->eemall_shop + "/D33/downdata.xml"))
            printf("ee'MALL 2nd avenue: no catalogue in %s/eemall-shop/D33 (Konami's is lost): the station starts with nothing for sale, "
                   "its avatars with no parts to choose and their item pictures empty stand-ins (pc.log says when they are written); "
                   "if pc.log says the catalogue's first character or the avatar's frame list wasn't found, it can't start "
                   "or can't register a new resident\n", dir.c_str());
        std::thread([this] { serve(); }).detach();
        return true;
    }

    // One call per connection (HTTP/1.0), as the game makes them
    void serve() {
        for (;;) {
            const int fd = hk::net::accept(listen_);
            if (fd < 0) continue;
            hk::net::set_timeouts(fd, 10000);
            std::string req;   // the head, then Content-Length's body (eamuse/protocol.h)
            const auto recv = [fd](char *p, size_t n) { return (long)hk::net::recv(fd, p, n); };
            if (hk::ea::read_request(recv, req, std::chrono::steady_clock::now() + std::chrono::seconds(60))) {
                const std::string answer = server_->handle(req);
                for (size_t sent = 0; sent < answer.size();) {
                    const ssize_t n = hk::net::send(fd, answer.data() + sent, answer.size() - sent);
                    if (n <= 0) break;
                    sent += (size_t)n;
                }
            }
            hk::net::close(fd);
        }
    }

    // Mods (docs/MODS.md) to the game's process: their memory patches (HK_PC_PATCHES) and the
    // game's files a mod's take the place of (HK_PC_FILES). A data file changed so gets the mod's
    // MD5 in the program's copy of dat.bin, the list the game checks its data by (a twentieth of
    // the files each boot: 5-1503 otherwise)
    // The mods' [[text]]s, looked for in the program as Windows lays it out (its sections at their
    // addresses), made patches with the bytes found as their original
    bool texts_in_program(std::vector<hk::mods::MemoryPatch> &out) {
        const auto texts = hk::mods::text_patches();
        if (texts.empty()) return true;
        std::ifstream in(program_ + "/" + (pc32_ ? code_ : exe_), std::ios::binary);
        const std::string f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto u32 = [&](size_t at) {
            uint32_t v = 0;
            if (at + 4 <= f.size()) memcpy(&v, f.data() + at, 4);
            return v;
        };
        const size_t pe = u32(0x3c);
        if (f.size() < 0x40 || pe + 0xf8 > f.size() || u32(pe) != 0x4550) {
            fprintf(stderr, "mods: %s isn't a Windows program ([[text]] not looked for)\n", exe_.c_str());
            return false;
        }
        const uint32_t sections = (uint8_t)f[pe + 6] | (uint8_t)f[pe + 7] << 8, opt = (uint8_t)f[pe + 20] | (uint8_t)f[pe + 21] << 8;
        const uint32_t image_base = u32(pe + 24 + 28), image_size = u32(pe + 24 + 56);
        if (image_size > (64u << 20)) return false;
        std::vector<uint8_t> image(image_size, 0);
        for (uint32_t k = 0; k < sections; k++) {
            const size_t h = pe + 24 + opt + 40 * k;
            const uint32_t va = u32(h + 12), raw = u32(h + 16), at = u32(h + 20);
            if (va < image_size && at < f.size()) {
                const size_t n = std::min<size_t>({raw, image_size - va, f.size() - at});
                memcpy(image.data() + va, f.data() + at, n);
            }
        }
        for (const auto &t : texts) {
            uint32_t from = t.to ? (uint32_t)t.from : image_base, to = t.to ? (uint32_t)t.to : image_base + image_size;
            from = std::max(from, image_base), to = std::min(to, image_base + image_size);
            std::string why;
            auto found = to > from ? hk::mods::find_text(t, image.data() + (from - image_base), to - from, from, &why)
                                   : std::vector<hk::mods::MemoryPatch>{};
            if (!why.empty()) fprintf(stderr, "mods: %s: %s\n", t.mod.c_str(), why.c_str());
            else if (found.empty()) fprintf(stderr, "mods: %s: \"%s\" isn't in %s (%s)\n", t.mod.c_str(), t.label.c_str(), exe_.c_str(), t.line.c_str());
            out.insert(out.end(), found.begin(), found.end());
        }
        return true;
    }

    // The 64-bit loader's [[text]]s (runtime/pc/textplan.h): each module's looked for in its file in
    // the game's modules/; those that fit their room become patches (patches_), the longer ones the
    // loader's moves (HK_PC64_TEXTS). False: a module can't be read
    bool pc64_texts(const std::string &game_dll) {
        const auto texts = hk::mods::text_patches();
        std::map<std::string, std::vector<hk::mods::TextPatch>> by_module;   // (lower case)
        for (const auto &t : texts) {
            std::string mod = t.module.empty() ? game_dll : t.module;
            for (char &c : mod) c = (char)std::tolower((unsigned char)c);
            by_module[mod].push_back(t);
        }
        std::vector<hk::pc::TextMove> moves;
        size_t in_place = 0;
        for (const auto &[module, list] : by_module) {
            const std::string path = pc64_program_ + "/modules/" + module;
            std::string file;
            if (hk::sys::is_dir(pc64_program_ + "/modules")) {   // (its name as the folder has it)
                for (const auto &e : std::filesystem::directory_iterator(pc64_program_ + "/modules")) {
                    std::string n = e.path().filename().string(), low = n;
                    for (char &c : low) c = (char)std::tolower((unsigned char)c);
                    if (low == module) {
                        std::ifstream in(e.path(), std::ios::binary);
                        file.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                    }
                }
            }
            hk::pc::PeFile pe;
            if (file.empty() || !pe.open(file)) {
                fprintf(stderr, "mods: %s isn't a Windows module (its [[text]]s not looked for)\n", path.c_str());
                return false;
            }
            const hk::pc::TextPlan plan = hk::pc::plan_texts(pe, list, module);
            for (const std::string &s : plan.said) fprintf(stderr, "mods: %s\n", s.c_str());
            patches_.insert(patches_.end(), plan.patches.begin(), plan.patches.end());
            in_place += plan.patches.size();
            moves.insert(moves.end(), plan.moves.begin(), plan.moves.end());
        }
        const std::string list = hk::pc::move_list(moves);
        std::ofstream(save_ + "/mods-texts.txt", std::ios::trunc) << list;
        set_env("HK_PC64_TEXTS", list.empty() ? "" : win_path(save_ + "/mods-texts.txt"));
        if (!texts.empty()) printf("mods: %zu texts: %zu in place, %zu moved\n", texts.size(), in_place, moves.size());
        return true;
    }

    bool hand_mods(const std::string &drive, const std::string &data, const std::string &prog_name) {
        auto slashes = [](std::string p) {
            for (char &c : p)
                if (c == '\\') c = '/';
            return p;
        };
        auto lower = [](std::string p) {
            for (char &c : p) c = (char)std::tolower((unsigned char)c);
            return p;
        };
        std::map<std::string, std::string> md5_of;   // the game's path, lower case -> the mod file's MD5
        std::string list;
        for (const auto &[game_file, mod_file] : hk::mods::folder_files()) {
            const std::string g = slashes(game_file);
            std::string as;
            for (const auto &[dir, name] : {std::pair{slashes(data), data_as_}, std::pair{slashes(program_), drive + "\\prog\\" + prog_name}})
                if (g.size() > dir.size() && g.compare(0, dir.size(), dir) == 0 && g[dir.size()] == '/') as = name + g.substr(dir.size());
            if (as.empty()) continue;
            for (char &c : as)
                if (c == '/') c = '\\';
            list += as + "\t" + win_path(mod_file) + "\n";
            md5_of[lower(as)] = md5_file(mod_file);
        }
        // The files new to the game's data (docs/MODS.md, "The PC games"): "PATH<tab>MOD<tab>new", and
        // each folder on their way the data folder lacks, "PATH<tab>THE MOD'S<tab>folder" (the DLL lists
        // them in their folders). Not for pop'n 15-18: 15 checks its files against its list of them
        // (dat.bin) by their scrambled names, and 16-18 take no mods' files yet
        const auto added = hk::mods::added_files();
        if (!added.empty() && family_ == "pcpopn") {
            const std::string first = slashes(added[0].first), root = slashes(data) + "/";
            fprintf(stderr, "mods: %zu file%s the game's data lacks, left out: pop'n 15-18 take only files that replace theirs (%s%s)\n",
                    added.size(), added.size() == 1 ? "" : "s", (first.rfind(root, 0) == 0 ? first.substr(root.size()) : first).c_str(),
                    added.size() > 1 ? ", ..." : "");
        } else if (!added.empty()) {
            const std::string root = slashes(data);
            std::set<std::string> folders;   // (each once, lower case)
            size_t n = 0;
            std::string first;
            for (const auto &[game_file, mod_file] : added) {
                const std::string g = slashes(game_file), m = slashes(mod_file);
                if (g.size() <= root.size() || g.compare(0, root.size(), root) != 0 || g[root.size()] != '/') continue;
                // the folders on its way, from the data folder down, that it lacks (the mod's names
                // from the first: new_in_folder kept the game's case for the game's own)
                for (size_t at = g.find('/', root.size() + 1); at != std::string::npos; at = g.find('/', at + 1)) {
                    const std::string folder = g.substr(0, at);
                    if (hk::sys::is_dir(folder) || !folders.insert(lower(folder)).second) continue;
                    std::string as = data_as_ + folder.substr(root.size());
                    for (char &c : as)
                        if (c == '/') c = '\\';
                    // (the folder in the mod; a [[file]]'s from elsewhere in it: the folder that file is in)
                    const std::string tail = g.substr(at);
                    const bool same = m.size() > tail.size() && m.compare(m.size() - tail.size(), tail.size(), tail) == 0;
                    list += as + "\t" + win_path(same ? m.substr(0, m.size() - tail.size()) : m.substr(0, m.rfind('/'))) + "\tfolder\n";
                }
                std::string as = data_as_ + g.substr(root.size());
                for (char &c : as)
                    if (c == '/') c = '\\';
                list += as + "\t" + win_path(mod_file) + "\tnew\n";
                if (!n++) first = g.substr(root.size() + 1);
            }
            if (n) printf("mods: %zu file%s added to the game's data (%s%s)\n", n, n == 1 ? "" : "s", first.c_str(), n > 1 ? ", ..." : "");
        }
        std::ofstream(save_ + "/mods-files.txt", std::ios::trunc) << game_side(list);
        set_env("HK_PC_FILES", list.empty() ? "" : win_path(save_ + "/mods-files.txt"));
        // dat.bin: a count, then each file's MD5 (16 bytes) and its path (D:\..., ending in a zero);
        // the program's own each time (no mods: as it was)
        if (file_size(program_ + "/dat.bin") != UINT64_MAX) {
            std::ifstream in(program_ + "/dat.bin", std::ios::binary);
            std::string d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            size_t changed = 0;
            for (size_t at = 4; at + 16 < d.size() && !md5_of.empty();) {
                const size_t end = d.find('\0', at + 16);
                if (end == std::string::npos) break;
                auto it = md5_of.find(lower(d.substr(at + 16, end - at - 16)));
                if (it != md5_of.end() && it->second.size() == 16) d.replace(at, 16, it->second), changed++;
                at = end + 1;
            }
            std::ofstream(run_prog_ + "/dat.bin", std::ios::binary | std::ios::trunc) << d;
            if (changed) printf("mods: %zu of the game's files changed in its list of its files (dat.bin)\n", changed);
        }
        if (!hand_patches()) return false;
        if (!list.empty() || !patches_.empty())
            printf("mods: %zu of the game's files and %zu memory patches go to the game\n", md5_of.size(), patches_.size());
        return true;
    }

    // The mods' memory patches and [[rate]]s' patches to the game's process (HK_PC_PATCHES: cabinet.c
    // puts them in place at the program's own addresses; the 32-bit loader's game, in its DLL's)
    bool hand_patches() {
        // the patches: "ADDRESS ONCE ORIGINAL REPLACE" (hex; "-": no original, a cheat; "??" in ORIGINAL a
        // byte the mod doesn't carry: cabinet.c's hk_patch_unhex, an older DLL leaves the line out); those in a
        // module (the 64-bit loader's) aren't this DLL's
        patches_ = hk::mods::memory_patches();
        for (size_t i = patches_.size(); i-- > 0;)
            if (!patches_[i].module.empty()) {
                fprintf(stderr, "mods: %s: a patch in %s isn't for this game's loader (left out)\n", patches_[i].mod.c_str(),
                        patches_[i].module.c_str());
                patches_.erase(patches_.begin() + (long)i);
            }
        if (!texts_in_program(patches_)) return false;
        // ... then those tied to a [[rate]] ("rate", "ticks": between the cabinet's ticks only)
        const auto rated = hk::mods::rate_patches();
        const size_t plain = patches_.size();
        for (const auto &r : rated) patches_.push_back(r.patch);
        if (patches_.size() > 256) {
            fprintf(stderr, "mods: %zu memory patches; a PC game takes 256\n", patches_.size());
            return false;
        }
        std::string text;
        auto hex = [](const std::vector<uint8_t> &b, const std::vector<uint8_t> &mask = {}) {
            std::string h;
            char x[3];
            for (size_t k = 0; k < b.size(); k++)
                if (!mask.empty() && !mask[k]) h += "??";
                else snprintf(x, sizeof x, "%02x", b[k]), h += x;
            return h.empty() ? std::string("-") : h;
        };
        for (size_t i = 0; i < patches_.size(); i++) {
            const auto &p = patches_[i];
            char a[32];
            if (p.find >= 0) snprintf(a, sizeof a, "@%d %d ", p.find, p.once ? 1 : 0);   // (a [[find]]'s place: hooks.c)
            else snprintf(a, sizeof a, "%08x %d ", p.address, p.once ? 1 : 0);
            // ... then the mod's group, if it goes in whole (mods.h MemoryPatch::group; "plain": none of the rate's;
            // "value": its bytes the link's patch_value)
            const std::string kind = i < plain && p.value >= 0         ? " value"
                                     : i < plain                        ? (p.group >= 0 ? " plain" : "")
                                     : rated[i - plain].per_picture   ? " picture"   // (cabinet.c: the rate's share of the float)
                                     : rated[i - plain].between_ticks ? " ticks"
                                                                      : " rate";
            text += a + hex(p.original, p.mask) + " " + hex(p.replace) + kind + (p.group >= 0 ? " " + std::to_string(p.group) : "") + "\n";
        }
        std::ofstream(save_ + "/mods-patches.txt", std::ios::trunc) << text;
        set_env("HK_PC_PATCHES", text.empty() ? "" : win_path(save_ + "/mods-patches.txt"));
        // the [[find]]s, looked for in the game's process before its patches and hooks
        finds_ = hk::mods::find_specs();
        if (finds_.size() > HK_PC_FINDS) {
            fprintf(stderr, "mods: %zu [[find]]s; a PC game takes %u\n", finds_.size(), HK_PC_FINDS);
            return false;
        }
        const std::string flist = hk::pc::find_list(finds_);
        std::ofstream(save_ + "/mods-finds.txt", std::ios::trunc) << flist;
        set_env("HK_PC_FINDS", flist.empty() ? "" : win_path(save_ + "/mods-finds.txt"));
        int ct_group = -1;   // (its mod's group: started once the mod is whole)
        const int ct = hk::mods::chart_times(&ct_group);   // IIDX 9th style to GOLD: their chart files' times (cabinet.c)
        set_env("HK_PC_CHART_TIMES", ct > 1 ? std::to_string(ct) + (ct_group >= 0 ? " " + std::to_string(ct_group) : "") : "");
        return hand_hooks();
    }

    // The mods' hooks to the game's process (HK_PC_HOOKS: runtime/pc/hooks.c puts them in as the
    // program is loaded; their operands that follow a setting in the link, hooks_said)
    bool hand_hooks(const char *lua_dll = "hiraku-lua32.dll") {
        const auto hooks = hk::mods::hook_specs();
        if (hooks.size() > HK_PC_HOOKS) {
            fprintf(stderr, "mods: %zu hooks; a PC game takes %u\n", hooks.size(), HK_PC_HOOKS);
            return false;
        }
        hooks_n_ = hooks.size();
        const std::string text = hk::pc::hook_list(hooks);
        std::ofstream(save_ + "/mods-hooks.txt", std::ios::trunc) << text;
        set_env("HK_PC_HOOKS", text.empty() ? "" : win_path(save_ + "/mods-hooks.txt"));
        if (hooks_n_) printf("mods: %zu hook%s to the game\n", hooks_n_, hooks_n_ == 1 ? " goes" : "s go");
        // the game scripts (runtime/pc/gamescript.c, in hiraku-lua32.dll beside the cabinet's DLLs):
        // the DLL named only when a mod has one
        scripts_ = hk::mods::game_scripts();
        if (scripts_.size() > HK_PC_SCRIPTS) {
            fprintf(stderr, "mods: %zu game scripts; a PC game takes %u\n", scripts_.size(), HK_PC_SCRIPTS);
            return false;
        }
        const std::string list = hk::pc::game_script_list(scripts_, [&](const std::string &f) { return win_path(f); });
        std::ofstream(save_ + "/mods-scripts.txt", std::ios::trunc) << list;
        set_env("HK_PC_GAME_SCRIPTS", list.empty() ? "" : win_path(save_ + "/mods-scripts.txt"));
        const std::string lua = bin_dir() + "/pc/" + lua_dll;
        if (!scripts_.empty() && file_size(lua) == UINT64_MAX) {
            fprintf(stderr, "mods: no %s: the game scripts can't run\n", lua.c_str());
            return false;
        }
        set_env("HK_PC_LUA_DLL", scripts_.empty() ? "" : win_path(lua));
        // the mods' kept stores (requires "store": runtime/pc/modstore.h), a file a mod in the save folder
        // (which follows --nvram and the mod set's own saves)
        set_env("HK_PC_STORE_DIR", scripts_.empty() ? "" : win_path(save_ + "/mod-store"));
        if (!scripts_.empty()) printf("mods: %zu game script%s to the game\n", scripts_.size(), scripts_.size() == 1 ? " goes" : "s go");
        hook_values();
        return true;
    }
    // The link's area for the mods (link.h v20)
    hk_pc_mods *link_mods() const { return link_ ? (hk_pc_mods *)((char *)link_ + HK_PC_MODS) : nullptr; }
    // Each hook's operand that follows a setting, as it is now (before the game starts, and as an
    // action moves it)
    void hook_values() {
        hk_pc_mods *m = link_mods();
        if (!m) return;
        // value patches' numbers, hooks' when = "setting:..." values, the actions with a call
        for (size_t i = 0; i < patches_.size() && i < 256; i++)
            if (patches_[i].value >= 0) m->patch_value[i] = (int32_t)(uint32_t)hk::mods::patch_value(patches_[i].value);
        for (size_t i = 0; i < hooks_n_; i++) m->hook_when[i] = (int32_t)hk::mods::hook_when_value(i);
        for (const hk::mods::ActionCall &c : hk::mods::take_action_calls()) {
            const uint32_t k = m->action_seq % HK_PC_ACTIONS;
            m->action[k].script = c.script, m->action[k].down = c.down;
            snprintf(m->action[k].fn, sizeof m->action[k].fn, "%s", c.fn.c_str());
            __atomic_store_n(&m->action_seq, m->action_seq + 1, __ATOMIC_RELEASE);
        }
        // the game scripts' mods' settings, as "<script>/<name>" (gamescript.c's hk.setting)
        if (!scripts_.empty()) {
            uint32_t n = 0;
            for (const auto &[name, value] : hk::mods::settings()) {
                const size_t slash = name.rfind('/');
                for (size_t k = 0; k < scripts_.size() && n < HK_PC_SETTINGS; k++)
                    if (name.compare(0, slash, scripts_[k].folder) == 0 && slash == scripts_[k].folder.size()) {
                        const std::string key = std::to_string(k) + name.substr(slash);
                        if (key.size() >= sizeof m->setting[0].name) continue;
                        if (strcmp(m->setting[n].name, key.c_str())) snprintf(m->setting[n].name, sizeof m->setting[n].name, "%s", key.c_str());
                        __atomic_store_n(&m->setting[n].value, value, __ATOMIC_RELAXED);
                        n++;
                    }
            }
            __atomic_store_n(&m->setting_n, n, __ATOMIC_RELEASE);
        }
        for (size_t i = 0; i < hooks_n_; i++) {
            const int32_t v = (int32_t)(uint32_t)hk::mods::hook_operand(i);
            if (v != hook_value_[i] || !hook_said_[i]) m->hook_value[i] = hook_value_[i] = v;
        }
    }
    // What the game's process did with each hook, said once (the log), and the counts it keeps
    void hooks_said() {
        hk_pc_mods *m = link_mods();
        if (!m || (!hooks_n_ && scripts_.empty() && finds_.empty() && patches_.empty())) return;
        hook_values();
        // the [[find]]s, said once (pc.log has where)
        for (size_t k = 0; k < finds_.size(); k++) {
            const uint32_t st = m->find_state[k];
            if (!st || st == find_said_[k]) continue;
            find_said_[k] = st;
            if (st == HK_PC_FIND_FOUND)
                fprintf(stderr, "mods: %s: [[find]] %s at 0x%08x\n", finds_[k].mod.c_str(), finds_[k].name.c_str(), m->find_addr[k]);
            else
                fprintf(stderr, "mods: %s: [[find]] %s %s: the tables naming it are left out (%s)\n", finds_[k].mod.c_str(), finds_[k].name.c_str(),
                        st == HK_PC_FIND_NONE ? "not found" : st == HK_PC_FIND_MANY ? "found in more than one place (its nth says which)"
                                                                                    : "found, but its read isn't there",
                        finds_[k].where.c_str());
        }
        // the game scripts' lines (their hk.log, a stop), and a stop on the window too
        for (uint32_t seq = __atomic_load_n(&m->msg_seq, __ATOMIC_ACQUIRE); msg_seen_ != seq; msg_seen_++) {
            if (seq - msg_seen_ > HK_PC_MSGS) {
                fprintf(stderr, "mods: (%u of the game scripts' lines lost: more than %u a frame)\n", seq - msg_seen_ - HK_PC_MSGS, HK_PC_MSGS);
                msg_seen_ = seq - HK_PC_MSGS;
            }
            char line[sizeof m->msg[0] + 1] = {};
            memcpy(line, m->msg[msg_seen_ % HK_PC_MSGS], sizeof m->msg[0]);
            fprintf(stderr, "mods: %s\n", line);
        }
        for (size_t k = 0; k < scripts_.size(); k++) {
            const uint32_t st = m->script_state[k];
            if (st == script_said_[k]) continue;
            script_said_[k] = st;
            if (st == HK_PC_SCRIPT_STOPPED || st == HK_PC_SCRIPT_REFUSED)
                hk::modscript::notice({scripts_[k].mod, st == HK_PC_SCRIPT_STOPPED ? "Its game script stopped: see the log" : "Its game script didn't start: see the log"});
        }
        static std::vector<hk::mods::HookSpec> specs;
        if (specs.size() != hooks_n_) specs = hk::mods::hook_specs();
        for (size_t i = 0; i < hooks_n_; i++) {
            const uint8_t st = m->hook_state[i];
            if (st != hook_said_[i] && st != HK_PC_HOOK_NONE) {
                hook_said_[i] = st;
                // (at a [[find]]'s place: where it was found)
                if (specs[i].find_at >= 0 && (size_t)specs[i].find_at < finds_.size() && m->find_state[specs[i].find_at] == HK_PC_FIND_FOUND)
                    specs[i].at = m->find_addr[specs[i].find_at];
                if (st == HK_PC_HOOK_IN)
                    fprintf(stderr, "mods: %s: hook at 0x%08x in place (%s)\n", specs[i].mod.c_str(), specs[i].at, specs[i].where.c_str());
                else if (st == HK_PC_HOOK_WAITING)
                    fprintf(stderr, "mods: %s: its hook at 0x%08x waits for its original bytes (%s; pc.log has what's there)\n", specs[i].mod.c_str(),
                            specs[i].at, specs[i].where.c_str());
                else
                    fprintf(stderr, "mods: %s: its hook at 0x%08x is refused, left out: %s (at 0x%08x; %s; pc.log has the bytes)\n",
                            specs[i].mod.c_str(), specs[i].at, hk::pc::hook_refusal(st).c_str(), m->hook_detail[i], specs[i].where.c_str());
            }
            if (specs[i].op == hk::mods::HookSpec::Op::count) {
                uint32_t hi = m->hook_runs_hi[i], lo = m->hook_runs_lo[i];
                if (hi != m->hook_runs_hi[i]) hi = m->hook_runs_hi[i], lo = m->hook_runs_lo[i];   // (the low word wrapped between)
                hk::mods::hook_counted(i, (uint64_t)hi << 32 | lo);
            }
        }
    }

    // A patch the game's process put in place: said once (as the other cores' mods::frame says it).
    // patch_done: 1 in place, 2 its bytes seen there (a mod that goes in whole waits for all of its:
    // mods::patch_fits)
    void patches_said() {
        for (size_t i = 0; i < patches_.size() && i < sizeof link_->patch_done; i++) {   // (the 64-bit loader's after 256: its log alone)
            if (link_->patch_done[i] && !patch_fit_[i]) {
                patch_fit_[i] = true;
                hk::mods::patch_fits(patches_[i]);
            }
            if ((link_->patch_done[i] & 1) && !patch_said_[i]) {
                patch_said_[i] = true;
                fprintf(stderr, "mods: %s: patch at 0x%08x (%zu bytes) in place\n", patches_[i].mod.c_str(), patches_[i].address,
                        patches_[i].replace.size());
            }
        }
    }

    const uint32_t *link_pixels() const { return (const uint32_t *)((const char *)link_ + HK_PC_PIXELS); }

    // The picture last shown straight from the link (from_link_), into picture_ for showing again:
    // true once it's there (or wasn't from the link). False while the 64-bit loader is writing its next
    // picture over it (pixels_gen moved on): that picture comes in a moment and is shown instead.
    // After a quarter of a second of that (a game stopped in the middle of its copy), or `force`d,
    // copied as it is
    bool keep_link_picture(std::chrono::steady_clock::time_point now, bool force = false) {
        if (!from_link_) return true;
        const uint32_t g = __atomic_load_n(&link_->pixels_gen, __ATOMIC_ACQUIRE);
        const bool stuck = keep_wait_from_ != std::chrono::steady_clock::time_point{} && now - keep_wait_from_ > std::chrono::milliseconds(250);
        if (g != from_link_gen_ && !force && !stuck) {
            if (keep_wait_from_ == std::chrono::steady_clock::time_point{}) keep_wait_from_ = now;
            return false;
        }
        picture_.assign(link_pixels(), link_pixels() + (size_t)last_w_ * last_h_);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (__atomic_load_n(&link_->pixels_gen, __ATOMIC_ACQUIRE) != g && !force && !stuck) {   // written over while copied
            if (keep_wait_from_ == std::chrono::steady_clock::time_point{}) keep_wait_from_ = now;
            return false;
        }
        last_rgb_ = picture_.data();
        from_link_ = false;
        keep_wait_from_ = {};
        pictures_kept_++;
        return true;
    }
    // before a go given without a show of its own: the picture shown from the link kept first, when
    // the game will write its next picture there (not one it is told won't be shown: not read back).
    // The game waits for that go, so the link holds a whole picture: the one shown, or after a picture
    // given up (owed, not shown) that newer one, which is then the one shown again if the game is late
    void keep_before_go() {
        if (from_link_ && (ahead_ || pics_ + 1 >= per_frame_)) keep_link_picture(std::chrono::steady_clock::now(), true);
    }

    // The game may draw its next frame (it waits in its Present for this), to be shown in the
    // shell's next frame (with --game-ahead, the one after): that frame's sound comes with it.
    // `before_show`: given before the frame being shown has gone (its frame the next one)
    // --gpu-picture: on for the loader if this window can take it (else said, and the pixels as ever)
    void gpu_picture_start() {
        const char *e = getenv("HK_PC_GPU_PICTURE");
        const bool asked = gpu_picture_ || (e && *e == '1');
        // the game's own way (game.toml [pc] gpu_picture = true), unless told not to
        const bool own = !asked && gpu_default_ && !gpu_no_ && !(e && *e == '0');
        if (!asked && !own) return;
#ifndef _WIN32
        if (own) return;   // (Windows' swap chain only: a game's own way has nothing to say elsewhere)
#endif
        gpu_picture_ = true;
        const std::string how = own ? "this game's way: --no-gpu-picture reads it back as before" : "--gpu-picture";
        std::string why;
        if (!pc64_) why = "only the 64-bit PC games' loader hands its picture over so";
        else if (crt_) why = "not with --single-screen (its picture is made smaller first)";
        else if (!window_) why = "no window";
        else hk::host::window_gpu_picture_possible(why);
        if (!why.empty()) {
            printf("hiraku-pc: the picture handed over on the GPU (%s): not usable here: %s; the pixels as ever\n", how.c_str(), why.c_str());
            gpu_off_why_ = why;
            return;
        }
        link_->gpu_pixels = hk::host::gpupic::g_need != 0;   // (from the first picture: before any go)
        link_->gpu_on = 1;
        printf("hiraku-pc: the picture handed over on the GPU (%s): on, from the game's first picture%s\n", how.c_str(),
               hk::host::gpupic::g_need ? (std::string(" (but the pixels too while these need them: ") +
                                           hk::host::gpupic::need_names(hk::host::gpupic::g_need) + ")").c_str()
                                        : "");
        fflush(stdout);
    }
    void gpu_picture_restart() {   // the game started again: its loader makes new textures
        link_->gpu_ready = 0;
        link_->gpu_frame = 0;
        link_->gpu_shown = 0;
        link_->gpu_failed = 0;
        gpu_gen_seen_ = 0, gpu_open_ = false, last_gpu_ = -1;
    }
    void gpu_picture_off(const std::string &why) {
        if (!gpu_said_off_) {
            gpu_said_off_ = true;
            gpu_off_why_ = why;
            fprintf(stderr, "hiraku-pc: the picture handed over on the GPU: off, the pixels from now on: %s\n", why.c_str());
        }
        gpu_open_ = false;
        link_->gpu_refused = 1;
    }
    // The texture this picture is in (-1: the pixels are it), the loader's textures opened when they come
    int gpu_picture_frame(int w, int h) {
        if (!link_->gpu_on) return -1;
        if (const uint32_t f = link_->gpu_failed; f && !gpu_said_off_) {
            static const char *what[] = {"", "it couldn't make the shared textures", "its copy (StretchRect) failed",
                                         "its query for the copy's end failed", "the game's picture isn't one the textures take",
                                         "this window said it can't use them"};
            gpu_picture_off(std::string("the loader went back to reading the picture back: ") + (f < 6 ? what[f] : "?") + " (pc.log says more)");
        }
        if (!hk::host::gpupic::g_refused.empty() && !gpu_said_off_) gpu_picture_off("the window: " + hk::host::gpupic::g_refused);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (const uint32_t g = link_->gpu_ready; g && g != gpu_gen_seen_ && !gpu_said_off_) {
            gpu_gen_seen_ = g;
            hk::host::gpupic::Textures &t = hk::host::gpupic::g_textures;
            for (int i = 0; i < hk::host::gpupic::TEXTURES; i++) t.handle[i] = (uint64_t)link_->gpu_handle_hi[i] << 32 | link_->gpu_handle_lo[i];
            t.w = (int)link_->gpu_w, t.h = (int)link_->gpu_h, t.format = link_->gpu_format, t.generation = g;
            std::string why;
            gpu_open_ = hk::host::window_gpu_picture_open(why);
            if (gpu_open_)
                fprintf(stderr, "hiraku-pc: the picture handed over on the GPU: the loader's %d textures of %dx%d (format %u) opened\n",
                        hk::host::gpupic::TEXTURES, t.w, t.h, (unsigned)t.format);
            else gpu_picture_off("its textures can't be opened: " + why);
        }
        const uint32_t f = link_->gpu_frame;
        if (!f) {
            gpu_pixel_frames_++;
            gpu_pixels_wanted_ += link_->gpu_pixels != 0;
            return -1;
        }
        if (!gpu_open_ || f > (uint32_t)hk::host::gpupic::TEXTURES || (int)link_->gpu_w != w || (int)link_->gpu_h != h) {
            gpu_pixel_frames_++;   // (shown with the last pixels: the loader is told, from the next)
            if (!gpu_said_off_ && gpu_open_) gpu_picture_off("a picture not the textures' size");
            return -1;
        }
        gpu_frames_++;
        if (gpu_copy_ms_.size() < 2'000'000) {
            gpu_copy_ms_.push_back(link_->gpu_copy_us / 1000.0f);
            gpu_wait_ms_.push_back(link_->gpu_wait_us / 1000.0f);
        }
        return (int)f - 1;
    }
    // after show(): the texture the window took its picture from (the loader keeps off it), or none
    void gpu_picture_shown() {
        if (link_->gpu_on) link_->gpu_shown = last_gpu_ >= 0 ? (uint32_t)last_gpu_ + 1 : 0;
    }
    void gpu_picture_report() {
        if (!gpu_picture_) return;
        if (!link_->gpu_on) {
            printf("hiraku-pc: the picture handed over on the GPU: not used (%s)\n", gpu_off_why_.c_str());
            return;
        }
        auto stat = [](std::vector<float> v) {
            if (v.empty()) return std::string("-");
            std::sort(v.begin(), v.end());
            double sum = 0;
            for (float x : v) sum += x;
            char b[64];
            snprintf(b, sizeof b, "mean %.3f ms, p99 %.3f", sum / (double)v.size(), (double)v[v.size() * 99 / 100]);
            return std::string(b);
        };
        namespace gp = hk::host::gpupic;
        printf("hiraku-pc: the picture handed over on the GPU: %llu pictures by the textures, %llu by the pixels (%llu of them as "
               "the pixels were asked for%s%s); %s\n",
               (unsigned long long)gpu_frames_, (unsigned long long)gpu_pixel_frames_, (unsigned long long)gpu_pixels_wanted_,
               gp::g_need ? ": " : "", gp::g_need ? gp::need_names(gp::g_need) : "",
               gpu_said_off_ ? ("off since: " + gpu_off_why_).c_str() : "on to the end");
        printf("hiraku-pc: the picture handed over on the GPU, times: the loader's copy and flush %s; its wait for the card %s "
               "(%u waits given up after 50 ms); the window's lock, copy and unlock %s (%llu copies, %llu frames shown with the last "
               "pixels instead)\n",
               stat(gpu_copy_ms_).c_str(), stat(gpu_wait_ms_).c_str(), (unsigned)link_->gpu_wait_late, stat(gp::g_copy_ms).c_str(),
               (unsigned long long)gp::g_copied, (unsigned long long)gp::g_missed);
    }

    // The main loop's wait while no picture has come: with the loader's events open (Windows, link.h
    // v19), until the loader says it counted a picture, 1 ms at most; else a nap as before (Windows:
    // to the timer's next half-millisecond tick)
    void wait_for_picture() {
#ifdef _WIN32
        if (picture_event_ && link_->events_open) {
            last_wait_ = hk::sys::wait_handle_ns(picture_event_, 1'000'000) ? 1 : 2;
            return;
        }
#endif
        hk::sys::sleep_for(std::chrono::microseconds(100));
        last_wait_ = 3;
    }

    void go(uint32_t seq, bool before_show = false) {
        link_->audio_frame_end = sound_on_ ? sound_for(tick_ + pics_ + 1 + (ahead_ || before_show ? per_frame_ : 0)) : 0;
        go_at_ = std::chrono::steady_clock::now();
        link_->go_host_us = host_us(go_at_);
        link_->not_shown = !ahead_ && pics_ + 1 < per_frame_;
        link_->game_hz_milli = link_hz_milli();
        if (link_->gpu_on) {   // the picture handed over on the GPU: the pixels too while something needs them
            hk::host::gpupic::need(hk::host::gpupic::CORE, lat_log());
            link_->gpu_pixels = hk::host::gpupic::g_need != 0;
        }
        std::atomic_thread_fence(std::memory_order_release);
        link_->frame_go = seq;
#ifdef _WIN32
        if (go_event_ && link_->events_open) SetEvent((HANDLE)go_event_);   // (the loader's wait for it ends now)
#endif
        go_given_at_ = std::chrono::steady_clock::now();   // (late_picture_line: a hold inside go() shows)
        if (lat_log() && frame_ <= lat_until_)
            fprintf(stderr, "lat: go %u at frame %llu%s, host %u us\n", seq, (unsigned long long)frame_, before_show ? " (before show)" : "",
                    link_->go_host_us);
    }

    // The game's pictures a second as the link tells them (game_hz_milli): the game's own rate, but
    // for the 64-bit loader with display sync on, the rate the shell really keeps - the display's
    // measured refresh over its refreshes in a frame, times the pictures in a frame (119.88 or
    // 120.04 on a "120 Hz" display, not the nominal 120). The 64-bit IIDX's start-up monitor check
    // is shown that rate and stores it (runtime/pc64/link.c, pc64_span_start). The 32-bit games'
    // DLLs read the figure as the [[rate]]'s (cabinet.c, press.c): theirs stays ghz()
    uint32_t link_hz_milli() const {
        if (pc64_ && hk::host::pacing::active() && !hk::host::pacing::exact_speed()) {
            const double hz = hk::host::pacing::refresh_hz();
            const int k = hk::host::pacing::refreshes_per_frame();
            if (hz > 0 && k > 0) return (uint32_t)std::lround(per_frame_ * hz / k * 1000);
        }
        return (uint32_t)std::lround(ghz() * 1000);
    }

    // The game's time in its own frames (ticks: cab_hz() a second, the 64-bit PC pop'n's 120), each
    // shown frame per_frame_ of them; its sound, 44.1 kHz: where it ends with tick `t`
    double ghz() const { return pc64_ ? 120.0 : hz_; }
    uint64_t samples_at(uint64_t t) const {
        return samp0_ + (uint64_t)std::floor((double)(t - t0_) * HK_PC_AUDIO_RATE / ghz() + 1e-9);
    }
    uint32_t sound_for(uint64_t t) const { return sound_base_ + (uint32_t)samples_at(t); }
    // The game's pictures for each frame shown: a 120 Hz game (the 64-bit pop'n) draws two on a
    // display under 100 Hz (the first not shown; display sync's grid then fits 60 Hz), else one; a
    // [[rate]]'s, the rate over the display's, rounded, at least one; a 60 Hz game, or no display
    // known, one (the core then paces itself)
    int pictures_per_frame() const {
        if (ghz() < 61) return 1;
        const double hz = hk::host::pacing::refresh_hz();
        if (pc64_) return hz > 0 && hz < 100 ? 2 : 1;
        return hz > 0 ? std::clamp((int)std::lround(ghz() / hz), 1, 8) : 1;
    }

    // The sound mixed at least to `end`: the DLL's mixer asked (audio_want moved on, never back),
    // and given a few milliseconds (it naps a millisecond)
    void sound_until(uint32_t end) {
        if (pc64_) return;   // the 64-bit loader's sound runs on its own device clock: taken as it comes
        for (uint32_t want = link_->audio_want; (int32_t)(end - want) > 0;)
            if (__atomic_compare_exchange_n(&link_->audio_want, &want, end, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) break;
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(3);
        while ((int32_t)(end - link_->audio_made) > 0 && std::chrono::steady_clock::now() < until)
            hk::sys::sleep_for(std::chrono::microseconds(100));
    }

    // A picture came at `now`: its frame's times (the DLL's, and since go() here)
    // ... and every picture's, shown or not (picture_ms: the last 120)
    void picture_timed() {
        if (go_at_ == std::chrono::steady_clock::time_point{} || !sound_on_) return;
        if (rate_pics_.size() < 120) rate_pics_.push_back(link_->drawn_us / 1000.0f);
        else rate_pics_[rate_at_++ % 120] = link_->drawn_us / 1000.0f;
    }
    void timed(std::chrono::steady_clock::time_point now) {
        if (go_at_ == std::chrono::steady_clock::time_point{} || go_to_shell_.size() >= 1u << 20) return;
        go_to_shell_.push_back(std::chrono::duration<float, std::milli>(now - go_at_).count());
        pad_read_.push_back(link_->pad_read_us / 1000.0f);
        drawn_.push_back(link_->drawn_us / 1000.0f);
        if (pc64_) {   // the 64-bit loader's frame by part (link v17; a picture handed over on the GPU: no read-back,
                       // its copy on the card and the wait for it in place of the two parts)
            const bool on_gpu = gpu_this_ >= 0;
            const uint32_t get = on_gpu ? 0 : link_->rb_get_us, copy = on_gpu ? 0 : link_->rb_copy_us, drawn = link_->drawn_us;
            const uint32_t gpu_part = on_gpu ? link_->gpu_copy_us + link_->gpu_wait_us : 0;
            rb_get_.push_back(get / 1000.0f);
            rb_copy_.push_back(copy / 1000.0f);
            go_wait_.push_back(link_->go_wait_us / 1000.0f);
            own_draw_.push_back(drawn > get + copy + gpu_part ? (drawn - get - copy - gpu_part) / 1000.0f : 0.0f);
        }
    }

    // A line for the log; from feeder_run's thread (direct) kept for drain_direct to write: that thread
    // writes no file (a write can wait on a slow disk for tens of milliseconds, and the sound with it)
    void say(bool direct, const char *fmt, ...) {
        char line[512];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(line, sizeof line, fmt, ap);
        va_end(ap);
        if (!direct) {
            fputs(line, stderr);
            return;
        }
        std::lock_guard<std::mutex> lock(feed_log_mu_);
        if (feed_log_.size() < 1u << 20) feed_log_ += line;
    }
    static FILE *lat_sound_file() {   // HK_PC_LAT_SOUND (take_sound)
        static FILE *f = getenv("HK_PC_LAT_SOUND") ? fopen(getenv("HK_PC_LAT_SOUND"), "wb") : nullptr;
        return f;
    }

    // The cabinet's sound effects as the game last set them (runtime/pc/effector.c), to the effector
    // (direct: on feeder_run's thread, which writes no file: its lines go out with drain_direct)
    void effector_settings(bool direct = false) {
        const uint32_t seq = link_->fx_seq;
        if (seq == fx_seq_) return;
        fx_seq_ = seq;
        std::atomic_thread_fence(std::memory_order_acquire);
        hk::host::Effector::Settings s;
        s.program = link_->fx_program;
        s.key = link_->fx_key;
        s.eq_on = link_->fx_eq_on != 0;
        for (int b = 0; b < 10; b++) s.eq_db[b] = link_->fx_eq_db[b];
        if (const uint32_t v = link_->fx_volume_milli) s.volume = v / 1000.0f;
        if (!fx_said_) fx_said_ = true, say(direct, "effector: the game's sound effects applied (its effector)\n");
        if (getenv("HK_PC_EFFECTOR_LOG")) {
            std::string eq;
            for (int b = 0; b < 10; b++) eq += (b ? " " : "") + std::to_string(s.eq_db[b]);
            say(direct, "effector: frame %llu: %s, key %d, equaliser %s (%s dB), volume %.2f\n",
                    (unsigned long long)__atomic_load_n(&frame_, __ATOMIC_RELAXED),
                    hk::host::Effector::program_name(s.program), s.key, s.eq_on ? "on" : "off", eq.c_str(), (double)s.volume);
        }
        effector_.set(s);
    }

    // The 64-bit loader's sound comes on its own clock (runtime/pc64/sound.c: its device's periods by
    // the PC's clock, as the game fills them), not a frame's at a time as the DLLs' mix. With display
    // sync the display paces and the sound is taken as it comes. Without it the shell paces by its
    // sound queue (host/window.cpp: a frame's sound pushed, then a wait until the queue is down to its
    // target), and sound taken as it came refilled the queue by as much as the wait itself had lasted:
    // each wait longer than the last (80 ms, then 150 ms a frame, ten frames a second, the music on
    // in real time; 2026-11-23). So then each frame shown takes a frame's sound (frame_sound), the
    // loader's surplus kept for the next frames
    bool sound_by_frame() const { return pc64_ && !hk::host::pacing::active(); }
    // A frame's sound for sound_by_frame: `n` samples, the loader's oldest. Short of them (its first
    // periods, or after a pause), silence makes up the frame's; more than a frame's left after it
    // (a hold-up's, the clocks' drift) is dropped down to half a frame's, so the sound stays within a
    // frame and a half of the loader's (its periods come 2.5 ms apart: the half frame is their margin)
    void frame_sound(uint32_t n) {
        if (!audio_sink_ || !n) return;
        const uint32_t have = link_->audio_made - link_->audio_taken;
        take_sound(std::min(have, n));
        if (have < n) {
            silence_.assign(2 * (size_t)(n - have), 0.0f);
            audio_sink_(silence_.data(), (int)(n - have));
            frame_padded_ += n - have;
        }
        const uint32_t left = link_->audio_made - link_->audio_taken;
        if (left > n) {
            link_->audio_taken = link_->audio_made - n / 2;
            frame_dropped_ += left - n / 2;
        }
    }

    // The sound mixed so far (at most `most` samples), to the shell's output (HIRAKU's: device,
    // latency, pacing). true if any. direct: feeder_run's (the device at once, the main thread's
    // consumers through fed_), ring_ms how long it had waited in the ring (-1: not known)
    bool take_sound(uint32_t most = UINT32_MAX, bool direct = false, double ring_ms = -1) {
        const uint32_t made = link_->audio_made, taken = link_->audio_taken;
        if (made == taken || !audio_sink_ || !most) return false;
        std::atomic_thread_fence(std::memory_order_acquire);
        const float *ring = (const float *)((const char *)link_ + HK_PC_AUDIO);
        uint32_t at = taken;
        const uint32_t stop = taken + std::min(made - taken, most);
        effector_settings(direct);
        while (at != stop) {
            const uint32_t i = at & (HK_PC_AUDIO_FRAMES - 1), n = std::min(stop - at, HK_PC_AUDIO_FRAMES - i);
            fx_buf_.assign(ring + 2 * i, ring + 2 * (i + n));   // the cabinet's sound effects (the ring's the DLL's)
            effector_.process(fx_buf_.data(), (int)n);
            if (direct) {
                hk::host::audio_direct(fx_buf_.data(), (int)n, ring_ms);
                if (const uint32_t put = fed_->push(fx_buf_.data(), n); put < n) fed_lost_ += n - put;
            } else {
                audio_sink_(fx_buf_.data(), (int)n);
            }
            at += n;
            link_->audio_taken = at;
        }
        if (FILE *lat_f = lat_sound_file()) {
            // (a test switch: the ring's frames taken by then, records of four 32-bit words: 3, time, taken, 0)
            const uint32_t r[4] = {3, host_us(std::chrono::steady_clock::now()), at, 0};
            if (direct) {
                std::lock_guard<std::mutex> lock(feed_log_mu_);
                if (feed_lat_.size() < 1u << 20) feed_lat_.insert(feed_lat_.end(), r, r + 4);
            } else {
                fwrite(r, 4, 4, lat_f);
            }
        }
        // a button's sound handed on: the time since the button went down (here; the DLL's own
        // keys aren't timed)
        const uint32_t ks = link_->key_sound_seq;
        if (ks != key_seen_) {
            std::atomic_thread_fence(std::memory_order_acquire);
            if ((int32_t)(at - link_->key_sound_at) > 0) {
                key_seen_ = ks;
                const auto pressed = pressed_at_.exchange({});
                if (pressed != std::chrono::steady_clock::time_point{} && key_to_sound_.size() < 1u << 20) {
                    key_to_sound_.push_back(std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - pressed).count());
                    if (getenv("HK_PC_KEYLOG"))
                        say(direct, "key: frame %llu, %.2f ms\n", (unsigned long long)__atomic_load_n(&frame_, __ATOMIC_RELAXED),
                            (double)key_to_sound_.back());
                }
            }
        }
        return true;
    }

    // The 64-bit IIDX's sound by a thread of its own (HK_AUDIO_DIRECT; 2026-11-27). Taken by the
    // picture's thread, a block waited in the loader's ring until that thread came to look - once a
    // shown frame, 4.2 ms apart at 240 Hz but 8-30 ms when presenting ran long - and so the queue in
    // front of the device had to cover that (--audio-ms 10: a block waited ~2 ms in the ring and ~12 ms
    // in the queue; the owner: "audio latency is quite high", and 198 short pulls after the first 10 s
    // of a run, all in frames whose picture work ran long). Here a thread looks just before each block
    // is due (the blocks come on the PC's clock, every 3 ms) and hands it to the device at once
    // (host/window.h audio_direct, its own queue target and steering); the main thread's consumers get
    // the same samples through fed_, in order (drain_direct). Only while display sync paces and the
    // game's sound has started (feeder_check): otherwise, and at every change, as before. The thread
    // and the main path never take from the ring at once: the thread is started and joined here, on
    // the main thread, which is also all the effector's handover needs.
    // In the rig (60 Hz display, PipeWire at 128 frames, the owner's --audio-ms 10 --audio-fixed): a
    // block's wait in the ring 6.1 ms on average (p99 14.5) before, 0.09 ms (p99 0.26) with it; the
    // queue ahead of it 5.1 ms on average (its lowest held at 4: window.cpp DIRECT_MS) where the old
    // path held its lowest at 10; --wav the loader's sound sample for sample either way, and through
    // 29 starts and stops (HK_AUDIO_DIRECT_FLIP); the thread 0.85 % of a core
    void feeder_check() {
        bool want = direct_ && sound_on_ && audio_sink_ && hk::host::pacing::active();
        // HK_AUDIO_DIRECT_FLIP=SECONDS (a test switch): the thread stopped for a second every SECONDS, as
        // at display sync's changes, to try the handovers (--wav still the loader's sound sample for sample)
        static const double flip = getenv("HK_AUDIO_DIRECT_FLIP") ? atof(getenv("HK_AUDIO_DIRECT_FLIP")) : 0;
        if (want && flip > 1 && std::fmod(std::chrono::duration<double>(std::chrono::steady_clock::now() - run_start_).count(), flip) < 1)
            want = false;
        if (want == feeder_on_) return;
        if (want) start_feeder();
        else stop_feeder();
    }
    void start_feeder() {
        if (!hk::host::audio_direct_begin()) return;   // (no sound device)
        if (!fed_) fed_ = std::make_unique<hk::host::SampleRing>(1u << 18);   // 6 s: the main thread held up that long
        frame_sound_ahead_ = false;
        feeder_stop_ = false;
        feeder_on_ = true;
        feeder_starts_++;
        feeder_ = std::thread([this] { feeder_run(); });
    }
    void stop_feeder() {
        if (!feeder_on_) return;
        feeder_stop_ = true;
        feeder_wake_.signal();
        if (feeder_.joinable()) feeder_.join();
        feeder_on_ = false;
        hk::host::audio_direct_end();
        drain_direct();   // all it took, before the main path goes on from where it left the ring
    }
    // what feeder_run handed on, to audio_sink_ as already played (host/window.h audio_played_ahead)
    bool drain_direct() {
        {   // its log lines and records (say)
            std::string log;
            std::vector<uint32_t> lat;
            {
                std::lock_guard<std::mutex> lock(feed_log_mu_);
                log.swap(feed_log_), lat.swap(feed_lat_);
            }
            if (!log.empty()) fputs(log.c_str(), stderr);
            if (FILE *f = lat_sound_file(); f && !lat.empty()) fwrite(lat.data(), 4, lat.size(), f);
        }
        if (!fed_ || !audio_sink_) return false;
        bool any = false;
        fed_buf_.resize(2 * 4096);
        while (const uint32_t n = fed_->pop(fed_buf_.data(), 4096)) {
            hk::host::audio_played_ahead(true);
            audio_sink_(fed_buf_.data(), (int)n);
            hk::host::audio_played_ahead(false);
            any = true;
        }
        return any;
    }
    void feeder_run() {
#ifdef __linux__
        pthread_setname_np(pthread_self(), "hk-sound-feed");
#endif
        const double cpu0 = hk::sys::thread_cpu_ms();
        static const bool log_stalls = getenv("HK_LOG_STALLS") != nullptr;
        const auto wall0 = std::chrono::steady_clock::now();
        auto ns_now = [] { return (int64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
        // The blocks' times on the loader's clock: a block is made when its device period is over,
        // so (the time it is seen) - (the frames made by then, as time) is least for a block seen as
        // soon as it was made; the least over the last few seconds is the grid, and each block's
        // excess over it its wait in the ring. (The two clocks are one PC's, and the seconds a slot
        // let it follow any slow drift between Wine's and this one.)
        const double frame_ns = 1e9 / HK_PC_AUDIO_RATE;
        int64_t least[4], least_sec[4];
        for (int i = 0; i < 4; i++) least[i] = INT64_MAX, least_sec[i] = -1;
        uint32_t made_was = link_->audio_made, block = 0;
        int64_t made64 = 0;
        while (!feeder_stop_.load(std::memory_order_acquire)) {
            const uint32_t made = link_->audio_made;
            int64_t t = ns_now();
            if (made != made_was) {
                block = made - made_was;
                made64 += block;
                made_was = made;
            }
            const int64_t off = t - (int64_t)(made64 * frame_ns), sec = t / 1'000'000'000;
            int64_t grid = INT64_MAX;
            for (int i = 0; i < 4; i++)
                if (least_sec[i] >= sec - 3) grid = std::min(grid, least[i]);
            if (made != link_->audio_taken) {
                const int slot = (int)(sec & 3);
                if (least_sec[slot] != sec) least_sec[slot] = sec, least[slot] = INT64_MAX;
                least[slot] = std::min(least[slot], off);
                grid = std::min(grid, off);
                take_sound(UINT32_MAX, true, (double)(off - grid) / 1e6);
                const int64_t t2 = ns_now();
                if (t2 - t > 5'000'000 && log_stalls)   // (where a hold-up of this thread is: none in the rig)
                    say(true, "feeder: a take of the ring took %.2f ms\n", (double)(t2 - t) / 1e6);
                t = t2;
            }
            // the next block's time, then a look every 150 us until it has come
            int64_t wait = 250'000;
            if (grid != INT64_MAX && block)
                wait = std::clamp<int64_t>(grid + (int64_t)((made64 + block) * frame_ns) - t - 300'000, 150'000, 3'000'000);
            feeder_wake_.wait(wait);
            if (const int64_t slept = ns_now() - t; slept > wait + 5'000'000 && log_stalls)
                say(true, "feeder: a wait of %.2f ms lasted %.2f ms\n", (double)wait / 1e6, (double)slept / 1e6);
        }
        feeder_cpu_ms_ += hk::sys::thread_cpu_ms() - cpu0;
        feeder_wall_s_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0).count();
    }

    // The picture to the shell, with its frame's sound: a frame's for every frame shown (the DLL
    // mixed it as the game counted the picture; for a picture again, or a late one, it's asked for)
    void show(const uint32_t *rgb, int w, int h) {
        if (!sound_on_ && link_->sound_on) {   // the game's sound starts: from this frame on
            sound_on_ = true;
            sound_base_ = link_->audio_made - (uint32_t)samples_at(tick_);
        }
        feeder_check();
        if (feeder_on_) {   // the sound by its own thread: what it handed on, to the main thread's consumers
            drain_direct();
        } else if (sound_on_ && sound_by_frame()) {   // (unless the frame's share went ahead of a late picture)
            if (!frame_sound_ahead_) frame_sound((uint32_t)(samples_at(tick_ + per_frame_) - samples_at(tick_)));
            frame_sound_ahead_ = false;
        } else if (sound_on_) {
            sound_until(sound_for(tick_ + per_frame_));
            take_sound();
        } else if (audio_sink_) {   // no sound from the game yet (starting): a frame's silence
            const int n = (int)(samples_at(tick_ + per_frame_) - samples_at(tick_));
            silence_.assign(2 * (size_t)n, 0.0f);
            audio_sink_(silence_.data(), n);
            take_sound();
        } else {
            take_sound();
        }
        if (w <= 0 || h <= 0) rgb = black_.data(), w = 640, h = 480;
        last_rgb_ = rgb, last_w_ = w, last_h_ = h;
        tick_ += per_frame_;
        ++frame_;
        const bool lat = lat_log() && frame_ <= lat_until_;
        const uint32_t lat_t0 = lat ? host_us(std::chrono::steady_clock::now()) : 0;
        if (lat_log()) lat_snap(rgb, w, h);
        if (frame_hook_) frame_hook_(frame_, rgb, w, h);   // (mods::frame: set_vsync_rate)
        if (lat)
            fprintf(stderr, "lat: show frame %llu, picture %u%s, host %u us, back from the window %u us\n", (unsigned long long)frame_,
                    shown_seq_, repeating_ ? " (again)" : "", lat_t0, host_us(std::chrono::steady_clock::now()));
        // (a test switch, HK_PC_TICKER_LOG=1: the text display_text() gives a real board's ticker and the
        // window's title, at each change, the first 20,000)
        if (static const bool tl = getenv("HK_PC_TICKER_LOG") != nullptr; tl) {
            static std::string was;
            static int said = 0;
            if (std::string d = display_text(); d != was && said < 20000) {
                said++;
                fprintf(stderr, "hiraku-pc: frame %llu: the ticker reads \"%s\"\n", (unsigned long long)frame_, d.c_str());
                was = d;
            }
        }
        // GOLD's, DJ TROOPERS' and EMPRESS's monitor check (the operator's output mode, else the
        // start-up's measurement), as the DLL set it up and as their charts are read: the rate it gives them
        if (const uint32_t mc = link_->monitor_check; mc != monitor_check_) {
            monitor_check_ = mc;
            const char *digital = mc & HK_PC_CHECK_DVI ? "DVI" : "VGA";
            switch (mc & 0xff) {
            case 1:
                printf("hiraku-pc: the game's start-up monitor check is skipped (its output mode set from AUTO to %s): "
                       "HIRAKU keeps the game at its charts' rate\n", digital);
                break;
            case 2: printf("hiraku-pc: the game's output mode is %s (the operator's): no monitor check at start-up\n", digital); break;
            case 3:
                printf("hiraku-pc: the game's output mode is S-VIDEO (the operator's): no monitor check, the game counts 59.94 Hz frames\n");
                break;
            case 4: printf("hiraku-pc: the game's output mode stays AUTO (HK_PC_MONITOR_CHECK=1): it times its monitor for 50 s at start-up\n"); break;
            }
            fflush(stdout);
        }
        if (const uint32_t ns = link_->chart_frame_ns; ns && ns != chart_frame_ns_) {
            chart_frame_ns_ = ns;
            const bool slow = ns >= 16666667;   // the check's result 1: S-VIDEO, a 59.94 Hz monitor
            // GOLD counts its charts in frames of 60.034 Hz and, with the result 1, shortens them by
            // 59.94/60.05; DJ TROOPERS and EMPRESS count them in the frame the result gives
            const bool gold = game_ == "iidx14";
            const double hz = gold ? (slow ? 60.034 * GOLD_SLOW : 60.034) : 1e9 / ns * CHART_MS;
            if (gold)
                printf("hiraku-pc: the monitor check's result: %s: the game runs at %.3f Hz\n", slow ? "59.94 Hz (S-VIDEO)" : "60.05 Hz", hz);
            else
                printf("hiraku-pc: the charts are counted in frames of %.2f Hz (output mode %s): the game runs at %.3f Hz\n", 1e9 / ns,
                       slow ? "S-VIDEO" : "VGA", hz);
            fflush(stdout);
            if (std::fabs(hz - cab_hz_) > 0.001) {
                if (hz_ == cab_hz_ && !want_hz_) want_hz_ = hz;
                cab_hz_ = hz;
            }
        }
        if (want_hz_ > 0 && want_hz_ != hz_) {   // the new rate from here on, its time and sound continued
            samp0_ = samples_at(tick_);
            sec0_ = seconds();
            t0_ = tick_;
            hz_ = want_hz_;
        }
        want_hz_ = 0;
    }

    [[noreturn]] void fatal() {
        stop_feeder();
        if (on_fatal_) on_fatal_();
        exit(0);
    }

    void present_card(const std::string &number) {
        if (c33_) return c33_card(number);
        if (number.size() != 16) {
            printf("e-AMUSEMENT: no card number (-card0, or card0.txt in the save folder)\n");
            return;
        }
        claim_magnetic(0, number);
        for (int i = 0; i < 8; i++) link_->card_uid[i] = (uint8_t)std::stoul(number.substr(2 * i, 2), nullptr, 16);
        link_->card_seq = link_->card_seq + 1;
        printf("e-AMUSEMENT: card %s held to the reader\n", number.c_str());
    }

    // The magnetic cards (9th style to HAPPY SKY): each real card has its own now (cards/<number>.bin).
    // Before, every card held to a slot was that slot's one file (card.bin, card2.bin): the player on
    // it goes to the first real card held with that player's PIN (its file renamed)
    static std::string read_text(const std::string &path) {
        std::string t;
        if (FILE *f = fopen(path.c_str(), "rb")) {
            char b[4096];
            for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) t.append(b, n);
            fclose(f);
        }
        return t;
    }
    // a field of a server file's line (name=value, tab-separated)
    static std::string field_of(const std::string &line, const std::string &name) {
        size_t at = 0;
        for (;;) {
            if (line.compare(at, name.size() + 1, name + "=") == 0) {
                const size_t end = line.find('\t', at);
                return line.substr(at + name.size() + 1, end == std::string::npos ? std::string::npos : end - at - name.size() - 1);
            }
            at = line.find('\t', at);
            if (at == std::string::npos) return "";
            at++;
        }
    }
    // a line of the server file with name=value
    static std::string line_with(const std::string &text, const std::string &name, const std::string &value) {
        size_t at = 0;
        while (at < text.size()) {
            size_t end = text.find('\n', at);
            if (end == std::string::npos) end = text.size();
            const std::string line = text.substr(at, end - at);
            if (field_of(line, name) == value) return line;
            at = end + 1;
        }
        return "";
    }
    // the PIN of a magnetic card file's player: 9th style's card number in bytes 6-13, the later
    // games' in 5-12 (each backwards, two digits a byte), its PIN in the players file (pass=) or 9th
    // style's record (userdata-C02-<number>: 4 digits at 12)
    std::string magnetic_pin(const std::string &file) const {
        const std::string data = read_text(file);
        if (data.size() != 128) return "";
        for (int off : {5, 6}) {
            char num[17];
            for (int i = 0; i < 8; i++) snprintf(num + 2 * i, 3, "%02x", (uint8_t)data[off + 7 - i]);
            std::error_code ec;
            for (const auto &e : std::filesystem::directory_iterator(ea_dir_, ec)) {
                const std::string name = e.path().filename().string();
                if (name.rfind("iidx-", 0) != 0 || name.size() < 8 || name.compare(name.size() - 8, 8, "-players") != 0) continue;
                const std::string line = line_with(read_text(e.path().string()), "card", num);
                if (!line.empty()) return field_of(line, "pass");
            }
            const std::string rec = read_text(ea_dir_ + "/userdata-C02-" + num);
            const size_t b = rec.find("<b>"), b2 = rec.find("</b>");
            if (b != std::string::npos && b2 != std::string::npos) {
                std::string bytes;   // its base64
                uint32_t acc = 0;
                int bits = 0;
                for (char ch : rec.substr(b + 3, b2 - b - 3)) {
                    const char *k = strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", ch);
                    if (!ch || !k) continue;
                    acc = acc << 6 | (uint32_t)(k - "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");
                    if ((bits += 6) >= 8) bits -= 8, bytes += (char)(acc >> bits & 0xff);
                }
                if (bytes.size() >= 16) return bytes.substr(12, 4);
            }
        }
        return "";
    }
    void claim_magnetic(int player, const std::string &number) {
        if (!c02_ || ea_dir_.empty()) return;
        const std::string mine = save_ + "/cards/" + number + ".bin";
        if (FILE *f = fopen(mine.c_str(), "rb")) {
            fclose(f);
            return;
        }
        const std::string pin = field_of(line_with(read_text(ea_dir_ + "/cards"), "cardid", number), "pass");
        if (pin.empty()) return;
        const char *names[2] = {"card.bin", "card2.bin"};
        for (int k : {player, 1 - player}) {
            const std::string old = save_ + "/" + names[k];
            if (magnetic_pin(old) == pin && std::rename(old.c_str(), mine.c_str()) == 0) {
                printf("e-AMUSEMENT: the magnetic card in %s (its player's PIN is this card's) is card %s's now\n", names[k],
                       number.c_str());
                return;
            }
        }
    }

    // The data files the game's list (pop'n 15's dat.bin: each file's MD5 and path) names that its
    // data folder hasn't: a dump missing some, which the game faults on when it loads one. Said
    // when the game ends other than by being stopped.
    std::string data_dir_;   // the game's data folder (link_data)
    std::string missing_data() {
        std::ifstream in(program_ + "/dat.bin", std::ios::binary);
        const std::string d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string prefix = data_as_ + "\\";
        for (char &c : prefix) c = (char)tolower((unsigned char)c);
        size_t listed = 0, missing = 0;
        std::string first;
        for (size_t at = 4; at + 16 < d.size();) {
            const size_t end = d.find('\0', at + 16);
            if (end == std::string::npos) break;
            std::string path = d.substr(at + 16, end - at - 16);
            at = end + 1;
            std::string low = path;
            for (char &c : low) c = (char)tolower((unsigned char)c);
            if (low.rfind(prefix, 0) != 0) continue;
            listed++;
            std::string rel = path.substr(prefix.size());
            for (char &c : rel)
                if (c == '\\') c = '/';
            if (file_size(data_dir_ + "/" + rel) == UINT64_MAX && !missing++) first = rel;
        }
        if (!missing) return "";
        return "; its data folder lacks " + std::to_string(missing) + " of the " + std::to_string(listed) +
               " files its list names (dat.bin; the first: " + first + "): a dump missing files, which the game faults on";
    }

    // The game's process and what it starts (process.h): ended with hiraku-pc however hiraku-pc ends,
    // and stopped alone (another PC game on this PC goes on)
    hk::pc::GameProcess process_;
    bool game_running() { return process_.running(); }
    void stop_game() { process_.stop(); }

    // the run's clock as the game starts, for the loader's lines (runtime/pc64/inspect.c: its hold-ups at
    // the run's second, as this report's list has them)
    void run_ms_env() {
        set_env("HK_PC_RUN_MS", std::to_string((long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                                                   std::chrono::steady_clock::now() - run_start_).count()));
        set_env("HK_PC_RUN_US", std::to_string(host_us(run_start_)));   // (the run's start on the link's clock: go_host_us)
    }
#ifdef _WIN32
    bool start_game() {
        std::vector<std::string> cmd = {win_path(run_prog_ + "/" + exe_)};
        std::string dir = win_path(run_prog_);
        if (pc64_) cmd = {win_path(loader_), win_path(pc64_program_), exe_}, dir = win_path(save_ + "/run");
        if (pc32_) cmd.push_back("."), dir = win_path(save_ + "/run");   // the loader's game folder: run/, AVS2's root
        run_ms_env();
        // HK_PC_GAME_PRIORITY: the game's process given hiraku-pc's own priority class (above normal
        // unless --normal-priority), where Windows would start it at normal: by default the 64-bit
        // loader's games; =0 none (as before 2026-12), =1 the 32-bit games too
        static const char *gp = getenv("HK_PC_GAME_PRIORITY");
        const int gp_mode = gp && *gp ? atoi(gp) : -1;
        const bool same_class = gp_mode == 1 || (gp_mode != 0 && pc64_);
        process_.set_priority_class(same_class ? GetPriorityClass(GetCurrentProcess()) : 0);
        if (process_.start(cmd, dir)) {
            auto name = [](unsigned long c) {
                return c == IDLE_PRIORITY_CLASS ? "idle" : c == BELOW_NORMAL_PRIORITY_CLASS ? "below normal" : c == NORMAL_PRIORITY_CLASS ? "normal"
                       : c == ABOVE_NORMAL_PRIORITY_CLASS ? "above normal" : c == HIGH_PRIORITY_CLASS ? "high"
                       : c == REALTIME_PRIORITY_CLASS ? "realtime" : "not known";
            };
            printf("hiraku-pc: the game's process at priority class %s (%s)\n", name(process_.priority_class()),
                   same_class ? "hiraku-pc's own; HK_PC_GAME_PRIORITY=0: Windows' own"
                   : pc64_    ? "Windows' own: HK_PC_GAME_PRIORITY=0"
                              : "Windows' own; HK_PC_GAME_PRIORITY=1: hiraku-pc's");
            return true;
        }
        fprintf(stderr, "hiraku-pc: can't start %s (error %lu)\n", cmd[0].c_str(), GetLastError());
        return false;
    }
    std::string exit_note() {   // its exit code: 0xc0000005 a fault, 0xc0000409 a fail-fast...
        unsigned long code = 0;
        char s[48];
        if (!process_.exit_code(code)) return "";
        snprintf(s, sizeof s, " (exit code %#lx)", code);
        if (code == 0xc0000135) return s + missing_dlls();
        // the loaders' reason whatever the code: this is said only for an end hiraku-pc didn't ask for,
        // and the 64-bit loader's dll_entry_main returns 0 both for a game that stopped at once and for
        // one ended from its own menu (its last line then says which)
        if (pc64_ || pc32_) return s + loader_note();
        return code ? s + missing_data() : s;
    }
    // A game Windows couldn't start for a DLL it can't find (0xc0000135): the ones its program and
    // the DLLs beside it import that are neither beside it nor in Windows' folder for its kind
    // (System32 for 64-bit, SysWOW64 for 32-bit on a 64-bit Windows). API sets aren't files.
    std::string missing_dlls() {
        if (pc64_ || pc32_) return "";
        char sys[MAX_PATH] = "", wow[MAX_PATH] = "";
        GetSystemDirectoryA(sys, MAX_PATH);
        const bool wow64 = GetSystemWow64DirectoryA(wow, MAX_PATH) > 0;
        std::vector<std::string> todo = {exe_}, missing;
        std::map<std::string, bool> seen;
        while (!todo.empty()) {
            const std::string file = todo.back();
            todo.pop_back();
            std::vector<std::string> names;
            bool pe64 = false;
            if (!pe_imports(run_prog_ + "/" + file, names, pe64)) continue;
            const std::string system = !pe64 && wow64 ? wow : sys;
            for (const std::string &n : names) {
                std::string low = n;
                for (char &c : low) c = (char)tolower((unsigned char)c);
                if (seen[low] || low.rfind("api-ms-", 0) == 0 || low.rfind("ext-ms-", 0) == 0) continue;
                seen[low] = true;
                if (GetFileAttributesA(win_path(run_prog_ + "/" + n).c_str()) != INVALID_FILE_ATTRIBUTES) todo.push_back(n);
                else if (GetFileAttributesA((system + "\\" + n).c_str()) == INVALID_FILE_ATTRIBUTES) missing.push_back(n + " (for " + file + ")");
            }
        }
        if (missing.empty()) return "";
        std::string s = ": Windows can't find";
        bool directx = false;
        for (const std::string &m : missing) {
            s += " " + m;
            std::string low = m;
            for (char &c : low) c = (char)tolower((unsigned char)c);
            directx |= low.rfind("d3dx", 0) == 0 || low.rfind("xinput", 0) == 0 || low.rfind("d3dcompiler", 0) == 0 ||
                       low.rfind("xaudio", 0) == 0 || low.rfind("x3daudio", 0) == 0;
        }
        s += ". It belongs in the game's program folder, as the game came";
        if (directx) s += "; Microsoft's DirectX End-User Runtime (June 2010) installs it too";
        return s;
    }
#else
    // The IIDX games' movies (MPEG-1, MPEG-2 from GOLD on) go through DirectShow, which Wine hands to
    // the system's GStreamer: without its MPEG demuxer and decoder for Wine's side (32-bit for a Wine
    // with a 32-bit half, 64-bit for a 64-bit-only one) each movie fails, the stages stay black and the
    // game shows a DirectX error, with only GStreamer's own assertions in the log. Said once, before
    // the game starts
    void movie_plugins_note() {
        // Wine's halves, from where its program is
        std::string wine = wine_;
        if (wine.find('/') == std::string::npos)
            if (const char *path = getenv("PATH"))
                for (const char *p = path; *p;) {
                    const char *e = strchr(p, ':');
                    const std::string at = std::string(p, e ? e - p : strlen(p)) + "/" + wine_;
                    if (!access(at.c_str(), X_OK)) {
                        wine = at;
                        break;
                    }
                    if (!e) break;
                    p = e + 1;
                }
        std::error_code ec;
        const std::string bin = std::filesystem::canonical(wine, ec).parent_path().string();
        bool w32 = false, w64 = false;
        if (!ec)
            for (const char *lib : {"/../lib/wine", "/../lib32/wine", "/../lib64/wine", "/../lib/i386-linux-gnu/wine",
                                    "/../lib/x86_64-linux-gnu/wine"}) {
                w32 |= file_size(bin + lib + "/i386-unix/ntdll.so") != UINT64_MAX;
                w64 |= file_size(bin + lib + "/x86_64-unix/ntdll.so") != UINT64_MAX;
            }
        // ELF class each plugin was found in (1: 32-bit, 2: 64-bit), where GStreamer looks
        std::vector<std::string> dirs;
        auto add = [&](const char *var) {
            if (const char *v = getenv(var))
                for (const char *p = v; *p;) {
                    const char *e = strchr(p, ':');
                    dirs.emplace_back(p, e ? e - p : strlen(p));
                    if (!e) break;
                    p = e + 1;
                }
        };
        add("GST_PLUGIN_PATH_1_0"), add("GST_PLUGIN_PATH");
        const size_t own = dirs.size();
        add("GST_PLUGIN_SYSTEM_PATH_1_0"), add("GST_PLUGIN_SYSTEM_PATH");
        if (dirs.size() == own) {
            for (const char *d : {"/usr/lib/gstreamer-1.0", "/usr/lib32/gstreamer-1.0", "/usr/lib64/gstreamer-1.0",
                                  "/usr/lib/i386-linux-gnu/gstreamer-1.0", "/usr/lib/x86_64-linux-gnu/gstreamer-1.0",
                                  "/usr/local/lib/gstreamer-1.0", "/usr/local/lib64/gstreamer-1.0"})
                dirs.push_back(d);
            if (const char *home = getenv("HOME")) dirs.push_back(std::string(home) + "/.local/share/gstreamer-1.0/plugins");
        }
        auto classes = [&](std::initializer_list<const char *> names) {
            int found = 0;
            for (const std::string &d : dirs)
                for (const char *n : names) {
                    unsigned char h[5] = {};
                    FILE *f = fopen((d + "/" + n).c_str(), "rb");
                    if (!f) continue;
                    if (fread(h, 1, 5, f) == 5 && !memcmp(h, "\x7f" "ELF", 4) && (h[4] == 1 || h[4] == 2)) found |= h[4];
                    fclose(f);
                }
            return found;
        };
        struct Need {
            std::initializer_list<const char *> files;
            const char *what, *debian;
        };
        const Need needs[] = {
            {{"libgstplayback.so"}, "decodebin (plugins-base)", "gstreamer1.0-plugins-base"},
            {{"libgsttypefindfunctions.so"}, "typefind (plugins-base)", "gstreamer1.0-plugins-base"},
            {{"libgstvideoconvertscale.so", "libgstvideoconvert.so"}, "videoconvert (plugins-base)", "gstreamer1.0-plugins-base"},
            {{"libgstmpegpsdemux.so"}, "the MPEG demuxer mpegpsdemux (plugins-bad)", "gstreamer1.0-plugins-bad"},
            {{"libgstlibav.so", "libgstmpeg2dec.so"}, "an MPEG-2 decoder (libav, or mpeg2dec of plugins-ugly)", "gstreamer1.0-libav"},
        };
        // Wine's side: 32-bit where it has a 32-bit half; either when its folders weren't found
        const int want = w32 ? 1 : w64 ? 2 : 3;
        std::string missing, debian;
        for (const Need &n : needs)
            if (!(classes(n.files) & want)) {
                missing += std::string(missing.empty() ? "" : ", ") + n.what;
                if (debian.find(n.debian) == std::string::npos) debian += std::string(" ") + n.debian + (w32 ? ":i386" : "");
            }
        if (missing.empty()) return;
        const char *bits = w32 ? "32-bit " : w64 ? "64-bit " : "";
        std::string os;
        if (FILE *f = fopen("/etc/os-release", "r")) {
            char line[256];
            while (fgets(line, sizeof line, f))
                if (!strncmp(line, "ID=", 3) || !strncmp(line, "ID_LIKE=", 8)) os += line;
            fclose(f);
        }
        std::string how;
        if (os.find("debian") != std::string::npos || os.find("ubuntu") != std::string::npos)
            how = "Debian, Ubuntu, Mint: sudo apt install" + debian;
        else if (os.find("arch") != std::string::npos)
            how = w32 ? "Arch: lib32-gst-plugins-base, and lib32-gst-plugins-bad and lib32-gst-libav from the AUR"
                      : "Arch: sudo pacman -S gst-plugins-base gst-plugins-bad gst-libav";
        else if (os.find("fedora") != std::string::npos)
            how = w32 ? "Fedora: sudo dnf install gstreamer1-plugins-base.i686 gstreamer1-plugins-bad-free.i686 gstreamer1-plugin-libav.i686"
                      : "Fedora: sudo dnf install gstreamer1-plugins-base gstreamer1-plugins-bad-free gstreamer1-plugin-libav";
        else
            how = std::string("your distribution's ") + bits + "GStreamer plugins: base, bad and libav";
        printf("movies: Wine plays the game's movies through GStreamer, and its %splugins lack %s: the movies will stay "
               "black (the game may show a DirectX error at each). Install them (%s) and start the game again\n",
               bits, missing.c_str(), how.c_str());
        fflush(stdout);
    }
    bool start_game() {
        run_ms_env();
        static bool movies_checked;
        if (family_ == "iidx" && !(pc64_ || pc32_) && !movies_checked) {
            movies_checked = true;
            movie_plugins_note();
        }
        // Wine's own folder for HIRAKU's PC games, made the first time without asking to install
        // Mono or Gecko (the games need neither)
        const std::string prefix = save_.substr(0, save_.rfind('/')) + "/pc-wine";
        setenv("WINEPREFIX", prefix.c_str(), 1);
        if (!getenv("WINEDEBUG")) setenv("WINEDEBUG", "-all", 1);
        if (!hk::sys::is_dir(prefix + "/drive_c")) {
            printf("hiraku-pc: preparing Wine's folder for the PC games (the first time only)\n");
            fflush(stdout);
            setenv("WINEDLLOVERRIDES", "mscoree=;mshtml=", 1);
            const int r = hk::sys::run_quiet({"/bin/sh", "-c", "exec \"$0\" wineboot -i", wine_});
            unsetenv("WINEDLLOVERRIDES");
            if (r == 127) {   // the shell's "not found"
                fprintf(stderr, "hiraku-pc: Wine isn't installed (\"%s\" not found): on Linux the PC games run under it. Install "
                                "it with your distribution's packages (Arch: sudo pacman -S wine; Debian, Ubuntu: sudo apt install "
                                "wine; Fedora: sudo dnf install wine), or name it with --wine PROGRAM\n", wine_.c_str());
                exit(2);
            }
            if (r != 0) fprintf(stderr, "hiraku-pc: wineboot said %d\n", r);
        }
        const std::string exe_path = pc64_ ? loader_ : run_prog_ + "/" + exe_, game_dir = pc32_ ? "." : win_path(pc64_ ? pc64_program_ : contents_);
        // The program and the folder it starts in are given to Wine by this machine's names, which Wine
        // reads in the locale's letters: where they have letters outside ASCII they go through the links
        // too (gamepath.h), the program by its Windows name and the folder by its path under Wine's own
        // folder, with PWD saying so (Wine takes PWD's word for the folder when it is the same one)
        bool exe_plain = true;
        for (unsigned char c : exe_path) exe_plain = exe_plain && c < 0x80;
        const std::string dir = g_wine_paths.through(prefix, pc64_ || pc32_ ? save_ + "/run" : run_prog_);
        std::vector<std::string> args = {wine_, exe_plain ? exe_path : win_path(exe_path)};
        if (pc64_ || pc32_) args.push_back(game_dir);
        if (pc64_) args.push_back(exe_);   // the game's DLL, the loader's argv[2] (its default is the first pc64 game's)
        // the folders the game is given by a link (win_path: those with letters outside ASCII), now that
        // Wine's folder is there
        if (std::string why; !g_wine_paths.make(prefix, &why)) {
            fprintf(stderr, "hiraku-pc: can't make the link %s: the game's code page may not be able to write that folder's "
                            "name, and it wouldn't find what is there\n", why.c_str());
            return false;
        }
        // The AVS2 pop'n's environment: Japanese (its text is Shift-JIS: Wine's code page 932), and for
        // the 64-bit one DXVK's Direct3D 9 when it is beside the loader (bin/pc/d3d9.dll: Wine's own
        // misplaces its pictures, PLAN.md section 32)
        std::vector<std::string> env_own;
        std::vector<char *> env;
        // The IIDX games from GOLD on: Microsoft's d3dx9_24.dll in their folder, which Wine passes over for
        // its own (without D3DXLoadMeshFromXof: GOLD aborted loading its models)
        bool d3dx_own = false;
        if (family_ == "iidx" && !(pc64_ || pc32_))
            for (const std::string &f : list_files(run_prog_)) {
                std::string lower = f;
                for (char &c : lower) c = (char)std::tolower((unsigned char)c);
                d3dx_own = d3dx_own || lower == "d3dx9_24.dll";
            }
        // Every IIDX in Japanese: its text is Shift-JIS (Wine's code page 932), the operator menu's
        // messages too (10th style's were garbled without)
        const bool iidx_ja = (family_ == "iidx" || c33_) && !(pc64_ || pc32_);   // (and the ee'MALL station's)
        const bool own_lc = pc64_ || pc32_ || iidx_ja, own_dlls = pc64_ || pc32_ || d3dx_own;
        for (char **e = environ; *e; e++)
            if (!(own_lc && !strncmp(*e, "LC_ALL=", 7)) && !(own_dlls && !strncmp(*e, "WINEDLLOVERRIDES=", 17)) && strncmp(*e, "PWD=", 4))
                env.push_back(*e);
        std::string pwd = "PWD=" + dir;
        env.push_back(pwd.data());
        if (iidx_ja) env_own.push_back("LC_ALL=ja_JP.UTF-8");
        if (d3dx_own) {
            const char *more = getenv("WINEDLLOVERRIDES");
            env_own.push_back(std::string("WINEDLLOVERRIDES=d3dx9_24=n,b") + (more && *more ? std::string(";") + more : ""));
        }
        if (iidx_ja)
            for (std::string &e : env_own) env.push_back(e.data());
        if (pc32_) {
            env_own.push_back("LC_ALL=ja_JP.UTF-8");
            env_own.push_back(std::string("WINEDLLOVERRIDES=mscoree=;mshtml=") + (dxvk32_ ? ";d3d9=n,b" : ""));
            for (std::string &e : env_own) env.push_back(e.data());
        }
        if (pc64_) {
            env_own.push_back("LC_ALL=ja_JP.UTF-8");
            const std::string dxvk = loader_.substr(0, loader_.rfind('/')) + "/d3d9.dll";
            env_own.push_back(std::string("WINEDLLOVERRIDES=mscoree=;mshtml=") + (file_size(dxvk) != UINT64_MAX ? ";d3d9=n,b" : ""));
            for (std::string &e : env_own) env.push_back(e.data());
        }
        env.push_back(nullptr);
        // (the game alone is stopped, never Wine's server: every PC game here shares the one Wine folder)
        if (process_.start(args, dir, env.data())) return true;
        fprintf(stderr, "hiraku-pc: can't start %s (is Wine installed? --wine PROGRAM)\n", wine_.c_str());
        return false;
    }
    std::string exit_note() { return missing_data() + loader_note(); }   // (Wine doesn't hand the exit code on)
#endif

    // The 64-bit and 32-bit loaders (hiraku-pc64.exe, hiraku-pc32.exe) say why they stop in the save
    // folder's pc.log ("hiraku-pc64: bm2dx.dll didn't load (126)", then the libraries Windows can't
    // find): their last own line of it, for the run's log and the launcher's box
    std::string loader_note() {
        if (!pc64_ && !pc32_) return "";
        const std::string own = pc64_ ? "hiraku-pc64: " : "hiraku-pc32: ";
        std::ifstream in(save_ + "/pc.log", std::ios::binary);
        if (!in) return "";
        in.seekg(0, std::ios::end);
        const std::streamoff size = in.tellg(), from = size > (1 << 18) ? size - (1 << 18) : 0;   // its end
        in.seekg(from);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), last;
        for (size_t at = 0; at < text.size();) {
            size_t end = text.find('\n', at);
            if (end == std::string::npos) end = text.size();
            std::string line = text.substr(at, end - at);
            at = end + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            // its own lines, not their indented details (a fault's stack)
            if (line.rfind(own, 0) == 0 && line.size() > own.size() && line[own.size()] != ' ') last = line;
        }
        return last.empty() ? "" : "; its loader's last message: " + last;
    }

    std::string game_, family_ = "pcpopn", exe_, program_, save_, run_prog_, run_e_, link_path_, wine_ = "wine";
    bool pc64_ = false;               // the 64-bit loader runs the game (init_pc64)
    bool pc32_ = false;               // the 32-bit AVS2 loader runs the game (init_pc32)
    std::string code_;                // ... and the game's DLL, in its modules/ (its [[text]]s are looked for there)
    bool dxvk32_ = false;             // ... with DXVK's Direct3D 9 beside it
    std::string ea_dir_;              // HIRAKU's e-AMUSEMENT server's files ("": -url's server)
    bool c02_ = false;                // the C02 cabinet's board (beatmania IIDX 9th style, PLAN.md section 33)
    bool c02_driver_ = false;         // ... under its driver (IIDX RED, PLAN.md section 36)
    bool c33_ = false;                // the C33 cabinet's boards (Konami's ee'MALL 1st Avenue station)
    bool iidx_pad_ = false;           // this cabinet's control names on the link (c02_, or a 64-bit game of
                                      // family "iidx": its keys, starts, VEFX/Effect, turntables, sliders)
    std::string data_as_;             // the name the game gives its data folder (HK_PC_MAP)
    int tt_frac_[2] = {};             // turntable_add's counts not yet a whole step
    bool crt_ = false;                // --single-screen: the 64-bit loader's single-screen mode
    std::string market_;              // --market: the 64-bit loader's HK_PC64_MARKET
    bool cameras_ = false;            // --cameras: the 64-bit loader's HK_PC64_CAMERA
    std::string contents_, loader_;   // its game folder, hiraku-pc64.exe (contents_: the 32-bit one's too)
    std::string pc64_program_;        // the 64-bit one's program folder (modules/, prop/): contents_, or machine.txt's program=
    hk::EaOptions ea_;
    std::unique_ptr<hk::ea::Server> server_;
    hk::ea::RelayServer relay_;
    hk::net::KeyForward ea_forward_, relay_forward_;   // online behind a key: the game's connections passed on
    int listen_ = -1;
    hk_pc_link *link_ = nullptr;
    FrameHook frame_hook_;
    AudioSink audio_sink_;
    hk::host::Effector effector_{HK_PC_AUDIO_RATE};
    std::vector<float> fx_buf_;
    uint32_t fx_seq_ = 0;
    bool fx_said_ = false;
    std::vector<hk::mods::MemoryPatch> patches_;   // the mods' (hand_mods)
    bool patch_said_[256] = {};
    bool patch_fit_[256] = {};   // (told mods::patch_fits)
    // the mods' hooks in the game's process (hand_hooks): how many, each one's state as last said,
    // the operands last written to the link
    size_t hooks_n_ = 0;
    std::vector<hk::mods::GameScript> scripts_;   // the game scripts (hand_hooks)
    std::vector<hk::mods::FindSpec> finds_;        // the [[find]]s (hand_patches)
    uint32_t find_said_[HK_PC_FINDS] = {};
    uint32_t msg_seen_ = 0, script_said_[HK_PC_SCRIPTS] = {};
    uint8_t hook_said_[HK_PC_HOOKS] = {};
    int32_t hook_value_[HK_PC_HOOKS] = {};
    bool mods_pc64_ = false;   // (mod_for: the game's loader is the 64-bit one: its registers, its capabilities)
    bool ahead_ = false;   // --game-ahead
    // --gpu-picture (host/gpupicture.h, link.h v17): asked for; the loader's textures opened (their
    // set: the link's gpu_ready then); the texture of the last picture shown (-1: its pixels); what was
    // said once; the frames shown each way; the loader's copy and wait for each texture's picture (ms)
    bool gpu_picture_ = false, gpu_open_ = false, gpu_said_off_ = false;
    bool gpu_default_ = false;   // the game's game.toml: [pc] gpu_picture = true
    bool gpu_no_ = false;        // --no-gpu-picture
    uint32_t gpu_gen_seen_ = 0;
    int last_gpu_ = -1, gpu_this_ = -1;
    // link.h v19's events (Windows; null: none), and how each picture was noticed (noticed_[how]: 0 by
    // looking with no wait before, 1 the picture event ended a wait, 2 a wait ran to its 1 ms, 3 a nap)
    void *picture_event_ = nullptr, *go_event_ = nullptr;
    int last_wait_ = 0;
    uint64_t noticed_[4] = {};   // (gpu_this_: the picture being shown's, for timed())
    uint64_t gpu_frames_ = 0, gpu_pixel_frames_ = 0, gpu_pixels_wanted_ = 0;
    std::vector<float> gpu_copy_ms_, gpu_wait_ms_;
    std::string gpu_off_why_;
    bool window_ = false;  // HIRAKU's window shows the game (Options::window)
    bool sound_on_ = false;
    uint32_t sound_base_ = 0;   // sound_for()
    std::chrono::steady_clock::time_point go_at_{};
    std::chrono::steady_clock::time_point go_given_at_{};   // go(): its frame_go given and the loader's event set
    std::vector<float> go_to_shell_, pad_read_, drawn_;   // ms, per picture (report)
    std::vector<float> rb_get_, rb_copy_, go_wait_, own_draw_;   // ... the 64-bit loader's parts of it
    std::vector<float> rate_pics_;                          // ... the last 120 at the rate set (picture_ms)
    size_t rate_at_ = 0;
    std::atomic<std::chrono::steady_clock::time_point> pressed_at_{};   // a button went down (set_input; take_sound reads it, maybe on feeder_run's thread)
    bool press_time_ = false;                              // --press-time
    bool skip_tutorial_ = false;                           // --skip-tutorial
    double judge_offset_ = 0;                              // --judge-offset, milliseconds
    // A time on the link (link.h): microseconds of the steady clock, its low 32 bits
    static uint32_t host_us(std::chrono::steady_clock::time_point t) {
        return (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(t.time_since_epoch()).count();
    }
    uint32_t key_seen_ = 0;
    std::vector<float> key_to_sound_;   // ms, per press (report)
    // the sound by a thread of its own (feeder_check)
    bool direct_ = false;               // HK_AUDIO_DIRECT
    bool feeder_on_ = false;            // (the main thread's) the thread has the loader's ring
    std::thread feeder_;
    std::atomic<bool> feeder_stop_{false};
    hk::sys::Wake feeder_wake_;
    std::unique_ptr<hk::host::SampleRing> fed_;   // its samples, for the main thread's consumers
    std::vector<float> fed_buf_;
    uint64_t fed_lost_ = 0;             // (the thread's) samples fed_ had no room for
    uint64_t feeder_starts_ = 0;
    double feeder_cpu_ms_ = 0, feeder_wall_s_ = 0;
    std::mutex feed_log_mu_;            // its lines and test records, for the main thread to write (say)
    std::string feed_log_;
    std::vector<uint32_t> feed_lat_;
    std::function<void()> on_fatal_;
    uint64_t frame_ = 0, repeats_ = 0;
    struct {   // overlay_lines: the counts at the last asking
        bool set = false;
        std::chrono::steady_clock::time_point at;
        uint32_t seq = 0, cpu = 0, cpu_at = 0;
        uint64_t repeats = 0;
        double share = -1;
    } ov_;
    // frames shown again while the game's sound plays, its pictures for them still to come (run());
    // at most MAX_OWED (half a second at 60 Hz)
    static constexpr int MAX_OWED = 30;
    // The most frames owed before a hold-up counts as the game's own pause (owed_ above it: nothing made
    // up). A 64-bit PC game's: 100 ms. Its hold-ups at a scene change (the next screen's pictures
    // loaded: on a cabinet 13 to 330 frames at 120 Hz, in clusters) are the game's own and its own
    // cabinet shows them as a pause, then the next screen's animation from its start; made up, that
    // animation's first frames were drawn and never shown (a jump after the wait) and the catch-up's
    // own drawing made the wait longer. A moment's hold-up in a song (a cabinet's: 8 frames in four)
    // is still made up, the notes kept with the music. The other games: half a second, as before.
    // HK_PC_OWED_MS=N: N milliseconds for any game
    double owed_ms() const {   // (-1: the other games' MAX_OWED)
        static const double ms = getenv("HK_PC_OWED_MS") ? atof(getenv("HK_PC_OWED_MS")) : -1;
        return ms >= 0 ? ms : pc64_ ? 100.0 : -1;
    }
    double owed_limit() const {
        const double ms = owed_ms();
        return ms >= 0 ? ms * ghz() / 1000.0 : MAX_OWED * std::max(1.0, ghz() / cab_hz());
    }
    int owed_ = 0;
    bool in_pause_ = false;   // frames owed past MAX_OWED: a pause, nothing owed until the next picture
    bool slow_said_ = false;   // (the frame loop: the game not keeping its rate, said once)
    int slow_run_ = 0;         // ... its pictures shown while owed since the last one made up
    uint64_t made_up_ = 0, not_made_up_ = 0;
    uint64_t frame_padded_ = 0, frame_dropped_ = 0;   // frame_sound's silence and its dropped samples
    bool frame_sound_ahead_ = false;                  // this frame's share given ahead of its late picture
    uint64_t not_made_up_rate_ = 0;   // ... of them at a mod's [[rate]] (in a song: the report says so)
    // the game's hold-ups, for the report: from the second `t` of the run, `n` frames shown again
    struct LateRun { double t; uint64_t first, last; uint32_t n, made = 0; };   // made: its frames made up after it
    std::vector<LateRun> late_runs_;
    // The log's account of a moment's hold-up once the game's sound has started (a run of 1-12 frames
    // shown again, not a pause): when its picture came, where its time went - the shell's go to the
    // picture, the loader's go seen to the picture (its controls read, the GPU's copy and wait), so
    // how late the loader saw its go -, and the time since the one before (late_gaps_: the exit line)
    static constexpr int GAP_BINS = 12;
    size_t late_line_run_ = 0;     // late_runs_' size when the last one was looked at
    double late_last_t_ = -1;      // the last short one's second
    uint64_t late_short_ = 0, late_go_seen_ = 0, late_own_ = 0;   // short ones; by where their time went
    uint64_t late_measured_ = 0;   // ... of them, their go's lateness measured by the loader (link.h v21)
    uint64_t late_gaps_[GAP_BINS] = {};
    unsigned late_said_ = 0;
    static int gap_bin(double s) {
        static const double edge[GAP_BINS - 1] = {1, 2, 2.5, 3, 3.5, 5, 5.5, 6, 8, 10, 20};
        int i = 0;
        while (i < GAP_BINS - 1 && s >= edge[i]) i++;
        return i;
    }
    void late_picture_line(uint32_t seq, std::chrono::steady_clock::time_point now) {
        // (HK_PC_SLOW_PICTURE_MS=N, a test switch: every picture the loader took N ms or more over, from
        // its go seen; the first 2000)
        static const double slow_ms = getenv("HK_PC_SLOW_PICTURE_MS") ? atof(getenv("HK_PC_SLOW_PICTURE_MS")) : 0;
        const double drawn = link_->drawn_us / 1000.0, go_ms = go_at_ == std::chrono::steady_clock::time_point{} ? -1
                                                         : std::chrono::duration<double, std::milli>(now - go_at_).count();
        const double t = std::chrono::duration<double>(now - run_start_).count();
        static unsigned slow_said;
        if (slow_ms > 0 && drawn >= slow_ms && slow_said < 2000) {
            slow_said++;
            fprintf(stderr, "hiraku-pc: picture %u at %.3f s: %.2f ms from its go seen (the shell's go %.2f ms ago), its controls read at %.2f, "
                    "the GPU's copy %.2f + wait %.2f ms; its wait for that go %.2f ms\n", seq, t, drawn, go_ms, link_->pad_read_us / 1000.0,
                    link_->gpu_copy_us / 1000.0, link_->gpu_wait_us / 1000.0, link_->go_wait_us / 1000.0);
        }
        if (late_runs_.size() == late_line_run_ || in_pause_ || owed_ <= 0 || !sound_on_) return;
        late_line_run_ = late_runs_.size();
        const LateRun &r = late_runs_.back();
        if (r.n > 12) return;
        late_short_++;
        const double gap = late_last_t_ >= 0 ? r.t - late_last_t_ : -1;
        if (gap >= 0) late_gaps_[gap_bin(gap)]++;
        late_last_t_ = r.t;
        // (the loader saw its go this long after it was given: measured by the 64-bit loader on this
        // clock (link.h v21: the go for this picture, seq - 1); else the shell's go to here, less the
        // loader's go seen to its picture, which "now" being the main loop's top can put a frame off)
        const bool measured = link_->go_late_seq == seq - 1 && link_->go_late_seq && link_->go_seen_late_us != 0xffffffffu;
        const double seen_late = measured ? link_->go_seen_late_us / 1000.0 : go_ms >= 0 ? go_ms - drawn : -1;
        (seen_late > drawn ? late_go_seen_ : late_own_)++;
        if (measured) late_measured_++;
        const double give_ms = go_at_ == std::chrono::steady_clock::time_point{} || go_given_at_ < go_at_ ? -1
                                   : std::chrono::duration<double, std::milli>(go_given_at_ - go_at_).count();
        if (late_said_ >= (hk::logall::on() ? (unsigned)hk::logall::kMost : 200u)) return;
        late_said_++;
        char g[48] = "";
        if (gap >= 0) snprintf(g, sizeof g, "; %.2f s after the one before", gap);
        printf("hiraku-pc: the game late at %.3f s (frame %llu): %u frame%s shown again; its picture %u came %.2f ms after its go was "
               "given (the go took %.2f ms to give), %.2f ms after the loader saw that go (its controls read at %.2f ms, on the GPU its copy "
               "%.2f + wait %.2f ms), its go seen %.2f ms late (%s); it had waited %.2f ms for that go%s\n", r.t, (unsigned long long)frame_, r.n,
               r.n == 1 ? "" : "s", seq, go_ms, give_ms, drawn, link_->pad_read_us / 1000.0, link_->gpu_copy_us / 1000.0,
               link_->gpu_wait_us / 1000.0, seen_late, measured ? "measured" : "inferred", link_->go_wait_us / 1000.0, g);
        fflush(stdout);
    }
    const std::chrono::steady_clock::time_point run_start_ = std::chrono::steady_clock::now();
    uint64_t tick_ = 0;    // the game's time in its frames (ghz())
    // ghz() and where it last changed (a [[rate]]): the tick, the time and the sound samples then
    double hz_ = 60.0, want_hz_ = 0, sec0_ = 0, cab_hz_ = 60.0;
    uint32_t chart_frame_ns_ = 0;   // link.h chart_frame_ns, as last taken
    uint32_t monitor_check_ = 0;    // link.h monitor_check, as last said
    uint64_t t0_ = 0, samp0_ = 0;
    mutable uint32_t watch_copy_[HK_PC_WATCHES] = {};
    bool repeating_ = false;   // show() of the last picture again (frame_repeated)
    int per_frame_ = 1;    // its pictures for each frame shown (pictures_per_frame())
    int pics_ = 0;         // ... of the frame being made, received so far
    std::vector<uint32_t> black_, picture_;
    std::vector<float> silence_;
    std::chrono::steady_clock::time_point due_{};
    const uint32_t *last_rgb_ = nullptr;
    // last_rgb_ is the link's own pixels (the 64-bit loader's picture shown where it was), as they
    // were at pixels_gen from_link_gen_; the pictures shown so, copied first, and kept after showing
    bool from_link_ = false;
    uint32_t from_link_gen_ = 0;
    std::chrono::steady_clock::time_point keep_wait_from_{};
    uint64_t pictures_direct_ = 0, pictures_copied_ = 0, pictures_kept_ = 0;
    int last_w_ = 640, last_h_ = 480;
    mutable std::vector<uint8_t> lamps_;
    mutable uint32_t last_lamps_ = 0;
    mutable uint64_t changes_ = 0;
};

PcCore g_core;

}  // namespace

hk::Core &hk::core() { return g_core; }
