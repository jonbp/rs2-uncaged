# Making mods

A mod is a folder with a `mod.json` in it. Put it in the game's `mods` folder (the
launcher's Mods page opens it) and it is loaded the next time you start. The commands
below use the tools in this project's repository. There are six things a mod can do, and one mod
can mix them freely:

| What | How | Needs a compiler |
|---|---|---|
| Replace files: pictures, cars, tracks | `files/` folder | no |
| Replace music | `music/` folder | no |
| Replace textures of tracks and cars with finer ones | `textures/` folder | no |
| Redraw menu pictures, the race display and lettering as vector art | `vectors/` folder | no |
| Change texts or bytes in memory | `text` and `patches` in `mod.json` | no |
| Run your own code when the game calls a function | a small C library | yes |

> **Code mods are ordinary programs.** They run with the same access to the computer
> as the game itself, so only install ones from people you trust. Mods without a
> `library` contain only data.

## A first mod

`mods/fast-start/mod.json`:

```json
{
  "id": "fast-start",
  "name": "Go go go",
  "version": "1.0.0",
  "api": 1,
  "text": { "english": { "INGAME#58": "KTS" } }
}
```

That changes the `MPH` label in races. Start the game from a terminal and it reports
every mod it loaded, and says why if it could not use something.

A complete example with code, *Speed in km/h*, is in [`examples/mods/kmh`](../examples/mods/kmh).
Build and install it with:

```sh
python3 tools/build_mod.py examples/mods/kmh --install
```

## `mod.json`

| Field | Meaning |
|---|---|
| `id` | Required. Unique name: `a-z`, `0-9`, `-`, `_`, at most 63 characters |
| `api` | Required. The interface version the mod was made for: `1` |
| `name`, `version`, `author`, `description` | Shown to the player |
| `requires` | List of mod ids that must be loaded first |
| `library` | File name of the mod's code, without extension |
| `options` | Settings the player can change, see below |
| `patches` | Bytes to change, see below |
| `text` | Texts to change, see below |

### Options

```json
"options": [
  { "id": "boost",  "name": "Extra boost", "type": "toggle", "default": true },
  { "id": "amount", "name": "Amount",      "type": "number", "default": 5, "min": 1, "max": 10 },
  { "id": "colour", "name": "Colour",      "type": "choice", "choices": ["red", "blue"], "default": "red" }
]
```

An option can also have a `description`, and a number a `step`. Patches can depend on an
option, and code can read it. Players set options on the launcher's Mods page, or for one session with `--mod-option boost-mod.amount=7`.

### Patches

```json
"patches": [
  { "address": "0x800C1234", "u16": 300, "was_u16": 250 },
  { "address": "0x80095730", "hex": "08 00 E0 03 00 00 00 00", "if": "boost" },
  { "image": "front", "address": "0x80175000", "u32": 1, "every_frame": true }
]
```

- `u8`, `u16`, `u32` or `hex` (up to 64 bytes) is the new value.
- `was_...` is what must be there now. If it is not, the patch is skipped and reported.
  Use it: it protects against wrong addresses.
- `image` is the part of the game the address belongs to: `game` (races, the default),
  `front` (menus) or `loader`. The patch is applied each time that part is loaded.
- `if` names a toggle that must be on.
- `every_frame` writes the value again on every video frame. Data only, not code.

Patched code works like the game's own. Only in a build with translated code
(`tools/setup.py`) do the functions it touches run in a slower interpreter.

### Texts

```json
"text": {
  "english": { "YES": "Yep", "INGAME#58": "KTS" },
  "all":     { "INGAME#58": "KMH" }
}
```

Languages are `english`, `french`, `german`, `italian`, `spanish`, or `all`. `ID#n`
is line *n* of a text with several lines, counted from 0. The ids and lines are in archive entries
020 to 024. Texts may use Western European letters, but each of the game's fonts has
only the characters it needed; the small one in races lacks `Ä` and `!`, for example.

