/* Drawings that mods supply in place of the game's flat pictures: SVG files and
 * TrueType fonts, drawn at the size of the window. docs/MODDING.md describes them. */
#pragma once
#include "gpu.h"
#include <SDL3/SDL.h>
/* Reads <dir>/vectors/index.json, if there is one. on() tells whether an option of the mod is on. */
void vectors_add(const char *dir, const char *who, bool (*on)(const void *mod, const char *option), const void *mod);

/* One layer of a drawing: where its texels are in the atlas. */
typedef struct { bool glass, solid; u8 slot, layer; float x, y, sx, sy; } VecPart;     /* atlas pixel = (x, y) + texel * (sx, sy); solid: never see-through */
/* The drawing for a box of texels (inclusive, within the current texture page), as up
 * to two layers. 0: there is none, draw the game's own; -1: it is empty here. */
int vectors_use(const GpuState *s, int u0, int v0, int u1, int v1, VecPart out[2]);
/* The same for a picture that was just copied to the screen. Texels count from its corner. */
int vectors_screen(int x, int y, int w, int h, VecPart out[2]);
void vectors_touched(int x, int y, int w, int h);        /* video memory has changed */

/* Draws what is needed at this size, in the background unless wait is set, and hands it to the GPU. */
void vectors_prepare(SDL_GPUDevice *dev, int out_w, int out_h, float aspect, bool wait);
SDL_GPUTexture *vectors_atlas(int slot);                 /* always something that can be bound */
void vectors_quit(void);                                 /* before the GPU device goes */
