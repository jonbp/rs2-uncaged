/* GPU: command decoding, VRAM, and the software rasteriser that keeps VRAM exact.
 *
 * Rasterising is a third of all the work there is, and the game hardly ever looks at the
 * result. So everything that changes VRAM goes into a log, and a thread of its own carries
 * it out in that order. Most shapes it only puts aside, because the game clears the picture
 * again before anybody has seen them. Whoever wants to see VRAM calls gpu_sync first.
 * At every vblank the host passes the log on to the hardware renderer (gpu_commit): until
 * then the renderer still has the pictures from before, and can go on showing them. */
#include "gpu.h"
#include "overlay.h"
#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdlib.h>

u16 g_vram[512][1024];
GpuState gs;
static const GpuBackend *hw;

static u32 fifo[16]; static int n_fifo, need_words;
static bool poly_line; static u32 pl_col; static bool pl_have; static GpuVertex pl_prev; static u32 pl_cmd;
static struct { int x, y, w, h, px, py; bool active; } up, dn;     /* CPU->VRAM and VRAM->CPU transfers */
static u16 up_px[1024 * 512];
static u32 read_latch;
static bool odd_field;

void gpu_set_backend(const GpuBackend *b) { hw = b; }

/* ---- vertex records --------------------------------------------------- */
static u32 ftag[16], cur_tag;                            /* tag of each FIFO word */
static u32 packet;                                       /* where the words come from in a drawing list, else 0 */
static bool extra;                                       /* they are not from the game: for the hardware renderer only */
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

