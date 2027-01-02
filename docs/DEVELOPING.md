# Working on rs2-uncaged

How the project is put together, how it is checked, and how releases are made. The [README](../README.md#build-it-yourself) says how to build it, and [MODDING.md](MODDING.md) how to make mods.

## Folders

| Folder | |
|---|---|
| `runtime/` | What stands in for the console: graphics, sound, disc, memory card, controllers, BIOS, timing, mods, races over a network. `play.c` runs the game's code in a standalone build |
| `standalone/` | What `play.c` has to know about the game's code on each version of the disc: addresses and checksums, made by the translator |
| `recomp/` | The translator: finds every function in the game's code images and writes it as C |
| `config/` | `images.json`: which code is on each version of the disc, and where it runs. `moved_usa.json`: where things from the European version are in the USA version |
| `sdk/` | The one header a code mod needs |
| `mods/vector-ui/` | The *Vector interface* mod. Other mods you put in `mods/` are not part of the repository |
| `tools/` | Setup, disc and archive extraction, mod building, the downloads |
| `docs/` | This page, how to make mods, the diagrams and the screenshots |
| `assets/`, `third_party/` | The logo, icons and launcher's fonts; three small libraries for fonts, drawings and PNG files |

## Details that are unusual

- **Both ways give the same race.** `play.c` counts the same processor cycles and makes the same changes to the game as the translated C code, so a race comes out the same in both, down to the last pixel and sound sample. That is also how to test a change: run both with the same `--input` script and compare.
- **In-between frames.** The game sends each picture to be drawn a little before it shows it. While one is on screen the next is already known, so every object is matched to where it will be next and the picture is redrawn part of the way there.
- **Some of the game's functions are rewritten.** The ones that took the most time, for drawing the track (`runtime/track.c`) and for what cars touch (`runtime/contacts.c`), are in C by hand, in both kinds of build. Each does exactly what the original does: the same changes to memory, the same number of processor cycles, and interrupts at the same moments, because the sound and shared races depend on all three. `runtime/native.c` puts them in place only where it finds the code it expects. If a mod has patched one, the original runs, and hooks work as on any other function.
- **Hidden surfaces are left out.** The game draws from back to front, so much of what it draws is covered again. `sort_batch()` in `runtime/render.c` has the solid shapes drawn from front to back instead, with their place in the game's order as the depth, and the graphics chip skips what is covered. The picture is the same, to the last bit.
- **Work and display overlap.** The pictures of one moment are shown while the game's code is already working on the next. What the game sends to be drawn waits in a log until then, so nothing on the screen can change halfway.
- **Pictures hardly wait for the display.** A display takes them in turn, and about three can be waiting, each of which makes the controls feel a refresh slower. So they are made a tiny bit slower than the display shows them, and each stands for the moment it is made at. `show()` in `runtime/window.c` explains it. *Input lag* in the launcher, or `--lag original`, brings back the longer wait of earlier versions. The rest is the game's own, as on a PlayStation: it takes 8 or 9 sixtieths of a second from reading the controller to showing what came of it.
- **The console's own picture is drawn only if somebody looks.** That is done small and in software, by a thread of its own, because the game may read it back. It hardly ever does, so the shapes wait, and are dropped when the game clears the picture. Anything that looks at video memory calls `gpu_sync()` first, which draws what is still waiting.
- **Longer view.** The console's memory has a fixed place for every piece of distant track it can draw. The other pieces get places in extra memory that a PlayStation does not have.
- **Races over a network.** Every computer runs the whole race itself, and only the controls travel. A step of the game depends on nothing but the step before it and the controls, so the race is the same everywhere, down to the last bit. A sum of all cars' positions is compared once a second to make sure. The start of `runtime/online.c` says how it works.
- **Two race programs.** The disc holds two builds of the race code, the second for mirrored tracks. The runtime and mods work with either.
- **Two versions of the disc.** The European and the USA version were made from nearly the same source: 15 of the 1,374 functions in the race code are different, and everything after them has moved. All addresses in the runtime and in mods are the European ones. `mods_address()` turns them into those of the disc in use, with the table in `config/moved_usa.json`. The USA pictures are 240 lines high, the European ones 256.
- **A second, simpler interpreter** runs code that neither of them knows, such as functions that a mod has patched in a translated build.

## Building again after a change

In a translated build, `cmake --build build/release` is enough after changing the runtime, and on macOS `python3 tools/make_app.py` makes the app again. A program you built yourself has no version, so it never looks for updates.

After a change to `config/images.json` or to what the translator changes in the game, make `standalone/` again. Each version has a file of its own there, which needs that disc, extracted with `tools/psxiso.py`:

```sh
python3 recomp/recomp.py --standalone config/images.json disc standalone
```

`config/moved_usa.json` only has to be made again if the addresses in `config/images.json` change, and needs both discs: `python3 recomp/line_up.py config/images.json <European folder> <USA folder>`. A translated build is for the version it was made from.

The compiler knows from `cmake/rs2.proftext` which parts of the program a race needs most, which makes it about a tenth faster. The file holds only counts, nothing from the game. What has changed since it was made is compiled as usual, so an old one does no harm. After larger changes to the runtime, record it again, which takes less than a minute and needs the disc:

```sh
python3 tools/make_profile.py game.cue
```

Without `llvm-profdata`, which is part of LLVM, the build leaves it out and says so.

## Checks

After changing one of the rewritten functions, build with `-DRS2_CHECK_NATIVE=ON` and run a race with `--headless` and an `--input` script. Every call then runs the original as well, from the same state, and the program prints what came out differently. `RS2_CHECK_EVERY=7` in the environment compares only every seventh call, which is much faster. `RS2_CHECK_JUNK=1` also fills the registers and the stack that a function may leave anything in, to show that nobody reads them. Compare the sound of a whole race too (`--wav`): it also depends on when interrupts come.

`.github/workflows/check.yml` runs on every push and pull request. It makes the standalone build on macOS, Linux and Windows (x86-64 and ARM), then runs `tools/check.py`, which checks that no game files were committed, that the tools and the example mod build, that the program starts and has its icon, and that it finds out about newer versions. There is no disc there, so it cannot play the game, and it uploads nothing. To run the same check yourself:

```sh
cmake -S . -B build/check -G Ninja -DCMAKE_C_COMPILER=clang -DRS2_STANDALONE=ON
cmake --build build/check
python3 tools/check.py build/check/rs2
```

## Releases

`.github/workflows/release.yml` makes the downloads. Pushing a tag such as `v1.0.0` builds them on macOS, Linux and Windows (x86-64 and ARM), then starts each one on clean computers without any developer tools, and puts them on the Releases page if all of that worked. Started by hand from the Actions page, it does the same without publishing anything.

`tools/make_download.py` makes a download: the standalone program, the libraries it needs and the *Vector interface* mod. It has no code from the game in it.

Versions follow [Semantic Versioning](https://semver.org). The tag is the only place where the version is set: `tools/make_download.py` puts it in the program, whose launcher shows it and compares it with the newest release. In a build of your own, the launcher shows the last version and the number of commits since, such as 1.2.1+12, and does not look for updates. Pre-releases are not offered to anyone. Before making one, move the *Unreleased* part of [CHANGELOG.md](../CHANGELOG.md) under the new version, which the release page then shows:

- **Major** (`2.0.0`): mods, settings or saved games from the version before no longer work.
- **Minor** (`1.1.0`): something new, and everything from before still works.
- **Patch** (`1.0.1`): only fixes.

A tag such as `v1.1.0-beta.1` is published as a pre-release.
