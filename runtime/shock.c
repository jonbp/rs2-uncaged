/* The shock wave of an explosion: 32 x 2 pieces around a point, each showing the
 * picture from a few pixels further out or in. The game squeezes every corner into
 * the picture it knows before it writes a piece, which cuts the ring off at the edges
 * of a wide picture, and a piece cannot say that it wants pixels left of 0. The corners
 * are still in the function's own memory at that point, so they are kept here and put
 * back when the piece is drawn. The plain 4:3 picture uses the game's pieces as they are. */
#include "gpu.h"
#include "runtime.h"
#include <math.h>

enum { SEGS = 32, PACKET = 0x28 };
typedef struct {
    u32 base, tag;                          /* its first packet; vertex record of the centre */
    int cx, cy, right, bottom;              /* the last column and row the game allowed */
    int xoff, yoff, top, rows;              /* where this player's view starts in the framebuffer */
    s16 x[SEGS][3], y[SEGS][3], tx[SEGS], ty[SEGS];
} Ring;
static Ring rings[2];                       /* one per framebuffer */

static int s16at(u32 a) { return (s16)rd16(a); }
void rs_ring(Cpu *c) {
    if (!g_wide && !g_tall) { rings[0].base = rings[1].base = 0; return; }
    u32 sp = c->r[29], base = rd32(sp + 0x28C) & 0x1FFFFF, lim = rd32(sp + 0x290);
    Ring *g = &rings[rings[0].base && rings[0].base != base];
    bool full = (lim & 0xFFFF) >= 300;      /* else rs_wide_limit() left it alone */
    *g = (Ring){.base = base, .tag = tag_rd(sp + 0x280), .cx = s16at(sp + 0x280), .cy = s16at(sp + 0x282),
                .right = (int)(lim & 0xFFFF) - 1, .bottom = (int)(lim >> 16) - 1, .xoff = (s32)rd32(sp + 0x2CC), .yoff = (s32)rd32(sp + 0x298)};
    int tall = full ? (int)g_tall : 0, far_r = (s32)rd32(sp + 0x14) + 4;
    g->top = g->yoff ? g->yoff - tall : 0;  /* the lower view starts below the height of the upper one */
    g->rows = g->bottom + 1 - tall;
    for (int i = 0; i < SEGS; i++) {
        for (int k = 0; k < 3; k++) { g->x[i][k] = (s16)s16at(sp + 0x20 + (u32)(i * 6 + k * 2)); g->y[i][k] = (s16)s16at(sp + 0xE0 + (u32)(i * 6 + k * 2)); }
        /* Corners of the middle ring show what is 4 pixels further out. These the game has already squeezed, so work out the ones on an edge. */
        int tx = s16at(sp + 0x1A0 + (u32)i * 2), ty = s16at(sp + 0x1E0 + (u32)i * 2);
        double a = i * (6.283185307179586 / SEGS);
        if (tx <= 0 || tx >= g->right) tx = g->cx + (int)floor(sin(a) * far_r + 1e-6);
        if (ty <= 0 || ty >= g->bottom) ty = g->cy + (int)floor(cos(a) * far_r + 1e-6);
        g->tx[i] = (s16)tx; g->ty[i] = (s16)ty;
    }
}
static int squeeze(int v, int last) { return v < 0 ? 0 : v > last ? last : v; }
bool shock_exact(u32 packet, GpuPrim *p, const GpuState *s) {
    for (const Ring *g = rings; g < rings + 2; g++) {
        u32 at = packet - g->base;
        if (!g->base || at >= SEGS * 2 * PACKET || at % PACKET || p->n != 4) continue;
        int seg = (int)(at / PACKET / 2), band = (int)(at / PACKET & 1);
        int x[4], y[4];
        for (int i = 0; i < 4; i++) {
            int n = (seg + (i >> 1)) % SEGS, k = band + (i & 1);
            x[i] = g->x[n][k]; y[i] = g->y[n][k];
            if (p->v[i].x - s->off_x != squeeze(x[i], g->right) || p->v[i].y - s->off_y != squeeze(y[i], g->bottom)) return false;     /* not this ring any more */
        }
        const ProvRec *r = prov_rec(g->tag);
        for (int i = 0; i < 4; i++) {
            GpuVertex *v = &p->v[i];
            int n = (seg + (i >> 1)) % SEGS, k = band + (i & 1);
            v->x = x[i] + s->off_x; v->y = y[i] + s->off_y;
            v->u = (s16)((k == 1 ? g->tx[n] : x[i]) + g->xoff - s->tp.x);
            v->v = (s16)((k == 1 ? g->ty[n] : y[i]) + g->top);
            if (r) { v->rec = g->tag; v->dx = (s16)(x[i] - (s16)r->sxy); v->dy = (s16)(y[i] - (s16)(r->sxy >> 16)); }
        }
        p->exact = true; p->row0 = g->top; p->row1 = g->top + g->rows - 1;
        return true;
    }
    return false;
}
