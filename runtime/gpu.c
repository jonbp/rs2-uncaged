/* GPU: command decoding, VRAM, and the software rasteriser used as reference.
 * Decoded primitives are also forwarded to an optional hardware renderer. */
#include "gpu.h"
#include <stdlib.h>

u16 g_vram[512][1024];
GpuState gs;
static const GpuBackend *hw;
bool g_soft_raster = true;

static u32 fifo[16]; static int n_fifo, need_words;
static bool poly_line; static u32 pl_col; static bool pl_have; static GpuVertex pl_prev; static u32 pl_cmd;
static struct { int x, y, w, h, px, py; bool active; } up, dn;     /* CPU->VRAM and VRAM->CPU transfers */
static u32 read_latch;
static bool odd_field;

void gpu_set_backend(const GpuBackend *b) { hw = b; }

/* ---- vertex records --------------------------------------------------- */
static u32 ftag[16], cur_tag;                            /* tag of each FIFO word */
static u32 packet;                                       /* where the words come from in a drawing list, else 0 */
/* Attaches the record behind a vertex word. dx, dy: how far the game moved the
 * point after projecting it (corners of sprites); zero for real 3D vertices. */
static void attach_record(GpuVertex *v, u32 w, u32 tag) {
    const ProvRec *r = prov_rec(tag);
    v->rec = 0; v->dx = v->dy = 0; v->ox = (s16)gs.off_x; v->oy = (s16)gs.off_y;
    if (!r || prov_latest() - tag > PROV_RECS / 2) return;
    int dx = (s16)w - (s16)r->sxy, dy = (s16)(w >> 16) - (s16)(r->sxy >> 16);
    if (dx < -400 || dx > 400 || dy < -400 || dy > 400) return;
    v->rec = tag; v->dx = (s16)dx; v->dy = (s16)dy;
}

