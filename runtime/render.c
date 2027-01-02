/* Vulkan renderer. Primitives are queued as the guest issues them and drawn at
 * output resolution into one target per PS1 framebuffer. The software renderer
 * keeps g_vram exact at the same time, so textures always sample correct data.
 *
 * The queue only changes at a vblank (gpu_commit, render_vblank). In between, while the
 * game is already working on what comes next, render_frame can be called at any time.
 *
 * In-between frames: the queue is split into Frames at each full-screen clear.
 * The game hands a frame to the GPU two vblanks before showing it, so while one
 * frame is on screen the next is already known. Vertices keep a link to the GTE
 * record they came from, and each object's transform is matched to its transform
 * in the next frame (match_frames). The frame on screen is then redrawn with
 * everything moved towards where it will be. Moving forward from the older frame,
 * rather than back from the newer one, means scenery that is leaving the view is
 * still there to draw, and nothing appears earlier or later than it did on a PS1.
 * The menus are made of flat shapes, which have no records: see pair_flats. */
#include <math.h>
#include <stddef.h>
#include "render.h"
#include "cells.h"
#include "overlay.h"
#include "vectors.h"
#include "textures.h"
#include <stdlib.h>

static const uint32_t prim_vert_spv[] =
#include "prim.vert.h"
;
static const uint32_t prim_frag_spv[] =
#include "prim.frag.h"
;
static const uint32_t solid_frag_spv[] =
#include "solid.frag.h"
;
static const uint32_t again_frag_spv[] =
#include "again.frag.h"
;
static const uint32_t blit_vert_spv[] =
#include "blit.vert.h"
;
static const uint32_t blit_frag_spv[] =
#include "blit.frag.h"
;

typedef struct { float x, y, w; u8 col[4]; float u, v; u32 tex, win; u8 lim[4]; } Vtx;
enum { OP_DRAW, OP_VRAM, OP_BLIT, OP_CLEAR };
enum { PASS_ADD, PASS_SUB, PASS_AGAIN };                 /* Op.sub; again: solid, on a picture that is not drawn afresh (again.frag) */
typedef struct { u8 kind, surf, sub, screen, atlas; int x, y, w, h; u32 first, count, rgb; int clip[4], to[4]; float now[4]; u32 calls, n_calls, to_op; } Op;      /* calls: of the batch that begins with this, which ends before op to_op; clip: the part of the picture it may change, here, in the next frame and at the moment */

/* Where a queued vertex gets its position from. */
enum { V_FIXED, V_3D, V_POINT };                       /* as given; 3D vertex, maybe offset by some pixels; same, in a polygon that is partly unknown */
typedef struct { u32 rec; float dx, dy, ox, oy; u8 mode, col[3]; } VSrc;    /* in a Flat: dx, dy and col as given, ox, oy where it is at the start of this frame */
typedef struct { u32 at; bool flat; VSrc a, b; } Line;
typedef struct { u64 look; u32 at, n, to; bool plain; } Flat;     /* a flat shape of a menu: all about it but place and colour; its vertices, those in the next frame + 1; without a texture */
typedef struct { u32 id, key, a, b, stroke, spot, obj, from; int g; bool glass; s16 v[3]; float e[3], p0[3], p1[3], hx, hy, z; } FRec;    /* a, b: it belongs on the line between these; stroke, spot, obj, from: see ProvRec; glass: part of something see-through; e: v before the game rounded it; view space: in this frame, in the next */
typedef struct {
    u32 id; ProvGroup m;
    int same;                                            /* first group of the frame with this very transform */
    int next, anchor;                                    /* same object in the next frame; the object it is carried by */
    u32 n; bool spin, sure, moves;
    float h, ox, oy, mr[9], mt[3];                       /* mr, mt: how it moves the space around it, if moves */
} FGroup;
typedef struct {
    Op *o; u32 no, cap_o; Vtx *v; VSrc *s; u32 nv, cap_v, cap_s; Line *l; u32 nl, cap_l; Flat *q; u32 nq, cap_q;
    u16 *px; u32 npx, cap_px;                          /* texel data of queued VRAM updates */
    FRec *r; u32 nr, cap_r; FGroup *g; u32 ng, cap_g;
    u32 rmap[PROV_RECS], gmap[PROV_GROUPS];            /* record / group id -> index + 1 */
    u32 *head, *next, cap_h, cap_n, hmask;             /* records by key */
    u32 done_o, indexed, matched_nr, paired_nq; u64 vb; int surf; u32 view;
    bool cleared, cut;
    float lens0, lens, near_z;                         /* projection distance of the main view, now and next */
    u32 n_3d, n_point, n_fixed;
    u32 copies, misfits;                                 /* objects matched by position; those that ended up over 40 units off */
    struct { Wipe w; float at, to; u32 first; bool whole; } wipe[2]; u32 nw;     /* see wipe.c: how far it is in this frame and in the next, its vertices, whether it may use the wide margins */
} Frame;
static Frame frames[2], *cur = &frames[0], *prv = &frames[1];

RenderConfig g_render = {.width = 1280, .height = 960, .msaa = 4, .filter = 2, .precise = true, .vsync = true, .prompt = true, .smooth = true};
static SDL_Window *window;
static SDL_GPUDevice *dev;
static SDL_GPUGraphicsPipeline *p_solid, *p_holes, *p_add, *p_sub, *p_again, *p_blit, *p_show[2], *p_over[2];      /* the last two: for t_out, for the window */
static SDL_GPUTexture *t_vram, *t_ms[2], *t_surf[2], *t_depth, *t_copy, *t_out;
static SDL_GPUSampler *s_near, *s_lin, *s_vec, *s_tex;
static SDL_GPUBuffer *vbuf, *ibuf; static SDL_GPUTransferBuffer *tbuf, *tindex, *tvram, *tread;
static u32 vbuf_cap, ibuf_cap; static int out_w, out_h;
static int fb_w = 320;
static bool have_frame;
static GpuDisplay disp; static u32 disp_mode;            /* what the game shows, as of the last vblank */
u16 g_texels[512][1024];
static const SDL_GPUTextureFormat FMT = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, DEPTH = SDL_GPU_TEXTUREFORMAT_D16_UNORM;

static float shape(int w, int h) { return SDL_max(g_render.aspect > 0 ? g_render.aspect : (float)w / (float)h, 4.f / 3); }      /* of the picture in a window of this size; never narrower than a PlayStation's */
static float out_aspect(void) { return shape(g_render.width, g_render.height); }
static float view_w(void) { return (float)fb_w * out_aspect() * 0.75f; }
/* The largest picture of that shape in the window. What is left of the window stays black. */
static void fit(int w, int h, int *pw, int *ph) {
    const float a = (float)w / (float)h, want = shape(w, h);
    *pw = a > want ? SDL_max((int)((float)h * want + .5f), 1) : w;
    *ph = a < want ? SDL_max((int)((float)w / want + .5f), 1) : h;
}
/* The size to draw it in. show() makes it as large as it has to be. */
static void drawn(int *w, int *h) {
    fit(g_render.width, g_render.height, w, h);
    if (!g_render.lines || !window || !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN)) return;
    const float k = (float)g_render.lines / (float)g_render.height;
    *w = SDL_max((int)((float)*w * k + .5f), 1); *h = SDL_max((int)((float)*h * k + .5f), 1);
}
static float render_wide_margin(void) { return dev ? (view_w() - (float)fb_w) / 2 : 0; }      /* extra framebuffer pixels on each side */

/* ---- queue ----------------------------------------------------------- */
static void *grow(void *p, u32 *cap, u32 need, size_t sz) {
    if (need <= *cap) return p;
    u32 c = *cap ? *cap : 4096;
    while (c < need) c *= 2;
    p = realloc(p, c * sz);
    if (!p) rs_fatal("out of memory");
    *cap = c;
    return p;
}
static Op *push_op(int kind) { cur->o = grow(cur->o, &cur->cap_o, cur->no + 1, sizeof(Op)); Op *o = &cur->o[cur->no++]; memset(o, 0, sizeof *o); o->kind = (u8)kind; return o; }
/* Whether something that starts at the left edge and ends before x1 is as wide as the picture. With two players each half stops two pixels short. */
static bool whole_width(int x1) { return x1 >= fb_w || (x1 >= fb_w - 2 && render_wide_margin() > 0); }
/* Framebuffer index for a VRAM row, or -1 when x lies outside both. */
static int surface_at(int x, int y) { return x < fb_w ? (y & 511) >> 8 : -1; }

/* Shields and shock waves bend the picture in one of the framebuffers. Vertex colours
 * and blending are as usual, but the texels come from what was drawn, not from VRAM.
 * TEX_WHOLE, only with TEX_CELL or TEX_TILE: the texture has no holes. */
enum { TEX_WHOLE = 1, TEX_SCREEN = 1 << 12, TEX_BLUR = 1 << 13, TEX_VECTOR = 1 << 14, TEX_EXACT = 1 << 15, TEX_TILE = 1 << 28, TEX_CELL = TEX_VECTOR | TEX_BLUR, OP_BLUR = 4 };
/* Rainy tracks lay a half see-through copy of the last picture over each new one. With frames
 * in between, that is the last picture shown (t_hist), and it fades by the time since then,
 * so the trails are as long as in the original and do not flicker. */
static SDL_GPUTexture *t_hist; static double hist_at = -1e9, now_at; static float now_span = 1; static bool now_live;
enum { FIRST_ARRAY = 2 };
static u8 atlas_slot;                                    /* what the next vertices use: one of the two sets of drawings (vectors.c) or, from FIRST_ARRAY, an array of textures (textures.c) */
static void draw_op(const GpuState *s, int sub, int screen, u32 first, u32 n) {
    int sf = surface_at(s->clip_x0, s->clip_y0), c[4] = {s->clip_x0, s->clip_y0, s->clip_x1 + 1, s->clip_y1 + 1};
    if (sf < 0) { cur->nv = first; return; }
    Op *o = cur->no > cur->done_o ? &cur->o[cur->no - 1] : NULL;
    if (o && o->kind == OP_DRAW && o->surf == sf && o->sub == sub && o->screen == screen && o->atlas == atlas_slot && o->first + o->count == first && !memcmp(o->clip, c, sizeof c)) { o->count += n; return; }
    o = push_op(OP_DRAW);
    o->surf = (u8)sf; o->sub = (u8)sub; o->screen = (u8)screen; o->atlas = atlas_slot; o->first = first; o->count = n; memcpy(o->clip, c, sizeof c); memcpy(o->to, c, sizeof c);
}
static u32 frame_rec(u32 id) {
    u32 k = cur->rmap[id % PROV_RECS];
    if (k && k <= cur->nr && cur->r[k - 1].id == id) return k;
    const ProvRec *r = prov_rec(id);
    const ProvGroup *g = r ? prov_group(r->grp) : NULL;
    if (!g) return 0;
    u32 gi = cur->gmap[g->id % PROV_GROUPS];
    if (!gi || gi > cur->ng || cur->g[gi - 1].id != g->id) {
        cur->g = grow(cur->g, &cur->cap_g, cur->ng + 1, sizeof(FGroup));
        cur->g[cur->ng++] = (FGroup){.id = g->id, .m = *g, .next = -1};
        gi = cur->gmap[g->id % PROV_GROUPS] = cur->ng;
    }
    cur->r = grow(cur->r, &cur->cap_r, cur->nr + 1, sizeof(FRec));
    cur->r[cur->nr++] = (FRec){.id = id, .key = r->key, .stroke = r->stroke, .spot = r->spot, .obj = r->obj, .from = r->from, .g = (int)gi - 1, .v = {r->v[0], r->v[1], r->v[2]}, .e = {r->v[0], r->v[1], r->v[2]}};
    cur->g[gi - 1].n++;
    return cur->rmap[id % PROV_RECS] = cur->nr;
}
/* Where a detailed piece of track meets a plainer one, the game moves every other corner
 * of the detailed edge to the middle of its neighbours, in whole pixels. The three were
 * projected one after another, and the result carries the tag of the first. Returns the
 * corner itself; close_gaps then puts it on the line between the other two. */
