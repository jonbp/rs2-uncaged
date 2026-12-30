#!/usr/bin/env python3
"""Go from your own Rollcage Stage II disc image to a playable build.

usage: python3 tools/setup.py "/path/to/Rollcage Stage II.cue" [--no-build]
       python3 tools/setup.py --build-only      (the disc has been translated before)

Steps: extract the disc's data track to disc/, recompile the game code into
generated/, then build build/release/rs2 with CMake. Needs Python 3.9+, CMake,
Ninja, Clang, SDL3, glslc and a Vulkan driver. On macOS:

    brew install cmake ninja sdl3 shaderc molten-vk vulkan-loader

A download from the Releases page has a prebuilt/ folder with everything except the
game's code. Then only that code is compiled, and CMake, Ninja and glslc are not needed.
"""
import glob
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
KIT = os.path.join(ROOT, "prebuilt")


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
    disc = os.path.join(ROOT, "disc")
    if not os.path.isfile(os.path.join(disc, "SPEED.IMG")):
        run(sys.executable, "tools/psxiso.py", "extract", data_track(cue), disc)
    if not os.path.isfile(os.path.join(disc, "SCES_019.22")):
        sys.exit("this disc is not Rollcage Stage II (Europe), SCES-01922")
    run(sys.executable, "recomp/recomp.py", "config/images.json", "disc", "generated")


def need(*tools):
    for tool in tools:
        if not shutil.which(tool):
            sys.exit(f"{tool} is not installed; see \"What you need\" in README.md")


def build_with_kit():
    """Compile the game's code and link it with prebuilt/, which tools/make_kit.py made."""
    need("clang")
    out = os.path.join(ROOT, "build", "release")
    objects = os.path.join(out, "game")
    shutil.rmtree(objects, ignore_errors=True)
    os.makedirs(objects)
    sources = sorted(glob.glob(os.path.join(ROOT, "generated", "*.c")))
    if not sources:
        sys.exit('no translated code: run python3 tools/setup.py "/path/to/Rollcage Stage II.cue"')

    def compile_one(source):
        o = os.path.join(objects, os.path.basename(source)[:-2] + ".o")
        subprocess.run(["clang", "-std=gnu11", "-O1", "-w", *([] if sys.platform == "win32" else ["-fPIC"]),
                        "-I", os.path.join(ROOT, "runtime"), "-I", os.path.join(ROOT, "generated"), "-c", source, "-o", o], check=True)
        return o

    print(f"compiling the game's code, {len(sources)} files", flush=True)
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        cmd = ["clang", *pool.map(compile_one, sources)]
    runtime = os.path.join(KIT, "librs2_runtime.a")
    if sys.platform == "darwin":                            # SDL is in the app, or in prebuilt/ without one
        cmd += [runtime, os.path.join(KIT, "libSDL3.0.dylib")]
        for path in ("@executable_path/../Frameworks", "@executable_path/../../prebuilt"):
            cmd += ["-Xlinker", "-rpath", "-Xlinker", path]
        program = "rs2"
    else:                                                   # all of the archive: nothing refers to the Windows icon in it
        cmd += ["-Wl,--whole-archive", runtime, "-Wl,--no-whole-archive"]
        cmd += ["-l:libSDL3.dll.a", "-static", "-lpthread"] if sys.platform == "win32" else ["-l:libSDL3.so.0", "-lm", "-ldl"]
        program = "rs2.exe" if sys.platform == "win32" else "rs2"
    print("linking", flush=True)
    subprocess.run([*cmd, "-o", os.path.join(out, program)], check=True)
    if sys.platform == "win32":                             # so that it also starts outside the MSYS2 window
        for dll in ("SDL3.dll", "libiconv-2.dll"):
            shutil.copy(os.path.join(os.path.dirname(shutil.which("clang")), dll), out)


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
    if os.path.isdir(KIT):
        build_with_kit()
    else:
        build()
    if sys.platform == "darwin":
        run(sys.executable, "tools/make_app.py")
        print('\nDone. Open "build/Rollcage Stage II.app", or run build/release/rs2')
    else:
        print("\nDone. Run build/release/rs2")


if __name__ == "__main__":
    main()
