#!/usr/bin/env python3
"""Make the icons again after changing assets/icon.svg or icon-small.svg.

usage: python3 tools/make_icons.py      (needs rsvg-convert and ImageMagick; the Mac icon needs a Mac)

The build uses the finished files, so only someone who changes the icon needs this.
"""
import os
import subprocess
import sys
import tempfile

ASSETS = os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(__file__))), "assets")
SMALL = 32              # up to this size the full drawing turns to mush


# Mac icons have an empty border: a wider view of the same drawing
BORDER = {"icon.svg": ("100 100 824 824", "0 0 1024 1024"), "icon-small.svg": ("0 0 16 16", "-1.95 -1.95 19.9 19.9")}


def draw(size, path, border=False):
    source = "icon-small.svg" if size <= SMALL else "icon.svg"
    svg = open(os.path.join(ASSETS, source), encoding="utf-8").read()
    if border:
        svg = svg.replace('viewBox="%s"' % BORDER[source][0], 'viewBox="%s"' % BORDER[source][1])
    subprocess.run(["rsvg-convert", "-w", str(size), "-h", str(size), "-o", path], input=svg.encode(), check=True)


def main():
    icons = os.path.join(ASSETS, "icons")
    os.makedirs(icons, exist_ok=True)
    for size in (16, 24, 32, 48, 64, 128, 256):
        draw(size, os.path.join(icons, f"{size}.png"))
    with tempfile.TemporaryDirectory() as d:
        parts = []
        for size in (16, 20, 24, 32, 40, 48, 64, 128, 256):
            parts.append(os.path.join(d, f"{size}.png"))
            draw(size, parts[-1])
        subprocess.run(["magick", *parts, os.path.join(ASSETS, "icon.ico")], check=True)
    subprocess.run(["magick", os.path.join(icons, "128.png"), "BMP:" + os.path.join(icons, "window.bmp")], check=True)
    print("made assets/icon.ico and assets/icons/")
    if sys.platform == "darwin":
        with tempfile.TemporaryDirectory() as d:
            folder = os.path.join(d, "icon.iconset")
            os.mkdir(folder)
            for size in (16, 32, 128, 256, 512):
                draw(size, os.path.join(folder, f"icon_{size}x{size}.png"), True)
                draw(size * 2, os.path.join(folder, f"icon_{size}x{size}@2x.png"), True)
            subprocess.run(["iconutil", "-c", "icns", "-o", os.path.join(ASSETS, "icon.icns"), folder], check=True)
        print("made assets/icon.icns")


if __name__ == "__main__":
    main()