static u32 stitched(const GpuVertex *g) {
    const ProvRec *a = prov_rec(g->rec), *r = prov_rec(g->rec + 1), *b = prov_rec(g->rec + 2);
    if (!r || !a || !b || a->grp != r->grp || b->grp != r->grp || a->key >> 31) return 0;
    int x = 2 * g->dx + (s16)a->sxy - (s16)b->sxy, y = 2 * g->dy + (s16)(a->sxy >> 16) - (s16)(b->sxy >> 16);
    if (x < -4 || x > 4 || y < -4 || y > 4) return 0;
    u32 k = frame_rec(g->rec + 1), ka = frame_rec(g->rec), kb = frame_rec(g->rec + 2);
    if (!k || !ka || !kb) return 0;
    cur->r[k - 1].a = ka; cur->r[k - 1].b = kb;
    return k;
}
static void add_vertex(const Vtx *v, const VSrc *s) {
    cur->v = grow(cur->v, &cur->cap_v, cur->nv + 1, sizeof(Vtx));
    cur->s = grow(cur->s, &cur->cap_s, cur->nv + 1, sizeof(VSrc));
    cur->v[cur->nv] = *v; cur->s[cur->nv++] = *s;
}
static bool too_big(const GpuVertex *a, const GpuVertex *b) { return abs(a->x - b->x) > 1023 || abs(a->y - b->y) > 511; }
static void q_vram(const u16 *px, int row, int x, int y, int w, int h);
static void add_triangles(const GpuPrim *p, const Vtx *v, const VSrc *src, bool any_size) {
    static const u8 k[6] = {0, 1, 2, 1, 3, 2};
    for (int t = 0; t < p->n - 2; t++) {
        const u8 *q = k + t * 3; const GpuVertex *a = &p->v[q[0]], *b = &p->v[q[1]], *e = &p->v[q[2]];
        /* The PlayStation skips triangles this big. Solid shapes at exact positions need no such limit: without them there are holes beside the car. */
        if (!any_size && (too_big(a, b) || too_big(b, e) || too_big(e, a))) continue;
        for (int i = 0; i < 3; i++) add_vertex(&v[q[i]], &src[q[i]]);
    }
}
/* Points a vertex at a drawing. u, v: texels; lim: the texels it may show, first and last. */
static void use_drawing(Vtx *v, const VecPart *d, u32 tex, const u8 lim[4]) {
    v->u = d->x + v->u * d->sx; v->v = d->y + v->v * d->sy;
    /* whole atlas pixels inside the box only: one that straddles its edge shows some of the picture next to it */
    u32 x0 = (u32)ceilf(d->x + (float)lim[0] * d->sx - .02f), y0 = (u32)ceilf(d->y + (float)lim[1] * d->sy - .02f);
    u32 x1 = (u32)(d->x + (float)(lim[2] + 1) * d->sx + .02f), y1 = (u32)(d->y + (float)(lim[3] + 1) * d->sy + .02f);
    v->tex = (tex & 0xFFFu) | 1u << 7 | TEX_VECTOR | (u32)d->layer << 16; v->win = x0 | y0 << 16;
    v->lim[0] = (u8)x1; v->lim[1] = (u8)(x1 >> 8); v->lim[2] = (u8)y1; v->lim[3] = (u8)(y1 >> 8);
}
static void q_wipe(const GpuPrim *p, const GpuState *s, int sf) {      /* place_wipe gives it its shape */
    if (!p->n || cur->nw == SDL_arraysize(cur->wipe)) return;
    const float at = (float)p->row0;
    cur->wipe[cur->nw].w = (Wipe){p->n, (float)p->v[0].x, (float)(p->v[0].y - sf * 256)};
    cur->wipe[cur->nw].at = cur->wipe[cur->nw].to = at; cur->wipe[cur->nw].first = cur->nv;
    cur->wipe[cur->nw++].whole = s->clip_x0 <= 0 && whole_width(s->clip_x1 + 1);
    const u32 first = cur->nv;
    for (int i = 0; i < WIPE_VERTICES; i++) add_vertex(&(Vtx){.w = 1, .col = {0, 0, 0, 255}}, &(VSrc){0});
    draw_op(s, 0, 0, first, WIPE_VERTICES);
}
/* Whether it is drawn on the picture that is on the screen. The game does that while it is paused, again and again; a new picture it draws out of sight. */
static bool on_show(const GpuState *s) { return !cur->cleared && (gpu_display(s).y >> 8 & 1) == surface_at(s->clip_x0, s->clip_y0); }
static void q_shape(const GpuPrim *p, const GpuState *s) {
    Vtx v[4];
    int sf = surface_at(s->clip_x0, s->clip_y0);
    if (sf < 0) return;
    if (p->kind == PRIM_WIPE) { q_wipe(p, s, sf); return; }
    float oy = (float)(sf * 256);
    u32 tex = (u32)(s->tp.x / 64) | (u32)(s->tp.y / 256) << 4 | (u32)s->tp.depth << 5 | (u32)p->textured << 7 | (u32)p->raw << 8 |
              (u32)p->semi << 9 | (u32)s->tp.blend << 10 | (u32)(s->clut_x / 16) << 16 | (u32)s->clut_y << 22;
    u32 win = (u32)s->tw_mx | (u32)s->tw_my << 8 | (u32)s->tw_ox << 16 | (u32)s->tw_oy << 24;
    int u0 = 255, v0 = 255, u1 = 0, v1 = 0, xmin = 9999, xmax = -9999, ymin = 9999, ymax = -9999;
    VSrc src[4];
    bool persp = g_render.precise && p->kind != PRIM_LINE;
    u32 known = 0; bool offset = false;
    bool solid = false;                                 /* corners are different points, unlike a sprite's */
    if (p->kind == PRIM_POLY) {
        int points = 0;
        for (int i = 0; i < p->n; i++) { bool again = !p->v[i].rec; for (int j = 0; j < i; j++) again |= p->v[j].rec == p->v[i].rec; points += !again; }
        solid = points >= 3;
    }
    for (int i = 0; i < p->n; i++) {
        const GpuVertex *g = &p->v[i];
        if (g->u < u0) u0 = g->u;
        if (g->u > u1) u1 = g->u;
        if (g->v < v0) v0 = g->v;
        if (g->v > v1) v1 = g->v;
        if (g->x < xmin) xmin = g->x;
        if (g->x > xmax) xmax = g->x;
        if (g->y < ymin) ymin = g->y;
        if (g->y > ymax) ymax = g->y;
        src[i] = (VSrc){g_render.precise && g->rec ? frame_rec(g->rec) : 0, g->dx, g->dy, g->ox, (float)g->oy - oy, V_POINT, {0}};
        if (solid && src[i].rec && (g->dx || g->dy)) {
            u32 k = stitched(g);
            if (k) src[i].rec = k;
            /* Corners of split polygons are pushed out to hide seams and holes, by a pixel or, very close, by 210. Exact ones need neither. */
            if (k || prov_rec(g->rec)->key >> 31 || (abs(g->dx) <= 1 && abs(g->dy) <= 1)) src[i].dx = src[i].dy = 0;
        }
        if (!src[i].rec) src[i].mode = V_FIXED; else { known++; cur->r[src[i].rec - 1].glass |= p->semi; }
        if (!src[i].rec) persp = false;
        else if (src[i].dx != 0 || src[i].dy != 0) offset = true;
    }
    int screen = p->textured && s->tp.depth == 2 && (p->exact || s->tp.x + u0 < fb_w) ? 1 + (s->tp.y >> 8) : 0;
    if (screen) { tex |= TEX_SCREEN; persp = false; }     /* its texture is flat on the screen, whatever its shape */
    if (p->exact) tex |= TEX_EXACT;                       /* it may show the wide margins */
    bool blur = screen == 2 - sf && p->kind == PRIM_RECT && p->semi && s->tp.blend == 0 && xmax - xmin >= 64 && s->tp.x + u0 == xmin && v0 == ymin - sf * 256;
    if (blur) { tex |= TEX_BLUR; screen |= OP_BLUR; }
    /* A flat overlay across the whole picture (fades, flashes, backdrops) also covers the wide margins. */
    if (persp) for (int i = 0; i < p->n; i++) src[i].mode = V_3D;
    if (persp && !offset) cur->n_3d++; else if (known) cur->n_point++; else cur->n_fixed++;
    bool cover = !p->exact && xmin <= 0 && whole_width(xmax) && !persp && p->kind != PRIM_LINE && (!p->textured || ymax - ymin >= 128);
    if (cover && known) for (int i = 0; i < p->n; i++) src[i].mode = V_FIXED;    /* its height follows the horizon, its width does not */
    float m = render_wide_margin();
    for (int i = 0; i < p->n; i++) {
        const GpuVertex *g = &p->v[i];
        v[i] = (Vtx){(float)g->x, (float)g->y - oy, 1.f, {g->r, g->g, g->b, 255}, g->u, g->v, tex, win, {0, 0, 255, 255}};
        if (cover) { if (g->x <= 0) v[i].x -= m; else if (whole_width(g->x)) v[i].x += m + (float)(g->x < fb_w ? fb_w - g->x : 0); }
        if (p->kind == PRIM_RECT) {
            if (blur && g->x <= 0) { v[i].x -= m; v[i].u -= m; }        /* over the wide margins too */
            if (blur && whole_width(g->x)) { v[i].x += m; v[i].u += m; }
            if (s->flip_x) v[i].u += 1;
            if (s->flip_y) v[i].v += 1;
        }
    }
    if (p->textured) {
        /* keep filtering inside the texels this primitive covers */
        if (p->kind == PRIM_RECT) { u1--; v1--; if (s->flip_x) { u0++; u1++; } if (s->flip_y) { v0++; v1++; } }
        u8 L[4] = {(u8)(u0 < 0 ? 0 : u0), (u8)(v0 < 0 ? 0 : v0), (u8)(u1 < u0 ? u0 : u1 > 255 ? 255 : u1), (u8)(v1 < v0 ? v0 : v1 > 255 ? 255 : v1)};
        if (p->exact) { L[1] = (u8)p->row0; L[3] = (u8)(p->row1 > 255 ? 255 : p->row1); }
        for (int i = 0; i < p->n; i++) memcpy(v[i].lim, L, 4);
    }
    VecPart part[2]; u8 lim[4]; memcpy(lim, v[0].lim, sizeof lim);
    int parts = p->textured && !screen ? vectors_use(s, lim[0], lim[1], lim[2], lim[3], part) : 0;
    bool last_u = true, last_v = true;                  /* polygons name the last texel, not the one after */
    if (!parts && p->textured && !screen && p->kind == PRIM_POLY && !solid) {   /* some flipped ones do name the one after: they are exactly that big on the screen */
        bool u = u1 > u0 && xmax - xmin == u1 - u0, w = v1 > v0 && ymax - ymin == v1 - v0;
        if (u || w) { lim[2] = (u8)(lim[2] - u); lim[3] = (u8)(lim[3] - w); parts = vectors_use(s, lim[0], lim[1], lim[2], lim[3], part); last_u = !u; last_v = !w; }
    }
    if (parts) {
        for (int k = 0; k < parts; k++) {
            Vtx d[4]; memcpy(d, v, sizeof d);
            bool only = parts == 1 && !part[k].glass && !part[k].solid, glass = p->semi && (part[k].glass || only);      /* unless the drawing says which parts are, all of it is see-through when the game says so */
            for (int i = 0; i < p->n; i++) {
                if (p->kind == PRIM_POLY) { d[i].u += last_u && p->v[i].u == u1 && u1 > u0; d[i].v += last_v && p->v[i].v == v1 && v1 > v0; }
                use_drawing(&d[i], &part[k], (tex & ~(1u << 9)) | (u32)glass << 9, lim);
            }
            u32 at = cur->nv;
            add_triangles(p, d, src, persp && solid);
            atlas_slot = part[k].slot;
            if (cur->nv > at) draw_op(s, glass ? s->tp.blend == 2 ? PASS_SUB : PASS_ADD : on_show(s) ? PASS_AGAIN : PASS_ADD, screen, at, cur->nv - at);
            atlas_slot = 0;
        }
        return;
    }
    TexPart hd;
    if (p->textured && !screen && !p->exact && textures_use(s, v[0].lim[0], v[0].lim[1], v[0].lim[2], v[0].lim[3], p->kind == PRIM_POLY, &hd)) {
        const bool glass = p->semi && hd.glass;
        for (int i = 0; i < p->n; i++) {
            v[i].u = (v[i].u - hd.x) * hd.sx; v[i].v = (v[i].v - hd.y) * hd.sy;
            v[i].tex = (tex & 0xD80u) | (u32)glass << 9 | 1u << 7 | TEX_VECTOR | TEX_TILE | (hd.whole ? TEX_WHOLE : 0) | (u32)hd.layer << 16;
        }
        const u32 at = cur->nv;
        add_triangles(p, v, src, persp && solid);
        atlas_slot = (u8)(FIRST_ARRAY + hd.array);
        if (cur->nv > at) draw_op(s, glass && s->tp.blend == 2 ? PASS_SUB : PASS_ADD, screen, at, cur->nv - at);
        atlas_slot = 0;
        return;
    }
    bool sub = p->semi && s->tp.blend == 2, solid_too = true;       /* the subtracted texels have a pass of their own */
    CellPart cell;
    if (p->textured && !screen && g_render.filter && cells_use(s, v[0].lim, &cell) && !(p->semi && cell.mixed)) {
        if (!cell.semi) sub = false; else solid_too = !sub;
        const int x = cell.x - v[0].lim[0], y = cell.y - v[0].lim[1], x1 = x + v[0].lim[2] + 1, y1 = y + v[0].lim[3] + 1;
        for (int i = 0; i < p->n; i++) {
            v[i].u += (float)x; v[i].v += (float)y;
            v[i].tex = (tex & (cell.semi ? 0xF80u : 0xD80u)) | TEX_CELL | (cell.holes ? 0 : TEX_WHOLE); v[i].win = (u32)cell.x | (u32)cell.y << 16;
            v[i].lim[0] = (u8)x1; v[i].lim[1] = (u8)(x1 >> 8); v[i].lim[2] = (u8)y1; v[i].lim[3] = (u8)(y1 >> 8);
        }
    }
    u32 first = cur->nv;
    if (p->kind == PRIM_LINE) {                         /* one-pixel-wide quad, placed by place_line */
        if (too_big(&p->v[0], &p->v[1])) return;
        cur->l = grow(cur->l, &cur->cap_l, cur->nl + 1, sizeof(Line));
        cur->l[cur->nl++] = (Line){first, false, src[0], src[1]};
        VSrc none = {0};
        static const u8 k[6] = {0, 0, 1, 0, 1, 1};
        for (int i = 0; i < 6; i++) { VSrc e = none; e.dx = v[k[i]].x; e.dy = v[k[i]].y; add_vertex(&v[k[i]], &e); }
    } else add_triangles(p, v, src, (persp && solid) || p->exact);
    u32 n = cur->nv - first;
    if (!n) return;
    if (sub && p->textured && solid_too) {                           /* opaque texels first, then the subtractive ones */
        draw_op(s, 0, screen, first, n);
        u32 f2 = cur->nv;
        for (u32 i = 0; i < n; i++) { Vtx a = cur->v[first + i]; VSrc b = cur->s[first + i]; add_vertex(&a, &b); }
        draw_op(s, 1, screen, f2, n);
    } else draw_op(s, sub, screen, first, n);
}
/* All that is above the horizon, as four triangles from there to the point overhead. They are so far away that moving does not change them. */
static void q_sky(u32 rec, u32 rgb, const GpuState *s) {
    static const float corner[5][3] = {{1, 0, 1}, {1, 0, -1}, {-1, 0, -1}, {-1, 0, 1}, {0, -1, 0}};
    const float FAR_AWAY = 1e6f;
    const int sf = surface_at(s->clip_x0, s->clip_y0);
    const u32 camera = sf < 0 ? 0 : frame_rec(rec);
    if (!camera) return;
    const u32 at = cur->nr, first = cur->nv;
    cur->r = grow(cur->r, &cur->cap_r, at + 5, sizeof(FRec));
    for (u32 i = 0; i < 5; i++) {
        FRec *r = &cur->r[cur->nr++];
        *r = cur->r[camera - 1];
        r->id = 0; r->key = 0xC0000000u | (u32)s->clip_y0 << 8 | i;             /* the same in every frame, but not for both players */
        for (int k = 0; k < 3; k++) r->e[k] = (float)r->v[k] + corner[i][k] * FAR_AWAY;
    }
    const Vtx v = {.col = {(u8)rgb, (u8)(rgb >> 8), (u8)(rgb >> 16), 255}};
    for (u32 i = 0; i < 4; i++) for (u32 k = 0; k < 3; k++) add_vertex(&v, &(VSrc){.rec = at + 1 + (k == 2 ? 4 : (i + k) % 4), .ox = (float)s->off_x, .oy = (float)(s->off_y - sf * 256), .mode = V_3D});
    draw_op(s, 0, 0, first, 12);
}
static u64 mix(u64 h, u32 v) { return (h ^ v) * 0x100000001B3ull; }
static void q_prim(const GpuPrim *p, const GpuState *s, const GpuTexels *wiped) {
    if (wiped) q_vram(wiped->px, wiped->w, wiped->x, wiped->y, wiped->w, wiped->h);
    const u32 at = cur->nv, lines = cur->nl;
    q_shape(p, s);
    const u32 n = cur->nv - at;
    if (fb_w == 320 || !n || s->clip_x1 < s->clip_x0 || s->clip_y1 < s->clip_y0) return;      /* races have their own way; a closed box still has its text, all of it cut off */
    for (u32 i = at; i < cur->nv; i++) if (cur->s[i].mode != V_FIXED) return;
    if (cur->nl > lines) { if (cur->l[lines].a.rec || cur->l[lines].b.rec) return; cur->l[lines].flat = true; }
    u64 h = mix(mix(0xCBF29CE484222325ull, n), (u32)p->kind | (u32)p->semi << 2 | (u32)p->textured << 3 | (u32)p->raw << 4 | (u32)s->tp.blend << 5);
    if (p->textured) {
        h = mix(mix(h, (u32)(s->tp.x | s->tp.y << 10 | s->tp.depth << 20)), (u32)(s->clut_x | s->clut_y << 10));
        for (int i = 0; i < p->n; i++) h = mix(h, (u32)(u16)p->v[i].u | (u32)(u16)p->v[i].v << 16);
    }
    cur->q = grow(cur->q, &cur->cap_q, cur->nq + 1, sizeof(Flat));
    cur->q[cur->nq++] = (Flat){h, at, n, 0, !p->textured};
    for (u32 i = at; i < cur->nv; i++) { VSrc *q = &cur->s[i]; const Vtx *v = &cur->v[i]; q->dx = q->ox = v->x; q->dy = q->oy = v->y; memcpy(q->col, v->col, 3); }
}
static void q_vram(const u16 *px, int row, int x, int y, int w, int h) {      /* px: rows of texels, row apart */
    if (x + w > 1024) { q_vram(px, row, x, y, 1024 - x, h); q_vram(px + 1024 - x, row, 0, y, x + w - 1024, h); return; }
    if (y + h > 512) { q_vram(px, row, x, y, w, 512 - y); q_vram(px + (512 - y) * row, row, x, 0, w, y + h - 512); return; }
    vectors_touched(x, y, w, h); cells_touched(x, y, w, h); textures_touched(x, y, w, h);
    Op *o = push_op(OP_VRAM);
    o->x = x; o->y = y; o->w = w; o->h = h; o->first = cur->npx;
    cur->px = grow(cur->px, &cur->cap_px, cur->npx + (u32)(w * h), sizeof(u16));
    for (int j = 0; j < h; j++) {
        memcpy(cur->px + cur->npx + j * w, px + j * row, (size_t)w * 2);
        memcpy(&g_texels[y + j][x], px + j * row, (size_t)w * 2);
    }
    cur->npx += (u32)(w * h);
}
static void q_upload(const GpuTexels *t, const GpuState *s) {
    const int x = t->x, y = t->y, w = t->w, h = t->h;
    bool wrap = x + w > 1024 || y + h > 512;
    q_vram(t->px, w, x, y, w, h);
    if (x == 0 && w > fb_w && w <= 512) fb_w = 512;     /* the loading screen after a race arrives while the race's narrower mode is still on */
    if (wrap || x >= fb_w || s->mode & 16) return;
    if (h == 1) return;                                 /* a palette, kept in the row below the picture */
    for (int i = 0; i < 2; i++) {
        int y0 = y > i * 256 ? y : i * 256, y1 = y + h < i * 256 + 256 ? y + h : i * 256 + 256;
        if (y0 >= y1) continue;
        Op *o = push_op(OP_BLIT);
        o->surf = (u8)i; o->x = x; o->y = y0; o->w = x + w > fb_w ? fb_w - x : w; o->h = y1 - y0;
    }
    VecPart part[2]; int parts = y >> 8 == (y + h - 1) >> 8 && x + w <= fb_w ? vectors_screen(x, y, w, h, part) : 0;
    for (int k = 0; k < parts; k++) {                   /* a drawing over (parts of) the picture */
        const u32 first = cur->nv; const VSrc none = {0};
        for (int i = 0; i < 6; i++) {
            static const u8 q[6] = {0, 1, 2, 1, 3, 2};
            float px = q[i] & 1 ? (float)w : 0, py = q[i] & 2 ? (float)h : 0;
            Vtx v = {(float)x + px, (float)(y & 255) + py, 1, {255, 255, 255, 255}, part[k].x + px * part[k].sx, part[k].y + py * part[k].sy, 0, 0, {0}};
            u32 x1 = (u32)(part[k].x + (float)w * part[k].sx + .5f), y1 = (u32)(part[k].y + (float)h * part[k].sy + .5f);
            v.tex = 1u << 7 | 1u << 8 | TEX_VECTOR | (u32)part[k].layer << 16; v.win = (u32)part[k].x | (u32)part[k].y << 16;
            v.lim[0] = (u8)x1; v.lim[1] = (u8)(x1 >> 8); v.lim[2] = (u8)y1; v.lim[3] = (u8)(y1 >> 8);
            add_vertex(&v, &none);
        }
        GpuState st = {.clip_x0 = x, .clip_y0 = y, .clip_x1 = x + w - 1, .clip_y1 = y + h - 1};
        atlas_slot = part[k].slot; draw_op(&st, 0, 0, first, 6); atlas_slot = 0;
    }
}
/* The title screen copies its logo into a picture when the next one has already begun. It has to
 * join the drawing of its own picture, which is redrawn for every moment until that next one. */