The program itself changes the texts about the memory card, and adds *Quit Game* to the main menu as
`GAME#8` and `MAIN_TEXT#8` (`runtime/texts.c`). Mods come after it, so theirs are used. If yours
replaces a whole text file, put those two lines in it, or the menu ends without *Quit Game*.

## Replacing files

Nearly everything the game loads comes from one archive with 347 numbered entries.
Unpack your own disc to look at them:

```sh
python3 tools/rs2archive.py extract disc/SPEED.IDX disc/SPEED.IMG unpacked
```

Put a changed file in your mod as `files/NNN.anything`, for example
`files/030-logo.tim`. It is packed for you, and may be larger than the original as
long as the game has memory for it.

| Entries | Contents | Format |
|---|---|---|
| 000, 001 | Race code, two builds | do not replace; use patches or hooks |
| 002, 003 | Menu code, loading dots | as above |
| 004 | First loading screen, 512×256 | TIM, 16-bit |
| 005–018 | Loading screens for each mode, 320×256 | TIM, 16-bit |
| 020–024 | Texts: English, French, German, Italian, Spanish | Latin-1 text |
| 025–027 | Fonts | not worked out yet |
| 028, 029 | Shared race textures and models | `VRAM BITMAP`, `GFXM` |
| 030 | The game's logo, 482×98 | TIM, 16-bit |
| 031 | Controller diagrams: digital, analog and neGcon, three pieces each, 42×192 | TIM, 8-bit |
| 032–046 | Car pictures from above, four to a file, 42×192 | TIM, 8-bit |
| 047–068 | Caricatures of the developers, 128×128 | TIM, 8-bit |
| 069–128 | Cars: 20 models in 3 colour schemes | `PINX`, not worked out yet |
| 129–148 | 20 tables of numbers | not worked out yet |
| 149–346 | 66 track sets of three: textures, models, layout | `VRAM BITMAP`, `GFXM`, `BTX` |

TIM is the standard PlayStation picture format; several free editors open it. Keep the
size, colour depth and position of the original.

## Finer textures

A PNG file can take the place of a texture on the tracks and cars, at a much higher resolution.
The PNGs go in `textures/`, with a `textures/index.json` that says what each one stands for. It is
a list of groups:

```json
[
  { "page": [13, 1], "clut": [1008, 58], "textures": [
      { "png": "rock.png", "at": [160, 0, 32, 32], "was": "5FA0EEA6" },
      { "png": "sky.png", "page": [10, 1], "clut": [1008, 0], "at": [128, 0, 64, 64], "was": "49E70564" } ] }
]
```

| Field | Meaning |
|---|---|
| `png` | The picture, up to 2048×2048. It is stretched over the texture, whatever its shape |
| `page`, `at` | Where the original is in video memory: texture page (0–15, 0–1), then x, y, width and height in texels |
| `clut` | The palette the game draws it with, `[x, y]` in video memory |
| `bits` | Colour depth of the original: 4 (default), 8 or 16. With 16 there is no `clut` |
| `was` | Checksum of the original in its colours. The picture is only used while exactly that texture is there, so tracks that use the same place for something else are left alone. To find it, write `"was": "?"` and start the game from a terminal: it prints the value once the texture is used |
| `if` | On a group: only use it while this option of the mod is on |

`page`, `clut` and `bits` can also be given on the group, for everything in it.

- Give the whole texture in `at`, not a part of it. The game often splits one over several
  polygons, and each then shows its part of the picture.
- Widths and heights of 32, 64, 128 and so on up to 2048 are used as they are. Others are enlarged
  to the next one. Each doubling takes four times the graphics memory: about 1.4 MB for 512×512.
- Transparent parts of the PNG are see-through. Where the game's own texture has holes, such as in
  a fence, the PNG needs them too.
- The game's light and colours still apply, so keep the brightness of the original. Neighbouring
  textures only join up if the colours along their edges stay the same.
- Textures that the game repeats within one polygon cannot be replaced yet.

A file is read when its texture arrives in video memory, usually during the loading screen.

## Vector drawings

The game's flat pictures (icons, frames, lettering, loading screens) can be replaced by SVG
files and TrueType fonts. They are drawn at the size of the window, so they are sharp at any
resolution, and drawn again when it changes. The *Vector interface* mod does this for the
whole interface.

