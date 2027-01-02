/* View distance: draws more of the track than the game does, and with more detail.
 *
 * A track is made of pieces, long strips of sections, and each has four levels of
 * detail. For every spot the track stores which sections to draw at which level: full
 * detail only next to the car, ever coarser after that, and a good part left out. It
 * was also made to fit in memory: polygons have numbered places for their packets,
 * and sections that are never drawn together share them. So a longer list is not
 * enough. Here every polygon gets a place of its own in memory that a PlayStation does
 * not have (EXT_BASE), and the game's own functions then light and draw a longer list.
 *
 * The game's list, tables and places are left alone, as other parts of the game use
 * them, and nothing here changes how the race runs. */
#include "gpu.h"
#include "mods.h"
#include "runtime.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    u32 lights, paint, draw;                                     /* functions */
    u32 data;                                                    /* how much further its variables are */
} Build;
static Build builds[2];                                          /* game_a and game_b of this disc */
enum { RESET = 0x80056160, LIGHTS = 0x800487A8, PAINT = 0x80048B50, DRAW_ALL = 0x80056598, DRAW = 0x800566F8 };      /* functions, and */
enum {                                                           /* variables, as in the European game_a */
    PIECES = 0x800D2ADC, PLACES = 0x800D2AE0, N_PIECES = 0x800D2AEC,
    TEX_NEAR = 0x800B29A4, TEX_FAR = 0x800B29B8, FOG = 0x800B2984, N_FOG = 0x800B2988, FOG_COLOURS = 0x800B298C,
    NEAR = 0x800BEC68, NEAR_LIST = 0x800BEC7C, NEAR_NEXT = 0x800BEC90, NEAR_PACKETS = 0x800BEC94, SCREEN = 0x800C1D20, SCREEN_0 = 0x800C0C40, LIMITS = 0x800C1D94, N_NEW = 0x800BE46C,
    FIRST_WORD = 0x800BB61C, FIRST_WORD_END = 0x800BB6E4, WORDS = 0x800BC51C, WORDS_END = 0x800BC954,
};
enum { PLACE = 104, HALF = 52, MAX_PIECES = 64, MAX_SECTIONS = 4096, MAX_RUNS = 4096, BATCH = 49, BATCH_WORDS = 270 };
#define LIST (0x80000000u | (EXT_BASE + EXT_SIZE - 0x1000))      /* the list handed to the game's functions */

enum { VIEW_ORIGINAL, VIEW_FAR, VIEW_FULL, VIEW_CHECK };   /* check: the original list, drawn the way the longer ones are; for testing */
static int g_view_distance;
bool g_view_on;                                                  /* the functions that are running now use our places */
u8 *g_ext;
u32 g_tag_ext[EXT_SIZE / 4];
static u16 place_of[RAM_SIZE / 4];                               /* polygon number + 1 by the address of its entry in the track */

typedef struct { u32 at, verts, table[4]; int across, n, cols[4], first; } Piece;
typedef struct { u16 piece, start, count; u8 level, edges; } Run;
static struct { bool ready, bad; u32 pieces, places, n_poly; int n, sections; Piece p[MAX_PIECES]; } track;
static u8 painted[2][MAX_SECTIONS];                              /* the level each section was last drawn at, per framebuffer */
static Run runs[MAX_RUNS]; static int n_runs;

u32 view_place(u32 entry, u32 place) { u32 k = place_of[(entry & 0x1FFFFF) >> 2]; return k ? (k - 1) * 2 : place; }