/* ---- pixel pipeline -------------------------------------------------- */
static const s8 dither[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static inline u16 blend(u16 b, u16 f, int mode) {
    int o = 0;
    for (int s = 0; s < 15; s += 5) {
        int x = b >> s & 31, y = f >> s & 31, r;
        switch (mode) { case 0: r = (x + y) >> 1; break; case 1: r = x + y; break; case 2: r = x - y; break; default: r = x + (y >> 2); }
        o |= (r < 0 ? 0 : r > 31 ? 31 : r) << s;
    }
    return (u16)o;
}
static inline void put(int x, int y, u16 c, bool semi) {
    u16 *d = &g_vram[y & 511][x & 1023];
    if (gs.mask_check && *d & 0x8000) return;
    if (semi) c = (u16)(blend(*d, c, gs.tp.blend) | (c & 0x8000));
    *d = c | (gs.mask_set ? 0x8000 : 0);
}
static inline u16 texel(int u, int v) {
    u = (u & gs.tw_mx) | gs.tw_ox; v = (v & gs.tw_my) | gs.tw_oy;
    int ty = (gs.tp.y + v) & 511;
    switch (gs.tp.depth) {
    case 0: { u16 w = g_vram[ty][(gs.tp.x + (u >> 2)) & 1023]; return g_vram[gs.clut_y][(gs.clut_x + (w >> ((u & 3) * 4) & 15)) & 1023]; }
    case 1: { u16 w = g_vram[ty][(gs.tp.x + (u >> 1)) & 1023]; return g_vram[gs.clut_y][(gs.clut_x + (w >> ((u & 1) * 8) & 255)) & 1023]; }
    default: return g_vram[ty][(gs.tp.x + u) & 1023];
    }
}
static inline void shade(int x, int y, int r, int g, int b, int u, int v, const GpuPrim *p) {
    u16 c; bool semi = p->semi;
    if (p->textured) {
        u16 t = texel(u & 255, v & 255);
        if (!t) return;
        semi = semi && t & 0x8000;
        if (p->raw) { put(x, y, t, semi); return; }
        r = (t & 31) * r >> 4; g = (t >> 5 & 31) * g >> 4; b = (t >> 10 & 31) * b >> 4;      /* 8-bit result */
        c = t & 0x8000;
    } else c = 0;
    if (p->dither) { int d = dither[y & 3][x & 3]; r += d; g += d; b += d; }
    c |= (u16)(clamp8(r) >> 3 | clamp8(g) >> 3 << 5 | clamp8(b) >> 3 << 10);
    put(x, y, c, semi);
}
static void tri(const GpuPrim *p, int i0, int i1, int i2) {
    const GpuVertex *a = &p->v[i0], *b = &p->v[i1], *c = &p->v[i2];
    int minx = a->x < b->x ? a->x : b->x, maxx = a->x > b->x ? a->x : b->x, miny = a->y < b->y ? a->y : b->y, maxy = a->y > b->y ? a->y : b->y;
    if (c->x < minx) minx = c->x;
    if (c->x > maxx) maxx = c->x;
    if (c->y < miny) miny = c->y;
    if (c->y > maxy) maxy = c->y;
    if (maxx - minx > 1023 || maxy - miny > 511) return;
    s64 area = (s64)(b->x - a->x) * (c->y - a->y) - (s64)(b->y - a->y) * (c->x - a->x);
    if (!area) return;
    if (area < 0) { const GpuVertex *t = b; b = c; c = t; area = -area; }
    if (minx < gs.clip_x0) minx = gs.clip_x0;
    if (miny < gs.clip_y0) miny = gs.clip_y0;
    if (maxx > gs.clip_x1) maxx = gs.clip_x1;
    if (maxy > gs.clip_y1) maxy = gs.clip_y1;
    if (minx > maxx || miny > maxy) return;
    /* edge functions; bias implements the top-left fill rule */
#define EDGE(P, Q, X, Y) ((s64)((Q)->x - (P)->x) * ((Y) - (P)->y) - (s64)((Q)->y - (P)->y) * ((X) - (P)->x))
#define TL(P, Q) (((Q)->y == (P)->y && (Q)->x > (P)->x) || (Q)->y < (P)->y ? 0 : -1)
    int ba = TL(b, c), bb = TL(c, a), bc = TL(a, b);
    s64 w0r = EDGE(b, c, minx, miny), w1r = EDGE(c, a, minx, miny), w2r = EDGE(a, b, minx, miny);
    s64 dx0 = -(c->y - b->y), dy0 = c->x - b->x, dx1 = -(a->y - c->y), dy1 = a->x - c->x, dx2 = -(b->y - a->y), dy2 = b->x - a->x;
    /* attribute planes in 1/65536 units */
    double ia = 65536.0 / (double)area;
    s64 at[5], ax[5], ay[5];
    const int va[5] = {a->r, a->g, a->b, a->u, a->v}, vb[5] = {b->r, b->g, b->b, b->u, b->v}, vcx[5] = {c->r, c->g, c->b, c->u, c->v};
    for (int k = 0; k < 5; k++) {
        ax[k] = (s64)((double)(va[k] * dx0 + vb[k] * dx1 + vcx[k] * dx2) * ia);
        ay[k] = (s64)((double)(va[k] * dy0 + vb[k] * dy1 + vcx[k] * dy2) * ia);
        at[k] = ((s64)va[k] << 16) + 0x8000 + ax[k] * (minx - a->x) + ay[k] * (miny - a->y);
    }
    for (int y = miny; y <= maxy; y++, w0r += dy0, w1r += dy1, w2r += dy2) {
        s64 w0 = w0r, w1 = w1r, w2 = w2r, t[5];
        memcpy(t, at, sizeof t);
        for (int x = minx; x <= maxx; x++, w0 += dx0, w1 += dx1, w2 += dx2) {
            if (w0 + ba >= 0 && w1 + bb >= 0 && w2 + bc >= 0)
                shade(x, y, clamp8((int)(t[0] >> 16)), clamp8((int)(t[1] >> 16)), clamp8((int)(t[2] >> 16)), (int)(t[3] >> 16), (int)(t[4] >> 16), p);
            for (int k = 0; k < 5; k++) t[k] += ax[k];
        }
        for (int k = 0; k < 5; k++) at[k] += ay[k];
    }
}
static void soft_poly(const GpuPrim *p) { tri(p, 0, 1, 2); if (p->n == 4) tri(p, 1, 3, 2); }
static void soft_rect(const GpuPrim *p) {
    const GpuVertex *a = &p->v[0];
    int w = p->v[3].x - a->x, h = p->v[3].y - a->y;
    for (int y = 0; y < h; y++) {
        int py = a->y + y;
        if (py < gs.clip_y0 || py > gs.clip_y1) continue;
        for (int x = 0; x < w; x++) {
            int px = a->x + x;
            if (px < gs.clip_x0 || px > gs.clip_x1) continue;
            shade(px, py, a->r, a->g, a->b, gs.flip_x ? a->u - x : a->u + x, gs.flip_y ? a->v - y : a->v + y, p);
        }
    }
}
static void soft_line(const GpuPrim *p) {
    const GpuVertex *a = &p->v[0], *b = &p->v[1];
    int dx = abs(b->x - a->x), dy = abs(b->y - a->y), n = dx > dy ? dx : dy;
    if (dx > 1023 || dy > 511) return;
    for (int i = 0; i <= n; i++) {
        s64 t = n ? ((s64)i << 32) / n : 0;
#define LERP(f) (int)(((s64)a->f << 32) + (b->f - a->f) * t + (1ll << 31) >> 32)
        int x = LERP(x), y = LERP(y);
        if (x < gs.clip_x0 || x > gs.clip_x1 || y < gs.clip_y0 || y > gs.clip_y1) continue;
        shade(x, y, LERP(r), LERP(g), LERP(b), 0, 0, p);
    }
}

/* ---- state ----------------------------------------------------------- */
static void set_texpage(u32 v) {
    gs.tp.x = (v & 15) * 64; gs.tp.y = (v >> 4 & 1) * 256;
    gs.tp.blend = v >> 5 & 3; gs.tp.depth = (v >> 7 & 3) == 3 ? 2 : v >> 7 & 3;
    gs.texpage_raw = (gs.texpage_raw & ~0x9FFu) | (v & 0x9FF);
}
static void set_clut(u32 v) { gs.clut_x = (v & 63) * 16; gs.clut_y = v >> 6 & 511; }
static int sx11(u32 v) { return (s32)(v << 21) >> 21; }
static void vert_xy(GpuVertex *v, u32 w, u32 tag) {
    v->x = sx11(w) + gs.off_x; v->y = sx11(w >> 16) + gs.off_y;
    attach_record(v, w, tag);
}
static void vert_col(GpuVertex *v, u32 c) { v->r = (u8)c; v->g = (u8)(c >> 8); v->b = (u8)(c >> 16); }

static void draw_poly(void) {
    u32 cmd = fifo[0] >> 24;
    GpuPrim p = {.kind = PRIM_POLY, .n = cmd & 8 ? 4 : 3, .textured = cmd & 4, .semi = cmd & 2, .raw = (cmd & 5) == 5};
    bool g = cmd & 16;
    int k = 0;
    for (int i = 0; i < p.n; i++) {
        vert_col(&p.v[i], i == 0 || !g ? fifo[0] : fifo[k]);
        if (i == 0 || g) k++;
        vert_xy(&p.v[i], fifo[k], ftag[k]); k++;
        if (p.textured) {
            u32 t = fifo[k++];
            p.v[i].u = (u8)t; p.v[i].v = (u8)(t >> 8);
            if (i == 0) set_clut(t >> 16);
            if (i == 1) set_texpage(t >> 16);
        }
    }
    p.dither = gs.dither && (g || (p.textured && !p.raw));
    if (g_soft_raster) soft_poly(&p);
    if (packet && p.textured && gs.tp.depth == 2) shock_exact(packet, &p, &gs);
    if (hw) hw->prim(&p, &gs);
}
static void draw_rect(void) {
    u32 cmd = fifo[0] >> 24;
    GpuPrim p = {.kind = PRIM_RECT, .n = 4, .textured = cmd & 4, .semi = cmd & 2, .raw = (cmd & 5) == 5};
    static const int sz[4] = {0, 1, 8, 16};
    int k = 2, s = cmd >> 3 & 3, w = sz[s], h = sz[s];
    vert_col(&p.v[0], fifo[0]);
    vert_xy(&p.v[0], fifo[1], ftag[1]);
    if (p.textured) { p.v[0].u = (u8)fifo[k]; p.v[0].v = (u8)(fifo[k] >> 8); set_clut(fifo[k] >> 16); k++; }
    if (!s) { w = fifo[k] & 1023; h = fifo[k] >> 16 & 511; }
    for (int i = 0; i < 4; i++) {
        p.v[i].r = p.v[0].r; p.v[i].g = p.v[0].g; p.v[i].b = p.v[0].b;
        p.v[i].x = p.v[0].x + (i & 1 ? w : 0); p.v[i].y = p.v[0].y + (i & 2 ? h : 0);
        p.v[i].u = (s16)(p.v[0].u + (i & 1 ? (gs.flip_x ? -w : w) : 0)); p.v[i].v = (s16)(p.v[0].v + (i & 2 ? (gs.flip_y ? -h : h) : 0));
        p.v[i].rec = p.v[0].rec; p.v[i].ox = p.v[0].ox; p.v[i].oy = p.v[0].oy;
        if (i) { p.v[i].dx = (s16)(p.v[0].dx + (i & 1 ? w : 0)); p.v[i].dy = (s16)(p.v[0].dy + (i & 2 ? h : 0)); }
    }
    if (g_soft_raster || gpu_wipes_vram(&p, &gs)) soft_rect(&p);
    if (hw) hw->prim(&p, &gs);
}
static void draw_line(const GpuVertex *a, const GpuVertex *b, u32 cmd) {
    GpuPrim p = {.kind = PRIM_LINE, .n = 2, .semi = cmd & 2, .dither = gs.dither};
    p.v[0] = *a; p.v[1] = *b;
    if (g_soft_raster) soft_line(&p);
    if (hw) hw->prim(&p, &gs);
}
static void fill(void) {
    int x = fifo[1] & 0x3F0, y = fifo[1] >> 16 & 511, w = ((fifo[2] & 1023) + 15) & ~15, h = fifo[2] >> 16 & 511;
    u16 c = (u16)((fifo[0] >> 3 & 31) | (fifo[0] >> 11 & 31) << 5 | (fifo[0] >> 19 & 31) << 10);
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) g_vram[(y + j) & 511][(x + i) & 1023] = c;
    if (hw) hw->fill(x, y, w, h, fifo[0] & 0xFFFFFF);
}
static void copy(void) {
    int sx = fifo[1] & 1023, sy = fifo[1] >> 16 & 511, dx = fifo[2] & 1023, dy = fifo[2] >> 16 & 511;
    int w = ((fifo[3] - 1) & 1023) + 1, h = (((fifo[3] >> 16) - 1) & 511) + 1;
    static u16 row[1024];
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) row[i] = g_vram[(sy + j) & 511][(sx + i) & 1023];
        for (int i = 0; i < w; i++) {
            u16 *d = &g_vram[(dy + j) & 511][(dx + i) & 1023];
            if (!(gs.mask_check && *d & 0x8000)) *d = row[i] | (gs.mask_set ? 0x8000 : 0);
        }
    }
    if (hw) hw->copy(sx, sy, dx, dy, w, h);
}