/* ---- pixel pipeline, on the thread that owns VRAM -------------------- */
static const GpuState *st;                               /* as it was when the game gave the command */
static const s8 dither[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

#define INLINE static inline __attribute__((always_inline))
INLINE u16 blend(u16 b, u16 f, int mode) {
    int o = 0;
    for (int s = 0; s < 15; s += 5) {
        int x = b >> s & 31, y = f >> s & 31, r;
        switch (mode) { case 0: r = (x + y) >> 1; break; case 1: r = x + y; break; case 2: r = x - y; break; default: r = x + (y >> 2); }
        o |= (r < 0 ? 0 : r > 31 ? 31 : r) << s;
    }
    return (u16)o;
}
INLINE void put(int x, int y, u16 c, bool semi) {
    u16 *d = &g_vram[y & 511][x & 1023];
    if (st->mask_check && *d & 0x8000) return;
    if (semi) c = (u16)(blend(*d, c, st->tp.blend) | (c & 0x8000));
    *d = c | (st->mask_set ? 0x8000 : 0);
}
INLINE u16 texel(int u, int v, int depth) {
    u = (u & st->tw_mx) | st->tw_ox; v = (v & st->tw_my) | st->tw_oy;
    int ty = (st->tp.y + v) & 511;
    switch (depth) {
    case 0: { u16 w = g_vram[ty][(st->tp.x + (u >> 2)) & 1023]; return g_vram[st->clut_y][(st->clut_x + (w >> ((u & 3) * 4) & 15)) & 1023]; }
    case 1: { u16 w = g_vram[ty][(st->tp.x + (u >> 1)) & 1023]; return g_vram[st->clut_y][(st->clut_x + (w >> ((u & 1) * 8) & 255)) & 1023]; }
    default: return g_vram[ty][(st->tp.x + u) & 1023];
    }
}
enum { PLAIN = 3 };                                      /* no texture; else its depth, 0 to 2 */
INLINE void shade(int x, int y, int r, int g, int b, int u, int v, const GpuPrim *p, int depth) {
    u16 c; bool semi = p->semi;
    if (depth != PLAIN) {
        u16 t = texel(u & 255, v & 255, depth);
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
/* Part of a row of a triangle. t: colour and texel in 1/65536 units, d: their change from pixel to pixel. */
INLINE void span_of(const GpuPrim *p, int y, int x0, int x1, const s64 *t, const s64 *d, int depth) {
    s64 r = t[0], g = t[1], b = t[2], u = t[3], v = t[4];
    for (int x = x0; x <= x1; x++, r += d[0], g += d[1], b += d[2], u += d[3], v += d[4])
        shade(x, y, clamp8((int)(r >> 16)), clamp8((int)(g >> 16)), clamp8((int)(b >> 16)), (int)(u >> 16), (int)(v >> 16), p, depth);
}
static void span(const GpuPrim *p, int y, int x0, int x1, const s64 *t, const s64 *d) {
    switch (p->textured ? st->tp.depth : PLAIN) {
    case 0: span_of(p, y, x0, x1, t, d, 0); break;
    case 1: span_of(p, y, x0, x1, t, d, 1); break;
    case PLAIN: span_of(p, y, x0, x1, t, d, PLAIN); break;
    default: span_of(p, y, x0, x1, t, d, 2);
    }
}
/* Narrows x0..x1, counted from where the edge function is w, to where w + d * x >= 0. */
INLINE void inside(int w, int d, int *x0, int *x1) {
    if (d > 0) { if (w < 0) { int x = (-w + d - 1) / d; if (x > *x0) *x0 = x; } }
    else if (w < 0) *x1 = -1;
    else if (d < 0) { int x = w / -d; if (x < *x1) *x1 = x; }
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
    if (minx < st->clip_x0) minx = st->clip_x0;
    if (miny < st->clip_y0) miny = st->clip_y0;
    if (maxx > st->clip_x1) maxx = st->clip_x1;
    if (maxy > st->clip_y1) maxy = st->clip_y1;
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
        int x0 = 0, x1 = maxx - minx;                    /* the edge functions stay below 2^23: no side is longer than 1023 by 511 */
        inside((int)w0r + ba, (int)dx0, &x0, &x1); inside((int)w1r + bb, (int)dx1, &x0, &x1); inside((int)w2r + bc, (int)dx2, &x0, &x1);
        if (x0 <= x1) {
            s64 t[5];
            for (int k = 0; k < 5; k++) t[k] = at[k] + ax[k] * x0;
            span(p, y, minx + x0, minx + x1, t, ax);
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
        if (py < st->clip_y0 || py > st->clip_y1) continue;
        for (int x = 0; x < w; x++) {
            int px = a->x + x;
            if (px < st->clip_x0 || px > st->clip_x1) continue;
            shade(px, py, a->r, a->g, a->b, st->flip_x ? a->u - x : a->u + x, st->flip_y ? a->v - y : a->v + y, p, p->textured ? st->tp.depth : PLAIN);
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
        if (x < st->clip_x0 || x > st->clip_x1 || y < st->clip_y0 || y > st->clip_y1) continue;
        shade(x, y, LERP(r), LERP(g), LERP(b), 0, 0, p, PLAIN);
    }
}

typedef struct {
    enum { C_PRIM, C_SKY, C_FILL, C_COPY, C_UPLOAD } kind;
    const GpuState *s; u64 frame; u32 view;
    GpuTexels t; int sx, sy; u32 rgb, n;                 /* t: the part that changes, and what it holds afterwards; n: texels that arrived, or a vertex record */
    GpuPrim p; const GpuPrim *exact; bool soft, hard;    /* exact: what the hardware renderer draws instead; soft, hard: only the software, hardware renderer draws it */
} Cmd;
static inline u16 *vram_at(const GpuTexels *t, int i, int j) { return &g_vram[(t->y + j) & 511][(t->x + i) & 1023]; }
static void draw(const GpuPrim *p) { if (p->kind == PRIM_POLY) soft_poly(p); else if (p->kind == PRIM_RECT) soft_rect(p); else soft_line(p); }
static void store(u16 *d, u16 c) { if (!(st->mask_check && *d & 0x8000)) *d = c | (st->mask_set ? 0x8000 : 0); }
static void carry_out(const Cmd *c) {
    const GpuTexels *t = &c->t;
    st = c->s;
    switch (c->kind) {
    case C_PRIM: draw(&c->p); break;
    case C_SKY: return;
    case C_FILL: {
        u16 v = gpu_rgb15(c->rgb);
        for (int j = 0; j < t->h; j++) for (int i = 0; i < t->w; i++) *vram_at(t, i, j) = v;
        return;
    }
    case C_COPY: {
        static u16 row[1024];
        for (int j = 0; j < t->h; j++) {
            for (int i = 0; i < t->w; i++) row[i] = g_vram[(c->sy + j) & 511][(c->sx + i) & 1023];
            for (int i = 0; i < t->w; i++) store(vram_at(t, i, j), row[i]);
        }
        break;
    }
    case C_UPLOAD: for (u32 k = 0; k < c->n; k++) store(vram_at(t, (int)k % t->w, (int)k / t->w), t->px[k]); break;
    }
    if (t->px) for (int j = 0; j < t->h; j++) for (int i = 0; i < t->w; i++) t->px[j * t->w + i] = *vram_at(t, i, j);
}

/* ---- shapes that wait, on the same thread ------------------------------ */
/* With a graphics chip at work nobody looks at the pictures in VRAM, and the game clears each of them before it
 * draws it anew. So shapes wait here, and a clear drops those it would have covered. Whatever else has to do with
 * a picture that has shapes waiting, and whoever wants to look at VRAM, has all of them drawn first: draw_late().
 * The game may change a texture meanwhile. That is done at once, and noted here with the texels from before and
 * after, so that shapes from before still get the old ones.
 *
 * A picture is what lies in one half of VRAM, the upper or the lower one. Nothing waits that reads a picture. */
typedef struct { bool shape; u8 half; GpuState s; GpuPrim p; GpuTexels t; } Late;      /* t: a change, with the texels before, then those after */
typedef struct { int x0, y0, x1, y1; } Box;              /* inclusive */
enum { LATE = 32768, LATE_TEXELS = 4 << 20 };
static Late late[LATE]; static u32 late_first, late_end, late_texels;      /* numbered from the start, as commands are; the place is the number % LATE */
static u32 dropped[2];                                   /* by half: the shapes before this number */
static struct { bool any; Box box; u16 cols; } drawn[2]; /* by half: whether shapes wait, and where they draw at most. A column is 64 words wide, one bit each */
static u16 page_cols[2], row_cols[512];                  /* where their textures are, by half; their palettes and all changes noted here, by row */

static u16 columns(int x, int w) { u32 m = 0; for (int c = x >> 6; c <= (x + w - 1) >> 6; c++) m |= 1u << (c & 15); return (u16)m; }
static bool meets(const Box *b, int x, int y, int w, int h) { return x <= b->x1 && x + w > b->x0 && y <= b->y1 && y + h > b->y0; }
static bool in_pictures(int x, int y, int w, int h) { return (drawn[0].any && meets(&drawn[0].box, x, y, w, h)) || (drawn[1].any && meets(&drawn[1].box, x, y, w, h)); }
static bool in_textures(const GpuTexels *t) {
    const u16 cols = columns(t->x, t->w);
    for (int y = t->y; y < t->y + t->h; y++) if ((page_cols[y >> 8] | row_cols[y]) & cols) return true;
    return false;
}
static void swap_texels(const GpuTexels *t, const u16 *px) { for (int j = 0; j < t->h; j++) memcpy(vram_at(t, 0, j), px + j * t->w, (size_t)t->w * sizeof *px); }
static void keep_texels(const GpuTexels *t, u16 *px) { for (int j = 0; j < t->h; j++) memcpy(px + j * t->w, vram_at(t, 0, j), (size_t)t->w * sizeof *px); }
static void forget_first(void) {
    Late *l = &late[late_first++ % LATE];
    if (!l->shape) { late_texels -= (u32)(l->t.w * l->t.h); free(l->t.px); }
}
static void nothing_waits(void) { dropped[0] = dropped[1] = late_end; memset(drawn, 0, sizeof drawn); memset(page_cols, 0, sizeof page_cols); memset(row_cols, 0, sizeof row_cols); }
static void draw_late(void) {
    if (late_first == late_end) return;
    for (u32 i = late_end; i-- != late_first;) { const Late *l = &late[i % LATE]; if (!l->shape) swap_texels(&l->t, l->t.px); }
    for (; late_first != late_end; forget_first()) {
        const Late *l = &late[late_first % LATE];
        if (!l->shape) swap_texels(&l->t, l->t.px + l->t.w * l->t.h);
        else if ((s32)(late_first - dropped[l->half]) >= 0) { st = &l->s; draw(&l->p); }
    }
    nothing_waits();
}
static void drop(int half) {
    drawn[half].any = false; dropped[half] = late_end;
    while (late_first != late_end && (!late[late_first % LATE].shape || (s32)(late_first - dropped[late[late_first % LATE].half]) < 0)) forget_first();
    if (late_first == late_end) nothing_waits();
}
static bool put_aside(const GpuPrim *p, const GpuState *s) {      /* false: it cannot wait */
    const Box clip = {s->clip_x0, s->clip_y0, s->clip_x1, s->clip_y1};
    if (clip.x0 > clip.x1 || clip.y0 > clip.y1) return true;      /* nothing of it can be seen */
    const int half = clip.y0 >> 8, page = s->tp.y >> 8, colours = s->tp.depth == 0 ? 16 : s->tp.depth == 1 ? 256 : 0;
    if (clip.y1 >> 8 != half) return false;
    const u16 pages = p->textured ? columns(s->tp.x, 64 << s->tp.depth) : 0, clut = p->textured && colours ? columns(s->clut_x, colours) : 0;
    for (int again = 0; again < 2; again++) {
        Box b = clip; const Box *o = &drawn[half].box;
        if (drawn[half].any) b = (Box){SDL_min(b.x0, o->x0), SDL_min(b.y0, o->y0), SDL_max(b.x1, o->x1), SDL_max(b.y1, o->y1)};
        const u16 cols = columns(b.x0, b.x1 - b.x0 + 1);
        bool reads = false;                              /* whether a texture, of this or of those that wait, is in a picture */
        if (!drawn[half].any || memcmp(&b, o, sizeof b)) {
            reads = page_cols[half] & cols;
            for (int y = b.y0; y <= b.y1; y++) reads |= (row_cols[y] & cols) != 0;
        }
        for (int k = 0; k < 2; k++) {
            if (k != half && !drawn[k].any) continue;
            const Box *d = k == half ? &b : &drawn[k].box; const u16 there = k == half ? cols : drawn[k].cols;
            reads |= (page == k && pages & there) || (clut & there && s->clut_y >= d->y0 && s->clut_y <= d->y1);
        }
        if (!reads && late_end - late_first < LATE) {
            drawn[half].any = true; drawn[half].box = b; drawn[half].cols = cols;
            page_cols[page] |= pages; row_cols[s->clut_y] |= clut;
            Late *l = &late[late_end++ % LATE];
            l->shape = true; l->half = (u8)half; l->s = *s; l->p = *p;
            return true;
        }
        draw_late();                                     /* then it may fit, unless it reads the very picture that it is drawn into */
    }
    return false;
}
static void take_on(const Cmd *c) {
    const GpuTexels *t = &c->t;
    if (c->hard || c->kind == C_SKY) return;             /* not in VRAM */
    if (c->kind == C_PRIM && !t->px) { if (!put_aside(&c->p, c->s)) { draw_late(); carry_out(c); } return; }
    if (c->kind == C_FILL) for (int k = 0; k < 2; k++) {
        const Box *b = &drawn[k].box;
        if (drawn[k].any && t->x <= b->x0 && t->y <= b->y0 && t->x + t->w > b->x1 && t->y + t->h > b->y1) drop(k);
    }
    if (late_first == late_end) { carry_out(c); return; }
    const u32 n = (u32)(t->w * t->h);
    if (c->kind == C_PRIM || t->x + t->w > 1024 || t->y + t->h > 512 || in_pictures(t->x, t->y, t->w, t->h) ||
        (c->kind == C_COPY && (c->sx + t->w > 1024 || c->sy + t->h > 512 || in_pictures(c->sx, c->sy, t->w, t->h))) || late_end - late_first == LATE || late_texels + n > LATE_TEXELS) {
        draw_late(); carry_out(c);
    } else if (!in_textures(t)) carry_out(c);
    else {
        Late *l = &late[late_end++ % LATE];
        l->shape = false; l->t = *t; late_texels += n;
        if (!(l->t.px = malloc(n * 2 * sizeof(u16)))) rs_fatal("out of memory");
        keep_texels(t, l->t.px); carry_out(c); keep_texels(t, l->t.px + n);
        for (int y = t->y; y < t->y + t->h; y++) row_cols[y] |= columns(t->x, t->w);      /* what changes here again has to be noted too */
    }
}

/* ---- the log --------------------------------------------------------- */
enum { PART = 1024, PARTS = 4096, BLOCK = 1 << 20 };
static Cmd *cmds[PARTS]; static u32 n_cmds;              /* since the last gpu_commit; they never move */
static struct { u8 *p; size_t size; } blocks[PARTS]; static u32 at_block; static size_t in_block;      /* memory they refer to */
static const GpuState *last_state;
/* Commands are numbered from the start of the program: the thread has carried out `finished` of the `posted`. */
static _Atomic u32 posted, finished; static _Atomic bool worker_waits, main_waits;
static u32 first_cmd;                                    /* number of cmds[0][0] */
static SDL_Semaphore *work, *done; static SDL_Thread *worker; static bool listing;

static Cmd *cmd_at(u32 i) { return &cmds[i / PART][i % PART]; }
static void *take(size_t n) {                            /* until the next gpu_commit */
    n = (n + 15) & ~(size_t)15;
    if (blocks[at_block].p && in_block + n > blocks[at_block].size) { at_block++; in_block = 0; }
    if (at_block == PARTS) rs_fatal("too much for one frame");
    if (blocks[at_block].size < n) {
        free(blocks[at_block].p);
        blocks[at_block].size = n > BLOCK ? n : BLOCK;
        if (!(blocks[at_block].p = malloc(blocks[at_block].size))) rs_fatal("out of memory");
    }
    void *p = blocks[at_block].p + in_block;
    in_block += n;
    return p;
}
static int SDLCALL work_off(void *unused) {
    (void)unused;
    for (;;) {
        u32 n = finished;
        if (n != posted) {
            take_on(cmd_at(n - first_cmd));
            finished = n + 1;
            if (main_waits && n + 1 == posted) SDL_SignalSemaphore(done);
            continue;
        }
        worker_waits = true;
        if (n == posted) SDL_WaitSemaphore(work);
        worker_waits = false;
    }
    return 0;
}
static void post(void) {                                 /* the thread may have everything that is in the log */
    u32 n = first_cmd + n_cmds;
    if (n == posted) return;
    if (!worker) {
        work = SDL_CreateSemaphore(0); done = SDL_CreateSemaphore(0);
        worker = work && done ? SDL_CreateThread(work_off, "vram", NULL) : NULL;
        if (!worker) rs_fatal("cannot start a thread: %s", SDL_GetError());
        SDL_DetachThread(worker);
    }
    posted = n;
    if (worker_waits) SDL_SignalSemaphore(work);
}
static void add(const Cmd *c) {
    if (n_cmds == PART * PARTS) rs_fatal("too much for one frame");
    Cmd **part = &cmds[n_cmds / PART];
    if (!*part && !(*part = malloc(PART * sizeof(Cmd)))) rs_fatal("out of memory");
    if (!last_state || memcmp(last_state, &gs, sizeof gs)) last_state = memcpy(take(sizeof gs), &gs, sizeof gs);
    Cmd *o = *part + n_cmds % PART;
    *o = *c; o->s = last_state; o->frame = g_frame; o->view = g_overlay_view;
    n_cmds++;
    if (!listing || n_cmds % 64 == 0) post();
}
static void wait_for_it(void) {                          /* until every command so far is carried out, or its shape put aside */
    post();
    while (finished != posted) {
        main_waits = true;
        if (finished != posted) SDL_WaitSemaphore(done);
        main_waits = false;
    }
}
void gpu_sync(void) { wait_for_it(); draw_late(); }      /* the thread has nothing to do now, so this one can do it */
void gpu_commit(void) {
    wait_for_it();
    if (hw) for (u32 i = 0; i < n_cmds; i++) {
        const Cmd *c = cmd_at(i);
        switch (c->kind) {
        case C_PRIM: if (!c->soft) hw->prim(c->exact ? c->exact : &c->p, c->s, c->t.px ? &c->t : NULL); break;
        case C_SKY: hw->sky(c->n, c->rgb, c->s); break;
        case C_FILL: hw->fill(&c->t, c->rgb, c->s, c->frame, c->view); break;
        case C_COPY: hw->copy(&c->t, c->s); break;
        case C_UPLOAD: if (c->n == (u32)(c->t.w * c->t.h)) hw->upload(&c->t, c->s); break;
        }
    }
    first_cmd += n_cmds; n_cmds = 0; at_block = 0; in_block = 0; last_state = NULL;
}
static u16 *room(int w, int h) { return take((size_t)w * (size_t)h * sizeof(u16)); }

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
    Cmd c = {.kind = C_PRIM, .p = p, .soft = packet && sky_replaces(packet), .hard = extra};
    if (packet && (p.textured ? gs.tp.depth == 2 && shock_exact(packet, &p, &gs) : wipe_exact(packet, &p, &gs))) c.exact = memcpy(take(sizeof p), &p, sizeof p);
    add(&c);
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
    Cmd c = {.kind = C_PRIM, .p = p};
    /* Before a video the game blanks all of video memory with one plain rectangle. No picture is this wide. */
    if (!p.textured && !p.semi && gs.clip_x1 >= 512) {
        int x0 = SDL_max(p.v[0].x, gs.clip_x0), x1 = SDL_min(p.v[3].x, gs.clip_x1 + 1), y0 = SDL_max(p.v[0].y, gs.clip_y0), y1 = SDL_min(p.v[3].y, gs.clip_y1 + 1);
        if (x0 < x1 && y0 < y1) c.t = (GpuTexels){x0, y0, x1 - x0, y1 - y0, room(x1 - x0, y1 - y0)};
    }
    add(&c);
}
static void draw_line(const GpuVertex *a, const GpuVertex *b, u32 cmd) {
    GpuPrim p = {.kind = PRIM_LINE, .n = 2, .semi = cmd & 2, .dither = gs.dither};
    p.v[0] = *a; p.v[1] = *b;
    add(&(Cmd){.kind = C_PRIM, .p = p});
}
/* The game shows a loading screen by sending a whole picture to video memory, and then draws nothing but
 * dots over it. Everything else it shows is drawn anew each time, after a clear, or is a 24-bit movie. */
static u8 pictures;                                      /* which halves of video memory hold such a picture */
bool gpu_loading(void) { return !gs.disp_off && !(gs.mode & 16) && pictures >> (gs.disp_y >> 8 & 1) & 1; }
static void whole_screen(int x, int y, int w, int h, bool picture) {
    if (x || w < 320) return;
    for (int i = 0; i < 2; i++) {
        if (SDL_min(y + h, i * 256 + 256) - SDL_max(y, i * 256) < 200) continue;
        if (picture && !(gs.mode & 16)) pictures |= (u8)(1 << i); else pictures &= (u8)~(1 << i);
    }
}
static void fill(void) {
    int x = fifo[1] & 0x3F0, y = fifo[1] >> 16 & 511, w = ((fifo[2] & 1023) + 15) & ~15, h = fifo[2] >> 16 & 511;
    whole_screen(x, y, w, h, false);
    add(&(Cmd){.kind = C_FILL, .t = {x, y, w, h, NULL}, .rgb = fifo[0] & 0xFFFFFF});
}
static void copy(void) {
    if (fifo[1] == fifo[2] && !gs.mask_set) return;      /* to the same place: the game only wants to wait for the GPU */
    int w = ((fifo[3] - 1) & 1023) + 1, h = (((fifo[3] >> 16) - 1) & 511) + 1;
    add(&(Cmd){.kind = C_COPY, .t = {fifo[2] & 1023, fifo[2] >> 16 & 511, w, h, room(w, h)}, .sx = fifo[1] & 1023, .sy = fifo[1] >> 16 & 511});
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
static void up_end(void) {                               /* all of it has arrived, or the game gave up */
    int n = up.active ? up.py * up.w + up.px : 0;
    up.active = false;
    if (!n) return;
    whole_screen(up.x, up.y, up.w, up.h, true);
    Cmd c = {.kind = C_UPLOAD, .t = {up.x, up.y, up.w, up.h, room(up.w, up.h)}, .n = (u32)n};
    memcpy(c.t.px, up_px, (size_t)n * sizeof(u16));
    add(&c);
}
static void up_word(u32 w) {
    for (int k = 0; k < 2 && up.active; k++, w >>= 16) {
        up_px[up.py * up.w + up.px] = (u16)w;
        if (++up.px == up.w) { up.px = 0; if (++up.py == up.h) up_end(); }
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
        else { dn.x = x; dn.y = y; dn.w = w; dn.h = h; dn.px = dn.py = 0; dn.active = true; }
        return;
    }
    }
    u32 v = fifo[0];
    switch (c) {
    case 0x02: fill(); break;
    case 0x1F: gs.irq = true; irq_raise(IRQ_GPU); break;
    case 0xE1: set_texpage(v); gs.dither = v >> 9 & 1; gs.flip_x = v >> 12 & 1; gs.flip_y = v >> 13 & 1;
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
static void gpu_gp0_tagged(u32 w, u32 tag) { cur_tag = tag; gpu_gp0(w); cur_tag = 0; }
void gpu_gp1(u32 w) {
    switch (w >> 24 & 0x3F) {
    case 0x00: gpu_reset(); break;
    case 0x01: n_fifo = 0; poly_line = false; up_end(); break;
    case 0x02: gs.irq = false; break;
    case 0x03: gs.disp_off = w & 1; break;
    case 0x04: gs.dma_dir = w & 3; break;
    case 0x05: gs.disp_x = w & 1023; gs.disp_y = w >> 10 & 511; trace_flip(gs.disp_x, gs.disp_y); break;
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
    gpu_sync();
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
static void draw_list(u32 madr) {
    u32 w, rec, rgb;
    sky_list();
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
        if ((rec = sky_at(madr & 0xFFFFFC, &rgb))) {
            const GpuState was = gs;
            add(&(Cmd){.kind = C_SKY, .n = rec, .rgb = rgb});
            extra = true; sky_ring(gpu_gp0_tagged); extra = false;
            gs = was;
        }
        madr = w & 0xFFFFFF;
        if (madr & 0x800000 && (!g_ext || madr >= 0xFFFFFC)) break;
    }
}
void gpu_dma(u32 madr, u32 bcr, u32 chcr) {
    u32 sync = chcr >> 9 & 3, w;
    if (sync == 2) {
        listing = true; draw_list(madr); listing = false;
        post();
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
    up_end();
    memset(&gs, 0, sizeof gs);
    gs.tw_mx = gs.tw_my = 255; gs.mode = 8; gs.disp_off = true; gs.hx0 = 0x260; gs.hx1 = 0x260 + 2560; gs.vy0 = 0x23; gs.vy1 = 0x23 + 256;
    n_fifo = 0; dn.active = poly_line = false; pictures = 0;
}
GpuDisplay gpu_display(const GpuState *s) {
    static const int wd[4] = {256, 320, 512, 640}, dv[4] = {10, 8, 5, 4};
    GpuDisplay d = {.x = s->disp_x, .y = s->disp_y, .enabled = !s->disp_off, .rgb24 = s->mode & 16, .interlace = (s->mode & 0x24) == 0x24};
    int hr = s->mode & 3, div = s->mode & 0x40 ? 7 : dv[hr];
    int w = ((s->hx1 - s->hx0) / div + 2) & ~3, nominal = s->mode & 0x40 ? 368 : wd[hr];
    d.w = w <= 0 ? nominal : w > nominal ? nominal : w;
    d.h = (s->vy1 - s->vy0) * (d.interlace ? 2 : 1);
    if (d.h <= 0) d.h = 240;
    if (d.h > 512) d.h = 512;
    return d;
}
void gpu_screenshot(u32 *o, int *w, int *h) {
    GpuDisplay d = gpu_display(&gs);
    gpu_sync();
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