static void forget(Rs2Regs *c, void *b) { (void)c; (void)b; track.ready = false; }
static void load(const Build *b) {
    u32 table = rd32(PIECES + b->data), places = rd32(PLACES + b->data);
    if (track.ready && track.pieces == table && track.places == places) return;
    memset(&track, 0, sizeof track); memset(place_of, 0, sizeof place_of); memset(painted, 0, sizeof painted);
    track.ready = true; track.pieces = table; track.places = places;
    track.n = (int)rd32(N_PIECES + b->data);
    if (track.n < 1 || track.n > MAX_PIECES) { track.bad = true; return; }
    u32 poly = 0;
    for (int i = 0; i < track.n && !track.bad; i++) {
        Piece *p = &track.p[i];
        p->at = rd32(table + (u32)i * 4); p->across = (int)rd32(p->at + 8); p->n = (int)rd32(p->at + 12); p->verts = rd32(p->at + 0x20);
        p->first = track.sections; track.sections += p->n;
        if (p->n < 1 || p->across < 1 || p->across > 80 || track.sections > MAX_SECTIONS) { track.bad = true; break; }
        for (int k = 0; k < 4; k++) {
            p->cols[k] = k ? rd16(rd32(p->at + 0x24 + (u32)k * 4)) - 1 : p->across;
            p->table[k] = rd32(p->at + 0x50 + (u32)k * 4);
            u32 n = (u32)(p->cols[k] * (p->n >> k)), at = (PHYS(p->table[k]) & 0x1FFFFF) >> 2;
            if (p->cols[k] < 1 || p->cols[k] > 80 || at + n > RAM_SIZE / 4 || poly + n > 0xFFFE) { track.bad = true; break; }
            for (u32 j = 0; j < n; j++) { if (place_of[at + j]) track.bad = true; place_of[at + j] = (u16)++poly; }
        }
    }
    track.n_poly = poly;
    if (poly * 2 * (PLACE + 32) > EXT_SIZE - 0x1000) track.bad = true;
    if (track.bad) { rs_log("view: this track does not look as expected; drawn as the game does\n"); return; }
    for (u32 k = 0; k < poly * 4; k++) {                         /* two polygons per place, for textures in two layers; two framebuffers each */
        u32 w[HALF / 4] = {0x0C000000, 0x3C808080, 0, 0, 0x808080, 0, 0, 0x808080, 0, 0, 0x808080, 0, 0};
        memcpy(g_ext + k * HALF, w, HALF);
    }
}

/* Fills in what stays the same in the packets of a run: its textures. As in the game's
 * own function for sections that come into view (0x80055D04). */
static void fill(const Build *b, const Run *r, int screen) {
    const Piece *p = &track.p[r->piece];
    int k = r->level - 1, cols = p->cols[k];
    u32 at = p->table[k] + (u32)((r->start >> k) * cols) * 4, tex = rd32((k ? TEX_FAR : TEX_NEAR) + b->data);
    for (int n = r->count * cols; n > 0; n--, at += 4) {
        u32 w = rd32(at), t = k ? tex + (w >> 12) : tex + (w >> 7 & 0x7F0), a = rd32(t);
        u32 o = 0x80000000u + EXT_BASE + view_place(at, 0) * PLACE + (screen ? HALF : 0);
        if (a >> 31) {
            u32 u = t + (k ? 12 : 16), q = o + PLACE;
            wr32(q + 4, 0x3C808080); wr32(q + 0xC, rd32(u)); wr32(q + 0x10, 0x808080); wr32(q + 0x18, rd32(u + 4)); wr32(q + 0x1C, 0x808080);
            wr16(q + 0x24, rd16(u + 8)); wr32(q + 0x28, 0x808080); wr16(q + 0x30, rd16(u + 10));
            a &= 0x7FFFFFFF;
        }
        wr32(o + 0xC, a); wr32(o + 0x18, rd32(t + 4)); wr16(o + 0x24, rd16(t + 8)); wr16(o + 0x30, rd16(t + 10));
    }
}

