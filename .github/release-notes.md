**You need your own copy of the disc**: *Rollcage Stage II*, PlayStation, Europe (SCES-01922), as a `.cue` file with all its `.bin` files. There are no files from the game in these downloads. Everything else is already compiled, and one command adds the game's code from your disc.

1. Install what your system needs:
   - **macOS** 15 or newer, Apple silicon: `xcode-select --install`
   - **Linux**, x86-64, Debian 13, Ubuntu 26.04 or newer: `sudo apt install python3 clang libsdl3-0 mesa-vulkan-drivers`
   - **Windows**, x86-64, in the CLANG64 window of [MSYS2](https://www.msys2.org): `pacman -S mingw-w64-clang-x86_64-{python,clang,sdl3}`
2. Unpack the download for your system and open a terminal in its folder.
3. Run `python3 tools/setup.py "/path/to/Rollcage Stage II.cue"`. It takes a minute or so, and says where the finished game is.

The game you make contains code from your disc, so do not share it.

So far it has only been played on an Apple silicon Mac. If something is wrong on Linux or Windows, please open an issue.