The drawings go in `vectors/`, with a `vectors/index.json` that says what each one stands
for. It is a list of groups:

```json
[
  { "if": "pictures", "width": 512, "pictures": [
      { "svg": "arrow-up.svg", "page": [8, 0], "at": [128, 244, 58, 12], "was": "1F47962D" },
      { "svg": "hud-wall.svg", "size": [30, 30], "width": 320, "was": "B56802FF" } ] },
  { "screens": [
      { "svg": "title.svg", "size": [482, 98], "was": "71F5DE75" } ] },
  { "width": 512, "fonts": [
      { "font": "fonts/Anton-Regular.ttf", "fill": "#fff", "page": [9, 0], "at": [0, 0, 128, 59],
        "was": "E39EF8B6", "cells": [["a", 0.0, 0.0, 11.0, 11.0], ["b", 13.0, 1.0, 10.0, 12.0]] } ] }
]
```

| Field | Meaning |
|---|---|
| `if` | Only use the group while this option of the mod is on |
| `width` | Width of the game's picture where it is used: 512 in menus, 320 in races |
| `page`, `at` | Where the original is in video memory: texture page (0–15, 0–1), then x, y, width and height in texels |
| `size` | Instead of `page` and `at`, for a picture that is not always in the same place. It is known by its size and `was`; at most 256×256 |
| `was` | Checksum of the original. The drawing is only used while exactly that picture is there. To find it, write `"was": "?"` and start the game from a terminal: it prints the value once the picture is used |
| `bits` | Colour depth of the original: 4 (default) or 8 |
| `clut` | Only for this palette, `[x, y]` |
| `view` | Part of the drawing to use, `[x, y, width, height]`, when one drawing covers several originals |
| `detail` | Draw it this much finer or coarser than the window needs (default 1) |

**Fonts** take each character from the font and fit it into the box in `cells`: the
character, then x, y, width and height in texels. They also know `fill`, `stroke`,
`stroke_width`, `shadow`, `shadow_offset` and `lean`.

A box on its own is filled from top to bottom, so a `Q` or `j` comes out shorter than its
neighbours. For letters add a sixth value, the y of the line they stand on:
`["g", 74.0, 0.39, 12.0, 12.59, 10.0]`. The part above that line then keeps its height, and
what hangs below it is fitted into the rest of the box. Give all letters of a font the
same height above the line. Outline and shadow count as part of the box. Stay inside the
original's own area, and leave its empty columns empty: the game draws from even columns
only, so a letter that starts on an odd one also shows the last column of the one before.

Where the font's character does not look like the game's, draw it yourself: `shapes` gives
an SVG path for a character, such as `"shapes": {"I": "M0-5H2.4V0H0Z"}`. The unit is up to you,
as long as it stays within 32 by 32, and y = 0 is the line it stands on. The path is fitted
into the box like a character of the font, but always fills its width. Holes go
anticlockwise and everything else clockwise.

**Screens** are laid over a full picture the game copies to the screen, such as a loading
screen. Where the drawing is transparent, the original stays visible.

The dots that count up on a loading screen are small screens of their own: 8×9 texels copied
from the picture at 210, 209, or 8×6 from 305, 212 on the 512-wide one. To draw them, add a
second entry for the same SVG with that `size`, a `view` of that place, and the `was` of those
texels. The 512-wide one also needs `"width": 512`.

Fields given on the group apply to everything in it. If two entries stand for the same
picture, the later one wins.

The game's colours and fades still apply, so a white drawing is tinted like the original.
When the game draws a picture see-through, the drawing is too. To choose which parts,
give a shape or its group an `id` that starts with `glass` (this part is) or `solid`
(this part never is). Pictures in the race display are added to the scene as light: leave
out black.

The SVG reader knows paths, basic shapes, groups, transforms, strokes and gradients. It does
not know `<text>`, `<use>`, filters or opacity on groups. A `<clipPath>` clips the whole
drawing.

## Replacing music

