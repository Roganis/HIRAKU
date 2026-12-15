#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/update.py check's channels (PLAN.md section 59): versions in order, a beta's among them; the
stable channel as it always was (GitHub's latest release, one object); the stable and beta channels
over a made-up list of releases (drafts, pre-releases, one without this system's package, a beta
lower than the stable release in use); a beta in use with the channel turned back to stable; the
file the games read. A copy of the script in a made-up package (its VERSION), file: URLs, no network.

    test_update_channels.py      exit 0 when all hold
"""
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCRIPT = os.path.join(ROOT, "tools", "update.py")
ASSET = "hiraku-windows-x86_64.zip" if sys.platform == "win32" else "hiraku-linux-x86_64.tar.xz"
OTHER = "hiraku-linux-x86_64.tar.xz" if sys.platform == "win32" else "hiraku-windows-x86_64.zip"
failed = 0


def check(ok: bool, what: str) -> None:
    global failed
    print(("ok    " if ok else "FAIL  ") + what, flush=True)
    failed += not ok


spec = importlib.util.spec_from_file_location("update", SCRIPT)
update = importlib.util.module_from_spec(spec)
spec.loader.exec_module(update)
v = update.version_of


def ordered(*texts) -> bool:
    return all(v(a) < v(b) for a, b in zip(texts, texts[1:]))


# ---- versions in order ----
check(ordered("1.1.0-beta.1", "1.1.0-beta.2", "1.1.0"), "1.1.0-beta.1 < 1.1.0-beta.2 < 1.1.0")
check(ordered("1.0.3", "1.1.0-beta.1"), "1.0.3 < 1.1.0-beta.1")
check(ordered("1.1.0-beta.9", "1.1.0-beta.10"), "beta 9 < beta 10 (as numbers)")
check(ordered("0.9.0", "0.10.0", "0.17.0", "1.0.0", "1.0.1", "1.1.0-beta.1"), "0.x versions, then 1.0.0, 1.0.1, a beta of 1.1.0")
check(v("v1.1.0-beta.2") == v("1.1.0-beta.2") and v("V0.1.5") == v("0.1.5"), "a v before it: the same")
check(v("1.0") == v("1.0.0"), "1.0 is 1.0.0")
check(v(" 1.0.0\n") == v("1.0.0"), "a VERSION file's newline: the same")
for bad in ("", "abc", "1.0.0-rc.1", "1.1.0-beta", "1.1.0-beta.x", "1.0.0-beta.2-extra", "1..0"):
    check(v(bad) == () and v(bad) < v("0.0.1") and v(bad) < v("0.0.1-beta.1"), f"{bad!r}: unreadable, sorts first")


def rel(tag: str, *, pre=False, draft=False, assets=(ASSET, OTHER)) -> dict:
    return {"tag_name": tag, "name": "HIRAKU " + tag, "body": "notes of " + tag, "html_url": "https://example.invalid/" + tag,
            "prerelease": pre, "draft": draft,
            "assets": [{"name": a, "browser_download_url": "https://example.invalid/" + tag + "/" + a, "size": 100,
                        "digest": "sha256:" + "ab" * 32} for a in assets]}


with tempfile.TemporaryDirectory() as tmp:
    pkg = os.path.join(tmp, "hiraku")
    os.makedirs(os.path.join(pkg, "tools"))
    shutil.copy(SCRIPT, os.path.join(pkg, "tools", "update.py"))

    def run(installed: str, api, *args) -> tuple[int, dict, str]:
        """update.py check in a package of that version against that JSON (an object or a list)"""
        with open(os.path.join(pkg, "VERSION"), "w") as f:
            f.write(installed + "\n")
        path = os.path.join(tmp, "api.json")
        with open(path, "w") as f:
            json.dump(api, f)
        r = subprocess.run([sys.executable, os.path.join(pkg, "tools", "update.py"), "check", *args],
                           env={**os.environ, "HK_UPDATE_API": "file://" + path.replace(os.sep, "/")}, capture_output=True, text=True)
        try:
            out = json.loads(r.stdout.strip().split("\n")[-1])
        except (ValueError, IndexError):
            out = {}
        return r.returncode, out, r.stderr

    # ---- the stable channel with one release (GitHub's latest, as ever) ----
    code, out, err = run("0.17.0", rel("v1.0.0"))
    check(code == 0 and out.get("latest") == "v1.0.0" and out.get("newer") is True, "stable, latest 1.0.0 over 0.17.0: newer")
    check(set(out) == {"current", "latest", "name", "notes", "page", "asset", "newer", "url", "size", "sha256", "prerelease", "channel"},
          "... today's fields, and prerelease and channel")
    check(out.get("channel") == "stable" and out.get("prerelease") is False and out.get("current") == "0.17.0", "... channel stable, not a pre-release")
    check(out.get("url", "").endswith("/v1.0.0/" + ASSET) and out.get("sha256") == "ab" * 32, "... this system's package and its SHA-256")
    code, out2, _ = run("0.17.0", rel("v1.0.0"), "--channel", "stable")
    check(out2 == out, "--channel stable: the same as none")
    code, out, _ = run("1.0.0", rel("v1.0.0"))
    check(code == 0 and out.get("newer") is False, "the same version: not newer")
    code, out, _ = run("1.0.0", rel("v1.0.1", assets=(OTHER,)))
    check(code == 0 and out.get("newer") is False and "url" not in out, "a release without this system's package: not offered")
    code, out, _ = run("1.0.0", rel("v1.1.0-beta.1", pre=True), "--channel", "beta")
    check(code == 0 and out.get("newer") is True and out.get("prerelease") is True and out.get("channel") == "beta",
          "an object on the beta channel: taken as it is (HK_UPDATE_API's old shape)")

    # ---- a list of releases ----
    releases = [
        rel("v1.2.0-beta.1", draft=True, pre=True),     # a draft: never
        rel("v1.1.0-beta.3", pre=True, assets=(OTHER,)),   # the other system's alone
        rel("v1.1.0-beta.2", pre=True),
        rel("v1.1.0-beta.1", pre=True),
        rel("v1.0.1"),
        rel("v1.0.0"),
        rel("v0.9.0-beta.1", pre=True),                # a beta lower than the stable releases
        rel("v2.0.0", draft=True),                      # a draft stable: never
    ]
    code, out, _ = run("1.0.0", releases)
    check(code == 0 and out.get("latest") == "v1.0.1" and out.get("newer") is True and out.get("prerelease") is False,
          "stable over the list: 1.0.1, the highest stable that isn't a draft")
    code, out, _ = run("1.0.0", releases, "--channel", "beta")
    check(code == 0 and out.get("latest") == "v1.1.0-beta.2" and out.get("newer") is True and out.get("prerelease") is True,
          "beta over the list: 1.1.0 beta 2 (not the draft, not beta 3 without this system's package)")
    check(out.get("channel") == "beta" and out.get("url", "").endswith("/v1.1.0-beta.2/" + ASSET) and out.get("notes") == "notes of v1.1.0-beta.2",
          "... its package, its notes, channel beta")
    code, out, _ = run("1.1.0-beta.2", releases, "--channel", "beta")
    check(code == 0 and out.get("newer") is False, "beta 2 in use, beta channel: nothing newer")
    code, out, _ = run("1.1.0-beta.1", releases, "--channel", "beta")
    check(out.get("latest") == "v1.1.0-beta.2" and out.get("newer") is True, "beta 1 in use: beta 2 offered")
    code, out, _ = run("1.0.1", [rel("v0.9.0-beta.1", pre=True), rel("v1.0.1")], "--channel", "beta")
    check(out.get("latest") == "v1.0.1" and out.get("newer") is False, "a beta lower than the stable release in use: not offered")
    code, out, _ = run("0.17.0", [rel("v0.9.0-beta.1", pre=True), rel("v1.0.0")], "--channel", "beta")
    check(out.get("latest") == "v1.0.0" and out.get("newer") is True and out.get("prerelease") is False,
          "beta channel, a stable release the highest: the stable one")

    # ---- a beta in use, the channel turned back to stable: no going back ----
    code, out, _ = run("1.1.0-beta.2", releases)
    check(code == 0 and out.get("latest") == "v1.0.1" and out.get("newer") is False,
          "beta 2 in use, stable channel: 1.0.1 isn't newer, the beta is kept")
    code, out, _ = run("1.1.0-beta.2", releases + [rel("v1.1.0")])
    check(out.get("latest") == "v1.1.0" and out.get("newer") is True, "... until a higher stable release: 1.1.0 offered")
    code, out, _ = run("1.1.0-beta.2", releases + [rel("v1.1.0")], "--channel", "beta")
    check(out.get("latest") == "v1.1.0" and out.get("newer") is True and out.get("prerelease") is False,
          "... and on the beta channel too: the stable 1.1.0 after its betas")

    # ---- odd lists ----
    code, out, _ = run("1.0.0", [])
    check(code == 0 and out.get("latest") == "" and out.get("newer") is False, "an empty list: nothing offered")
    code, out, _ = run("1.0.0", [rel("v1.1.0-beta.1", pre=True)])
    check(code == 0 and out.get("newer") is False, "stable over a list of betas alone: nothing offered")
    code, out, _ = run("1.0.0", [rel("nightly"), rel("v1.0.1")], "--channel", "beta")
    check(out.get("latest") == "v1.0.1", "a tag that isn't a version: never chosen over one that is")
    # a beta published as a plain release by mistake (GitHub's latest would be it): not for the stable channel
    code, out, _ = run("1.0.0", rel("v1.1.0-beta.1"))
    check(code == 0 and out.get("latest") == "v1.1.0-beta.1" and out.get("newer") is False,
          "stable, the one release a beta not marked a pre-release: said, not offered")
    code, out, _ = run("1.0.0", rel("v1.1.0", pre=True))
    check(code == 0 and out.get("newer") is False, "stable, the one release marked a pre-release: not offered")
    code, out, _ = run("1.0.0", [rel("v1.1.0-beta.1"), rel("v1.0.1")])
    check(code == 0 and out.get("latest") == "v1.0.1" and out.get("newer") is True, "stable over a list with such a beta: the stable release under it")
    code, out, _ = run("1.0.0", rel("v1.1.0-beta.1"), "--channel", "beta")
    check(code == 0 and out.get("newer") is True, "... the beta channel is offered it")
    code, out, err = run("1.0.0", releases, "--channel", "nightly")
    check(code == 2 and "channel" in err, "an unknown channel: refused")

    # ---- the file the games read (runtime/host/notice.cpp) ----
    save = os.path.join(tmp, "data", "update-check.json")
    code, out, _ = run("1.1.0-beta.1", releases, "--channel", "beta", "--save", save)
    with open(save, encoding="utf-8") as f:
        saved = json.load(f)
    check(code == 0 and set(saved) == {"current", "latest", "name", "newer", "prerelease", "channel", "checked"},
          "the saved file: current, latest, name, newer, prerelease, channel, checked")
    check(saved["current"] == "1.1.0-beta.1" and saved["latest"] == "v1.1.0-beta.2" and saved["newer"] is True and
          saved["prerelease"] is True and saved["channel"] == "beta" and saved["checked"] > 0, "... their values")
    code, out, _ = run("1.0.0", rel("v1.0.1"), "--save", save)
    with open(save, encoding="utf-8") as f:
        saved = json.load(f)
    check(saved["channel"] == "stable" and saved["prerelease"] is False and saved["newer"] is True, "... and a stable channel's")

print(f"{failed} failed" if failed else "all hold")
sys.exit(1 if failed else 0)
