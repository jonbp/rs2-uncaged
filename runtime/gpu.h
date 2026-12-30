/* Decoded drawing primitives, shared by the software and Vulkan renderers. */
#pragma once
#include "runtime.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    int x, y;            /* VRAM pixels, drawing offset applied */
    u32 rec;             /* vertex record it came from (prov.c), 0 when unknown */
    s16 dx, dy, ox, oy;  /* offset from the projected point; drawing offset */
    u8 r, g, b;
    s16 u, v;
} GpuVertex;
enum { PRIM_POLY, PRIM_RECT, PRIM_LINE };
typedef struct {
    int kind, n;         /* polygons with 4 vertices are strips: 0 1 2, 1 3 2 */
    bool textured, semi, raw, dither;
    GpuVertex v[4];
    bool exact; int row0, row1;      /* a piece of a shock wave with its true corners (shock.c): u may lie outside the page; the rows it may show */
} GpuPrim;
typedef struct {
    struct { int x, y, blend, depth; } tp;             /* texture page; depth 0/1/2 = 4/8/15 bit */
    int clut_x, clut_y;
    int tw_mx, tw_my, tw_ox, tw_oy;                    /* texture window as and/or masks */
    int clip_x0, clip_y0, clip_x1, clip_y1, off_x, off_y;
    bool mask_set, mask_check, dither, draw_display, flip_x, flip_y;
    bool irq, disp_off;
    int disp_x, disp_y, hx0, hx1, vy0, vy1, dma_dir;
    u32 mode, texpage_raw, tw_raw, area0, area1, off_raw;
} GpuState;
extern GpuState gs;
typedef struct {
    void (*prim)(const GpuPrim *p, const GpuState *s);
    void (*fill)(int x, int y, int w, int h, u32 rgb);
    void (*copy)(int sx, int sy, int dx, int dy, int w, int h);
    void (*upload)(int x, int y, int w, int h);        /* g_vram already holds the new texels */
    void (*readback)(int x, int y, int w, int h);      /* bring g_vram up to date */
    void (*flip)(int x, int y);                        /* display start changed */
} GpuBackend;
/* Before a video the game blanks all of video memory with one plain rectangle. No picture is this wide. */
static inline bool gpu_wipes_vram(const GpuPrim *p, const GpuState *s) { return p->kind == PRIM_RECT && !p->textured && !p->semi && s->clip_x1 >= 512; }
bool shock_exact(u32 packet, GpuPrim *p, const GpuState *s);
void gpu_set_backend(const GpuBackend *b);
extern bool g_soft_raster;
#ifdef __cplusplus
}
#endif
