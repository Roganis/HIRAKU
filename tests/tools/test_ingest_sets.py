#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/ingest.py and the forms MAME sets come in, for games that are versions of another (clones):

- a split set holds a clone's own ROMs only; those it shares with its parent are in the parent's
  archive under the parent's names. Given alone, the error names the parent's archive; the parent
  is found beside the set, among the files given, and in the folder of the parent game added
  before (its set moved there by --place move), where a clone's disk shared with it is found too;
- a merged set holds the parent and its clones in one archive under the parent's name: each
  version whose disk is given is added, with its own disk;
- a Firebeat set's folder with two versions' program CDs (MAME keeps a clone's disc in its
  parent's folder): the CD of the game the set names is taken, not the first by name, and a
  program no game has is refused with its MAME set named, not kept as "unknown-<sha1>";
- a Konami GS game (ddrkids): its set and its CompactFlash card (a hard disk CHD) in any order, or
  a folder holding both; the card alone waits for the set; read in place or extracted, with the
  card's geometry from the CHD either way.

Made-up files: ROMs of zeros whose last four bytes give them the size and CRC-32 MAME's list has
for the name (what the set tables go by), tiny disks under MAME's disk names. No game data.

    tests/tools/test_ingest_sets.py [hiraku-chdcat]      exit 0 when all hold
"""
import hashlib, os, shutil, struct, subprocess, sys, tempfile, types, zipfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(HERE, "..", "..", "tools")
INGEST = os.path.join(TOOLS, "ingest.py")
sys.path.insert(0, TOOLS)
import mameset  # noqa: E402

T = tempfile.mkdtemp(prefix="hk-sets-")
ENV = dict(os.environ, HK_CHD_TOOL="chdcat", **({"HK_CHDCAT": sys.argv[1]} if len(sys.argv) > 1 else {}))
failed = 0


def check(ok, what, log=""):
    global failed
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok and log:
        print("      " + str(log).replace("\n", "\n      "))
    failed += not ok


TABLE = [0] * 256
for _i in range(256):
    _c = _i
    for _ in range(8):
        _c = (_c >> 1) ^ 0xEDB88320 if _c & 1 else _c >> 1
    TABLE[_i] = _c


def made_up(size: int, crc: str) -> bytes:
    """`size` bytes, zeros but for the last four, whose CRC-32 is `crc`."""
    body = bytes(size - 4)
    state = zlib.crc32(body) ^ 0xFFFFFFFF
    want = int(crc, 16) ^ 0xFFFFFFFF
    for _ in range(4):   # the register four bytes back
        i = next(k for k in range(256) if TABLE[k] >> 24 == want >> 24)
        want = ((want ^ TABLE[i]) << 8 | i) & 0xFFFFFFFF
    data = body + struct.pack("<I", want ^ state)
    assert zlib.crc32(data) == int(crc, 16)
    return data


def write_zip(path, files):
    """files: [(name in the archive, size, crc)]"""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for n, size, crc in files:
            z.writestr(n, made_up(size, crc))
    return path


def split_set(folder, name):
    return write_zip(os.path.join(folder, name + ".zip"), mameset.own_roms(name))


def merged_set(folder, parent, clones):
    files = list(mameset.own_roms(parent))
    for c in clones:
        files += [(f"{c}/{f}", s, crc) for f, s, crc in mameset.own_roms(c)]
    return write_zip(os.path.join(folder, parent + ".zip"), files)


def tiny_hd_chd(path, seed):
    """An uncompressed CHD v5 of a hard disk of 16 sectors (its geometry in a GDDD tag)."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    unit, hunk = 512, 4096
    data = bytes([seed]) * (2 * hunk)
    hunks = len(data) // hunk
    meta = b"CYLS:2,HEADS:1,SECS:8,BPS:512\0"
    meta_off = 124 + 4 * hunks
    data_off = -(-(meta_off + 16 + len(meta)) // hunk) * hunk
    sha = hashlib.sha1(data).digest()
    out = b"MComprHD" + struct.pack(">II4IQQQII", 124, 5, 0, 0, 0, 0, len(data), 124, meta_off, hunk, unit) + sha + sha + b"\0" * 20
    out += b"".join(struct.pack(">I", data_off // hunk + i) for i in range(hunks))
    out += b"GDDD" + struct.pack(">IQ", (1 << 24) | len(meta), 0) + meta
    with open(path, "wb") as fh:
        fh.write(out + b"\0" * (data_off - len(out)) + data)
    return path


def machine(out, game):
    try:
        with open(os.path.join(out, game, "machine.txt")) as fh:
            return dict(l.rstrip("\n").split("=", 1) for l in fh if "=" in l)
    except OSError:
        return {}


def ingest(out, *a):
    p = subprocess.run([sys.executable, "-I", INGEST, "--copy-chd", "--out", out, *a], capture_output=True, text=True, env=ENV)
    return p.returncode, p.stdout + p.stderr


def crc_of(path):
    with open(path, "rb") as fh:
        return f"{zlib.crc32(fh.read()):08x}"


try:
    # ---- beatstage 4th MIX (bs4thmix), a version of beatmania 4th MIX (bm4thmix): four ROMs shared
    shared = [r for r in mameset.load()["bs4thmix"]["roms"] if len(r) > 3]
    check(len(shared) == 4 and mameset.kept_in("bs4thmix", shared[0][0]) == ("bm4thmix", shared[0][3]),
          "MAME's list: bs4thmix shares four ROMs with bm4thmix, kept there under bm4thmix's names")
    check(mameset.kept_in("bs4thmix", "847kaa01.6a") is None, "MAME's list: its own ROMs are kept nowhere else")

    # the clone's split set alone: one ERROR line, saying which archive is needed
    alone = os.path.join(T, "alone")
    out = os.path.join(T, "dumps1")
    rc, log = ingest(out, split_set(alone, "bs4thmix"), tiny_hd_chd(os.path.join(alone, "847kaa01.chd"), 1))
    err = [l for l in log.splitlines() if l.startswith("ERROR")]
    check(rc == 1 and len(err) == 1 and "bm4thmix.zip" in err[0] and "847kaa03.19a" in err[0] and "847jaa03.19a" in err[0],
          "a clone's split set alone: the error names the parent's archive and the ROMs kept there", log)
    check(not machine(out, "bs4thmix"), "a clone's split set alone: not added")

    # its parent's set beside it, as in a MAME rompath (the clone's disk in the parent's folder)
    roms = os.path.join(T, "roms")
    split_set(roms, "bm4thmix")
    rc, log = ingest(out, split_set(roms, "bs4thmix"), tiny_hd_chd(os.path.join(roms, "bm4thmix", "847kaa01.chd"), 1))
    m = machine(out, "bs4thmix")
    rom = os.path.join(out, "bs4thmix", "rom", "847kaa03.19a")
    check(rc == 0 and m.get("hdd") == "847kaa01.chd" and m.get("sprites", "").startswith("847kaa03.19a"),
          "the parent's set beside it: added", log)
    check(os.path.exists(rom) and crc_of(rom) == shared[0][2], "the parent's set beside it: the shared ROM under the clone's name, by size and CRC")

    # the parent's set given with it from another folder
    out = os.path.join(T, "dumps2")
    rc, log = ingest(out, os.path.join(alone, "bs4thmix.zip"), os.path.join(alone, "847kaa01.chd"), os.path.join(roms, "bm4thmix.zip"))
    check(machine(out, "bs4thmix").get("hdd") == "847kaa01.chd" and "ERROR    the set lacks" not in log,
          "the parent's set given with it, from another folder: added", log)

    # the parent added first and moved into HIRAKU's folder (the launcher's "Move"), then the clone:
    # the parent's archive is no longer beside it (a folder of its name is: the CHDs')
    out = os.path.join(T, "dumps3")
    rp = os.path.join(T, "rompath")
    split_set(rp, "bm4thmix"), split_set(rp, "bs4thmix")
    tiny_hd_chd(os.path.join(rp, "bm4thmix", "847jaa11.chd"), 2), tiny_hd_chd(os.path.join(rp, "bm4thmix", "847kaa01.chd"), 1)
    rc, log = ingest(out, "--place", "move", os.path.join(rp, "bm4thmix.zip"), os.path.join(rp, "bm4thmix", "847jaa11.chd"))
    check(rc == 0 and not os.path.exists(os.path.join(rp, "bm4thmix.zip")) and machine(out, "bm4thmix").get("hdd") == "847jaa11.chd",
          "the parent added with --place move: its set gone from the rompath", log)
    rc, log = ingest(out, "--place", "move", os.path.join(rp, "bs4thmix.zip"), os.path.join(rp, "bm4thmix", "847kaa01.chd"))
    check(rc == 0 and machine(out, "bs4thmix").get("hdd") == "847kaa01.chd" and len([l for l in log.splitlines() if l.startswith("game ")]) == 2,
          "then the clone's split set: added, the shared ROMs from the parent game's folder", log)

    # ---- a merged set: the parent and its clones in one archive, the clones' own ROMs in folders
    out = os.path.join(T, "dumps4")
    mg = os.path.join(T, "merged")
    merged_set(mg, "bm4thmix", ["bs4thmix"])
    tiny_hd_chd(os.path.join(mg, "bm4thmix", "847jaa11.chd"), 2), tiny_hd_chd(os.path.join(mg, "bm4thmix", "847kaa01.chd"), 1)
    rc, log = ingest(out, os.path.join(mg, "bm4thmix.zip"), os.path.join(mg, "bm4thmix"))
    a, b = machine(out, "bm4thmix"), machine(out, "bs4thmix")
    check(rc == 0 and a.get("hdd") == "847jaa11.chd" and b.get("hdd") == "847kaa01.chd",
          "a merged set and both disks: the parent and the clone added, each with its own disk", log)
    check(a.get("program") == "847jaa01.6a,847jaa02.8a" and b.get("program") == "847kaa01.6a,847kaa02.8a" and
          not os.path.exists(os.path.join(out, "bm4thmix", "rom", "847kaa01.6a")) and
          os.path.exists(os.path.join(out, "bs4thmix", "rom", "847kaa06.24a")),
          "a merged set: each game's own program, the other version's own ROMs left out of the parent's", log)
    out = os.path.join(T, "dumps5")
    rc, log = ingest(out, os.path.join(mg, "bm4thmix.zip"), os.path.join(mg, "bm4thmix", "847kaa01.chd"))
    check(rc == 0 and machine(out, "bs4thmix").get("hdd") == "847kaa01.chd" and not machine(out, "bm4thmix") and
          not any(l.startswith("ERROR") for l in log.splitlines()),
          "a merged set and the clone's disk alone: the clone added, the parent left with a note", log)

    # ---- beatmania 3rd MIX EA-A (bm3rdmixe) reads its parent's disk (MAME: in the parent's folder)
    out = os.path.join(T, "dumps6")
    r3 = os.path.join(T, "roms3")
    split_set(r3, "bm3rdmix"), split_set(r3, "bm3rdmixe"), split_set(r3, "bm3rdmixa")
    tiny_hd_chd(os.path.join(r3, "bm3rdmix", "825jab11.chd"), 3), tiny_hd_chd(os.path.join(r3, "bm3rdmix", "825jaa11.chd"), 4)
    rc, log = ingest(out, os.path.join(r3, "bm3rdmix.zip"), os.path.join(r3, "bm3rdmix"))
    check(rc == 0 and machine(out, "bm3rdmix").get("hdd") == "825jab11.chd",
          "a parent's set and its folder holding a clone's disk too: its own disk taken (not the first by name)", log)
    rc, log = ingest(out, os.path.join(r3, "bm3rdmixe.zip"))
    check(rc == 0 and machine(out, "bm3rdmixe").get("hdd") == "825jab11.chd" and
          os.path.exists(os.path.join(out, "bm3rdmixe", "825jab11.chd")),
          "a clone's set alone, its disk the parent's, the parent added before: the disk from the parent's folder", log)
    rc, log = ingest(out, os.path.join(r3, "bm3rdmixa.zip"), os.path.join(r3, "bm3rdmix", "825jaa11.chd"))
    check(rc == 0 and machine(out, "bm3rdmixa").get("hdd") == "825jaa11.chd", "a clone with a disk of its own, kept in the parent's folder: added", log)

    # ---- Konami GS (ddrkids): the set and the CompactFlash card's CHD
    gs = os.path.join(T, "gs")
    zipp = split_set(gs, "ddrkids")
    card = tiny_hd_chd(os.path.join(gs, "ddrkids", "gqan4_b-005.chd"), 5)
    out = os.path.join(T, "dumps9")
    rc, log = ingest(out, card)
    err = [l for l in log.splitlines() if l.startswith("ERROR")]
    check(rc == 1 and len(err) == 1 and "ddrkids.zip" in err[0] and not machine(out, "ddrkids") and
          os.path.exists(os.path.join(out, "ddrkids", "gqan4_b-005.chd")), "Konami GS: the card alone waits for the set", log)
    rc, log = ingest(out, zipp)
    m = machine(out, "ddrkids")
    check(rc == 0 and m.get("core") == "konamigs" and m.get("cf") == "gqan4_b-005.chd" and m.get("cf_chs") == "2,1,8" and
          m.get("program") == "gqan4-a.u17" and m.get("rtc") == "nvram.u9" and m.get("dsw") == "0x0b03",
          "Konami GS: then the set on its own: added, the card's geometry from its CHD", log)
    out = os.path.join(T, "dumps10")
    rc, log = ingest(out, card, zipp)
    check(rc == 0 and machine(out, "ddrkids").get("cf") == "gqan4_b-005.chd", "Konami GS: the card before the set: added", log)
    out = os.path.join(T, "dumps11")
    both = os.path.join(T, "gsboth")
    os.makedirs(both)
    shutil.copy(zipp, both), shutil.copy(card, both)
    rc, log = ingest(out, both)
    check(rc == 0 and machine(out, "ddrkids").get("cf_chs") == "2,1,8", "Konami GS: a folder holding both: added", log)
    out = os.path.join(T, "dumps12")
    p = subprocess.run([sys.executable, "-I", INGEST, "--out", out, zipp, card], capture_output=True, text=True, env=ENV)
    m = machine(out, "ddrkids")
    img = os.path.join(out, "ddrkids", m.get("cf", "-"))
    check(p.returncode == 0 and m.get("cf", "").endswith(".img") and m.get("cf_chs") == "2,1,8" and
          os.path.getsize(img) == 2 * 4096, "Konami GS: extracted, the raw card with the CHD's geometry", p.stdout + p.stderr)

    # ---- Firebeat: which program CD, and a program no game has (the unpacking stood in for)
    import ingest as ing  # noqa: E402
    games = {g["id"]: g for g in ing.all_games()}
    anm2 = games["popnanm2"]
    fb = os.path.join(T, "fb", "popnanm2")
    os.makedirs(fb)
    for n in ("a02jaa01.cue", "a02jac01.cue"):   # another version's CD first by name, then the game's
        open(os.path.join(fb, n), "w").write(f'FILE "{n[:-4]}.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n')
        open(os.path.join(fb, n[:-4] + ".bin"), "wb").write(b"\0" * 2352)
    romset = write_zip(os.path.join(T, "fb", "popnanm2.zip"), mameset.own_roms("popnanm2"))
    programs = {"a02jaa01.cue": ("5" * 40, None), "a02jac01.cue": (anm2["program"]["sha1"], anm2)}
    ing.disc_program = lambda p: programs.get(os.path.basename(p))
    took = {}

    def stand_in(args):
        took.update(disc=os.path.basename(args.disc), cd2=args.cd2, hint=(args.hint_game or {}).get("id"))
        return 0

    real_firebeat, ing.ingest_firebeat = ing.ingest_firebeat, stand_in
    args = types.SimpleNamespace(out=os.path.join(T, "dumps7"), romset=None, game=None, hdd=None, dvd=None, cd2=None,
                                 keep_chd=False, copy_chd=True, place=None, keep_unknown=False, exe=None, disc=None)
    rc = ing.ingest_auto(args, [romset, fb])
    check(rc == 0 and took == {"disc": "a02jac01.cue", "cd2": None, "hint": "popnanm2"},
          "two versions' program CDs in the set's folder: the game's own taken, the other not its second disc", took)
    ing.ingest_firebeat = real_firebeat

    said = ing.unknown_program(types.SimpleNamespace(disc="a02jaa01.cue", exe=None, disc_name="a02jaa01", hint_game=anm2), "5" * 40)
    check("popnanm2ja" in said and "a02jac01.chd" in said and "popnanm2" in said,
          "a program no game has: the error names the MAME set whose CD it is, and the CD the game wants", said)
    exe = os.path.join(T, "fb", "FIREBEAT.EXE")
    open(exe, "wb").write(b"made up")
    ing.fbexe.unpack_exe = lambda data: ing.fbexe.Program(b"a program no game has", 0x80000000, 0x80003000, False)
    out = os.path.join(T, "dumps8")
    args = types.SimpleNamespace(out=out, exe=exe, disc=None, check=None, romset=None, hdd=None, dvd=None, cd2=None, keep_unknown=False)
    rc = ing.ingest_firebeat(args)
    check(rc == ing.UNKNOWN_PROGRAM and not os.path.exists(out), "a program no game has: refused, no unknown-<sha1> folder made")
    args.keep_unknown = True
    rc = ing.ingest_firebeat(args)
    check(rc == 0 and any(d.startswith("unknown-") for d in os.listdir(out)), "--keep-unknown: kept as unknown-<sha1> (bringing a game up)")
finally:
    shutil.rmtree(T, ignore_errors=True)

print("test_ingest_sets: " + ("all passed" if not failed else f"{failed} FAILED"))
sys.exit(1 if failed else 0)
