<img src="assets/logo.svg" alt="rs2-uncaged" width="560">

# Rollcage Stage II, uncaged

*Rollcage Stage II* (PlayStation, European and USA versions) for Windows, macOS and Linux: widescreen, smooth motion, a sharp picture, a longer view of the track, races for up to five over a network, and mods.

![A race in widescreen, with an explosion on the track ahead](docs/screenshots/race.jpg)

It is still the original game. The program runs the game's own code from your disc, and a runtime made for this one game takes the place of the PlayStation. [How it works](#how-it-works) says more.

**You need your own copy of the disc.** No files from the game are in this project or its downloads.

[Download](#download) · [Play](#play) · [Play with others](#play-with-others) · [Mods](#mods) · [Known limits](#known-limits) · [Build it yourself](#build-it-yourself) · [Changelog](CHANGELOG.md)

## Screenshots

The same moment of the same race: the console's own picture on the left, rs2-uncaged on the right.

![The same view of a mountain road twice: coarse and in 4:3, then sharp and in 16:9 with more of the track to the sides](docs/screenshots/before-after.jpg)

| ![The start of a race beside a harbour](docs/screenshots/start.jpg) | ![A car about to enter a tunnel under water](docs/screenshots/tunnel.jpg) |
|---|---|
| ![The start of a race in the desert, among wind turbines](docs/screenshots/desert.jpg) | ![The menu where you choose a car, redrawn by the Vector interface mod](docs/screenshots/menu.jpg) |
| ![The launcher's Play page](docs/screenshots/launcher-play.jpg) | ![The launcher's Picture page](docs/screenshots/launcher-picture.jpg) |

## Features

- **Widescreen** in any window shape. A wider one shows more of the track; nothing is stretched. Menus stay in 4:3.
- **Smooth motion** at your display's rate, in races and in the menus, although the game itself still runs at the console's 30 updates a second.
- **Sharp and steady.** Everything is drawn at the size of your window with up to 8× anti-aliasing, and without the PlayStation's wobble and bent textures. You can bring those back.
- **A longer view** of the track, in more detail, with fewer gaps and holes.
- **NTSC or PAL speed.** With the European disc, NTSC is the default: 20% faster than on the console, with a race clock that is true to real time. The USA disc always runs at that speed. There is less slowdown than on the console.
- **Up to five players over a network**, or two on one computer.
- **Keyboard or gamepad**, with sticks and rumble, saved games, and the music from your disc or your own.
- **A launcher** for all settings, which also works with a gamepad.
- **Mods** that replace pictures, cars, tracks, texts and music, or run your own code.

## Download

You need the game as a `.cue` file with its `.bin` files, with all 13 tracks (the music is on tracks 2 to 13). The European version (SCES-01922) and the USA version (SLUS-00867) both work, and the program sees by itself which one it is.

Get the latest version from the [Releases page](https://github.com/jonbp/rs2-uncaged/releases/latest). Nothing else has to be installed, except a graphics driver with Vulkan, which most computers already have.

| System | File | To start it |
|---|---|---|
| Windows 10 or 11, x86-64 | `…-windows-x86_64.zip` | Extract the zip, then open *Rollcage Stage II*. If Windows says it protected your PC, choose *More info*, then *Run anyway* |
| Windows 11, ARM (Snapdragon) | `…-windows-arm64.zip` | The same |
| macOS 15 or newer, Apple silicon | `…-macos-arm64.dmg` | Drag the app to Applications and open it. The first time macOS refuses: allow it in *System Settings → Privacy & Security* with *Open Anyway* |
| Linux, x86-64 (Debian 12, Ubuntu 24.04 or newer) | `…-linux-x86_64.tar.gz` | Unpack it and run `./rs2-uncaged`. `./install.sh` adds it to your app menu, and `./install.sh --remove` takes it out again |

The warnings appear because the downloads are not signed with a paid certificate. Up to version 1.1.0 this project was called rs2-recomp, and those downloads still have the old name.

The game has been played on Apple silicon Macs and a Linux laptop. On Windows it has only been through automatic tests without a window, so something there may need fixing.

**Updates.** The launcher asks GitHub for the newest version each time it starts, and shows *Get version …* if there is one. It installs nothing by itself, and sends nothing about you, your computer or the game. *Look for updates* on the Game page turns it off. When you replace the program, your settings, mods and saved games stay.

## Play

Start the program, drop your `.cue` file into the ring, then choose *Start game*. If your system asks whether it can read the folder your disc is in, allow it.

| PlayStation | Keyboard | Gamepad |
|---|---|---|
| D-pad | Arrow keys | D-pad, left stick |
| Cross, circle, square, triangle | X, C, Z, S | the button in the same place |
| L1, R1 | Q, W | Shoulder buttons |
| L2, R2 | 1, 2 | Triggers |
| Start, select | Enter, Backspace | Start, back |

Player 1 has the keyboard and the first gamepad, player 2 needs a second gamepad. The keys can be changed on the Controls page.

| Key | |
|---|---|
| F11, or Alt+Enter | Fullscreen |
| F12 | Save a picture of the screen in the data folder |
| M | Sound off and on |
| Tab | Hold to fast-forward. With others: hold to see places, points and connections |

### Where your files are

Settings, mods, your saved games (`rs2.mcd`, an image of a memory card) and the last run's log (`rs2.log`) are in one data folder:

- `%APPDATA%\rs2` on Windows, `~/Library/Application Support/rs2` on macOS, or `~/.local/share/rs2` on Linux;
- or the folder the program is in, if you put an empty file called `portable.txt` there;
- or this project's folder, if you built the program yourself and it is still inside it.

Version 1.0.0 kept them in the folder you unpacked. To go on with those saved games, move `rs2.mcd`, `settings.json` and any mods you added to the data folder.

### Command line

`rs2 --play` starts the game with the launcher's settings, and `rs2 --disc game.cue` with the defaults. In the downloads, `rs2` is `Rollcage Stage II.exe` on Windows, `rs2-uncaged` on Linux, and `Rollcage Stage II.app/Contents/MacOS/rs2` on macOS. `--help` lists all options.

<details>
<summary>The most useful options</summary>

| Option | |
|---|---|
| `--fullscreen`, `--size 1920x1080` | Window |
| `--resolution screen\|720\|900\|1080\|1440\|2160` | How many lines are drawn in fullscreen. The picture is then scaled to the screen: lower needs less from the graphics chip, higher gives smoother edges |
| `--aspect auto\|16:9\|4:3` | Picture shape. `auto` fills the window |
| `--smooth on\|off` | In-between frames |
| `--vsync on\|off`, `--max-fps N` | Follow the display, or run free up to a limit |
| `--lag short\|original` | `short`, the default, shows what you press one or two of your display's pictures sooner. `original` is as in earlier versions. Only with `--vsync on` |
| `--chip fast\|saving` | Which graphics chip to use, on a computer with two |
| `--msaa 1\|2\|4\|8` | Anti-aliasing |
| `--filter sharp\|bilinear\|nearest` | How textures are enlarged |
| `--precise on\|off` | `off` brings back the PlayStation's wobble |
| `--distance original\|far\|full` | How much of the track is drawn, and in what detail. The launcher starts with `far`, the command line with `original` |
| `--speed ntsc\|pal` | `ntsc`, the default, is 20% faster than `pal`, the European disc's own speed, and keeps the race clock true to real time. The USA disc always has NTSC speed |
| `--cpu 1..8` | Speed of the emulated processor in races. 1 is the console's, with its slowdown; the default is 2 |
| `--skip-intro on\|off` | `on`, the default, starts without the three videos before the menus |
| `--volume 0..100` | Sound volume |
| `--key cross=Space` | Keyboard control |
| `--host`, `--join ADDRESS` | Play with others: host a game, or join the one at that address |
| `--port N` | The port for that, 25022 if you leave it out |
| `--password WORD` | The password of the hosted game |
| `--name NAME`, `--car 0..59` | Your name, and the car you start with when you join |
| `--names on\|off` | Names above the other players' cars |
| `--card FILE` | File with the saved games (an image of a memory card) |
| `--mods DIR`, `--no-mods` | Where mods are, or none |
| `--data DIR` | Data folder |

</details>

## Play with others

Up to five players can race each other, each on their own computer. Everybody needs the same version of this program, their own image of the same disc, European or USA, and the same mods if those change cars, tracks or the way the game plays.

![One player hosts and picks a race. The others join with the host's address and choose a car. The race starts for everybody, and after the results the host picks the next one.](docs/diagrams/playing-together.svg)

1. One player opens the launcher's Multiplayer page, sets a password if there should be one, and chooses *Host a game*. The host's address is at the top of the game's menus.
2. The others type in the same password, choose *Join a game*, type in that address, and choose a car while they wait.
3. The host picks a race in the game's own menus. It starts for everybody who is there.

Good to know:

- **Races.** All kinds where cars race or fight each other are open to everybody, and the computer drives the cars that are left. Time attack, training, Scramble and Demolition for one player are for the host alone, while the others watch.
- **Everything is unlocked** while you host. What you have really won does not change. The Type I and Type II campaigns are only for cars of that type: if yours is another, you get the same car in the right type.
- **Joining and leaving.** You can join at any time and are in the next race. If somebody leaves, the computer takes over their car. If the host leaves, the game is over for all. Only the host can pause.
- **While you race**, names and connections are above the other cars, unless you turn off *Names above the cars*. Hold Tab for everybody's place, lap, points and connection.
- **While you wait**, Square makes the picture of the host's screen larger, and Triangle shows the last results again.
- **Pursuit** with three or more players: who is caught is out, and the last one wins.

### How it works over the network

Every computer runs the whole race itself, and only the controls travel. The race is the same everywhere, because each step of it depends on nothing but the step before and what the players press. About once a second the computers compare the positions of all cars to make sure.

![Four computers are connected to the host. Each sends what its player presses, and the host passes on what everybody presses. Every computer runs the whole race itself.](docs/diagrams/one-race.svg)

So nobody can go on before everybody's controls have arrived. What you press counts a little later to leave time for that: hard to notice at home, and about a tenth of a second at 80 ms there and back. If something still comes too late, the race waits, which looks like a dropped frame on all computers. When that keeps happening, the game leaves more time, usually up to a sixth of a second.

Messages can also get lost on the way. So each one repeats what the player pressed in the last few steps, and the next message makes up for a lost one.

![What you press counts a few steps later, so that it can reach everybody. If it arrives too late, the race waits on all computers. When that happens again and again, the game leaves more time, and the race runs on.](docs/diagrams/steady-race.svg)

- **Connection.** The number is the time to that player and back in milliseconds (ping), and the bars also count gaps. Few bars with a low number mean a connection that goes quiet now and then, which can happen on Wi-Fi as well as over the internet. A network cable instead of Wi-Fi helps, above all for the host. After each race, `rs2.log` in the data folder says how often it had to wait, and for whom.
- **At home** nothing has to be set up, but the host's firewall may ask whether the program can be reached from outside: allow it.
- **Over the internet**, set a password first. Then the host's router has to pass port 25022 on to the host's computer, both TCP and UDP (port forwarding), and the others join at the host's internet address. With TCP alone it works too, but lost messages then hold the race up. `rs2.log` says *only by TCP* if that is so.
- **Privacy.** Without a password, whoever knows the address can join while you host. The password itself is never sent, only a proof that a player knows it, and wrong ones can only be tried once a second. The rest is not encrypted. Only names, cars, the chosen race, the controls and, for those who wait, the picture of the host's game are sent, and only between the players. That picture needs up to 150 KB a second for each player who waits.

## Mods

Put each mod in its own folder inside `mods` in the data folder. The launcher's Mods page opens that folder, turns mods on and off, changes their order and settings, and says what is wrong with any that cannot be used. [docs/MODDING.md](docs/MODDING.md) says how to make one. To try the example, which shows your speed in km/h, you need this repository and Clang:

```sh
python3 tools/build_mod.py examples/mods/kmh --install
```

*Vector interface* comes with the program and is on from the start. It redraws the menus, loading screens and race display as vector art, sharp at any window size.

Mods with a `library` contain code that runs with the same access to your computer as any program. Only install those from people you trust.

## Known limits

- **Only the European and USA versions work**, SCES-01922 and SLUS-00867, because the program depends on where things are in them. Demos, prototypes and the separate Windows game do not.
- **The USA version is new here.** It has been through automatic tests of its menus, saving, races and games over a network, but nobody has played it from start to finish yet.
- **The two versions do not share saved games or races.** Each has saved games of its own, as on the console. Over a network everybody needs the same one, because some times in a race are different.
- **The longer view covers the track itself.** Trees, lamps and other objects still appear at the distance the game chose, and on foggy tracks there is little to gain.
- **Two players on one computer need two gamepads.** The first one always belongs to player 1.
- **Five players at most.** The game has room for five cars in a race.
- **Playing with others is new.** It has been played between three computers at home, but over the internet only in simulations.
- **Not every track has been played to the end.** Each one has been through an automatic test of its first seconds.

## How it works

The PlayStation's processor has its own machine code, which a computer cannot run directly. This project has two ways around that:

- **Standalone:** the program reads the game's code from your disc each time it starts, and carries it out instruction by instruction. All downloads work this way, so they contain nothing of the game.
- **Translated:** a translator turns the game's code into C, which is compiled into the program (static recompilation). The result contains the game's code, so it is only for yourself.

Everything around that code is the same in both: the runtime does the work of the console's other parts, and draws the picture with Vulkan. [docs/DEVELOPING.md](docs/DEVELOPING.md) goes into the details.

## Build it yourself

You need Python 3.9 or newer, CMake, Ninja, Clang, SDL3, `glslc` and a Vulkan driver.

| System | Install this first |
|---|---|
| Linux (Debian 13, Ubuntu 26.04 or newer) | `sudo apt install python3 clang llvm cmake ninja-build libsdl3-dev glslc mesa-vulkan-drivers` |
| macOS, with [Homebrew](https://brew.sh) | `xcode-select --install`, then `brew install cmake ninja sdl3 shaderc molten-vk vulkan-loader` |
| Windows, in the CLANG64 window of [MSYS2](https://www.msys2.org) | `pacman -S mingw-w64-clang-x86_64-{python,clang,llvm-tools,cmake,ninja,sdl3,shaderc}` |
| Windows on ARM, in the CLANGARM64 window of MSYS2 | `pacman -S mingw-w64-clang-aarch64-{python,clang,llvm-tools,cmake,ninja,sdl3,shaderc}` |

**Standalone**, as in the downloads. You can share this program:

```sh
cmake -S . -B build/standalone -G Ninja -DCMAKE_C_COMPILER=clang -DRS2_STANDALONE=ON
cmake --build build/standalone
```

**Translated**, which needs a little less processor time. **Do not share this program**, or `disc/`, `generated/` and `build/`: they contain the game's code.

```sh
python3 tools/setup.py "/path/to/Rollcage Stage II.cue"
```

This makes `build/release/rs2`, and on macOS also `build/Rollcage Stage II.app`. On Windows, start a program you built from the MSYS2 window, where it finds SDL3. On Linux, `cmake --install <build folder> --prefix ~/.local` adds it to your app menu.

[docs/DEVELOPING.md](docs/DEVELOPING.md) has the project's folders, the checks, and how releases are made.

## The game's content

No files from the game may be in this repository. Never commit `disc/`, `generated/` or `build/`, and never attach them, or a finished app, to a workflow run or a release that other people can download. The launcher's pictures and logo come from your disc while it runs.

This project is not connected to the makers or publishers of the game.

## Credits and licence

- Code, logo and icons: [MIT licence](LICENSE).
- The drawings in `mods/vector-ui` are new, but they copy the game's designs. Those belong to the game's owners and are not covered by the licence.
- The screenshots in `docs/screenshots` show the game. What is in them belongs to the game's owners too, and is not covered by the licence.
- Fonts: Orbitron, Inter, Anton and Michroma, under the SIL Open Font License. The licence texts are beside the fonts, and the mod's [CREDITS.md](mods/vector-ui/CREDITS.md) lists what its lettering uses.
- [stb_truetype and stb_image](https://github.com/nothings/stb) (public domain) and [nanosvg](https://github.com/memononen/nanosvg) (zlib licence), in `third_party/`.
