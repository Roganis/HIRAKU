#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/ingest.py and an AVS2 PC game's program folder (contents/ with modules/<dll> and prop/): each
64-bit game is told by its game.toml's DLL and model (and one model's versions by their release date
codes), and its machine.txt names the loader, its family and the folder, read where it is; a program
folder alone (no data/) is added on the data of an installed version of the same model, and an update
(only what it changes, its manifest listing the whole version) over an added base. Made-up folder trees only (empty DLLs, a short ea3-config.xml); no
game data.

    tests/tools/test_ingest_pc64.py      exit 0 when all hold
"""
import json, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
INGEST = os.path.join(HERE, "..", "..", "tools", "ingest.py")
T = tempfile.mkdtemp(prefix="hk-pc64-")
failed = 0


def check(ok, what, log=""):
    global failed
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok and log:
        print("      " + log.replace("\n", "\n      "))
    failed += not ok


def contents(top, dll, model, dest="J", ext="2026010100", data=True):
    """a made-up contents/: modules/<dll> (empty), prop/ea3-config.xml with the soft's fields, data/
    (without it: a program folder alone)"""
    c = os.path.join(top, "contents")
    for d in ("modules", "prop", "data") if data else ("modules", "prop"):
        os.makedirs(os.path.join(c, d), exist_ok=True)
    open(os.path.join(c, "modules", dll), "wb").close()
    with open(os.path.join(c, "prop", "ea3-config.xml"), "w") as f:
        f.write('<?xml version="1.0" encoding="SHIFT_JIS"?>\n<ea3><soft>'
                f'<model __type="str">{model}</model><dest __type="str">{dest}</dest>'
                f'<spec __type="str">A</spec><rev __type="str">A</rev><ext __type="str">{ext}</ext>'
                '</soft></ea3>\n')
    return c


def ingest(out, *inputs):
    p = subprocess.run([sys.executable, "-I", INGEST, "--out", out, *inputs], capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def machine(out, gid):
    path = os.path.join(out, gid, "machine.txt")
    if not os.path.isfile(path):
        return {}
    return dict(l.split("=", 1) for l in open(path).read().splitlines() if "=" in l)


try:
    out = os.path.join(T, "dumps")
    # (a) the 64-bit PC beatmania IIDX's program folder, given as the folder above contents/
    a = os.path.join(T, "a", "program")
    ca = contents(a, "bm2dx.dll", "LDJ")
    rc, log = ingest(out, a)
    m = machine(out, "iidx33")
    check(rc == 0 and "OK       dumps/iidx33/machine.txt" in log, f"(a) the folder above contents/: added (exit {rc})", log)
    check(m.get("core") == "pc" and m.get("loader") == "pc64" and m.get("family") == "iidx" and m.get("exe") == "bm2dx.dll"
          and m.get("contents") == os.path.abspath(ca), f"(a) machine.txt: {m}", log)
    # ... and contents/ itself given
    shutil.rmtree(out)
    rc, log = ingest(out, ca)
    check(rc == 0 and machine(out, "iidx33").get("contents") == os.path.abspath(ca), f"(a) contents/ itself: added (exit {rc})", log)

    # (b) the 64-bit pop'n's beside it: still told by its own DLL and model
    shutil.rmtree(out)
    cb = contents(os.path.join(T, "b"), "popn.dll", "M39")
    rc, log = ingest(out, os.path.join(T, "b"))
    m = machine(out, "popn29")
    check(rc == 0 and m.get("loader") == "pc64" and m.get("family") == "pcpopnhc" and m.get("contents") == os.path.abspath(cb)
          and not os.path.exists(os.path.join(out, "iidx33")), f"(b) the 64-bit pop'n: {m}", log)

    # (c) the model without the game's DLL, or the DLL under another model: not taken for it
    shutil.rmtree(out)
    contents(os.path.join(T, "c1"), "other.dll", "LDJ")
    contents(os.path.join(T, "c2"), "bm2dx.dll", "XXX")
    for c in ("c1", "c2"):
        rc, log = ingest(out, os.path.join(T, c))
        check(not os.path.exists(os.path.join(out, "iidx33", "machine.txt")), f"({c}) not added as iidx33 (exit {rc})", log)

    # (d) one model's versions, told by their release date codes (game.toml's release_from): the later
    # version's whole folder, then the previous version's program alone, which runs on that data
    shutil.rmtree(out, ignore_errors=True)
    cn = contents(os.path.join(T, "d-new"), "bm2dx.dll", "LDJ", ext="2026081900")
    co = contents(os.path.join(T, "d-old"), "bm2dx.dll", "LDJ", ext="2025082500", data=False)
    rc, log = ingest(out, os.path.join(T, "d-new"))
    before = machine(out, "iidx33")
    check(rc == 0 and before.get("contents") == os.path.abspath(cn) and "program" not in before, f"(d) the later version: iidx33 {before}", log)
    rc, log = ingest(out, os.path.join(T, "d-old"))
    m = machine(out, "iidx32")
    check(rc == 0 and "OK       dumps/iidx32/machine.txt" in log, f"(d) the previous version's program alone: added as iidx32 (exit {rc})", log)
    check(m.get("loader") == "pc64" and m.get("family") == "iidx" and m.get("exe") == "bm2dx.dll" and m.get("program") == os.path.abspath(co)
          and m.get("contents") == os.path.abspath(cn), f"(d) iidx32's machine.txt: the program its own, the data iidx33's: {m}", log)
    check("uses the data of" in log, "(d) said: it uses the data of the later version", log)
    check(machine(out, "iidx33") == before, f"(d) iidx33 left as it was: {machine(out, 'iidx33')}", log)
    # ... added again: the same
    rc, log = ingest(out, co)
    check(rc == 0 and machine(out, "iidx32") == m, f"(d) contents/ itself again: the same (exit {rc})", log)

    # (e) the previous version's program alone with no installed data: refused, said why, nothing written
    shutil.rmtree(out, ignore_errors=True)
    rc, log = ingest(out, os.path.join(T, "d-old"))
    check(rc != 0 and "ERROR" in log and "program alone" in log and not os.path.exists(os.path.join(out, "iidx32", "machine.txt"))
          and not os.path.exists(os.path.join(out, "iidx33")), f"(e) no data to use: refused (exit {rc})", log)

    # (f) the previous version with its own data: its own folder, no program=
    shutil.rmtree(out, ignore_errors=True)
    cf = contents(os.path.join(T, "f"), "bm2dx.dll", "LDJ", ext="2025082500")
    rc, log = ingest(out, os.path.join(T, "f"))
    m = machine(out, "iidx32")
    check(rc == 0 and m.get("contents") == os.path.abspath(cf) and "program" not in m and not os.path.exists(os.path.join(out, "iidx33")),
          f"(f) a whole older folder: iidx32 on its own data {m}", log)

    # (g) a release date code before every version HIRAKU knows: refused
    shutil.rmtree(out, ignore_errors=True)
    contents(os.path.join(T, "g"), "bm2dx.dll", "LDJ", ext="2020010100")
    rc, log = ingest(out, os.path.join(T, "g"))
    check(rc != 0 and "ERROR" in log and not os.path.exists(os.path.join(out, "iidx32")) and not os.path.exists(os.path.join(out, "iidx33")),
          f"(g) an earlier version than HIRAKU knows: refused (exit {rc})", log)

    # (h) an update: a contents folder holding only what it changes (its program, its prop's own files,
    # some data), its manifest listing every data file of the whole version with its size. Attached to
    # the added base (iidx33's folder): contents= the base, update= the update, soft= the update's
    # soft ID and release date code (its prop/bootstrap.xml's); the base and the other version left as they were
    shutil.rmtree(out, ignore_errors=True)
    base = contents(os.path.join(T, "h-base"), "bm2dx.dll", "LDJ", ext="2026081900")
    for rel, size in (("info/0/db.bin", 10), ("sound/1/1.s3p", 20)):
        os.makedirs(os.path.dirname(os.path.join(base, "data", rel)), exist_ok=True)
        open(os.path.join(base, "data", rel), "wb").write(b"b" * size)
    rc, log = ingest(out, os.path.join(T, "h-base"))
    before = machine(out, "iidx33")
    check(rc == 0 and before.get("contents") == os.path.abspath(base), f"(h) the base: iidx33 {before}", log)

    def update(top, listed, have):
        """a made-up update: modules/bm2dx.dll, prop/bootstrap.xml, data/ with `have` {path: size},
        its manifest listing `listed` {path: size}"""
        u = os.path.join(top, "contents")
        for d in ("modules", "prop/defaults", "data"):
            os.makedirs(os.path.join(u, d), exist_ok=True)
        open(os.path.join(u, "modules", "bm2dx.dll"), "wb").close()
        with open(os.path.join(u, "prop", "bootstrap.xml"), "w") as f:
            f.write("<config><release_code>2026091600</release_code><security_code>G*LDJJAA</security_code></config>\n")
        for rel, size in have.items():
            os.makedirs(os.path.dirname(os.path.join(u, "data", rel)), exist_ok=True)
            open(os.path.join(u, "data", rel), "wb").write(b"u" * size)
        files = [{"spath": "/" + rel, "ssize": size, "ssha1": "0" * 40} for rel, size in listed.items()]
        with open(os.path.join(u, "data", "__metadata.metatxt"), "w") as f:
            json.dump({"createdAt": 0, "files": files}, f)
        return u

    whole = {"info/0/db.bin": 12, "sound/1/1.s3p": 20, "sound/2/2.s3p": 30}
    u = update(os.path.join(T, "h-update"), whole, {"info/0/db.bin": 12, "sound/2/2.s3p": 30})
    listing = sorted(os.path.relpath(os.path.join(d, f), T) for d, _, fs in os.walk(T) for f in fs if "dumps" not in d)
    rc, log = ingest(out, os.path.join(T, "h-update"))
    m = machine(out, "iidx34")
    check(rc == 0 and "OK       dumps/iidx34/machine.txt" in log, f"(h) the update: added as iidx34 (exit {rc})", log)
    check(m.get("loader") == "pc64" and m.get("family") == "iidx" and m.get("exe") == "bm2dx.dll" and m.get("contents") == os.path.abspath(base)
          and m.get("update") == os.path.abspath(u) and m.get("soft") == "LDJ:J:A:A:2026091600" and "program" not in m,
          f"(h) iidx34's machine.txt: the base's folder, the update over it: {m}", log)
    check("not hashed" in log and "only read" in log and "over its base" in log, "(h) said: sizes only, the base only read, never unpacked over it", log)
    check(machine(out, "iidx33") == before, f"(h) iidx33 left as it was: {machine(out, 'iidx33')}", log)
    check(sorted(os.path.relpath(os.path.join(d, f), T) for d, _, fs in os.walk(T) for f in fs if "dumps" not in d) == listing,
          "(h) no file made, changed or taken away outside dumps/", log)

    # (i) an update whose list names a file neither has: refused with the count, nothing written
    shutil.rmtree(os.path.join(out, "iidx34"))
    update(os.path.join(T, "i"), dict(whole, **{"movie/9.mp4": 5, "movie/8.mp4": 6}), {"sound/2/2.s3p": 30})
    rc, log = ingest(out, os.path.join(T, "i"))
    check(rc != 0 and "ERROR" in log and "2 files in neither" in log and not os.path.exists(os.path.join(out, "iidx34", "machine.txt")),
          f"(i) files missing from both: refused (exit {rc})", log)

    # (j) a base file at another size than the list's: refused
    update(os.path.join(T, "j"), dict(whole, **{"sound/1/1.s3p": 21}), {"sound/2/2.s3p": 30})
    rc, log = ingest(out, os.path.join(T, "j"))
    check(rc != 0 and "another size" in log and not os.path.exists(os.path.join(out, "iidx34", "machine.txt")),
          f"(j) a file of another size: refused (exit {rc})", log)

    # (k) an update with no base added: refused, said why
    shutil.rmtree(out, ignore_errors=True)
    rc, log = ingest(out, os.path.join(T, "h-update"))
    check(rc != 0 and "ERROR" in log and "update" in log and not os.path.exists(os.path.join(out, "iidx34", "machine.txt")),
          f"(k) no base added: refused (exit {rc})", log)
finally:
    shutil.rmtree(T, ignore_errors=True)

print("test_ingest_pc64: " + ("all passed" if not failed else f"{failed} FAILED"))
sys.exit(1 if failed else 0)
