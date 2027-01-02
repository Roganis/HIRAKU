// SPDX-License-Identifier: GPL-3.0-or-later
// A game's folders and images that aren't where machine.txt names them (runtime/shell/gonepaths.h):
// on a temporary folder, a PC game's program and data there or moved away, a disc image, a folder
// with letters outside ASCII, and what is never looked at (relative files, the game's Windows
// drives, the install discs); then the message hiraku-pc says.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "shell/gonepaths.h"

#ifndef _WIN32
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
int failed = 0;
void check(bool ok, const std::string &what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what.c_str());
    fflush(stdout);
    failed += !ok;
}
std::string utf8(const fs::path &p) {
    const std::u8string s = p.generic_u8string();
    return std::string(s.begin(), s.end());
}
bool has(const std::string &s, const std::string &part) { return s.find(part) != std::string::npos; }

}  // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "hk-gonepaths";
    fs::remove_all(root);
    // a folder named "ゲーム" (UTF-8, as machine.txt has it)
    const std::string game = utf8(root) + "/\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0";
    const auto u8 = [](const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); };
    fs::create_directories(u8(game + "/prog"));
    fs::create_directories(u8(game + "/data"));
    std::ofstream(u8(game + "/disc.cue")) << "FILE\n";

    std::map<std::string, std::string> m = {
        {"core", "pc"}, {"exe", "game.exe"}, {"program", game + "/prog"}, {"data", game + "/data"},
        {"drive", "D:\\GAME"}, {"save_drive", "E:\\"}, {"save_drive2", "F:\\"}, {"data_as", "..\\data"},
        {"bios", "bios.bin"}, {"hdd", "disk.img"}, {"cd", game + "/disc.cue"},
        {"install_cd", utf8(root) + "/nowhere/install.cue"}, {"hdd_cd", utf8(root) + "/nowhere/unit.cue"},
    };
    check(hk::gone_paths(m).empty(), "everything there: nothing gone (drives, relative files, install discs not looked at)");
    check(hk::gone_paths_message("hiraku-pc", {}).empty(), "nothing gone: no message");

    // the game's folder moved: its program and data both gone
    fs::rename(u8(game), u8(utf8(root) + "/moved"));
    auto gone = hk::gone_paths(m);
    check(gone.size() == 3, "folder moved: program, data and the disc image gone (" + std::to_string(gone.size()) + ")");
    m.erase("cd");
    gone = hk::gone_paths(m);
    check(gone.size() == 2 && gone[0].key == "data" && gone[1].key == "program", "the program and the data, by key");
    const std::string said = hk::gone_paths_message("hiraku-pc", gone);
    printf("      %s\n", said.c_str());
    check(has(said, "hiraku-pc: the game's data and program aren't where they were when the game was added: "), "two: said together");
    check(has(said, game + "/data and " + game + "/prog are missing"), "two: their paths");
    check(has(said, "Add a game folder..."), "a folder: Add a game folder");

    // one disc image gone
    const std::string one = hk::gone_paths_message("hiraku-twinkle", {{"cd", "/nowhere/game.cue"}});
    printf("      %s\n", one.c_str());
    check(has(one, "hiraku-twinkle: the game's disc image isn't where it was when the game was added: /nowhere/game.cue is missing"),
          "one disc image: said");
    check(has(one, "Add game files..."), "an image: Add game files");
    // a Konami GS game's CompactFlash card (machine.txt's cf), its geometry beside it not a path
    const std::string card = hk::gone_paths_message("hiraku-konamigs", hk::gone_paths({{"cf", "/nowhere/card.chd"}, {"cf_chs", "256,16,32"}}));
    check(has(card, "hiraku-konamigs: the game's CompactFlash card's image isn't where it was when the game was added: "
                    "/nowhere/card.chd is missing") && has(card, "Add game files..."),
          "a CompactFlash card's image: said");

    // Windows paths as a Windows machine.txt has them: looked at here too (not there)
    gone = hk::gone_paths({{"contents", "C:\\Users\\X\\game\\contents"}, {"drive", "D:\\I00"}});
    check(gone.size() == 1 && gone[0].key == "contents", "a Windows path: looked at; a drive: not");

#ifndef _WIN32
    // there but not to be looked at (no rights to its folder): not "gone" (hiraku-pc's link says why)
    fs::create_directories(root / "locked" / "data");
    fs::permissions(root / "locked", fs::perms::none);
    if (geteuid() != 0)
        check(hk::gone_paths({{"data", utf8(root) + "/locked/data"}}).empty(), "no rights to look: not said to be gone");
    fs::permissions(root / "locked", fs::perms::owner_all);
#endif

    // back where it was: nothing gone
    fs::rename(u8(utf8(root) + "/moved"), u8(game));
    check(hk::gone_paths(m).empty(), "put back: nothing gone");

    fs::remove_all(root);
    printf(failed ? "%d FAILED\n" : "all passed\n", failed);
    return failed ? 1 : 0;
}
