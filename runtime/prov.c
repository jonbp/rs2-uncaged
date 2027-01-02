/* Vertex provenance. Every vertex the GTE projects gets a record holding its
 * model-space position and transform. Recompiled code carries the record's id
 * ("tag") along with the projected value through registers and memory, so when
 * a packet reaches the GPU each of its vertices can be traced back exactly.
 * That gives sub-pixel positions, true depth, and motion between frames. */
#include "runtime.h"

u32 g_tag_ram[RAM_SIZE / 4], g_tag_spad[256];
static ProvRec rec[PROV_RECS];
static ProvGroup grp[PROV_GROUPS];
static u32 next_rec = 1, next_grp = 1, stroke, last_spot;
bool g_prov_dirty = true;

static float m16(const Cpu *c, int k) { return (float)(s16)(k & 1 ? c->gc[k >> 1] >> 16 : c->gc[k >> 1]) / 4096.f; }

u32 prov_key(s32 x, s32 y, s32 z) { return 0x80000000u | (((u32)x * 0x9E3779B1u) ^ ((u32)y * 0x85EBCA77u) ^ ((u32)z * 0xC2B2AE3Du)) >> 1; }
static bool is_object(u32 a) { return a && a < RAM_SIZE && !(a & 0x7F) && rd32(a) - 2 < 0x23; }      /* 128 bytes, the first word says what it is */
void prov_vertex(Cpu *c, const s32 v[3], u32 src, bool alone) {
    if (g_prov_dirty) {
        ProvGroup *g = &grp[++next_grp % PROV_GROUPS];
        g->id = next_grp;
        for (int i = 0; i < 9; i++) g->r[i] = m16(c, i);
        for (int i = 0; i < 3; i++) g->t[i] = (float)(s32)c->gc[5 + i];
        g->ox = (float)(s32)c->gc[24] / 65536.f; g->oy = (float)(s32)c->gc[25] / 65536.f;
        g->h = (float)(c->gc[26] & 0xFFFF);
        g_prov_dirty = false;
    }
    if (!++next_rec) next_rec = 1;
    ProvRec *r = &rec[next_rec % PROV_RECS];
    r->id = next_rec; r->sxy = c->gd[14]; r->grp = next_grp; r->clamped = (c->gc[26] & 0xFFFF) >= c->gd[19] * 2;
    for (int i = 0; i < 3; i++) r->v[i] = (s16)v[i];
    u32 p = PHYS(src);
    /* Model data keeps its address from frame to frame; scratch copies do not. */
    r->key = src && IS_RAM(p) ? (p & 0x1FFFFF) : prov_key(v[0], v[1], v[2]);
    /* Effects are made up there again for every picture, corner after corner. Sparks, smoke and flames
     * belong to small objects with a fixed place in memory, and the function that draws those (0x8004B8E0)
     * keeps the address in r16. That is as good as the address of the vertex (obj). The corners of others,
     * such as arcs of electricity, are told apart by where they were (spot): on the stack of a function,
     * which has its fixed place too. One shape is a stroke. Pieces of track are also made there, so this
     * is only for the shapes that turn out to be effects: see is_effect() in render.c, which needs to know
     * the function that they are from. */
    r->spot = alone && (p & ~0x3FFu) == 0x1F800000u ? (c->r[29] & 0x3FFu) << 10 | (p & 0x3FF) | 1u << 31 : 0;
    r->obj = r->spot && is_object(c->r[16]) ? 1u << 30 | c->r[16] | (p & 0x7F) : 0;
    r->from = c->r[31];
    if (!r->spot || r->spot >> 10 != last_spot >> 10 || r->spot <= last_spot) stroke++;
    last_spot = r->spot; r->stroke = stroke;
    c->gt[0] = c->gt[1]; c->gt[1] = c->gt[2]; c->gt[2] = next_rec;
}
const ProvRec *prov_rec(u32 id) {
    if (!id) return NULL;
    const ProvRec *r = &rec[id % PROV_RECS];
    return r->id == id ? r : NULL;
}
const ProvGroup *prov_group(u32 id) {
    const ProvGroup *g = &grp[id % PROV_GROUPS];
    return g->id == id ? g : NULL;
}
u32 prov_latest(void) { return next_rec; }
/* Which way a triangle faces, for the game's own test (NCLIP). The GTE projects nothing closer than half
 * the lens distance: corners beside or behind the camera come out in the wrong place, so a wall next to the camera
 * can seem to face away, and the game leaves it out. The true corners say which side of it the camera is on. */
bool g_exact_cull;
s32 prov_facing(const Cpu *c, s32 area) {
    const ProvRec *r[3]; float p[3][3]; bool clamped = false;
    for (int i = 0; i < 3; i++) {
        if (!(r[i] = prov_rec(c->gt[i])) || r[i]->sxy != c->gd[12 + i]) return area;
        clamped |= r[i]->clamped;
    }
    if (!clamped) return area;
    for (int i = 0; i < 3; i++) {
        const ProvGroup *g = prov_group(r[i]->grp);
        if (!g) return area;
        for (int k = 0; k < 3; k++) p[i][k] = g->r[k * 3] * r[i]->v[0] + g->r[k * 3 + 1] * r[i]->v[1] + g->r[k * 3 + 2] * r[i]->v[2] + g->t[k];
    }
    float d = p[0][0] * (p[1][1] * p[2][2] - p[1][2] * p[2][1]) - p[0][1] * (p[1][0] * p[2][2] - p[1][2] * p[2][0]) + p[0][2] * (p[1][0] * p[2][1] - p[1][1] * p[2][0]);
    return (d > 0 && area < 0) || (d < 0 && area > 0) ? -area : area;
}

#ifdef RS2_CHECK_NATIVE
#include <stdlib.h>
/* native.c runs a function twice: 0 before it, 1 after the original, which starts over, 2 after ours: did it make the same records? */
bool prov_check(int step) {
    typedef struct { u32 rec, grp, stroke, spot; bool dirty; } At;
    static At start, end; static ProvRec *kept;
    At now = {next_rec, next_grp, stroke, last_spot, g_prov_dirty};
    if (step == 0) { start = now; return true; }
    u32 n = now.rec - start.rec;
    if (n > PROV_RECS) return false;
    if (step == 1) {
        end = now; free(kept); kept = malloc((n + 1) * sizeof *kept);
        for (u32 i = 0; i < n; i++) kept[i] = rec[(start.rec + 1 + i) % PROV_RECS];
        next_rec = start.rec; next_grp = start.grp; stroke = start.stroke; last_spot = start.spot; g_prov_dirty = start.dirty;
        return true;
    }
    if (now.rec != end.rec || now.grp != end.grp || now.stroke != end.stroke || now.spot != end.spot || now.dirty != end.dirty) return false;
    for (u32 i = 0; i < n; i++) {
        const ProvRec *a = &kept[i], *b = &rec[(start.rec + 1 + i) % PROV_RECS];
        if (a->id != b->id || a->sxy != b->sxy || a->key != b->key || a->grp != b->grp || a->stroke != b->stroke || a->spot != b->spot || a->obj != b->obj
            || a->from != b->from || a->clamped != b->clamped || memcmp(a->v, b->v, sizeof a->v)) return false;
    }
    return true;
}
#endif
