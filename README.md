<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/logo-dark.svg">
  <img src="assets/logo.svg" alt="rs2-uncaged" width="560">
</picture>

# Rollcage Stage II, uncaged

*Rollcage Stage II* (PlayStation, Europe, SCES-01922) for Windows, macOS and Linux, let out of the console: widescreen, smooth motion at your display's rate, a sharp picture, a longer view of the track, races against others over a network, and mods, with a launcher to set it all up.

![A race in widescreen, with an explosion on the track ahead](docs/screenshots/race.jpg)

It is still the original game. The program runs the game's own code from your disc, and a runtime made for this one game takes the place of the PlayStation. Because the runtime knows the game, it can improve what a console or a general emulator has to leave alone. [How it works](#how-it-works) says more.

**You need your own copy of the disc.** No files from the game are in this project or its downloads.

[Screenshots](#screenshots) · [Download](#download) · [Play](#play) · [Play with others](#play-with-others) · [Mods](#mods) · [Known limits](#known-limits) · [Build it yourself](#build-it-yourself) · [Changelog](CHANGELOG.md)

## Screenshots

The same moment of the same race: the console's own picture on the left, rs2-uncaged on the right.

![The same view of a mountain road twice: coarse and in 4:3, then sharp and in 16:9 with more of the track to the sides](docs/screenshots/before-after.jpg)

| ![The start of a race beside a harbour](docs/screenshots/start.jpg) | ![A car about to enter a tunnel under water](docs/screenshots/tunnel.jpg) |
|---|---|
| ![The start of a race in the desert, among wind turbines](docs/screenshots/desert.jpg) | ![The menu where you choose a car, redrawn by the Vector interface mod](docs/screenshots/menu.jpg) |
| ![The launcher's Play page](docs/screenshots/launcher-play.jpg) | ![The launcher's Picture page](docs/screenshots/launcher-picture.jpg) |

## Features

**Picture**

- **Widescreen.** Any window shape works, or choose 4:3, 16:9 or 21:9. A wider shape shows more of the track; nothing is stretched. With two players, each half fills the width too. Menus keep their 4:3 layout.
- **Smooth motion.** The race runs at 30 updates a second (25 at PAL speed), as on a PlayStation, and the frames in between are drawn at your display's rate, up to a limit you choose, or as fast as your computer can go.
- **Full resolution.** Everything is drawn with Vulkan at the size of your window, with up to 8× anti-aliasing and three ways to enlarge the original textures.
- **Steady textures and shapes.** Corners are placed at their exact 3D positions, so the picture does not have the PlayStation's wobble and bent textures. You can bring them back.
- **View distance.** *Far* draws track that the console left out and keeps the detail more than twice as far away. *Full detail* draws all of the track in view at its best. Or keep it as on a PlayStation.
- **Fewer gaps and holes.** Pieces of track with different levels of detail meet without seams, and large pieces close to the camera are drawn where the console skipped them.
- **Effects that use the last picture**, such as shock waves and the wet blur on rainy tracks, work at full resolution and across the whole width.

**Game**

- **NTSC or PAL speed**, whichever way you remember it. NTSC is the default: it is 20% faster, answers your controls sooner, and keeps the race clock true to real time. PAL is the European disc's own speed.
- **Less slowdown.** The emulated processor can be up to 8 times as fast as the console's. Races and menus keep their normal speed.
- **Up to five players over a network**, each with the whole screen. One hosts, the others join. See [Play with others](#play-with-others).
- **One or two players on one computer**, on keyboard or gamepad, with sticks and rumble.
- **Saved games**, on a memory card file.
- **Music from your disc**, or your own.

**Launcher**

- Drop in your disc image, then change picture, speed, sound and mods without a terminal.
- Works with mouse, keyboard or gamepad, and every keyboard control can be changed.
- Comes back when you close the game, and says what went wrong if the game had to stop.

**Mods**

- Replace pictures, cars, tracks, texts and music, or change values, without a compiler.
- Run your own code in C when the game calls a function.
- Mods can have settings, which players change in the launcher. See [docs/MODDING.md](docs/MODDING.md).

## Download

You need the game as a `.cue` file with its `.bin` files, European version. The music is on tracks 2 to 13, so the image must include all 13.

Get the latest version from the [Releases page](https://github.com/jonbp/rs2-uncaged/releases/latest). Nothing else has to be installed, except a graphics driver with Vulkan, which most computers already have.

| System | File | To start it |
|---|---|---|
| Windows 10 or 11, x86-64 | `…-windows-x86_64.zip` | Extract the zip, then open *Rollcage Stage II*. If Windows says it protected your PC, choose *More info*, then *Run anyway* |
| macOS 15 or newer, Apple silicon | `…-macos-arm64.dmg` | Drag the app to Applications and open it. The first time macOS refuses: allow it in *System Settings → Privacy & Security* with *Open Anyway* |
| Linux, x86-64 (Debian 12, Ubuntu 24.04 or newer) | `…-linux-x86_64.tar.gz` | Unpack it and run `./rs2-uncaged`. `./install.sh` adds it to your app menu, and `./install.sh --remove` takes it out again |

The warnings appear because the downloads are not signed with a paid certificate.

This project was called rs2-recomp up to version 1.1.0, and those downloads still have the old name. On Linux, the program in them is `./rs2-recomp`.

So far the game has been played on an Apple silicon Mac and a Linux laptop. On Windows it has only been through automatic tests without a window, so expect that something there may need fixing.

### Updates

The launcher looks for a newer version each time it starts. If there is one, *Get version …* in the top right corner of the Play page opens the Releases page in your browser. Nothing is downloaded or installed by itself. Your settings, mods and saved games are in the [data folder](#where-your-files-are), so they stay when you replace the program.

To find out, it asks GitHub for the address of the newest release, with the `curl` that is part of your system. Like any website, GitHub sees your internet address then, but the launcher sends nothing about you, your computer or the game. *Look for updates* on the Game page turns it off. A program you built yourself has no version, so it never asks.

## Play

Start the program. In the launcher, drop your `.cue` file into the ring, then choose *Start game*. Picture, speed, keyboard and mod settings are on the other pages. The launcher works with mouse, keyboard or gamepad, and comes back when you close the game. If your system asks whether it can read the folder your disc is in, allow it.

The usual controls. You can change the keys on the Controls page, but not the gamepad buttons:

| PlayStation | Keyboard | Gamepad |
|---|---|---|
| D-pad | Arrow keys | D-pad, left stick |
| Cross, circle, square, triangle | X, C, Z, S | the button in the same place |
| L1, R1 | Q, W | Shoulder buttons |
| L2, R2 | 1, 2 | Triggers |
| Start, select | Enter, Backspace | Start, back |

Player 1 has the keyboard and the first gamepad, and can use either. Player 2 needs a second gamepad.

| Key | |
|---|---|
| F11, or Alt+Enter | Fullscreen |
| F12 | Save a picture of the screen in the data folder |
| M | Sound off and on |
| Tab | Hold to fast-forward. With others: hold to see places, points and connections |

### Play with others

Up to five players can race each other, each on their own computer. Everybody needs this program in the same version, their own disc image, and the same mods if those change cars, tracks or the way the game plays.

1. One player opens the launcher's Multiplayer page and chooses *Host a game*. The game starts as always, and the host's address is at the top of its menus.
2. The others choose *Join a game* and type in that address. They wait in the game's own screen for choosing a car: the one on the screen is theirs. In a corner they see what the host is doing.
3. The host picks a race in the game's own menus. It starts for everybody who is there. After the race everybody sees who won, and the host picks the next one while the others can change their cars.

- **Which races?** All kinds where cars race or fight each other: campaigns, arcade, Survivor, single races, tournaments, Pursuit, Demolition, combat and Rubble Soccer. In the games for one player, the computer drives the cars that are left. The games for two players are for everybody who has joined. Time attack, training, Scramble and Demolition for one player are for the host alone, and the others watch.
- **Everything is unlocked** while you host: all games, tracks and cars. What you have really won stays as it is, and is what you see when you play alone. The Type I and Type II campaigns are only for cars of that type, as in the original. If yours is another, you get the same car in the right type, and yours comes back afterwards.
- **The host's screen.** While you wait, a small picture shows what the host sees: the menus, a game for one, or the race you have come too late for. Square makes it larger and smaller.
- **Pursuit** with three or more players starts with everybody the same distance apart. Who is caught is out, and the last one wins.
- **Joining and leaving.** You can join at any time and are in the next race. If somebody leaves, the computer takes over their car. If the host leaves, the game is over for all.
- **When you have finished** before the others, a list shows who is still racing and in which lap. If you are out of a race before its end, you see another player's car.
- **Results.** The list at the end has all players and the computer's cars, with their times or points. In the campaign it comes on the waiting screen, after the game's own points. While you wait, Triangle shows it again. The host then gets the game's own winner screen, which has room for two: the host and the best of the others.
- **Pausing.** Only the host can pause, and then the race stops for everybody.
- **Names** are above the other players' cars, and next to them the connection: the time that a message takes to them and back, in milliseconds (ping), and one to four bars. *Names above the cars* turns them off, for you only.
- **Tab** shows a list for as long as you hold it: during a race everybody's place, lap, points or goals and connection, otherwise who is there and what they are doing.
- **Over the internet**, the host's router has to pass TCP port 25022 on to the host's computer, which is called port forwarding. The others then join at the host's internet address. In a home network nothing has to be set up, but the host's firewall may ask whether the program can be reached from outside: allow it.
- **Slow connections.** What you do counts a little later the further away the others are, so that all computers can keep in step. It is hard to notice at home, and about a tenth of a second at 80 ms there and back. If a connection stops for a moment, the race waits, which looks like a dropped frame on all computers. Wi-Fi can do that several times a second even when the ping is low: the bars count it, so somebody with few bars and a low ping has such a connection. The game then lets everybody's controls count a little later still, up to a sixth of a second, so that the race runs evenly. A network cable is better than that, above all for the host. After each race `rs2.log` in the data folder says how often it had to wait, and for whom.

Nothing is encrypted, and there is no password: whoever knows the address can join while you host. Only the players' names and cars, the chosen race, the controls, and for those who wait the picture of the host's game are sent, and nothing goes to anybody but the players. The picture needs up to 150 KB a second for each player who waits.

### Where your files are

Settings, mods, the memory card (`rs2.mcd`) and the last run's log (`rs2.log`) are kept in one data folder:

- `%APPDATA%\rs2` on Windows, `~/Library/Application Support/rs2` on macOS, or `~/.local/share/rs2` on Linux;
- or the folder the program is in, if you put an empty file called `portable.txt` there;
- or this project's folder, if you built the program yourself and it is still inside it.

Version 1.0.0 kept them in the folder you unpacked. To go on with your saved games, move `rs2.mcd`, `settings.json` and any mods you added from there to the data folder.

### Command line

`rs2 --play` starts the game with the launcher's settings. `rs2 --disc game.cue` starts it with the defaults. In the downloads, `rs2` is `Rollcage Stage II.exe` on Windows, `rs2-uncaged` on Linux, and `Rollcage Stage II.app/Contents/MacOS/rs2` on macOS. Either can be followed by options:

| Option | |
|---|---|
| `--fullscreen`, `--size 1920x1080` | Window |
| `--aspect auto\|16:9\|4:3` | Picture shape. `auto` fills the window |
| `--smooth on\|off` | In-between frames |
| `--vsync on\|off`, `--max-fps N` | Follow the display, or run free up to a limit |
| `--chip fast\|saving` | Which graphics chip to use, on a computer with two |
| `--msaa 1\|2\|4\|8` | Anti-aliasing |
| `--filter sharp\|bilinear\|nearest` | How textures are enlarged |
| `--precise on\|off` | `off` brings back the PlayStation's wobble |
| `--distance original\|far\|full` | How much of the track is drawn, and in what detail. The launcher starts with `far`, the command line with `original` |
| `--speed ntsc\|pal` | `ntsc`, the default, is 20% faster than `pal`, the European disc's own speed, and keeps the race clock true to real time |
| `--cpu 1..8` | Speed of the emulated processor in races. 1 is the console's, with its slowdown; the default is 2 |
| `--volume 0..100` | Sound volume |
| `--key cross=Space` | Keyboard control |
| `--host`, `--join ADDRESS` | Play with others: host a game, or join the one at that address |
| `--port N` | The port for that, 25022 if you leave it out |
| `--name NAME`, `--car 0..59` | Your name, and the car you start with when you join |
| `--names on\|off` | Names above the other players' cars |
| `--card FILE` | Memory card image |
| `--mods DIR`, `--no-mods` | Where mods are, or none |
| `--data DIR` | Data folder |

`--help` lists the rest.

## Mods

Put each mod in its own folder inside `mods` in the data folder. The launcher's Mods page opens that folder, turns mods on and off, changes their order and their settings, and says what is wrong with any that cannot be used. To try the example, which shows your speed in km/h, you need this repository and Clang:

```sh
python3 tools/build_mod.py examples/mods/kmh --install
```

*Vector interface* redraws the menus, loading screens and race display as vector art with free fonts, so they are sharp at any window size. It comes with the program and is on from the start. In this repository it is in `mods/vector-ui`; other mods you put in `mods/` are not part of the repository.

Mods with a `library` contain code that runs with the same access to your computer as any program. Only install those from people you trust.

## Known limits

- **Only the European version works.** Running the game's code and many of the improvements depend on where things are in that version. Another version would need its own disc to work from.
- **The longer view covers the track itself.** Trees, lamps and other objects still appear at the distance the game chose. On foggy tracks there is little to gain, because the fog hides what is far away.
- **Two players on one computer need two gamepads.** The first gamepad always belongs to player 1, so one player cannot use the keyboard while the other has the only gamepad.
- **Five players at most.** The game has room for five cars in a race.
- **Playing with others is new.** It has been tested between two computers at home, and with several copies of the game on one computer, also with a delay like that of the internet, but not yet over the internet itself.
- **Not every track has been played to the end.** Each one has been through an automatic test, but only of its first seconds.

## How it works

The PlayStation's processor has its own machine code, which a computer cannot run directly. This project has two ways around that:

- **Standalone:** the program reads the game's code from your disc each time it starts, and carries it out instruction by instruction. All downloads work this way, so they can be shared without containing any of the game.
- **Translated:** a translator turns the game's code into C, which is compiled into the program. This is known as static recompilation, and it is where the project started. The result contains the game's code, so it is only for yourself.

Everything around that code is the same in both. The runtime does the work of the console's other parts, and draws the picture with Vulkan at your window's size.

| Folder | |
|---|---|
| `runtime/` | What stands in for the console: graphics, sound, disc, memory card, controllers, BIOS, timing, mods, races over a network. `play.c` runs the game's code in a standalone build |
| `standalone/` | What `play.c` has to know about the game's code: addresses and checksums, made by the translator |
| `recomp/` | The translator: finds every function in the game's code images and writes it as C |
| `config/images.json` | Which code is on the disc and where it runs |
| `sdk/` | The one header a code mod needs |
| `mods/vector-ui/` | The *Vector interface* mod |
| `tools/` | Setup, disc and archive extraction, mod building, the downloads |
| `docs/` | How to make mods, and the screenshots |
| `assets/`, `third_party/` | The logo, icons and launcher's fonts; two small libraries for fonts and drawings |

Some details that are unusual:

- **Both ways give the same race.** `play.c` counts the same processor cycles and makes the same changes to the game as the translated C code, so a race comes out the same in both, down to the last pixel and sound sample. That is also how to test a change: run both with the same `--input` script and compare.
- **In-between frames.** The game sends each picture to be drawn a little before it shows it. While one is on screen the next is already known, so every object is matched to where it will be next and the picture is redrawn part of the way there.
- **Work and display overlap.** The pictures of one moment are shown while the game's code is already working on the next. What the game sends to be drawn waits in a log until then, so nothing on the screen can change halfway.
- **The console's own picture is still drawn**, small and in software, because the game may read it back. A thread of its own does that, and only something that looks at video memory has to wait for it.
- **Longer view.** The console's memory has a fixed place for every piece of distant track it can draw. The other pieces get places in extra memory that a PlayStation does not have.
- **Races over a network.** Every computer runs the whole race itself, and only the controls travel. A step of the game depends on nothing but the step before it and the controls, so the race is the same everywhere, down to the last bit. A sum of all cars' positions is compared once a second to make sure. The start of `runtime/online.c` says how it works.
- **Two race programs.** The disc holds two builds of the race code, the second for mirrored tracks. The runtime and mods work with either.
- **A second, simpler interpreter** runs code that neither of them knows, such as functions that a mod has patched in a translated build.

## Build it yourself

You need Python 3.9 or newer, CMake, Ninja, Clang, SDL3, `glslc` and a Vulkan driver.

| System | Install this first |
|---|---|
| Linux (Debian 13, Ubuntu 26.04 or newer) | `sudo apt install python3 clang cmake ninja-build libsdl3-dev glslc mesa-vulkan-drivers` |
| macOS, with [Homebrew](https://brew.sh) | `xcode-select --install`, then `brew install cmake ninja sdl3 shaderc molten-vk vulkan-loader` |
| Windows, in the CLANG64 window of [MSYS2](https://www.msys2.org) | `pacman -S mingw-w64-clang-x86_64-{python,clang,cmake,ninja,sdl3,shaderc}` |

There are two ways to build, and the game runs the same in both. [How it works](#how-it-works) explains the difference.

- **Standalone**, as in the downloads. You can share this program, as it has no code from the game in it:

  ```sh
  cmake -S . -B build/standalone -G Ninja -DCMAKE_C_COMPILER=clang -DRS2_STANDALONE=ON
  cmake --build build/standalone
  ```

- **Translated.** It needs a little less processor time, and the C code is useful for finding out how the game works. **Do not share this program**, or `disc/`, `generated/` and `build/`: they contain the game's code.

  ```sh
  python3 tools/setup.py "/path/to/Rollcage Stage II.cue"
  ```

  This makes `build/release/rs2`, and on macOS also `build/Rollcage Stage II.app`. After changing the runtime, `cmake --build build/release` is enough, and `python3 tools/make_app.py` makes the app again.

On Windows, start a program you built from the MSYS2 window, where it finds SDL3. On Linux, `cmake --install <build folder> --prefix ~/.local` adds it to your app menu.

## Checks

`.github/workflows/check.yml` runs on every push and pull request. It makes the standalone build on macOS, Linux and Windows, then runs `tools/check.py`, which checks that no game files were committed, that the tools and the example mod build, that the program starts and has its icon, and that it finds out about newer versions. There is no disc there, so it cannot play the game, and it uploads nothing. To run the same check yourself:

```sh
cmake -S . -B build/check -G Ninja -DCMAKE_C_COMPILER=clang -DRS2_STANDALONE=ON
cmake --build build/check
python3 tools/check.py build/check/rs2
```

## Releases

`.github/workflows/release.yml` makes the downloads. Pushing a tag such as `v1.0.0` builds them on macOS, Linux and Windows, then starts each one on clean computers without any developer tools, and puts them on the Releases page if all of that worked. Started by hand from the Actions page, it does the same without publishing anything.

`tools/make_download.py` makes a download: the standalone program, the libraries it needs and the *Vector interface* mod. It has no code from the game in it. After a change to `config/images.json` or to what the translator changes in the game, make `standalone/` again, which needs the disc: `python3 recomp/recomp.py --standalone config/images.json disc standalone`.

Versions follow [Semantic Versioning](https://semver.org). The tag is the only place where the version is set: `tools/make_download.py` puts it in the program, whose launcher compares it with the newest release. Pre-releases are not offered to anyone. Before making one, move the *Unreleased* part of [CHANGELOG.md](CHANGELOG.md) under the new version, which the release page then shows:

- **Major** (`2.0.0`): mods, settings or saved games from the version before no longer work.
- **Minor** (`1.1.0`): something new, and everything from before still works.
- **Patch** (`1.0.1`): only fixes.

A tag such as `v1.1.0-beta.1` is published as a pre-release.

## The game's content

No files from the game may be in this repository. Never commit `disc/`, `generated/` or `build/`, and never attach them, or a finished app, to a workflow run or a release that other people can download. The launcher's pictures and logo come from your disc while it runs.

This project is not connected to the makers or publishers of the game.

## Credits and licence

- Code, logo and icons: [MIT licence](LICENSE).
- The drawings in `mods/vector-ui` are new, but they copy the game's designs. Those belong to the game's owners and are not covered by the licence.
- The screenshots in `docs/screenshots` show the game. What is in them belongs to the game's owners too, and is not covered by the licence.
- Fonts: Orbitron, Inter, Anton and Michroma, under the SIL Open Font License. The licence texts are beside the fonts, and the mod's [CREDITS.md](mods/vector-ui/CREDITS.md) lists what its lettering uses.
- [stb_truetype](https://github.com/nothings/stb) (public domain) and [nanosvg](https://github.com/memononen/nanosvg) (zlib licence), in `third_party/`.
