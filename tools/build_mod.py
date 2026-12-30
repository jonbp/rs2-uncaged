#!/usr/bin/env python3
"""Compile a code mod, and optionally put it in the game's mods folder.

usage: python3 tools/build_mod.py <mod folder> [--install [MODS_DIR]]

Builds every .c file in the folder into the library that mod.json names, for the
system you are on. --install then copies the finished mod to mods/<id> (or to
MODS_DIR/<id>), leaving the sources behind. A mod without "library" is only checked
and copied.
"""
import glob
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
EXT = {"darwin": "dylib", "win32": "dll"}.get(sys.platform, "so")


def main():
    args = sys.argv[1:]
    if not args or args[0].startswith("-"):
        sys.exit(__doc__)
    src = os.path.abspath(args[0])
    try:
        info = json.load(open(os.path.join(src, "mod.json"), encoding="utf-8"))
    except (OSError, ValueError) as e:
        sys.exit(f"{src}/mod.json: {e}")
    if not re.fullmatch(r"[a-z0-9_-]{1,63}", str(info.get("id", ""))):
        sys.exit('mod.json needs an "id" of a-z, 0-9, - and _')
    lib = info.get("library")
    if lib:
        code = sorted(glob.glob(os.path.join(src, "*.c")))
        if not code:
            sys.exit(f"{src}: no .c files for library {lib}")
        out = os.path.join(src, f"{lib}.{EXT}")
        cmd = [os.environ.get("CC", "clang"), "-O2", "-Wall", "-Wextra", "-shared", "-I", os.path.join(ROOT, "sdk"), "-o", out, *code]
        if sys.platform == "darwin":
            cmd[1:1] = ["-arch", "arm64", "-arch", "x86_64"]        # one file for both kinds of Mac
        if sys.platform != "win32":
            cmd.insert(1, "-fPIC")
        subprocess.run(cmd, check=True)
        print("built", os.path.relpath(out))
    if "--install" in args:
        i = args.index("--install")
        mods = os.path.abspath(args[i + 1]) if i + 1 < len(args) else os.path.join(ROOT, "mods")
        dst = os.path.join(mods, info["id"])
        if os.path.realpath(dst) == os.path.realpath(src):
            sys.exit("the mod is already in the mods folder")
        if os.path.exists(dst) and not os.path.isfile(os.path.join(dst, "mod.json")):
            sys.exit(f"{dst} exists and is not a mod; not touching it")
        # copies over an installed version; files the new one no longer has are left alone
        shutil.copytree(src, dst, dirs_exist_ok=True, ignore=shutil.ignore_patterns("*.c", "*.h", ".*"))
        print("installed", os.path.relpath(dst))


if __name__ == "__main__":
    main()
