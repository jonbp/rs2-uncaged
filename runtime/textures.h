/* Pictures that mods supply in place of the game's textures: PNG files of any size, also on
 * the track and the cars. docs/MODDING.md describes them. */
#pragma once
#include "gpu.h"
#include <SDL3/SDL.h>
/* Reads <dir>/textures/index.json, if there is one. on() tells whether an option of the mod is on. */
void textures_add(const char *dir, const char *who, bool (*on)(const void *mod, const char *option), const void *mod);

/* Where a picture is: a layer of one of the arrays, all of it. Its coordinates are (texel - (x, y)) * (sx, sy), from 0 to 1. */
typedef struct { u8 array; u16 layer; bool glass, whole; float x, y, sx, sy; } TexPart;      /* glass: see-through when the game says so; whole: no part of it is, apart from that */
/* The picture for a box of texels (inclusive, within the current texture page). last: the
 * shape's corners name the last texel, as polygons do, not the one after. */
bool textures_use(const GpuState *s, int u0, int v0, int u1, int v1, bool last, TexPart *out);
void textures_touched(int x, int y, int w, int h);       /* video memory has changed */

/* Reads the files that are needed now, in the background unless wait is set, and hands them to the GPU. */
void textures_prepare(SDL_GPUDevice *dev, bool wait);
SDL_GPUTexture *textures_array(int array);               /* NULL: there is nothing in it yet */
void textures_quit(void);                                /* before the GPU device goes */
