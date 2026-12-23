#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Add a game: give its files, in any order, and ingest finds out the rest.

    tools/ingest.py FILE_OR_FOLDER...            (the usual way: everything you have for the game)
    tools/ingest.py DISC [--romset SET.zip] [--hdd IMG] [--dvd ISO] [--cd2 CUE]   (roles given)
    tools/ingest.py --exe FIREBEAT.EXE           (a loose program, Firebeat)
    tools/ingest.py SET.py1 [--bios DIR] [--keys DIR]   (Konami Python: Reliquary's descriptor)
    tools/ingest.py SET.py2 [--bios DIR] [--keys DIR]   (Konami Python 2: the same, its retail BIOS)
    tools/ingest.py --write-py2 FOLDER           (Konami Python 2: its .py2 written from the files there)

Files can be MAME ROM sets (.zip, .7z), MAME CHDs, and disc or disk images
(.cue/.bin, .iso, .img); a folder stands for the files in it. CHDs are
extracted with MAME's chdman (memory-capped) into dumps/<game>/.

The game is found by
- its program, for Firebeat: the CD holding HIKARU.EXE / FIREBEAT.EXE, unpacked
  and matched by SHA-1 against games/*/game.toml;
- the MAME set's name otherwise (DJ Main, System 573, Twinkle, Konami GS), or a CHD's name;
- for Konami Python, the EE program on the disk (boot record C, tools/pythonfs.py).
Each image gets its role from what it is: a hard disk is beatmania III's sound
board disk or DJ Main's IDE disk, a DVD pop'n music's, a second CD ParaPara's
audio disc.

Everything goes to dumps/<game id>/ (gitignored: nothing derived from a game
goes in the repo): program.bin for Firebeat, rom/ (the set's files), the
extracted images, and machine.txt, which tells the runtime what the machine is.
"""
from __future__ import annotations

import argparse
import copy
import glob
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import time
import zlib
import sys
import tomllib
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import chd  # noqa: E402
import fbexe  # noqa: E402
import mameset  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def all_games() -> list[dict]:
    out = []
    for path in sorted(glob.glob(os.path.join(ROOT, "games", "*", "game.toml"))):
        with open(path, "rb") as fh:
            out.append(tomllib.load(fh))
    return out


def known_games() -> dict[str, dict]:
    """Firebeat games by the SHA-1 of their unpacked program."""
    return {g["program"]["sha1"]: g for g in all_games() if "program" in g}


def set_name_of(romset: str) -> str:
    """A MAME set's name, as games/*/game.toml has it: the archive's (or folder's) name, unless
    an older MAME named the set otherwise, which its contents tell (tools/mameset.py)."""
    base = os.path.basename(os.path.normpath(romset))
    name = base if os.path.isdir(romset) else base.rsplit(".", 1)[0]
    try:
        current = mameset.current_name(name, romset)
    except (OSError, ValueError, zipfile.BadZipFile):
        current = None
    if current and current != name:
        print(f"set      {name} is MAME's {current} (an older MAME's name: told by its ROMs)")
        return current
    return name


def check_dumps(set_name: str, romdir: str) -> None:
    """Says which of the set's ROMs are other dumps than current MAME's: an older MAME's set
    can carry an older dump of a chip (the 573 cassettes' EEPROMs were redone since 0.243).
    The game may still run; it won't match MAME's reference runs."""
    if set_name not in mameset.load():
        return
    have = mameset.archive_crcs(romdir)
    want = {f: (s, c) for f, s, c in mameset.needed_roms(set_name)}
    for f, sc in sorted(have.items()):
        if f in want and want[f] != sc and sc not in want.values():
            print(f"note     {f} is another dump than MAME {mameset.load_build()}'s (CRC {sc[1]}, MAME's "
                  f"{want[f][1]}): an older MAME's set? The game may run, but not as MAME's does")


# Keyboardmania's synth card: its program and wave ROMs (sin-table.bin, which sets after MAME 0.289
# add, the core rebuilds when it is missing)
XT446_ROMS = ["xu50710-m27c160.bin", "sx518b0.ic34", "sx743b0.ic35", "xt445a0-828.ic36",
              "xt461a0-829.ic37", "xt462a0.ic39", "xt463a0.ic38"]


def flat_order(members: list[str], prefer: str | None) -> list[str]:
    """An archive's members in the order they are written flat into rom/. A merged set keeps each
    clone's own ROMs in a folder of the clone's name, and two versions can have a ROM of the same
    name (a dongle, an RTC): the files at the top (the parent's) win over the other folders', and
    the folder of the set asked for (`prefer`) over those. With a set asked for, the folders of
    MAME's other sets (the other versions' own ROMs) are left out."""
    sets = mameset.load() if prefer else {}

    def folder(m: str) -> str:
        return os.path.dirname(m.replace("\\", "/")).rsplit("/", 1)[-1]

    def rank(m: str) -> int:
        return 2 if prefer and folder(m) == prefer else 1 if not folder(m) else 0
    return sorted((m for m in members if not (folder(m) in sets and folder(m) != prefer)), key=rank)


def copy_romset(romset: str, romdir: str, prefer: str | None = None, quiet: bool = False) -> list[str]:
    """The set's files (an archive's or a folder's) copied flat into romdir: their names.
    prefer: the set wanted from a merged archive (flat_order)."""
    os.makedirs(romdir, exist_ok=True)
    names = []
    if os.path.isdir(romset):
        # a MAME rompath folder: the set's files loose (disc images and logs left out). A .bin is a ROM
        # (ddr2m's h8a01.bin, Keyboardmania's synth program) unless a .cue beside it names it or it is
        # a disc's size
        listed = sorted(os.listdir(romset))
        tracks = set()
        for n in listed:
            if n.lower().endswith(".cue"):
                with open(os.path.join(romset, n), errors="replace") as f:
                    tracks |= {m.lower() for m in re.findall(r'FILE\s+"?([^"\n]+?)"?\s+\w+\s*$', f.read(), re.M)}
        for n in listed:
            src = os.path.join(romset, n)
            low = n.lower()
            if low.endswith(".bin"):
                disc = low in tracks or os.path.getsize(src) >= 64 << 20
            else:
                disc = low.endswith(IMAGES + (".log", ".part", ".txt"))
            if os.path.isfile(src) and not disc:
                shutil.copyfile(src, os.path.join(romdir, n))
                names.append(n)
    elif romset.lower().endswith(".7z"):
        # 7-Zip sets (e.g. standalone/non-merged): the 7z tool, or bsdtar (libarchive) when 7z is missing
        # unpacked with its folders beside romdir, then written flat in flat_order (a merged set)
        tree = romdir + ".unpack"
        shutil.rmtree(tree, ignore_errors=True)
        os.makedirs(tree)
        try:
            if sz := mameset.seven_zip():
                subprocess.run([sz, "x", "-y", f"-o{tree}", romset], check=True, capture_output=True)
            elif shutil.which("bsdtar"):
                subprocess.run(["bsdtar", "-xf", romset, "-C", tree], check=True, capture_output=True)
            else:
                sys.exit(f"{romset}: a .7z set needs 7-Zip (7-zip.org; on Linux the 7zip or p7zip package) or bsdtar (libarchive)")
            found = sorted(os.path.relpath(os.path.join(base, n), tree) for base, _, fs in os.walk(tree) for n in fs)
            for m in flat_order(found, prefer):
                os.replace(os.path.join(tree, m), os.path.join(romdir, os.path.basename(m)))
                names.append(os.path.basename(m))
        finally:
            shutil.rmtree(tree, ignore_errors=True)
    else:
        with zipfile.ZipFile(romset) as z:
            for name in flat_order([n for n in z.namelist() if not n.endswith("/")], prefer):
                with open(os.path.join(romdir, os.path.basename(name)), "wb") as fh:
                    fh.write(z.read(name))
                names.append(os.path.basename(name))
    names = list(dict.fromkeys(names))
    for name in [] if quiet else names:
        print(f"rom      {name}")
    return names


def forced_game(args, core: str | None) -> dict | None:
    """The game --game names (of that core, if given), or None."""
    gid = getattr(args, "game", None)
    if not gid:
        return None
    g = next((g for g in all_games() if g["id"] == gid), None)
    if g is None:
        sys.exit(f"ERROR    --game {gid}: no games/{gid}/game.toml")
    return g if core is None or g.get("core") == core else None


def given_game(hint: dict | None, core: str) -> dict | None:
    """The game ingest_auto told from the files (a set's or a CHD's name), if of that core."""
    return hint if hint and hint.get("core") == core else None


def set_roms(args, outdir: str, set_name: str) -> set[str]:
    """The ROMs a game has in dumps/<game>/rom/: its set's, copied in, or (its disks added
    without the set) those its set gave before."""
    romdir = os.path.join(outdir, "rom")
    if not args.romset:
        return set(os.listdir(romdir)) if os.path.isdir(romdir) else set()
    names = set(copy_set_with_parents(args.romset, romdir, set_name, args.out, getattr(args, "sets_given", ())))
    check_dumps(set_name, romdir)
    return names


def lacking_roms(set_name: str | None, missing: list[str]) -> str:
    """The error for ROMs a set given doesn't hold: which, and for those MAME keeps in another
    set's archive (a clone's shared with its parent, a BIOS's, a device's: a split or merged set),
    which archive to add."""
    where: dict[str, list[tuple[str, str]]] = {}
    if set_name and set_name in mameset.load():
        for f in missing:
            if k := mameset.kept_in(set_name, f):
                where.setdefault(k[0], []).append((f, k[1]))
    said = f"the set lacks {', '.join(missing)}"
    if not where:
        return said
    sets = mameset.load()
    for o, fs in where.items():
        kind = ("the BIOS's set" if sets[o].get("bios") else "a device's set" if sets[o].get("device")
                else f"the set {set_name} is a version of")
        which = "them" if len(where) == 1 and len(fs) == len(missing) else ", ".join(m for m, _ in fs)
        there = f" (there {', '.join(t for _, t in fs)})" if any(m != t for m, t in fs) else ""
        said += f". MAME keeps {which} in {o}.zip, {kind}{there}"
    return said + (f": add {' and '.join(o + '.zip' for o in where)} together with {set_name}.zip "
                   "(or keep them in one folder)")


def disk_names(game: dict) -> list[str]:
    """The game's disks, by MAME's names (its game.toml's)."""
    cd, hdd = game.get("cd", {}), game.get("hdd", {})
    names = [n for n in (hdd.get("chd"), game.get("cf", {}).get("chd"), cd.get("chd"), cd.get("msu_chd"), cd.get("hdd_chd"), cd.get("video_chd"),
                         cd.get("install_chd"), cd.get("install2_chd")) if n]
    if game.get("core") == "python":   # Konami Python: its disk's name in game.toml, and in MAME's set
        names += [n for n in [game.get("python", {}).get("hdd")] if n]
        if game.get("mame") in mameset.load():
            names += [d[0] for d in mameset.needed_disks(game["mame"])]
            # (Python 2: the game is told by its disk's partition, so MAME's other revisions of it,
            # its clones drmnv2ja, drmnv2jb..., are its disks too)
            names += [d[0] for s in python2_clones(game["mame"]) for d in mameset.needed_disks(s)]
    return names


def python2_clones(mame: str) -> list[str]:
    """MAME's other revisions of a Konami Python 2 set (each a disk of the same game): its clones,
    or, for a clone (drmnv3ja), its parent and the parent's other clones"""
    sets = mameset.load()
    if sets.get(mame, {}).get("board") != "python2":
        return []
    parent = [s for s in mameset.chain(mame) if sets[s].get("board") == "python2" and sets[s].get("disks")][-1]
    return [s for s, m in sets.items() if s != mame and m.get("board") == "python2" and parent in mameset.chain(s)]


def has_set(out: str, gid: str) -> bool:
    """The game was added before with its MAME set: its machine.txt, and ROMs in its rom/."""
    romdir = os.path.join(out, gid, "rom")
    return os.path.exists(os.path.join(out, gid, "machine.txt")) and os.path.isdir(romdir) and bool(os.listdir(romdir))


def kept_disks(outdir: str, game: dict, given: set[str]) -> list[str]:
    """The game's disks kept in dumps/<game>/ from a run without its set (copied, moved or
    extracted there), but for those given this time."""
    out = []
    for n in disk_names(game):
        p = next((os.path.join(outdir, n + e) for e in (".chd", ".cue", ".iso", ".img")
                  if os.path.isfile(os.path.join(outdir, n + e))), None)
        if p and n not in given:
            out.append(p)
    return out


def copy_set_with_parents(romset: str, romdir: str, set_name: str, out: str | None = None,
                          given: tuple | list = ()) -> list[str]:
    """The set's files, and those of the sets MAME also looks in (its parent, its BIOS, its
    devices: the multi-session unit's, the network unit's): a split or merged set keeps its BIOS
    in sys573.zip, gq863.zip, ..., and a clone's ROMs shared with its parent in the parent's.
    Those sets are looked for beside the set, as in a MAME rompath; among the other sets given
    with it (`given`); and, for a set that is a game added before, in that game's folder under
    `out` (its set moved there by --place move, else its rom/)."""
    names = copy_romset(romset, romdir, prefer=set_name)
    if set_name not in mameset.load():
        return names
    sets = mameset.load()
    others = mameset.chain(set_name)[1:]
    for c in mameset.chain(set_name):
        others += sets[c].get("refs", [])
    here = os.path.dirname(os.path.abspath(romset))
    have = set(names)
    game_of = {g["mame"]: g["id"] for g in all_games() if g.get("mame")} if out else {}
    for o in dict.fromkeys(others):
        cands = [os.path.join(here, o + ".zip"), os.path.join(here, o + ".7z"), os.path.join(here, o)]
        cands += [g for g in given if os.path.basename(os.path.normpath(g)).lower() in (o + ".zip", o + ".7z", o)]
        if o in game_of:
            base = os.path.join(out, game_of[o])
            cands += [os.path.join(base, "set", o + ".zip"), os.path.join(base, "set", o + ".7z"),
                      os.path.join(base, "set", o), os.path.join(base, "rom")]
        for cand in cands:
            if not os.path.exists(cand) or os.path.abspath(cand) == os.path.abspath(romset) or \
                    os.path.abspath(cand) == os.path.abspath(romdir):
                continue
            beside = os.path.dirname(os.path.abspath(cand)) == here
            tmp = romdir + ".parent"
            shutil.rmtree(tmp, ignore_errors=True)
            took = []
            held = copy_romset(cand, tmp, prefer=o, quiet=not beside) if os.path.isfile(cand) or os.listdir(cand) else []
            for n in held:
                if n not in have:
                    shutil.move(os.path.join(tmp, n), os.path.join(romdir, n))
                    have.add(n)
                    names.append(n)
                    took.append(n)
            shutil.rmtree(tmp, ignore_errors=True)
            if not held:   # (a folder of the set's name holding its CHDs only: the set is elsewhere)
                continue
            if not beside and took:   # (beside the set: as MAME finds it, nothing to say)
                print(f"set      {o}: {len(took)} of its ROMs taken from {cand} ({set_name} shares them)")
            break
    # ROMs under an older MAME's file names ("803k a01.bin" is now "803k_a01.bin"): a copy under the
    # current name, found by size and CRC
    have = mameset.archive_crcs(romdir)
    by_crc = {sc: f for f, sc in have.items()}
    for f, size, crc in mameset.needed_roms(set_name):
        if f not in have and (size, crc) in by_crc:
            shutil.copyfile(os.path.join(romdir, by_crc[(size, crc)]), os.path.join(romdir, f))
            print(f"rom      {f} (the same dump as {by_crc[(size, crc)]}, by size and CRC)")
            names.append(f)
    return names


def ingest_djmain(args, hint: dict | None = None) -> int:
    """A DJ Main game: the MAME ROM set (program, sprites, tiles) and the hard disk."""
    set_name = set_name_of(args.romset) if args.romset else None
    game = forced_game(args, "djmain") or given_game(hint, "djmain") or next((g for g in all_games() if g.get("core") == "djmain" and g.get("mame") == set_name), None)
    if game is None:
        print(f"game     unknown - no DJ Main games/*/game.toml has mame = \"{set_name}\"")
        return 1
    gid = game["id"]
    print(f"game     {gid}: {game['title']} (DJ Main)")
    outdir = os.path.join(args.out, gid)
    # a clone from its parent's merged set: the clone's own ROM list, so that what it shares with
    # its parent is found by size and CRC (kept once, under the parent's name)
    set_name = game.get("mame") or set_name
    names = set_roms(args, outdir, set_name)
    roms = game["roms"]
    missing = [f for k in ("program", "sprites", "tiles") for f in roms[k] if f not in names]
    if missing:
        print(f"ERROR    {lacking_roms(set_name, missing)}")
        return 1
    machine_path = os.path.join(outdir, "machine.txt")
    machine: dict[str, str] = {}
    if os.path.exists(machine_path):
        with open(machine_path) as fh:
            machine = dict(l.rstrip("\n").split("=", 1) for l in fh if "=" in l)
    machine.update(core="djmain", family=game["family"], map=game.get("map", "j"),
                   program=",".join(roms["program"]), sprites=",".join(roms["sprites"]), tiles=",".join(roms["tiles"]))
    for k in ("ata_master_password", "ata_user_password"):   # complete MIX on (MAME init_<game>())
        if game["hdd"].get(k):
            machine[k] = game["hdd"][k]
        else:
            machine.pop(k, None)
    # the disk's geometry, as MAME's drive gets it from the CHD: seek times depend on its cylinders
    if game["hdd"].get("chs"):
        machine["hdd_chs"] = game["hdd"]["chs"]
    if args.hdd:
        machine["hdd"] = media_path(args.hdd, outdir)
    if not machine.get("hdd"):
        print(f"ERROR    no hard disk: add {game['hdd']['chd']}.chd (or its raw image)")
        return 1
    with open(machine_path, "w", newline="\n") as fh:   # \n on Windows too: dumps move between PCs
        for k in ["core", "family", "map", "program", "sprites", "tiles", "hdd", "hdd_chs", "ata_master_password", "ata_user_password"]:
            if k in machine:
                fh.write(f"{k}={machine[k]}\n")
    print(f"wrote    {os.path.relpath(machine_path, ROOT)}")
    return 0


def ingest_sys573(args, hint: dict | None = None) -> int:
    """A System 573 game: the MAME set (BIOS, cassette and I/O board chips) and the CD."""
    set_name = set_name_of(args.romset) if args.romset else None
    game = forced_game(args, "sys573") or given_game(hint, "sys573") or next((g for g in all_games() if g.get("core") == "sys573" and g.get("mame") == set_name), None)
    if game is None:
        print(f"game     unknown - no System 573 games/*/game.toml has mame = \"{set_name}\"")
        return 1
    gid = game["id"]
    print(f"game     {gid}: {game['title']} (System 573)")
    outdir = os.path.join(args.out, gid)
    # a clone from its parent's merged set (--game): the clone's own ROM list, so that what it needs
    # is found by size and CRC (a merged set keeps a dump once, under one clone's name)
    set_name = game.get("mame") or set_name
    names = set_roms(args, outdir, set_name)
    roms = game["roms"]
    keys = ("bios", "h8", "cassette_eeprom", "cassette_id", "install_eeprom", "install_id", "digital_id",
            "msu_flash", "msu_rtc")
    missing = [roms[k] for k in keys if roms.get(k) and roms[k] not in names]
    if missing:
        print(f"ERROR    {lacking_roms(set_name, missing)}")
        return 1
    machine_path = os.path.join(outdir, "machine.txt")
    machine: dict[str, str] = {}
    if os.path.exists(machine_path):
        with open(machine_path) as fh:
            machine = dict(l.rstrip("\n").split("=", 1) for l in fh if "=" in l)
    machine.update(core="sys573", family=game["family"])
    for k in keys:
        if roms.get(k):
            machine[k] = roms[k]
    if roms.get("preload"):   # chips the set has filled (an installed flash, a set timekeeper)
        machine["preload"] = ",".join(roms["preload"])
        missing = [p.split(":", 1)[1] for p in roms["preload"] if p.split(":", 1)[1] not in names]
        if missing:
            print(f"ERROR    {lacking_roms(set_name, missing)}")
            return 1
    board = game.get("board", {})
    for k in ("io_board", "cassette", "install_kind", "pccard1", "pccard2"):
        if board.get(k):
            machine[k] = board[k]
    if board.get("memory_card_reader"):
        machine["memory_card_reader"] = "1"
    if getattr(args, "cd", None):
        machine["cd"] = media_path(args.cd, outdir)
    if board.get("msu"):
        machine["msu"] = "1"
    if getattr(args, "msu_cd", None):
        machine["msu_cd"] = media_path(args.msu_cd, outdir)
    if board.get("npu"):
        machine["npu"] = "1"
    if getattr(args, "hdd_cd", None):
        machine["hdd_cd"] = media_path(args.hdd_cd, outdir)
    for k in ("install_cd", "install2_cd"):   # MAME's install discs (--cd install, install2)
        if getattr(args, k, None):
            machine[k] = media_path(getattr(args, k), outdir)
    if not machine.get("cd"):
        print(f"ERROR    no CD: add {game['cd']['chd']}.chd (or its .cue/.bin)")
        return 1
    order = ["core", "family", *keys, "preload", "io_board", "cassette", "install_kind", "pccard1", "pccard2", "memory_card_reader", "cd", "msu", "msu_cd",
             "npu", "hdd_cd", "install_cd", "install2_cd"]
    if machine.get("msu") and not machine.get("msu_cd"):
        print(f"ERROR    no multi-session unit CD: add {game['cd'].get('msu_chd')}.chd")
        return 1
    with open(machine_path, "w", newline="\n") as fh:   # \n on Windows too: dumps move between PCs
        for k in order:
            if k in machine:
                fh.write(f"{k}={machine[k]}\n")
    print(f"wrote    {os.path.relpath(machine_path, ROOT)}")
    if getattr(args, "nvram_seed", None):
        return keep_nvram_seed(args.nvram_seed, outdir)
    return 0


def keep_nvram_seed(src: str, outdir: str) -> int:
    """A MAME NVRAM folder with the game installed (flash, timekeeper, cassette, PC Cards), kept
    as dumps/<game>/nvram-seed/: the launcher copies it into the game's saves on its first start,
    so that start skips the install from CD. HIRAKU keeps NVRAM under MAME's file names."""
    files = [f for f in sorted(os.listdir(src)) if os.path.isfile(os.path.join(src, f))]
    if not files:
        print(f"ERROR    {src}: no NVRAM files")
        return 1
    dst = os.path.join(outdir, "nvram-seed")
    shutil.rmtree(dst, ignore_errors=True)
    os.makedirs(dst)
    for f in files:
        shutil.copyfile(os.path.join(src, f), os.path.join(dst, f))
    print(f"nvram    {len(files)} files from {src}: the starting saves ({os.path.relpath(dst, ROOT) if dst.startswith(ROOT) else dst})")
    return 0


def ingest_twinkle(args, hint: dict | None = None) -> int:
    """A Twinkle game (beatmania IIDX): the MAME set (BIOS, SPU program, dongle), the program
    CD on the SCSI bus, the Video CD for the external player, and the SPU board's hard disk."""
    set_name = set_name_of(args.romset) if args.romset else None
    game = forced_game(args, "twinkle") or given_game(hint, "twinkle") or next((g for g in all_games() if g.get("core") == "twinkle" and g.get("mame") == set_name), None)
    if game is None:
        print(f"game     unknown - no Twinkle games/*/game.toml has mame = \"{set_name}\"")
        return 1
    gid = game["id"]
    print(f"game     {gid}: {game['title']} (Twinkle)")
    outdir = os.path.join(args.out, gid)
    names = set_roms(args, outdir, game.get("mame") or set_name)
    roms = game["roms"]
    keys = ("bios", "spu", "dongle")
    missing = [roms[k] for k in keys if roms.get(k) and roms[k] not in names]
    if missing:
        print(f"ERROR    {lacking_roms(game.get('mame') or set_name, missing)}")
        return 1
    machine_path = os.path.join(outdir, "machine.txt")
    machine: dict[str, str] = {}
    if os.path.exists(machine_path):
        with open(machine_path) as fh:
            machine = dict(l.rstrip("\n").split("=", 1) for l in fh if "=" in l)
    machine.update(core="twinkle", family=game["family"])
    for k in keys:
        if roms.get(k):
            machine[k] = roms[k]
    board = game.get("board", {})
    machine["dongle_type"] = board["dongle"]
    machine["dvd_port"] = board["dvd_port"]
    for flag, key in (("cd", "cd"), ("video_cd", "video_cd"), ("hdd", "hdd")):
        if getattr(args, flag, None):
            machine[key] = media_path(getattr(args, flag), outdir)
    # a DVD (an image of 2048-byte sectors, not a .cue or a CD's CHD) is the player's disc from 6th style on
    v = machine.get("video_cd", "")
    if v and not v.lower().endswith(".cue") and not (v.lower().endswith(".chd") and
                                                      chd.info(v if os.path.isabs(v) else os.path.join(outdir, v)).kind == "cd"):
        machine["video_dvd"] = machine.pop("video_cd")
    # the disk's geometry (MAME's IDE disk reports it): the CHD's, else 16 heads and 63 sectors
    if getattr(args, "hdd_chs", None):
        machine["hdd_chs"] = ",".join(map(str, args.hdd_chs))
    elif machine.get("hdd") and not machine.get("hdd_chs"):
        img = os.path.join(outdir, machine["hdd"]) if not os.path.isabs(machine["hdd"]) else machine["hdd"]
        machine["hdd_chs"] = f"{os.path.getsize(img) // (16 * 63 * 512)},16,63"
    for key, what in (("cd", f"the program CD: add {game['cd']['chd']}.chd"),
                      ("video_cd" if "video_dvd" not in machine else "video_dvd",
                       f"the player's disc: add {game['cd']['video_chd']}.chd"),
                      ("hdd", f"the hard disk: add {game['hdd']['chd']}.chd")):
        if not machine.get(key):
            print(f"ERROR    no {what}")
            return 1
    order = ["core", "family", *keys, "dongle_type", "dvd_port", "cd", "video_cd", "video_dvd", "hdd", "hdd_chs"]
    with open(machine_path, "w", newline="\n") as fh:   # \n on Windows too: dumps move between PCs
        for k in order:
            if k in machine:
                fh.write(f"{k}={machine[k]}\n")
    print(f"wrote    {os.path.relpath(machine_path, ROOT)}")
    return 0


def ingest_konamigs(args, hint: dict | None = None) -> int:
    """A Konami GS game (Dance Dance Revolution Kids): the MAME set (the SH-3's boot ROM, the
    RTC's backup memory) and the CompactFlash card, a hard disk CHD (or its raw image) with the
    game's program and data, read where it is kept."""
    set_name = set_name_of(args.romset) if args.romset else None
    game = forced_game(args, "konamigs") or given_game(hint, "konamigs") or next((g for g in all_games() if g.get("core") == "konamigs" and g.get("mame") == set_name), None)
    if game is None:
        print(f"game     unknown - no Konami GS games/*/game.toml has mame = \"{set_name}\"")
        return 1
    gid = game["id"]
    print(f"game     {gid}: {game['title']} (Konami GS)")
    outdir = os.path.join(args.out, gid)
    names = set_roms(args, outdir, game.get("mame") or set_name)
    roms = game["roms"]
    keys = ("program", "rtc")
    missing = [roms[k] for k in keys if roms.get(k) and roms[k] not in names]
    if missing:
        print(f"ERROR    {lacking_roms(game.get('mame') or set_name, missing)}")
        return 1
    machine_path = os.path.join(outdir, "machine.txt")
    machine: dict[str, str] = {}
    if os.path.exists(machine_path):
        with open(machine_path) as fh:
            machine = dict(l.rstrip("\n").split("=", 1) for l in fh if "=" in l)
    machine.update(core="konamigs", family=game["family"])
    for k in keys:
        if roms.get(k):
            machine[k] = roms[k]
    if game.get("board", {}).get("dsw") is not None:   # the DIP switches' defaults (the launcher's --dip changes them)
        machine["dsw"] = f"0x{game['board']['dsw']:04x}"
    if getattr(args, "cf", None):
        machine["cf"] = media_path(args.cf, outdir)
    # the card's geometry, as MAME's drive gets it from the CHD's GDDD metadata (a raw image
    # extracted from it: the CHD's, taken before; else 16 heads and 32 sectors, as the card has)
    if getattr(args, "cf_chs", None):
        machine["cf_chs"] = ",".join(map(str, args.cf_chs))
    elif machine.get("cf") and not machine.get("cf_chs"):
        img = os.path.join(outdir, machine["cf"]) if not os.path.isabs(machine["cf"]) else machine["cf"]
        machine["cf_chs"] = f"{os.path.getsize(img) // (16 * 32 * 512)},16,32"
    if not machine.get("cf"):
        print(f"ERROR    no CompactFlash card: add {game['cf']['chd']}.chd")
        return 1
    order = ["core", "family", *keys, "dsw", "cf", "cf_chs"]
    with open(machine_path, "w", newline="\n") as fh:   # \n on Windows too: dumps move between PCs
        for k in order:
            if k in machine:
                fh.write(f"{k}={machine[k]}\n")
    print(f"wrote    {os.path.relpath(machine_path, ROOT)}")
    return 0


UNKNOWN_PROGRAM = 3   # ingest_firebeat: the disc's program is no game's (nothing written)


def ingest_firebeat(args) -> int:
    """A Firebeat game: the program disc (or a loose exe), and its other media."""
    if args.exe:
        exe_name = os.path.basename(args.exe)
        with open(args.exe, "rb") as fh:
            exe = fh.read()
    else:
        with fbexe.Disc(args.disc) as disc:
            iso = fbexe.Iso9660(disc)
            entry = fbexe.find_exe(iso)
            exe_name = entry.name
            exe = iso.read_file(entry)
            print(f"disc     {args.disc}  volume '{iso.volume_id}'  "
                  f"{2352 if disc.raw else 2048}-byte sectors")

    prog = fbexe.unpack_exe(exe)
    sha1 = hashlib.sha1(prog.image).hexdigest()
    print(f"exe      {exe_name}  {len(exe)} bytes  sha1 {hashlib.sha1(exe).hexdigest()}"
          f"{'  (ParaPara wrapper)' if prog.ppp_wrapped else ''}")
    print(f"program  {len(prog.image)} bytes @ {prog.load_addr:#010x}  entry {prog.entry:#010x}  sha1 {sha1}")

    if args.check:
        with open(args.check, "rb") as fh:
            ref = fh.read()
        if ref == prog.image:
            print(f"check    identical to {args.check}")
        else:
            diff = next((i for i in range(min(len(ref), len(prog.image))) if ref[i] != prog.image[i]), None)
            print(f"check    DIFFERS from {args.check} (sizes {len(ref)}/{len(prog.image)}, first diff {diff})")
            return 1

    game = known_games().get(sha1)
    if game is None and not getattr(args, "keep_unknown", False):
        print(f"ERROR    {unknown_program(args, sha1)}")
        return UNKNOWN_PROGRAM
    if game is None:
        print("game     unknown - no games/*/game.toml has this program sha1")
        gid = "unknown-" + sha1[:8]
    else:
        gid = game["id"]
        print(f"game     {gid}: {game['title']}")
        load = game["program"].get("load", fbexe.LOAD_ADDR)
        if load != prog.load_addr:   # an older program the BIOS puts elsewhere (Keyboardmania 1st)
            prog = fbexe.Program(prog.image, load, fbexe.branch_target(
                int.from_bytes(prog.image[-4:], "big"), load + len(prog.image) - 4), prog.ppp_wrapped)
            print(f"load     {load:#010x} (from games/{gid}/game.toml), entry {prog.entry:#010x}")
        if game["program"]["entry"] != prog.entry:
            print(f"WARNING  game.toml entry {game['program']['entry']:#x} != decoded {prog.entry:#x}")

    outdir = os.path.join(args.out, gid)
    os.makedirs(outdir, exist_ok=True)
    for k in ("disc", "hdd", "dvd", "cd2"):   # images extracted before the game was known
        if getattr(args, k, None):
            setattr(args, k, adopt(getattr(args, k), args.out, outdir))
    with open(os.path.join(outdir, "program.bin"), "wb") as fh:
        fh.write(prog.image)
    print(f"wrote    {os.path.relpath(os.path.join(outdir, 'program.bin'), ROOT)}")

    # what the runtime needs to build the machine (it reads no TOML). A re-run
    # keeps the media paths it is not given (e.g. --hdd from an earlier run).
    machine_path = os.path.join(outdir, "machine.txt")
    machine: dict[str, str] = {}
    if os.path.exists(machine_path):
        with open(machine_path) as fh:
            machine = dict(l.rstrip("\n").split("=", 1) for l in fh if "=" in l)
    board = (game or {}).get("board", {})
    spu = (game or {}).get("spu", {})
    machine["family"] = (game or {}).get("family", machine.get("family", "bm3"))
    # pop'n music's second disc is a DVD on the sound board, never a hard disk: older MAME sets
    # (0.243's) keep it as a hard disk CHD, the same sectors
    if machine["family"] == "popn" and args.hdd and not args.dvd:
        args.dvd, args.hdd = args.hdd, None
        machine.pop("spu_hdd", None)
    if board.get("dongle"):
        machine["dongle"] = board["dongle"]
    if "cabinet" in board:
        machine["cabinet"] = str(board["cabinet"])
    if args.disc:
        machine["cd_master"] = media_path(args.disc, outdir)
    if spu.get("rom"):
        machine["spu_rom"] = spu["rom"]
    if args.cd2:
        machine["cd_slave"] = media_path(args.cd2, outdir)
    if args.hdd:
        machine["spu_hdd"] = media_path(args.hdd, outdir)
    if args.dvd:
        machine["spu_dvd"] = media_path(args.dvd, outdir)
    order = ["family", "dongle", "cabinet", "cd_master", "cd_slave", "spu_rom", "spu_hdd", "spu_dvd"]
    with open(machine_path, "w", newline="\n") as fh:   # \n on Windows too: dumps move between PCs
        for k in order + sorted(set(machine) - set(order)):
            if k in machine:
                fh.write(f"{k}={machine[k]}\n")
    print(f"wrote    {os.path.relpath(machine_path, ROOT)}")

    if args.romset:   # (a merged set: the game's own files before another version's of the same name)
        copy_romset(args.romset, os.path.join(outdir, "rom"), prefer=(game or {}).get("mame"))
    # what is still missing for this game to run
    if game:
        need = [f for f in (board.get("dongle"), spu.get("rom")) if f]
        if game.get("family") == "kbm":   # the XT446's (a split set keeps them in xt446.zip)
            need += XT446_ROMS
        romdir = os.path.join(outdir, "rom")
        lacking = [f for f in need if not os.path.exists(os.path.join(romdir, f))]
        if lacking and not set(lacking) - set(XT446_ROMS):
            print(f"NEXT     the set has no XT446 synth ROMs (the keyboard's sounds): add MAME's xt446.zip or .7z "
                  f"(a split or merged set keeps them there) ({', '.join(lacking)})")
        elif lacking:
            what = "the security dongle" + (" and the XT446 synth's ROMs (the keyboard's sounds)" if game.get("family") == "kbm" else "")
            if args.romset:   # (a set was given: an older MAME's, or another version's with another dongle)
                print(f"NEXT     {os.path.basename(os.path.normpath(args.romset))} has no {', '.join(lacking)} ({what}): it is "
                      f"an older MAME's set, or another version's. Add the current MAME set too ({game.get('mame', gid)}.zip "
                      f"or .7z, MAME {mameset.load_build()}'s), on its own is fine")
            else:
                print(f"NEXT     add the MAME set too ({game.get('mame', gid)}.zip or .7z), on its own is fine: it holds {what} "
                      f"({', '.join(lacking)})")
    return 0



PY1_FILES = (   # .py1 key -> machine.txt key; the disk is linked, the rest copied to rom/
    ("HddImagePath", "hdd"), ("CfImagePath", "cf"), ("BbsRamPath", "bbsram"),
    ("IoBootRomPath", "io_bootrom"), ("IoConfigRomPath", "io_config_rom"),
    ("InternalDonglePath", "internal_dongle"), ("ExternalDonglePath", "external_dongle"),
    ("MemoryCardDonglePath", "memcard"), ("MemoryCardIdPath", "memcard_id"))
PY_KEYS = ("civ", "cks", "eks", "kek", "arcade_kelf_override_kbit", "arcade_kelf_override_kc")
# Each key file's size (bytes): a file missing or of another size and the arcade BIOS stops at its
# blue "Boot Program Error" screen (docs/PLAY-NOTES.md). Python 1 needs all six, Python 2 the first four
PY_KEY_SIZES = {"civ": 8, "cks": 96, "eks": 1024, "kek": 16, "arcade_kelf_override_kbit": 16, "arcade_kelf_override_kc": 16}


def find_near(start: str, rel: str, levels: int = 3) -> str | None:
    """rel under start or one of its parents (a collection keeps bios/ and keys/ beside the sets)."""
    d = os.path.abspath(start)
    for _ in range(levels):
        if os.path.exists(os.path.join(d, rel)):
            return os.path.join(d, rel)
        d = os.path.dirname(d)
    return None


def link_or_copy(src: str, dst: str) -> str:
    """A hard link where the filesystems allow it, else a symlink: disks are gigabytes."""
    if os.path.lexists(dst):
        os.remove(dst)
    try:
        os.link(src, dst)
        return "linked"
    except OSError:
        os.symlink(os.path.abspath(src), dst)
        return "symlinked"


def copy_disk(src: str, dst: str) -> str:
    """A hard link where the filesystems allow it, else a copy (not a symlink: the source can go)."""
    if os.path.lexists(dst):
        os.remove(dst)
    try:
        os.link(src, dst)
        return "linked"
    except OSError:
        shutil.copyfile(src, dst + ".part")
        os.replace(dst + ".part", dst)
        return "copied"


MOVED: list[tuple[str, str]] = []   # this run's moves (src, dst): a game that fails puts them back


def move_file(src: str, dst: str, undo: bool = False) -> str:
    """A file or folder moved to dst (--place move): renamed on the same drive, else copied, then
    the original removed once the copy is whole"""
    if os.path.lexists(dst):
        if os.path.exists(dst) and os.path.samefile(src, dst):
            return "have"
        shutil.rmtree(dst) if os.path.isdir(dst) and not os.path.islink(dst) else os.remove(dst)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if not undo:
        MOVED.append((src, dst))
    try:
        os.replace(src, dst)
        return "moved"
    except OSError:
        pass
    if os.path.isdir(src):
        shutil.rmtree(dst + ".part", ignore_errors=True)   # a move cut short before: its part copy
        shutil.copytree(src, dst + ".part")
        os.replace(dst + ".part", dst)
        shutil.rmtree(src)
    else:
        shutil.copyfile(src, dst + ".part")
        os.replace(dst + ".part", dst)
        os.remove(src)
    return "moved (copied to this drive, then removed)"


def undo_moves() -> None:
    """A game that couldn't be added: what this run moved goes back where it was"""
    while MOVED:
        src, dst = MOVED.pop()
        if os.path.exists(dst) and not os.path.exists(src):
            move_file(dst, src, undo=True)
            print(f"back     {os.path.basename(src)} (put back where it was: the game wasn't added)")


def place_disk(args, src: str, to: str, keep: str) -> tuple[str, str]:
    """A disk the game reads as it is, by --place: moved to `to`; left where it is (its full path in
    machine.txt); else as `keep` does (link or copy). (what machine.txt names, how)"""
    if args.place == "move":
        return os.path.basename(to), move_file(src, to)
    if args.place == "stay":
        return os.path.abspath(src), "read where it is"
    if keep == "copy":
        return os.path.basename(to), copy_disk(src, to)
    return os.path.basename(to), link_or_copy(src, to)


def move_set(args, gid: str) -> None:
    """--place move: the ROM set given (its archive or folder; not the parents or BIOS sets found
    beside it, which other games share) moved into dumps/<game>/set/ once the game is added"""
    if args.place != "move" or not args.romset or not os.path.exists(args.romset):
        return
    if os.path.abspath(args.romset) in getattr(args, "sets_later", ()):
        return   # (a merged set: a game added after this one reads it too)
    to = os.path.join(args.out, gid, "set", os.path.basename(os.path.normpath(args.romset)))
    print(f"set      {os.path.basename(to)} ({move_file(args.romset, to)} into {gid}/set/)")


PY2_FILES = (   # .py2 key -> machine.txt key; the disk is linked, the rest copied to rom/
    ("HddImagePath", "hdd"), ("HddIdPath", "hdd_id"), ("IlinkIdPath", "ilink_id"), ("NvRamPath", "nvram"),
    ("DongleBlackPath", "dongle_black"), ("DongleWhitePath", "dongle_white"))

# A Konami Python 2 game's files by the .py2's key, told by their names and sizes only (never by
# their contents): MAME's names (ps2_hdd_id, ps2_nvram, ds2430_black_<code>.bin...) and other
# dumps' (HDD_ID_<x>.bin, ILINK_ID_<x>.bin, dongle_black_<code>.bin, <x>.nvm). PCSX2 Reliquary
# reads MAME's as they are: the NVRAM whole (the iLink ID is in it, at 0x1e0: no IlinkIdPath
# needed), the dongles in either order of their two parts (MAME's: the 32-byte payload, then the
# 8-byte serial; its read_dongle_data tells them by their CRC). (key, size, words in the name,
# what the file is, its usual name)
PY2_ROLES = (
    ("HddIdPath", 128, ("hdd_id", "hddid"), "the disk's ID", "ps2_hdd_id"),
    ("NvRamPath", 1024, ("nvram", ".nvm"), "the console's NVRAM", "ps2_nvram"),
    ("DongleBlackPath", 40, ("black",), "the black dongle", "ds2430_black_<game code>.bin"),
    ("DongleWhitePath", 40, ("white",), "the white dongle", "ds2430_white_<game code>.bin"),
    ("IlinkIdPath", 8, ("ilink",), "the iLink ID", "ILINK_ID_<x>.bin"),
)
PY2_NEEDED = ("HddImagePath", "HddIdPath", "NvRamPath", "DongleBlackPath", "DongleWhitePath")
PY2_MAME_REGIONS = {"ps2_hdd_id": "HddIdPath", "ps2_nvram": "NvRamPath", "ds2430_black": "DongleBlackPath",
                    "ds2430_white": "DongleWhitePath"}


def python2_mame_names(sets) -> dict[str, str]:
    """MAME's names for a .py2's files in these sets (key -> file name, the first set's first),
    the disk's (HddImagePath) as its CHD"""
    db, names = mameset.load(), {}
    for s in sets:
        for f, region in db.get(s, {}).get("regions", {}).items():
            if region in PY2_MAME_REGIONS:
                names.setdefault(PY2_MAME_REGIONS[region], f)
        for d in mameset.needed_disks(s) if s in db else []:
            names.setdefault("HddImagePath", d[0] + ".chd")
    return names


def python2_roles(files, disks, prefer: dict[str, str]) -> tuple[dict[str, str], dict[str, list[str]]]:
    """The .py2's keys among these files (each told by its name and size) and disks: (key -> file,
    key -> the files it could be when there are several and none has the name MAME gives it)"""
    found, several = {}, {}

    def pick(key, cands):
        cands = list(dict.fromkeys(os.path.abspath(c) for c in cands))
        mine = [c for c in cands if os.path.basename(c).lower() == prefer.get(key, "").lower()]
        if mine or len(cands) == 1:
            found[key] = (mine or cands)[0]
        elif cands:
            several[key] = cands
    for key, size, words, _, _ in PY2_ROLES:
        pick(key, [f for f in files if os.path.isfile(f) and os.path.getsize(f) == size
                   and any(w in os.path.basename(f).lower() for w in words)])
    pick("HddImagePath", disks)
    return found, several


def python2_disk_game(chd: str) -> dict | None:
    """The Python 2 game whose disk this CHD is, by its last Konami game partition (as
    ingest_python2_keys tells it): a disk named otherwise than MAME names it; None for any other disk"""
    import pythonfs
    try:
        parts = apa_partitions(pythonfs.open_image(chd))
    except Exception:   # (any other CHD: a CD, a disk of another kind)
        return None
    codes = [n.rsplit(".", 1)[-1] for n in parts if n.startswith("PC.") and not n.endswith(".DOWNLOAD")]
    return next((x for x in all_games() if codes and x.get("core") == "python"
                 and x.get("python", {}).get("partition") == codes[-1]), None)


def python2_game_code(dongle: str) -> str:
    """The game's code from its black dongle's name (ds2430_black_gee02jaa.bin: GEE02JAA), or ''"""
    m = re.fullmatch(r"(?:ds2430_|dongle_)?black_(\w+)\.bin", os.path.basename(dongle), re.I)
    return m.group(1).upper() if m else ""


def python2_example(prefer: dict[str, str], name: str) -> str:
    """A .py2 for these names, its lines joined by ' | ' (for a one-line message)"""
    keys = PY2_NEEDED
    usual = {k: u for k, _, _, _, u in PY2_ROLES} | {"HddImagePath": "<disk>.chd"}
    return f"{name}.py2 holding the lines: [Game] | " + " | ".join(f"{k}={prefer.get(k, usual[k])}" for k in keys)


def python2_from_files(args, hint: dict, inputs: list[str]) -> int:
    """A Konami Python 2 game given without its .py2: the .py2's files found among MAME's set (its
    archive or folder, with its parent's and the BIOS's set beside it or given), the CHD and the
    folders given, each told by its name and size, and the game added from them as from its .py2.
    Else one ERROR naming each file missing by what it is and its name in MAME's set."""
    db = mameset.load()
    staging = os.path.join(args.out, ".py2-" + hint["id"])
    shutil.rmtree(staging, ignore_errors=True)
    archives, folders, disks = [], [], []
    for f in inputs:
        if os.path.isdir(f):
            folders.append(os.path.abspath(f))
            disks += [os.path.join(b, n) for b, _, ns in walk_links(f) for n in ns if n.lower().endswith(".chd")]
        elif f.lower().endswith(ARCHIVES) and os.path.isfile(f):
            archives.append(os.path.abspath(f))
        elif f.lower().endswith(".chd") and os.path.isfile(f):
            disks.append(f)
    for c in disks:   # a MAME rompath: the CHD in its set's folder, the set's archive (and its parent's) beside it
        here = os.path.dirname(os.path.abspath(c))
        folders.append(here)
        name = os.path.basename(here)
        if db.get(name, {}).get("board") == "python2":
            archives += [p for e in ARCHIVES if os.path.isfile(p := os.path.join(os.path.dirname(here), name + e))]
    sets = []
    try:
        named = {a: set_name_of(a) for a in archives}
        for a in sorted(named, key=lambda a: bool(db.get(named[a], {}).get("bios"))):   # (the BIOS's set last)
            name = named[a]
            if db.get(name, {}).get("board") != "python2" or name in sets:
                continue   # (not a Python 2 set, or copied in already: another's parent, its BIOS)
            copy_set_with_parents(a, staging, name, args.out, getattr(args, "sets_given", ()))
            sets += [s for s in mameset.chain(name) if s not in sets]
        files = sorted(glob.glob(os.path.join(glob.escape(staging), "*")))
        for d in dict.fromkeys(folders):
            if db.get(os.path.basename(d), {}).get("board") == "python2":
                sets.append(os.path.basename(d))
            files += [os.path.join(d, n) for n in sorted(os.listdir(d)) if os.path.isfile(os.path.join(d, n))]
        prefer = python2_mame_names(sets + [hint.get("mame", "")] + python2_clones(hint.get("mame", "")))
        found, several = python2_roles(files, disks, prefer)
        # the BIOS, when the set (a non-merged one) or the BIOS's set kpython2 holds it: kept for every game
        bios = [f for f in files if os.path.basename(f).lower().startswith(PY2_BIOS) and f.lower().endswith(".bin")
                and os.path.getsize(f) == 4 << 20]
        if bios and "HddImagePath" in found:
            to = os.path.join(args.out, PY_STORE, "bios", os.path.basename(bios[0]))
            if not os.path.exists(to):
                os.makedirs(os.path.dirname(to), exist_ok=True)
                shutil.copy2(bios[0], to)
                print(f"KEPT     the BIOS for the Konami Python games: {os.path.basename(bios[0])}")
        missing = [k for k in PY2_NEEDED if k not in found and k not in several]
        if missing or several:
            what = {k: w for k, _, _, w, _ in PY2_ROLES} | {"HddImagePath": "the hard disk (its CHD)"}
            size = {k: s for k, s, _, _, _ in PY2_ROLES}
            usual = {k: u for k, _, _, _, u in PY2_ROLES} | {"HddImagePath": "<disk>.chd"}
            said = [f"{what[k]} ({prefer.get(k, usual[k])}{f', {size[k]} bytes' if k in size else ''})" for k in missing]
            said += [f"{what[k]}: one of {', '.join(os.path.basename(f) for f in fs)}, not told apart (give the "
                     "game's own only)" for k, fs in several.items()]
            mame = hint.get("mame") or hint["id"]
            disk = prefer.get("HddImagePath", "its CHD")
            print(f"ERROR    {hint['title']} ({hint['id']}) is a Konami Python 2 game. HIRAKU adds it from MAME's set and its "
                  f"hard disk CHD given together, or from its .py2 file. Missing: {'; '.join(said)}. Give the set {mame}.zip "
                  f"with the CHD {disk} (and kpython2.zip, the BIOS's set) at once; or write the {python2_example(prefer, mame)} "
                  "(one per line, the files beside it: docs/PYTHON.md, \"Making the .py2 file by hand\")")
            return 1
        print(f"found    the files of {hint['title']}'s .py2 among those given: the game is added from them, no .py2 needed")
        for k in PY2_NEEDED + ("IlinkIdPath",):
            if k in found:
                print(f"py2      {k}={os.path.basename(found[k])}")
        g = dict(found, GameId=python2_game_code(found["DongleBlackPath"]))
        return ingest_python2_keys(args, g, os.path.dirname(os.path.abspath(found["HddImagePath"])))
    finally:
        shutil.rmtree(staging, ignore_errors=True)


def write_py2(folder: str) -> int:
    """--write-py2 FOLDER: a Konami Python 2 game's .py2 written beside its files (each told by its
    name and size, PY2_ROLES), and what was found or is missing said; an existing .py2 is kept"""
    folder = os.path.abspath(folder)
    if not os.path.isdir(folder):
        print(f"ERROR    {folder}: not a folder")
        return 1
    db = mameset.load()
    files = [os.path.join(folder, n) for n in sorted(os.listdir(folder)) if os.path.isfile(os.path.join(folder, n))]
    disks = [f for f in files if f.lower().endswith((".chd", ".img", ".raw"))]
    stems = {os.path.splitext(os.path.basename(f))[0] for f in disks}
    name = os.path.basename(folder)
    if db.get(name, {}).get("board") != "python2":
        name = next((s for s, m in db.items() if m.get("board") == "python2"
                     and any(d[0] in stems for d in m.get("disks", []))), name)
    found, several = python2_roles(files, disks, python2_mame_names([name]))
    what = {k: w for k, _, _, w, _ in PY2_ROLES} | {"HddImagePath": "the hard disk (CHD or image)"}
    for k in PY2_NEEDED + ("IlinkIdPath",):
        if k in found:
            print(f"found    {k}={os.path.basename(found[k])} ({what[k]})")
        elif k in several:
            print(f"ERROR    {what[k]}: several files could be it ({', '.join(os.path.basename(f) for f in several[k])}): "
                  "keep the game's own in the folder only")
        elif k == "IlinkIdPath" and "NvRamPath" in found:
            print(f"note     no {what[k]} file: not needed, the NVRAM holds it")
        else:
            print(f"missing  {k} ({what[k]})")
    if several or "HddImagePath" not in found or "HddIdPath" not in found:
        print("ERROR    no .py2 written: it needs the hard disk and the disk's ID at least")
        return 1
    py2 = os.path.join(folder, name + ".py2")
    if os.path.exists(py2):
        print(f"ERROR    {py2} is there already: not written over (move it away to have it written again)")
        return 1
    lines = ["[Game]"] + ([f"GameId={code}"] if (code := python2_game_code(found.get("DongleBlackPath", ""))) else [])
    lines += [f"{k}={os.path.basename(found[k])}" for k in PY2_NEEDED + ("IlinkIdPath",) if k in found]
    with open(py2, "w", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")
    print(f"wrote    {py2}")
    if "NvRamPath" not in found:
        print("note     without the NVRAM the BIOS stops at its first-time language setup (docs/PYTHON.md)")
    print("NEXT     add the game from it: drop the .py2 or this folder on HIRAKU's window, with the BIOS and the keys folder")
    return 0


def apa_partitions(img) -> list[str]:
    """The names in a PS2 hard disk's APA partition chain (each header: 'APA\\0' at 4, next at 8, id at 16)."""
    names, sector = [], 0
    for _ in range(4096):
        h = img.read(sector * 512, 512)
        if h[4:8] != b"APA\0":
            break
        names.append(h[16:48].split(b"\0")[0].decode("ascii", "replace"))
        sector = struct.unpack_from("<I", h, 8)[0]
        if sector == 0:
            break
    return names


def read_descriptor(path: str) -> dict | None:
    """A Konami Python descriptor's [Game] section (.py1, .py2: PCSX2 Reliquary's format, a small text
    file of "Key=value" lines under a "[Game]" line). None, with what is wrong with it said as ERROR
    lines (the launcher shows those): which line can't be read, and what the file should look like."""
    import configparser
    import locale
    ext = os.path.splitext(path)[1].lower() or ".py2"
    looks = (f'a {ext} is a small text file: a line "[Game]", then lines like "HddImagePath=folder/disk.chd" '
             + ('(docs/PYTHON.md, "Making the .py2 file by hand"); ' if ext == ".py2" else '(docs/PLAY.md, "Konami Python"); ')
             + 'the files it names are looked for from its own folder')
    try:
        raw = open(path, "rb").read()
    except OSError as e:
        print(f"ERROR    {path}: {e.strerror or e}")
        return None
    # as a text editor may have saved it: UTF-8 (with a mark or not), UTF-16 with its mark, or the system's own
    text = None
    for enc in (("utf-16",) if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else ("utf-8-sig", locale.getpreferredencoding(False))):
        try:
            text = raw.decode(enc)
            break
        except (UnicodeDecodeError, LookupError):
            pass
    if text is None or "\0" in text:
        print(f"ERROR    {path}: not a text file")
        print(f"ERROR    {looks}")
        return None
    ini = configparser.ConfigParser(interpolation=None, strict=False, comment_prefixes=(";", "#"))
    ini.optionxform = str
    try:
        ini.read_string(text, source=path)
    except configparser.MissingSectionHeaderError as e:
        print(f'ERROR    {path}: line {e.lineno} comes before any "[Game]" line: {e.line.strip()[:60]!r}')
        print(f"ERROR    {looks}")
        return None
    except configparser.ParsingError as e:
        for n, line in e.errors[:5]:   # (each as repr(line): the text as it is)
            shown = line[1:-1] if len(line) > 1 and line[0] == line[-1] and line[0] in "'\"" else line
            shown = shown.removesuffix("\\n").removesuffix("\\r").strip()
            print(f'ERROR    {path}: line {n} is not "Key=value": {shown[:60]!r}')
        if len(e.errors) > 5:
            print(f"ERROR    ... and {len(e.errors) - 5} more lines like these")
        print(f"ERROR    {looks}")
        return None
    except configparser.Error as e:
        print(f"ERROR    {path}: {str(e).splitlines()[0]}")
        print(f"ERROR    {looks}")
        return None
    if "Game" not in ini:
        print(f'ERROR    {path}: no "[Game]" line')
        print(f"ERROR    {looks}")
        return None
    return dict(ini["Game"])


def ingest_python2(args, py2: str) -> int:
    """A Konami Python 2 game, from its .py2 descriptor (PCSX2 Reliquary's format). The disk is
    an ordinary PS2 hard disk; the game is its last Konami game partition (PC.KNAC_<...>.<code>,
    not DOWNLOAD: an update keeps the older game's), matched to games/*/game.toml's partition."""
    PY_TRIED.add(os.path.abspath(py2))
    g = read_descriptor(py2)
    if g is None:
        return 1
    return ingest_python2_keys(args, g, os.path.dirname(os.path.abspath(py2)))


def ingest_python2_keys(args, g: dict, base: str) -> int:
    """A Konami Python 2 game from a .py2's keys (paths relative to base): a .py2 read, or the
    keys found among MAME's set and CHD (python2_from_files)"""
    import pythonfs
    files = {}
    for key, name in PY2_FILES:
        v = g.get(key, "").strip()
        if v:
            files[name] = os.path.normpath(v if os.path.isabs(v) else os.path.join(base, v))
            if not os.path.exists(files[name]):
                print(f"ERROR    {key} = {v}: no such file (looked for {files[name]}: a name in a .py2 is from the .py2's own folder)")
                return 1
    if "hdd" not in files or "hdd_id" not in files:
        print("ERROR    the .py2 names no disk or no HDD ID (HddImagePath, HddIdPath)")
        return 1
    try:
        parts = apa_partitions(pythonfs.open_image(files["hdd"]))
    except OSError as e:
        print(f"ERROR    reading {files['hdd']}: {e}")
        return 1
    games = [n.rsplit(".", 1)[-1] for n in parts if n.startswith("PC.") and not n.endswith(".DOWNLOAD")]
    if not games:
        print(f"ERROR    {files['hdd']}: no Konami game partition (partitions: {', '.join(parts) or 'none'})")
        return 1
    code = games[-1]
    game = next((x for x in all_games() if x.get("core") == "python"
                 and x.get("python", {}).get("partition") == code), None)
    if game is None:
        print(f"game     unknown - no Python games/*/game.toml has partition = \"{code}\"")
        return 1
    gid = game["id"]
    print(f"game     {gid}: {game['title']} (Konami Python 2, partition {code})")
    PY_ADDED.add(gid)
    outdir = os.path.join(args.out, gid)
    for sub in ("rom", "bios", "keys"):
        os.makedirs(os.path.join(outdir, sub), exist_ok=True)
    machine = {"core": "python", "board": "python2", "family": game["family"], "name": g.get("Name", game["title"]),
               "game_id": g.get("GameId", ""),
               "input_type": g.get("InputType", str(game.get("python", {}).get("input_type", 0)))}
    if game.get("python", {}).get("card_unit"):   # V3's IC card readers (runtime/python/acioicca.h)
        machine["card_unit"] = game["python"]["card_unit"]
    for name, src in files.items():
        if name == "hdd":
            machine[name], how = place_disk(args, src, os.path.join(outdir, os.path.basename(src)), "link")
            print(f"disk     {os.path.basename(src)} ({how})")
        else:
            shutil.copy2(src, os.path.join(outdir, "rom", os.path.basename(src)))
            machine[name] = "rom/" + os.path.basename(src)
    if "nvram" not in machine:
        print("note     no NvRamPath: the BIOS will stop at its first-time language setup (docs/PYTHON.md)")
    order = ["core", "board", "family", "name", "game_id", "input_type", "card_unit", "hdd", "hdd_id", "ilink_id", "nvram",
             "dongle_black", "dongle_white", "bios", "keys"]
    return finish_python(args, base, outdir, machine, order, 2)


def ingest_python(args, py1: str) -> int:
    """A Konami Python 1 game, from its .py1 descriptor (PCSX2 Reliquary's format)."""
    PY_TRIED.add(os.path.abspath(py1))
    g = read_descriptor(py1)
    if g is None:
        return 1
    return ingest_python1(args, g, os.path.dirname(os.path.abspath(py1)))


# A Konami Python 1 set's files by name (MAME's and Reliquary's collection's), for a set's
# folder given without its .py1
PY1_NAMES = (("BbsRamPath", "m48t58y.u48"), ("IoBootRomPath", "b22a01.u42"), ("IoConfigRomPath", "*.crom"),
             ("InternalDonglePath", "ds2430.u3"), ("ExternalDonglePath", "ds2430_*.u3"),
             ("MemoryCardDonglePath", "*.ps2"), ("MemoryCardIdPath", "*.id"))


def python1_folder(folder: str) -> dict | None:
    """A Konami Python 1 set's folder without its .py1 (copied without it, or MAME's): the .py1's
    keys from the files' names, when a disk in it is one games/*/game.toml names ([python] hdd).
    The game id is the external dongle's (ds2430_black_gce12jab.u3: GCE12JAB), as the .py1s have it."""
    disks = {x["python"]["hdd"]: x for x in all_games() if x.get("core") == "python" and x.get("python", {}).get("hdd")}
    disk = next((c for c in sorted(glob.glob(os.path.join(folder, "*.chd")))
                 if os.path.splitext(os.path.basename(c))[0] in disks), None)
    if disk is None:
        return None
    game = disks[os.path.splitext(os.path.basename(disk))[0]]
    g = {"Name": game["title"], "HddImagePath": disk}
    for key, pattern in PY1_NAMES:
        found = sorted(glob.glob(os.path.join(folder, pattern)))
        if found:
            g[key] = found[0]
    dongle = os.path.basename(g.get("ExternalDonglePath", ""))
    if dongle.startswith("ds2430_black_"):
        g["GameId"] = os.path.splitext(dongle)[0][len("ds2430_black_"):].upper()
    return g


def python_support(args, base: str, what: str, has: str) -> str | None:
    """The arcade BIOS's or the MagicGate keys' folder (what: bios, keys; has: a file in it): given
    (--bios, --keys, or a folder of that name dropped with the game), near the set (a collection
    keeps them beside its sets), or an already added Python game's copy (dumps/*/bios, keys)."""
    for d in (getattr(args, what), find_near(base, what)) + tuple(sorted(glob.glob(os.path.join(args.out, "*", what)))):
        if d and os.path.exists(os.path.join(d, has)):
            return d
    return None


def key_problems(folder: str | None, need) -> list[str]:
    """What is wrong with a keys folder for a game needing the key files `need` (PY_KEYS' names):
    each file missing or of the wrong size, said plainly; [] when all are there"""
    out = []
    for k in need:
        f = os.path.join(folder, k + ".bin") if folder else ""
        if not f or not os.path.isfile(f):
            out.append(f"{k}.bin is missing")
        elif os.path.getsize(f) != PY_KEY_SIZES[k]:
            out.append(f"{k}.bin is {os.path.getsize(f)} bytes, not {PY_KEY_SIZES[k]}")
    return out


def python_keys(args, base: str, board: int) -> tuple[str | None, list[str]]:
    """The MagicGate keys' folder for a game (python_support's places, in its order): the first
    with every file the board needs, each of its size (Python 1 six, Python 2 four). Without one,
    (the folder closest to it, what is wrong there), or (None, every file) when no folder has any"""
    need = PY_KEYS if board == 1 else PY_KEYS[:4]
    places = [args.keys, find_near(base, "keys")] + sorted(glob.glob(os.path.join(args.out, "*", "keys")))
    if board == 2:   # Python 2 sets beside a Python 1 collection: its keys
        places.append(find_near(os.path.join(base, "..", "konami-python-1-collection"), "keys"))
    best = (None, key_problems(None, need))
    for d in places:
        if not d or not os.path.isdir(d):
            continue
        wrong = key_problems(d, need)
        if not wrong:
            return d, []
        if len(wrong) < len(best[1]):
            best = (d, wrong)
    return best


# What a Python 1 game cannot start without, besides its disk: the memory-card dongle (the arcade
# BIOS boots the game from it, and stops at "Boot Program Error / Dongle Card Does Not Exist"
# without it), and what its game.toml lists ([python] needs: a game that stops at "Security Error
# ... Unable to locate security plug" without its black dongle). Tried with Dancing Stage Fusion,
# one file left out a run (2026-12-23): it starts without the board's boot ROM and config ROM, the
# card's ID and the backup RAM (the emulator makes them up; the game says its backup memory was
# initialised).
PY1_NEEDED = {"memcard": "the memory-card dongle (kn00002.ps2; a .py1's MemoryCardDonglePath)",
              "external_dongle": "its security plug, the black dongle (ds2430_black_<code>.u3; ExternalDonglePath)",
              "internal_dongle": "the white dongle (ds2430.u3; InternalDonglePath)"}


def python1_lacking(game: dict, files: dict) -> list[str]:
    """What a Python 1 game needs and these files (machine.txt key -> path) lack, each said plainly"""
    need = ["memcard"] + [k for k in game.get("python", {}).get("needs", []) if k != "memcard"]
    return [PY1_NEEDED.get(k, k) for k in need if k not in files]


def ingest_python1(args, g: dict, base: str) -> int:
    """A Konami Python 1 game from its .py1's keys (paths relative to base)."""
    import pythonfs
    files = {}
    for key, name in PY1_FILES:
        v = g.get(key, "").strip()
        if v:
            files[name] = os.path.normpath(v if os.path.isabs(v) else os.path.join(base, v))
            if not os.path.exists(files[name]):
                print(f"ERROR    {key} = {v}: no such file")
                return 1
    disk = files.get("hdd") or files.get("cf")
    if not disk:
        print("ERROR    the .py1 names no disk (HddImagePath / CfImagePath)")
        return 1
    try:
        img = pythonfs.open_image(disk)
        off, size, _ = pythonfs.records(img)["C"]
        ee_sha1 = hashlib.sha1(pythonfs.lz_decode(img.read(off, size))).hexdigest()
    except (OSError, ValueError) as e:   # (ValueError: no Konami boot header on it)
        print(f"ERROR    reading {disk}: {e}")
        return 1
    game = next((x for x in all_games() if x.get("core") == "python"
                 and x.get("python", {}).get("ee_sha1") == ee_sha1), None)
    if game is None:
        print(f"game     unknown - no Python games/*/game.toml has ee_sha1 = \"{ee_sha1}\"")
        return 1
    gid = game["id"]
    print(f"game     {gid}: {game['title']} (Konami Python, EE program {ee_sha1[:12]})")
    if lacking := python1_lacking(game, files):
        print(f"ERROR    {game['title']} ({gid}) cannot start without {' and '.join(lacking)}: put "
              f"{'it' if len(lacking) == 1 else 'them'} in the set's folder and add the game again")
        return 1
    PY_ADDED.add(gid)
    outdir = os.path.join(args.out, gid)
    for sub in ("rom", "bios", "keys"):
        os.makedirs(os.path.join(outdir, sub), exist_ok=True)
    machine = {"core": "python", "family": game["family"], "name": g.get("Name", game["title"]),
               "io_mode": g.get("IoMode", game.get("python", {}).get("io_mode", "JVS")).upper(),
               "game_id": g.get("GameId", "")}
    for name, src in files.items():
        if name in ("hdd", "cf"):
            to = os.path.join(outdir, os.path.basename(src))
            if not args.place and args.copy_chd and os.path.isfile(to) and not os.path.islink(to) and os.path.getsize(to) == os.path.getsize(src):
                machine[name], how = os.path.basename(src), "have"
            else:   # --copy-chd, the launcher's: the files given (a USB stick) can go afterwards
                machine[name], how = place_disk(args, src, to, "copy" if args.copy_chd else "link")
            print(f"disk     {os.path.basename(src)} ({how})")
        else:
            shutil.copy2(src, os.path.join(outdir, "rom", os.path.basename(src)))
            machine[name] = "rom/" + os.path.basename(src)
    order = ["core", "family", "name", "io_mode", "game_id", "hdd", "cf", "bbsram", "io_bootrom", "io_config_rom",
             "internal_dongle", "external_dongle", "memcard", "memcard_id", "bios", "keys"]
    return finish_python(args, base, outdir, machine, order, 1)


# The arcade BIOS and the MagicGate keys, which HIRAKU can't ship. Dropped on the launcher (loose,
# or in a folder) they are kept in dumps/_python/ for every Konami Python game; a game added
# without them waits in dumps/<game>/machine.pending (its files are in, its machine.txt not
# written) and is finished when they come, from what is already in dumps/, so the game's own
# files needn't be there any more.
PY_STORE = "_python"
PY1_BIOS = "COH-H31000.BIN"       # the Python 1 arcade BIOS, with its .NVM and .MEC
PY2_BIOS = "ps2-0190j"            # the retail BIOS Python 2 boots: ps2-0190j-20030822.bin (SCPH-50000, v1.90 Japan)


def python_support_kind(path: str) -> str | None:
    """bios or keys, for a file HIRAKU keeps for the Python games (by its name)"""
    n = os.path.basename(path).lower()
    if n.startswith(PY1_BIOS.lower()[:-4] + ".") or (n.startswith(PY2_BIOS) and n.endswith(".bin")):
        return "bios"
    if n.endswith(".bin") and n[:-4] in PY_KEYS:
        return "keys"
    return None


def keep_python_support(args, inputs: list[str]) -> list[str]:
    """The BIOS and key files among the inputs (loose, or a folder of only them, or a folder named
    bios/ or keys/ holding them) copied into dumps/_python/bios, keys; the rest returned"""
    rest, kept = [], {"bios": [], "keys": []}
    for f in inputs:
        files = [f] if os.path.isfile(f) else sorted(glob.glob(os.path.join(f, "*"))) if os.path.isdir(f) else []
        files = [x for x in files if os.path.isfile(x) and not x.lower().endswith(".txt")]
        kinds = [python_support_kind(x) for x in files]
        named = os.path.isdir(f) and os.path.basename(os.path.normpath(f)).lower() in ("bios", "keys")
        if not files or not (all(kinds) or (named and any(kinds))):
            rest.append(f)
            continue
        for x, k in zip(files, kinds):
            if not k:
                continue
            name = os.path.basename(x).lower()[:-4]
            if k == "keys" and os.path.getsize(x) != PY_KEY_SIZES[name]:   # (not over a good one kept before)
                print(f"ERROR    {os.path.basename(x)} is {os.path.getsize(x)} bytes, not {PY_KEY_SIZES[name]}: "
                      "not a MagicGate key file as the arcade BIOS needs it, not kept")
                args.keys_refused = True
                continue
            to = os.path.join(args.out, PY_STORE, k, os.path.basename(x))
            os.makedirs(os.path.dirname(to), exist_ok=True)
            if not (os.path.exists(to) and os.path.samefile(x, to)):
                shutil.copy2(x, to)
            kept[k].append(os.path.basename(x))
    for k, names in kept.items():
        if names:
            print(f"KEPT     {'the BIOS' if k == 'bios' else 'the MagicGate keys'} for the Konami Python games: {', '.join(names)}")
    return rest


def python_bios(args, base: str, board: int) -> list[str]:
    """The BIOS files to copy: Python 1's COH-H31000.BIN with its .NVM and .MEC, Python 2's
    ps2-0190j*.bin; [] when they aren't anywhere HIRAKU looks"""
    if board == 2:
        for d in (args.bios, find_near(base, "bios"), os.path.join(args.out, PY_STORE, "bios")):
            found = sorted(glob.glob(os.path.join(d, PY2_BIOS + "*.bin"))) if d else []
            if found:
                return found[:1]
        return []
    bios = python_support(args, base, "bios", PY1_BIOS)
    bios_bin = sorted(glob.glob(os.path.join(bios, "*.BIN")) + glob.glob(os.path.join(bios, "*.bin"))) if bios else []
    if not bios_bin:
        return []
    stem = os.path.splitext(bios_bin[0])[0]
    return [bios_bin[0]] + [f for f in sorted(glob.glob(stem + ".*")) if f != bios_bin[0] and not f.lower().endswith(".txt")]


def finish_python(args, base: str, outdir: str, machine: dict, order: list[str], board: int) -> int:
    """A Python game's BIOS and keys copied into dumps/<game>/ and its machine.txt written; without
    them, machine.pending (finished by complete_pending when they are dropped)"""
    import json
    bios = python_bios(args, base, board)
    need = PY_KEYS if board == 1 else PY_KEYS[:4]
    keys, wrong = python_keys(args, base, board)
    if not bios or wrong:
        with open(os.path.join(outdir, "machine.pending"), "w", newline="\n") as fh:
            json.dump({"machine": machine, "order": order, "board": board}, fh)
        what = []
        if not bios:
            what.append("the arcade BIOS (COH-H31000.BIN with its .NVM and .MEC)" if board == 1 else
                        "the BIOS ps2-0190j-20030822.bin (the SCPH-50000's v1.90)")
        if wrong and not keys:
            what.append("the MagicGate key files " + ", ".join(k + ".bin" for k in need))
        elif wrong:   # a keys folder with some of them: the BIOS would stop at "Boot Program Error"
            what.append(f"all {len(need)} MagicGate key files (the keys folder {keys}: {'; '.join(wrong)})")
        print(f"ERROR    {machine.get('name', os.path.basename(outdir))} needs {' and '.join(what)}: drop them on "
              "HIRAKU's window (the files, or their folder) and the game is added")
        return 1
    for f in bios:
        to = os.path.join(outdir, "bios", os.path.basename(f))
        if not (os.path.exists(to) and os.path.samefile(f, to)):
            shutil.copy2(f, to)
    machine["bios"] = "bios/" + os.path.basename(bios[0])
    for k in need:
        f, to = os.path.join(keys, k + ".bin"), os.path.join(outdir, "keys", k + ".bin")
        if not (os.path.exists(to) and os.path.samefile(f, to)):   # a game added again: its own copy
            shutil.copy2(f, to)
    machine["keys"] = "keys"
    print(f"bios     {os.path.basename(bios[0])}, keys copied (dumps/ is gitignored: they stay out of the repo)")
    machine_path = os.path.join(outdir, "machine.txt")
    with open(machine_path, "w", newline="\n") as fh:   # \n on Windows too: dumps move between PCs
        for k in order:
            if machine.get(k):
                fh.write(f"{k}={machine[k]}\n")
    pending = os.path.join(outdir, "machine.pending")
    if os.path.exists(pending):
        os.remove(pending)
    print(f"wrote    {os.path.relpath(machine_path, ROOT)}")
    return 0


def complete_pending(args) -> int:
    """The Python games waiting for their BIOS or keys (machine.pending), finished with what is
    kept now; 0 when all could be"""
    import json
    rc = 0
    for pending in sorted(glob.glob(os.path.join(args.out, "*", "machine.pending"))):
        outdir = os.path.dirname(pending)
        with open(pending, encoding="utf-8") as fh:
            p = json.load(fh)
        print(f"game     {os.path.basename(outdir)}: {p['machine'].get('name', '')} (waiting for its BIOS or keys)")
        rc |= finish_python(args, outdir, outdir, p["machine"], p["order"], p["board"])
    return rc


def media_path(path: str, outdir: str) -> str:
    """A path for machine.txt: relative to dumps/<game>/ when the file is in it."""
    full = os.path.abspath(path)
    base = os.path.abspath(outdir) + os.sep
    return full[len(base):] if full.startswith(base) else full


INCOMING = ".incoming"


def adopt(path: str, out: str, outdir: str) -> str:
    """Move an image extracted into dumps/.incoming/ (game not yet known) to the
    game's folder; a .cue moves with the files it names."""
    inc = os.path.join(os.path.abspath(out), INCOMING) + os.sep
    full = os.path.abspath(path)
    if not full.startswith(inc):
        return path
    moved = os.path.join(outdir, os.path.basename(full))
    if full.lower().endswith(".cue"):
        for f in fbexe_cue_files(full):
            src = os.path.join(os.path.dirname(full), f)
            if os.path.exists(src):
                os.replace(src, os.path.join(outdir, f))
    os.replace(full, moved)
    return moved


def fbexe_cue_files(cue: str) -> list[str]:
    files = []
    with open(cue, errors="replace") as fh:
        for line in fh:
            t = line.strip()
            if t.upper().startswith("FILE "):
                rest = t[5:]
                files.append(rest[1:rest.index('"', 1)] if rest.startswith('"') else rest.split()[0])
    return files


ARCHIVES = (".zip", ".7z")
IMAGES = (".chd", ".cue", ".iso", ".img", ".bin", ".raw")


def disk_name(c: str) -> str:
    """A CHD's disk name as MAME has it: from its header's SHA-1 when MAME knows the disk (a
    renamed file is still told), else the file's name. Says so when the file's name is one of
    MAME's disks but its contents aren't (an older dump)."""
    stem = os.path.splitext(os.path.basename(c))[0]
    try:
        sha1 = mameset.chd_sha1(c)
    except OSError:
        return stem
    owners = mameset.disk_owner(sha1) if sha1 else []
    names = {d for _, d in owners}
    if names and stem not in names:
        name = sorted(names)[0]
        print(f"disk     {os.path.basename(c)} is MAME's {name} (told by its SHA-1)")
        return name
    if not names and any(stem == d[0] for m in mameset.load().values() for d in m.get("disks", [])):
        print(f"note     {os.path.basename(c)}: another dump than MAME {mameset.load_build()}'s {stem} "
              f"(SHA-1 {sha1}); it may still work")
    return stem


def walk_links(top: str):
    """os.walk following links (a dump's folders are often links to another disk), each folder once.
    Not followed: a link to a folder above the one walked or already walked (a loop), and a Wine
    prefix's dosdevices (its z: is the whole disk, the others whole disks too)."""
    root = os.path.realpath(top)
    seen = {root}
    for base, dirs, names in os.walk(top, followlinks=True):
        keep = []
        for d in dirs:
            real = os.path.realpath(os.path.join(base, d))
            above = root.startswith(real.rstrip(os.sep) + os.sep)
            prefix = d == "dosdevices" and (os.path.exists(os.path.join(base, "system.reg")) or os.path.isdir(os.path.join(base, "drive_c")))
            if real in seen or above or prefix:
                continue
            seen.add(real)
            keep.append(d)
        dirs[:] = keep
        yield base, dirs, names


def gather(paths: list[str], set_names: set[str]) -> list[str]:
    """The files to look at: folders expanded (a folder named after a MAME set is that
    set, as in a MAME rompath); a .bin a .cue names left to the .cue."""
    files = []
    for p in paths:
        if os.path.isdir(p) and os.path.basename(os.path.normpath(p)) in set_names:
            names = sorted(os.listdir(p))
            if any(not n.lower().endswith(IMAGES + (".log", ".part", ".txt")) for n in names):
                files.append(os.path.normpath(p))   # loose ROM files: the set itself
            files += [os.path.join(p, n) for n in names if n.lower().endswith(IMAGES)]
        elif os.path.isdir(p):
            for base, _, names in walk_links(p):
                files += [os.path.join(base, n) for n in sorted(names)]
        else:
            files.append(p)
    files = [f for f in files if f.lower().endswith(ARCHIVES + IMAGES) or os.path.isdir(f)]
    named = set()
    for f in files:
        if f.lower().endswith(".cue"):
            named |= {os.path.abspath(os.path.join(os.path.dirname(f), n)) for n in fbexe_cue_files(f)}
    return [f for f in files if os.path.abspath(f) not in named]


def merged_games(path: str, name: str, known: set[str]) -> list[str]:
    """The other games a merged set's archive holds: MAME's merged form keeps a parent's ROMs and
    each clone's own in one archive under the parent's name. The clones of `name` that are games
    of HIRAKU's and have all their own ROMs in it (by size and CRC), when `name`'s own are there
    too; none for any other archive."""
    sets = mameset.load()
    if name not in sets:
        return []
    try:
        have = set(mameset.archive_crcs(path).values())
    except (OSError, ValueError, zipfile.BadZipFile):
        return []
    whole = lambda n: bool(mameset.own_roms(n)) and all((s, c) in have for _, s, c in mameset.own_roms(n))
    if not whole(name):
        return []
    return [n for n in sorted(known) if n in sets and name in mameset.chain(n)[1:] and whole(n)]


def split_by_game(inputs: list[str]) -> list[tuple[str | None, list[str]]]:
    """Several games' files given at once (a drop of many sets, or a whole rompath), one list per
    game: a set's archive or folder by its name, a CHD by the sets MAME has its disk in or by its
    folder. Sets that are no game of HIRAKU's (a BIOS, a parent) go with every game; what names no
    game (a renamed image, a disc) makes a list of its own, told by its contents. One game (or
    none named): the inputs as they are.

    With each list, the game to add it as when the files' names don't say (else None): a merged
    set's archive is its parent's by name, and each clone's whose own ROMs it holds; of those,
    the ones with a disk among the files are added (all of them when no disk is given)."""
    by_set = {g["mame"]: g["id"] for g in all_games() if g.get("mame")}
    known = set(by_set)
    files = gather(inputs, known)
    keyed, support, loose, chds = {}, [], [], []
    merged = {}   # a merged archive -> the games it holds (its own name's first)
    for f in files:
        if f.lower().endswith(ARCHIVES) or os.path.isdir(f):
            base = os.path.basename(os.path.normpath(f))
            name = base if os.path.isdir(f) else base.rsplit(".", 1)[0]
            try:   # (an older MAME's name: told by its ROMs, as set_name_of does)
                name = mameset.current_name(name, f) or name
            except (OSError, ValueError, zipfile.BadZipFile):
                pass
            more = merged_games(f, name, known)
            if name in known:
                keyed.setdefault(name, []).append(f)
            elif not more:
                support.append(f)
            if more:
                merged[f] = ([name] if name in known else []) + more
                for n in more:
                    keyed.setdefault(n, []).append(f)
        elif f.lower().endswith(".chd"):
            chds.append(f)
        else:
            loose.append(f)
    disked = set()   # the games with a disk of their own among the files
    for c in chds:
        folder = os.path.basename(os.path.dirname(os.path.abspath(c)))
        try:
            sha1 = mameset.chd_sha1(c)
        except OSError:
            sha1 = None
        owners = [s for s, _ in mameset.disk_owner(sha1)] if sha1 else []
        if not owners:   # another dump than MAME's: the sets with a disk of its name
            stem = os.path.splitext(os.path.basename(c))[0]
            owners = sorted(s for s, m in mameset.load().items() if any(d[0] == stem for d in m.get("disks", [])))
        disked |= set(owners)
        # in a folder named after a game: that game's, unless MAME knows the disk as other games'
        # (a clone's disk in its parent's folder, as merged sets and MAME itself keep it)
        if folder in known and (folder in owners or not any(s in known for s in owners)):
            keyed.setdefault(folder, []).append(c)
            disked.add(folder)
            continue
        given = [s for s in owners if s in keyed]
        mine = given or [s for s in owners if s in known]
        if folder in known and not given:   # another version's disk in this game's folder, its set not given: left
            print(f"note     {os.path.basename(c)} is {' and '.join(mine)}'s disk, not {folder}'s: left "
                  f"(add {mine[0]}.zip with it for that version)")
            continue
        if len(set(mine)) == 1 or given:
            keyed.setdefault(mine[0], []).append(c)
        else:
            loose.append(c)
    # a merged archive: its games with a disk given (all of them when none has: each then says what it needs)
    for f, names in merged.items():
        left = [n for n in names if n not in disked and keyed.get(n) == [f]] if any(n in disked for n in names) else []
        for n in left:
            del keyed[n]
        if left:
            disks = sorted({d[0] + ".chd" for n in left for d in mameset.needed_disks(n)})
            print(f"note     {os.path.basename(f)} is a merged set: it holds {', '.join(left)} too, not added "
                  f"(no disk of {'its' if len(left) == 1 else 'theirs'} among the files: {', '.join(disks)})")
    forced = {n for f, names in merged.items() for n in names if n in keyed and set_name_plain(f) != n}
    if len(keyed) == 1 and loose:   # one game named, and images that name none (raw images, a .cue): its own
        next(iter(keyed.values())).extend(loose)
        loose = []
    if len(keyed) + (1 if loose else 0) <= 1 and not forced:
        return [(None, inputs)]
    # a clone reads its parent's disks (MAME looks in the parent's folder): given with the parent,
    # they go with the clone too (its parent's ROMs are found beside its set: copy_set_with_parents)
    sets = mameset.load()
    groups = []
    disk_of = lambda c: (mameset.chd_sha1(c) if c.lower().endswith(".chd") else None, os.path.splitext(os.path.basename(c))[0])
    for name, fs in keyed.items():
        # (those of the parent's disks the clone reads: by MAME's SHA-1 for it, else by name)
        mine = {x for d in (mameset.needed_disks(name) if name in sets else []) for x in (d[0], d[1])}
        disks = [c for p in (mameset.chain(name)[1:] if name in sets else []) for c in keyed.get(p, [])
                 if c.lower().endswith(IMAGES) and (not mine or set(disk_of(c)) & mine)]
        groups.append((by_set[name] if name in forced else None, fs + [c for c in disks if c not in fs] + support))
    return groups + ([(None, loose + support)] if loose else [])


def set_name_plain(romset: str) -> str:
    """The set name an archive's or folder's own name gives."""
    base = os.path.basename(os.path.normpath(romset))
    return base if os.path.isdir(romset) else base.rsplit(".", 1)[0]


def has_program(path: str) -> bool:
    """A CD image with a Firebeat program on it."""
    try:
        with fbexe.Disc(path) as disc:
            fbexe.find_exe(fbexe.Iso9660(disc))
        return True
    except Exception:
        return False


def image_kind(path: str) -> str:
    low = path.lower()
    if low.endswith((".img", ".raw")):
        return "hd"
    if low.endswith(".iso") and os.path.getsize(path) > 900_000_000:
        return "dvd"
    return "cd"


def descriptors(folder: str, ext: str) -> list[str]:
    """A Konami Python descriptor (ext: .py1, .py2) in a folder given, at any depth (a collection's
    folder holding the set's folder), or beside it (<folder>.py2, as Reliquary's collections have it)"""
    found = sorted(os.path.join(base, n) for base, _, names in walk_links(folder) for n in names
                   if n.lower().endswith(ext) and os.path.isfile(os.path.join(base, n)))
    near = os.path.normpath(folder) + ext
    return found + ([near] if os.path.isfile(near) else [])


PY_ADDED = set()   # the Konami Python games added in this run (their set given too: nothing more to do)
PY_TRIED = set()   # the descriptors read in this run (one that failed: said once)


def python_from_set(args, hint: dict, inputs: list[str]) -> int:
    """A Konami Python game told by its MAME set's or CHD's name: added from its descriptor (.py2,
    .py1) found beside the files given or in a folder given, or (Python 1) from the folder holding
    its CHD; otherwise an error saying what it is added from."""
    two = hint.get("python", {}).get("board") == "python2"
    ext = ".py2" if two else ".py1"
    if hint["id"] in PY_ADDED:
        print(f"note     {hint['title']} was added from its {ext} above: its MAME set is not needed")
        return 0
    found = []
    for f in inputs:
        if os.path.isdir(f):
            found += descriptors(f, ext)
        elif os.path.exists(f):
            found += sorted(glob.glob(os.path.join(glob.escape(os.path.dirname(os.path.abspath(f))), "*" + ext)))
    found = list(dict.fromkeys(os.path.abspath(f) for f in found))
    named = [f for f in found if os.path.splitext(os.path.basename(f))[0].lower() in (hint["id"], hint.get("mame", "").lower())]
    use = named[0] if named else found[0] if len(found) == 1 else None
    if use in PY_TRIED:
        print(f"note     {os.path.basename(use)} was read above")
        return 0
    if use:
        print(f"found    {os.path.basename(use)} beside the files given: the game is added from it")
        return ingest_python2(args, use) if two else ingest_python(args, use)
    if not two:   # a Python 1 set's folder without its .py1: its files' names tell the .py1's keys
        disks = {x["python"]["hdd"]: x["id"] for x in all_games() if x.get("python", {}).get("hdd")}
        for d in dict.fromkeys(f if os.path.isdir(f) else os.path.dirname(os.path.abspath(f)) for f in inputs):
            g = python1_folder(d)
            if g is not None and disks.get(os.path.splitext(os.path.basename(g["HddImagePath"]))[0]) == hint["id"]:
                print(f"found    {os.path.basename(d)}/ holds the set's files and its CHD: the game is added from them")
                return ingest_python1(args, g, os.path.abspath(d))
    if found:
        print(f"ERROR    {hint['title']} ({hint['id']}): several {ext} files beside the files given "
              f"({', '.join(os.path.basename(f) for f in found)}): give the game's own {ext} file")
        return 1
    if two:   # no .py2: its files told among MAME's set, the CHD and the folders given
        return python2_from_files(args, hint, inputs)
    else:
        print(f"ERROR    {hint['title']} ({hint['id']}) is a Konami Python game: it is added from its .py1 file, the "
              "small text file that names its disk image, its interface board's ROMs, its dongles and its memory "
              "card files (given itself or in its folder), or from the set's folder holding its CHD. "
              "A MAME set alone is not enough (docs/PLAY.md, Konami Python 1)")
    return 1


def disc_program(path: str) -> tuple[str, dict | None] | None:
    """A CD image's Firebeat program: (the SHA-1 of its unpacked image, the game that has it or
    None); None for a CD without one."""
    try:
        with fbexe.Disc(path) as disc:
            iso = fbexe.Iso9660(disc)
            sha1 = hashlib.sha1(fbexe.unpack_exe(iso.read_file(fbexe.find_exe(iso))).image).hexdigest()
    except Exception:
        return None
    return sha1, known_games().get(sha1)


def mame_disk_sets(name: str | None) -> list[str]:
    """The MAME sets with a disk of this name, parents first."""
    sets = mameset.load()
    found = [s for s, m in sets.items() if name and any(d[0] == name for d in m.get("disks", []))]
    return sorted(found, key=lambda s: (bool(sets[s].get("parent")), s))


def unknown_program(args, sha1: str) -> str:
    """The error for a program CD whose program no game.toml has: whose disc it is, when MAME
    knows it (another version of a game HIRAKU has: a clone's disc in its parent's folder), and
    which disc the game named by the set wants."""
    name = getattr(args, "disc_name", None) or os.path.splitext(os.path.basename(args.disc or args.exe or ""))[0]
    sets, owners = mameset.load(), mame_disk_sets(getattr(args, "disc_name", None))
    hint = getattr(args, "hint_game", None)
    if owners:
        said = (f"{name} is the program CD of MAME's {' and '.join(owners)} ({sets[owners[0]]['title']}), "
                "a version HIRAKU has no game for")
    else:
        said = f"{name}: its program (SHA-1 {sha1}) is no game HIRAKU has (no games/*/game.toml has it)"
    if hint and hint.get("mame") in sets:
        mine = next((d[0] for d in mameset.needed_disks(hint["mame"]) if d[2].endswith("ata:0:cdrom")), None)
        if mine and mine != name:
            said += (f". {hint['title']} is MAME's {hint['mame']} ({sets[hint['mame']]['title']}): "
                     f"its program CD is {mine}.chd, add that one")
    return said + ". Nothing was added"


def shared_disk(out: str, game: dict, name: str, games: list[dict]) -> str | None:
    """A disk of this game that another game added before has (a clone reads its parent's disk:
    MAME looks in the parent's folder; several versions share one): where that game keeps it,
    in its folder under dumps/ or where its machine.txt says."""
    for g in games:
        if g["id"] == game["id"] or name not in disk_names(g):
            continue
        base = os.path.join(out, g["id"])
        for e in (".chd", ".img", ".iso", ".cue"):
            if os.path.isfile(os.path.join(base, name + e)):
                return os.path.join(base, name + e)
        try:
            with open(os.path.join(base, "machine.txt")) as fh:
                values = [l.rstrip("\n").split("=", 1)[1] for l in fh if "=" in l]
        except OSError:
            continue
        for v in values:
            full = v if os.path.isabs(v) else os.path.join(base, v)
            if os.path.splitext(os.path.basename(v))[0] == name and v.lower().endswith(IMAGES) and os.path.isfile(full):
                return full
    return None


# the cores whose games are MAME sets with disks read in place (--keep-chd, --copy-chd, --place)
MAME_SET_CORES = ("djmain", "sys573", "twinkle", "konamigs")


def ingest_auto(args, inputs: list[str]) -> int:
    games = all_games()
    files = gather(inputs, {g["mame"] for g in games if g.get("mame")})
    romsets = [f for f in files if f.lower().endswith(ARCHIVES) or os.path.isdir(f)]
    if args.romset:
        romsets.insert(0, args.romset)
    # (the sets given in this run: a clone's parent, a BIOS set may be among them, anywhere)
    args.sets_given = list(dict.fromkeys(list(getattr(args, "sets_given", ())) + romsets))
    chds = [f for f in files if f.lower().endswith(".chd")]
    images = [f for f in files if f.lower().endswith(IMAGES) and not f.lower().endswith(".chd")]
    if not romsets and not chds and not images:
        print("ERROR    nothing to ingest: give ROM sets (.zip/.7z), CHDs or disc images")
        return 1

    # the game, when a set or a CHD names it (or --game does)
    by_set = {g["mame"]: g for g in games if g.get("mame")}
    hint = forced_game(args, None)
    romset_for = romsets[0] if hint and romsets else None
    for r in romsets if hint is None else []:
        name = set_name_of(r)
        if name in by_set:
            hint = by_set[name]
            romset_for = r
        elif (parent := next((m for m in by_set if name in python2_clones(m)), None)) is not None:
            hint = by_set[parent]   # a Konami Python 2 game's other revision (drmnv2ja: DrumMania V2)
            romset_for = r
    also = []   # other games with the same disks (a parent's clones): named if the set is missing
    if hint is None:
        sets = mameset.load()
        for c in chds:
            stem = disk_name(c)
            have = [g for g in games if stem in disk_names(g)]
            if have:   # the parent rather than a clone
                hint = next((g for g in have if not sets.get(g.get("mame"), {}).get("parent")), have[-1])
                also = [g["mame"] for g in have if g is not hint and g.get("mame")]
    for c in chds if hint is None else []:   # a Python 2 hard disk under another name: told by its game partition
        if (hint := python2_disk_game(c)) is not None:
            break
    if hint:
        print(f"game     {hint['id']}: {hint['title']} (from {'the set' if romsets else 'the CHD name'})")
    # Konami Python: added from its descriptor (or a Python 1 set's folder), not from a set and CHD
    # (nothing extracted for it: its disk is read as it is)
    if hint and hint.get("core") == "python":
        return python_from_set(args, hint, inputs + romsets + chds)

    # CHDs: extracted next to the game's other data (or set aside until the program says which game)
    dest = os.path.join(args.out, hint["id"] if hint else INCOMING)
    media = []   # (path, kind)
    disk_of = {}  # extracted image -> MAME's disk name (a renamed CHD's too)
    # --keep-chd: DJ Main, System 573, Twinkle and Konami GS read their CHDs in place (runtime/dev/image.h),
    # so nothing is extracted; Firebeat's program CD still is (its program is unpacked from it).
    # --copy-chd (the launcher's): the same, from the CHD's copy in dumps/<game>/ (a hard link
    # where it can be: no copying on the same disk), so the files given can go afterwards
    keep = (args.keep_chd or args.copy_chd or args.place) and hint is not None and hint.get("core") in MAME_SET_CORES
    unpacked = []   # the images this run extracted
    if not keep:    # CDs first: a Firebeat program CD that is no game's stops the run before a DVD is unpacked
        kinds = {}
        for c in chds:
            try:
                kinds[c] = chd.info(c).kind
            except (chd.ChdError, OSError):
                kinds[c] = "?"
        chds.sort(key=lambda c: kinds[c] != "cd")
    for c in chds:
        if not keep and kinds[c] != "cd" and (hint is None or hint.get("core") in (None, "", "firebeat")):
            # (the CDs are out: is one's program a game's?)
            progs = [(p, disc_program(p)) for p, k in media if k == "cd"]
            progs = [(p, f) for p, f in progs if f]
            if progs and not any(f[1] for _, f in progs) and not args.keep_unknown:
                break   # (said below, where the program CD is chosen)
        if keep and args.place == "move":
            p, kind = os.path.join(dest, os.path.basename(c)), chd.info(c).kind
            print(f"image    {os.path.basename(p)} ({kind}, {move_file(c, p)} into {os.path.basename(dest)}/, read there)")
            disk_of[p] = disk_name(c)
            media.append((p, kind))
            continue
        if keep:
            p, kind = os.path.abspath(c), chd.info(c).kind
            if args.copy_chd and args.place != "stay":
                os.makedirs(dest, exist_ok=True)
                to = os.path.join(dest, os.path.basename(c))
                if not (os.path.exists(to) and os.path.getsize(to) == os.path.getsize(p)):
                    if os.path.lexists(to):
                        os.remove(to)
                    try:
                        os.link(os.path.realpath(p), to)
                        how = "linked"
                    except OSError:
                        shutil.copyfile(p, to + ".part")
                        os.replace(to + ".part", to)
                        how = "copied"
                    print(f"image    {os.path.basename(to)} ({kind}, {how} into {os.path.basename(dest)}/, read in place)")
                else:
                    print(f"have     {os.path.basename(to)} ({kind}, read in place)")
                p = to
            else:
                print(f"image    {p} ({kind}, read in place)")
            disk_of[p] = disk_name(c)
            media.append((p, kind))
            continue
        try:
            fresh = not os.path.isdir(dest) or set(os.listdir(dest))
            p, kind = chd.extract(c, dest)
            disk_of[p] = disk_name(c)
            if fresh is True or os.path.basename(p) not in fresh:
                unpacked.append(p)
        except chd.ChdError as e:
            print(f"ERROR    {e}")
            return 1
        print(f"image    {os.path.relpath(p, ROOT) if p.startswith(ROOT) else p} ({kind}, from {os.path.basename(c)})")
        media.append((p, kind))
    for f in images:
        media.append((f, image_kind(f)))
    for flag, kind in (("hdd", "hd"), ("dvd", "dvd"), ("cd2", "cd2")):
        if getattr(args, flag):
            media.append((getattr(args, flag), kind))

    # DJ Main, System 573, Twinkle, Konami GS: the disks need the game's MAME set (its BIOS, cassette,
    # dongle, boot ROM...), given with them or added before. Without it they wait in dumps/<game>/ for
    # the set on its own.
    if hint and hint.get("core") in MAME_SET_CORES:
        outdir = os.path.join(args.out, hint["id"])
        if not romsets and not has_set(args.out, hint["id"]):
            try:
                more = [s + ".zip" for s in mameset.chain(hint["mame"])[1:]]
            except KeyError:
                more = []
            kept = media and all(os.path.dirname(os.path.abspath(p)) == os.path.abspath(outdir) for p, _ in media)
            print(f"ERROR    {hint['title']} needs MAME's {hint['mame']} set as well as its disks: add {hint['mame']}.zip or .7z"
                  + (f" (and {' and '.join(more)} beside it)" if more else "") +
                  (f". The disks given are kept in dumps/{hint['id']}/, so the set on its own will do." if kept else " with these disks.") +
                  (f" Another version's set ({', '.join(also)}) goes with these disks." if also else ""))
            return 1
        given = {disk_of.get(p) or os.path.splitext(os.path.basename(p))[0] for p, _ in media}
        for p in kept_disks(outdir, hint, given):
            kind = chd.info(p).kind if p.lower().endswith(".chd") else image_kind(p)
            print(f"have     {os.path.basename(p)} ({kind}, kept in {os.path.basename(outdir)}/ from before)")
            media.append((p, kind))
            if p.lower().endswith(".chd"):
                chds.append(p)
        # a disk not given that another game added before has (a clone's parent, another version):
        # linked into this game's folder, or read where that game reads it
        have = {disk_of.get(p) or os.path.splitext(os.path.basename(p))[0] for p, _ in media}
        for n in dict.fromkeys(disk_names(hint)):
            src = shared_disk(args.out, hint, n, games) if n not in have and (romsets or has_set(args.out, hint["id"])) else None
            if not src:
                continue
            p = src
            inside = os.path.abspath(src).startswith(os.path.abspath(args.out) + os.sep)
            if inside and not src.lower().endswith(".cue") and args.place != "stay":
                to = os.path.join(outdir, os.path.basename(src))
                try:
                    os.makedirs(outdir, exist_ok=True)
                    os.link(os.path.realpath(src), to)
                    p = to
                except OSError:
                    pass   # (another drive, or no links there: read where it is)
            kind = chd.info(p).kind if p.lower().endswith(".chd") else image_kind(p)
            owner = os.path.basename(os.path.dirname(os.path.abspath(src)))
            print(f"have     {os.path.basename(p)} ({kind}, {'linked from' if p != src else 'read in'} {owner}/: "
                  f"the disk {hint['id']} shares with it)")
            disk_of[p] = n
            media.append((p, kind))
            if p.lower().endswith(".chd"):
                chds.append(p)

    # Firebeat: a program CD decides the game. Several (a set's folder holding two versions' CDs:
    # MAME keeps a clone's disc in its parent's folder): the one the set given names, else the
    # first that is a game's; the others are another version's, not the game's second disc
    cds = [p for p, k in media if k == "cd"]
    programs = {p: found for p in cds if (found := disc_program(p))}
    program = next((p for p, f in programs.items() if hint and f[1] is hint), None) or \
        next((p for p, f in programs.items() if f[1]), None) or next(iter(programs), None)
    if program:
        for p, f in programs.items():
            if p != program and programs[program][1] is not None:
                whose = mame_disk_sets(disk_of.get(p))
                print(f"note     {os.path.basename(p)} is another program CD ("
                      + (f"MAME's {' and '.join(whose)}" if whose else f"{f[1]['title']}" if f[1] else "a program no game has")
                      + f"): not used for {programs[program][1]['title']}")
                if p in unpacked:   # (its extraction: nothing reads it)
                    for f2 in [p] + [os.path.join(os.path.dirname(p), n) for n in fbexe_cue_files(p)]:
                        if os.path.isfile(f2):
                            os.remove(f2)
        args.disc = program
        args.disc_name = disk_of.get(program)
        args.hint_game = hint
        args.romset = romsets[0] if romsets else None
        args.hdd = args.hdd or next((p for p, k in media if k == "hd"), None)
        args.dvd = args.dvd or next((p for p, k in media if k == "dvd"), None)
        args.cd2 = args.cd2 or next((p for p in cds if p not in programs), None)
        rc = ingest_firebeat(args)
        if rc == UNKNOWN_PROGRAM:   # nothing added: what this run unpacked goes
            for p in unpacked:
                for f2 in [p] + ([os.path.join(os.path.dirname(p), n) for n in fbexe_cue_files(p)] if p.lower().endswith(".cue") and os.path.isfile(p) else []):
                    if os.path.isfile(f2):
                        os.remove(f2)
            for d in (dest, os.path.join(args.out, INCOMING)):
                try:
                    os.rmdir(d)   # only if empty
                except OSError:
                    pass
            return 1
        if args.place == "move":
            print("note     a Firebeat game's discs are unpacked into HIRAKU's folder: the files given are left where they are")
        try:
            os.rmdir(os.path.join(args.out, INCOMING))   # only if empty
        except OSError:
            pass
        return rc
    if hint is None:
        print("ERROR    which game is this? No program disc, and no games/*/game.toml has this set or CHD name")
        for p, k in media:
            print(f"         {k:4} {p}")
        return 1
    core = hint.get("core")
    args.romset = romset_for or (romsets[0] if romsets else None)
    if core == "djmain":
        # its own disk by MAME's name; else one MAME doesn't know as another game's (a renamed image, another dump)
        want = hint.get("hdd", {}).get("chd")
        stem = lambda p: disk_of.get(p) or os.path.splitext(os.path.basename(p))[0]
        other = {d[0] for m in mameset.load().values() for d in m.get("disks", [])} - {want}
        args.hdd = args.hdd or next((p for p, k in media if k == "hd" and stem(p) == want), None) or \
            next((p for p, k in media if k == "hd" and stem(p) not in other), None)
        rc = ingest_djmain(args, hint)
        move_set(args, hint["id"]) if rc == 0 else undo_moves()
        return rc
    if core == "sys573":
        # the runtime CD, the multi-session unit's (DrumMania 4th Mix and later) and the network
        # unit's data installer (e-AMUSEMENT GuitarFreaks and DrumMania), by name
        want = hint.get("cd", {})
        stem = lambda p: disk_of.get(p) or os.path.splitext(os.path.basename(p))[0]
        args.msu_cd = next((p for p in cds if stem(p) == want.get("msu_chd")), None) if want.get("msu_chd") else None
        args.hdd_cd = next((p for p in cds if stem(p) == want.get("hdd_chd")), None) if want.get("hdd_chd") else None
        args.install_cd = next((p for p in cds if stem(p) == want.get("install_chd")), None) if want.get("install_chd") else None
        args.install2_cd = next((p for p in cds if stem(p) == want.get("install2_chd")), None) if want.get("install2_chd") else None
        args.cd = next((p for p in cds if stem(p) == want.get("chd")), None) or \
            next((p for p in cds if p not in (args.msu_cd, args.hdd_cd, args.install_cd, args.install2_cd)), None)
        rc = ingest_sys573(args, hint)
        move_set(args, hint["id"]) if rc == 0 else undo_moves()
        return rc
    if core == "twinkle":
        want = hint.get("cd", {})
        stem = lambda p: disk_of.get(p) or os.path.splitext(os.path.basename(p))[0]
        args.cd = next((p for p in cds if stem(p) == want.get("chd")), None)
        # the player's disc: a Video CD, or (6th style on) a DVD, which MAME keeps as a hard disk CHD,
        # so the SPU board's disk is told from it by name
        args.video_cd = next((p for p, k in media if stem(p) == want.get("video_chd")), None)
        hdd_name = hint.get("hdd", {}).get("chd")
        args.hdd = args.hdd or next((p for p, k in media if k == "hd" and stem(p) == hdd_name), None) or \
            next((p for p, k in media if k == "hd" and p != args.video_cd), None)
        hd_chd = next((c for c in chds if stem(c) == hdd_name), None) or \
            next((c for c in chds if chd.info(c).kind == "hd" and stem(c) != want.get("video_chd")), None)
        args.hdd_chs = chd.geometry(hd_chd) if hd_chd else None
        rc = ingest_twinkle(args, hint)
        move_set(args, hint["id"]) if rc == 0 else undo_moves()
        return rc
    if core == "konamigs":
        # the CompactFlash card: a hard disk CHD, by its name, else the one hard disk given
        stem = lambda p: disk_of.get(p) or os.path.splitext(os.path.basename(p))[0]
        cf_name = hint.get("cf", {}).get("chd")
        args.cf = next((p for p, k in media if k == "hd" and stem(p) == cf_name), None) or \
            next((p for p, k in media if k == "hd"), None)
        cf_chd = next((c for c in chds if stem(c) == cf_name), None) or \
            next((c for c in chds if chd.info(c).kind == "hd"), None)
        args.cf_chs = chd.geometry(cf_chd) if cf_chd else None
        rc = ingest_konamigs(args, hint)
        move_set(args, hint["id"]) if rc == 0 else undo_moves()
        return rc
    if core == "pc":
        print(f"ERROR    {hint['title']} ({hint['id']}) is a PC game: it is added from its own folder, as the "
              "cabinet's drive holds it, not from a MAME set or disk images")
        return 1
    if core not in (None, "", "firebeat"):   # (the cores above and Python are handled: one not known here)
        print(f"ERROR    {hint['title']} ({hint['id']}) runs on HIRAKU's {core} core, whose games can't be added "
              "from a MAME set or disk images")
        return 1
    # Firebeat: its set alone, for a game added already from its CDs (which said NEXT: add the MAME
    # set): the set's ROMs (the dongle, the SPU program) go in beside them
    outdir = os.path.join(args.out, hint["id"])
    machine_txt = os.path.join(outdir, "machine.txt")
    if romsets and os.path.exists(machine_txt) and os.path.exists(os.path.join(outdir, "program.bin")):
        set_name = set_name_of(romset_for or romsets[0])
        for n in copy_set_with_parents(romset_for or romsets[0], os.path.join(outdir, "rom"), set_name):
            print(f"rom      {n}")
        board, spu = hint.get("board", {}), hint.get("spu", {})
        lacking = [f for f in (board.get("dongle"), spu.get("rom")) if f and not os.path.exists(os.path.join(outdir, "rom", f))]
        if lacking:
            print(f"ERROR    the set has no {', '.join(lacking)}")
            return 1
        with open(machine_txt) as fh:   # (as it was: the set adds files, not settings)
            text = fh.read()
        with open(machine_txt, "w") as fh:
            fh.write(text)
        print(f"wrote    {os.path.relpath(machine_txt, ROOT) if machine_txt.startswith(ROOT) else machine_txt}")
        return 0
    print(f"ERROR    {hint['id']} is a Firebeat game: its program CD is needed (none of the images holds one)")
    return 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("inputs", nargs="*", help="ROM sets, CHDs, disc/disk images, or folders of them")
    ap.add_argument("--exe", help="a loose HIKARU.EXE / FIREBEAT.EXE (Firebeat)")
    ap.add_argument("--out", default=os.path.join(ROOT, "dumps"), help="output root (default: dumps/)")
    ap.add_argument("--check", metavar="RAW", help="compare the unpacked image to a known-good raw dump")
    ap.add_argument("--romset", metavar="ZIP", help="MAME ROM set (.zip/.7z) to copy into dumps/<game>/rom/")
    ap.add_argument("--hdd", metavar="IMG", help="raw HDD image: on the SPU's ATA bus (beatmania III), or DJ Main's IDE disk")
    ap.add_argument("--dvd", metavar="ISO", help="DVD image on the SPU's ATA bus (pop'n music)")
    ap.add_argument("--cd2", metavar="CUE", help="second disc on the main ATA bus (ParaParaParadise audio CD)")
    ap.add_argument("--bios", metavar="DIR", help="Konami Python: the folder with the arcade BIOS (default: a bios/ near the .py1)")
    ap.add_argument("--keys", metavar="DIR", help="Konami Python: the folder with the MagicGate key files (default: a keys/ near the .py1)")
    ap.add_argument("--game", metavar="ID", help="install as this game (games/ID): a clone from its parent's merged set, "
                    "whose name is the parent's")
    ap.add_argument("--keep-unknown", action="store_true", help="Firebeat: a program no games/*/game.toml has is kept "
                    "as dumps/unknown-<sha1>/ (bringing a new game up) instead of being refused")
    ap.add_argument("--keep-chd", action="store_true", help="DJ Main, System 573, Twinkle, Konami GS: read the CHDs where they are "
                    "instead of extracting them (the game then needs them there)")
    ap.add_argument("--copy-chd", action="store_true", help="DJ Main, System 573, Twinkle, Konami GS: link or copy the CHDs into "
                    "dumps/<game>/ and read them there, instead of extracting them (what the launcher does)")
    ap.add_argument("--place", choices=("move", "stay"), help="the files a game reads as they are (CHDs, disks, a PC "
                    "game's folder) moved into dumps/<game>/ with its ROM set, or left where they are (read there); "
                    "the ROMs are copied either way. Default: linked or copied in")
    ap.add_argument("--nvram-seed", metavar="DIR", help="System 573: a MAME NVRAM folder (nvram/<set>/) with the game "
                    "installed; kept as the game's starting saves (a folder named nvram/<set> is told by itself)")
    ap.add_argument("--write-py2", metavar="FOLDER", help="Konami Python 2: write the game's .py2 in this folder, "
                    "naming the files in it (each told by its name and size), and say which are missing")
    args = ap.parse_intermixed_args()   # (a file after an option too, with any Python: before 3.12 only the first run of them was taken)
    if args.write_py2:
        return write_py2(args.write_py2)
    # a MAME nvram/<set>/ folder among the inputs is the starting saves, not a set of loose ROMs
    for f in list(args.inputs):
        if os.path.isdir(f) and os.path.basename(os.path.dirname(os.path.normpath(f))) == "nvram":
            args.inputs.remove(f)
            args.nvram_seed = args.nvram_seed or f
    args.disc = None
    if args.exe:
        return min(ingest_firebeat(args), 1)
    if not args.inputs and not args.romset:
        ap.error("give the game's files (ROM set, CHDs, images), or --exe")
    # Konami Python: the arcade BIOS and the MagicGate keys, loose or in their folders, kept for
    # every Python game (dumps/_python/); a game that waited for them is finished now
    rest = keep_python_support(args, args.inputs)
    if len(rest) != len(args.inputs):
        args.inputs = rest
        waiting = glob.glob(os.path.join(args.out, "*", "machine.pending"))
        rc = complete_pending(args) if waiting else 0
        rc |= 1 if getattr(args, "keys_refused", False) else 0
        if not args.inputs:
            if not waiting:
                print("NEXT     add a Konami Python game: it will use them")
            return rc
        print()
    # AVS2 PC games (64- and 32-bit): their contents/ folder (modules/, prop/, data), read where it is
    pc64s = [(f, found) for f in args.inputs if os.path.isdir(f) and (found := contents_folder(f)) is not None]
    if pc64s:
        rc = 0
        for f, (game, contents, soft) in pc64s:
            if game is None:   # its model's, but no version HIRAKU knows (pc_version)
                code = ":".join(soft.get(k, "?") for k in ("model", "dest", "spec", "rev", "ext"))
                print(f"ERROR    {contents}: a version of model {soft.get('model', '?')} HIRAKU doesn't know ({code}: "
                      "an earlier release date code than any of its games')")
                rc |= 1
                args.inputs.remove(f)
                continue
            # an update (a contents folder holding only what it changes, its manifest listing the whole
            # version): attached to an added base of the same model, both read where they are
            if game["pc"].get("loader", "pc64") == "pc64" and (manifest := update_manifest(contents)) is not None:
                if args.place == "move":   # the update's folder, into dumps/<game>/update
                    to = os.path.join(args.out, game["id"], "update")
                    print(f"folder   update ({move_file(contents, to)} into {game['id']}/)")
                    contents = to
                rc |= ingest_pc64_update(args, game, contents, soft, manifest)
                args.inputs.remove(f)
                continue
            # a 64-bit game's program folder alone (modules/, prop/, no data/): run on the data of an
            # installed version of the same model, which it names; refused when there is none
            data = None
            if game["pc"].get("loader", "pc64") == "pc64" and not os.path.isdir(os.path.join(contents, "data")):
                data = installed_data(args, game)
                if data is None:
                    print(f"ERROR    {game.get('title', game['id'])}: {contents} is its program alone (modules/, prop/, no data/), "
                          f"and no game of model {game['pc'].get('model')} with its data is added to use it with: add that "
                          "version's whole folder first, then this one")
                    rc |= 1
                    args.inputs.remove(f)
                    continue
            if args.place == "move":   # the contents folder, into dumps/<game>/
                to = os.path.join(args.out, game["id"], "contents")
                print(f"folder   contents ({move_file(contents, to)} into {game['id']}/)")
                contents = to
            rc |= ingest_pc64(args, game, contents, soft, data)
            args.inputs.remove(f)
        if not args.inputs:
            return rc
        print()
    # PC games: their folder (prog/ and data/), read where it is
    pcs = [(f, found) for f in args.inputs if os.path.isdir(f) and (found := pc_folder(f)) is not None]
    if pcs:
        rc = 0
        for f, (game, program, data) in pcs:
            if args.place == "move" and game["pc"].get("data_folder") == "..":   # the program's parent, into dumps/<game>/
                to = os.path.join(args.out, game["id"], os.path.basename(os.path.normpath(data)))
                print(f"folder   {os.path.basename(os.path.normpath(data))} ({move_file(data, to)} into {game['id']}/)")
                program, data = os.path.join(to, os.path.relpath(program, data)), to
            elif args.place == "move":   # the folder holding prog/ and data/, into dumps/<game>/
                top = os.path.dirname(os.path.normpath(data))
                to = os.path.join(args.out, game["id"], os.path.basename(top))
                print(f"folder   {os.path.basename(top)} ({move_file(top, to)} into {game['id']}/)")
                inside = os.path.commonpath([program, top]) == top   # a revision's folder may be elsewhere
                program, data = os.path.join(to, os.path.relpath(program, top)) if inside else program, os.path.join(to, "data")
            rc |= ingest_pc(args, game, program, data)
            args.inputs.remove(f)
        if not args.inputs:
            return rc
        print()
    # Konami Python: a .py1, or a set's folder (Reliquary's collections keep <set>.py1 beside it;
    # without it, the folder's files say what they are); each game given is added
    py1, folders = [f for f in args.inputs if f.lower().endswith(".py1")], []
    used = set(py1)
    for f in args.inputs:
        if os.path.isdir(f):
            found = descriptors(f, ".py1")   # (at any depth: a collection's folder holding the set's)
            if found:
                py1 += found
                used.add(f)
            elif (g := python1_folder(f)) is not None:
                folders.append((f, g))
                used.add(f)
    if py1 or folders:
        rc = 0
        for f in dict.fromkeys(os.path.abspath(f) for f in py1):
            rc |= ingest_python(args, f)
        for f, g in folders:
            rc |= ingest_python1(args, g, os.path.abspath(f))
        # the other games given with them (MAME sets, discs, a folder's Python 2 games): on as below
        rest = [f for f in args.inputs if (f not in used and os.path.normpath(f) + ".py1" not in used)
                or (os.path.isdir(f) and descriptors(f, ".py2"))]
        if not rest:
            return rc
        print()
        args.inputs = rest
        return rc | ingest_rest(args)
    return ingest_rest(args)


def pc_folder(folder: str) -> tuple[dict, str, str] | None:
    """A PC game's folder (PLAN.md section 30): prog/<date>/<program> and data/, as the cabinet's
    drive holds them (pop'n music 15: popn15.exe), or the folder above it. The game is the one whose
    game.toml names the program; the newest date's program is run. (game, program folder, data)."""
    by_exe = {g["pc"]["exe"].lower(): g for g in all_games() if "pc" in g and "exe" in g["pc"] and g["pc"].get("layout") != "revisions"}
    for top in [folder] + sorted(glob.glob(os.path.join(folder, "*"))):
        prog, data = os.path.join(top, "prog"), os.path.join(top, "data")
        if not (os.path.isdir(prog) and os.path.isdir(data)):
            continue
        for date in sorted(os.listdir(prog), reverse=True):
            d = os.path.join(prog, date)
            if not os.path.isdir(d):
                continue
            for f in os.listdir(d):
                if f.lower() in by_exe:
                    return by_exe[f.lower()], os.path.abspath(d), os.path.abspath(data)
    return revisions_folder(folder)


def revision_game(path: str) -> dict | None:
    """The game a revision's program is (IIDX 9th style, 10th style and RED are all bm2dx.exe): the
    one whose game.toml's mark (a string in its program: its model's module names) is in it, and
    its mark_also too where it has one (a title another region's program also holds). A
    program packed or changed by someone since (RED's JAB: rebuilt in 2006, PECompact) has none of
    its strings in the clear and isn't taken."""
    with open(path, "rb") as fh:
        program = fh.read()
    for g in all_games():
        pc = g.get("pc", {})
        if pc.get("layout") == "revisions" and pc.get("exe", "").lower() == os.path.basename(path).lower() and pc.get("mark", "").encode() in program and pc.get("mark_also", "").encode() in program:
            return g
    return None


def revisions_folder(folder: str) -> tuple[dict, str, str] | None:
    """A PC game kept as program folders by revision beside its data (PLAN.md section 33: beatmania
    IIDX 9th style's C02/JAA ... C02/JAH/bm2dx.exe and C02/data/), found a few folders down (a dump
    can hold the newer revisions apart from the drive's copy). The newest revision is run: the last
    by name (JAH after JAG). (game, program folder, data)."""
    exes = {g["pc"]["exe"].lower() for g in all_games() if g.get("pc", {}).get("layout") == "revisions"}
    programs, datas = [], []
    base = os.path.normpath(folder).count(os.sep)
    for d, dirs, files in os.walk(folder):
        if os.path.normpath(d).count(os.sep) - base >= 4:
            dirs[:] = []
        for f in files:
            if f.lower() in exes and (g := revision_game(os.path.join(d, f))):
                programs.append((os.path.basename(d).upper(), d, g))
        datas += [os.path.join(d, x) for x in dirs if x.lower() == "data"]
    if not programs:
        return None
    # a revision's folder is three letters (JAA ... JAH). One named otherwise is a copy someone made
    # or changed, kept beside ("JADC", last by name: it was run, and stopped at BACKUP DATA ERROR,
    # 2026-11-24): taken only when there is no other
    named = [p for p in programs if re.fullmatch(r"[A-Z]{3}", p[0])]
    for name, d, _ in sorted(programs):
        if named and not re.fullmatch(r"[A-Z]{3}", name):
            print(f"note     {d}: not a revision's folder by its name, left aside")
    _, program, game = max(named or programs, key=lambda p: p[0])
    if not named:
        print(f"note     {program}: not a revision's folder by its name (three letters, as JAD); " +
              ("an unpacked copy of the program is the one that runs" if game["pc"].get("unpacked")
               else "a program changed since the cabinet may not start"))
    if game["pc"].get("data_folder") == "..":   # (ee'MALL: the drive's C33 folder holds JAx and its data)
        return game, os.path.abspath(program), os.path.abspath(os.path.dirname(program))
    if not datas:
        return None
    # the data folder beside a program folder, else the only one
    beside = [x for x in datas if any(os.path.dirname(x) == os.path.dirname(p[1]) for p in programs)]
    data = (beside or datas)[0]
    return game, os.path.abspath(program), os.path.abspath(data)


def contents_folder(folder: str) -> tuple[dict, str, dict] | None:
    """An AVS2 PC game's folder (PLAN.md sections 32 and 35): contents/ with modules/<dll> and
    prop/, as the cabinet's drive holds it (the 64-bit PC pop'n: modules/popn.dll; the last 32-bit
    one: modules/popn22.dll; both model M39), or the folder above it. The game is the one whose
    game.toml names the DLL and the model. (game, contents folder, the soft: model, dest, spec, rev,
    ext: prop/ea3-config.xml's, else prop/bootstrap.xml's security and release codes)."""
    games = [g for g in all_games() if g.get("pc", {}).get("loader") in ("pc64", "pc32")]
    for top in [folder, os.path.join(folder, "contents")]:
        config, bootstrap = os.path.join(top, "prop", "ea3-config.xml"), os.path.join(top, "prop", "bootstrap.xml")
        soft = {}
        if os.path.isfile(config):
            with open(config, "rb") as fh:
                text = fh.read().decode("shift_jis", "replace")
            soft = {k: m.group(1).strip() for k in ("model", "dest", "spec", "rev", "ext")
                    if (m := re.search(rf"<{k}\b[^>]*>([^<]*)</{k}>", text))}
        if not soft and os.path.isfile(bootstrap):
            with open(bootstrap, "rb") as fh:
                text = fh.read().decode("shift_jis", "replace")
            code = re.search(r"<security_code>\s*(G.)(\w{3})(\w)(\w)(\w)\s*<", text)
            release = re.search(r"<release_code>\s*(\d{10})\s*<", text)
            if code:
                soft = dict(zip(("model", "dest", "spec", "rev"), code.groups()[1:]))
                soft["ext"] = release.group(1) if release else "?"
        if not soft:
            continue
        found = [g for g in games
                 if soft.get("model") == g["pc"].get("model") and os.path.isfile(os.path.join(top, "modules", g["pc"].get("dll", "")))]
        if found:
            return pc_version(found, soft), os.path.abspath(top), soft
    return None


def pc_version(found: list[dict], soft: dict) -> dict | None:
    """The version of a model a program folder is, among the games of that model and DLL: by its
    release date code (soft/ext), each version's game.toml [pc] release_from its first (the last one
    not after the folder's code); a game without one is the model's only version. None: a version
    before every one HIRAKU knows (or a folder without a date code where versions need one)."""
    dated = sorted((g for g in found if g["pc"].get("release_from")), key=lambda g: g["pc"]["release_from"])
    ext = soft.get("ext", "")
    fits = [g for g in dated if re.fullmatch(r"\d{10}", ext) and g["pc"]["release_from"] <= ext]
    if fits:
        return fits[-1]
    undated = [g for g in found if not g["pc"].get("release_from")]
    return undated[0] if undated else None


def installed_data(args, game: dict) -> tuple[str, dict] | None:
    """For a 64-bit game's program folder without data: the contents folder (with data/) of a game of
    the same model already added (dumps/<id>/machine.txt's contents=), the newest version's when
    there are several; and that game. None: no such game."""
    model, found = game["pc"].get("model"), []
    by_id = {g.get("id"): g for g in all_games()}
    for path in glob.glob(os.path.join(args.out, "*", "machine.txt")):
        with open(path, errors="replace") as fh:
            m = dict(l.split("=", 1) for l in fh.read().splitlines() if "=" in l)
        other = by_id.get(os.path.basename(os.path.dirname(path)))
        c = m.get("contents", "")
        if (m.get("loader") != "pc64" or not other or other["pc"].get("model") != model or not c
                or not os.path.isdir(os.path.join(c, "data")) or not os.path.isdir(os.path.join(c, "modules"))):
            continue
        found.append((other["pc"].get("release_from", ""), other["id"] != game["id"], os.path.abspath(c), other))
    if not found:
        return None
    _, _, c, other = max(found, key=lambda x: (x[1], x[0]))   # (another game's first, the newest)
    return c, other


MANIFEST = os.path.join("data", "__metadata.metatxt")


def update_manifest(contents: str) -> list[dict] | None:
    """A 64-bit game's update folder: a contents folder (modules/, prop/, data/) holding only what
    it changes, whose data/__metadata.metatxt (JSON: "files", each with its path under data/ as
    "spath" and its size as "ssize") lists every data file the whole version has. Its entries when
    the folder lacks some of them (an update); None for anything else (no manifest, one that can't be
    read, or a whole version's folder)."""
    path = os.path.join(contents, MANIFEST)
    if not os.path.isfile(path):
        return None
    try:
        with open(path, encoding="utf-8") as fh:
            files = json.load(fh).get("files")
    except (OSError, ValueError, AttributeError):
        return None
    if not isinstance(files, list) or not files:
        return None
    entries = [e for e in files if isinstance(e, dict) and isinstance(e.get("spath"), str)]
    data = os.path.join(contents, "data")
    have = sum(1 for e in entries if os.path.isfile(os.path.join(data, e["spath"].lstrip("/"))))
    return entries if have < len(entries) else None


def data_index(data: str) -> dict[str, str]:
    """A data folder's files by their path under it, case-blind as the game's Windows sees them
    (lower case, "/"): the file's own path"""
    out = {}
    for d, _, files in os.walk(data):
        for f in files:
            full = os.path.join(d, f)
            out[os.path.relpath(full, data).replace(os.sep, "/").lower()] = full
    return out


def ingest_pc64_update(args, game: dict, update: str, soft: dict, manifest: list[dict]) -> int:
    """A 64-bit game's update (update_manifest): attached to the base it was made for, an added
    game's contents folder of the same model with its data (installed_data). Every file the manifest
    names must be in the update or the base, at the manifest's size (sizes only: the base's files
    aren't hashed). machine.txt: contents= the base, update= the update (neither copied), soft= the
    update's soft ID with its release date code (its program's, which the base's ea3-config hasn't)"""
    gid, pc = game["id"], game["pc"]
    title = game.get("title", gid)
    code = ":".join(soft.get(k, "?") for k in ("model", "dest", "spec", "rev", "ext"))
    base = installed_data(args, game)
    if base is None:
        print(f"ERROR    {title}: {update} is an update (only what it changes), and no game of model {pc.get('model')} with its "
              "whole folder is added to lay it over: add the version it updates first (its whole folder), then this one")
        return 1
    base_dir, base_game = base
    if os.path.realpath(base_dir) == os.path.realpath(update):
        print(f"ERROR    {title}: {update} is its own base: add the version it updates first")
        return 1
    print(f"check    {len(manifest)} files in the update's list: each in the update or in {base_game.get('title', base_game['id'])}'s "
          "folder, at the list's size (sizes only: the base's files are not hashed)")
    have_update, have_base = data_index(os.path.join(update, "data")), data_index(os.path.join(base_dir, "data"))
    missing, wrong, from_update = [], [], 0
    for e in manifest:
        rel = e["spath"].lstrip("/").lower()
        found = have_update.get(rel)
        from_update += found is not None
        found = found or have_base.get(rel)
        if found is None:
            missing.append(e["spath"])
        elif isinstance(e.get("ssize"), int) and os.path.getsize(found) != e["ssize"]:
            wrong.append(e["spath"])
    if missing or wrong:
        what = []
        if missing:
            what.append(f"{len(missing)} file{'s' if len(missing) != 1 else ''} in neither (first: {missing[0]})")
        if wrong:
            what.append(f"{len(wrong)} of another size than the list's (first: {wrong[0]})")
        print(f"ERROR    {title}: the update's list names files its base doesn't have as it should: {'; '.join(what)}. "
              f"Is {base_dir} the version this update was made for, whole?")
        return 1
    outdir = os.path.join(args.out, gid)
    os.makedirs(outdir, exist_ok=True)
    lines = ["core=pc", "loader=pc64", f"family={game.get('family', 'pcpopnhc')}", f"exe={pc['dll']}",
             f"contents={base_dir}", f"update={update}"]
    if re.fullmatch(r"\d{10}", soft.get("ext", "")) and all(soft.get(k) for k in ("model", "dest", "spec", "rev")):
        lines.append(f"soft={code}")
    with open(os.path.join(outdir, "machine.txt"), "w") as fh:
        fh.write("\n".join(lines) + "\n")
    kept = lambda p: "" if p.startswith(os.path.abspath(args.out)) else ": keep it there"
    print(f"game     {gid}: {title} (a 64-bit PC game's update, {code})")
    print(f"update   {update} (read where it is{kept(update)}): {from_update} of the list's {len(manifest)} files, the rest from its base")
    print(f"base     {base_dir}: {base_game.get('title', base_game['id'])}'s folder, only read: nothing in it is changed")
    print("note     keep the update in its own folder: unpacked over its base it would replace files an older version "
          "sharing that folder still needs")
    print(f"OK       dumps/{gid}/machine.txt")
    return 0


def ingest_pc64(args, game: dict, contents: str, soft: dict, data: tuple[str, dict] | None = None) -> int:
    """An AVS2 PC game: its contents folder is read where it is (tens of GB); hiraku-pc runs it in
    the save folder with hiraku-pc64.exe (runtime/pc64/, its data mounted from the folder) or
    hiraku-pc32.exe (runtime/pc32/, its data linked into the save folder). `data`: a 64-bit game's
    program folder alone runs on another added version's data (installed_data): program= names the
    program's folder and contents= that data's, its saves its own."""
    gid, pc = game["id"], game["pc"]
    outdir = os.path.join(args.out, gid)
    os.makedirs(outdir, exist_ok=True)
    loader = pc.get("loader", "pc64")
    family = game.get("family", "pcpopnhc" if loader == "pc64" else "pcpopn")
    lines = ["core=pc", f"loader={loader}", f"family={family}", f"exe={pc['dll']}"]
    lines += [f"program={contents}", f"contents={data[0]}"] if data else [f"contents={contents}"]
    with open(os.path.join(outdir, "machine.txt"), "w") as fh:
        fh.write("\n".join(lines) + "\n")
    code = ":".join(soft.get(k, "?") for k in ("model", "dest", "spec", "rev", "ext"))
    print(f"game     {gid}: {game.get('title', gid)} (a {'64' if loader == 'pc64' else '32'}-bit PC game, {code})")
    kept = lambda p: "" if p.startswith(os.path.abspath(args.out)) else ": keep it there"
    if data:
        print(f"program  {contents} (its program alone: modules/, prop/; read where it is{kept(contents)})")
        print(f"data     uses the data of {data[1].get('title', data[1]['id'])}: {data[0]} (only read; the saves are its own)")
    else:
        print(f"contents {contents} (read where it is{kept(contents)})")
    print(f"OK       dumps/{gid}/machine.txt")
    return 0


def sound_lists(data: str) -> list[str]:
    """beatmania IIDX (DistorteD on) checks each song's sounds at start-up against the folder's owl.bin:
    "IIDX", the version (13), the count, the kind of sum (2: CRC-32), then per file its name (32
    bytes) and the CRC-32 of its bytes 0x200-0x3ff. A folder without one stops the game at HDD DATA
    ERROR (SOUND) (the owner's DistorteD dump lacks sd_data/0494's): one is written from the files,
    as the others are. The song folders given one."""
    sd = os.path.join(data, "sd_data")
    if not os.path.isdir(sd):
        return []
    folders = sorted(d for d in os.listdir(sd) if os.path.isdir(os.path.join(sd, d)) and re.fullmatch(r"\d{4}", d))
    have = [d for d in folders if os.path.isfile(os.path.join(sd, d, "owl.bin"))]
    if len(have) * 2 < len(folders):   # a game that keeps no such lists
        return []
    with open(os.path.join(sd, have[0], "owl.bin"), "rb") as fh:
        _, version, _, kind = struct.unpack("<4sIII", fh.read(16))
    written = []
    for d in folders:
        if d in have:
            continue
        files = sorted(os.listdir(os.path.join(sd, d)), key=lambda f: (not f.lower().endswith(".2dx"), f))
        out = struct.pack("<4sIII", b"IIDX", version, len(files), kind)
        for f in files:
            with open(os.path.join(sd, d, f), "rb") as fh:
                fh.seek(0x200)
                out += f.encode().ljust(32, b"\0")[:32] + struct.pack("<I", zlib.crc32(fh.read(0x200)))
        try:
            with open(os.path.join(sd, d, "owl.bin"), "wb") as fh:
                fh.write(out)
            written.append(d)
        except OSError as e:
            print(f"warning  sd_data/{d} has no owl.bin and none could be written ({e.strerror}): the game stops at HDD DATA ERROR (SOUND)")
    return written


# The song pictures' packs a game's music select has room for (graph/sys/mdata: a 1024x15360 area in
# DistorteD, which 0.gcz-5.gcz fill)
PICTURE_PACKS = {"iidx13": 6}


def picture_packs(data: str, gid: str) -> int:
    """graph/sys/mdata/system.idx lists the song pictures' packs (the count at +6, then a 32-byte name
    each from +0x18). A DistorteD dump going around lists a seventh, 6.gcz, whose pictures land past
    the area the game keeps for them: the music select crashes. The cabinet's lists six (the same file
    with the count 6 and the seventh name blanked). Such an index is made so, the original kept beside
    it as system.idx.orig. The packs dropped (0 if none)."""
    most = PICTURE_PACKS.get(gid)
    path = os.path.join(data, "graph", "sys", "mdata", "system.idx")
    if most is None or not os.path.isfile(path):
        return 0
    with open(path, "rb") as fh:
        idx = bytearray(fh.read())
    count = struct.unpack_from("<H", idx, 6)[0] if len(idx) >= 8 else 0
    if count <= most or len(idx) < 0x18 + count * 0x20:
        return 0
    names = [bytes(idx[0x18 + i * 0x20:0x38 + i * 0x20]).rstrip(b"\0") for i in range(count)]
    if names != [f"/sys/mdata/{i}.gcz".encode() for i in range(count)]:   # not the one known
        print(f"warning  graph/sys/mdata/system.idx lists {count} picture packs, the game has room for {most}: its music select may crash")
        return 0
    struct.pack_into("<H", idx, 6, most)
    idx[0x18 + most * 0x20:0x18 + count * 0x20] = bytes((count - most) * 0x20)
    try:
        if not os.path.exists(path + ".orig"):
            shutil.copy2(path, path + ".orig")
        with open(path, "wb") as fh:
            fh.write(idx)
    except OSError as e:
        print(f"warning  graph/sys/mdata/system.idx lists {count} picture packs and couldn't be repaired ({e.strerror}): the music select crashes")
        return 0
    return count - most


def ingest_pc(args, game: dict, program: str, data: str) -> int:
    """A PC game: its folder is read where it is (several GB); hiraku-pc copies the program folder
    into the save folder to run it, with HIRAKU's DLLs (runtime/pc/host.cpp)."""
    gid, pc = game["id"], game["pc"]
    outdir = os.path.join(args.out, gid)
    os.makedirs(outdir, exist_ok=True)
    lines = ["core=pc", f"family={game.get('family', 'pcpopn')}", f"exe={pc['exe']}", f"program={program}",
             f"data={data}", f"drive={pc.get('drive', 'D:' + chr(92) + gid)}", f"save_drive={pc.get('save_drive', 'E:' + chr(92))}"]
    lines += [f"{k}={pc[k]}" for k in ("save_drive2", "data_as", "board", "io", "security") if k in pc]
    if pc.get("map_drive"):   # the game names its whole drive, not only its data (runtime/pc/core.cpp)
        lines.append("map_drive=1")
    if "sidcode" in pc:   # the cabinet's software id: the model's, the revision's letter added (JAD: D),
        sid = pc["sidcode"]   # or from GOLD on the revision's folder, a date (2007072301). A code already
        if not sid.rsplit(":", 1)[-1].isdigit():   # ending in its date is complete (the China games: modules is no revision)
            rev = os.path.basename(program)
            sid += f":{rev if rev.isdigit() else rev[-1:].upper()}"
        lines.append(f"sidcode={sid}")
    with open(os.path.join(outdir, "machine.txt"), "w") as fh:
        fh.write("\n".join(lines) + "\n")
    print(f"game     {gid}: {game.get('title', gid)} (a PC game)")
    print(f"program  {program}")
    print(f"data     {data} (read where it is{'' if data.startswith(os.path.abspath(args.out)) else ': keep it there'})")
    for d in sound_lists(data):
        print(f"repaired sd_data/{d}/owl.bin (the song's sound list, missing from the dump: made from its files)")
    if (n := picture_packs(data, gid)):
        print(f"repaired graph/sys/mdata/system.idx ({n} picture pack{'s' if n > 1 else ''} past the game's room left out, "
              "as the cabinet's; the original kept as system.idx.orig)")
    print(f"OK       dumps/{gid}/machine.txt")
    return 0


def ingest_rest(args) -> int:
    """main's inputs past the Konami Python 1 games: Python 2, else MAME sets, CHDs, disc images."""
    # Konami Python 2: each .py2 given, or in a folder given (at any depth: a collection's folder)
    py2, used = [f for f in args.inputs if f.lower().endswith(".py2")], set()
    for f in args.inputs:
        if os.path.isdir(f) and (found := descriptors(f, ".py2")):
            py2 += found
            used.add(f)
    if py2:
        rc = 0
        for f in dict.fromkeys(os.path.abspath(f) for f in py2):
            rc |= ingest_python2(args, f)
        # the other files given with them (a MAME set, its CHD: the game's own told so, others added)
        args.inputs = [f for f in args.inputs if f not in used and not f.lower().endswith(".py2")]
        if not args.inputs:
            return rc
        print()
        return rc | ingest_rest(args)
    # several games at once: each on its own (a set given or forced by hand: all of it is one game)
    if not (args.romset or args.game or args.hdd or args.dvd or args.cd2):
        groups = split_by_game(args.inputs)
        if len(groups) > 1 or groups[0][0]:
            if len(groups) > 1:
                print(f"games    {len(groups)} given: each added in turn")
            # every set given, for each game: a clone's parent may be another game's set, anywhere
            args.sets_given = [f for _, g in groups for f in g if f.lower().endswith(ARCHIVES) or os.path.isdir(f)]
            rc = 0
            for i, (gid, g) in enumerate(groups):
                print()
                MOVED.clear()   # the games before are added, or have put their own files back: theirs stay
                one = copy.copy(args)
                one.game = gid   # (a merged set's clone: its archive's name is its parent's)
                # --place move: an archive several of these games read moves with the last of them
                one.sets_later = {os.path.abspath(f) for _, later in groups[i + 1:] for f in later}
                rc |= ingest_auto(one, g)
            return rc
    return ingest_auto(args, args.inputs)


def eemall_shop(started: float, rc: int) -> int:
    """The ee'MALL station's shop (tools/eemall_catalogue.py) made again when it isn't what the
    installed games make: the station, pop'n 12 or pop'n 13 added by this run (their machine.txt is
    newer than the shop), or a shop missing since an older HIRAKU (0.16.0's packages had no tool).
    What the tool did is said in its own words; its failure is said, never the add's"""
    if not os.path.exists(os.path.join(ROOT, "dumps", "eemall", "machine.txt")) and \
            not any(os.path.exists(os.path.join(ROOT, "dumps", g, "machine.txt")) and
                    os.path.getmtime(os.path.join(ROOT, "dumps", g, "machine.txt")) >= started for g in ("popn12", "popn13")):
        return rc
    done = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "eemall_catalogue.py"), "--if-stale", "--quiet"],
                          capture_output=True, text=True, encoding="utf-8", errors="replace",
                          env=dict(os.environ, PYTHONUTF8="1", PYTHONIOENCODING="utf-8"))
    said = [l.removeprefix("eemall_catalogue: ") for l in (done.stdout + done.stderr).splitlines() if l.strip()]
    if done.returncode != 0:
        print(f"eemall   the ee'MALL shop NOT made: {said[-1] if said else 'tools/eemall_catalogue.py failed'}")
    for line in said if done.returncode == 0 else []:
        print(f"eemall   the ee'MALL shop: {line}")
    return rc


if __name__ == "__main__":
    try:
        _started = time.time() - 1
        sys.exit(eemall_shop(_started, main()))
    except Exception as e:   # (not SystemExit) a fault half way: say so as a game that failed does, files back
        import traceback
        traceback.print_exc()
        undo_moves()
        print(f"ERROR    {type(e).__name__}: {e}")
        sys.exit(1)
