/* The three functions that light, paint and draw the track, written again in C: with more of
 * the track in view, most of the game's time goes into them. See native.c for how they are used.
 *
 * A track is made of pieces, strips of sections, each with four levels of detail (view.c). A
 * list says which sections to draw: for every run of them its piece, first section, number
 * and level. Polygons have numbered places for their packets, 104 bytes each, 52 for
 * either framebuffer. Level 1 uses every corner of a section; for the others a list
 * of steps leads from one corner in use to the next.
 *
 * t counts the cycles that the original takes, which decides when the next interrupt comes; at
 * every TOP it must be right. */
#include "native.h"

#define AT(k) self->at[k]
enum { PLACE = 104, ROW = 41 };                                  /* corners across, at most: more do not fit in the original either */
static inline s32 s16of(u32 v) { return (s32)(s16)v; }
static inline u32 clamp8(s32 v) { return v < 0 ? 0 : v > 255 ? 255 : (u32)v; }
static inline u32 corner_step(const u16 *step, int n, int i) { return step[n - 1 - i]; }      /* the lists run backwards */

/* ---- lights --------------------------------------------------------------
 * Finds the lights that reach each row of corners: up to three numbers of ten bits. The top
 * bit says that the row must be painted again. */
static void lights(Cpu *c) {
    Native *const self = &track_lights; NATIVE(*self);
    const u32 list = c->r[4], first = AT(0), words = AT(1), light = AT(2), flicker = AT(3), pieces = AT(5), fresh = AT(8);
    const u32 me = c->pc, n = rd32(list), flicker_end = flicker + rd32(c->r[28] + AT(4)) * 4;
    s32 t = 0; TOP(0); t += 26;
    u32 sum = 0;
    if (n) t++;
    for (u32 i = 0; i < n; i++) { TOP(0x60); t += 17; wr32(first + i * 4, sum); sum += rd16(list + 8 + i * 8) + 1; }
    wr32(first + n * 4, sum);
    t += 17;
    if (!n) { t += 12 + 38; DONE; }
    t += 1 + 5;
    for (u32 i = 0; i < n; i++) {
        TOP(0xD0);
        const u32 run = list + 4 + i * 8, piece = rd16(run), start = rd16(run + 2), shift = rd16(run + 6) - 1 & 31;
        const u32 at = rd32(first + i * 4), rows = rd32(first + i * 4 + 4) - at, near = rd32(pieces + piece * 4);
        t += 30 + (rows ? 1 : 0);
        for (u32 j = 0; j < rows; j++) {
            const u32 s = start + (j << shift), by = near + (s >> 4) * 32;      /* eight for every 16 sections: light, last and first section */
            u32 word = 0, bit = 0, k = 0;
            TOP(0x104); t += 7;
            for (; k < 8; k++) {
                TOP(0x120);
                const u32 e = rd32(by + k * 4);
                t += 7;
                if (e) {
                    t += 4;
                    if (s < (e >> 11 & 0x7FF)) {
                        t += 3;
                        if (s >= (e & 0x7FF)) {
                            const u32 id = e >> 22;
                            t += 11 + 5;
                            if (rd16(light + id * 56 + 0x12)) { t++; word |= 0x80000000u; }
                            word |= id << (bit & 31); bit += 10;
                            if (bit >= 21) break;
                        }
                    }
                }
                t += 4;
            }
            t += 2 + (k == 8);
            if (!(word >> 31)) {
                t += 5;
                if (flicker < flicker_end) {                     /* sections that had a light on them for the last picture */
                    u32 e = flicker;
                    for (; e < flicker_end; e += 4) {
                        const u32 w = rd32(e);
                        TOP(0x1B4); t += 7;
                        if (w) {
                            t += 2;
                            if ((w & 0x7F) == piece) {
                                t += 4;
                                if (s < (w >> 18 & 0x7FF)) { t += 4; if (s >= (w >> 7 & 0x7FF)) { t += 2; word |= 0x80000000u; break; } }
                            }
                        }
                        t += 4;
                    }
                    t++;
                }
            }
            wr32(words + (at + j) * 4, word);
            t += 7;
        }
        t += 11;
    }
    const u32 news = rd32(AT(7));
    t += 12 + 3;
    for (u32 i = 0; i < n; i++) {                                /* sections that have just come into view */
        const u32 run = list + 4 + i * 8, piece = rd16(run), start = rd16(run + 2), level = rd16(run + 6), shift = level - 1 & 31;
        const u32 at = rd32(first + i * 4), end = start + (rd16(run + 4) << shift);
        TOP(0x268); t += 27 + (news ? 2 : 0);
        for (u32 k = 0; k < news; k++, t += 5) {
            const u32 e = fresh + k * 8;
            TOP(0x2A0); t += 7;
            if (rd16(e + 6) != level) continue;
            t += 7;
            if (rd16(e) != piece) continue;
            t += 8;
            const u32 from = rd16(e + 2);
            if (end < from) continue;
            t += 10;
            const u32 to = from + (rd16(e + 4) << shift);
            if (to < start) continue;
            t += 3 + 3 + 8;
            u32 a = start, b = end;
            if (start < from) { t++; a = from; }
            if (to < end) { t++; b = to; }
            a = at + (a - start >> shift); b = at + (b - start >> shift);
            if (b < a) continue;
            t++;
            for (; a <= b; a++) { TOP(0x334); t += 10; wr32(words + a * 4, rd32(words + a * 4) | 0x80000000u); }
        }
        t += 6;
    }
    t += 38;
    DONE;
}

