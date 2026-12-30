/* Packs data in the game's own format (GT20, see tools/rs2archive.py), so that a
 * mod's files go through the game's loader exactly like the originals. */
#include "mods.h"
#include <stdlib.h>

enum { WINDOW = 16384, NEAR_WINDOW = 8192, SHORT_WINDOW = 256, MAX_LEN = 512, CHAIN = 48 };
typedef struct { u16 len, dist; } Step;                  /* len 1: literal */

typedef struct { u8 *d; u32 n, word, bits; } Out;
static void byte(Out *o, u32 v) { o->d[o->n++] = (u8)v; }
static void flag(Out *o, u32 v) { if (v) o->d[o->word + (o->bits >> 3)] |= (u8)(1u << (o->bits & 7)); }
static void used(Out *o) {                               /* the reader takes a new flag word as soon as one runs out */
    if (++o->bits < 32) return;
    o->bits = 0; o->word = o->n; memset(o->d + o->n, 0, 4); o->n += 4;
}
static u32 match(const u8 *d, u32 a, u32 b, u32 end) { u32 n = 0; while (n < MAX_LEN && b + n < end && d[a + n] == d[b + n]) n++; return n; }

static Step *parse(const u8 *d, u32 n) {                 /* cheapest way to write everything, worked out from the end */
    Step *near_ = calloc(n + 1, sizeof(Step)), *far_ = calloc(n + 1, sizeof(Step)), *near2 = calloc(n + 1, sizeof(Step)), *best = calloc(n + 1, sizeof(Step));
    u32 *cost = malloc((n + 1) * sizeof(u32)), *prev = malloc((n + 1) * sizeof(u32)), *head = malloc(65536 * 4), *two = malloc(65536 * 4);
    if (near_ && far_ && near2 && best && cost && prev && head && two) {
        memset(head, 0xFF, 65536 * 4); memset(two, 0xFF, 65536 * 4);
        for (u32 i = 0; i + 1 < n; i++) {
            u32 k = d[i] | (u32)d[i + 1] << 8, p = two[k];
            if (p != ~0u && i - p <= SHORT_WINDOW) near2[i] = (Step){(u16)match(d, p, i, n), (u16)(i - p)};
            two[k] = i;
            if (i + 2 >= n) continue;
            u32 h = (k | (u32)d[i + 2] << 16) * 0x9E3779B1u >> 16;
            p = head[h];
            for (int c = 0; c < CHAIN && p != ~0u && i - p <= WINDOW; c++, p = prev[p]) {
                u32 l = match(d, p, i, n), dist = i - p;
                if (l < 3) continue;
                if (dist <= SHORT_WINDOW && l > near2[i].len) near2[i] = (Step){(u16)l, (u16)dist};
                if (dist <= NEAR_WINDOW && l > near_[i].len) near_[i] = (Step){(u16)l, (u16)dist};
                if (l > far_[i].len) far_[i] = (Step){(u16)l, (u16)dist};
                if (l >= 258) break;
            }
            prev[i] = head[h]; head[h] = i;
        }
        cost[n] = 0;
        for (u32 i = n; i-- > 0;) {
            u32 c = cost[i + 1] + 9; Step s = {1, 0};
            #define TRY(L, D, BITS) do { u32 t = cost[i + (L)] + (BITS); if (t < c) { c = t; s = (Step){(u16)(L), (u16)(D)}; } } while (0)
            for (u32 l = 2; l <= 5 && l <= near2[i].len; l++) TRY(l, near2[i].dist, 12);
            for (u32 l = 3; l <= 9 && l <= near_[i].len; l++) TRY(l, near_[i].dist, 18);
            for (u32 l = 4; l <= 129 && l <= far_[i].len; l++) TRY(l, far_[i].dist, 26);
            if (far_[i].len > 129) TRY(far_[i].len, far_[i].dist, 42);
            #undef TRY
            cost[i] = c; best[i] = s;
        }
    } else { free(best); best = NULL; }
    free(near_); free(far_); free(near2); free(cost); free(prev); free(head); free(two);
    return best;
}
/* Returns the packed block, whole 2048-byte sectors in *stored. The game may unpack
 * a block in place: *margin is how far past the end of the unpacked data its tail
 * must lie so that it is never overwritten before it has been read. */
u8 *gt20_pack(const u8 *d, u32 n, u32 *stored, u32 *margin) {
    Step *best = parse(d, n);
    Out o = {calloc(1, n + n / 4 + 8192), 16, 16, 0};
    s64 lead = -(1ll << 40);
    if (!best || !o.d) { free(best); free(o.d); return NULL; }
    memset(o.d + 16, 0, 4); o.n = 20;
    for (u32 i = 0; i < n;) {
        Step s = best[i];
        if (s.len == 1) { flag(&o, 0); byte(&o, d[i]); used(&o); }
        else if (s.len <= 5 && s.dist <= SHORT_WINDOW) {
            u32 x = s.len - 2;
            flag(&o, 1); used(&o); flag(&o, 0); byte(&o, 256 - s.dist); used(&o);
            flag(&o, x >> 1); used(&o); flag(&o, x & 1); used(&o);
        } else {
            bool small = s.len <= 9 && s.dist <= NEAR_WINDOW;
            u32 far_ = s.dist > NEAR_WINDOW, w = (NEAR_WINDOW - (s.dist - (far_ ? NEAR_WINDOW : 0))) << 3 | (small ? s.len - 2u : 0);
            flag(&o, 1); used(&o); flag(&o, 1); byte(&o, w); byte(&o, w >> 8);
            if (!small) {
                bool big = s.len > 129;
                byte(&o, far_ << 7 | (big ? 0u : s.len - 2u));
                if (big) { byte(&o, s.len); byte(&o, s.len >> 8); }
            }
            used(&o);
        }
        i += s.len;
        if ((s64)i - (s64)o.n > lead) lead = (s64)i - (s64)o.n;
    }
    flag(&o, 1); used(&o); flag(&o, 1); byte(&o, 0); byte(&o, 0); byte(&o, 1);            /* end mark */
    free(best);
    u32 total = (o.n + 2047) & ~2047u;
    if (total == n) total += 2048;                       /* equal sizes would mean "not packed" */
    u32 pad = total - o.n;
    memmove(o.d + 16 + pad, o.d + 16, o.n - 16); memset(o.d + 16, 0, pad);
    s64 m = lead - pad + total - n + 3;
    *stored = total; *margin = (u32)(m < 3 ? 3 : m);
    u32 head[4] = {0x30325447u, n, *margin, pad};        /* "GT20" */
    memcpy(o.d, head, sizeof head);
    return o.d;
}
