#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The 64-bit loader (hiraku-pc64.exe, runtime/pc64/main.c) under Wine, on a made-up game folder:
#  - a DLL Windows can't load for libraries that aren't there (error 126): the loader names them, the
#    modules that need them and what installs them (runtime/pc/dllcheck.h). The folder's avs2-core.dll
#    (tiny, built here) imports a DirectX-named library that doesn't exist and helper.dll (there),
#    which imports a Visual C++-named one that doesn't exist;
#  - the save folder's copy of the game's prop/: made at the first start; at the next, a file whose
#    bytes changed in the game's folder (same size) is copied again, over a read-only copy, and named
#    in one line; a file only in the save folder stays; a start with nothing changed says nothing.
#   tests/pc/test_loader_missing.sh BUILD_DIR    (BUILD_DIR: with pc/hiraku-pc64.exe: ninja hiraku-pc64)
# Needs clang and lld with mingw-w64's x86_64 libraries (as hiraku-pc64 itself). WINEPREFIX as you
# have it (a scratch one is made otherwise). Nothing shows: the loader stops before any window.
set -u
B=$(realpath "${1:-build/cmake}")
SYS=/usr/x86_64-w64-mingw32
[ -f "$B/pc/hiraku-pc64.exe" ] || { echo "no $B/pc/hiraku-pc64.exe: not built here"; exit 77; }
command -v clang > /dev/null && command -v wine > /dev/null && [ -f $SYS/lib/libkernel32.a ] || { echo "no clang, Wine or mingw-w64 (x86_64)"; exit 77; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export WINEPREFIX=${WINEPREFIX:-$T/wine} WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY
w() { local p="${1//\//\\}"; printf 'Z:%s' "$p"; }   # (Wine's Z: is the root)
cc64() { clang --target=x86_64-w64-mingw32 -isystem $SYS/include -L$SYS/lib -fuse-ld=lld -O1 -shared "$@"; }
fail=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }

# the DLLs: the two missing ones made only for their import libraries, then removed
mkdir -p "$T/src" "$T/game/modules" "$T/game/prop/defaults" "$T/bin"
cd "$T/src" || exit 1
echo '__declspec(dllexport) int lost_vc(void) { return 1; }' > vc.c
echo '__declspec(dllexport) int lost_dx(void) { return 2; }' > dx.c
echo '__declspec(dllimport) int lost_vc(void); __declspec(dllexport) int helper(void) { return lost_vc(); }' > helper.c
echo '__declspec(dllimport) int lost_dx(void); __declspec(dllimport) int helper(void);
__declspec(dllexport) int core(void) { return lost_dx() + helper(); }' > core.c
cc64 -o vcruntime140_9.dll vc.c -Wl,--out-implib,libvc.a &&
cc64 -o d3dx9_99.dll dx.c -Wl,--out-implib,libdx.a &&
cc64 -o "$T/game/modules/helper.dll" helper.c libvc.a -Wl,--out-implib,libhelper.a &&
cc64 -o "$T/game/modules/avs2-core.dll" core.c libdx.a libhelper.a || { echo "can't build the test's DLLs"; exit 1; }
rm -f vcruntime140_9.dll d3dx9_99.dll
cp "$B/pc/hiraku-pc64.exe" "$T/bin/"   # (alone: HIRAKU's DLLs beside it would be looked in too)
printf '<?xml version="1.0"?><config></config>\n' > "$T/game/prop/avs-config.xml"
printf '<?xml version="1.0"?><ea3><id><pcbid>AAAA</pcbid></id></ea3>\n' > "$T/game/prop/ea3-config.xml"
printf '<?xml version="1.0"?><coin/>\n' > "$T/game/prop/defaults/coin.xml"
wineboot -i > /dev/null 2>&1

start() {   # one start of the loader: its log in $T/$1.log, its exit code in $T/$1.code
    HK_PC64_SAVE=$(w "$T/save") HK_PC64_LOG=$(w "$T/$1.log") timeout 120 wine "$T/bin/hiraku-pc64.exe" "$(w "$T/game")" bm2dx.dll > "$T/$1.out" 2>&1
    echo $? > "$T/$1.code"
    sed -i 's/\r$//' "$T/$1.log"   # (written by a Windows program: CR LF)
    echo "-- $1 (exit $(cat "$T/$1.code")):"
    grep -a "^hiraku-pc64: " "$T/$1.log" | grep -av "the timer"
}
start first
want="hiraku-pc64: Windows can't find d3dx9_99.dll (for avs2-core.dll) and vcruntime140_9.dll (for helper.dll): the game needs the DirectX End-User Runtime (June 2010) and the Microsoft Visual C++ 2015-2022 Redistributable (x64)"
check "the loader stops (exit 2)" '[ "$(cat "$T/first.code")" = 2 ]'
check "AVS2's load failure said" 'grep -aq "AVS2 didn.t load from .* (126)" "$T/first.log"'
check "the libraries Windows can't find named, with what installs them" 'grep -aqxF "$want" "$T/first.log"'
check "prop copied at the first start" 'cmp -s "$T/game/prop/ea3-config.xml" "$T/save/prop/ea3-config.xml" && cmp -s "$T/game/prop/defaults/coin.xml" "$T/save/prop/defaults/coin.xml"'
check "nothing refreshed at the first start" '! grep -aq "refreshed" "$T/first.log"'

# a changed file (same size), its old copy read-only; a file only the save folder has
printf '<?xml version="1.0"?><ea3><id><pcbid>BBBB</pcbid></id></ea3>\n' > "$T/game/prop/ea3-config.xml"
chmod a-w "$T/save/prop/ea3-config.xml"
echo mine > "$T/save/prop/own.xml"
start second
check "the changed file copied again" 'cmp -s "$T/game/prop/ea3-config.xml" "$T/save/prop/ea3-config.xml"'
check "... and named, alone" 'grep -aqxF "hiraku-pc64: the game'"'"'s folder'"'"'s prop changed: refreshed in the save folder: prop\\ea3-config.xml" "$T/second.log"'
check "a file only in the save folder stays" '[ "$(cat "$T/save/prop/own.xml")" = mine ]'
start third
check "nothing changed: nothing said" '! grep -aq "refreshed" "$T/third.log"'
[ $fail = 0 ] && echo "test_loader_missing: all passed" || { echo "test_loader_missing: FAILED"; cat "$T"/*.out; exit 1; }
