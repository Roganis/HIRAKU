#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The 64-bit loader's moved texts (runtime/pc64/texts.c) under Wine: tests/pc/test_pc64texts.c built
# with the loader's compiler and run.
#   tests/pc/test_pc64texts.sh SOURCE_DIR      WINEPREFIX as you have it (a scratch one is made otherwise)
set -u
S=$(realpath "${1:-.}")
SYS=/usr/x86_64-w64-mingw32
command -v clang > /dev/null && command -v wine > /dev/null && [ -f $SYS/lib/libkernel32.a ] || { echo "no clang, Wine or mingw-w64 (x86_64)"; exit 77; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export WINEPREFIX=${WINEPREFIX:-$T/wine} WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY
clang --target=x86_64-w64-mingw32 -isystem $SYS/include -L$SYS/lib -fuse-ld=lld -O1 -Wall -Wextra -o "$T/test_pc64texts.exe" \
      "$S/tests/pc/test_pc64texts.c" "$S/runtime/pc64/texts.c" "$S/runtime/pc64/readable.c" "$S/runtime/pc/imagebase.c" \
      "$S/runtime/pc/x86dec.c" -I"$S/runtime/pc64" -I"$S/runtime/pc" || { echo "can't build it"; exit 1; }
wineboot -i > /dev/null 2>&1
timeout 120 wine "$T/test_pc64texts.exe" | tr -d '\r'
exit "${PIPESTATUS[0]}"