static void q_late(const GpuTexels *t, const GpuState *s) {
    Frame *const now = cur;
    const int surf = t->y >> 8 & 1;
    const bool late = fb_w != 320 && t->x < fb_w && t->h > 1 && (t->y + t->h - 1) >> 8 == t->y >> 8 && cur->cleared && prv->cleared && prv->surf == surf && cur->surf != surf;
    if (late) cur = prv;
    q_upload(t, s);
    cur = now;
}
static void q_copy(const GpuTexels *t, const GpuState *s) { if (t->x < fb_w && t->w * t->h < 16) return; q_late(t, s); }
static void see_state(const GpuState *s) { disp = gpu_display(s); disp_mode = s->mode; }
static void next_frame(int surf, u64 vb, u32 view);
static void q_fill(const GpuTexels *t, u32 rgb, const GpuState *s, u64 vb, u32 view) {
    const int x = t->x, y = t->y, w = t->w, h = t->h;
    static u16 row[1024];
    if (x >= fb_w || s->mode & 16) for (int i = 0; i < w; i++) row[i] = gpu_rgb15(rgb);
    if (x >= fb_w) { q_vram(row, 0, x, y, w, h); return; }
    if (x == 0 && w >= fb_w && h >= 200) { see_state(s); next_frame(y >> 8 & 1, vb, view); }
    Op *o = push_op(OP_CLEAR);
    o->surf = (u8)(y >> 8 & 1); o->x = x; o->y = y; o->w = w; o->h = h; o->rgb = rgb;
    if (s->mode & 16) q_vram(row, 0, x, y, w, h);
}
static const GpuBackend backend = {q_prim, q_sky, q_fill, q_copy, q_late};

