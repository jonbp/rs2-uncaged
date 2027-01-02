#!/usr/bin/env python3
"""Go from your own Rollcage Stage II disc image, European or USA, to a build with the game's code translated and compiled in.

This is only for working on the project, and a little faster than the downloads. Those run
the code from the disc instead, and so does a build made with cmake -DRS2_STANDALONE=ON.

usage: python3 tools/setup.py "/path/to/Rollcage Stage II.cue" [--no-build]
       python3 tools/setup.py --build-only      (the disc has been translated before)

Steps: extract the disc's data track to disc/, recompile the game code into
generated/, then build build/release/rs2 with CMake. Needs Python 3.9+, CMake,
Ninja, Clang, SDL3, glslc and a Vulkan driver. On macOS:

    brew install cmake ninja sdl3 shaderc molten-vk vulkan-loader
"""
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))


def run(*cmd):
    print("+", " ".join(f'"{c}"' if " " in c else c for c in cmd), flush=True)
    subprocess.run(cmd, check=True, cwd=ROOT)


def data_track(cue):
    """First FILE of the cue sheet: the disc's data track."""
    m = re.search(r'^\s*FILE\s+"([^"]+)"', open(cue, encoding="latin-1").read(), re.M)
    if not m:
        sys.exit(f"{cue}: no FILE line")
    path = os.path.join(os.path.dirname(os.path.abspath(cue)), m[1])
    if not os.path.isfile(path):
        sys.exit(f"missing {path}")
    return path


def translate(cue):
    disc, track = os.path.join(ROOT, "disc"), data_track(cue)
    files = subprocess.run([sys.executable, "tools/psxiso.py", "list", track], check=True, cwd=ROOT, capture_output=True, text=True).stdout
    versions = json.load(open(os.path.join(ROOT, "config", "images.json")))["discs"]
    this = next((v for v in versions if v["exe"] in files), None)
    if not this:
        sys.exit("this disc is not Rollcage Stage II, " + " or ".join(f"{v['name']} ({v['code']})" for v in versions))
    if not os.path.isfile(os.path.join(disc, "SPEED.IMG")):
        run(sys.executable, "tools/psxiso.py", "extract", track, disc)
    elif not os.path.isfile(os.path.join(disc, this["exe"])):
        sys.exit(f"disc/ has the files of another version, and this is the {this['name']} disc. Delete disc/ first.")
    run(sys.executable, "recomp/recomp.py", "config/images.json", "disc", "generated")


def need(*tools):
    for tool in tools:
        if not shutil.which(tool):
            sys.exit(f"{tool} is not installed; see \"Build it yourself\" in README.md")


def build():
    need("cmake", "ninja", "clang", "glslc")
    run("cmake", "-S", ".", "-B", "build/release", "-G", "Ninja", "-DCMAKE_C_COMPILER=clang")
    run("cmake", "--build", "build/release")


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--build-only" in sys.argv:
        if args:
            sys.exit(__doc__)
    elif len(args) != 1 or not args[0].lower().endswith(".cue"):
        sys.exit(__doc__)
    else:
        translate(os.path.abspath(args[0]))
    if "--no-build" in sys.argv:
        return
    build()
    if sys.platform == "darwin":
        run(sys.executable, "tools/make_app.py")
        print('\nDone. Open "build/Rollcage Stage II.app", or run build/release/rs2')
    else:
        print("\nDone. Run build/release/rs2")


if __name__ == "__main__":
    main()
