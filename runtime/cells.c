/* Pieces of textures in full colour.
 *
 * A texture of the game is a table of numbers into a palette, which the GPU's filter cannot
 * smooth. Doing that in the shader takes about a dozen reads for every pixel. That is nothing
 * for a distant piece of track, but smoke is made of pictures of 32 x 32 texels, many on top
 * of each other, and close to the camera each of them fills the screen. So a piece that is
 * drawn gets a place in one texture with its colours already looked up, and keeps it until it
 * has not been used for a few frames, or video memory changes there. The result is the same. */
#include "cells.h"
#include "render.h"
#include <stdlib.h>

enum { N_CELLS = CELLS_WIDE * CELLS_WIDE, BUCKETS = 4096, REST = 4, BYTES = CELL_SIZE * CELL_SIZE * 4 };
typedef struct {
    u64 key; u32 used; bool live, semi, mixed, holes;
    int x, y, w, h, clut_x, clut_y, clut_w;              /* what it was made from, in video memory; clut_w 0: no palette */
    u16 next;                                            /* in its bucket: index + 1 */
} Cell;
static Cell cell[N_CELLS]; static u16 bucket[BUCKETS];
static u32 now = REST + 1, turn, full;                  /* full: the last frame that found no place */
static struct { u16 cell; u8 w, h; } fresh[N_CELLS]; static u32 n_fresh; static u8 *pixels; static u32 cap;
static SDL_GPUTexture *tex; static SDL_GPUTransferBuffer *tb; static u32 tb_cap;

