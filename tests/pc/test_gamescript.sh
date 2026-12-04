#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The mods' game scripts in a PC game's process (runtime/pc/gamescript.c), under Wine:
# tests/pc/test_gamescript.c with HIRAKU's board DLL and the game scripts' DLL beside it.
#   tests/pc/test_gamescript.sh BUILD_DIR   (BUILD_DIR: with pc/ezusb.dll, pc/hiraku-lua32.dll and
#                                            pc/test_gamescript.exe: ninja hiraku-pc-test-gamescript)
# WINEPREFIX as you have it (a scratch one is made otherwise). Nothing shows: no window is made.
set -u
B=$(realpath "${1:-build/cmake}")
for f in test_gamescript.exe ezusb.dll hiraku-lua32.dll; do
  [ -f "$B/pc/$f" ] || { echo "no $B/pc/$f: not built here"; exit 77; }
done
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export WINEPREFIX=${WINEPREFIX:-$T/wine} WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY
w() { printf 'Z:%s' "${1//\//\\}"; }
mkdir -p "$T/prog" "$T/run"
cp "$B/pc/test_gamescript.exe" "$B/pc/ezusb.dll" "$B/pc/hiraku-lua32.dll" "$T/prog/"
wineboot -i > /dev/null 2>&1
export HK_PC_LOG=$(w "$T/pc.log")
cd "$T/prog" || exit 1
timeout 300 wine test_gamescript.exe "$(w "$T/run")" > "$T/out.log" 2>&1
R=$?
grep -E "^(ok|FAIL|info|all ok|FAILED)" "$T/out.log"
echo "-- the DLL's log"
grep -E "mods: " "$T/pc.log"
[ $R -eq 0 ] && echo "test_gamescript: all passed" || { echo "test_gamescript: FAILED"; cat "$T/out.log"; exit 1; }