Put WAV files in `music/`, named after the disc track they replace: `music/08.wav` or
`music/08 my song.wav`. The music is on tracks 02 to 13. Any sample rate works.
A shorter song starts again when it ends. A longer one plays to its end.

## Code mods

A code mod is a shared library that includes [`sdk/rs2_mod.h`](../sdk/rs2_mod.h) and
nothing else from this project:

```c
#include "rs2_mod.h"

static void to_kmh(Rs2Regs *c, void *user) {
    (void)user;
    c->r[RS2_A0] = c->r[RS2_A0] * 1609 / 1000;     /* first argument: the speed */
}

RS2_EXPORT bool rs2_mod_init(const Rs2Api *api) {
    return api->hook(api->self, "game", 0x80095730, to_kmh, NULL, NULL);
}
```

`rs2_mod_init` runs once, before the game starts. All hooks must be added there.

| Call | What it does |
|---|---|
| `hook(self, image, addr, before, after, user)` | Runs your code before and/or after a game function. `before` can change arguments (`RS2_A0`…), `after` can change the result (`RS2_V0`) |
| `skip(self)` | In a `before` hook: do not run the game's function this time |
| `replace(self, image, addr, fn, user)` | Runs your function instead |
| `on_frame(self, fn, user)` | Every video frame |
| `on_image(self, image, fn, user)` | Each time a part of the game was loaded, before it starts |
| `call(self, addr, a0, a1, a2, a3)` | Calls a game function. Only inside a hook |
| `address(self, image, addr)` | Where an address is right now; 0 if that part is not loaded, or has nothing like it on this disc |
| `option`, `option_text`, `folder`, `log` | The mod's settings, its folder, and a line in the terminal |

`rs2_read32`, `rs2_write16` and so on read and write the game's memory by its own
addresses. `rs2_stack_arg` reads a function's fifth and later arguments.

`python3 tools/build_mod.py <folder>` compiles every `.c` file in the folder. A library
only runs on the kind of system it was built on (`.dylib` for macOS, `.so` for Linux,
`.dll` for Windows); put one of each in the folder to support them all. A `.dll` is for either
x86-64 or ARM, whichever it was built on, and does not load in the other download.

### Two builds of the race code

The disc has two builds of the race code with the same functions at slightly different
addresses. The second runs when the tracks are mirrored. Always give addresses from the first (entry
000, `game_a`): hooks and patches are translated for the other. If you keep an address
yourself, pass it through `address()`.

### Two versions of the disc

The program runs the European and the USA version, in which things are at different addresses. Always
give those of the European one: hooks, patches and `address()` are translated for the other. A few
functions are not the same there. You can hook those, but a patch in the middle of one has no
counterpart, so it is skipped and reported.

### Known addresses

Addresses are for `game` unless noted.

| Address | What it is |
|---|---|
| `0x800979F8` | One complete update of a race, 30 times a second (25 with `--speed pal`) |
| `0x80095730` | Draws the speed. `a0` = the number |
| `0x800906A8` | Draws the whole race display |
| `0x80096320` | Draws the display's labels |
| `0x80092B20` | Puts one character on the display. `a0` = position, `a1` = character |
| `0x8005224C` | Draws the sky |
| `0x8005375C` | Draws the cars |
| car + `0x644` | A car's speed, 16-bit |
| `front` `0x80178064` | Loads archive entries: `a0` = entry, `a1` = destination, `a2` = count |

To find more, hook a function, call `skip` in it, and see what disappears.
`generated/game_a_*.c` has every function as C.

## Order and conflicts

Mods load in alphabetical order of `id`, except that required ones come first. If two
change the same thing the later one wins, and file and music conflicts are reported.
The player's choices are in `mods/mods.json`, which the launcher writes:

```json
{
  "disabled": ["some-mod"],
  "order": ["loaded-first", "loaded-last"],
  "options": { "boost-mod": { "amount": 7, "colour": "blue" } }
}
```

Mods in `order` load after all that are not.

Hooks from several mods on one function all run. If two mods `replace` the same
function, the later one wins.
