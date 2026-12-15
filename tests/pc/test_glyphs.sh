#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The 64-bit loader's fallback face for missing letters (runtime/pc64/glyphs.c) under Wine:
# tests/pc/test_glyphs.c built with the loader's compiler, a made-up face (make_test_face.py,
# fontTools) and Wine's own Tahoma as the fallback.
#   tests/pc/test_glyphs.sh SOURCE_DIR      WINEPREFIX as you have it (a scratch one is made otherwise)
set -u
S=$(realpath "${1:-.}")
SYS=/usr/x86_64-w64-mingw32
command -v clang > /dev/null && command -v wine > /dev/null && [ -f $SYS/lib/libkernel32.a ] || { echo "no clang, Wine or mingw-w64 (x86_64)"; exit 77; }
python3 -c "import fontTools" 2> /dev/null || { echo "no fontTools (python3) to make the test face"; exit 77; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export WINEPREFIX=${WINEPREFIX:-$T/wine} WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY
python3 -I "$S/tests/pc/make_test_face.py" "$T/hktest.ttf" || { echo "can't make the test face"; exit 1; }
clang --target=x86_64-w64-mingw32 -isystem $SYS/include -L$SYS/lib -fuse-ld=lld -O1 -Wall -Wextra -o "$T/test_glyphs.exe" \
      "$S/tests/pc/test_glyphs.c" "$S/runtime/pc64/glyphs.c" "$S/runtime/pc64/imports.c" -I"$S/runtime/pc64" -lgdi32 || { echo "can't build it"; exit 1; }
wineboot -i > /dev/null 2>&1
timeout 120 wine "$T/test_glyphs.exe" 'Z:'"${T//\//\\}"'\hktest.ttf' "HkTest Face" Tahoma | tr -d '\r'
exit "${PIPESTATUS[0]}"
