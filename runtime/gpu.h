/* Decoded drawing primitives, shared by the software and Vulkan renderers. */
#pragma once
#include "runtime.h"
typedef struct {
    int x, y;            /* VRAM pixels, drawing offset applied */
    u32 rec;             /* vertex record it came from (prov.c), 0 when unknown */
    s16 dx, dy, ox, oy;  /* offset from the projected point; drawing offset */
    u8 r, g, b;
    s16 u, v;
} GpuVertex;
enum { PRIM_POLY, PRIM_RECT, PRIM_LINE, PRIM_WIPE };           /* the last one only for the hardware renderer (wipe_exact) */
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
    bool mask_set, mask_check, dither, flip_x, flip_y;
    bool irq, disp_off;
    int disp_x, disp_y, hx0, hx1, vy0, vy1, dma_dir;
    u32 mode, texpage_raw, tw_raw, area0, area1, off_raw;
} GpuState;
extern GpuState gs;
typedef struct { int x, y, w, h; u16 *px; } GpuTexels;  /* a part of VRAM, which may wrap around, and what it holds */
/* The game's commands in their order, with the state they were given in. Texels are as each command left them. */
typedef struct {
    void (*prim)(const GpuPrim *p, const GpuState *s, const GpuTexels *wiped);     /* wiped: it blanks this part of VRAM, else NULL */
    void (*sky)(u32 rec, u32 rgb, const GpuState *s);        /* everything above the horizon, for the ring to go on; rec: the camera (sky.c) */
    void (*fill)(const GpuTexels *t, u32 rgb, const GpuState *s, u64 frame, u32 view);      /* without texels; g_frame and g_overlay_view at the time */
    void (*copy)(const GpuTexels *t, const GpuState *s);
    void (*upload)(const GpuTexels *t, const GpuState *s);
} GpuBackend;
static inline u16 gpu_rgb15(u32 c) { return (u16)((c >> 3 & 31) | (c >> 11 & 31) << 5 | (c >> 19 & 31) << 10); }
bool shock_exact(u32 packet, GpuPrim *p, const GpuState *s);
void sky_list(void);                                     /* a drawing list begins */
u32 sky_at(u32 packet, u32 *rgb);
void sky_ring(void (*word)(u32 w, u32 tag));
bool sky_replaces(u32 packet);                           /* only the software renderer still draws this one */
/* wipe.c */
enum { WIPE_STAR = 1, WIPE_ROUND, WIPE_SHEET };          /* the game's numbers */
enum { WIPE_ROUND_PARTS = 128, WIPE_VERTICES = WIPE_ROUND_PARTS * 6 };
typedef struct { int kind; float x, y; } Wipe;           /* the middle of the hole, or the corner the sheet comes from */
bool wipe_exact(u32 packet, GpuPrim *p, const GpuState *s);     /* p becomes a PRIM_WIPE: n is the kind, or 0 for nothing; v[0] the place; row0 how far it is */
int  wipe_shape(const Wipe *w, float at, float left, float right, float width, float (*xy)[2]);
void gpu_set_backend(const GpuBackend *b);
GpuDisplay gpu_display(const GpuState *s);
