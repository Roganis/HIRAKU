#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# A Windows build as a zip (PLAN.md section 26), as tools/package.sh does for Linux:
#
#   tools/package-win.sh BUILD_DIR OUT.zip [portable]
#
# BUILD_DIR: a Windows build (cmake/x86_64-w64-mingw32.cmake). portable: the package has a folder
# hiraku/user, so its settings and saves stay in that folder (runtime/shell/userdir.h); without
# one they go in %LOCALAPPDATA%\hiraku.
#
# The zip holds hiraku/HIRAKU.exe (which starts the launcher), hiraku/bin (the games and the
# launcher hiraku.exe, stripped, with SDL3.dll and FFmpeg's DLLs: the launcher's Qt is linked into it,
# tools/win-deps.sh), hiraku/games, hiraku/docs and an empty
# hiraku/dumps. The binaries take the folder above them
# as their root. Game data goes in with tools/pack-data.py, or tools/ingest.py on that PC.
set -euo pipefail
build=${1:?build dir}
out=${2:?output .zip}
mode=${3:-}
case $mode in ""|portable) ;; *) echo "the third argument is 'portable' or nothing" >&2; exit 2 ;; esac
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/tools/package-files.sh"
out=$(realpath -m "$out")
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
d=$stage/hiraku
mkdir -p "$d/bin" "$d/dumps"
[ "$mode" = portable ] && mkdir -p "$d/user/config" "$d/user/data"
strip=$(command -v llvm-strip || command -v x86_64-w64-mingw32-strip)
for f in "$build"/hiraku*.exe; do
  [ -f "$f" ] || continue
  # (hiraku-server.exe: in for the launcher's e-AMUSEMENT pages, hiraku-server local, with SQLite's own
  # source in it, third_party/sqlite/; its pages beside it, below)
  case $(basename "$f") in hiraku-recomp.exe|hiraku-start.exe) continue ;; esac
  "$strip" -o "$d/bin/$(basename "$f")" "$f"
done
# HIRAKU.exe in the top folder: starts bin\hiraku.exe (launcher/start.c), so the launcher is the
# first thing seen on opening the folder (a .lnk names a whole path, which moving the folder breaks)
if [ -f "$build/hiraku-start.exe" ]; then "$strip" -o "$d/HIRAKU.exe" "$build/hiraku-start.exe"
else echo "no $build/hiraku-start.exe: the package has no HIRAKU.exe" >&2; fi
cp "$build"/SDL3.dll "$d/bin/"
# hiraku-server's web pages beside it, where it and the launcher look first (bin\web)
[ -f "$d/bin/hiraku-server.exe" ] && copy_tracked "$root" "$d/bin" web
# FFmpeg's DLLs (tools/ffmpeg-min.sh: avcodec, avformat, avutil), one copy for every program here and
# the Konami Python core: Twinkle's background video and the recorder (PCSX2's own video capture,
# which HIRAKU never starts, would also want swscale and swresample: not here, it would say so)
ffdlls=$(ls "$build" | grep -E '^(avcodec|avformat|avutil)-[0-9]+\.dll$' || true)
[ -n "$ffdlls" ] || { echo "package-win: no FFmpeg DLLs in $build (tools/ffmpeg-min.sh builds them)" >&2; exit 1; }
for f in $ffdlls; do "$strip" -o "$d/bin/$f" "$build/$f"; done
# the PC games' DLLs (runtime/pc/), 32-bit, which hiraku-pc copies beside the game's program
# (by name: a d3d9.dll there would be the 64-bit loader's Direct3D on Windows too)
if [ -d "$build/pc" ]; then
  mkdir -p "$d/bin/pc"
  cp "$build"/pc/ezusb.dll "$build"/pc/libacio.dll "$d/bin/pc/"
  # the mods' game scripts (Lua in the 32-bit games' process: runtime/pc/gamescript.c), loaded only with one
  cp "$build"/pc/hiraku-lua32.dll "$d/bin/pc/"
  # the C02 cabinet's board (beatmania IIDX 9th style) and its later games' (RED), in a folder of their own
  for f in ezusb.dll RtEffect.dll; do if [ -f "$build/pc/c02/$f" ]; then mkdir -p "$d/bin/pc/c02" && cp "$build/pc/c02/$f" "$d/bin/pc/c02/"; fi; done
  # the C33 cabinet's (the ee'MALL station): its I/O board, video board and touch panel, and a forwarder
  for f in ezusb.dll ezusb_video.dll; do if [ -f "$build/pc/c33/$f" ]; then mkdir -p "$d/bin/pc/c33" && cp "$build/pc/c33/$f" "$d/bin/pc/c33/"; fi; done
  cp "$build"/pc/hiraku-pc64.exe "$d/bin/pc/" 2>/dev/null || true
  # ... and beside it the stand-in for the one third-party DLL a 64-bit game hard-imports (nvenc_stub.c)
  cp "$build"/pc/nvEncodeAPI64.dll "$d/bin/pc/" 2>/dev/null || true
  # the mods' game scripts in the 64-bit games (runtime/pc64/hooks.c), loaded only with one
  cp "$build"/pc/hiraku-lua64.dll "$d/bin/pc/" 2>/dev/null || true
  cp "$build"/pc/hiraku-pc32.exe "$d/bin/pc/" 2>/dev/null || true
