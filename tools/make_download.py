#!/usr/bin/env python3
"""Make the download for the Releases page, for the system you are on.

usage: python3 tools/make_download.py <version>

The download is ready to play and needs nothing else installed: the program, the
libraries it uses and the mods in this repository. It has no files from the game in it,
as the program runs the game's code from the player's disc (runtime/play.c). The result
is put in build/: a .dmg on macOS, a .zip on Windows, a .tar.gz on Linux. On Linux, run
tools/linux_tools.sh first, on the oldest system that the download should work on.
"""
import os
import platform
import re
import shutil
import struct
import subprocess
import sys

import make_app

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
SYSTEM = {"darwin": "macos", "win32": "windows"}.get(sys.platform, "linux")
TEXTS = ("README.md", "CHANGELOG.md", "LICENSE")


def machine(program):
    """The processor that the program is for. MSYS2's shell is emulated on ARM, so there only the program itself is sure to tell."""
    if SYSTEM == "windows":
        d = open(program, "rb").read(4096)
        return {0x8664: "x86_64", 0xAA64: "arm64"}[struct.unpack_from("<H", d, struct.unpack_from("<I", d, 0x3C)[0] + 4)[0]]
    name = platform.machine().lower()
    return {"amd64": "x86_64", "aarch64": "arm64"}.get(name, name)


def imports(path):
    """Names of the libraries that a Windows program or library needs."""
    d = open(path, "rb").read()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    count, optional = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    sections = [struct.unpack_from("<8x4I", d, pe + 24 + optional + 40 * i) for i in range(count)]

    def at(rva):
        return next(rva - va + raw for _, va, size, raw in sections if va <= rva < va + size)
    table, out = struct.unpack_from("<I", d, pe + 24 + 120)[0], []
    while table and (name := struct.unpack_from("<I", d, at(table) + 12)[0]):
        out.append(d[at(name):d.index(b"\0", at(name))].decode())
        table += 20
    return out


def windows(program, folder):
    exe = os.path.join(folder, make_app.NAME + ".exe")
    shutil.copy(program, exe)
    bin_ = os.path.dirname(shutil.which("clang"))
    todo, have = [exe], set()
    while todo:                                             # what is not in MSYS2 is part of Windows
        for name in imports(todo.pop()):
            if name not in have and os.path.isfile(os.path.join(bin_, name)):
                have.add(name)
                todo.append(shutil.copy(os.path.join(bin_, name), folder))
    print("libraries:", ", ".join(sorted(have)))
    for package in ("sdl3", "libiconv"):
        shutil.copytree(os.path.join(bin_, "..", "share", "licenses", package), os.path.join(folder, "licenses", package))


def linux(program, folder):
    exe = os.path.join(folder, "rs2-uncaged")
    shutil.copy(program, exe)
    subprocess.run(["strip", exe], check=True)
    needs = set(re.findall(r"^\s*(lib\S+)", make_app.out("ldd", exe), re.M)) - {"libc.so.6", "libm.so.6"}
    if needs:
        sys.exit(f"A player may not have {', '.join(sorted(needs))}: build with the SDL from tools/linux_tools.sh")
    os.makedirs(os.path.join(folder, "licenses"))
    shutil.copy("/usr/local/share/licenses/SDL3/LICENSE.txt", os.path.join(folder, "licenses", "sdl3.txt"))
    shutil.copytree(os.path.join(ROOT, "assets", "icons"), os.path.join(folder, "icons"), ignore=shutil.ignore_patterns("*.bmp"))
    shutil.copy(os.path.join(ROOT, "assets", "icon.svg"), os.path.join(folder, "icons"))
    shutil.copy(os.path.join(ROOT, "cmake", "rs2-uncaged.desktop"), folder)
    shutil.copy(os.path.join(ROOT, "tools", "install.sh"), folder)
    os.chmod(os.path.join(folder, "install.sh"), 0o755)


def main():
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"):
        sys.exit(__doc__)
    version = sys.argv[1]
    build = os.path.join(ROOT, "build", "download")
    subprocess.run(["cmake", "-S", ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_C_COMPILER=clang", "-DRS2_STANDALONE=ON",
                    "-DRS2_VERSION=" + version.lstrip("v")], check=True)
    subprocess.run(["cmake", "--build", build], check=True)
    program = os.path.join(build, "rs2.exe" if SYSTEM == "windows" else "rs2")

    name = f"rs2-uncaged-{version}-{SYSTEM}-{machine(program)}"
    folder = os.path.join(ROOT, "build", name)
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder)
    if SYSTEM == "macos":
        make_app.make(program, folder, version.lstrip("v"))
        os.symlink("/Applications", os.path.join(folder, "Applications"))
        made = folder + ".dmg"
        subprocess.run(["hdiutil", "create", "-quiet", "-volname", make_app.NAME, "-srcfolder", folder, "-ov", "-format", "UDZO", made], check=True)
    else:
        (windows if SYSTEM == "windows" else linux)(program, folder)
        make_app.copy_mods(os.path.join(folder, "mods"))
        for f in TEXTS:
            shutil.copy(os.path.join(ROOT, f), folder)
        made = shutil.make_archive(folder, "zip" if SYSTEM == "windows" else "gztar", os.path.dirname(folder), name)
    shutil.rmtree(folder)
    print("made", os.path.relpath(made, ROOT))


if __name__ == "__main__":
    main()