/* ---- paint --------------------------------------------------------------
 * Works out the colours of the corners in the rows that lights() marked, and puts them into the packets. */
typedef struct {
    u32 xy[3]; s32 z[3]; u32 shift[3];                           /* where the lights are; how far they reach */
    s32 rgb[3][3];                                               /* red, green and blue of each: the GTE's light colour matrix */
    u32 on, last, falloff, base; s32 own[3]; u32 code;           /* on: one bit for each light; last: the word they come from */
    s32 back[3]; bool loaded, mixed;
} Lamps;
static s32 lamps_set(Lamps *l, u32 word, u32 light) {
    const u32 changed = word ^ l->last; s32 t = 3 + 10 + 10 + 26;
    for (int k = 0; k < 3; k++) {
        if (!(changed >> k * 10 & 0x3FF)) continue;
        const u32 id = word >> k * 10 & 0x3FF;
        t += k ? 3 : 2;
        if (!id) { t++; l->on &= ~(1u << k) & 7; continue; }
        t += 54;
        const u32 at = light + id * 56, rgb = rd32(at + 0xC);
        l->xy[k] = rd16(at + 2) | rd16(at + 6) << 16; l->z[k] = s16of(rd16(at + 0xA)); l->shift[k] = rd16(at + 0x10) & 31;
        for (int i = 0; i < 3; i++) l->rgb[i][k] = (s32)(rgb >> i * 8 & 0xFF) << 4;
        l->on |= 1u << k;
    }
    l->loaded = true;
    return t;
}
static inline u32 lamps_shine(Lamps *l, u32 xy, u32 zw, s32 *t) {        /* the colour of one corner */
    u32 power[3] = {0, 0, 0}, any = 0; s32 n = 14 + 1;
    const u32 colour = rd32(l->base + (zw >> 22) * 4);
    if (l->on) {
        n += 6 + 2 + 2 - (l->on >> 2 ? 0 : 1);
        for (int k = 0; k < 3; k++) {
            if (!(l->on >> k & 1)) continue;
            const u32 d = xy - l->xy[k]; const s32 x = s16of(d), y = s16of(d >> 16), z = s16of(zw - (u32)l->z[k]);
            const s32 far = (s32)((u32)(x * x) + (u32)(y * y) + (u32)(z * z)) >> l->shift[k];
            n += 38 + 2 + (k < 2 ? 1 : 0);
            if (far < 0) continue;
            n += 2;
            if (far >= 1024) continue;
            n += 8;
            any |= power[k] = rd32(l->falloff + (u32)far * 4);
        }
    }
    *t += n;
    if (!any) return colour;
    *t += 28;
    u32 out = l->code; l->mixed = true;
    for (int i = 0; i < 3; i++) {
        l->back[i] = (s32)((colour >> i * 8 & 0xFF) << 4 | 0xF);
        s32 v = (s32)(((s64)l->back[i] << 12) + (s64)l->rgb[i][0] * s16of(power[0]) + (s64)l->rgb[i][1] * s16of(power[1]) + (s64)l->rgb[i][2] * s16of(power[2]) >> 12);
        v = v < 0 ? 0 : v > 0x7FFF ? 0x7FFF : v;
        out |= clamp8(l->own[i] * v * 16 >> 12 >> 4) << i * 8;
    }
    return out;
}
static void paint(Cpu *c) {
    Native *const self = &track_paint; NATIVE(*self);
    const u32 me = c->pc, list = c->r[4], light = AT(9), n_runs = rd32(list), fog = rd32(AT(15));
    u32 packets = rd32(rd32(AT(1)) + 4), fogged = rd32(AT(0));
    /* Two rows of colours. They are where the original has them, because in some places it uses what is left of earlier rows. */
    u8 *const rows = host(c->r[29] - 0x280, ROW * 8, NULL);
    const u32 tint = rd32(AT(2));
    Lamps l = {.falloff = rd32(c->r[28] + AT(4)), .base = rd32(AT(3)), .own = {(s32)(tint & 0xFF), (s32)(tint >> 8 & 0xFF), (s32)(tint >> 16 & 0xFF)}, .code = tint & 0xFF000000u};
    s32 t = 0;
    if (!rows || fog && !host(fogged, 16, NULL)) { self->orig(c); return; }
    for (u32 i = 0; i < n_runs; i++) {                           /* before anything is changed: is it all as it should be? */
        const u32 run = list + 4 + i * 8, p = rd32(rd32(rd32(AT(1))) + rd16(run) * 4), level = rd16(run + 6);
        const u32 n = level == 1 ? rd32(p + 8) + 1 : level - 2 < 3 ? rd16(rd32(p + (level - 2) * 4 + 0x28)) : 0;
        if (n - 1 >= ROW) { self->orig(c); return; }
    }
    TOP(0); t += 68 + 11;
    if (c->r[5] == 1) { t += 18; packets += 52; fogged += rd32(AT(5)) << 4; }
    if (n_runs) t += 4;
    bool lit = false; u32 word = 0;
    for (u32 i = 0; i < n_runs; i++) {
        const u32 run = list + 4 + i * 8, p = rd32(rd32(rd32(AT(1))) + rd16(run) * 4), start = rd16(run + 2), count = rd16(run + 4), level = rd16(run + 6);
        const u32 all = rd32(p + 8) + 1; u32 words = AT(8) + rd32(AT(7) + i * 4) * 4, skip = 0, entry, at = rd32(p + 0x20) + start * all * 8;
        u16 step[ROW + 3]; int n = (int)all;
        TOP(0xF8); t += 78;
        if (level == 1) {
            t += 3 + 5;
            for (int k = 0; k < n; k++) { TOP(0x194); t += 6; step[k] = 8; }
            entry = rd32(p + 0x50) + start * (all - 1) * 4;
            t += 11;
        } else {
            const u32 o = (level - 2) * 4, steps = rd32(p + o + 0x28);
            n = (int)rd16(steps);
            for (int k = 0; k < n; k++) step[k] = (u16)rd16(steps + 4 + (u32)k * 2);
            skip = (all * 8 << level - 1) - all * 8;
            entry = rd32(p + o + 0x54) + (start >> level - 1) * (u32)(n - 1) * 4;
            t += 26;
            for (int k = (n - 1 >> 1) + 1; k > 0; k--) { TOP(0x208); t += 9; }
            t += 15;
        }
        t += 11 + 13;
        const u32 mask = level == 1 ? 0x7FF : 0xFFF;
        int row = 0, above = n;                                  /* in rows[] */
        if (lit) { t++; l.last = word; }
        u32 w = rd32(words); words += 4;
        lit = w >> 31;
        if (!lit) {
            t += 15; at += all * 8 + skip;                       /* the next row goes where this one would have been */
            row = 0;
        } else {
            t += 7; word = w;
            if (w != l.last) t += lamps_set(&l, w, light);
            t += 5;
            for (int k = 0; k < n; k++) {
                TOP(0x4D4); t += 6 + 14;
                put32(rows + k * 4, lamps_shine(&l, rd32(at), rd32(at + 4), &t));
                at += corner_step(step, n, k);
            }
            at += skip; row = n; above = 0; t += 6;
        }
        t += 2;
        for (u32 j = 0; j < count; j++, t += 8) {
            TOP(0x734); t += 2 + 20;
            if (lit) { t++; l.last = word; }
            w = rd32(words); words += 4;
            const bool was = lit; lit = w >> 31;
            if (!lit && !was) { t += 21; at += all * 8 + skip; entry += (u32)(n - 1) * 4; continue; }
            t += 2; word = w;
            if (lit) { t += 7; if (w != l.last) t += lamps_set(&l, w, light); }
            u8 *const q = rows + row * 4, *const u = rows + above * 4;
            t += 5 + 8;
            for (int k = 0; k < n; k++, t += 22) {
                TOP(0x9E0);
                const u32 zw = rd32(at + 4), flags = zw >> 16 & 0xFF;
                t += 6 + 3;
                if (lit) { t += 2 + 1; put32(q + k * 4, lamps_shine(&l, rd32(at), zw, &t)); }
                at += corner_step(step, n, k);
                if (!k) continue;
                t += 3 + 6 + 17;
                const u32 from = entry + (u32)(k - 1) * 4, place = rs_track_place(from, rd32(from) & mask);
                u32 a = packets + place * PLACE + 4, gap = 12;
                if (fog) {
                    t += 4 + 3;
                    if (level - 2 < 2) t += 6;
                    if (level != 1) { t += 2; if (level != 4) { a = fogged + place * 16; gap = 4; } }
                }
                u32 *tags; u8 *const o = host(a, gap * 3 + 4, &tags);
                if (!o) continue;
                t += 8 + 7 + 2;
                const int w = (int)gap / 4;                      /* words from one colour to the next */
#define COLOUR(i, from) (put32(o + (i) * gap, get32(from)), tags[(i) * w] = 0)
                if (flags & 4) {
                    if (was) { t += 18; COLOUR(0, u + k * 4 - 4); COLOUR(1, u + k * 4); }
                    if (lit) { t += 12; COLOUR(2, q + k * 4 - 4); COLOUR(3, q + k * 4); }
                } else {
                    if (was) { t += 18; COLOUR(0, u + k * 4); COLOUR(1, q + k * 4); }
                    if (lit) { t += 18; COLOUR(2, u + k * 4 - 4); COLOUR(3, q + k * 4 - 4); }
                }
            }
            at += skip; entry += (u32)(n - 1) * 4;
            int k = row; row = above; above = k;
            t += 15 + 6 + !row;
        }
        t += 24;
    }
    t += 38;
    c->gd[6] = tint;
    if (l.mixed) for (int i = 0; i < 3; i++) gte_ctc2(c, 13 + i, (u32)l.back[i]);
    if (l.loaded) for (int i = 0; i < 5; i++) {
        const s32 *m = &l.rgb[0][0];
        gte_ctc2(c, 16 + i, (u32)m[i * 2] | (i < 4 ? (u32)m[i * 2 + 1] << 16 : 0));
    }
    DONE;
}

