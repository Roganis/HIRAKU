#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The mods' [[hook]]s in a PC game's process (runtime/pc/hooks.c), under Wine: tests/pc/test_hooks.c
# with HIRAKU's board DLL beside it, which puts the hooks the program lists into its own made-up
# functions as it would into a game's code; then once without hooks (nothing changed).
#   tests/pc/test_hooks.sh BUILD_DIR      (BUILD_DIR: with pc/ezusb.dll and pc/test_hooks.exe built:
#                                          ninja hiraku-pc-test-hooks)
# WINEPREFIX as you have it (a scratch one is made otherwise). Nothing shows: no window is made.
set -u
B=$(realpath "${1:-build/cmake}")
[ -f "$B/pc/test_hooks.exe" ] && [ -f "$B/pc/ezusb.dll" ] || { echo "no $B/pc/test_hooks.exe or pc/ezusb.dll: not built here"; exit 77; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export WINEPREFIX=${WINEPREFIX:-$T/wine} WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY
w() { printf 'Z:%s' "${1//\//\\}"; }   # (Wine's Z: is the root)
mkdir -p "$T/prog" "$T/run"
cp "$B/pc/test_hooks.exe" "$B/pc/ezusb.dll" "$T/prog/"
wineboot -i > /dev/null 2>&1
export HK_PC_LOG=$(w "$T/pc.log")
cd "$T/prog" || exit 1
echo "-- with hooks"
timeout 300 wine test_hooks.exe hooks "$(w "$T/run")" > "$T/hooks.log" 2>&1
H=$?
grep -E "^(ok|FAIL|info|all ok|FAILED)" "$T/hooks.log"
echo "-- the DLL's log"
grep -E "mods: " "$T/pc.log"
cp "$T/pc.log" "$T/pc-hooks.log"
echo "-- no hooks"
: > "$T/pc.log"
timeout 120 wine test_hooks.exe plain > "$T/plain.log" 2>&1
P=$?
grep -E "^(ok|FAIL|all ok|FAILED)" "$T/plain.log"
if grep -qE "its hook|hook at|[0-9]+ hooks?:|game script" "$T/pc.log"; then echo "FAIL  without hooks the DLL's log speaks of hooks"; P=1; fi
[ $H -eq 0 ] && [ $P -eq 0 ] && echo "test_hooks: all passed" || { echo "test_hooks: FAILED"; cat "$T/hooks.log" "$T/plain.log" "$T/pc-hooks.log"; exit 1; }
