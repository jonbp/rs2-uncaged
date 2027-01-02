# Changelog

All notable changes to this project are listed here. The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org).

## [Unreleased]

### Added

- Mods can replace the textures of tracks and cars with PNG files of a much higher resolution. [How to make them](https://github.com/jonbp/rs2-uncaged/blob/main/docs/MODDING.md#finer-textures) says more.
- *Fullscreen resolution* on the launcher's Picture page, or `--resolution`. Until now the game always drew as many pixels as the screen has. A lower resolution is scaled up and needs less from the graphics chip, which helps a small one with a 4K screen. A higher one is scaled down, for smoother edges.

### Changed

- Races need much less of the processor. The parts of the game that took the most time, which draw the track and work out what the cars touch, are written again by hand. In the downloads the game's own work takes about half the time with *View distance* at *Full detail*, 40% less at *Far* and 15 to 20% less at *As on a PlayStation*. A program you built yourself, with translated code, saves about a third at the longer distances and a sixth at *As on a PlayStation*.
- The graphics chip leaves out what is hidden behind something else. Until now it drew everything from back to front, and much of it was covered again. A picture takes about 40% less time on three of the four tracks measured, and a tenth less on Skyway in the rain.
- Finished pictures go straight to the window, without a copy in between. On a 5K screen that saves the graphics chip another half a millisecond for each.
- Races start more smoothly. The longest stop in the first moments of a race is about half as long, measured on a Mac mini M4 with a 5K screen.
- With a longer view, the console's own low-resolution picture holds up a race less. More shapes were waiting for it than there was room for, so the game had to stop while they were drawn. There is now room for four times as many, and the longest stop is half as long.
- None of this changes the game. Whole races on different tracks, with one and two players, came out the same as before, down to the last pixel and sound sample.
- Mods work as before, also those that hook one of the rewritten functions. If a mod patches the code of one, the game's own version of it runs instead.
- For work on the program itself, `-DRS2_CHECK_NATIVE=ON` makes a build that compares every rewritten function with the original during a race. [Working on rs2-uncaged](https://github.com/jonbp/rs2-uncaged/blob/main/docs/DEVELOPING.md#checks) says how to use it.

### Fixed

- *Picture shape* no longer stretches the picture. If the shape you choose is not that of the screen or window, such as 4:3 on a wide screen, the rest stays black. Before, the picture was pulled over all of it. *Fill the window* no longer squeezes the picture on screens narrower than 4:3, such as 1280 × 1024.

## [1.3.1] - 2027-01-02

Smoke and explosions slow races down far less on large screens, and the sky fills wide pictures. Your settings, mods and saved games carry over.

### Changed

- Smoke, fire and explosions close to the camera take a third to almost half less time to draw with the *Soft* and *Sharp* texture settings, so they slow races down far less on large screens. With smooth edges on, the graphics chip also has less to do while a shield or a shock wave bends the picture.
- *Vector interface* mod: the frame, volume knobs, signs and icons of the pause menu are redrawn too, and its outline stays smooth however long the game is paused.

### Fixed

- The sky fills wide pictures. When the car leaned or drove up a wall, the upper colour ended before the edge of the screen or left a wedge in the lower one, and parts of the blend between them were missing.

## [1.3.0] - 2027-01-01

Race against up to four others over a network, each on their own computer with the whole screen. The USA version of the game works too, and the menus move as smoothly as the races. Your settings, mods and saved games carry over.

### Added

- *Multiplayer*, a new page in the launcher. One player chooses *Host a game* and picks the races in the game's own menus. The others choose *Join a game*, type in the host's address, choose a car while they wait, and are in the next race. Up to five players can take part, and the computer drives the other cars. Campaigns, single races, tournaments, combat and the other games for two players are open to all five. [How to play with others](https://github.com/jonbp/rs2-uncaged#play-with-others) says more.
- All games, tracks and cars can be chosen while you host, whatever you have won. Your own progress does not change. The Type I and Type II campaigns stay limited to cars of that type, for everybody.
- Who waits sees the host's screen in a small picture, which Square makes larger.
- A list of who is still racing when you have finished before the others, and a list of results after every shared race, with times or points.
- Names above the other players' cars, with their ping in milliseconds and bars. *Names above the cars* on the Multiplayer page turns them off.
- Hold Tab for a list of everybody's place, lap, points and connection.
- A password for hosted games. The others need it to join, and it is never sent itself.
- Lost messages do not hold up a race: what the players do goes by UDP as well as TCP, and each message repeats the last few steps. If only TCP gets through, that is enough to play.
- Races run evenly over a connection that stops for a moment again and again, and the log says who the others had to wait for.
- `--host`, `--join`, `--port`, `--password`, `--name`, `--car` and `--names` do the same from the command line.
- The USA version of the game (SLUS-00867) works too, with everything in this list, and with mods. The program sees by itself which disc you choose, and the launcher shows its flag. Saved games are separate, and everybody in a shared race needs the same version.
- *Quit Game* at the end of the game's main menu, on both discs and in all five languages. It asks first, as the game does not save by itself, and takes you back to the launcher.
- A download for Windows on ARM, such as laptops with a Snapdragon processor.

Two players on one computer still share a split screen, as before.

### Changed

- Smooth motion now includes the menus. The background, the boxes that open and close, the pictures in them, the turning cars and the fades move at your display's rate, not 30 times a second.
- Loading takes about a second instead of five to eight, on most computers. While there is only a loading screen to see and nothing to hear, the game runs as fast as your computer can, and not at the speed of a PlayStation's disc drive.
- Loading screens fade in from black and out to black.
- What you press shows sooner: by about 15 ms on a 120 Hz display, and 25 ms on a 60 Hz one. Finished pictures no longer queue up for the display. *Input lag* on the launcher's Game page, or `--lag original`, brings back the longer wait if you are used to it.
- The game starts with its menus, without the two logos and the film before them. *Skip intro videos* on the launcher's Game page, or `--skip-intro off`, brings them back. The films you win are still shown.
- The game needs less of your computer. In a race, the processor has about a quarter less to do, and the graphics chip up to a quarter less with smooth edges on.
- The full-screen pictures of the *Vector interface* mod no longer hold up the game for a moment when they first appear, up to a quarter of a second in 4K.
- The game's menus no longer speak of a memory card. *MEMORY CARD* is now *Save and Load*, *MEMORY CARD slot 1* is *Save Slot 1*, and the messages are about saving and loading, in all five languages. In the *Vector interface* mod its picture is now a disk. Your saved games stay as they are.
- A new app icon: the same mark, on a sunset from indigo to orange.
- The launcher shows the rs2-uncaged logo, in the colour of the page, and its own version next to it.
- *Console processor* in the launcher has two choices, *As on a PlayStation* and *No slowdown*. The second is what *2× faster* was. 4× and 8× did nothing more, and whoever had chosen them now has *No slowdown*. `--cpu` still takes 1 to 8.
- The launcher is tidier. The page names are in the middle of the window's height and further from the settings, without orange bars next to the selected one. *Exit* is in the bottom left corner, and the disc and the speed are in the top right one.
- The launcher moves from one page to the next. The photo and the settings fade over, the bar behind your choice slides to the next one, and long lists scroll smoothly. It all takes about a quarter of a second, and you never have to wait for it.
- *Update available* next to the launcher's button for a new version says what it is for. The icons on that button and next to *Exit* are drawn more cleanly.

### Fixed

- Walls next to the camera no longer vanish at the edges of the screen. It was worst in the combat arena, where up to a quarter of the picture could be missing for a moment.
- The wipes at the start and the end of a race cover the whole picture on wide screens, and move as smoothly as the rest with smooth motion on. The round one is now round, not a shape with 16 corners.
- The mouse pointer is hidden while the game is in fullscreen.
- The lettering of the *Vector interface* mod is closer to the game's own. The J was too thin, and in the small menu font so were the 7, 1, I, T, V and Y. That font also has the game's own shapes for A, E, M, N, W, Y and 4, and a zero without a stroke through it. The letters in races are as heavy as the original ones, their full stop is no longer a thin line, and several accents have the right shape.
- In the *Vector interface* mod, the Union Jack in the language menu has whole corners, with its stripes where the game has them, and the bottom corners of all five flags are as round as the top ones. The Spanish flag has the real coat of arms. The weapon that is a ball in a ring has three equal blocks around it, evenly spaced, in the menus and in races.

## [1.2.1] - 2026-12-31

Smooth motion now includes the weapon effects. Your settings, mods and saved games carry over.

### Changed

- *Vector interface* mod: the D-pad picture in the menus now looks like the one on a PlayStation controller, with four separate keys.

### Fixed

- Weapon effects no longer jerk with smooth motion on. The electricity from the wheels, the sparks around the shield, the wormhole and the flames were left behind by a moving car in the in-between frames, and jumped back to it with every step of the game. They now move with it.

## [1.2.0] - 2026-12-30

Smooth motion now keeps up with fast displays, and the launcher tells you when there is a new version. Your settings, mods and saved games carry over.

### Added

- The launcher looks for a newer version each time it starts. If there is one, a button in the top right corner of the Play page opens the Releases page. Nothing is downloaded by itself. *Look for updates* on the Game page turns this off.
- *Graphics chip* on the Picture page, for computers with two. *Power saving* uses the one that needs less power, which is cooler and easier on the battery. On the command line it is `--chip saving`.

### Changed

- Smooth motion is smooth on more computers. Pictures are now shown while the game works out what comes next, so that work no longer holds them up. On a laptop with a 120 Hz display, 120 pictures a second reach the screen, evenly spaced. Before, it was about 85, in bursts.
- The processor has less to do. The console's own low-resolution picture, which the game hardly ever looks at, is drawn faster and on a second processor core, and the time the game spends waiting for its next frame is skipped. Races still come out exactly the same.

### Fixed

- A frame rate limit is now kept. *Up to 120* gave about 110.

## [1.1.1] - 2026-12-30

A new name for the project. The game plays the same as in 1.1.0.

### Changed

- The project is now called rs2-uncaged. It was rs2-recomp, which no longer fitted: since 1.1.0 the downloads run the game's code from your disc and have no recompiled code in them. Your settings, mods and saved games stay where they are.
- Linux: the program in the download is now `rs2-uncaged`. `install.sh` takes the old `rs2-recomp` out of your app menu.
- macOS: the app has a new identifier, so macOS may ask again whether it can read the folder your disc is in.

## [1.1.0] - 2026-12-30

The downloads are now ready to play: open the program, drop in your disc image, and start. Nothing has to be installed or built first.

### Added

- A program that runs the game's code directly from your disc, so it can be shared without containing any of it. Races come out exactly as in a build with translated code, with the same picture, sound and timing.
- Windows: a zip with `Rollcage Stage II.exe`. It opens without a console window, and works from folders with accented and other non-English letters in their names.
- macOS: a disk image with the app.
- Linux: a program that needs no packages, with `install.sh` to add it to your app menu. It now also works on Debian 12 and Ubuntu 24.04.
- A message on the screen if the launcher cannot open its window.

### Changed

- The *Vector interface* mod is part of the program. A mod with the same id in your own mods folder takes its place.
- Settings, saved games and mods are now in your user folder, not in the folder you unpacked. To go on with your saved games from 1.0.0, move `rs2.mcd`, `settings.json` and any mods you added there; the README says where it is.
- The game runs at NTSC speed unless you choose PAL. It is 20% faster, updates 30 times a second instead of 25, and keeps the race clock true. To go back, choose *PAL* under *Game*, *Speed* in the launcher.
- `tools/setup.py` is now only for building from the repository.

### Fixed

- Windows: mods work. Before, their drawings, code, files and music were looked for in the wrong folder, and a mod with files or music stopped the game.
- Windows: the launcher shows only the name of your disc image, not its whole path.
- `--headless --gpu`, used for tests, no longer runs out of memory mappings with a software graphics driver.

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

[Unreleased]: https://github.com/jonbp/rs2-uncaged/compare/v1.3.1...HEAD
[1.3.1]: https://github.com/jonbp/rs2-uncaged/compare/v1.3.0...v1.3.1
[1.3.0]: https://github.com/jonbp/rs2-uncaged/compare/v1.2.1...v1.3.0
[1.2.1]: https://github.com/jonbp/rs2-uncaged/compare/v1.2.0...v1.2.1
[1.2.0]: https://github.com/jonbp/rs2-uncaged/compare/v1.1.1...v1.2.0
[1.1.1]: https://github.com/jonbp/rs2-uncaged/compare/v1.1.0...v1.1.1
[1.1.0]: https://github.com/jonbp/rs2-uncaged/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/jonbp/rs2-uncaged/releases/tag/v1.0.0