/* ---- which sections, and how detailed ----------------------------------- */
typedef struct { float r[9], t[3], len[3], ox, oy, h, x0, x1, y0, y1; } Eye;    /* len: how much the view enlarges each axis; the game uses 2 */
static void eye(const Cpu *c, const Build *b, Eye *e) {
    u32 lim = rs_wide_limit(rd32(LIMITS + b->data));
    bool full = (rd32(LIMITS + b->data) & 0xFFFF) >= 300;
    for (int i = 0; i < 9; i++) e->r[i] = (float)(s16)(c->gc[i >> 1] >> (i & 1) * 16) / 4096.f;
    for (int i = 0; i < 3; i++) { e->t[i] = (float)(s32)c->gc[5 + i]; e->len[i] = sqrtf(e->r[i * 3] * e->r[i * 3] + e->r[i * 3 + 1] * e->r[i * 3 + 1] + e->r[i * 3 + 2] * e->r[i * 3 + 2]) + 1e-6f; }
    e->ox = (float)(s32)c->gc[24] / 65536.f; e->oy = (float)(s32)c->gc[25] / 65536.f; e->h = (float)(c->gc[26] & 0xFFFF);
    e->x0 = full ? -(float)g_wide : 0; e->y0 = full ? -(float)g_tall : 0; e->x1 = (float)(lim & 0xFFFF); e->y1 = (float)(lim >> 16);
}
/* A ball around section s: how far away it is, and whether any of it can be in view. */
static float look(const Eye *e, const Piece *p, int s, bool *seen) {
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f}, c[3], v[3], rr = 0;
    u32 at = p->verts + (u32)(s * (p->across + 1)) * 8;
    for (int i = 0; i < 2 * (p->across + 1); i++, at += 8) {
        u32 xy = rd32(at); float q[3] = {(float)(s16)xy, (float)(s16)(xy >> 16), (float)(s16)rd16(at + 4)};
        for (int k = 0; k < 3; k++) { if (q[k] < lo[k]) lo[k] = q[k]; if (q[k] > hi[k]) hi[k] = q[k]; }
    }
    for (int k = 0; k < 3; k++) { c[k] = (lo[k] + hi[k]) / 2; rr += (hi[k] - lo[k]) * (hi[k] - lo[k]) / 4; }
    float r = sqrtf(rr);
    for (int k = 0; k < 3; k++) v[k] = e->r[k * 3] * c[0] + e->r[k * 3 + 1] * c[1] + e->r[k * 3 + 2] * c[2] + e->t[k];
    float l = e->ox - e->x0, g = e->x1 - e->ox, u = e->oy - e->y0, d = e->y1 - e->oy, z = e->len[2], hx = e->h * e->len[0], hy = e->h * e->len[1];
    *seen = v[2] > -r * z && v[0] * e->h + l * v[2] > -r * hypotf(hx, l * z) && g * v[2] - v[0] * e->h > -r * hypotf(hx, g * z)
         && v[1] * e->h + u * v[2] > -r * hypotf(hy, u * z) && d * v[2] - v[1] * e->h > -r * hypotf(hy, d * z);
    for (int k = 0; k < 3; k++) v[k] /= e->len[k];
    float far = (sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) - r) * z;      /* as the game's own depth */
    return far > 0 ? far : 0;
}
static void add_run(int piece, int start, int count, int level, int edges) {
    if (n_runs < MAX_RUNS) runs[n_runs++] = (Run){(u16)piece, (u16)start, (u16)count, (u8)level, (u8)edges};
}
static void as_listed(u32 list) {                                /* the game's own list, with the edges its loop works out */
    int n = (int)rd32(list);
    for (int i = 0; i < n; i++) {
        u32 at = list + 4 + (u32)i * 8; int edges = 0; u32 piece = rd16(at), level = rd16(at + 6);
        if (i && rd16(at - 2) > level && rd16(at - 8) == piece) edges |= 1;
        if (i < n - 1 && rd16(at + 14) > level && rd16(at + 8) == piece) edges |= 2;
        add_run((int)piece, rd16(at + 2), rd16(at + 4), (int)level, edges);
    }
}
/* The game keeps full detail up to about 1,200 units from the car, level 2 to 2,900 and level 3 to 6,500. */
static const float reach[][3] = {{3000, 7000, 16000}, {1e9f, 1e9f, 1e9f}};        /* far, full */
static void extend(const Build *b, u32 list, const Eye *e) {
    bool fog = rd32(FOG + b->data);
    const float *far = reach[g_view_distance == VIEW_FULL];
    for (int i = 0; i < track.n; i++) {
        const Piece *p = &track.p[i];
        static u8 lv[MAX_SECTIONS + 1]; static bool seen[MAX_SECTIONS];     /* lv: 0 is not drawn */
        memset(lv, 0, (size_t)p->n + 1);
        for (u32 k = 0, n = rd32(list), at = list + 4; k < n; k++, at += 8) {
            if (rd16(at) != (u32)i) continue;
            int s = rd16(at + 2), l = rd16(at + 6), end = s + (rd16(at + 4) << (l - 1));
            for (; s < end && s < p->n; s++) lv[s] = (u8)l;
        }
        for (int s = 0; s < p->n; s++) {
            float d = look(e, p, s, &seen[s]);
            if (lv[s]) seen[s] = true;                           /* the game's own test decides about its own sections */
            /* In fog everything has gone by 5,700 units, level 1 does not fade and level 4 is not drawn. */
            int l = fog ? (lv[s] > 2 && d < 5700 ? 2 : lv[s]) : d < far[0] ? 1 : d < far[1] ? 2 : d < far[2] ? 3 : 4;
            if (l && (!lv[s] || l < lv[s])) lv[s] = (u8)l;
        }
        /* A run of level l covers whole groups of 2^(l - 1) sections, and runs that touch may only be one level apart:
         * the finer one bends its edge to meet the coarser one. Splitting groups until both hold only ever adds detail. */
        for (bool again = true; again;) {
            again = false;
            for (int l = 4; l > 1; l--) for (int g = 1 << (l - 1), s = 0; s < p->n; s += g) {
                bool any = false, fits = s + g <= p->n;
                for (int k = s; k < s + g && k < p->n; k++) { any |= lv[k] == l; fits &= lv[k] >= l || (!lv[k] && fog); }
                if (!any) continue;
                if (s && lv[s - 1] && lv[s - 1] < l - 1) fits = false;
                if (s + g < p->n && lv[s + g] && lv[s + g] < l - 1) fits = false;
                for (int k = s; k < s + g && k < p->n; k++) {
                    if (fits && lv[k] != l) { lv[k] = (u8)l; again = true; }
                    if (!fits && lv[k] == l) { lv[k] = (u8)(l - 1); again = true; }
                }
            }
        }
        for (int s = 0, from = -1, l = 0; s <= p->n;) {
            int g = s < p->n && lv[s] ? 1 << (lv[s] - 1) : 1; bool in = false;
            for (int k = s; k < s + g && k < p->n; k++) in |= lv[k] && seen[k];
            if (from >= 0 && (!in || lv[s] != l || s - from >= 64)) {
                add_run(i, from, (s - from) >> (l - 1), l, (from && lv[from - 1] > l) | (s < p->n && lv[s] > l) << 1);
                from = -1;
            }
            if (in && from < 0) { from = s; l = lv[s]; }
            s += g;
        }
    }
}