/* ---- draw ---------------------------------------------------------------
 * Projects the corners of one run, leaves out the polygons that face away or are out of the
 * picture, and links the others into the drawing list. Polygons very near the camera go into a list
 * of their own, as the game cuts them up later. */
typedef struct { u32 xy, tag; u16 z; bool close; } Corner;       /* tag: see prov.c */
static inline u32 minus(u32 a, u32 b) { return a - b; }
static inline s32 facing(Cpu *c, const Corner *a, const Corner *b, const Corner *d) {       /* NCLIP */
    const s32 x0 = s16of(a->xy), y0 = s16of(a->xy >> 16), x1 = s16of(b->xy), y1 = s16of(b->xy >> 16), x2 = s16of(d->xy), y2 = s16of(d->xy >> 16);
    const s32 area = (s32)((u32)x0 * (u32)(y1 - y2) + (u32)x1 * (u32)(y2 - y0) + (u32)x2 * (u32)(y0 - y1));
    if (__builtin_expect(g_exact_cull && (a->close || b->close || d->close), 0)) {
        c->gd[12] = a->xy; c->gd[13] = b->xy; c->gd[14] = d->xy; c->gt[0] = a->tag; c->gt[1] = b->tag; c->gt[2] = d->tag;
        return prov_facing(c, area);
    }
    return area;
}
/* Where a fine run meets a coarse one, every other corner moves to the middle of its neighbours, or a little further so that no gap shows. */
static s32 between(Cpu *c, Corner *o, const Corner *a, const Corner *b) {
    o->xy = ((u32)(s16of(a->xy) + s16of(b->xy) >> 1) & 0xFFFF) | (u32)(s16of(a->xy >> 16) + s16of(b->xy >> 16) >> 1) << 16;
    o->z = (u16)(a->z + b->z >> 1);
    if (a->tag) { o->tag = a->tag; o->close = a->close; } else { o->tag = b->tag; o->close = b->close; }
    if (facing(c, o, a, b) >= 0) return 0;
    const u32 d = minus(a->xy, b->xy); const bool down = d & 0x8000, left = (s32)d < 0;
    o->xy += (down ? 0x10000u : 0xFFFF0000u) + (left ? 0xFFFFFFFFu : 1u);
    return 13 + down + 2 + (left ? 2 : 1) + 7;
}
static inline void corner(Cpu *c, const GteLens *l, const u8 *v, u32 src, Corner *o) {
    u32 z;
    o->xy = gte_corner(c, l, v, src, &z); o->z = (u16)z; o->close = l->h >= z * 2; o->tag = c->gt[2];
}
static inline void link_packet(u32 slot, u8 *o, u32 a) {         /* in front of what is there at this depth */
    const u32 head = rd32(slot), old = rd32(head);
    put32(o, (old & 0xFFFFFF) | 0x0C000000u); wr32(head, (old & 0xFF000000u) | (a & 0xFFFFFF));
}
static inline void put_corners(u8 *o, u32 *tags, const Corner *const q[4]) {
    for (int i = 0; i < 4; i++) { put32(o + 8 + i * 12, q[i]->xy); tags[2 + i * 3] = q[i]->tag; }
}
static void draw(Cpu *c) {
    Native *const self = &track_draw; NATIVE(*self);
    const u32 me = c->pc, sp = c->r[29], p = c->r[5], start = c->r[6], level = rd32(sp + 0x10), edges = rd32(sp + 0x14), fog = rd32(AT(4)), screen0 = AT(6);
    const s32 count = (s32)c->r[7];
    const u32 all = rd32(p + 8) + 1, lim = rs_wide_limit(rd32(AT(3))), near_end = rd32(AT(5)) + 0x1D4;
    u32 table = screen0 + 0x70, packets = rd32(rd32(AT(1)) + 4), fogged = rd32(AT(0)), near = rd32(AT(2));
    u32 entry, seam, bits = 0, next_bits = 0, skip = 0, step[ROW + 1]; int n = (int)all;
    s32 t = 0;
    GteLens lens;
    if (level - 1 > 3 || !gte_lens(c, &lens)) { self->orig(c); return; }
    if (level > 1) n = (int)rd32(rd32(p + level * 4 + 0x20));
    if (n < 1 || n > ROW) { self->orig(c); return; }
    u32 a = rd32(p + 0x20) + start * all * 8, across = 0;
    const bool second = rd32(AT(7)) != screen0;
    if (second) { packets += 52; fogged += rd32(AT(8)) << 4; table += 2160; }
    if (level == 1) {
        for (int i = 0; i < n; i++) step[i] = 8;
        across = (u32)n * 8;
        seam = rd32(p + 0x28); entry = rd32(p + 0x50) + start * (all - 1) * 4;
    } else {
        const u32 o = (level - 2) * 4, steps = rd32(p + o + 0x28);
        for (int i = 0; i < n; i++) across += step[i] = rd16(steps + 4 + (u32)(n - 1 - i) * 2);      /* the lists run backwards */
        skip = (all * 8 << level - 1) - all * 8;
        const u32 first = (start >> level - 1) * (u32)(n - 1);
        entry = rd32(p + o + 0x54) + first * 4; seam = rd32(p + o + 0x2C);
        next_bits = rd32(p + o + 0x3C) + (first >> 3) * 4;       /* four flags for every polygon */
        bits = (u32)((s32)rd32(next_bits) >> (first & 7) * 4); next_bits += 4;
    }
    const u32 base = a; const u8 *const verts = host(a, ((u32)(count > 0 ? count : 0) + 1) * (across + skip) + 16, NULL);
    u32 *packet_tags; u8 *const places = host(packets, IS_EXT(PHYS(packets)) ? PLACE : 0x1000 * PLACE, &packet_tags);
    u8 *const fogs = host(fogged, 16, NULL);
    if (!verts || !places || !fogs) { self->orig(c); return; }

    TOP(0); t += 88 + 15 + (second ? 19 : 0);                    /* it makes its copy of the steps, or a list for level 1 */
    if (level == 1) { t += 8 + 2; for (int i = 0; i < n; i++) { TOP(0x148); t += 5; } t += 24; }
    else { t += 29; for (int i = (n - 1 >> 1) + 1; i > 0; i--) { TOP(0x1D4); t += 9; } t += 52; }

    /* prov.c tells shapes apart by where the original has them */
    const u32 s0 = c->r[16]; c->r[16] = seam; c->r[29] = sp - 0x308;
    Corner row[2 * ROW + 2]; row[n].xy = row[n].tag = 0; row[n].z = 0; row[n].close = false;
    c->v0src = sp - 0x308 + 0x1F0;                               /* it copies the corners of the first row there */
    t += 36 + 4;
    for (int i = 0; i < n; i++) { TOP(0x2C4); t += 59; corner(c, &lens, verts + (a - base), c->v0src, &row[i]); a += step[i]; }
    t += 8;
    if (edges & 1) {
        u32 k = seam + rd16(seam) * 2 + 2, coarse = base, at = base;      /* coarse: the next corner that the other run has too */
        t += 13 + 3;
        for (int i = 0; i < n; i++) {
            const bool mid = at < coarse;
            TOP(0x36C); t += 2 + 14 + 2;
            if (!mid) { t += 6 + 1; coarse += rd16(k); k -= 2; }
            else { const s32 more = between(c, &row[i], &row[i + 1], &row[i - 1]); t += 69 + (more ? more + 1 : 0); }
            at += step[i];
        }
    }
    const u32 mask = level == 1 ? 0x7FF : 0xFFF; const u32 cols = (u32)(n - 1);
    Corner *up = row, *cur = row + n;
    t += 2;
    for (s32 left = count; left > 0; left--) {
        TOP(0x484);
        a += skip;
        u32 k = 0, coarse = a;
        const bool mend = left == 1 && edges & 2;
        t += 12 + 3 + 22 + (left == 1);
        if (mend) k = seam + rd16(seam) * 2 + 2;
        for (int i = 0; i < n; i++, entry += 4, t += 15) {
            TOP(0x4EC);
            const u8 *const v = verts + (a - base); const u32 here = a;
            u32 flags = (u32)v[6] | (u32)v[7] << 8;
            Corner *const o = &cur[i];
            c->v0src = a; corner(c, &lens, v, a, o);
            a += step[i];
            t += 44 + 11 + 21 + 7;
            if (left == 1) {
                t += 8;
                if (mend) {
                    t += 7 + 9 + (i ? 0 : 15);
                    if (here >= coarse) { t += 7; coarse += rd16(k); k -= 2; }
                    else {
                        t += 2;
                        if (i < n - 1) { Corner next; c->v0src = a; corner(c, &lens, verts + (a - base), a, &next); t += 106 + between(c, o, o - 1, &next); }
                    }
                }
            }
            if (!i) continue;
            t += 7 + 7;
            if (level != 1) {
                t += 13; flags = (bits | 4) & 0xFFFF; bits = (u32)((s32)bits >> 4);
                if (!bits) { t += 15; bits = rd32(next_bits); next_bits += 4; }
            }
            if (fog) { t += 7; if (level == 4) continue; }

            const Corner *q[4] = {&up[i - 1], &up[i], o - 1, o};
            t += 40;
            if (rs_wide_x(q[0]->xy) & rs_wide_x(q[1]->xy) & rs_wide_x(q[2]->xy) & rs_wide_x(q[3]->xy) & 0x80008000u) continue;
            const u32 in = minus(q[0]->xy, lim) | minus(q[1]->xy, lim) | minus(q[2]->xy, lim) | minus(q[3]->xy, lim);
            t += 14;
            if ((s32)in > 0) continue;
            t += 2;
            if (!(in & 0x8000)) continue;
            t += 8 + 59 + 5;
            if (!(flags & 4)) { const Corner *f = q[0]; t += 4; q[0] = q[1]; q[1] = q[3]; q[3] = q[2]; q[2] = f; }    /* cut along the other diagonal */
            s32 area = facing(c, q[0], q[1], q[2]); const s32 other = facing(c, q[1], q[3], q[2]);
            if (area < -11) { if (other < -11) continue; t += 2; q[0] = q[1]; area = -11; }
            else if (other < -11) { t += 2; q[3] = q[2]; }
            s32 z = o->z;
            t += 8 + 2 + 2 + 2 + 2;
            if (z < o[-1].z) { t += 2; z = o[-1].z; }
            if (z < up[i].z) { t += 2; z = up[i].z; }
            if (z < up[i - 1].z) { t += 2; z = up[i - 1].z; }
            z >>= 5;
            if (z <= 0) continue;
            t += 11;

            const u32 from = entry - 4, place = rs_track_place(from, rd32(from) & mask);      /* the polygon between this corner and the last */
            u8 *const packet = places + place * PLACE; u32 *const tags = packet_tags + place * (PLACE / 4); const u32 at = packets + place * PLACE;
            put_corners(packet, tags, q);
            if (fog) {
                t += 8;
                if (level > 1) {                                 /* level 4 is not drawn in fog, so this is 2 or 3 */
                    s32 f = (z - 50) * 4; const u8 *const rgb = fogs + place * 16;
                    t += 10 + 2 + 2;
                    if (f >= 512) { t++; f = 511; }
                    if (f < 0) { t++; f = 0; }
                    if (z < 50) {
                        t += 31 + 2;
                        for (int j = 0; j < 4; j++) { put32(packet + 4 + j * 12, get32(rgb + j * 4)); tags[1 + j * 3] = 0; }
                        packet[14] = 0x2C; packet[15] = 0;
                    } else {
                        t += 132 + 4;
                        for (int j = 0; j < 4; j++) {            /* INTPL: towards the colour of the fog */
                            const u32 w = get32(rgb + j * 4); u32 out = c->gd[6] & 0xFF000000u;
                            for (int m = 0; m < 3; m++) {
                                const s32 v0 = (s32)(w >> m * 8 & 0xFF) << 4; s64 d = (s64)(s32)c->gc[21 + m] - v0;
                                d = d < -0x8000 ? -0x8000 : d > 0x7FFF ? 0x7FFF : d;
                                out |= clamp8((s32)(d * (f * 8) + ((s64)v0 << 12) >> 12) >> 4) << m * 8;
                            }
                            put32(packet + 4 + j * 12, out); tags[1 + j * 3] = 0;
                        }
                        const u32 tone = (u32)(f >> 5) << 6 | 0x2C;
                        packet[14] = (u8)tone; packet[15] = (u8)(tone >> 8);
                    }
                }
            }
            z++; t += 4;
            if (z >= 257) { t += 6; z = z / 2 + 128; if (z >= 385) { t += 6; z = z / 2 + 192; if (z >= 512) { t++; z = 511; } } }
            const u32 slot = table + (u32)z * 4; const bool two = flags & 1;      /* two: a second texture on top */
            t += 8 + 2;
            if (near >= near_end) { t++; area = 0; }
            if (z < 13) {
                t += 8;
                if (area >= 513) {
                    const u32 key = (a - 8 << 7) + cols * 2 + (z < 7);
                    t += 16 + 12;
                    if (two) {
                        t += 16; put_corners(packet + PLACE, tags + PLACE / 4, q);
                        wr32(near, at + PLACE); wr32(near + 8, key); wr32(near + 4, slot); near += 12;
                    }
                    wr32(near, at); wr32(near + 8, key); wr32(near + 4, slot); near += 12;
                    continue;
                }
            }
            t += 8 + 28;
            if (two) { t += 33; put_corners(packet + PLACE, tags + PLACE / 4, q); link_packet(slot, packet + PLACE, at + PLACE); }
            link_packet(slot, packet, at);
        }
        entry -= 4;
        Corner *const f = up; up = cur; cur = f;
        t += 28 + 8 + (cur == row ? 2 : 0);
    }
    t += 40;
    c->r[16] = s0; c->r[29] = sp;
    wr32(AT(9), near);
    DONE;
}

Native track_lights = {.addr = 0x800487A8, .size = 0x3A4, .hash = 0x58552052, .fn = lights};
Native track_paint = {.addr = 0x80048B50, .size = 0xF08, .hash = 0x695F41F1, .fn = paint};
Native track_draw = {.addr = 0x800566F8, .size = 0xD7C, .hash = 0x39651B79, .fn = draw};
