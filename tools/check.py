#!/usr/bin/env python3
"""Check a build made without the game's code. GitHub Actions runs this on every system.

usage: python3 tools/check.py <the rs2 program>
       python3 tools/check.py --kit <a download made by tools/make_kit.py>

Looks for game files that were committed by mistake, then checks that the Python tools
compile, that the example mod in docs/MODDING.md builds, and that the program starts
and has its icon. --kit unpacks a download, looks for game files in it, and builds it the
way a player would, with an empty stand-in for the code from the disc.
"""
import glob
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
FOLDERS = ("disc/", "generated/", "build/", "mods/")
OURS = "mods/vector-ui/"                    # the one mod that is part of the repository
KINDS = (".bin", ".cue", ".iso", ".img", ".chd", ".pbp", ".str", ".mcd", ".dylib", ".dll", ".so", ".exe", ".app")


def game_files():
    r = subprocess.run(["git", "-C", ROOT, "ls-files", "-z"], capture_output=True, text=True, encoding="utf-8")
    if r.returncode:
        print("skipped: not a git repository, so nothing can be committed by mistake")
        return
    bad = []
    for f in filter(None, r.stdout.split("\0")):
        path = os.path.join(ROOT, f)
        exe = os.path.isfile(path) and open(path, "rb").read(8) == b"PS-X EXE"
        if f.lower().startswith(FOLDERS) and not f.startswith(OURS) or f.lower().endswith(KINDS) or exe:
            bad.append(f)
    if bad:
        sys.exit("These files must not be in the repository:\n  " + "\n  ".join(bad))
    print("ok: no game files in the repository")


def tools():
    for f in glob.glob(os.path.join(ROOT, "tools", "*.py")) + glob.glob(os.path.join(ROOT, "recomp", "*.py")):
        compile(open(f, encoding="utf-8").read(), f, "exec")
    print("ok: the Python tools compile")


def example_mod():
    guide = open(os.path.join(ROOT, "docs", "MODDING.md"), encoding="utf-8").read()
    code = next(c for c in re.findall(r"```c\n(.*?)```", guide, re.S) if "rs2_mod_init" in c)
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, "mod.json"), "w", encoding="utf-8") as f:
            json.dump({"id": "example", "name": "Example", "library": "example"}, f)
        with open(os.path.join(d, "example.c"), "w", encoding="utf-8") as f:
            f.write(code)
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "build_mod.py"), d], check=True, cwd=d)
    print("ok: the example mod builds")


def program(rs2):
    r = subprocess.run([rs2, "--help"], capture_output=True, text=True, timeout=60)
    if r.returncode or "--disc" not in r.stdout + r.stderr:
        sys.exit(f"{rs2} --help failed ({r.returncode}):\n{r.stdout}{r.stderr}")
    with tempfile.TemporaryDirectory() as d:
        r = subprocess.run([rs2, "--headless", "--data", d, "--disc", "none.cue"], capture_output=True, text=True, timeout=60)
    if r.returncode != 1 or "no game code" not in r.stderr:
        sys.exit(f"{rs2} did not say that it has no game code ({r.returncode}):\n{r.stdout}{r.stderr}")
    print("ok: the program starts")


def icon(rs2):
    if sys.platform == "win32":
        ico = open(os.path.join(ROOT, "assets", "icon.ico"), "rb").read()
        exe = open(rs2, "rb").read()
        for i in range(struct.unpack_from("<H", ico, 4)[0]):
            size, start = struct.unpack_from("<II", ico, 6 + 16 * i + 8)
            if ico[start:start + size] not in exe:
                sys.exit(f"{rs2} does not contain the icon")
    elif sys.platform != "darwin":
        with tempfile.TemporaryDirectory() as d:
            subprocess.run(["cmake", "--install", os.path.dirname(rs2), "--prefix", d], check=True, capture_output=True)
            for f in ("bin/rs2", "share/applications/rs2-recomp.desktop", "share/icons/hicolor/48x48/apps/rs2-recomp.png", "share/icons/hicolor/scalable/apps/rs2-recomp.svg"):
                if not os.path.isfile(os.path.join(d, f)):
                    sys.exit(f"cmake --install did not install {f}")
    else:
        return                                              # tools/make_app.py puts the icon in the app
    print("ok: the program has its icon")


def kit(archive):
    with tempfile.TemporaryDirectory() as d:
        shutil.unpack_archive(archive, d)
        root = os.path.join(d, os.listdir(d)[0])
        bad = []
        for folder, _, files in os.walk(root):
            for f in files:
                path = os.path.join(folder, f)
                name = os.path.relpath(path, root).replace(os.sep, "/")
                ours = name.startswith((OURS, "prebuilt/"))
                if name.lower().startswith(FOLDERS) and not ours or name.lower().endswith(KINDS) and not name.startswith("prebuilt/") or open(path, "rb").read(8) == b"PS-X EXE":
                    bad.append(name)
        if bad:
            sys.exit("These files must not be in the download:\n  " + "\n  ".join(bad))
        print("ok: no game files in the download")

        shutil.copytree(os.path.join(root, "cmake", "nogame"), os.path.join(root, "generated"))
        subprocess.run([sys.executable, os.path.join(root, "tools", "setup.py"), "--build-only"], check=True, cwd=d)
        rs2 = os.path.join(root, "build", "release", "rs2")
        env = dict(os.environ)
        if sys.platform == "win32":                         # as from the Start menu, where MSYS2's libraries are not found
            rs2 += ".exe"
            env["PATH"] = os.path.join(os.environ["SYSTEMROOT"], "System32")
            icon(rs2)
        elif sys.platform == "darwin":
            rs2 = os.path.join(root, "build", "Rollcage Stage II.app", "Contents", "MacOS", "rs2")
        r = subprocess.run([rs2, "--help"], capture_output=True, text=True, timeout=60, env=env)
        if r.returncode or "--disc" not in r.stdout + r.stderr:
            sys.exit(f"{rs2} --help failed ({r.returncode}):\n{r.stdout}{r.stderr}")
        r = subprocess.run([rs2, "--headless", "--data", d, "--disc", "none.cue"], capture_output=True, text=True, timeout=60, env=env)
        if r.returncode != 1 or "none.cue" not in r.stderr:
            sys.exit(f"{rs2} did not say that there is no disc ({r.returncode}):\n{r.stdout}{r.stderr}")
        print("ok: the download builds, and the program starts")


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--kit":
        return kit(os.path.abspath(sys.argv[2]))
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"):
        sys.exit(__doc__)
    game_files()
    tools()
    example_mod()
    program(os.path.abspath(sys.argv[1]))
    icon(os.path.abspath(sys.argv[1]))


if __name__ == "__main__":
    main()
