#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/ingest.py and a Konami Python game given by its MAME set or CHD name: it is added from its
descriptor (.py2, .py1) beside them or in a folder given, at any depth; without one, the error says
what the game is added from, and never calls it a Firebeat game (which a Firebeat game without its
program CD still is). Nothing of a Python game's CHD is extracted. A Python 2 game without its .py2
is added from MAME's set and CHD (each file told by its name and size), or the error names each
file missing; --write-py2 writes a .py2 for a folder's files. Made-up files only: sets of zeros
named like MAME's, tiny CHDs under the disks' names (an APA partition name in the hard disk's
first sector), a .py2 naming a disk of zeros; no game data.

    tests/tools/test_ingest_python_set.py [--no-chd]      exit 0 when all hold

--no-chd leaves out the cases that read a hard disk CHD (through libchdr_mini and hiraku-chdcat),
each said by a "skip" line: for a cross build, whose libchdr_mini and hiraku-chdcat this machine's
Python can't use. Without it a missing library is a failure.
"""
import hashlib, os, shutil, struct, subprocess, sys, tempfile, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
INGEST = os.path.join(HERE, "..", "..", "tools", "ingest.py")
T = tempfile.mkdtemp(prefix="hk-pyset-")
failed = 0
NO_CHD = "--no-chd" in sys.argv[1:]


def check(ok, what, log=""):
    global failed
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok and log:
        print("      " + log.replace("\n", "\n      "))
    failed += not ok


def reads_chd(what):
    """whether the cases reading a hard disk CHD are run; with --no-chd they are said to be left out"""
    if NO_CHD:
        print("skip  " + what)
    return not NO_CHD


def tiny_chd(path, frames=16):
    """An uncompressed CHD v5 (one CD track of 16 frames): only its name and header are read here."""
    unit, hunk = 2448, 2448 * 8
    data = b"".join(bytes([i & 0xff]) * 2352 + b"\0" * 96 for i in range(frames))
    data += b"\0" * (-len(data) % hunk)
    hunks = len(data) // hunk
    meta = b"TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:%d PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0\0" % frames
    meta_off = 124 + 4 * hunks
    data_off = -(-(meta_off + 16 + len(meta)) // hunk) * hunk
    sha = hashlib.sha1(data).digest()
    out = b"MComprHD" + struct.pack(">II4IQQQII", 124, 5, 0, 0, 0, 0, len(data), 124, meta_off, hunk, unit) + sha + sha + b"\0" * 20
    out += b"".join(struct.pack(">I", data_off // hunk + i) for i in range(hunks))
    out += b"CHT2" + struct.pack(">IQ", (1 << 24) | len(meta), 0) + meta
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, "wb").write(out + b"\0" * (data_off - len(out)) + data)
    return path


def empty_set(path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("readme.txt", b"made up")
    return path


def py2_beside(folder, name="drmnvj"):
    """a .py2 naming a disk of zeros (no Konami partition: ingest stops there) and an HDD ID"""
    open(os.path.join(folder, "disk.img"), "wb").write(b"\0" * 4096)
    open(os.path.join(folder, "hdd_id.bin"), "wb").write(b"\0" * 128)
    with open(os.path.join(folder, name + ".py2"), "w") as f:
        f.write("[Game]\nName=Made up\nHddImagePath=disk.img\nHddIdPath=hdd_id.bin\n")


def hdd_chd(path, partition="PC.KNAC_00001.00672.E02-JA"):
    """An uncompressed hard disk CHD v5 whose first sector is one APA partition header (the game's
    partition: what tells a Python 2 game), the rest zeros"""
    unit, hunk = 512, 4096
    s0 = bytearray(512)
    s0[4:8] = b"APA\0"
    s0[16:16 + len(partition)] = partition.encode()
    data = bytes(s0) + b"\0" * (hunk * 2 - 512)
    hunks = len(data) // hunk
    meta = b"CYLS:1,HEADS:1,SECS:16,BPS:512\0"
    meta_off = 124 + 4 * hunks
    data_off = -(-(meta_off + 16 + len(meta)) // hunk) * hunk
    sha = hashlib.sha1(data).digest()
    out = b"MComprHD" + struct.pack(">II4IQQQII", 124, 5, 0, 0, 0, 0, len(data), 124, meta_off, hunk, unit) + sha + sha + b"\0" * 20
    out += b"".join(struct.pack(">I", data_off // hunk + i) for i in range(hunks))
    out += b"GDDD" + struct.pack(">IQ", (1 << 24) | len(meta), 0) + meta
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, "wb").write(out + b"\0" * (data_off - len(out)) + data)
    return path


def mame_set(path, code="gee02jaa", white="gee02jaa", skip=(), bios=False):
    """a Python 2 set as MAME names its files (zeros of MAME's sizes); skip: names left out"""
    files = {"ps2_nvram": 1024, "ps2_hdd_id": 128, f"ds2430_black_{code}.bin": 40, f"ds2430_white_{white}.bin": 40}
    files = {n: s for n, s in files.items() if n not in skip}
    if bios:
        files["ps2-0190j-20030822.bin"] = 4 << 20
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with zipfile.ZipFile(path, "w") as z:
        for n, s in files.items():
            z.writestr(n, b"\0" * s)
    return path


def keys_folder(path):
    """the four key files Python 2 needs, zeros of their sizes"""
    os.makedirs(path, exist_ok=True)
    for k, s in (("civ", 8), ("cks", 96), ("eks", 1024), ("kek", 16)):
        open(os.path.join(path, k + ".bin"), "wb").write(b"\0" * s)
    return path


def machine(out, gid):
    with open(os.path.join(out, gid, "machine.txt")) as f:
        return dict(l.rstrip("\n").split("=", 1) for l in f if "=" in l)


def ingest(out, *inputs):
    p = subprocess.run([sys.executable, "-I", INGEST, "--copy-chd", "--out", out, *inputs], capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def errors(log):
    return [l for l in log.splitlines() if l.startswith("ERROR")]


try:
    out = os.path.join(T, "dumps")
    # (a) Python 2: MAME's set and CHD, no .py2 anywhere: one error naming the game and the .py2
    a = os.path.join(T, "a")
    rc, log = ingest(out, empty_set(os.path.join(a, "drmnvj.zip")), tiny_chd(os.path.join(a, "e02_jaa_2005050201.chd")))
    err = errors(log)
    check(rc == 1 and len(err) == 1 and "DrumMania V (drmnvj) is a Konami Python 2 game" in err[0]
          and "from its .py2 file" in err[0] and "Missing: the disk's ID (ps2_hdd_id, 128 bytes); the console's NVRAM "
          "(ps2_nvram, 1024 bytes); the black dongle (ds2430_black_gee02jaa.bin, 40 bytes); the white dongle "
          "(ds2430_white_gee02jaa.bin, 40 bytes)." in err[0] and "the hard disk" not in err[0]
          and "drmnvj.py2 holding the lines: [Game] | HddImagePath=e02_jaa_2005050201.chd | HddIdPath=ps2_hdd_id | "
          "NvRamPath=ps2_nvram | DongleBlackPath=ds2430_black_gee02jaa.bin | DongleWhitePath=ds2430_white_gee02jaa.bin" in err[0]
          and "kpython2.zip" in err[0], f"(a) an empty set + CHD: each file missing named (exit {rc}, {err})", log)
    check("Firebeat" not in log, "(a) not called a Firebeat game", log)
    check(not any(n.endswith((".img", ".part")) for _, _, ns in os.walk(out) for n in ns) if os.path.isdir(out) else True,
          "(a) nothing extracted from the CHD")
    # ... and the CHD alone: told by its name all the same
    rc, log = ingest(out, os.path.join(a, "e02_jaa_2005050201.chd"))
    check(rc == 1 and "(drmnvj) is a Konami Python 2 game" in log and "Missing: the disk's ID" in log and "Firebeat" not in log,
          f"(a) the CHD alone: exit {rc}", log)

    # (b) the same with a .py2 beside them: the .py2 is read (and its made-up disk then refused)
    b = os.path.join(T, "b")
    zb, cb = empty_set(os.path.join(b, "drmnvj.zip")), tiny_chd(os.path.join(b, "e02_jaa_2005050201.chd"))
    py2_beside(b)
    rc, log = ingest(out, zb, cb)
    check("found    drmnvj.py2 beside the files given" in log and "no Konami game partition" in log and "Firebeat" not in log,
          f"(b) a .py2 beside the set: read (exit {rc})", log)
    # ... the three files given at once: the .py2 read once
    rc, log = ingest(out, os.path.join(b, "drmnvj.py2"), zb, cb)
    check(log.count("no Konami game partition") == 1 and "Firebeat" not in log and "is a Konami Python 2 game" not in log,
          f"(b) .py2, set and CHD given together: the .py2 read once (exit {rc})", log)

    # (c) a Firebeat game's set without its program CD: still the Firebeat line
    rc, log = ingest(out, empty_set(os.path.join(T, "c", "bm3.zip")))
    err = errors(log)
    check(rc == 1 and len(err) == 1 and "bm3 is a Firebeat game: its program CD is needed" in err[0], f"(c) Firebeat: exit {rc}, {err}", log)

    # (d) a folder holding the set's folder (the .py2 two levels down, with the set and the CHD):
    # the .py2 is found and read, nothing else said about the set
    d = os.path.join(T, "d", "collection")
    sub = os.path.join(d, "drmnvj")
    empty_set(os.path.join(sub, "drmnvj.zip"))
    tiny_chd(os.path.join(sub, "e02_jaa_2005050201.chd"))
    py2_beside(sub)
    rc, log = ingest(out, d)
    check(log.count("no Konami game partition") == 1 and "Firebeat" not in log and "which game" not in log,
          f"(d) a collection's folder: its .py2 read (exit {rc})", log)
    rc, log = ingest(out, sub)
    check(log.count("no Konami game partition") == 1 and "Firebeat" not in log, f"(d) the set's own folder: its .py2 read (exit {rc})", log)

    # ... a collection with a Python 1 game's .py1 and a Python 2 game's .py2: each read
    f = os.path.join(T, "f")
    os.makedirs(os.path.join(f, "popn9"))
    open(os.path.join(f, "popn9", "popn9.py1"), "w").write("[Game]\nName=Made up\nHddImagePath=nodisk.chd\n")
    os.makedirs(os.path.join(f, "drmnvj"))
    py2_beside(os.path.join(f, "drmnvj"))
    rc, log = ingest(out, f)
    check("HddImagePath = nodisk.chd: no such file" in log and "no Konami game partition" in log,
          f"(d) a folder with a .py1 and a .py2: both read (exit {rc})", log)

    # (e) Python 1: MAME's set alone, no .py1: the Python 1 line, not Firebeat
    rc, log = ingest(out, empty_set(os.path.join(T, "e", "popn9.zip")))
    err = errors(log)
    check(rc == 1 and len(err) == 1 and "(popn9) is a Konami Python game" in err[0] and ".py1" in err[0] and "Firebeat" not in log,
          f"(e) Python 1 set alone: exit {rc}, {err}", log)

    # (f) a descriptor that can't be read: said by its lines, never as an exception's name
    g = os.path.join(T, "g")
    os.makedirs(g)

    def bad(name, data):
        path = os.path.join(g, name)
        open(path, "wb").write(data)
        rc, log = ingest(out, path)
        return rc, log, errors(log)

    rc, log, err = bad("lines.py2", b"[Game]\nName=Made up\nHddImagePath=disk.img\nput the files here\nNvRamPath\n")
    check(rc == 1 and "ParsingError" not in log and "Traceback" not in log and len(err) == 3
          and "line 4 is not \"Key=value\": 'put the files here'" in err[0] and "line 5 is not \"Key=value\": 'NvRamPath'" in err[1]
          and "a .py2 is a small text file" in err[2], f"(f) lines that aren't Key=value: each named (exit {rc})", log)
    rc, log, err = bad("nohead.py2", b"HddImagePath=x.chd\n[Game]\n")
    check(rc == 1 and "Error" not in log.replace("ERROR", "") and "line 1 comes before any \"[Game]\" line" in err[0],
          f"(f) a line before [Game]: said (exit {rc})", log)
    rc, log, err = bad("other.py2", b"[Other]\nA=1\n")
    check(rc == 1 and 'no "[Game]" line' in err[0], f"(f) no [Game]: said (exit {rc})", log)
    rc, log, err = bad("binary.py2", bytes(range(256)) * 2)
    check(rc == 1 and "not a text file" in err[0] and "Traceback" not in log, f"(f) not text: said (exit {rc})", log)
    rc, log, err = bad("lines.py1", b"[Game]\nName=Made up\nloose words\n")
    check(rc == 1 and "line 3 is not \"Key=value\"" in err[0] and "a .py1 is a small text file" in err[-1], f"(f) a .py1 the same (exit {rc})", log)
    # ... as an editor may save it: a UTF-8 mark with CRLF lines, UTF-16 with its mark: read as any other
    for name, data in (("mark.py2", b"\xef\xbb\xbf[Game]\r\nHddImagePath=nodisk.chd\r\n"),
                       ("wide.py2", "[Game]\r\nHddImagePath=nodisk.chd\r\n".encode("utf-16"))):
        rc, log, err = bad(name, data)
        check(rc == 1 and len(err) == 1 and "HddImagePath = nodisk.chd: no such file (looked for " in err[0]
              and os.path.join(g, "nodisk.chd") in err[0], f"(f) {name}: read, its missing file said with where it was looked for", log)

    # (h) Python 2 from MAME's set and CHD, no .py2: each file found by its name and size, the game
    # added (it waits for the keys, which no set has); the BIOS from kpython2.zip beside the set
    if reads_chd("(h) set + CHD, no .py2: added, its keys dropped, the CHD alone in a rompath, their folder dropped"):
        h = os.path.join(T, "h", "roms")
        out_h = os.path.join(T, "h", "dumps")
        zh = mame_set(os.path.join(h, "drmnvj.zip"))
        mame_set(os.path.join(h, "kpython2.zip"), skip=("ps2_nvram", "ps2_hdd_id", "ds2430_black_gee02jaa.bin",
                                                        "ds2430_white_gee02jaa.bin"), bios=True)
        ch = hdd_chd(os.path.join(h, "drmnvj", "e02_jaa_2005050201.chd"))
        rc, log = ingest(out_h, zh, ch)
        err = errors(log)
        check(rc == 1 and "the game is added from them, no .py2 needed" in log and "py2      NvRamPath=ps2_nvram" in log
              and "partition E02-JA" in log and "KEPT     the BIOS" in log and len(err) == 1 and "MagicGate key files" in err[0]
              and os.path.exists(os.path.join(out_h, "drmnvj", "machine.pending")), f"(h) set + CHD: added, waits for the keys (exit {rc})", log)
        rc, log = ingest(out_h, keys_folder(os.path.join(T, "h", "keys")))
        m = machine(out_h, "drmnvj") if os.path.exists(os.path.join(out_h, "drmnvj", "machine.txt")) else {}
        check(rc == 0 and m.get("hdd") == "e02_jaa_2005050201.chd" and m.get("hdd_id") == "rom/ps2_hdd_id"
              and m.get("nvram") == "rom/ps2_nvram" and m.get("dongle_black") == "rom/ds2430_black_gee02jaa.bin"
              and m.get("dongle_white") == "rom/ds2430_white_gee02jaa.bin" and m.get("game_id") == "GEE02JAA"
              and "ilink_id" not in m and m.get("bios") == "bios/ps2-0190j-20030822.bin",
              f"(h) the keys dropped: machine.txt as from a .py2 ({m})", log)
        check(not any(n.startswith(".py2-") for n in os.listdir(out_h)), "(h) nothing left of the set's unpacked files")
        # ... the CHD alone, in its set's folder beside the set (a MAME rompath): the set found beside it
        out_h2 = os.path.join(T, "h", "dumps2")
        rc, log = ingest(out_h2, ch, os.path.join(T, "h", "keys"))
        check("no .py2 needed" in log and os.path.exists(os.path.join(out_h2, "drmnvj", "machine.txt")),
              f"(h) the CHD alone in a rompath: the set beside it used (exit {rc})", log)
        # ... the folder holding them all
        out_h3 = os.path.join(T, "h", "dumps3")
        rc, log = ingest(out_h3, os.path.join(T, "h"))
        check(rc == 0 and os.path.exists(os.path.join(out_h3, "drmnvj", "machine.txt")), f"(h) their folder dropped (exit {rc})", log)

    # (i) a set missing a file: named by what it is and its name in MAME's set, nothing added
    i = os.path.join(T, "i")
    out_i = os.path.join(i, "dumps")
    rc, log = ingest(out_i, mame_set(os.path.join(i, "drmnvj.zip"), skip=("ds2430_white_gee02jaa.bin",)),
                     hdd_chd(os.path.join(i, "e02_jaa_2005050201.chd")))
    err = errors(log)
    check(rc == 1 and len(err) == 1 and "Missing: the white dongle (ds2430_white_gee02jaa.bin, 40 bytes)." in err[0]
          and not os.path.exists(os.path.join(out_i, "drmnvj")), f"(i) the white dongle missing: said (exit {rc}, {err})", log)

    # (j) MAME's other revision of a game (drmnv2ja, a clone of drmnv2j): the game told, nothing extracted
    j = os.path.join(T, "j")
    out_j = os.path.join(j, "dumps")
    rc, log = ingest(out_j, mame_set(os.path.join(j, "drmnv2ja.zip"), code="gef02jaa"),
                     hdd_chd(os.path.join(j, "f02_jaa_2005112800.chd"), "PC.KNAC_00001.00672.F02-JA"), keys_folder(os.path.join(j, "keys")))
    check("game     drmnv2j: DrumMania V2" in log and "no .py2 needed" in log and "which game" not in log
          and not any(n.endswith((".img", ".cue", ".part")) for _, _, ns in os.walk(out_j) for n in ns),
          f"(j) drmnv2ja's set and CHD: DrumMania V2, nothing extracted (exit {rc})", log)
    rc, log = ingest(os.path.join(j, "dumps2"), os.path.join(j, "f02_jaa_2005112800.chd"))
    check("(drmnv2j) is a Konami Python 2 game" in log and "which game" not in log
          and not any(n.endswith((".img", ".cue", ".part")) for _, _, ns in os.walk(os.path.join(j, "dumps2")) for n in ns),
          f"(j) drmnv2ja's CHD alone: told by its name, nothing extracted (exit {rc})", log)

    # (k) --write-py2: a folder of files named otherwise (not MAME's), the .py2 written beside them
    k = os.path.join(T, "k", "DrumMania V")
    os.makedirs(k)
    for n, size in (("HDD_ID_gfdm.bin", 128), ("ILINK_ID_gfdm.bin", 8), ("dongle_black_gee02jaa.bin", 40),
                    ("dongle_white_gee02jaa.bin", 40), ("console.nvm", 1024), ("readme.txt", 40)):
        open(os.path.join(k, n), "wb").write(b"\0" * size)
    hdd_chd(os.path.join(k, "e02_jaa.chd"))

    def write_py2(folder):
        p = subprocess.run([sys.executable, "-I", INGEST, "--write-py2", folder], capture_output=True, text=True)
        return p.returncode, p.stdout + p.stderr
    rc, log = write_py2(k)
    py2 = os.path.join(k, "DrumMania V.py2")
    text = open(py2).read() if os.path.exists(py2) else ""
    check(rc == 0 and text == "[Game]\nGameId=GEE02JAA\nHddImagePath=e02_jaa.chd\nHddIdPath=HDD_ID_gfdm.bin\nNvRamPath=console.nvm\n"
          "DongleBlackPath=dongle_black_gee02jaa.bin\nDongleWhitePath=dongle_white_gee02jaa.bin\nIlinkIdPath=ILINK_ID_gfdm.bin\n",
          f"(k) --write-py2: every file found, the .py2 written (exit {rc}): {text!r}", log)
    rc, log = write_py2(k)
    check(rc == 1 and "is there already: not written over" in log, f"(k) a .py2 there already: kept (exit {rc})", log)
    if reads_chd("(k) the .py2 written, read; (l) the folder dropped without its .py2"):
        rc, log = ingest(os.path.join(T, "k", "dumps"), py2, keys_folder(os.path.join(T, "k", "keys")))
        check("partition E02-JA" in log and "bios" not in errors(log) and "needs the BIOS" in log,
              f"(k) the .py2 written: read, the game waits for the BIOS (exit {rc})", log)
        # (l) the same folder (its .py2 taken away) dropped as it is: the disk told by its game partition,
        # the files by their names and sizes, the game added without a .py2
        os.remove(py2)
        open(os.path.join(T, "k", "ps2-0190j-20030822.bin"), "wb").write(b"\0" * (4 << 20))
        out_l = os.path.join(T, "l", "dumps")
        rc, log = ingest(out_l, k, os.path.join(T, "k", "keys"), os.path.join(T, "k", "ps2-0190j-20030822.bin"))
        m = machine(out_l, "drmnvj") if os.path.exists(os.path.join(out_l, "drmnvj", "machine.txt")) else {}
        check(rc == 0 and "which game" not in log and m.get("hdd_id") == "rom/HDD_ID_gfdm.bin" and m.get("nvram") == "rom/console.nvm"
              and m.get("ilink_id") == "rom/ILINK_ID_gfdm.bin" and m.get("game_id") == "GEE02JAA"
              and not any(n.endswith((".img", ".cue", ".part")) for _, _, ns in os.walk(out_l) for n in ns),
              f"(l) a folder of files named otherwise, no .py2: added, nothing extracted (exit {rc}, {m})", log)
    k2 = os.path.join(T, "k", "two")
    os.makedirs(k2)
    for n, size in (("ds2430_black_gee02jaa.bin", 40), ("ds2430_black_gef02jaa.bin", 40), ("ps2_nvram", 1024)):
        open(os.path.join(k2, n), "wb").write(b"\0" * size)
    hdd_chd(os.path.join(k2, "disk.chd"))
    rc, log = write_py2(k2)
    check(rc == 1 and "missing  HddIdPath (the disk's ID)" in log and "the black dongle: several files could be it" in log
          and "no .py2 written" in log and not any(n.endswith(".py2") for n in os.listdir(k2)),
          f"(k) the disk's ID missing, two black dongles: said, nothing written (exit {rc})", log)

    # (m) Python 1: what a game cannot start without is said before anything is copied: the
    # memory-card dongle for every game, and what its game.toml lists ([python] needs)
    sys.path.insert(0, os.path.dirname(INGEST))
    import ingest as ing
    plug = {"python": {"needs": ["external_dongle"]}}
    whole = {"hdd": "disk.chd", "memcard": "kn00002.ps2", "external_dongle": "ds2430_black_x.u3"}
    check(ing.python1_lacking(plug, whole) == [] and ing.python1_lacking({}, {"hdd": "d", "memcard": "m"}) == [],
          "(m) Python 1: nothing lacking when the card and the plug are there")
    lack = ing.python1_lacking(plug, {"hdd": "disk.chd"})
    check(len(lack) == 2 and "kn00002.ps2" in lack[0] and "ds2430_black_" in lack[1], f"(m) Python 1: the card and the plug lacking, each named: {lack}")
    lack = ing.python1_lacking({}, {"hdd": "disk.chd", "external_dongle": "x"})
    check(len(lack) == 1 and "memory-card dongle" in lack[0], f"(m) Python 1: a game without a list still needs the card: {lack}")
    fusion = next((g for g in ing.all_games() if g.get("id") == "dstagef"), {})
    check(fusion.get("python", {}).get("needs") == ["external_dongle"] and fusion.get("family") == "pyddr",
          "(m) Dancing Stage Fusion's game.toml lists its security plug")

    # (n) GuitarFreaks V2, V3 and DrumMania V3: three disks under one name, alike but for the name of
    # their game partition: each its own game; and a game that is a clone in MAME (drmnv3ja), given
    # as its parent's set and disk (drmnv3j, the other revision): the same game
    if reads_chd("(n) disks alike but for the game partition's name; a clone's parent set"):
        for part, gid in (("F32-JA", "drmnv3ja"), ("F33-JA", "gtrfrkv3ja"), ("F03-JA", "gtrfrkv2ja")):
            n = os.path.join(T, "n", part)
            rc, log = ingest(os.path.join(n, "dumps"), hdd_chd(os.path.join(n, "disk.chd"), "PC.KNAC_00001.00672." + part))
            check(f"({gid}) is a Konami Python 2 game" in log and "which game" not in log, f"(n) a disk whose game partition is {part}: {gid} (exit {rc})", log)
        n = os.path.join(T, "n", "parent")
        rc, log = ingest(os.path.join(n, "dumps"), mame_set(os.path.join(n, "drmnv3j.zip"), code="gef32jaa", white="gee02jaa", bios=True),
                         hdd_chd(os.path.join(n, "f32_jaa_2006101800.chd"), "PC.KNAC_00001.00672.F32-JA"), keys_folder(os.path.join(n, "keys")))
        check("game     drmnv3ja: DrumMania V3 (from the set)" in log and "no .py2 needed" in log and "partition F32-JA" in log,
              f"(n) drmnv3j's set and disk: DrumMania V3 (exit {rc})", log)
        # V3's card unit (its game.toml's card_unit) goes into the machine's description; V2's has none
        m = machine(os.path.join(n, "dumps"), "drmnv3ja") if os.path.exists(os.path.join(n, "dumps", "drmnv3ja", "machine.txt")) else {}
        check(m.get("card_unit") == "icca" and m.get("input_type") == "0", f"(n) DrumMania V3's machine.txt names its IC card readers ({m})", log)
        n = os.path.join(T, "n", "sibling")
        rc, log = ingest(os.path.join(n, "dumps"), mame_set(os.path.join(n, "gtrfrkv2jb.zip"), code="gef03jaa", white="gee03jaa", bios=True),
                         hdd_chd(os.path.join(n, "f03_jaa_2005101600.chd"), "PC.KNAC_00001.00672.F03-JA"), keys_folder(os.path.join(n, "keys")))
        check("game     gtrfrkv2ja: GuitarFreaks V2 (from the set)" in log and "no .py2 needed" in log,
              f"(n) gtrfrkv2jb's set and disk (another clone of the same parent): GuitarFreaks V2 (exit {rc})", log)
        m = machine(os.path.join(n, "dumps"), "gtrfrkv2ja") if os.path.exists(os.path.join(n, "dumps", "gtrfrkv2ja", "machine.txt")) else {}
        check(m.get("input_type") == "1" and "card_unit" not in m, f"(n) GuitarFreaks V2's machine.txt: the guitar's inputs, no card unit named ({m})", log)
finally:
    shutil.rmtree(T, ignore_errors=True)

print("test_ingest_python_set: " + ("all passed" if not failed else f"{failed} FAILED"))
sys.exit(1 if failed else 0)