/* ---- drawing ------------------------------------------------------------ */
/* Lights and paints the runs that came into view or have a light on them. The game's tables
 * only hold so many, so they go in several lists. */
static void paint(Cpu *c, const Build *b, int screen) {
    static u8 now[MAX_SECTIONS]; memset(now, 0, sizeof now);
    u32 news = rd32(N_NEW + b->data);
    u8 *t1 = g_ram + ((FIRST_WORD + b->data) & 0x1FFFFF), *t2 = g_ram + ((WORDS + b->data) & 0x1FFFFF), s1[FIRST_WORD_END - FIRST_WORD], s2[WORDS_END - WORDS];
    memcpy(s1, t1, sizeof s1); memcpy(s2, t2, sizeof s2);
    wr32(N_NEW + b->data, 0);
    for (int i = 0, done = 0; i < n_runs && !g_quit;) {          /* done: how much of run i has been in a list */
        struct { int run, from, n, word; } part[BATCH]; int n = 0, words = 0;
        while (i < n_runs && n < BATCH && words + 2 <= BATCH_WORDS) {
            int k = runs[i].count - done, room = BATCH_WORDS - words - 1;
            if (k > room) k = room;
            part[n].run = i; part[n].from = done; part[n].n = k; part[n].word = words;
            u32 at = LIST + 4 + (u32)n * 8;
            wr16(at, runs[i].piece); wr16(at + 2, runs[i].start + (u32)(done << (runs[i].level - 1))); wr16(at + 4, (u32)k); wr16(at + 6, runs[i].level);
            n++; words += k + 1; done += k;
            if (done == runs[i].count) { i++; done = 0; }
        }
        wr32(LIST, (u32)n);
        guest_call(c, b->lights, LIST, 0, 0, 0);
        for (int j = 0; j < n; j++) {
            const Run *r = &runs[part[j].run]; const Piece *p = &track.p[r->piece];
            for (int k = 0; k < part[j].n; k++) {
                int s = p->first + r->start + ((part[j].from + k) << (r->level - 1));
                now[s] = r->level;
                if (painted[screen][s] == r->level) continue;
                u32 at = WORDS + b->data + (u32)(part[j].word + k) * 4;     /* one word per row of corners, so two for a section */
                wr32(at, rd32(at) | 0x80000000u); wr32(at + 4, rd32(at + 4) | 0x80000000u);
                Run one = {r->piece, (u16)(s - p->first), 1, r->level, 0};
                fill(b, &one, screen);
            }
        }
        guest_call(c, b->paint, LIST, (u32)screen, 0, 0);
    }
    memcpy(painted[screen], now, sizeof now);
    memcpy(t1, s1, sizeof s1); memcpy(t2, s2, sizeof s2);
    wr32(N_NEW + b->data, news);
}
/* Instead of the game's loop over its list (0x80056598). */
static void draw_track(Rs2Regs *regs, void *user) {
    Cpu *c = (Cpu *)regs; const Build *b = user;
    u32 list = c->r[4], ra = c->r[31];
    load(b);
    Eye e; eye(c, b, &e);
    n_runs = 0;
    if (track.bad || g_view_distance == VIEW_CHECK) as_listed(list); else extend(b, list, &e);
    int screen = rd32(SCREEN + b->data) != SCREEN_0 + b->data;
    u32 old[3] = {rd32(PLACES + b->data), rd32(FOG_COLOURS + b->data), rd32(N_FOG + b->data)};
    rs_cpu_extra(16);                                            /* the console has no time for this */
    if (!track.bad) {
        u32 gc[32], gd[32]; memcpy(gc, c->gc, sizeof gc); memcpy(gd, c->gd, sizeof gd);
        wr32(PLACES + b->data, 0x80000000u + EXT_BASE); wr32(FOG_COLOURS + b->data, 0x80000000u + EXT_BASE + track.n_poly * 2 * PLACE); wr32(N_FOG + b->data, track.n_poly * 2);
        g_view_on = true;
        paint(c, b, screen);
        memcpy(c->gc, gc, sizeof gc); memcpy(c->gd, gd, sizeof gd); g_prov_dirty = true;
    }
    u32 near = rd32(NEAR_PACKETS + b->data + (screen ? 4 : 0));  /* as the start of the function this replaces */
    wr32(NEAR + b->data, near); wr32(NEAR + 4 + b->data, near + 0x2288); wr32(NEAR_NEXT + b->data, rd32(NEAR_LIST + b->data));
    c->r[29] -= 0x20;
    for (int i = 0; i < n_runs && !g_quit; i++) {
        const Run *r = &runs[i];
        wr32(c->r[29] + 0x10, r->level); wr32(c->r[29] + 0x14, r->edges);
        guest_call(c, b->draw, r->piece, rd32(track.pieces + r->piece * 4u), r->start, r->count);
    }
    if (g_quit) return;
    c->r[29] += 0x20; c->r[31] = ra;
    g_view_on = false;
    if (!track.bad) { wr32(PLACES + b->data, old[0]); wr32(FOG_COLOURS + b->data, old[1]); wr32(N_FOG + b->data, old[2]); }
    rs_cpu_extra(1);
}
bool view_option(const char *name) {
    static const char *const names[] = {[VIEW_ORIGINAL] = "original", [VIEW_FAR] = "far", [VIEW_FULL] = "full", [VIEW_CHECK] = "check"};
    for (int i = 0; i < 4; i++) if (!strcmp(name, names[i])) { g_view_distance = i; return true; }
    return false;
}
void view_init(void) {
    if (!g_view_distance) return;
    if (!(g_ext = calloc(1, EXT_SIZE))) rs_fatal("out of memory");
    for (int i = 0; i < 2; i++) {
        const RecompImage *im = image_find(i ? "game_b" : "game_a");
        builds[i] = (Build){mods_address(im, LIGHTS), mods_address(im, PAINT), mods_address(im, DRAW), mods_address(im, PIECES) - PIECES};
        hooks_add(im, mods_address(im, RESET), forget, NULL, NULL, &builds[i]);
        hooks_add(im, mods_address(im, DRAW_ALL), NULL, NULL, draw_track, &builds[i]);
    }
}
