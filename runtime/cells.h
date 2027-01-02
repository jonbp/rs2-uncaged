/* Pieces of textures in full colour, for the GPU's own filter (cells.c). */
#pragma once
#include "gpu.h"
#include <SDL3/SDL.h>
enum { CELL_SIZE = 64, CELLS_WIDE = 32 };                /* texels; in the texture, which is square */
typedef struct { int x, y; bool semi, mixed, holes; } CellPart; /* where its first texel is; semi: all texels can be see-through; mixed: only some; holes: some are not drawn at all */
/* The piece with these texels (first and last, within the current texture page), or false: use video memory. */
bool cells_use(const GpuState *s, const u8 lim[4], CellPart *out);
void cells_touched(int x, int y, int w, int h);          /* video memory has changed */
void cells_frame(void);                                  /* another frame begins */
void cells_upload(SDL_GPUDevice *dev, SDL_GPUCommandBuffer *cb);     /* before anything is drawn with them */
SDL_GPUTexture *cells_texture(void);