static u32 bucket_of(u64 k) { return (u32)(k * 0x9E3779B97F4A7C15ull >> 52); }
static void drop(u32 i) {
    u16 *p = &bucket[bucket_of(cell[i].key)];
    while (*p != i + 1) p = &cell[*p - 1].next;
    *p = cell[i].next; cell[i].live = false;
}
static bool overlap(int ax, int aw, int bx, int bw) { return ax < bx + bw && bx < ax + aw; }
void cells_touched(int x, int y, int w, int h) {
    for (u32 i = 0; i < N_CELLS; i++) {
        const Cell *c = &cell[i];
        if (c->live && ((overlap(x, w, c->x, c->w) && overlap(y, h, c->y, c->h)) || (c->clut_w && overlap(x, w, c->clut_x, c->clut_w) && overlap(y, h, c->clut_y, 1)))) drop(i);
    }
}
void cells_frame(void) { now++; }
static void look_up(Cell *c, const GpuState *s, const u8 lim[4], int w, int h, u8 *out) {
    const u16 *clut = &g_texels[s->clut_y][s->clut_x];
    const int sh = 2 - s->tp.depth, per = 16 >> sh, mask = (1 << per) - 1;
    bool some = false, none = false, holes = false;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++, out += 4) {
        const int u = lim[0] + x;
        u16 t = g_texels[s->tp.y + lim[1] + y][s->tp.x + (u >> sh)];
        if (sh) t = clut[t >> (u & ((1 << sh) - 1)) * per & mask];
        if (!t) { memset(out, 0, 4); holes = true; continue; }
        for (int k = 0; k < 3; k++) out[k] = (u8)(((t >> k * 5 & 31) * 255 + 15) / 31);
        out[3] = 255;
        if (t & 0x8000) some = true; else none = true;
    }
    c->semi = some; c->mixed = some && none; c->holes = holes;
}
bool cells_use(const GpuState *s, const u8 lim[4], CellPart *out) {
    const int w = lim[2] - lim[0] + 1, h = lim[3] - lim[1] + 1, sh = 2 - s->tp.depth, colours = s->tp.depth == 0 ? 16 : s->tp.depth == 1 ? 256 : 0;
    if (w < 1 || h < 1 || w > CELL_SIZE || h > CELL_SIZE || s->tw_mx != 255 || s->tw_my != 255) return false;
    const u64 key = (u64)lim[0] | (u64)lim[1] << 8 | (u64)lim[2] << 16 | (u64)lim[3] << 24 | (u64)(s->tp.x / 64) << 32 | (u64)(s->tp.y / 256) << 36 | (u64)s->tp.depth << 37
                  | (colours ? (u64)(s->clut_x / 16) << 39 | (u64)s->clut_y << 45 : 0);
    u16 *b = &bucket[bucket_of(key)];
    u32 i = *b;
    while (i && cell[i - 1].key != key) i = cell[i - 1].next;
    if (!i) {
        const int x0 = s->tp.x + (lim[0] >> sh), x1 = s->tp.x + (lim[2] >> sh);
        if (full == now || x1 > 1023 || s->clut_x + colours > 1024) return false;             /* wraps around */
        for (u32 k = 0; k < N_CELLS && !i; k++) { const u32 at = (turn + k) % N_CELLS; if (now - cell[at].used > REST) i = at + 1; }
        if (!i) { full = now; return false; }
        turn = i;
        Cell *c = &cell[i - 1];
        if (c->live) drop(i - 1);
        if (n_fresh == cap && !(pixels = realloc(pixels, (size_t)(cap = cap ? cap * 2 : 64) * BYTES))) rs_fatal("out of memory");
        *c = (Cell){.key = key, .live = true, .x = x0, .y = s->tp.y + lim[1], .w = x1 - x0 + 1, .h = h, .clut_x = s->clut_x, .clut_y = s->clut_y, .clut_w = colours, .next = *b};
        look_up(c, s, lim, w, h, pixels + (size_t)n_fresh * BYTES);
        fresh[n_fresh].cell = (u16)(i - 1); fresh[n_fresh].w = (u8)w; fresh[n_fresh++].h = (u8)h;
        *b = (u16)i;
    }
    Cell *c = &cell[i - 1];
    c->used = now;
    *out = (CellPart){(int)(i - 1) % CELLS_WIDE * CELL_SIZE, (int)(i - 1) / CELLS_WIDE * CELL_SIZE, c->semi, c->mixed, c->holes};
    return true;
}
void cells_upload(SDL_GPUDevice *dev, SDL_GPUCommandBuffer *cb) {
    if (!tex) {
        tex = SDL_CreateGPUTexture(dev, &(SDL_GPUTextureCreateInfo){.type = SDL_GPU_TEXTURETYPE_2D, .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
            .width = CELLS_WIDE * CELL_SIZE, .height = CELLS_WIDE * CELL_SIZE, .layer_count_or_depth = 1, .num_levels = 1});
        if (!tex) rs_fatal("texture for texels: %s", SDL_GetError());
    }
    if (!n_fresh) return;
    if (n_fresh > tb_cap) {
        SDL_ReleaseGPUTransferBuffer(dev, tb);
        tb_cap = cap;
        tb = SDL_CreateGPUTransferBuffer(dev, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = tb_cap * BYTES});
    }
    u8 *m = tb ? SDL_MapGPUTransferBuffer(dev, tb, true) : NULL;
    if (!m) rs_fatal("texels: %s", SDL_GetError());
    memcpy(m, pixels, (size_t)n_fresh * BYTES);
    SDL_UnmapGPUTransferBuffer(dev, tb);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    for (u32 i = 0; i < n_fresh; i++)
        SDL_UploadToGPUTexture(cp, &(SDL_GPUTextureTransferInfo){.transfer_buffer = tb, .offset = i * BYTES, .pixels_per_row = fresh[i].w, .rows_per_layer = fresh[i].h},
                               &(SDL_GPUTextureRegion){.texture = tex, .x = fresh[i].cell % CELLS_WIDE * CELL_SIZE, .y = fresh[i].cell / CELLS_WIDE * CELL_SIZE, .w = fresh[i].w, .h = fresh[i].h, .d = 1}, false);
    SDL_EndGPUCopyPass(cp);
    n_fresh = 0;
}
SDL_GPUTexture *cells_texture(void) { return tex; }
