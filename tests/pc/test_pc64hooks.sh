#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The 64-bit loader's mods' hooks and game scripts (runtime/pc64/hooks.c, hiraku-lua64.dll) under Wine:
# tests/pc/test_pc64hooks.c and the made-up DLL tests/pc/pc64hookdll.c built with the loader's
# compiler, run twice on one folder (the kept store carried from the first run to the second), then
# the store's file read as it was left.
#   tests/pc/test_pc64hooks.sh SOURCE_DIR BUILD_DIR   (BUILD_DIR: with pc/hiraku-lua64.dll: ninja hiraku-pc64)
# WINEPREFIX as you have it (a scratch one is made otherwise). Nothing shows: no window is made.
set -u
S=$(realpath "${1:-.}")
B=$(realpath "${2:-build/cmake}")
SYS=/usr/x86_64-w64-mingw32
command -v clang > /dev/null && command -v wine > /dev/null && [ -f $SYS/lib/libkernel32.a ] || { echo "no clang, Wine or mingw-w64 (x86_64)"; exit 77; }
[ -f "$B/pc/hiraku-lua64.dll" ] || { echo "no $B/pc/hiraku-lua64.dll: not built here"; exit 77; }
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export WINEPREFIX=${WINEPREFIX:-$T/wine} WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY
w() { printf 'Z:%s' "${1//\//\\}"; }
mkdir -p "$T/prog" "$T/run"
CC=(clang --target=x86_64-w64-mingw32 -isystem $SYS/include -L$SYS/lib -fuse-ld=lld -O1 -Wall -Wextra)
"${CC[@]}" -shared -Wl,--export-all-symbols -o "$T/prog/pc64hookdll.dll" "$S/tests/pc/pc64hookdll.c" || { echo "can't build the made-up DLL"; exit 1; }
"${CC[@]}" -o "$T/prog/test_pc64hooks.exe" "$S/tests/pc/test_pc64hooks.c" "$S/runtime/pc64/hooks.c" "$S/runtime/pc64/patches.c" \
      "$S/runtime/pc64/texts.c" "$S/runtime/pc64/readable.c" "$S/runtime/pc/imagebase.c" "$S/runtime/pc/hookplace.c" "$S/runtime/pc/x86dec.c" \
      -I"$S/runtime/pc64" -I"$S/runtime/pc" || { echo "can't build it"; exit 1; }
cp "$B/pc/hiraku-lua64.dll" "$T/prog/"
wineboot -i > /dev/null 2>&1
cd "$T/prog" || exit 1
R=0
for run in 1 2; do
  echo "-- run $run"
  timeout 120 wine test_pc64hooks.exe $run "$(w "$T/run")" "$(w "$T/prog/hiraku-lua64.dll")" > "$T/out$run.log" 2>&1
  r=$?
  grep -E "^(ok|FAIL|info|all ok|FAILED)" "$T/out$run.log"
  if [ $r -ne 0 ]; then R=1; echo "-- its log"; cat "$T/out$run.log"; fi
done
echo "-- the loader's lines (the second run)"
grep -E "^log: " "$T/out2.log"
# the lines a mod's author reads: the hook and the patch made for other bytes, the stop, the store
for want in "Wrong mod: its hook at +[0-9a-f]* isn't the program this mod was made for: left out" \
            "a patch at +[0-9a-f]* of the game's DLL (4 bytes) isn't the program this mod was made for: left out" \
            "a hook's line couldn't be read (or has no original bytes)" \
            "Bad mod: its game script is stopped, the game goes on: bad.lua:1: a made-up error" \
            "Test mod: its kept store: 3 entries read from" \
            "10 in place"; do
  if grep -q -- "$want" "$T/out2.log"; then echo "ok    the log says: $want"; else echo "FAIL  the log lacks: $want"; R=1; fi
done
F="$T/run/mod-store/test-mod.txt"
if [ -f "$F" ] && [ ! -e "$F.new" ] && head -1 "$F" | grep -q '^# HIRAKU mod store 1' && grep -q $'^adds\ti\t2006$' "$F" && grep -q $'^runs\ti\t2$' "$F" &&
   grep -qF $'name\ts\ttab\\there\\nline \\\\ \xc3\xa9' "$F" && tail -1 "$F" | grep -q '^# end 3$'; then
  echo "ok    the store's file after two runs: runs 2, adds 2006, the text escaped, whole, no new copy left"
else
  echo "FAIL  the store's file after two runs:"; cat "$F" 2> /dev/null; R=1
fi
[ $R -eq 0 ] && echo "test_pc64hooks: all passed" || { echo "test_pc64hooks: FAILED"; exit 1; }