fi
# HK_PACKAGE_BIN: more programs for bin\ (a release's 7-Zip, 7zr.exe: tools/mameset.py looks there first)
for f in ${HK_PACKAGE_BIN:-}; do cp -L "$f" "$d/bin/"; done
# HK_PYTHON_WIN: the Konami Python core's folder (the release workflow's python-windows job:
# hiraku-python.exe, its DLLs, PCSX2's resources\), into bin\ beside the other cores
if [ -n "${HK_PYTHON_WIN:-}" ]; then
  # (SDL3.dll is the same release as the one above; PCSX2's own FFmpeg DLLs stay out: the core
  # loads HIRAKU's above, of the same versions, checked below)
  for f in "$HK_PYTHON_WIN"/*.dll; do
    case $(basename "$f") in avcodec-*|avformat-*|avutil-*|avdevice-*|avfilter-*|swscale-*|swresample-*|postproc-*) continue ;; esac
    cp -n "$f" "$d/bin/"
  done
  cp "$HK_PYTHON_WIN"/hiraku-python.exe "$d/bin/"
  cp -r "$HK_PYTHON_WIN"/resources "$d/bin/resources"
fi
# the Visual C++ runtime (MSVCP140.dll, VCRUNTIME140.dll...) isn't part of Windows: whatever in
# bin\ links it must find it in bin\ (Wine has its own copy, so a run under Wine can't tell)
objdump=$(command -v llvm-objdump || command -v x86_64-w64-mingw32-objdump)
for f in "$d"/bin/*.exe "$d"/bin/*.dll; do
  for n in $("$objdump" -p "$f" | awk '/DLL Name:/ {print $3}' | grep -iE '^(msvcp|vcruntime|concrt)'); do
    ls "$d/bin" | grep -qix "$n" || { echo "package-win: $(basename "$f") needs $n, which isn't in bin" >&2; exit 1; }
  done
  # ... and FFmpeg's DLLs, of the versions it was built with (the Python core: PCSX2's headers)
  for n in $("$objdump" -p "$f" | awk '/DLL Name:/ {print $3}' | grep -iE '^(av[a-z]+|sw[a-z]+|postproc)-[0-9]+\.dll$'); do
    ls "$d/bin" | grep -qix "$n" || { echo "package-win: $(basename "$f") needs $n, which isn't in bin (FFmpeg's DLLs: $ffdlls)" >&2; exit 1; }
  done
done
# Python for tools/ingest.py and unlock.py: python.org's embeddable one (tools/win-deps.sh), so
# adding a game needs nothing installed (the launcher looks for hiraku\python\python.exe first)
py=$root/out/win-deps/python
if [ -f "$py/python.exe" ]; then cp -r "$py" "$d/python"; else echo "no $py: the package will need Python installed" >&2; fi
# the repo's folders: what git tracks in them, nothing a checkout holds besides (tools/package-files.sh)
copy_tracked "$root" "$d" games docs shaders lang
copy_tracked_as "$root" "$d/scripts" oracle/scripts
mkdir -p "$d/tools"
cp "$root"/tools/{ingest.py,checklist.py,chd.py,fbexe.py,pack-data.py,unlock.py,pythonfs.py,chdread.py,mameset.py,catalogue.py,update.py} "$d/tools/"
# the ee'MALL station's shop, which ingest makes when the station, pop'n 12 or 13 is added
cp "$root"/tools/eemall_catalogue.py "$d/tools/"
# the mod makers' tools docs/MODS.md names
cp "$root"/tools/{popnfs.py,popnsong.py,modtext.py,modimport.py} "$d/tools/"
# the launcher's first songs (launcher/music.cpp), when its build names a folder of them
cp "$root"/tools/musicfetch.py "$d/tools/"
mkdir -p "$d/tools/eamuse" && cp "$root"/tools/eamuse/{check.py,corpus.json} "$d/tools/eamuse/"
# libchdr for tools/chdread.py (a Python game's disk is read through it), where it looks: build\
if [ -f "$build/libchdr_mini.dll" ]; then mkdir -p "$d/build" && cp "$build/libchdr_mini.dll" "$d/build/"; else echo "no $build/libchdr_mini.dll: Python games can't be added" >&2; fi
copy_tracked "$root" "$d" tools/data
cp "$root/LICENSE" "$d/" 2>/dev/null || true
for f in $(grep -o '"third_party/[^"]*"' "$root/launcher/aboutdialog.cpp" | tr -d '"'); do
  [ -f "$root/$f" ] || continue   # one only the Linux package brings (DXVK's)
  mkdir -p "$d/$(dirname "$f")" && cp "$root/$f" "$d/$f"
done
sed 's/$/\r/' > "$d/README.txt" <<'EOF'
HIRAKU for Windows (64-bit Windows 10 or later): BEMANI arcade machines, for your own game data.

Start the launcher: HIRAKU.exe, in this folder (it starts bin\hiraku.exe)

Add a game: drop its files on the launcher's window, or File > Add game files, all at once:
the MAME ROM set (.zip, .7z, or a folder of its files) and its CHDs. HIRAKU tells the game from
the set's contents, copies what it needs into dumps\, and the files you dropped can go
afterwards. Nothing else to install: the Python that does the adding is in python\, and 7-Zip
and the CHD reader in bin\. A game whose page says it needs a first boot (an install, a clock
or a test-mode setting) says what to do there.

Windows may warn that the program is from an unknown publisher (it isn't signed): More info,
then Run anyway.

Your saves and the launcher's settings: in user\ beside this file when there is one (a portable
install: the folder runs as itself wherever it is moved, a USB stick included), else in
%LOCALAPPDATA%\hiraku. Updating: the launcher says when a new release is out (Help > Check for updates), and
puts it in this folder itself; your games (dumps\), saves and settings stay as they are.

Konami Python games (pop'n music 9-14, Dancing Stage Fusion, DrumMania V to V3, GuitarFreaks V2 and
V3): add the game's folder together with the folders bios (the arcade BIOS) and keys (the MagicGate
key files), which HIRAKU can't ship. They need a graphics driver with Vulkan (any current one).

The e-AMUSEMENT pages (the server inside HIRAKU's settings, the cards and their PINs, the players
and their scores) open in your browser from the launcher: File > Open the e-AMUSEMENT pages, or
Settings > e-AMUSEMENT. They are bin\hiraku-server local, on this PC only (docs\SERVER.md).

Command line, from a command prompt in this folder (the launcher shows each game's under its
right-click menu):
    bin\hiraku-sys573 --game ddr3mj --window      (DJ Main games: bin\hiraku-djmain, Twinkle:
                                                  bin\hiraku-twinkle, Konami GS: bin\hiraku-konamigs;
                                                  a build with one binary per game has bin\hiraku-<game>)
    bin\hiraku-sys573 --help                      (all options)
EOF
check_build_paths "$root" "$d/bin"
# What the updater needs (tools/update.py): the release this is (HK_VERSION, the tag; none for a
# build by hand, which the launcher then doesn't offer to update) and the package's own files
[ -n "${HK_VERSION:-}" ] && printf '%s\n' "${HK_VERSION#v}" > "$d/VERSION"
(cd "$d" && { find . \( -type f -o -type l \) ! -path './user/*' ! -path './dumps/*' | sed 's|^\./||'; echo MANIFEST.txt; } |
  LC_ALL=C sort -u > MANIFEST.txt)
rm -f "$out"
(cd "$stage" && 7z a -tzip -mx=9 -bd -bso0 "$out" hiraku)
ls -la "$out"
