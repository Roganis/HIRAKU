#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/ingest.py and the IIDX China games: the title mark alone is not enough (the Japanese 18
program holds it too); mark_also must be there as well. A made-up contents/modules + contents/data
tree is added with map_drive=1, its complete sidcode unchanged and the unpacked-copy note; the same title without mark_also, and a
program named bm2dx.dll, are not taken for the China game. Made-up files only; no game data.
"""
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
INGEST = os.path.join(HERE, "..", "..", "tools", "ingest.py")
T = tempfile.mkdtemp(prefix="hk-china-")
failed = 0
TITLE = b"WELCOME TO BEATMANIA IIDX 18 RESORT ANTHEM"

def check(ok, what, log=""):
    global failed
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok and log:
        print("      " + log.replace("\n", "\n      "))
    failed += not ok

def tree(top, program, name="bm2dx.exe"):
    os.makedirs(os.path.join(top, "contents", "modules"))
    os.makedirs(os.path.join(top, "contents", "data"))
    with open(os.path.join(top, "contents", "modules", name), "wb") as f:
        f.write(b"MZ" + b"\0" * 62 + program)

def ingest(out, given):
    p = subprocess.run([sys.executable, "-I", INGEST, "--out", out, given], capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr

try:
    out = os.path.join(T, "dumps")
    china = os.path.join(T, "china")
    tree(china, TITLE + b"\0GKJDZCAA\0")
    rc, log = ingest(out, china)
    machine = os.path.join(out, "iidx18cn", "machine.txt")
    text = open(machine).read() if os.path.isfile(machine) else ""
    check(rc == 0 and "map_drive=1" in text, "the title and mark_also: added, the drive mapped", log)
    check("an unpacked copy of the program is the one that runs" in log, "... with the unpacked-copy note", log)
    check("sidcode=JDZ:*:A:A:2011020800" in text, "... and the sidcode as the entry gives it, no S from modules", text)
    shutil.rmtree(out, ignore_errors=True)
    china20 = os.path.join(T, "china20")
    tree(china20, b"beatmania IIDX TRICORO STARTUP\0GKJDZCAA\0")
    rc, log = ingest(out, china20)
    machine20 = os.path.join(out, "iidx20cn", "machine.txt")
    text20 = open(machine20).read() if os.path.isfile(machine20) else ""
    check(rc == 0 and "sidcode=JDZ:C:B:A:2013083000" in text20, "20 China: the complete sidcode, no S from modules", log)
    for name, program, filename in (("title alone", TITLE + b"\0", "bm2dx.exe"),
                                    ("a DLL", TITLE + b"\0GKJDZCAA\0", "bm2dx.dll")):
        shutil.rmtree(out, ignore_errors=True)
        top = os.path.join(T, name.replace(" ", "-"))
        tree(top, program, filename)
        rc, log = ingest(out, top)
        check(not os.path.isfile(machine), name + ": not taken for the China game", log)
finally:
    shutil.rmtree(T, ignore_errors=True)

print("test_ingest_china: " + ("all passed" if not failed else f"{failed} FAILED"))
sys.exit(1 if failed else 0)
