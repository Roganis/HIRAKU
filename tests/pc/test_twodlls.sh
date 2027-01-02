#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# HIRAKU's two DLLs in one PC game's process (runtime/pc/cabinet.c), under Wine:
# tests/pc/test_twodlls.c with both beside it, HIRAKU's folder on the drive that is the game's
# backup drive, each of the two loaded first in turn.
#   tests/pc/test_twodlls.sh BUILD_DIR      (BUILD_DIR: with pc/ezusb.dll, pc/libacio.dll and
#                                            pc/test_twodlls.exe built: ninja hiraku-pc-test-twodlls)
# WINEPREFIX as you have it (a scratch one is made otherwise). Nothing shows: no window is made.
set -u
B=$(realpath "${1:-build/cmake}")
for f in test_twodlls.exe ezusb.dll libacio.dll; do
  [ -f "$B/pc/$f" ] || { echo "no $B/pc/$f: not built here"; exit 77; }
done
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export WINEPREFIX=${WINEPREFIX:-$T/wine} WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY
w() { printf 'Z:%s' "${1//\//\\}"; }   # (Wine's Z: is the root)
mkdir -p "$T/save/prog" "$T/save/e"
echo kept > "$T/save/e/kept.txt"
cp "$B/pc/test_twodlls.exe" "$B/pc/ezusb.dll" "$B/pc/libacio.dll" "$T/save/prog/"
wineboot -i > /dev/null 2>&1
export HK_PC_MAP="D:\\game\\prog=$(w "$T/save/prog");Z:\\=$(w "$T/save/e")\\" HK_PC_LINK=$(w "$T/save/link.bin")
cd "$T/save/prog" || exit 1
R=0
for first in reader board; do
  echo "-- the $first first"
  HK_PC_LOG=$(w "$T/$first.log") timeout 120 wine test_twodlls.exe $first > "$T/$first.out" 2>&1 || R=1
  grep -E "^(ok|FAIL|all ok|FAILED)" "$T/$first.out"
  grep "keyboard alone" "$T/$first.log" && R=1
done
[ $R -eq 0 ] && echo "test_twodlls: all passed" || { echo "test_twodlls: FAILED"; cat "$T"/*.log; exit 1; }