/* ---- GP0 ------------------------------------------------------------- */
static int length_of(u32 c) {
    c >>= 24;
    switch (c >> 5) {
    case 1: { int n = c & 8 ? 4 : 3; return 1 + n * (c & 4 ? 2 : 1) + (c & 16 ? n - 1 : 0); }
    case 2: return c & 16 ? 4 : 3;
    case 3: return 2 + (c & 4 ? 1 : 0) + (c & 0x18 ? 0 : 1);
    case 4: return 4;
    case 5: case 6: return 3;
    default: return c == 2 ? 3 : 1;
    }
}
static void up_word(u32 w) {
    for (int k = 0; k < 2 && up.active; k++, w >>= 16) {
        u16 *d = &g_vram[(up.y + up.py) & 511][(up.x + up.px) & 1023];
        if (!(gs.mask_check && *d & 0x8000)) *d = (u16)w | (gs.mask_set ? 0x8000 : 0);
        if (++up.px == up.w) { up.px = 0; if (++up.py == up.h) { up.active = false; if (hw) hw->upload(up.x, up.y, up.w, up.h); } }
    }
}
static void execute(void) {
    u32 c = fifo[0] >> 24;
    switch (c >> 5) {
    case 1: draw_poly(); return;
    case 2: {
        GpuVertex a, b;
        memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
        vert_col(&a, fifo[0]); vert_xy(&a, fifo[1], ftag[1]);
        if (c & 16) { vert_col(&b, fifo[2]); vert_xy(&b, fifo[3], ftag[3]); } else { vert_col(&b, fifo[0]); vert_xy(&b, fifo[2], ftag[2]); }
        draw_line(&a, &b, c);
        if (c & 8) { poly_line = true; pl_have = false; pl_prev = b; pl_cmd = c; pl_col = fifo[0]; }
        return;
    }
    case 3: draw_rect(); return;
    case 4: copy(); return;
    case 5: case 6: {
        int x = fifo[1] & 1023, y = fifo[1] >> 16 & 511, w = ((fifo[2] - 1) & 1023) + 1, h = (((fifo[2] >> 16) - 1) & 511) + 1;
        if (c >> 5 == 5) { up.x = x; up.y = y; up.w = w; up.h = h; up.px = up.py = 0; up.active = true; }
        else { if (hw) hw->readback(x, y, w, h); dn.x = x; dn.y = y; dn.w = w; dn.h = h; dn.px = dn.py = 0; dn.active = true; }
        return;
    }
    }
    u32 v = fifo[0];
    switch (c) {
    case 0x02: fill(); break;
    case 0x1F: gs.irq = true; irq_raise(IRQ_GPU); break;
    case 0xE1: set_texpage(v); gs.dither = v >> 9 & 1; gs.draw_display = v >> 10 & 1; gs.flip_x = v >> 12 & 1; gs.flip_y = v >> 13 & 1;
        gs.texpage_raw = v & 0x3FFF; break;
    case 0xE2: {
        int mx = (v & 31) * 8, my = (v >> 5 & 31) * 8, ox = (v >> 10 & 31) * 8, oy = (v >> 15 & 31) * 8;
        gs.tw_mx = ~mx & 255; gs.tw_my = ~my & 255; gs.tw_ox = ox & mx; gs.tw_oy = oy & my; gs.tw_raw = v & 0xFFFFF; break;
    }
    case 0xE3: gs.clip_x0 = v & 1023; gs.clip_y0 = v >> 10 & 511; gs.area0 = v & 0xFFFFF; break;
    case 0xE4: gs.clip_x1 = v & 1023; gs.clip_y1 = v >> 10 & 511; gs.area1 = v & 0xFFFFF; break;
    case 0xE5: gs.off_x = sx11(v); gs.off_y = sx11(v >> 11); gs.off_raw = v & 0x3FFFFF; break;
    case 0xE6: gs.mask_set = v & 1; gs.mask_check = v >> 1 & 1; break;
    }
}
void gpu_gp0(u32 w) {
    if (up.active) { up_word(w); return; }
    if (poly_line) {
        if ((w & 0xF000F000u) == 0x50005000u && !pl_have) { poly_line = false; return; }
        GpuVertex v; memset(&v, 0, sizeof v);
        if (pl_cmd & 16 && !pl_have) { pl_col = w; pl_have = true; return; }
        vert_col(&v, pl_col); vert_xy(&v, w, cur_tag); pl_have = false;
        draw_line(&pl_prev, &v, pl_cmd); pl_prev = v;
        return;
    }
    if (!n_fifo) need_words = length_of(w);
    ftag[n_fifo] = cur_tag;
    fifo[n_fifo++] = w;
    if (n_fifo == need_words) { n_fifo = 0; execute(); }
}
void gpu_gp0_tagged(u32 w, u32 tag) { cur_tag = tag; gpu_gp0(w); cur_tag = 0; }
void gpu_gp1(u32 w) {
    switch (w >> 24 & 0x3F) {
    case 0x00: gpu_reset(); break;
    case 0x01: n_fifo = 0; poly_line = false; up.active = false; break;
    case 0x02: gs.irq = false; break;
    case 0x03: gs.disp_off = w & 1; break;
    case 0x04: gs.dma_dir = w & 3; break;
    case 0x05: gs.disp_x = w & 1023; gs.disp_y = w >> 10 & 511; trace_flip(gs.disp_x, gs.disp_y); if (hw) hw->flip(gs.disp_x, gs.disp_y); break;
    case 0x06: gs.hx0 = w & 0xFFF; gs.hx1 = w >> 12 & 0xFFF; break;
    case 0x07: gs.vy0 = w & 0x3FF; gs.vy1 = w >> 10 & 0x3FF; break;
    case 0x08: gs.mode = w & 0xFF; break;
    default:
        if ((w >> 24 & 0x30) == 0x10) switch (w & 7) {
            case 2: read_latch = gs.tw_raw; break; case 3: read_latch = gs.area0; break; case 4: read_latch = gs.area1; break;
            case 5: read_latch = gs.off_raw; break; case 7: read_latch = 2; break;
        }
    }
}
u32 gpu_read(void) {
    if (!dn.active) return read_latch;
    u32 v = 0;
    for (int k = 0; k < 2 && dn.active; k++) {
        v |= (u32)g_vram[(dn.y + dn.py) & 511][(dn.x + dn.px) & 1023] << (16 * k);
        if (++dn.px == dn.w) { dn.px = 0; if (++dn.py == dn.h) dn.active = false; }
    }
    return read_latch = v;
}
u32 gpu_stat(void) {
    u32 s = gs.texpage_raw & 0x7FF;
    s |= (u32)gs.mask_set << 11 | (u32)gs.mask_check << 12 | 1u << 13 | (gs.texpage_raw >> 11 & 1) << 15;
    s |= (gs.mode >> 6 & 1u) << 16 | (gs.mode & 0x3Fu) << 17 | (u32)gs.disp_off << 23 | (u32)gs.irq << 24;
    s |= 1u << 26 | (u32)dn.active << 27 | 1u << 28 | (u32)gs.dma_dir << 29;
    s |= (gs.dma_dir == 0 ? 0u : gs.dma_dir == 3 ? (u32)dn.active : 1u) << 25;
    bool lace = gs.mode & 0x20;
    u64 line = rs_now() / 2168;
    if (lace ? odd_field : line & 1) s |= 1u << 31;
    if (lace && !odd_field) s &= ~(1u << 13);
    return s;
}
void gpu_dma(u32 madr, u32 bcr, u32 chcr) {
    u32 sync = chcr >> 9 & 3, w;
    if (sync == 2) {
        for (int guard = 0; guard < 0x80000; guard++) {
            if (g_ext && madr & 0x800000) {              /* a packet of view.c */
                const u8 *m = g_ext + (madr & 0x7FFFFC);
                memcpy(&w, m, 4);
                for (u32 i = 1; i <= w >> 24; i++) { u32 v; memcpy(&v, m + i * 4, 4); gpu_gp0_tagged(v, g_tag_ext[(madr & 0x7FFFFC) / 4 + i]); }
            } else {
                memcpy(&w, g_ram + (madr & 0x1FFFFC), 4);
                packet = madr & 0x1FFFFC;
                for (u32 n = w >> 24, a = madr + 4; n; n--, a += 4) { u32 v; memcpy(&v, g_ram + (a & 0x1FFFFC), 4); gpu_gp0_tagged(v, g_tag_ram[(a & 0x1FFFFC) >> 2]); }
                packet = 0;
            }
            madr = w & 0xFFFFFF;
            if (madr & 0x800000 && (!g_ext || madr >= 0xFFFFFC)) break;
        }
        return;
    }
    u32 bs = bcr & 0xFFFF, bc = bcr >> 16, n = sync == 1 ? bs * (bc ? bc : 0x10000) : (bs ? bs : 0x10000);
    s32 step = chcr & 2 ? -4 : 4;
    for (; n; n--, madr += (u32)step) {
        if (chcr & 1) { memcpy(&w, g_ram + (madr & 0x1FFFFC), 4); gpu_gp0(w); }
        else { w = gpu_read(); memcpy(g_ram + (madr & 0x1FFFFC), &w, 4); }
    }
}
bool gpu_is_pal(void) { return gs.mode & 8; }
void gpu_vblank(void) { odd_field = !odd_field; }
void gpu_reset(void) {
    memset(&gs, 0, sizeof gs);
    gs.tw_mx = gs.tw_my = 255; gs.mode = 8; gs.disp_off = true; gs.hx0 = 0x260; gs.hx1 = 0x260 + 2560; gs.vy0 = 0x23; gs.vy1 = 0x23 + 256;
    n_fifo = 0; up.active = dn.active = poly_line = false;
}
GpuDisplay gpu_display(void) {
    static const int wd[4] = {256, 320, 512, 640}, dv[4] = {10, 8, 5, 4};
    GpuDisplay d = {.x = gs.disp_x, .y = gs.disp_y, .enabled = !gs.disp_off, .rgb24 = gs.mode & 16, .interlace = (gs.mode & 0x24) == 0x24};
    int hr = gs.mode & 3, div = gs.mode & 0x40 ? 7 : dv[hr];
    int w = ((gs.hx1 - gs.hx0) / div + 2) & ~3, nominal = gs.mode & 0x40 ? 368 : wd[hr];
    d.w = w <= 0 ? nominal : w > nominal ? nominal : w;
    d.h = (gs.vy1 - gs.vy0) * (d.interlace ? 2 : 1);
    if (d.h <= 0) d.h = 240;
    if (d.h > 512) d.h = 512;
    return d;
}
void gpu_screenshot(u32 *o, int *w, int *h) {
    GpuDisplay d = gpu_display();
    *w = d.w; *h = d.h;
    for (int y = 0; y < d.h; y++) for (int x = 0; x < d.w; x++) {
        u32 c = 0xFF000000u;
        const u16 *row = g_vram[(d.y + y) & 511];
        if (d.enabled) {
            if (d.rgb24) {
                int b = d.x * 2 + x * 3;
                const u8 *p = (const u8 *)row;
                c |= (u32)p[b & 2047] << 16 | (u32)p[(b + 1) & 2047] << 8 | p[(b + 2) & 2047];
            } else {
                u16 t = row[(d.x + x) & 1023];
                u32 r = t & 31, g = t >> 5 & 31, b = t >> 10 & 31;
                c |= (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
            }
        }
        *o++ = c;
    }
}
