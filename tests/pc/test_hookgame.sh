#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# A hook mod the whole way through hiraku-pc, with a made-up game (tests/pc/hookgame.c) and no
# game's data: hiraku-pc reads the mod (mods.cpp: fixed hooks, one following a setting given by
# --mod-setting, a count, a place that is refused, a game script's call, a host script), writes the
# lists for the game (mods-hooks.txt, mods-scripts.txt), starts the game under Wine, whose cabinet
# DLL puts the hooks in and runs the game script; the link carries the setting's value, the
# hooks' states, the count, the shared store and the game script's lines back; hiraku-pc says them
# in its log and the count at the end.
#   tests/pc/test_hookgame.sh BUILD_DIR    (BUILD_DIR: with hiraku-pc, its DLLs (pc/) and
#                                          pc/hookgame.exe: ninja hiraku-pc hiraku-pc-test-hookgame)
# Its game draws nothing (no Direct3D): no display is needed, none is used (DISPLAY unset).
set -u
B=$(realpath "${1:-build/cmake}")
[ -x "$B/hiraku-pc" ] && [ -f "$B/pc/hookgame.exe" ] && [ -f "$B/pc/hookgame-dyn.exe" ] && [ -f "$B/pc/ezusb.dll" ] && [ -f "$B/pc/hiraku-lua32.dll" ] ||
  { echo "no $B/hiraku-pc, pc/hookgame.exe, pc/ezusb.dll or pc/hiraku-lua32.dll: not built here"; exit 77; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
unset DISPLAY WAYLAND_DISPLAY
export WINEDEBUG=-all
# nothing of the person's own: home, settings and data folders in the scratch folder too (hiraku-pc
# makes its Wine folder beside --nvram's)
export HOME=$T/home XDG_CONFIG_HOME=$T/home/.config XDG_DATA_HOME=$T/home/.local/share
mkdir -p "$HOME"
failed=0
check() {   # what, then a command
  local what=$1
  shift
  if "$@" > /dev/null 2>&1; then echo "ok    $what"; else echo "FAIL  $what"; failed=1; fi
}
run_one() {   # the made-up game built as $1
echo "-- $1"
game=$T/root/dumps/hookgame
rm -rf "$T/root" "$T/mods" "$T/save" "$T/out"   # (its Wine folder, $T/pc-wine, kept)
mkdir -p "$game/prog/1" "$game/data" "$T/root/user" "$T/mods/hooked"
cp "$B/pc/$1" "$game/prog/1/hookgame.exe"
: > "$game/prog/1/ezusb.dll"   # (Konami's place: hiraku-pc puts HIRAKU's there in the copy it runs)
printf 'core=pc\nfamily=pcpopn\nexe=hookgame.exe\nprogram=prog/1\ndata=data\ndrive=D:\\hookgame\nsave_drive=E:\\\n' > "$game/machine.txt"
# the hooks' places, as the program file has them (hookgame.c's g_marks)
read -r follow count loop script < <(python3 - "$game/prog/1/hookgame.exe" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read()
i = d.find(b"HKMK")
print(" ".join("0x%08x" % v for v in struct.unpack_from("<4I", d, i + 4)))
PY
)
cat > "$T/mods/hooked/mod.toml" <<TOML
name = "Hooked"
game = "hookgame"
api = 1
requires = ["hook", "settings", "script", "game-script", "game-memory"]
script = "mod.lua"
game_script = "game.lua"

[[setting]]
name = "offset"
min = 0
max = 100
default = 1

[[hook]]                # add the setting to eax (7, by --mod-setting)
at = $follow
original = "89 c1 83 c1 01"
add = "eax"
value = "setting:offset"

[[hook]]
at = $count
count = "calls"

[[hook]]                # a loop's branch lands inside: refused
at = $loop
count = "never"

[[hook]]
at = $script
call = "on_script"
TOML
cat > "$T/mods/hooked/game.lua" <<'LUA'
function on_script(r, at)
  r.eax = r.eax + hk.setting("offset") * 10
  hk.shared.set("seen", r.eax)
  hk.log("game script: eax " .. r.eax)
end
LUA
cat > "$T/mods/hooked/mod.lua" <<'LUA'
local said = false
function on_frame()
  local v = hk.shared.get("seen")
  if v and not said then
    said = true
    hk.log("host script: the game script's value " .. v)
  end
end
LUA
HIRAKU_ROOT=$T/root timeout 600 "$B/hiraku-pc" --game hookgame --frames 300 --nvram "$T/save" --out "$T/out" --mod "$T/mods/hooked" \
  --mod-setting offset=7 > "$T/run.log" 2>&1
echo "hiraku-pc ended with $?"
L=$T/run.log
check "4 hooks and a game script handed to the game" grep -q "mods: 4 hooks go to the game" "$L"
check "... the game script too" grep -q "mods: 1 game script goes to the game" "$L"
check "the hook following the setting in place" grep -q "mods: Hooked: hook at $follow in place" "$L"
check "the count in place" grep -q "mods: Hooked: hook at $count in place" "$L"
check "the game script's call in place" grep -q "mods: Hooked: hook at $script in place" "$L"
check "the loop's place refused, said why" grep -q "mods: Hooked: its hook at $loop is refused, left out: a jump or call lands inside" "$L"
check "the game: eax + the setting (7) at its hook: f_follow(1) = 9" grep -q "follow=9 " "$T/save/e/hookgame.txt"
check "the game: the refused place's function as it was (5)" grep -q "loop=5 " "$T/save/e/hookgame.txt"
check "the game: the game script's change (1 + 70, then + 1: 72)" grep -q "script=72" "$T/save/e/hookgame.txt"
check "the game script's line in hiraku-pc's log (the ring)" grep -q "mods: Hooked: game script: eax 71" "$L"
check "the host script read the shared store (71)" grep -q "mods: Hooked: host script: the game script's value 71" "$L"
check "the count at the end: 1000" grep -q "mods: Hooked: count calls = 1000" "$L"
check "the never-run count: 0" grep -q "mods: Hooked: count never = 0" "$L"
if [ "$1" = hookgame-dyn.exe ]; then
  check "a DYNAMIC_BASE program moved by Wine: its file's base taken" grep -q "its file's base 00400000: the mods' addresses moved with it" "$T/save/pc.log"
fi
grep -E "^(mods|hiraku-pc: mods)" "$L" | head -30
grep -E "file's base" "$T/save/pc.log"
[ $failed -eq 0 ] || { cat "$L"; cat "$T/save/pc.log" 2>/dev/null; }
}
run_one hookgame.exe
run_one hookgame-dyn.exe
[ $failed -eq 0 ] && echo "test_hookgame: all passed" || { echo "test_hookgame: FAILED"; exit 1; }
