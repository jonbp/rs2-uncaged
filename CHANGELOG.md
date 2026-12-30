# Changelog

All notable changes to this project are listed here. The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org).

## [Unreleased]

## [1.0.0] - 2026-12-30

The first release. It has only been played on an Apple silicon Mac so far.

### Added

- The game's code from the European disc (SCES-01922), translated to C and compiled for your computer, with a runtime that stands in for the console.
- Widescreen: any window shape, or 4:3, 16:9 or 21:9.
- Smooth motion: frames drawn in between the game's own, at your display's rate or up to a limit you choose.
- Drawing with Vulkan at the full size of the window, with up to 8× anti-aliasing and three texture filters.
- Exact corner positions, without the PlayStation's wobble and bent textures. This can be turned off.
- View distance: *Original*, *Far* or *Full detail*.
- PAL or NTSC speed, and an emulated processor up to 8 times as fast as the console's.
- One or two players, controller rumble, saved games, and music from your disc or your own.
- A launcher for the disc image, picture, speed, sound, controls and mods, for mouse, keyboard or gamepad.
- Mods that replace files, music and texts, change values, redraw the interface as vector art, or run their own C code.
- The *Vector interface* mod, which redraws the menus, loading screens and race display. It is on from the start.
- Downloads for macOS (Apple silicon), Windows (x86-64) and Linux (x86-64), with everything except the game's code already compiled. `tools/setup.py` adds that from your own disc.

[Unreleased]: https://github.com/jonbp/rs2-recomp/compare/v1.0.0...HEAD
[1.0.0]: https://github.com/jonbp/rs2-recomp/releases/tag/v1.0.0
