#!/usr/bin/env python3
"""Check a standalone build, which has no code from the game in it. GitHub Actions runs this on every system.

usage: python3 tools/check.py <the rs2 program>
       python3 tools/check.py --download <a download made by tools/make_download.py>

Looks for game files that were committed by mistake, then checks that the Python tools
compile, that the example mod in docs/MODDING.md builds, that the program starts and
has its icon, and that one built with -DRS2_VERSION=0.0.1 finds the newest version on
GitHub. --download unpacks a download, looks for game files in it, and starts
the program in it as a player would, on a computer without any developer tools.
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
GAME = (".bin", ".cue", ".iso", ".img", ".chd", ".pbp", ".str", ".mcd")
KINDS = GAME + (".dylib", ".dll", ".so", ".exe", ".app")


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


def program(rs2, env=None):
    r = subprocess.run([rs2, "--help"], capture_output=True, text=True, timeout=60, env=env)
    if r.returncode or "--disc" not in r.stdout + r.stderr:
        sys.exit(f"{rs2} --help failed ({r.returncode}):\n{r.stdout}{r.stderr}")
    with tempfile.TemporaryDirectory() as d:
        r = subprocess.run([rs2, "--headless", "--data", d, "--disc", "none.cue"], capture_output=True, text=True, timeout=60, env=env)
    if r.returncode != 1 or "none.cue" not in r.stderr:
        sys.exit(f"{rs2} did not say that there is no disc ({r.returncode}):\n{r.stdout}{r.stderr}")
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
            for f in ("bin/rs2", "share/applications/rs2-uncaged.desktop", "share/icons/hicolor/48x48/apps/rs2-uncaged.png", "share/icons/hicolor/scalable/apps/rs2-uncaged.svg"):
                if not os.path.isfile(os.path.join(d, f)):
                    sys.exit(f"cmake --install did not install {f}")
    else:
        return                                              # tools/make_app.py puts the icon in the app
    print("ok: the program has its icon")


def updates(rs2):
    cache = open(os.path.join(os.path.dirname(rs2), "CMakeCache.txt"), encoding="utf-8").read()
    if not re.search(r"^RS2_VERSION:STRING=\d", cache, re.M):
        print("skipped: a build without a version does not look for updates")
        return
    for _ in range(3):                                      # GitHub may be busy
        with tempfile.TemporaryDirectory() as d:
            script = os.path.join(d, "script.txt")
            with open(script, "w") as f:
                f.write("update\n")
            r = subprocess.run([rs2, "--data", d, "--ui-script", script], capture_output=True, text=True, timeout=60)
        found = re.search(r"^update: (\d\S*)", r.stdout, re.M)
        if found:
            print(f"ok: the launcher finds version {found[1]}")
            return
    sys.exit(f"the launcher did not find a newer version ({r.returncode}):\n{r.stdout}{r.stderr}")


def unpack(archive, to):
    if not archive.endswith(".dmg"):
        shutil.unpack_archive(archive, to)
        return os.path.join(to, os.listdir(to)[0])
    disk, root = os.path.join(to, "disk"), os.path.join(to, "Applications")
    subprocess.run(["hdiutil", "attach", "-quiet", "-nobrowse", "-readonly", "-mountpoint", disk, archive], check=True)
    try:                                                    # as if dragged to Applications
        shutil.copytree(disk, root, symlinks=True)
    finally:
        subprocess.run(["hdiutil", "detach", "-quiet", disk], check=True)
    return root


def download(archive):
    with tempfile.TemporaryDirectory() as d:
        root = unpack(archive, d)
        bad, files = [], []
        for folder, _, names in os.walk(root):
            for f in names:
                path = os.path.join(folder, f)
                files.append(os.path.relpath(path, root).replace(os.sep, "/"))
                if f.lower().endswith(GAME) or open(path, "rb").read(8) == b"PS-X EXE":
                    bad.append(files[-1])
        if bad:
            sys.exit("These files must not be in the download:\n  " + "\n  ".join(bad))
        print("ok: no game files in the download")
        if not any(f.endswith("mods/vector-ui/mod.json") for f in files) or any("/mods/" in f and "/mods/vector-ui/" not in f for f in files):
            sys.exit("The download must have the mod vector-ui in it, and no others:\n  " + "\n  ".join(files))

        env = dict(os.environ)
        if sys.platform == "win32":                         # as from the desktop, where MSYS2's libraries are not found
            env["PATH"] = os.path.join(os.environ["SYSTEMROOT"], "System32")
            rs2 = os.path.join(root, "Rollcage Stage II.exe")
            icon(rs2)
        elif sys.platform == "darwin":
            app = os.path.join(root, "Rollcage Stage II.app")
            subprocess.run(["codesign", "--verify", "--deep", "--strict", app], check=True)
            rs2 = os.path.join(app, "Contents", "MacOS", "rs2")
        else:
            rs2 = os.path.join(root, "rs2-uncaged")
            env["HOME"], env["XDG_DATA_HOME"] = d, os.path.join(d, "share")
            subprocess.run([os.path.join(root, "install.sh")], check=True, env=env, stdout=subprocess.DEVNULL)
            program(os.path.join(d, "share", "rs2-uncaged", "rs2-uncaged"), env)
        program(rs2, env)


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--download":
        return download(os.path.abspath(sys.argv[2]))
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"):
        sys.exit(__doc__)
    game_files()
    tools()
    example_mod()
    program(os.path.abspath(sys.argv[1]))
    icon(os.path.abspath(sys.argv[1]))
    updates(os.path.abspath(sys.argv[1]))


if __name__ == "__main__":
    main()
