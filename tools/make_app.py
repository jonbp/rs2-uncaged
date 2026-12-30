#!/usr/bin/env python3
"""Make a Mac app from build/release/rs2.

usage: python3 tools/make_app.py [folder]      (default: build)

The app contains everything it needs, including SDL and the Vulkan driver, and can be
moved to Applications. It also contains the game's code from your disc, so do not give
it to anyone.
"""
import os
import platform
import plistlib
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
NAME = "Rollcage Stage II"
ID = "org.rs2-recomp.rs2"
KIT = os.path.join(ROOT, "prebuilt")        # in a download from the Releases page, with its own SDL and driver


def out(*cmd):
    return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout


def version():
    try:
        return open(os.path.join(KIT, "version.txt"), encoding="utf-8").read().strip().lstrip("v")
    except OSError:
        return "0.0.0"                      # built from the repository, not from a release


def find_driver():
    for folder in (KIT, "/opt/homebrew/lib", "/usr/local/lib"):
        path = f"{folder}/libMoltenVK.dylib"
        if os.path.isfile(path):
            return path
    sys.exit("MoltenVK is not installed: brew install molten-vk")


def main():
    if sys.platform != "darwin":
        sys.exit("this is only for Macs")
    if any(a.startswith("-") for a in sys.argv[1:]):
        sys.exit(__doc__)
    program = os.path.join(ROOT, "build/release/rs2")
    if not os.path.isfile(program):
        sys.exit("build the game first: python3 tools/setup.py <game.cue>")
    folder = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(ROOT, "build")
    app = os.path.join(folder, NAME + ".app")
    if os.path.exists(app):
        try:
            old = plistlib.load(open(os.path.join(app, "Contents/Info.plist"), "rb"))
        except (OSError, ValueError, plistlib.InvalidFileException):
            old = {}
        if old.get("CFBundleIdentifier") != ID:
            sys.exit(f"{app} exists and was not made by this tool; not touching it")

    new = app + ".new"
    shutil.rmtree(new, ignore_errors=True)
    for d in ("MacOS", "Frameworks", "Resources"):
        os.makedirs(os.path.join(new, "Contents", d))
    exe = os.path.join(new, "Contents/MacOS/rs2")
    shutil.copy(program, exe)
    shutil.copy(os.path.join(ROOT, "assets/icon.icns"), os.path.join(new, "Contents/Resources/icon.icns"))

    # every library that is not part of macOS goes into the app
    libs = [m for m in re.findall(r"^\t(/\S+)", out("otool", "-L", program), re.M) if not m.startswith(("/usr/lib/", "/System/"))]
    if os.path.isdir(KIT):
        libs.append(os.path.join(KIT, "libSDL3.0.dylib"))
    signed = []
    for path in libs + [find_driver()]:
        name = "libMoltenVK.dylib" if "MoltenVK" in path else os.path.basename(path)
        copy = os.path.join(new, "Contents/Frameworks", name)
        shutil.copy(os.path.realpath(path), copy)
        os.chmod(copy, 0o755)
        out("install_name_tool", "-id", f"@rpath/{name}", copy)
        if path in libs:
            out("install_name_tool", "-change", path, f"@executable_path/../Frameworks/{name}", exe)
        signed.append(copy)
        left = [m for m in re.findall(r"^\t(/\S+)", out("otool", "-L", copy), re.M) if not m.startswith(("/usr/lib/", "/System/"))]
        if left:
            sys.exit(f"{name} needs {left[0]}, which this tool does not know how to include")
    needs = [m for f in [exe] + signed for m in re.findall(r"minos (\d+(?:\.\d+)*)", out("otool", "-l", f))]
    minimum = max(needs, key=lambda v: [int(x) for x in v.split(".")], default=platform.mac_ver()[0])

    why = "Your disc image can be in this folder."
    with open(os.path.join(new, "Contents/Info.plist"), "wb") as f:
        plistlib.dump({
            "CFBundleName": NAME, "CFBundleDisplayName": NAME, "CFBundleIdentifier": ID, "CFBundleExecutable": "rs2",
            "CFBundleIconFile": "icon", "CFBundlePackageType": "APPL", "CFBundleShortVersionString": version(), "CFBundleVersion": "1",
            "CFBundleInfoDictionaryVersion": "6.0", "LSMinimumSystemVersion": minimum,
            "LSApplicationCategoryType": "public.app-category.racing-games", "LSSupportsGameMode": True,
            "NSHighResolutionCapable": True, "NSDocumentsFolderUsageDescription": why,
            "NSDownloadsFolderUsageDescription": why, "NSDesktopFolderUsageDescription": why,
        }, f)
    for f in signed + [new]:                                # changing a file breaks its signature: sign for this Mac
        out("codesign", "--force", "--sign", "-", f)
    out("codesign", "--verify", "--deep", "--strict", new)
    if os.path.exists(app):
        shutil.rmtree(app)
    os.rename(new, app)
    print(f"made {app} (macOS {minimum} or newer, {platform.machine()})")


if __name__ == "__main__":
    main()