/* ---- device objects --------------------------------------------------- */
static SDL_GPUShader *shader(const uint32_t *code, size_t n, SDL_GPUShaderStage st, u32 samplers, u32 ubo) {
    SDL_GPUShaderCreateInfo i = {.code = (const Uint8 *)code, .code_size = n, .entrypoint = "main", .format = SDL_GPU_SHADERFORMAT_SPIRV,
                                 .stage = st, .num_samplers = samplers, .num_uniform_buffers = ubo};
    SDL_GPUShader *s = SDL_CreateGPUShader(dev, &i);
    if (!s) rs_fatal("shader: %s", SDL_GetError());
    return s;
}
static SDL_GPUSampleCount samples(void) {
    SDL_GPUSampleCount c = g_render.msaa >= 8 ? SDL_GPU_SAMPLECOUNT_8 : g_render.msaa >= 4 ? SDL_GPU_SAMPLECOUNT_4 : g_render.msaa >= 2 ? SDL_GPU_SAMPLECOUNT_2 : SDL_GPU_SAMPLECOUNT_1;
    while (c > SDL_GPU_SAMPLECOUNT_1 && !(SDL_GPUTextureSupportsSampleCount(dev, FMT, c) && SDL_GPUTextureSupportsSampleCount(dev, DEPTH, c))) c--;
    return c;
}
enum { P_SOLID, P_ADD, P_SUB, P_BLIT, P_SHOW, P_OVER };     /* shapes: that hide what is behind them, the others, subtracted; pictures: in a frame, on the way to the window, blended there */
static SDL_GPUGraphicsPipeline *pipeline(SDL_GPUShader *v, SDL_GPUShader *f, int kind, SDL_GPUTextureFormat fmt) {
    const bool prim = kind <= P_SUB, in_frame = kind <= P_BLIT;
    static const SDL_GPUVertexAttribute at[] = {
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0}, {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 12}, {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 16},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT2, 24}, {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, 32}};
    SDL_GPUVertexBufferDescription vb = {.slot = 0, .pitch = sizeof(Vtx), .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX};
    SDL_GPUColorTargetDescription ct = {.format = fmt};
    if (kind == P_ADD || kind == P_SUB) ct.blend_state = (SDL_GPUColorTargetBlendState){
        .enable_blend = true, .color_blend_op = kind == P_SUB ? SDL_GPU_BLENDOP_REVERSE_SUBTRACT : SDL_GPU_BLENDOP_ADD,
        .src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE, .dst_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA,
        .alpha_blend_op = SDL_GPU_BLENDOP_ADD, .src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO, .dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE};
    if (kind == P_OVER) ct.blend_state = (SDL_GPUColorTargetBlendState){                 /* its colours are already multiplied by its alpha */
        .enable_blend = true, .color_blend_op = SDL_GPU_BLENDOP_ADD, .src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE, .dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
        .alpha_blend_op = SDL_GPU_BLENDOP_ADD, .src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO, .dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE};
    SDL_GPUGraphicsPipelineCreateInfo i = {
        .vertex_shader = v, .fragment_shader = f, .primitive_type = prim ? SDL_GPU_PRIMITIVETYPE_TRIANGLELIST : SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP,
        .rasterizer_state = {.enable_depth_clip = true}, .multisample_state = {.sample_count = in_frame ? samples() : SDL_GPU_SAMPLECOUNT_1},
        .depth_stencil_state = {.enable_depth_test = prim, .enable_depth_write = kind == P_SOLID, .compare_op = SDL_GPU_COMPAREOP_GREATER},
        .target_info = {.color_target_descriptions = &ct, .num_color_targets = 1, .has_depth_stencil_target = in_frame, .depth_stencil_format = DEPTH}};
    if (prim) i.vertex_input_state = (SDL_GPUVertexInputState){&vb, 1, at, SDL_arraysize(at)};
    SDL_GPUGraphicsPipeline *p = SDL_CreateGPUGraphicsPipeline(dev, &i);
    if (!p) rs_fatal("pipeline: %s", SDL_GetError());
    return p;
}
static SDL_GPUTexture *texture(SDL_GPUTextureFormat f, int w, int h, SDL_GPUTextureUsageFlags us, SDL_GPUSampleCount sc) {
    SDL_GPUTextureCreateInfo i = {.type = SDL_GPU_TEXTURETYPE_2D, .format = f, .usage = us, .width = (Uint32)w, .height = (Uint32)h, .layer_count_or_depth = 1, .num_levels = 1, .sample_count = sc};
    SDL_GPUTexture *t = SDL_CreateGPUTexture(dev, &i);
    if (!t) rs_fatal("texture: %s", SDL_GetError());
    return t;
}
static bool flat_only[2];                                /* only the finished picture of a target is left, not the samples it was made of */
static void make_targets(void) {
    drawn(&out_w, &out_h);
    SDL_GPUSampleCount sc = samples();
    for (int i = 0; i < 2; i++) {
        SDL_ReleaseGPUTexture(dev, t_ms[i]); SDL_ReleaseGPUTexture(dev, t_surf[i]);
        t_ms[i] = sc > SDL_GPU_SAMPLECOUNT_1 ? texture(FMT, out_w, out_h, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, sc) : NULL;
        t_surf[i] = texture(FMT, out_w, out_h, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, SDL_GPU_SAMPLECOUNT_1);
    }
    SDL_ReleaseGPUTexture(dev, t_depth);
    t_depth = texture(DEPTH, out_w, out_h, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, sc);
    SDL_ReleaseGPUTexture(dev, t_copy); SDL_ReleaseGPUTexture(dev, t_hist); SDL_ReleaseGPUTexture(dev, t_out); t_copy = t_hist = t_out = NULL;      /* made when something needs them */
    SDL_ReleaseGPUTransferBuffer(dev, tread); tread = NULL;
    /* fresh targets start black */
    flat_only[0] = flat_only[1] = false;
    SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(dev);
    for (int i = 0; i < 2; i++) {
        SDL_GPUColorTargetInfo t = {.texture = t_ms[i] ? t_ms[i] : t_surf[i], .load_op = SDL_GPU_LOADOP_CLEAR, .store_op = SDL_GPU_STOREOP_STORE, .clear_color = {0, 0, 0, 1}};
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cb, &t, 1, NULL));
        t.texture = t_surf[i];
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cb, &t, 1, NULL));
    }
    SDL_SubmitGPUCommandBuffer(cb);
}
bool render_init(SDL_Window *win) {
    window = win;
    SDL_PropertiesID want = SDL_CreateProperties();
    SDL_SetStringProperty(want, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan");
    SDL_SetBooleanProperty(want, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(want, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);
    SDL_SetBooleanProperty(want, SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN, g_render.low_power);
    dev = SDL_CreateGPUDeviceWithProperties(want);
    SDL_DestroyProperties(want);
    if (!dev) { fprintf(stderr, "Vulkan: %s\n", SDL_GetError()); return false; }
#if SDL_VERSION_ATLEAST(3, 4, 0)
    SDL_PropertiesID pr = SDL_GetGPUDeviceProperties(dev);
    printf("renderer: %s on %s (%s)\n", SDL_GetGPUDeviceDriver(dev), SDL_GetStringProperty(pr, SDL_PROP_GPU_DEVICE_NAME_STRING, "?"),
           SDL_GetStringProperty(pr, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, "?"));
#else
    printf("renderer: %s\n", SDL_GetGPUDeviceDriver(dev));
#endif
    if (win) {
        if (!SDL_ClaimWindowForGPUDevice(dev, win)) { fprintf(stderr, "Vulkan: %s\n", SDL_GetError()); return false; }
        SDL_GPUPresentMode pm = SDL_GPU_PRESENTMODE_VSYNC;
        if (!g_render.vsync) pm = SDL_WindowSupportsGPUPresentMode(dev, win, SDL_GPU_PRESENTMODE_MAILBOX) ? SDL_GPU_PRESENTMODE_MAILBOX :
                                  SDL_WindowSupportsGPUPresentMode(dev, win, SDL_GPU_PRESENTMODE_IMMEDIATE) ? SDL_GPU_PRESENTMODE_IMMEDIATE : pm;
        SDL_SetGPUSwapchainParameters(dev, win, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, pm);
    }
    SDL_GPUShader *pv = shader(prim_vert_spv, sizeof prim_vert_spv, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1),
                  *pf = shader(prim_frag_spv, sizeof prim_frag_spv, SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 1),
                  *ps = shader(solid_frag_spv, sizeof solid_frag_spv, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1),
                  *pa = shader(again_frag_spv, sizeof again_frag_spv, SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 1),
                  *bv = shader(blit_vert_spv, sizeof blit_vert_spv, SDL_GPU_SHADERSTAGE_VERTEX, 0, 1),
                  *bf = shader(blit_frag_spv, sizeof blit_frag_spv, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
    p_solid = pipeline(pv, ps, P_SOLID, FMT);
    p_holes = pipeline(pv, pf, P_SOLID, FMT);
    p_add = pipeline(pv, pf, P_ADD, FMT);
    p_sub = pipeline(pv, pf, P_SUB, FMT);
    p_again = pipeline(pv, pa, P_ADD, FMT);
    p_blit = pipeline(bv, bf, P_BLIT, FMT);
    for (int i = 0; i < (win ? 2 : 1); i++) {
        const SDL_GPUTextureFormat to = i ? SDL_GetGPUSwapchainTextureFormat(dev, win) : FMT;
        p_show[i] = pipeline(bv, bf, P_SHOW, to); p_over[i] = pipeline(bv, bf, P_OVER, to);
    }
    SDL_ReleaseGPUShader(dev, pv); SDL_ReleaseGPUShader(dev, pf); SDL_ReleaseGPUShader(dev, ps); SDL_ReleaseGPUShader(dev, pa); SDL_ReleaseGPUShader(dev, bv); SDL_ReleaseGPUShader(dev, bf);
    SDL_GPUSamplerCreateInfo si = {.min_filter = SDL_GPU_FILTER_NEAREST, .mag_filter = SDL_GPU_FILTER_NEAREST, .mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,
        .address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE, .address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE, .address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE};
    s_near = SDL_CreateGPUSampler(dev, &si);
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR;
    s_lin = SDL_CreateGPUSampler(dev, &si);
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR; si.mip_lod_bias = -0.5f; si.max_lod = 3;
    s_vec = SDL_CreateGPUSampler(dev, &si);
    si.mip_lod_bias = 0; si.max_lod = 16; si.enable_anisotropy = true; si.max_anisotropy = 8;      /* roads are seen at a low angle */
    s_tex = SDL_CreateGPUSampler(dev, &si);
    t_vram = texture(SDL_GPU_TEXTUREFORMAT_R16_UINT, 1024, 512, SDL_GPU_TEXTUREUSAGE_SAMPLER, SDL_GPU_SAMPLECOUNT_1);
    make_targets();
    gpu_set_backend(&backend);
    g_exact_cull = g_render.precise;
    gpu_sync();
    q_vram(g_vram[0], 1024, 0, 0, 1024, 512);
    return true;
}
void render_size(int *w, int *h) { *w = out_w; *h = out_h; }
void render_resize(int w, int h) { if (w > 0 && h > 0) { g_render.width = w; g_render.height = h; } }
void render_quit(void) { if (!dev) return; vectors_quit(); textures_quit(); overlay_quit(); gpu_set_backend(NULL); SDL_WaitForGPUIdle(dev); if (window) SDL_ReleaseWindowFromGPUDevice(dev, window); SDL_DestroyGPUDevice(dev); dev = NULL; }

/* ---- drawing ---------------------------------------------------------- */
static SDL_GPURenderPass *rp; static int rp_surf;
static SDL_GPUCommandBuffer *cmd;
static void end_pass(void) { if (rp) { SDL_EndGPURenderPass(rp); rp = NULL; } }
/* clear: the whole target gets this colour first; last: nothing will be drawn over this. Both save the GPU from
 * carrying all samples to and from its memory, which is a large part of its work if it draws in tiles or shares that memory. */
static void begin_pass(int s, const u32 *clear, bool last) {
    end_pass();
    SDL_GPUColorTargetInfo t = {.texture = t_surf[s], .load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD, .store_op = SDL_GPU_STOREOP_STORE};
    if (clear) t.clear_color = (SDL_FColor){(float)(*clear & 255) / 255, (float)(*clear >> 8 & 255) / 255, (float)(*clear >> 16 & 255) / 255, 1};
    if (t_ms[s]) { t.texture = t_ms[s]; t.resolve_texture = t_surf[s]; t.store_op = last ? SDL_GPU_STOREOP_RESOLVE : SDL_GPU_STOREOP_RESOLVE_AND_STORE; flat_only[s] = last; }
    rp = SDL_BeginGPURenderPass(cmd, &t, 1, &(SDL_GPUDepthStencilTargetInfo){.texture = t_depth, .load_op = SDL_GPU_LOADOP_CLEAR, .store_op = SDL_GPU_STOREOP_DONT_CARE,
                                                                             .stencil_load_op = SDL_GPU_LOADOP_DONT_CARE, .stencil_store_op = SDL_GPU_STOREOP_DONT_CARE});
    rp_surf = s;
}
/* framebuffer pixels -> output pixels; also maps the wide margins */
static float sx, sy, ox;
static void set_scissor(const float c[4], int s, bool clear) {
    /* The 512-wide menus are flat 4:3 pages that park spare tiles just off screen: only a race uses the margins. */
    bool full = c[0] <= 0 && whole_width((int)c[2]) && (clear || fb_w == 320);
    float x0 = full ? 0 : (c[0] + ox) * sx, x1 = full ? (float)out_w : (c[2] + ox) * sx;
    float y0 = (c[1] - (float)(s * 256)) * sy, y1 = (c[3] - (float)(s * 256)) * sy;
    x0 = SDL_clamp(x0, 0, (float)out_w); x1 = SDL_clamp(x1, x0, (float)out_w); y0 = SDL_clamp(y0, 0, (float)out_h); y1 = SDL_clamp(y1, y0, (float)out_h);
    SDL_Rect r = {(int)(x0 + .5f), (int)(y0 + .5f), 0, 0};
    r.w = (int)(x1 + .5f) - r.x; r.h = (int)(y1 + .5f) - r.y;
    SDL_SetGPUScissor(rp, &r);
}
static void blit(SDL_GPUGraphicsPipeline *p, float x0, float y0, float x1, float y1, const float src[4], int mode, int sxp, int syp, SDL_GPUTexture *tx, float over) {
    float vu[8] = {x0 / (float)out_w * 2 - 1, 1 - y0 / (float)out_h * 2, x1 / (float)out_w * 2 - 1, 1 - y1 / (float)out_h * 2, src[0], src[1], src[2], src[3]};
    int fu[4] = {mode, sxp, syp, (int)(over * 255 + .5f)};
    SDL_GPUTextureSamplerBinding b[2] = {{t_vram, s_near}, {tx, s_lin}};
    SDL_BindGPUGraphicsPipeline(rp, p);
    SDL_BindGPUFragmentSamplers(rp, 0, b, 2);
    SDL_PushGPUVertexUniformData(cmd, 0, vu, sizeof vu);
    SDL_PushGPUFragmentUniformData(cmd, 0, fu, sizeof fu);
    SDL_DrawGPUPrimitives(rp, 4, 1, 0, 0);
}
static void reset_frame(Frame *f) { cells_frame(); f->no = f->nv = f->nl = f->npx = f->nr = f->ng = f->nq = f->done_o = f->indexed = f->matched_nr = f->paired_nq = 0; f->n_3d = f->n_point = f->n_fixed = f->nw = 0; f->cleared = f->cut = false; f->lens = 0; }

/* ---- motion between frames -------------------------------------------- */
static void to_view(const float r[9], const float t[3], const float v[3], float out[3]) {
    for (int i = 0; i < 3; i++) out[i] = r[i * 3] * v[0] + r[i * 3 + 1] * v[1] + r[i * 3 + 2] * v[2] + t[i];
}
static float turn_cos(const float a[9], const float b[9]) {      /* cosine of the largest turn of any axis */
    float m = 1;
    for (int i = 0; i < 3; i++) {
        const float *p = a + i * 3, *q = b + i * 3;
        float d = p[0] * q[0] + p[1] * q[1] + p[2] * q[2], n = SDL_sqrtf((p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) * (q[0] * q[0] + q[1] * q[1] + q[2] * q[2]));
        if (n > 1e-6f && d / n < m) m = d / n;
    }
    return m;
}
static bool invert(const float m[9], float o[9]) {
    float a = m[4] * m[8] - m[5] * m[7], b = m[5] * m[6] - m[3] * m[8], c = m[3] * m[7] - m[4] * m[6], d = m[0] * a + m[1] * b + m[2] * c;
    if (d > -1e-6f && d < 1e-6f) return false;
    float k = 1 / d;
    o[0] = a * k; o[1] = (m[2] * m[7] - m[1] * m[8]) * k; o[2] = (m[1] * m[5] - m[2] * m[4]) * k;
    o[3] = b * k; o[4] = (m[0] * m[8] - m[2] * m[6]) * k; o[5] = (m[2] * m[3] - m[0] * m[5]) * k;
    o[6] = c * k; o[7] = (m[1] * m[6] - m[0] * m[7]) * k; o[8] = (m[0] * m[4] - m[1] * m[3]) * k;
    return true;
}
static u32 key_hash(u32 k) { return (k * 0x9E3779B1u) >> 8; }
/* The game splits large polygons near the camera and rounds the new corners to whole
 * units. A neighbour that was not split still has the straight edge, so a sliver opens
 * between them: under a pixel on a PS1, several at our size. Put such a corner back in
 * the exact middle of the edge. Corners of corners need another round. */
static void close_gaps(Frame *f) {
    typedef struct { u32 a, b, r; } Middle;              /* r belongs in the middle of a and b */
    static Middle *mid; static u32 cap; u32 n = 0;
    if (!g_render.precise) return;
    for (u32 i = 0; i + 2 < f->nv; i += 3) {
        const VSrc *s = &f->s[i];
        if (s[0].mode != V_3D) continue;
        for (int k = 0; k < 3; k++) {
            const VSrc *sa = &s[k], *sb = &s[(k + 1) % 3];
            const FRec *a = &f->r[sa->rec - 1], *b = &f->r[sb->rec - 1];
            if (sa->dx || sa->dy || sb->dx || sb->dy || a->g != b->g) continue;
            int m[3] = {(a->v[0] + b->v[0]) / 2, (a->v[1] + b->v[1]) / 2, (a->v[2] + b->v[2]) / 2};
            u32 key = prov_key(m[0], m[1], m[2]);
            for (u32 j = f->head[key_hash(key) & f->hmask]; j; j = f->next[j - 1]) {
                FRec *r = &f->r[j - 1];
                if (r->key != key || f->g[r->g].same != f->g[a->g].same || r->v[0] != m[0] || r->v[1] != m[1] || r->v[2] != m[2] || r == a || r == b) continue;
                mid = grow(mid, &cap, n + 1, sizeof *mid);
                mid[n++] = (Middle){sa->rec - 1, sb->rec - 1, j - 1};
            }
        }
    }
    for (int round = 0; round < 3; round++) for (u32 i = 0; i < n; i++) {
        const FRec *a = &f->r[mid[i].a], *b = &f->r[mid[i].b]; FRec *r = &f->r[mid[i].r];
        for (int c = 0; c < 3; c++) r->e[c] = (a->e[c] + b->e[c]) / 2;
    }
    for (u32 i = 0; i < f->nr; i++) {
        FRec *r = &f->r[i];
        if (!r->a) continue;
        const float *a = f->r[r->a - 1].e, *b = f->r[r->b - 1].e;
        float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, l2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        float s = l2 > 0 ? (((float)r->v[0] - a[0]) * d[0] + ((float)r->v[1] - a[1]) * d[1] + ((float)r->v[2] - a[2]) * d[2]) / l2 : 0;
        s = SDL_clamp(s, 0.f, 1.f);
        for (int c = 0; c < 3; c++) r->e[c] = a[c] + d[c] * s;
    }
}
/* Effects are see-through. So are a few pieces of track, but the functions that make those also make solid ones. */
static bool is_effect(const FRec *r) {
    static u32 scenery[64]; static u32 n;
    if (!r->spot) return false;
    for (u32 i = 0; i < 64; i++) if (scenery[i] == r->from) return false;
    if (!r->glass) scenery[n++ % 64] = r->from;
    return r->glass;
}
static void index_keys(Frame *f) {                      /* also places every vertex in this frame's own view */
    if (f->indexed == f->nr && f->nr) return;
    f->indexed = f->nr;
    for (u32 i = 0; i < f->ng; i++) {                    /* one transform is often loaded several times */
        FGroup *g = &f->g[i]; g->same = (int)i;
        for (u32 j = i; j-- > 0 && i - j < 512;)
            if (!memcmp(f->g[j].m.r, g->m.r, sizeof(ProvGroup) - offsetof(ProvGroup, r))) { g->same = f->g[j].same; break; }
    }
    u32 n = 1024;
    while (n < f->nr * 2) n *= 2;
    f->head = grow(f->head, &f->cap_h, n, sizeof(u32)); f->next = grow(f->next, &f->cap_n, f->nr + 1, sizeof(u32));
    memset(f->head, 0, n * sizeof(u32)); f->hmask = n - 1;
    for (u32 i = 0; i < f->nr; i++) is_effect(&f->r[i]);          /* learns which functions make solid shapes */
    for (u32 i = 0; i < f->nr; i++) {
        FRec *r = &f->r[i];
        if (!is_effect(r)) r->spot = 0;
        else if (r->obj) { r->key = r->obj; r->spot = 0; }
    }
    for (u32 i = 0; i < f->nr; i++) { u32 h = key_hash(f->r[i].key) & f->hmask; f->next[i] = f->head[h]; f->head[h] = i + 1; }
    close_gaps(f);
    for (u32 i = 0; i < f->nr; i++) { FRec *r = &f->r[i]; to_view(f->g[r->g].m.r, f->g[r->g].m.t, r->e, r->p0); memcpy(r->p1, r->p0, sizeof r->p1); }
}
static float dist2(const float a[3], const float b[3]) { float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return x * x + y * y + z * z; }

/* The rigid motion of one object between the two frames, usable for things attached to it. */
static void learn_motion(FGroup *g, const ProvGroup *b) {
    float inv[9];
    if (g->spin || !invert(g->m.r, inv)) return;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++)
        g->mr[i * 3 + j] = b->r[i * 3] * inv[j] + b->r[i * 3 + 1] * inv[3 + j] + b->r[i * 3 + 2] * inv[6 + j];
    for (int i = 0; i < 3; i++) g->mt[i] = b->t[i] - (g->mr[i * 3] * g->m.t[0] + g->mr[i * 3 + 1] * g->m.t[1] + g->mr[i * 3 + 2] * g->m.t[2]);
    g->moves = true;
}
static void carry(const FGroup *g, const float p[3], float o[3]) {
    for (int i = 0; i < 3; i++) o[i] = g->mr[i * 3] * p[0] + g->mr[i * 3 + 1] * p[1] + g->mr[i * 3 + 2] * p[2] + g->mt[i];
}
static void settle(Frame *f, const Frame *n, int i, int next) {
    FGroup *g = &f->g[i];
    g->next = next;
    g->spin = turn_cos(g->m.r, n->g[next].m.r) < 0.82f;                         /* over ~35 degrees: a wheel, not a turn */
    learn_motion(g, &n->g[next].m);
}
/* Finds each object of f in the next frame, n. Most have a model of their own. Copies
 * of one model (every wheel of every car) are told apart by where they should be:
 * carried along by the nearest object already found, normally the car they are on.
 * Returns the group that stands for the world and camera, or -1. */
enum { CAND = 32, VOTES = 16 };
typedef struct { int g[CAND]; u16 n[CAND]; u16 votes; } Tally;
typedef struct { float cost; int i, j; bool along; } Pair;
static int by_cost(const void *a, const void *b) { float x = ((const Pair *)a)->cost, y = ((const Pair *)b)->cost; return (x > y) - (x < y); }
static int match_objects(Frame *f, Frame *n) {
    static Tally *tl; static int *owner; static Pair *pr; static u32 cap_t, cap_o, cap_p;
    tl = grow(tl, &cap_t, f->ng + 1, sizeof *tl); memset(tl, 0, f->ng * sizeof *tl);
    owner = grow(owner, &cap_o, n->ng + 1, sizeof *owner); for (u32 i = 0; i < n->ng; i++) owner[i] = -1;
    for (u32 i = 0; i < f->ng; i++) { FGroup *g = &f->g[i]; g->next = g->anchor = -1; g->spin = g->sure = g->moves = false; }
    /* Which objects of the next frame are made of the same vertices? */
    for (u32 i = 0; i < f->nr; i++) {
        const FRec *r = &f->r[i]; Tally *t = &tl[f->g[r->g].same];
        if (t->votes >= VOTES) continue;
        bool hit = false;
        for (u32 k = n->head[key_hash(r->key) & n->hmask]; k; k = n->next[k - 1]) {
            const FRec *q = &n->r[k - 1];
            if (q->key != r->key) continue;
            hit = true;
            int g = n->g[q->g].same, c = 0;
            while (c < CAND && t->n[c] && t->g[c] != g) c++;
            if (c < CAND) { t->g[c] = g; t->n[c]++; }
        }
        t->votes += hit;                                 /* vertices that left the view have no say */
    }
    enum { SHARED = -2 };
    for (u32 i = 0; i < f->ng; i++) {
        Tally *t = &tl[i]; u16 best = 0; int m = 0;
        for (int c = 0; c < CAND && t->n[c]; c++) best = SDL_max(best, t->n[c]);
        for (int c = 0; c < CAND && t->n[c]; c++) if (t->n[c] * 4 >= best) { t->g[m] = t->g[c]; t->n[m++] = t->n[c]; }
        if (m < CAND) t->n[m] = 0;
        t->votes = (u16)m;                               /* from here on: number of candidates */
        for (int c = 0; c < m; c++) owner[t->g[c]] = owner[t->g[c]] == -1 ? (int)i : SHARED;
    }
    int cam = -1;
    for (u32 i = 0; i < f->ng; i++) f->g[i].sure = tl[i].votes == 1 && owner[tl[i].g[0]] == (int)i;
    for (u32 i = 0; i < f->ng; i++) {
        FGroup *g = &f->g[i];
        if (!g->sure) continue;
        settle(f, n, (int)i, tl[i].g[0]);
        if (g->moves && (cam < 0 || g->n > f->g[cam].n)) cam = (int)i;
    }
    if (cam < 0) return -1;
    for (u32 i = 0; i < n->ng; i++) if (owner[i] == SHARED || (owner[i] >= 0 && !f->g[owner[i]].sure)) owner[i] = -1;
    for (int level = 1; level <= CAND; level++) {        /* the least common models first: they carry the rest */
        u32 np = 0;
        for (u32 i = 0; i < f->ng; i++) {
            FGroup *g = &f->g[i];
            if (g->sure || tl[i].votes != level) continue;
            float near = 300 * 300, at[3];
            g->anchor = cam;
            for (u32 a = 0; a < f->ng; a++) {
                if (!f->g[a].moves) continue;
                float d = dist2(f->g[a].m.t, g->m.t);
                if (d < near) { near = d; g->anchor = (int)a; }
            }
            carry(&f->g[g->anchor], g->m.t, at);
            for (int c = 0; c < level; c++) {
                float d = dist2(at, n->g[tl[i].g[c]].m.t);
                if (d > 500 * 500 || owner[tl[i].g[c]] >= 0) continue;
                pr = grow(pr, &cap_p, np + 1, sizeof *pr);
                pr[np++] = (Pair){d, (int)i, tl[i].g[c], true};
            }
        }
        qsort(pr, np, sizeof *pr, by_cost);
        for (u32 k = 0; k < np; k++) {
            if (f->g[pr[k].i].next >= 0 || owner[pr[k].j] >= 0) continue;
            owner[pr[k].j] = pr[k].i;
            settle(f, n, pr[k].i, pr[k].j);
            f->copies++; if (pr[k].cost > 40 * 40) f->misfits++;
        }
    }
    for (u32 i = 0; i < f->ng; i++) {
        FGroup *g = &f->g[i];
        if (g->next < 0 && g->anchor < 0) g->anchor = cam;                      /* gone from the next frame: moves with the world */
        if (g->same != (int)i) { const FGroup *q = &f->g[g->same]; g->next = q->next; g->anchor = q->anchor; g->spin = q->spin; }
    }
    return cam;
}
/* Arcs of electricity, sparks and smoke have no model whose vertices could be recognised: the
 * game makes them up again for every picture, in new places. Those on a car have to go with it,
 * not stay behind until the next picture. So each such shape (a stroke, see prov.c) is matched to
 * the nearest one of the next frame that was made in the same spot, from where it would be if it
 * stood still or if the nearest object carried it. Ones without a match stand still, as before. */
typedef struct { u32 at, n; int g, by; } Stroke;         /* its first corner and how many, its transform in the next frame, and what may carry it */
typedef struct { u32 stroke, spot, rec; } Corner;
typedef struct { Corner *c; Stroke *s; u32 nc, ns, cap_c, cap_s; } Strokes;
static int by_stroke(const void *a, const void *b) {
    const Corner *x = a, *y = b;
    return x->stroke != y->stroke ? (x->stroke > y->stroke) - (x->stroke < y->stroke) : (x->spot > y->spot) - (x->spot < y->spot);
}
static const FRec *same_place(const FRec *r, const Frame *n, int g) {
    for (u32 k = n->head[key_hash(r->key) & n->hmask]; k; k = n->next[k - 1])
        if (n->r[k - 1].key == r->key && n->g[n->r[k - 1].g].same == g) return &n->r[k - 1];
    return NULL;
}
/* The strokes of f, apart from those that o has in the very same place. o is the frame after f or, if before is given, the one before
 * it; before has the transform in o for each one in f. */
static void find_strokes(Strokes *t, const Frame *f, const Frame *o, const int *before) {
    t->nc = t->ns = 0;
    for (u32 i = 0; i < f->nr; i++) if (f->r[i].spot) {
        t->c = grow(t->c, &t->cap_c, t->nc + 1, sizeof *t->c);
        t->c[t->nc++] = (Corner){f->r[i].stroke, f->r[i].spot, i};
    }
    qsort(t->c, t->nc, sizeof *t->c, by_stroke);
    for (u32 i = 0, k; i < t->nc; i = k) {
        const FGroup *g = &f->g[f->r[t->c[i].rec].g];
        const int there = before ? before[g->same] : g->next;
        bool still = there < 0;
        for (k = i; k < t->nc && t->c[k].stroke == t->c[i].stroke; k++) still = still || same_place(&f->r[t->c[k].rec], o, there);
        if (still) continue;
        t->s = grow(t->s, &t->cap_s, t->ns + 1, sizeof *t->s);
        t->s[t->ns++] = (Stroke){i, k - i, before ? g->same : there, -1};
    }
}
static void match_strokes(Frame *f, const Frame *n, int cam) {
    static Strokes a, b; static Pair *pr; static int *before, *taken; static u32 cap_p, cap_b, cap_t;
    before = grow(before, &cap_b, n->ng + 1, sizeof *before);
    for (u32 i = 0; i < n->ng; i++) before[i] = -1;
    for (u32 i = 0; i < f->ng; i++) if (f->g[i].next >= 0) before[f->g[i].next] = f->g[i].same;
    find_strokes(&a, f, n, NULL); find_strokes(&b, n, f, before);
    taken = grow(taken, &cap_t, a.ns + b.ns + 1, sizeof *taken); memset(taken, 0, (a.ns + b.ns) * sizeof *taken);
    u32 np = 0;
    for (u32 i = 0; i < a.ns; i++) {
        Stroke *s = &a.s[i];
        const float *at = f->r[a.c[s->at].rec].p0;
        float near = 300 * 300;
        for (int k = 0; k < (int)f->ng; k++) {
            float d = f->g[k].moves && k != cam ? dist2(f->g[k].m.t, at) : near;
            if (d < near) { near = d; s->by = k; }
        }
        for (u32 j = 0; j < b.ns; j++) {
            const Stroke *q = &b.s[j];
            if (q->g != s->g || a.c[s->at].spot >> 10 != b.c[q->at].spot >> 10) continue;
            float still = 0, along = 0; u32 both = 0;
            for (u32 x = 0, y = 0; x < s->n && y < q->n;) {
                const Corner *p = &a.c[s->at + x], *o = &b.c[q->at + y];
                if (p->spot == o->spot) {
                    const FRec *r = &f->r[p->rec]; float to[3];
                    still += SDL_sqrtf(dist2(r->p1, n->r[o->rec].p0)); both++;
                    if (s->by >= 0) { carry(&f->g[s->by], r->p0, to); along += SDL_sqrtf(dist2(to, n->r[o->rec].p0)); }
                }
                x += p->spot <= o->spot; y += o->spot <= p->spot;
            }
            if (!both) continue;
            float cost = (s->by >= 0 && along < still ? along : still) / (float)both;
            if (cost > 150) continue;
            pr = grow(pr, &cap_p, np + 1, sizeof *pr);
            pr[np++] = (Pair){cost, (int)i, (int)j, s->by >= 0 && along < still};
        }
    }
    qsort(pr, np, sizeof *pr, by_cost);
    for (u32 k = 0; k < np; k++) {
        if (taken[pr[k].i] || taken[a.ns + (u32)pr[k].j]) continue;
        taken[pr[k].i] = taken[a.ns + (u32)pr[k].j] = 1;
        const Stroke *s = &a.s[pr[k].i], *q = &b.s[pr[k].j];
        const Corner *p = &a.c[s->at], *o = &b.c[q->at];
        const FGroup *by = pr[k].along ? &f->g[s->by] : NULL;
        float off[3] = {0}; bool any = false;            /* how far the last corner was from where it was expected */
        for (u32 x = 0, y = 0, late = 0; x < s->n; x++) {
            FRec *r = &f->r[p[x].rec];
            while (y < q->n && o[y].spot < p[x].spot) y++;
            if (by) carry(by, r->p0, r->p1);
            if (y < q->n && o[y].spot == p[x].spot) {
                for (int c = 0; c < 3; c++) { off[c] = n->r[o[y].rec].p0[c] - r->p1[c]; r->p1[c] += off[c]; }
                if (!any) for (; late < x; late++) for (int c = 0; c < 3; c++) f->r[p[late].rec].p1[c] += off[c];
                any = true;
            } else if (any) for (int c = 0; c < 3; c++) r->p1[c] += off[c];     /* the game left it out of the next frame: goes with its neighbour */
        }
    }
}
/* Works out where every vertex of f will be in the next frame, n. */
static void match_frames(Frame *f, Frame *n) {
    index_keys(f); index_keys(n);
    f->matched_nr = n->nr;
    for (u32 i = 0; i < f->nr; i++) memcpy(f->r[i].p1, f->r[i].p0, sizeof f->r[i].p1);
    f->cut = true; f->lens = 0; f->copies = f->misfits = 0;
    for (u32 i = 0; i < f->nw; i++) f->wipe[i].to = i < n->nw && !memcmp(&f->wipe[i].w, &n->wipe[i].w, sizeof f->wipe[i].w) ? n->wipe[i].at : f->wipe[i].at;
    if (!f->nr || !n->nr || !f->cleared || n->vb - f->vb > 6) return;
    int cam = match_objects(f, n);
    u32 found = 0;
    for (u32 i = 0; i < f->ng; i++) if (f->g[i].next >= 0) found += f->g[i].n;
    if (cam < 0 || found * 5 < f->nr) return;                                    /* a different view altogether */
    f->cut = false;
    f->lens0 = f->g[cam].m.h; f->lens = n->g[f->g[cam].next].m.h;
    for (u32 i = 0; i < f->nr; i++) {
        FRec *r = &f->r[i]; const FGroup *g = &f->g[r->g];
        if (g->next < 0) { carry(&f->g[g->anchor], r->p0, r->p1); continue; }
        const ProvGroup *m1 = &n->g[g->next].m;
        if (g->spin) {                                   /* keep its rotation, relative to what it is attached to */
            const FGroup *a = g->anchor >= 0 ? &f->g[g->anchor] : NULL;
            float d[3] = {r->p0[0] - g->m.t[0], r->p0[1] - g->m.t[1], r->p0[2] - g->m.t[2]};
            for (int k = 0; k < 3; k++) r->p1[k] = m1->t[k] + (a ? a->mr[k * 3] * d[0] + a->mr[k * 3 + 1] * d[1] + a->mr[k * 3 + 2] * d[2] : d[k]);
            continue;
        }
        const float *v1 = r->e;                            /* the vertex itself may move (particles, ripples) */
        if (!(r->key >> 31) && !r->a) for (u32 k = n->head[key_hash(r->key) & n->hmask]; k; k = n->next[k - 1])
            if (n->r[k - 1].key == r->key && n->g[n->r[k - 1].g].same == g->next) { if (memcmp(n->r[k - 1].v, r->v, sizeof r->v)) v1 = n->r[k - 1].e; break; }
        to_view(m1->r, m1->t, v1, r->p1);
        if (v1 != r->e) {
            float still[3], far = r->p0[2] * 0.5f + 200;
            to_view(m1->r, m1->t, r->e, still);
            if (dist2(still, r->p1) > far * far) memcpy(r->p1, still, sizeof still);                          /* slot reused by a new particle */
        }
    }
    match_strokes(f, n, cam);
}
/* A menu is a few hundred flat shapes in an order that hardly changes: tiles of the background, letters, frames of
 * boxes. This finds each one in the next frame, n, by what it looks like: the longest row of shapes that both frames
 * have in the same order, and among equals the one that moves least. Anything else stays as it is until the next frame. */
static float moved(const Frame *f, const Flat *a, const Frame *n, const Flat *b) {
    float d = 0;
    for (u32 i = 0; i < a->n; i++) { const VSrc *p = &f->s[a->at + i], *q = &n->s[b->at + i]; d = fmaxf(d, fmaxf(fabsf(q->dx - p->dx), fabsf(q->dy - p->dy))); }
    return d;
}
static u32 likeness(const Frame *f, const Flat *a, const Frame *n, const Flat *b) { return a->look != b->look ? 0 : 1000 + (u32)fmaxf(0, 500 - moved(f, a, n, b)); }
static void pair_flats(Frame *f, Frame *n) {
    static u32 *best; static u32 cap;
    u32 a0 = 0, a1 = f->nq, b0 = 0, b1 = n->nq, pairs = 0;
    Flat *a = f->q; const Flat *b = n->q;
    f->paired_nq = n->nq;
    for (u32 i = 0; i < f->nq; i++) a[i].to = 0;
    enum { NEAR = 1000 + 500 - 2 };
    while (a0 < a1 && b0 < b1 && likeness(f, &a[a0], n, &b[b0]) >= NEAR) { a[a0++].to = b[b0++].at + 1; pairs++; }
    while (a0 < a1 && b0 < b1 && likeness(f, &a[a1 - 1], n, &b[b1 - 1]) >= NEAR) { a[--a1].to = b[--b1].at + 1; pairs++; }
    const u32 na = a1 - a0, nb = b1 - b0;
    if (na && nb && (u64)na * nb < 4000000) {
        best = grow(best, &cap, (na + 1) * (nb + 1), sizeof *best);
#define BEST(i, j) best[(i) * (nb + 1) + (j)]
        for (u32 i = 0; i <= na; i++) BEST(i, nb) = 0;
        for (u32 j = 0; j <= nb; j++) BEST(na, j) = 0;
        for (u32 i = na; i-- > 0;) for (u32 j = nb; j-- > 0;) {
            const u32 l = likeness(f, &a[a0 + i], n, &b[b0 + j]), m = SDL_max(BEST(i + 1, j), BEST(i, j + 1));
            BEST(i, j) = l ? SDL_max(m, BEST(i + 1, j + 1) + l) : m;
        }
        for (u32 i = 0, j = 0; i < na && j < nb;) {
            if (BEST(i, j) == BEST(i + 1, j)) i++;
            else if (BEST(i, j) == BEST(i, j + 1)) j++;
            else { a[a0 + i++].to = b[b0 + j++].at + 1; pairs++; }
        }
#undef BEST
    }
    for (u32 i = 0; i < n->nq; i++) for (u32 k = b[i].at; k < b[i].at + b[i].n; k++) { n->s[k].ox = n->s[k].dx; n->s[k].oy = n->s[k].dy; }
    /* When much is new, this is another screen: what is alike there is mostly the same letter in another word. */
    const bool other = (f->nq + n->nq - 2 * pairs) * 8 > f->nq + n->nq;
    for (u32 i = 0; i < f->nq; i++) {
        if (!a[i].to) continue;
        const Flat to = {.at = a[i].to - 1, .n = a[i].n};
        const float d = moved(f, &a[i], n, &to);
        if (d > (!other ? 64 : a[i].plain ? 48 : 4)) { a[i].to = 0; continue; }
        /* The game puts shapes on whole pixels. At half a pixel per frame, like the background, that is a step in every
         * other frame: the middle between the last two places moves evenly. */
        if (d <= 1) for (u32 k = 0; k < to.n; k++) { const VSrc *p = &f->s[a[i].at + k]; VSrc *q = &n->s[to.at + k]; q->ox = (p->dx + q->dx) / 2; q->oy = (p->dy + q->dy) / 2; }
    }
}
/* What is inside a box is cut off at its edges. They have to move with the box while it opens. */
static void pair_clips(Frame *f, const Frame *n) {
    for (u32 i = 0; i < f->no; i++) memcpy(f->o[i].to, f->o[i].clip, sizeof f->o[i].to);
    for (u32 i = 0, a = 0, b = 0; i < f->nq; i++) {     /* vertices, draws and pairs are all in the same order */
        if (!f->q[i].to) continue;
        while (a < f->no && (f->o[a].kind != OP_DRAW || f->o[a].first + f->o[a].count <= f->q[i].at)) a++;
        while (b < n->no && (n->o[b].kind != OP_DRAW || n->o[b].first + n->o[b].count <= f->q[i].to - 1)) b++;
        if (a == f->no || b == n->no) break;
        const int *from = f->o[a].clip, *next = n->o[b].clip, down = (f->o[a].surf - n->o[b].surf) * 256;      /* in the other framebuffer */
        const int to[4] = {next[0], next[1] + down, next[2], next[3] + down};
        int far = 0;
        for (int k = 0; k < 4; k++) far = SDL_max(far, abs(to[k] - from[k]));
        if (!far || far > 64) continue;
        for (u32 j = 0; j < f->no; j++) if (f->o[j].kind == OP_DRAW && !memcmp(f->o[j].clip, from, sizeof f->o[j].clip)) memcpy(f->o[j].to, to, sizeof f->o[j].to);
    }
}
static void place_flats(Frame *f, const Frame *n, float t) {
    for (u32 i = 0; i < f->no; i++) for (int k = 0; k < 4; k++) f->o[i].now[k] = (float)f->o[i].clip[k] + (float)(f->o[i].to[k] - f->o[i].clip[k]) * t;
    for (u32 i = 0; i < f->nq; i++) for (u32 k = 0; k < f->q[i].n; k++) {
        Vtx *v = &f->v[f->q[i].at + k]; const VSrc *p = &f->s[f->q[i].at + k], *q = n && f->q[i].to ? &n->s[f->q[i].to - 1 + k] : p;
        v->x = p->ox + (q->ox - p->ox) * t; v->y = p->oy + (q->oy - p->oy) * t;
        for (int c = 0; c < 3; c++) v->col[c] = (u8)((float)p->col[c] + ((float)q->col[c] - (float)p->col[c]) * t + .5f);
    }
}
/* Positions of all queued vertices at moment t: 0 = as the game drew them, 1 = next frame, n. */
static void place_vertex(Vtx *v, const VSrc *s, const Frame *f) {
    if (s->mode == V_FIXED) return;
    const FRec *r = &f->r[s->rec - 1];
    if (s->mode == V_3D) {                               /* a pixel offset is a fixed distance in the world */
        v->x = r->hx + s->dx * r->p0[2] + s->ox * r->z; v->y = r->hy + s->dy * r->p0[2] + s->oy * r->z; v->w = r->z;
        return;
    }
    if (r->p0[2] < 1) return;
    float hx = r->hx, hy = r->hy, z = r->z;
    if (z < f->near_z) {                                 /* as the GTE does: no closer than this. Shapes that are entirely past it are dropped below */
        const FGroup *g = &f->g[r->g];
        hx += g->ox * (f->near_z - z); hy += g->oy * (f->near_z - z); z = f->near_z;
    }
    float k = r->p0[2] / z;                              /* sprites grow as they approach */
    v->x = hx / z + s->ox + s->dx * k; v->y = hy / z + s->oy + s->dy * k; v->w = 1;
}
static bool passed(const Frame *f, const VSrc *s) { return s->rec && f->r[s->rec - 1].z < f->near_z; }
static void place_wipe(const Frame *f, u32 k, float t) {
    static float xy[WIPE_VERTICES][2];
    const float m = f->wipe[k].whole ? render_wide_margin() : 0, w = (float)fb_w;
    int n = wipe_shape(&f->wipe[k].w, f->wipe[k].at + (f->wipe[k].to - f->wipe[k].at) * t, -m, w + m, w, xy);
    for (int i = 0; i < WIPE_VERTICES; i++) { Vtx *v = &f->v[f->wipe[k].first + (u32)i]; v->x = i < n ? xy[i][0] : 0; v->y = i < n ? xy[i][1] : 0; }
}
static void place_all(Frame *f, const Frame *n, float t) {
    float h = 0; u32 most = 0;
    for (u32 i = 0; i < f->ng; i++) {                    /* the lens zooms with speed: blend it too */
        FGroup *g = &f->g[i];
        g->h = g->m.h; g->ox = g->m.ox; g->oy = g->m.oy;
        if (f->lens > 0 && g->m.h == f->lens0) g->h += (f->lens - f->lens0) * t;
        if (g->n > most) { most = g->n; h = g->h; }
    }
    f->near_z = h / 2;                                   /* the GTE cannot project anything closer */
    for (u32 i = 0; i < f->nr; i++) {
        FRec *r = &f->r[i]; const FGroup *m = &f->g[r->g];
        float x = r->p0[0] + (r->p1[0] - r->p0[0]) * t, y = r->p0[1] + (r->p1[1] - r->p0[1]) * t;
        r->z = r->p0[2] + (r->p1[2] - r->p0[2]) * t;
        r->hx = x * m->h + m->ox * r->z; r->hy = y * m->h + m->oy * r->z;
    }
    for (u32 i = 0; i < f->nv; i++) place_vertex(&f->v[i], &f->s[i], f);
    for (u32 i = 0; i < f->nw; i++) place_wipe(f, i, t);
    place_flats(f, n, t);
    for (u32 i = 0; i + 2 < f->nv; i += 3) {             /* sprites would fill the screen as they pass the camera; solid shapes the GPU cuts off properly */
        const VSrc *q = &f->s[i]; Vtx *v = &f->v[i];
        if (q[0].mode == V_POINT && q[1].mode == V_POINT && q[2].mode == V_POINT && passed(f, &q[0]) && passed(f, &q[1]) && passed(f, &q[2])) for (int k = 0; k < 3; k++) v[k].x = v[k].y = v[k].w = 0;
        if (q[0].mode != V_3D || (q[0].dx == 0 && q[0].dy == 0 && q[1].dx == 0 && q[1].dy == 0 && q[2].dx == 0 && q[2].dy == 0)) continue;
        if (v[0].w + v[1].w + v[2].w < f->near_z * 3) for (int k = 0; k < 3; k++) v[k].x = v[k].y = v[k].w = 0;
    }
    for (u32 i = 0; i < f->nl; i++) {
        const Line *l = &f->l[i]; Vtx *v = &f->v[l->at], a = v[0], b = v[2];
        if (!l->flat) { a.x = f->s[l->at].dx; a.y = f->s[l->at].dy; b.x = f->s[l->at + 2].dx; b.y = f->s[l->at + 2].dy; }
        VSrc sa = l->a, sb = l->b;
        if (sa.mode) sa.mode = V_POINT;
        if (sb.mode) sb.mode = V_POINT;
        bool pa = passed(f, &sa), pb = passed(f, &sb);
        if (pa && pb) { for (int j = 0; j < 6; j++) v[j].x = v[j].y = v[j].w = 0; continue; }
        place_vertex(&a, &sa, f); place_vertex(&b, &sb, f);
        if ((pa && sb.rec) || (pb && sa.rec)) {          /* a spark flying past: cut it off where it passes */
            const FRec *n = &f->r[(pa ? sa : sb).rec - 1], *m = &f->r[(pa ? sb : sa).rec - 1];
            const Vtx in = pa ? b : a; Vtx *o = pa ? &a : &b;
            float k = (f->near_z - m->z) / (n->z - m->z);
            o->x = (m->hx + (n->hx - m->hx) * k) / f->near_z + (pa ? sa : sb).ox; o->y = (m->hy + (n->hy - m->hy) * k) / f->near_z + (pa ? sa : sb).oy;
            for (int j = 0; j < 3; j++) o->col[j] = (u8)((float)in.col[j] + ((float)o->col[j] - (float)in.col[j]) * k);
        }
        float dx = b.x - a.x, dy = b.y - a.y, len = SDL_sqrtf(dx * dx + dy * dy);
        if (len < 0.01f) { dx = 1; dy = 0; len = 1; }
        float nx = -dy / len * 0.5f, ny = dx / len * 0.5f, ex = dx / len * 0.5f, ey = dy / len * 0.5f;
        Vtx q[4] = {a, a, b, b};
        for (int k = 0; k < 4; k++) {
            float sgn = k & 1 ? -1.f : 1.f, e = k < 2 ? -1.f : 1.f;
            q[k].x += 0.5f + nx * sgn + ex * e; q[k].y += 0.5f + ny * sgn + ey * e; q[k].w = 1;
        }
        static const u8 k[6] = {0, 1, 2, 1, 3, 2};
        for (int j = 0; j < 6; j++) v[j] = q[k[j]];
    }
}

/* Draws ops from `first` on. VRAM updates are applied once, however often a frame is redrawn. */
static void copy_surface(int s, SDL_GPUTexture **to) {
    end_pass();
    if (!*to) *to = texture(FMT, out_w, out_h, SDL_GPU_TEXTUREUSAGE_SAMPLER, SDL_GPU_SAMPLECOUNT_1);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    SDL_CopyGPUTextureToTexture(cp, &(SDL_GPUTextureLocation){.texture = t_surf[s]}, &(SDL_GPUTextureLocation){.texture = *to}, (Uint32)out_w, (Uint32)out_h, 1, false);
    SDL_EndGPUCopyPass(cp);
}
static void draw_on(int s, bool last) {                 /* a pass on top of what is there */
    if (rp && rp_surf == s) return;
    const bool flat = flat_only[s];
    if (flat) copy_surface(s, &t_copy);
    begin_pass(s, NULL, last);
    if (!flat) return;
    SDL_SetGPUScissor(rp, &(SDL_Rect){0, 0, out_w, out_h});
    blit(p_blit, 0, 0, (float)out_w, (float)out_h, (float[4]){0, 0, 1, 1}, 1, 0, 0, t_copy, 0);
}
static bool clears_all(const Op *o) {
    const float y = (float)(o->y - o->surf * 256) * sy;
    return o->kind == OP_CLEAR && o->x <= 0 && o->w >= fb_w && y <= 0 && y + (float)o->h * sy >= (float)out_h;
}
/* Gives the GPU the changes of video memory from op i on: up to the next op of another kind, or all there are. Returns where it got to. */
static u32 send_texels(const Frame *f, u32 i, bool all) {
    end_pass();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    for (; i < f->no && (all || f->o[i].kind == OP_VRAM); i++) {
        const Op *o = &f->o[i];
        if (o->kind == OP_VRAM) SDL_UploadToGPUTexture(cp, &(SDL_GPUTextureTransferInfo){.transfer_buffer = tvram, .offset = o->first * 2, .pixels_per_row = (Uint32)o->w, .rows_per_layer = (Uint32)o->h},
                                                       &(SDL_GPUTextureRegion){.texture = t_vram, .x = (Uint32)o->x, .y = (Uint32)o->y, .w = (Uint32)o->w, .h = (Uint32)o->h, .d = 1}, false);
    }
    SDL_EndGPUCopyPass(cp);
    return i;
}
/* What is hidden costs the GPU as much as what is seen, and half of what the game draws gets hidden: it has no depth buffer, and
 * draws from back to front. So the solid shapes come first here, the last one before the others, and the order in which the game
 * draws them serves as their depth (prim.vert). Then come those that let something through, in their own order. They are hidden
 * by the solid ones that the game draws after them, so every pixel gets the same colours on top of each other as before, without
 * those that would have been covered. This works for shapes that follow one another without a stop in between: a batch. */
enum { WHOLE, HOLES, GLASS };                            /* solid all over; solid, but some texels are not drawn; all others */
typedef struct { u32 op, first, n; u8 look; } Call;      /* from the index buffer */
static u32 *idx; static u32 n_idx, cap_idx; static Call *calls; static u32 n_calls, cap_calls;
static int look_of(const Op *o, u32 tex) {
    if (o->sub != PASS_ADD || o->screen || tex & 1u << 9) return GLASS;
    const bool cell = (tex & TEX_CELL) == TEX_CELL, tile = !cell && tex & TEX_VECTOR && tex & TEX_TILE;
    if (!(tex & 1u << 7) || ((cell || tile) && tex & TEX_WHOLE)) return WHOLE;
    return tex & TEX_VECTOR && !cell ? GLASS : HOLES;    /* drawings have soft edges */
}
static void add_call(const Frame *f, u32 op, int look, u32 n) {      /* of the last n indices */
    Call *c = n_calls ? &calls[n_calls - 1] : NULL;
    if (c && c->look == look && look != GLASS && f->o[c->op].atlas == f->o[op].atlas && !memcmp(f->o[c->op].now, f->o[op].now, sizeof f->o[op].now)) { c->n += n; return; }
    calls = grow(calls, &cap_calls, n_calls + 1, sizeof *calls);
    calls[n_calls++] = (Call){op, n_idx - n, n, (u8)look};
}
static void sort_batch(const Frame *f, u32 from, u32 to) {
    const bool room = f->nv / 3 < 65535;                 /* more than there are depths: all in their own order */
    for (int look = WHOLE; look <= GLASS; look++) for (u32 k = from; k < to; k++) {
        const u32 i = look == GLASS ? k : to - 1 - (k - from), was = n_idx; const Op *o = &f->o[i];
        if (o->kind != OP_DRAW) continue;
        idx = grow(idx, &cap_idx, n_idx + o->count, sizeof *idx);
        for (u32 j = 0; j < o->count; j += 3) {
            const u32 v = o->first + (look == GLASS ? j : o->count - 3 - j);
            if ((room ? look_of(o, f->v[v].tex) : GLASS) == look) for (u32 q = 0; q < 3; q++) idx[n_idx++] = v + q;
        }
        if (n_idx > was) add_call(f, i, look, n_idx - was);
    }
}
/* Whether the shapes of op i can be in one batch with those before. again: video memory does not change in between, see run_ops. */
static bool joins(const Frame *f, u32 i, int surf, bool again) { const Op *o = &f->o[i]; return o->kind == OP_DRAW ? o->surf == surf && o->screen != surf + 1 : o->kind == OP_VRAM && again; }
static bool blurred;                                     /* something blends with the last picture shown */
static void draw_call(const Frame *f, const Call *k) {
    const Op *o = &f->o[k->op];
    SDL_GPUTexture *seen = o->screen == o->surf + 1 ? t_copy : t_surf[o->surf ^ 1];
    const float since = (float)(now_at - hist_at) / now_span; float step = 1;
    if (o->screen & OP_BLUR) {
        blurred = true;
        if (now_live && t_hist && since >= 0 && since < 4) { seen = t_hist; step = since; }
    }
    struct { int sub, filter; float step, samples; float screen[4]; } fu = {o->sub == PASS_SUB, g_render.filter, step, (float)(1 << samples()), {sx / (float)out_w, ox * sx / (float)out_w, sy / (float)out_h, (float)fb_w}};
    const bool tiles = o->atlas >= FIRST_ARRAY;
    const SDL_GPUTextureSamplerBinding pictures = {tiles ? textures_array(o->atlas - FIRST_ARRAY) : vectors_atlas(o->atlas), tiles ? s_tex : s_vec}, cells = {cells_texture(), s_lin};
    SDL_BindGPUGraphicsPipeline(rp, k->look == WHOLE ? p_solid : k->look == HOLES ? p_holes : o->sub == PASS_SUB ? p_sub : o->sub == PASS_AGAIN && t_ms[o->surf] ? p_again : p_add);
    if (k->look == WHOLE) SDL_BindGPUFragmentSamplers(rp, 0, (SDL_GPUTextureSamplerBinding[]){cells, pictures}, 2);
    else SDL_BindGPUFragmentSamplers(rp, 0, (SDL_GPUTextureSamplerBinding[]){{t_vram, s_near}, {seen, s_lin}, pictures, cells}, 4);
    SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof fu);
    set_scissor(o->now, o->surf, false);
    SDL_DrawGPUIndexedPrimitives(rp, k->n, 1, k->first, 0, 0);
}
/* again: f is drawn once more for every moment that is shown. Its texels are all sent before the first of them: for the
 * others they are there from the start anyway, and so all of them look the same and take a single pass. */
static void run_ops(Frame *f, u32 first, bool again) {
    const float since = (float)(now_at - hist_at) / now_span; blurred = false;
    sx = (float)out_w / view_w(); ox = render_wide_margin();
    sy = (float)out_h / (float)(disp.h < 200 || disp.h > 256 ? 256 : disp.h);
    if (f->nv) {
        u32 need = f->nv * (u32)sizeof(Vtx);
        if (need > vbuf_cap) {
            vbuf_cap = need * 2 > 1u << 20 ? need * 2 : 1u << 20;
            SDL_ReleaseGPUBuffer(dev, vbuf); SDL_ReleaseGPUTransferBuffer(dev, tbuf);
            vbuf = SDL_CreateGPUBuffer(dev, &(SDL_GPUBufferCreateInfo){.usage = SDL_GPU_BUFFERUSAGE_VERTEX, .size = vbuf_cap});
            tbuf = SDL_CreateGPUTransferBuffer(dev, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = vbuf_cap});
            if (!vbuf || !tbuf) rs_fatal("vertex buffer: %s", SDL_GetError());
        }
        memcpy(SDL_MapGPUTransferBuffer(dev, tbuf, true), f->v, need);
        SDL_UnmapGPUTransferBuffer(dev, tbuf);
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
        SDL_UploadToGPUBuffer(cp, &(SDL_GPUTransferBufferLocation){tbuf, 0}, &(SDL_GPUBufferRegion){vbuf, 0, need}, true);
        SDL_EndGPUCopyPass(cp);
    }
    n_idx = n_calls = 0;
    for (u32 i = first, to; i < f->no; i = to) {         /* the batches: calls of each are together, and begin with the op that the batch begins with or a later one */
        to = i + 1;
        if (f->o[i].kind != OP_DRAW) continue;
        while (to < f->no && joins(f, to, f->o[i].surf, again)) to++;
        f->o[i].calls = n_calls; f->o[i].to_op = to;
        sort_batch(f, i, to);
        f->o[i].n_calls = n_calls - f->o[i].calls;
    }
    if (n_idx) {
        const u32 need = n_idx * (u32)sizeof *idx;
        if (need > ibuf_cap) {
            ibuf_cap = need * 2 > 1u << 18 ? need * 2 : 1u << 18;
            SDL_ReleaseGPUBuffer(dev, ibuf); SDL_ReleaseGPUTransferBuffer(dev, tindex);
            ibuf = SDL_CreateGPUBuffer(dev, &(SDL_GPUBufferCreateInfo){.usage = SDL_GPU_BUFFERUSAGE_INDEX, .size = ibuf_cap});
            tindex = SDL_CreateGPUTransferBuffer(dev, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = ibuf_cap});
            if (!ibuf || !tindex) rs_fatal("index buffer: %s", SDL_GetError());
        }
        memcpy(SDL_MapGPUTransferBuffer(dev, tindex, true), idx, need);
        SDL_UnmapGPUTransferBuffer(dev, tindex);
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
        SDL_UploadToGPUBuffer(cp, &(SDL_GPUTransferBufferLocation){tindex, 0}, &(SDL_GPUBufferRegion){ibuf, 0, need}, true);
        SDL_EndGPUCopyPass(cp);
    }
    cells_upload(dev, cmd);
    if (f->npx) {
        static u32 cap;
        u32 need = f->npx * 2;
        if (need > cap) { cap = need > 1u << 21 ? need : 1u << 21; SDL_ReleaseGPUTransferBuffer(dev, tvram); tvram = SDL_CreateGPUTransferBuffer(dev, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = cap}); }
        memcpy(SDL_MapGPUTransferBuffer(dev, tvram, true), f->px, need);
        SDL_UnmapGPUTransferBuffer(dev, tvram);
    }
    if (again && f->npx) { send_texels(f, f->done_o, true); f->done_o = f->no; }
    u32 last = again ? first : f->no; bool begun = false;      /* from this op to the end there is no stop to copy what is there, so the pass it begins is the last one */
    for (u32 i = first; i < f->no && last < f->no; i++) {
        const Op *o = &f->o[i];
        if (o->kind == OP_VRAM) continue;
        if ((!begun && !clears_all(o)) || o->surf != f->surf) last = f->no;
        else if (o->kind == OP_DRAW && o->screen == f->surf + 1) last = i;
        begun = true;
    }
    enum { NEAREST = 4 };                                /* where the GPU cuts shapes off: well inside near_z, or beams and cars passing the camera lose pieces */
    float xf[8] = {2 * sx / (float)out_w, -2 * sy / (float)out_h, ox * 2 * sx / (float)out_w - 1, 1, NEAREST};
    for (u32 i = first; i < f->no; i++) {
        Op *o = &f->o[i];
        switch (o->kind) {
        case OP_VRAM: {
            if (i >= f->done_o) i = send_texels(f, i, false) - 1;
            break;
        }
        case OP_DRAW: {                                  /* a batch */
            if (o->screen == o->surf + 1) copy_surface(o->surf, &t_copy);      /* reads the picture it is drawn into */
            draw_on(o->surf, i >= last);
            SDL_BindGPUVertexBuffers(rp, 0, &(SDL_GPUBufferBinding){vbuf, 0}, 1);
            SDL_BindGPUIndexBuffer(rp, &(SDL_GPUBufferBinding){ibuf, 0}, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            SDL_PushGPUVertexUniformData(cmd, 0, xf, sizeof xf);
            for (const Call *k = calls + o->calls; k < calls + o->calls + o->n_calls; k++) draw_call(f, k);
            i = o->to_op - 1;
            break;
        }
        case OP_BLIT: case OP_CLEAR: {
            if (clears_all(o)) { begin_pass(o->surf, &o->rgb, i >= last); break; }
            draw_on(o->surf, i >= last);
            float c[4] = {(float)o->x, (float)o->y, (float)(o->x + o->w), (float)(o->y + o->h)};
            set_scissor(c, o->surf, true);
            float y0 = (float)(o->y - o->surf * 256) * sy, y1 = y0 + (float)o->h * sy;
            bool full = o->x <= 0 && o->w >= fb_w;
            if (o->kind == OP_CLEAR || full) {           /* a full-width picture gets black margins, a clear covers them */
                float s0[4] = {0};
                blit(p_blit, full ? 0 : ((float)o->x + ox) * sx, y0, full ? (float)out_w : ((float)(o->x + o->w) + ox) * sx, y1, s0, 3 + (o->kind == OP_CLEAR ? (int)o->rgb << 2 : 0), 0, 0, t_surf[o->surf ^ 1], 0);
                if (o->kind == OP_CLEAR) break;
            }
            float s[4] = {(float)o->x, (float)o->y, (float)(o->x + o->w), (float)(o->y + o->h)};
            blit(p_blit, ((float)o->x + ox) * sx, y0, ((float)(o->x + o->w) + ox) * sx, y1, s, 0, 0, 0, t_surf[o->surf ^ 1], 0);
            break;
        }
        }
    }
    end_pass();
    if (blurred && now_live && (!t_hist || since < 0 || since >= 0.2f)) { copy_surface(f->surf, &t_hist); hist_at = now_at; }     /* not more often: tiny steps would be lost to rounding */
    f->done_o = f->no; f->npx = 0;
}
static bool is_scene(const Frame *f) { return f->cleared && f->n_3d >= 20 && fb_w == 320 && !(disp_mode & 16); }
static bool is_menu(const Frame *f) { return f->cleared && f->nq && fb_w != 320 && !(disp_mode & 16); }
/* Draws whatever f has not drawn yet, exactly as the game placed it. */
static void finish(Frame *f) {
    if (f->done_o == f->no) return;
    index_keys(f);
    place_all(f, NULL, 0);
    run_ops(f, f->done_o, false);
}
/* A full-screen clear begins the next picture. */
static void next_frame(int surf, u64 vb, u32 view) {
    if (prv->done_o < prv->no) {                        /* never shown: its VRAM updates and drawing still count */
        cmd = SDL_AcquireGPUCommandBuffer(dev);
        finish(prv);
        SDL_SubmitGPUCommandBuffer(cmd);
    }
    Frame *t = prv; prv = cur; cur = t;
    reset_frame(cur);
    cur->cleared = true; cur->surf = surf; cur->vb = vb; cur->view = view;
}
static int nominal_width(void) { return disp.rgb24 ? 320 : (disp_mode & 3) == 2 ? 512 : 320; }
void render_vblank(void) {
    if (!dev) return;
    see_state(&gs);
    /* The game keeps polygons this far outside the picture; in-between frames need spare ones for turns. */
    const int was = fb_w; fb_w = nominal_width();
    g_wide = (u32)SDL_ceilf(render_wide_margin()) + (g_render.smooth ? 72 : 0);
    g_tall = g_render.smooth ? 48 : 0;
    fb_w = was;
}
static float darker;
void render_dark(float dark) { darker = dark; }
/* The finished picture with what lies over it. It goes straight to the window, whose size may be another one; t_out is only for render_read. */
static struct { GpuDisplay d; int surf; float dark; OverlayQuad q[OVERLAY_QUADS]; int nq; bool in_out; } last_shown;
static void show(SDL_GPUTexture *to, int pipe, int w, int h) {
    const GpuDisplay *d = &last_shown.d;
    SDL_GPUColorTargetInfo ct = {.texture = to, .load_op = SDL_GPU_LOADOP_CLEAR, .store_op = SDL_GPU_STOREOP_STORE, .clear_color = {0, 0, 0, 1}};
    rp = SDL_BeginGPURenderPass(cmd, &ct, 1, NULL);
    if (to != t_out) {                                   /* in the middle of the window */
        int pw, ph; fit(w, h, &pw, &ph);
        SDL_SetGPUViewport(rp, &(SDL_GPUViewport){(float)((w - pw) / 2), (float)((h - ph) / 2), (float)pw, (float)ph, 0, 1});
    }
    if (d->enabled) {
        if (d->rgb24) {
            float w = (float)out_h * 4 / 3, x = ((float)out_w - w) / 2, s[4] = {0, 0, (float)d->w, (float)d->h};
            blit(p_show[pipe], x, 0, x + w, (float)out_h, s, 2, d->x, d->y, t_surf[0], 0);
        } else {
            float s[4] = {0, 0, 1, 1};
            blit(p_show[pipe], 0, 0, (float)out_w, (float)out_h, s, 1, (int)(last_shown.dark * 255 + .5f), 0, t_surf[last_shown.surf], 0);
        }
    }
    for (const OverlayQuad *q = last_shown.q; q < last_shown.q + last_shown.nq; q++) blit(p_over[pipe], q->x0, q->y0, q->x1, q->y1, (float[4]){q->u0, q->v0, q->u1, q->v1}, 0, 0, 0, q->tex, q->alpha);
    SDL_EndGPURenderPass(rp); rp = NULL;
}
static void show_out(void) {
    if (!t_out) t_out = texture(FMT, out_w, out_h, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, SDL_GPU_SAMPLECOUNT_1);
    show(t_out, 0, out_w, out_h);
}
static u64 waited;
u64 render_waited(void) { return waited; }
bool render_frame(double when, int how) {
    if (!dev) return true;
    vectors_prepare(dev, out_w, out_h, out_aspect(), !window);
    textures_prepare(dev, !window);
    const GpuDisplay d = disp;
    bool live = false;
    float t = 0;
    const double span = SDL_clamp((double)(cur->vb - prv->vb), 1.0, 4.0);
    /* A menu may be over with any picture, and what follows, such as a loading screen, must not wait. */
    const bool menu = is_menu(cur) && is_menu(prv) && cur->vb - prv->vb <= 4;
    if (g_render.smooth && (menu || (is_scene(cur) && is_scene(prv))) && when - (double)cur->vb < (menu ? span + .01 : 8)) {
        if (prv->matched_nr != cur->nr || prv->paired_nq != cur->nq) {
            match_frames(prv, cur);
            pair_flats(prv, cur);
            pair_clips(prv, cur);
            if (g_render.stats) {
                u32 g = 0, spin = 0, flat = 0;
                for (u32 i = 0; i < prv->nq; i++) flat += prv->q[i].to > 0;
                for (u32 i = 0; i < prv->ng; i++) { g += prv->g[i].next >= 0; spin += prv->g[i].spin; }
                printf("frame %llu: %u 3D, %u point, %u flat; %u vertices; %u/%u transforms matched, %u spinning, %u copies, %u misfits%s, %u/%u flat shapes matched\n", (unsigned long long)prv->vb,
                       prv->n_3d, prv->n_point, prv->n_fixed, prv->nr, g, prv->ng, spin, prv->copies, prv->misfits, prv->cut ? ", CUT" : "", flat, prv->nq);
            }
        }
        live = menu || !prv->cut;
        t = (float)SDL_clamp((when - (double)cur->vb) / span, 0.0, 1.0);
    }
    cmd = SDL_AcquireGPUCommandBuffer(dev);
    if (!cmd) return true;
    SDL_GPUTexture *sw = NULL; Uint32 sw_w = 0, sw_h = 0;
    const u64 before = SDL_GetTicksNS();
    if (window && how == RENDER_IF_READY) {
        if (!SDL_AcquireGPUSwapchainTexture(cmd, window, &sw, &sw_w, &sw_h) || !sw) { SDL_CancelGPUCommandBuffer(cmd); return false; }
    } else if (window && how == RENDER_SHOW) {
        if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &sw, &sw_w, &sw_h)) sw = NULL;
    }
    waited = SDL_GetTicksNS() - before;
    now_live = live; now_at = when; now_span = (float)span;
    if (live) { place_all(prv, cur, t); run_ops(prv, 0, true); }
    else { finish(prv); finish(cur); }
    int shown = live ? prv->surf : d.y >> 8 & 1;
    if (!cur->cleared || when - (double)cur->vb >= 8) reset_frame(cur);                 /* movies and loading screens draw piecemeal */
    const bool over = overlay_prepare(dev, cmd, out_w, out_h);
    const Frame *seen = prv->cleared && (live || prv->surf == shown) ? prv : cur;
    last_shown.d = d; last_shown.surf = shown; last_shown.dark = darker;
    last_shown.nq = over ? overlay_quads(last_shown.q, OVERLAY_QUADS, is_scene(seen) ? seen->view : 0, live ? cur->view : seen->view, t, out_w, out_h, sx, sy, ox) : 0;
    if (sw) show(sw, 1, (int)sw_w, (int)sw_h);
    else if (!window) show_out();
    last_shown.in_out = !window;
    SDL_SubmitGPUCommandBuffer(cmd);
    if (!window) SDL_WaitForGPUIdle(dev);                /* in tests no screen sets the pace, and undrawn frames would pile up */
    have_frame = true;
    fb_w = nominal_width();
    int w, h; drawn(&w, &h);
    if (out_w != w || out_h != h) { SDL_WaitForGPUIdle(dev); make_targets(); }
    return true;
}
bool render_read(u32 *argb, int *w, int *h) {
    if (!dev || !have_frame) return false;
    if (!tread) tread = SDL_CreateGPUTransferBuffer(dev, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, .size = (Uint32)(out_w * out_h * 4)});
    SDL_GPUCommandBuffer *cb = cmd = SDL_AcquireGPUCommandBuffer(dev);
    if (!tread || !cb) return false;
    if (!last_shown.in_out || !t_out) show_out();
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    SDL_DownloadFromGPUTexture(cp, &(SDL_GPUTextureRegion){.texture = t_out, .w = (Uint32)out_w, .h = (Uint32)out_h, .d = 1}, &(SDL_GPUTextureTransferInfo){.transfer_buffer = tread, .pixels_per_row = (Uint32)out_w});
    SDL_EndGPUCopyPass(cp);
    SDL_GPUFence *f = SDL_SubmitGPUCommandBufferAndAcquireFence(cb);
    SDL_WaitForGPUFences(dev, true, &f, 1);
    SDL_ReleaseGPUFence(dev, f);
    const u8 *p = SDL_MapGPUTransferBuffer(dev, tread, false);
    for (int i = 0; i < out_w * out_h; i++) argb[i] = 0xFF000000u | (u32)p[i * 4] << 16 | (u32)p[i * 4 + 1] << 8 | p[i * 4 + 2];
    SDL_UnmapGPUTransferBuffer(dev, tread);
    *w = out_w; *h = out_h;
    return true;
}
