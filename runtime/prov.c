/* Vertex provenance. Every vertex the GTE projects gets a record holding its
 * model-space position and transform. Recompiled code carries the record's id
 * ("tag") along with the projected value through registers and memory, so when
 * a packet reaches the GPU each of its vertices can be traced back exactly.
 * That gives sub-pixel positions, true depth, and motion between frames. */
#include "runtime.h"

u32 g_tag_ram[RAM_SIZE / 4], g_tag_spad[256];
static ProvRec rec[PROV_RECS];
static ProvGroup grp[PROV_GROUPS];
static u32 next_rec = 1, next_grp = 1;
bool g_prov_dirty = true;

static float m16(const Cpu *c, int k) { return (float)(s16)(k & 1 ? c->gc[k >> 1] >> 16 : c->gc[k >> 1]) / 4096.f; }

u32 prov_key(s32 x, s32 y, s32 z) { return 0x80000000u | (((u32)x * 0x9E3779B1u) ^ ((u32)y * 0x85EBCA77u) ^ ((u32)z * 0xC2B2AE3Du)) >> 1; }
void prov_vertex(Cpu *c, const s32 v[3], u32 src) {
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
    r->id = next_rec; r->sxy = c->gd[14]; r->grp = next_grp;
    for (int i = 0; i < 3; i++) r->v[i] = (s16)v[i];
    u32 p = PHYS(src);
    /* Model data keeps its address from frame to frame; scratch copies do not. */
    r->key = src && IS_RAM(p) ? (p & 0x1FFFFF) : prov_key(v[0], v[1], v[2]);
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
