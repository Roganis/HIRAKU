#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# runtime/pc/net.c's network card for the ee'MALL station (tests/pc/test_netcard.c), under Wine.
#   tests/pc/test_netcard.sh BUILD_DIR      (BUILD_DIR: with pc/test_netcard.exe built:
#                                            ninja hiraku-pc-test-netcard)
# WINEPREFIX as you have it (a scratch one is made otherwise). Nothing shows, nothing goes on the network.
set -u
B=$(realpath "${1:-build/cmake}")
[ -f "$B/pc/test_netcard.exe" ] || { echo "no $B/pc/test_netcard.exe: not built here"; exit 77; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export WINEPREFIX=${WINEPREFIX:-$T/wine} WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY
HK_PC_EA=127.0.0.1:80 HK_PC_EA_RDNS=1 wine "$B/pc/test_netcard.exe"
r=$?
# another game (no HK_PC_EA_RDNS): its GetIfTable left as it was
[ $r -eq 0 ] && HK_PC_EA=127.0.0.1:80 wine "$B/pc/test_netcard.exe" 2>/dev/null | grep -q '^FAIL GetIfTable stood in' && echo "ok   other games' GetIfTable left alone" || { echo "FAIL other games' GetIfTable"; r=1; }
exit $r
