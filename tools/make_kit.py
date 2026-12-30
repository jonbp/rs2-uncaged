#!/usr/bin/env python3
"""Make the download for the Releases page, for the system you are on.

usage: python3 tools/make_kit.py <version>

The download is this repository plus prebuilt/, a folder with everything except the
game's code already compiled. It has no files from the game in it: tools/setup.py makes
those on the player's computer, from their own disc. The result is put in build/.
"""
import os
import platform
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
SYSTEM = {"darwin": "macos", "win32": "windows"}.get(sys.platform, "linux")
MACHINE = {"amd64": "x86_64", "aarch64": "arm64"}.get(platform.machine().lower(), platform.machine().lower())


def out(*cmd):
    return subprocess.run(cmd, check=True, stdout=subprocess.PIPE, text=True, encoding="utf-8", cwd=ROOT).stdout


def mac_libraries(kit):
    """SDL and the Vulkan driver, for the app. The other systems have packages for them."""
    os.makedirs(os.path.join(kit, "licenses"))
    for package, name, licence in (("sdl3", "libSDL3.0.dylib", "LICENSE.txt"), ("molten-vk", "libMoltenVK.dylib", "LICENSE")):
        prefix = out("brew", "--prefix", package).strip()
        copy = os.path.join(kit, name)
        shutil.copy(os.path.realpath(os.path.join(prefix, "lib", name)), copy)
        os.chmod(copy, 0o755)
        out("install_name_tool", "-id", f"@rpath/{name}", copy)
        out("codesign", "--force", "--sign", "-", copy)
        shutil.copy(os.path.join(prefix, licence), os.path.join(kit, "licenses", f"{package}.txt"))


def main():
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"):
        sys.exit(__doc__)
    version = sys.argv[1]
    build = os.path.join(ROOT, "build", "kit")
    # RS2_CHECK_ONLY: configure without generated/, which must not be used here even if it exists
    subprocess.run(["cmake", "-S", ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_C_COMPILER=clang", "-DRS2_CHECK_ONLY=ON"], check=True)
    subprocess.run(["cmake", "--build", build, "--target", "rs2_runtime"], check=True)

    name = f"rs2-recomp-{version}-{SYSTEM}-{MACHINE}"
    folder = os.path.join(ROOT, "build", name)
    shutil.rmtree(folder, ignore_errors=True)
    for f in filter(None, out("git", "ls-files", "-z").split("\0")):    # only what is in the repository, so nothing from a disc
        if not f.startswith(".git"):
            os.makedirs(os.path.dirname(os.path.join(folder, f)), exist_ok=True)
            shutil.copy(os.path.join(ROOT, f), os.path.join(folder, f))
    kit = os.path.join(folder, "prebuilt")
    os.makedirs(kit)
    shutil.copy(os.path.join(build, "librs2_runtime.a"), kit)
    with open(os.path.join(kit, "version.txt"), "w", encoding="utf-8") as f:
        f.write(version + "\n")
    if SYSTEM == "macos":
        mac_libraries(kit)
    made = shutil.make_archive(folder, "gztar" if SYSTEM == "linux" else "zip", os.path.dirname(folder), name)
    shutil.rmtree(folder)
    print("made", os.path.relpath(made, ROOT))


if __name__ == "__main__":
    main()
