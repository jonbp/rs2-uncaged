#!/usr/bin/env python3
"""Go from your own Rollcage Stage II disc image to a playable build.

usage: python3 tools/setup.py "/path/to/Rollcage Stage II.cue" [--no-build]

Steps: extract the disc's data track to disc/, recompile the game code into
generated/, then build build/release/rs2 with CMake. Needs Python 3.9+, CMake,
Ninja, Clang, SDL3, glslc and a Vulkan driver. On macOS:

    brew install cmake ninja sdl3 shaderc molten-vk vulkan-loader
"""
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


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 1 or not args[0].lower().endswith(".cue"):
        sys.exit(__doc__)
    cue = os.path.abspath(args[0])
    disc = os.path.join(ROOT, "disc")
    if not os.path.isfile(os.path.join(disc, "SPEED.IMG")):
        run(sys.executable, "tools/psxiso.py", "extract", data_track(cue), disc)
    if not os.path.isfile(os.path.join(disc, "SCES_019.22")):
        sys.exit("this disc is not Rollcage Stage II (Europe), SCES-01922")
    run(sys.executable, "recomp/recomp.py", "config/images.json", "disc", "generated")
    if "--no-build" in sys.argv:
        return
    for tool in ("cmake", "ninja", "clang", "glslc"):
        if not shutil.which(tool):
            sys.exit(f"{tool} is not installed; see the top of tools/setup.py")
    run("cmake", "-S", ".", "-B", "build/release", "-G", "Ninja", "-DCMAKE_C_COMPILER=clang")
    run("cmake", "--build", "build/release")
    if sys.platform == "darwin":
        run(sys.executable, "tools/make_app.py")
        print('\nDone. Open "build/Rollcage Stage II.app", or run build/release/rs2')
    else:
        print("\nDone. Run build/release/rs2")


if __name__ == "__main__":
    main()
