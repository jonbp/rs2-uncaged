#!/usr/bin/env python3
"""Record again which parts of the program a race needs most, after larger changes to runtime/.

usage: python3 tools/make_profile.py <game.cue>      (needs llvm-profdata, which comes with Clang or LLVM)

Builds the program so that it counts how often everything runs, drives two races without a
window, one of them with the graphics chip, and writes the counts to cmake/rs2.proftext. The
build gives them to the compiler (see CMakeLists.txt). They are numbers only: nothing in that
file is from the game.
"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
PROFILE = os.path.join(ROOT, "cmake", "rs2.proftext")
FRAMES = 4000


def controls():
    """From the start of the game to a race, and then, for the menus in it, out of that race. See runtime/headless.c."""
    for at in range(300, 1921, 120):
        yield f"{at} START 6\n{at + 60} CROSS 6\n"
    yield "2300 CROSS 1300\n"
    for at in range(2700, 3600, 400):
        yield f"{at} LEFT 25\n{at + 200} RIGHT 25\n"
    yield "3650 START 6\n3710 UP 6\n3770 UP 6\n3830 CROSS 6\n"


def main():
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"):
        sys.exit(__doc__)
    build = os.path.join(ROOT, "build", "profile")
    subprocess.run(["cmake", "-S", ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_C_COMPILER=clang", "-DRS2_STANDALONE=ON", "-DRS2_RECORD_PROFILE=ON"], check=True)
    subprocess.run(["cmake", "--build", build], check=True)
    beside = subprocess.run(["clang", "-print-prog-name=llvm-profdata"], stdout=subprocess.PIPE, text=True, check=True).stdout.strip()
    with tempfile.TemporaryDirectory() as d:
        script = os.path.join(d, "controls.txt")
        with open(script, "w", encoding="utf-8") as f:
            f.writelines(controls())
        races = []
        for name, more in (("sound", []), ("pictures", ["--gpu", "--smooth", "on", "--size", "1280x720"])):
            data = os.path.join(d, name)
            os.mkdir(data)
            races.append(subprocess.Popen(
                [os.path.join(build, "rs2"), "--headless", "--data", data, "--mods", os.path.join(ROOT, "mods"), "--disc", sys.argv[1],
                 "--distance", "far", "--input", script, "--frames", str(FRAMES), *more],
                env={**os.environ, "LLVM_PROFILE_FILE": os.path.join(d, name + ".profraw")}))
        if any([r.wait() for r in races]):
            sys.exit("The program did not get to the end of the race.")
        # --sparse leaves out what never ran: that is compiled as usual, not as if it were never needed
        subprocess.run([beside, "merge", "--sparse", "--text", "-o", PROFILE, *(os.path.join(d, name + ".profraw") for name in ("sound", "pictures"))], check=True)
    print("Wrote", os.path.relpath(PROFILE, ROOT))


if __name__ == "__main__":
    main()
