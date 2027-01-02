/* Which surfaces of the track a wheel or a corner of a car touches, written again in C. See native.c.
 *
 * All computers in a shared race work these out for themselves, so the results must be the same
 * to the last bit: sums wrap at 32 bits, shifts round down, and things happen in the same order.
 *
 * A contact is 16 bytes: kind (low four bits), done (bit 4), corner, edge and width of the track
 * (a byte each, from the second on), then where it is (piece, section across and along), its
 * direction packed as three times ten bits, and the address of its corners. */
#include "native.h"

#define AT(k) self->at[k]
static inline s32 s16at(u32 a) { return (s32)(s16)rd16(a); }
static inline s32 axis(u32 packed, int i) { return (s32)(packed << (i == 0 ? 2 : i == 1 ? 12 : 22)) >> 22; }
static inline s32 dot(const s32 a[3], const u32 b[3]) { return (s32)((u32)a[0] * b[0] + (u32)a[1] * b[1] + (u32)a[2] * b[2]); }

/* 0x80022354: does the point (a place, radius at 0x40 and a movement at 0x14) reach the plane through a corner? */
static s32 reaches(u32 point, u32 corner, u32 packed, bool deep, s32 *t) {
    const s32 n[3] = {axis(packed, 0), axis(packed, 1), axis(packed, 2)};
    u32 d[3], v[3];
    for (int i = 0; i < 3; i++) d[i] = rd32(point + 8 + (u32)i * 4) - ((u32)s16at(corner + (u32)i * 2) << 8);
    const s32 size = (s32)rd16(point + 0x40), far = (s32)((u32)(dot(n, d) >> 8) - (u32)size);
    *t += 69;
    if (far < 0) {
        *t += 2;
        if (deep) { *t += 2; return 1; }
        *t += 4 + 2;
        return far >= -(size * 2);
    }
    for (int i = 0; i < 3; i++) v[i] = rd32(point + 0x14 + (u32)i * 4);
    const s32 speed = dot(n, v);
    *t += 41;
    if (speed >= 0) { *t += 1 + 2; return 0; }
    *t += 3;
    return (s32)((u32)(speed >> 8) + (u32)far) < 1;
}
static void reach(Cpu *c) {
    Native *const self = &contact_reach; NATIVE(*self);
    const u32 me = c->pc; s32 t = 0; TOP(0);
    c->r[2] = (u32)reaches(c->r[4], c->r[5], c->r[6], c->r[7] >> 31, &t);
    DONE;
}

/* 0x80021338: lists the surfaces close to a point, in the block of sections that it is above. */
static inline u32 across_by(u32 where, u32 k) { return (where & 0xFFFF00FFu) | (((where >> 8) + k & 0xFF) << 8); }
static inline u32 along_by(u32 where, u32 k) { return where + (k << 16); }
static void find(Cpu *c) {
    Native *const self = &contact_find; NATIVE(*self);
    const u32 me = c->pc, sp = c->r[29], point = c->r[4], block = c->r[5], car = c->r[6], deep = c->r[7], spot = rd32(sp + 0x10), lim = rd32(sp + 0x14);
    const u32 w0 = rd16(block), w1 = rd16(block + 4), piece = rd16(block + 2) & 0x7F, size = w1 & 0xFF;
    const int row = (int)(w0 & 0x3FF), col = (int)(w0 >> 10), rows = (int)(w1 >> 8 & 0xF), cols = (int)(w1 >> 12);
    const u32 p = rd32(rd32(AT(0)) + piece * 4), width = rd32(p + 8), planes = rd32(AT(1) + 0x1C), next = (width + 1) * 8;
    const u32 had = rd16(car + 0x130), home = piece | (u32)row << 16 | (u32)col << 8;
    const s32 limit = (s32)(size * size + lim) >> 6, within = (s32)lim >> 6;
    const s32 at[3] = {s16at(spot), s16at(spot + 2), s16at(spot + 4)};
    const bool quick = native_plain(&contact_reach);
    u32 count = had, corner = rd32(p + 0x20) + (u32)(row * (int)(width + 1) + col) * 8, entry = rd32(p + 0x50) + (u32)(row * (int)width + col) * 4;
    u32 best = c->r[15]; s32 nearest = 0x7FFFFFFF, hit = 0;
    u16 far[17 * 17]; s32 t = 0;
#define REACH(where, plane) do { \
        if (quick) { PAUSE(AT(2)); hit = reaches(point, where, plane, deep >> 31, &t); } \
        else { c->cyc -= t; t = 0; c->r[29] = sp - 0x2B8; hit = (s32)guest_call(c, AT(2), point, where, plane, deep); if (g_quit) return; c->r[29] = sp; } \
    } while (0)

    TOP(0); t += 165 + 1;
    for (int i = 0, k = 0; i <= rows; i++, t += 3) {             /* squares of the distances */
        u32 v = corner + (u32)i * next;
        TOP(0x174); t += 8;
        for (int j = 0; j <= cols; j++, k++, v += 8) {
            TOP(0x188);
            const s32 x = s16at(v) - at[0], y = s16at(v + 2) - at[1], z = s16at(v + 4) - at[2];
            s32 d = (s32)((u32)x * (u32)x + (u32)y * (u32)y + (u32)z * (u32)z) >> 6;
            t += 45 + 5;
            if (d >> 16) { t++; d = 0xFFFF; }
            far[k] = (u16)d;
        }
    }
    t += 10 + (rows ? 9 : 0);
    u32 where = home;
    for (int i = 0; i < rows; i++) {
        const u16 *f = far + i * (cols + 1);
        u32 last = 0xFFFFFFFFu;
        where = (where & 0xFFFF00FFu) | (home & 0xFF00);
        TOP(0x228); t += 17;
        for (int j = 0; j < cols; j++, f++, t += 24, where = across_by(where, 1), corner += 8, entry += 4) {
            s32 d = f[0]; u32 which = 0;                         /* the closest corner: 1 is across, 2 along */
            TOP(0x254); t += 12 + 15 + 8 + 8 + 8;
            if (f[1] < d) { t += 2; d = f[1]; which = 1; }
            if (f[cols + 1] < d) { t += 2; d = f[cols + 1]; which = 2; }
            if (f[cols + 2] < d) { t += 2; d = f[cols + 2]; which = 3; }
            if (d < nearest) { t += 17; best = along_by(across_by(where, which & 1), which >> 1); nearest = d; }
            if (limit < d) continue;
            const u32 flags = rd8(corner + width * 8 + 0x16), side = which & 1, end = which >> 1;
            int part = flags & 2 ? 2 : 1;                        /* cut into two triangles? */
            t += 9 + 2 + 6 + (part == 2);
            for (; part > 0; part--, t += 3) {
                TOP(0x364);
                u32 plane = rd32(entry) >> 18, from = corner, mark, kind;
                t += 16 + 17;
                if (!(flags & 2)) { t += 3 + 2; kind = 0; mark = side; if (end) { t += 2; mark += 1 + width; } }
                else {
                    t += 3 + 2;
                    if (flags & 4) {
                        if (part == 2) { t += 4; kind = 2; mark = 0; }
                        else { t += 5; kind = 3; mark = width + 2; from = corner + mark * 8; plane++; }
                    } else if (part == 2) { t += 4; kind = 5; mark = 1; from = corner + 8; }
                    else { t += 5; kind = 4; mark = width + 1; from = corner + mark * 8; plane++; }
                }
                const u32 way = rd32(planes + plane * 4);
                if (way != last) { t += 15; REACH(from, way); t += 25; }
                last = way;
                t += 7;
                if (hit != 1) continue;
                const u32 list = rd32(car + 0x128);
                bool known = false;
                t += 14;
                if (had) {                                       /* it may be there from another block */
                    t += 2;
                    for (u32 k = 0; k < had && !known; k++) {
                        TOP(0x494); t += 7;
                        if (rd32(list + k * 16 + 4) == where) { t += 8; known = (rd8(list + k * 16) & 0xF) == kind; }
                        if (known) { TOP(0x3E4); t += 2; } else t += 3;
                    }
                    t += 3;
                    if (count >= 64) break;
                    t += 8;
                } else { t += 3; if (count >= 64) break; }
                t += 4;
                if (known) continue;
                t += 9;
                if (within < d) {                                /* not close: only if it is on this side of both edges at the closest corner */
                    const u32 o = corner + (side + (end ? 1 + width : 0)) * 8;
                    const s32 v[3] = {s16at(o), s16at(o + 2), s16at(o + 4)}; const u32 w[3] = {(u32)(at[0] - v[0]), (u32)(at[1] - v[1]), (u32)(at[2] - v[2])};
                    u32 k = end ^ 1;
                    t += 2 + 45 + 53;
                    if (end) t += 2;
                    if (side) { t += 2; k += 1 + width; }
                    const u32 a = corner + k * 8; const s32 e[3] = {s16at(a) - v[0], s16at(a + 2) - v[1], s16at(a + 4) - v[2]};
                    if (dot(e, w) < 0) {
                        k = end; t += 10 + 52;
                        if (!side) { t += 7; k += 1 + width; }
                        const u32 b = corner + k * 8; const s32 g[3] = {s16at(b) - v[0], s16at(b + 2) - v[1], s16at(b + 4) - v[2]};
                        if (dot(g, w) < 0) continue;
                    }
                }
                const u32 o = list + count * 16;
                t += 14;
                count++;
                wr32(o, (rd32(o) & 0x00FF00F0u) | width << 24 | (mark & 0xFF) << 8 | kind); wr32(o + 4, where); wr32(o + 8, way); wr32(o + 12, corner);
            }
        }
        t += 25;
        where = along_by(where, 1); corner += next - (u32)cols * 8; entry += (width - (u32)cols) * 4;
    }

    t += 21;
    if (!(rd8(p + 4) & 1)) {                                     /* walls along both sides */
        const int ends[2] = {(int)rd8(p + 0x26), (int)width - (int)rd8(p + 0x27)};
        u32 o = rd32(car + 0x128) + count * 16;
        t += 18;
        for (int s = 0; s < 2; s++, t += 3) {
            TOP(0x760); t += 2;
            if (!s) { t += 7; if (col != ends[0]) { t += 2; continue; } }
            else { t += 12; if (col + cols != ends[1]) { t++; continue; } }
            u32 w = (home & 0xFFFF00FFu) | ((u32)ends[s] & 0xFF) << 8, heights = rd32(p + 0x38) + (u32)row * 4 + (u32)s * 2;
            u32 v = rd32(p + 0x20) + (u32)((row + 1) * (int)(width + 1) + (s ? -1 - ((int)width - ends[1]) : ends[0])) * 8;
            t += 28 + (s ? 12 : 11) + 17 + (rows ? 1 : 0);
            for (int i = 0; i < rows; i++, t += 19, heights += 4, w = along_by(w, 1), v += next) {
                const u32 plane = rd16(heights);
                TOP(0x82C); t += 2 + 6 + 3;
                if (plane == 0xFFFF) continue;
                const s32 up = at[1] - s16at(v + 2);
                t += 21;
                if (up > 0) { t += 9; if (limit < (s32)((u32)up * (u32)up) >> 6) continue; }
                const u32 way = rd32(planes + plane * 4);
                t += 26;
                REACH(v, way);
                t += 22;
                if (!hit) continue;
                t += 2;
                if (count >= 64) continue;
                t += 16;
                count++;
                wr32(o, (rd32(o) & 0x00FF00F0u) | width << 24 | 6u + (u32)s); wr32(o + 4, w); wr32(o + 8, way); wr32(o + 12, v);
                o += 16;
            }
            t++;
        }
    }
    t += 3 + 17 + 42;
    if (count > 64) { t++; count = 64; }
    wr16(car + 0x130, count);
    nearest = (s32)((u32)nearest << 6);
    if (nearest < (s32)rd32(car + 0x10C)) { t += 2; wr32(car + 0x10C, (u32)nearest); wr32(car + 0x108, best); }
    DONE;
}

/* 0x8001F814: where a moving point first touches one of those surfaces.
 * Surfaces that it passes beside lead on to the one on the other side of that edge. */
typedef struct { s32 x, y, z; } Point;
static inline Point point_at(u32 a) { return (Point){s16at(a), s16at(a + 2), s16at(a + 4)}; }
static void hit(Cpu *c) {
    Native *const self = &contact_hit; NATIVE(*self);
    enum { TOUCH = 1, INSIDE = 2, NEAR = 0x80000 };
    const u32 me = c->pc, sp = c->r[29], car = c->r[4], body = c->r[5], out = c->r[6], ask = c->r[7];
    const u32 n = rd16(car + 0x130), list = rd32(car + 0x128), size = rd16(body + 0x40);
    u32 left = n; s32 t = 0; TOP(0); t += 39 + (n ? 2 : 0);
    for (u32 i = 0; i < n; i++) {
        const u32 o = list + i * 16; u32 w = (rd32(o) & 0xFF00FFEFu) | 0x00FF0000u;
        TOP(0x80); t += 9 + 3;
        if ((s32)ask >> 24) { t += 9; if ((w & 0xF) >= 6) { t += 12; left--; w |= 0x10; } }
        wr32(o, w);
    }
    t += 7;
    if (!left) { t += 12 + 42; wr32(out + 0x1C, 0); c->r[2] = ask; DONE; }
    const s32 limit = (s32)(ask & 0x7FFFFF); const bool lone = (rd32(car) & 0x1FF) == 4;
    const u32 at[3] = {rd32(body + 8), rd32(body + 12), rd32(body + 16)}, move[3] = {rd32(body + 20), rd32(body + 24), rd32(body + 28)};
    s32 best = limit, when = limit, gz[3] = {0}; u32 result = 0, follow = 0, scan = 0, beside = 0, edge = 0; bool turned = false;
    t += 67;
    /* the original has the last edge in these registers, also for what it calls */
#define TURN do { if (turned) { gte_ctc2(c, 0, (u32)gz[0]); gte_ctc2(c, 2, (u32)gz[1]); gte_ctc2(c, 4, (u32)gz[2]); turned = false; } } while (0)
#define FINISH do { TURN; \
        t += 13 + 42; wr32(out + 0x1C, result); c->r[2] = (u32)best; DONE; } while (0)
    do {
        u32 o = follow;
        TOP(0x16C); t += 7;
        if (o) { t += 2; follow = 0; }
        else {
            o = list + scan++ * 16; t += 18;
            while (rd32(o) & 0x10) { TOP(0x1A8); t += 13; o += 16; scan++; }
        }
        const u32 head = rd32(o) | 0x10, kind = head & 0xF, packed = rd32(o + 8), where = rd32(o + 4), corners = rd32(o + 12), width = head >> 24;
        wr32(o, head); left--;
        const s32 dir[3] = {axis(packed, 0), axis(packed, 1), axis(packed, 2)};
        u32 from = corners, why = 0;
        t += 45 + 73 + 2;
        if (kind != 2) { t += 3; if (kind < 6) { t += 7; from += (head >> 8 & 0xFF) * 8; } }
        u32 d[3]; for (int i = 0; i < 3; i++) d[i] = at[i] - ((u32)s16at(from + (u32)i * 2) << 8);
        const s32 now = dot(dir, d) >> 8, gap = (s32)((u32)now - size);
        s32 later = 1; u32 p[3];
        if (gap <= 0) t += 2;
        else { t += 58; for (int i = 0; i < 3; i++) d[i] += move[i]; later = (s32)((u32)(dot(dir, d) >> 8) - size); }
        if (later >= 0) {
            t += 2;
            if (later < 256) {
                t += 2;
                if (gap < 256) {
                    t += 2;
                    if (gap <= 0) t += 2;
                    if (gap <= 0 && gap != later) { t += 3; why = INSIDE; when = 0; }
                    else { t += 13; if (!lone) { t++; why = NEAR; } }
                    t += 2;
                    if (!why) continue;
                    t += 45 + 1;
                    for (int i = 0; i < 3; i++) p[i] = (u32)((s32)(0u - (u32)dir[i] * (u32)now) >> 8);
                }
            }
        } else {
            const s32 a = (s32)((u32)gap << 16), b = (s32)((u32)gap - (u32)later);
            t += 24 + 3 + 4;
            if (!b) rs_break(c, c->pc);
            if (b == -1) { t += 2; if (a == INT32_MIN) rs_break(c, c->pc); }
            when = a / b;
            if (!when) { t += 2; why = INSIDE; }
            else { t += 12; if (when < best) { t++; why = TOUCH; } }
            if (why) {
                t += 48 + 4 + 1 + (size ? 40 : 0);
                for (int i = 0; i < 3; i++) p[i] = (u32)((s32)(move[i] * (u32)(when >> 8) - (u32)dir[i] * size) >> 8);
            }
        }
        t += 2;
        if (!why) continue;
        t += 3;
        if (why == NEAR) { t += 10 + 2; if (best < limit) continue; }
        else { t += 2; if (why == INSIDE) { t += 7; if (!best) { t += 11 + 2; if ((s32)rd32(out + 0x18) < gap) continue; } } }
        t += 2 + 30 + 7 + 7;
        for (int i = 0; i < 3; i++) p[i] += at[i];
        if (size) {                                              /* kept for where two surfaces meet, below */
            const u32 r = AT(0) + (o - list >> 4) * 40;
            t += 50;
            for (int i = 0; i < 3; i++) { wr32(r + (u32)i * 4, p[i]); wr32(r + 12 + (u32)i * 4, (u32)dir[i]); }
            wr32(r + 0x18, (u32)gap); wr32(r + 0x24, (u32)when);
        }

        /* The corners in turn, as far as this kind of surface has them: is the point on the inner side of every edge? */
        const u32 row = corners + width * 8;
        Point q[4]; bool three = false;
        if (kind < 8) t += 11;
        switch (kind) {
        default: t += 7; q[0] = point_at(corners); q[1] = point_at(corners + 8); q[2] = point_at(row + 16); q[3] = point_at(row + 8); break;
        case 2: t += 7; three = true; q[0] = point_at(row + 8); q[1] = point_at(corners); q[2] = point_at(corners + 8); q[3] = q[0]; break;
        case 3: t += 7; three = true; q[0] = point_at(corners + 8); q[1] = point_at(row + 16); q[2] = point_at(row + 8); q[3] = q[0]; break;
        case 4: t += 7; three = true; q[0] = point_at(row + 16); q[1] = point_at(row + 8); q[2] = point_at(corners); q[3] = q[0]; break;
        case 5: t += 7; three = true; q[0] = point_at(corners); q[1] = point_at(corners + 8); q[2] = point_at(row + 16); q[3] = q[0]; break;
        case 6: case 7: {                                        /* a wall: 512 high */
            const Point a = point_at(corners), b = point_at(kind == 6 ? corners - width * 8 - 8 : row + 8); Point ua = a, ub = b;
            ua.y = (s32)(s16)(a.y - 512); ub.y = (s32)(s16)(b.y - 512);
            if (kind == 6) { t += 29 + 1; q[0] = ub; q[1] = b; q[2] = a; q[3] = ua; } else { t += 28 + 1; q[0] = a; q[1] = ua; q[2] = ub; q[3] = b; }
            break;
        }
        }
        const s32 hx = (s32)p[0] >> 8, hy = (s32)p[1] >> 8, hz = (s32)p[2] >> 8;
        for (int i = 0; i < 4; i++) { q[i].x -= hx; q[i].y -= hy; q[i].z -= hz; }
        s32 out_of = -1;                                         /* the edge that it is beyond; a second one 16 times */
        t += 22;
        for (int i = 0; i < 4; i++) {
            static const u8 cost[4] = {2 + 34, 2 + 2 + 17 + 3, 2 + 2 + 2 + 15 + 3, 2 + 2 + 2 + 2 + 10};
            TOP(0x758);
            if (i == 3 && three) { t += 8; break; }
            t += cost[i] + 67;
            const Point *a = &q[i], *b = &q[i + 1 & 3];
            const s32 ax = (s16)a->x, ay = (s16)a->y, az = (s16)a->z, bx = (s16)b->x, by = (s16)b->y, bz = (s16)b->z;
            const u32 cross[3] = {(u32)(az * by) - (u32)(ay * bz), (u32)(ax * bz) - (u32)(az * bx), (u32)(ay * bx) - (u32)(ax * by)};
            gz[0] = b->x; gz[1] = b->y; gz[2] = b->z; turned = true;
            if (dot(dir, cross) < 0) {
                t += 7;
                if (out_of >= 0) { TOP(0x6D4); t += 3; out_of |= i << 4; break; }
                t += 2; out_of = i;
            }
            t += 4;
        }
        t += 3 + 2;
        if (kind >= 6) {                                         /* there is nothing above a wall */
            t += 3;
            if (kind == 6) { t += 3; if (out_of == 3) { t += 2; out_of = -1; } }
            else { t += 2; if (out_of == 1) { t++; out_of = -1; } }
        }
        bool touch = out_of < 0;
        if (!touch) {
            static const u8 turn[6] = {0, 0, 3, 1, 2, 0}, cost[6] = {15, 15, 16, 10, 17, 16};     /* edges are counted from another corner for each kind */
            const s32 by = kind < 6 ? turn[kind] : 0, second = out_of >> 4;
            beside++;
            t += (kind < 6 ? cost[kind] : 16) + 2 + 3;
            if (!second) {
                t += 2 + 1;
                if (out_of != 2) { t += 1 + 2; out_of = out_of + by & 3; }
                else { t += 2; if (!three) { t += 2; out_of = out_of + by & 3; } else { t += 3; out_of = (by & 1) + 4; } }
                edge = (u32)out_of;
            } else {
                t += 2; edge = (u32)out_of;
                if (three) { t += 3; if (second == 2) { t += 2; edge = 0x7F; } else { t += 7; edge = (u32)((out_of & 0xF) + by & 3) | (u32)(second + by & 3) << 4; } }
            }
            wr8(o + 2, edge);
            t += 7;
            if (size) continue;                                  /* a ball: what it touches beside a surface comes below */
            t += 7;
            if (!left) { t += 3; FINISH; }
            /* On to the surface beyond that edge, if that has not been looked at yet. */
            s32 col = (s32)(where << 16) >> 24, along = (s32)where >> 16; const u32 e1 = edge & 3, e2 = edge >> 4;
            t += 10 + 2 + 2 + 2 + 30;
            if (!(edge & 0xC)) {
                t += 2 * 7;
                if (e1 == 0) { t++; along--; } else if (e1 == 1) { t++; col++; } else if (e1 == 2) { t++; along++; } else { t++; col--; }
                if (e2 == 1) { t++; col++; } else if (e2 == 2) { t++; along++; } else if (e2 == 3) { t++; col--; }
            }
            if (col < 0) { t += 2; col = 0; }
            if ((s32)width < col) { t++; col = (s32)width; }
            if (kind >= 6) { t += 8; col = (s32)(where << 16) >> 24; }
            const u32 there = (where & 0xFF) | ((u32)col & 0xFF) << 8 | (u32)along << 16;
            follow = 0;
            u32 k = 0;
            t += 2;
            for (; k < n; k++) {
                const u32 b = list + k * 16;
                TOP(0xB84); t += 11;
                if (rd32(b + 4) == there) {
                    t += 13;
                    if (!(rd32(b) & 0x10)) { follow = b; break; }
                    const s32 m = (s32)(s8)rd8(b + 2); s32 extra = 1;
                    t += 9;
                    if (m >= 0) {                                /* beyond that one too: it is the edge between the two */
                        t += 2;
                        if (edge >= 16) {
                            t += 3;
                            if (m < 4) {
                                t += 4; if ((u32)(m + 2 & 3) == edge >> 4) { touch = true; break; }
                                t += 2; if ((u32)(m + 2 & 3) == (edge & 0xF)) { touch = true; break; }
                                extra = 2;
                            }
                        } else if (edge >= 4) {
                            t += 2 + 4; if (m - (s32)edge == 1) { touch = true; break; }
                            t += 2; if (m - (s32)edge == -1) { touch = true; break; }
                            extra = 2;
                        } else {
                            t += 2 + 3; if ((s32)(edge + 2 & 3) == m >> 4) { touch = true; break; }
                            t += 2; if ((s32)(edge + 2 & 3) == (m & 0xF)) { touch = true; break; }
                        }
                    }
                    t += extra;
                } else t++;
                t += 8;
            }
            if (!touch) { t += 2; if (k == n) t++; continue; }
        }

        TOP(0x9C4);
        for (int i = 0; i < 3; i++) { wr32(out + 0xC + (u32)i * 4, (u32)dir[i] << 8); wr32(out + (u32)i * 4, p[i]); }
        wr32(out + 0x18, (u32)gap); wr32(out + 0x20, where);
        best = when; result = why;
        t += 61;
        if (kind >= 6) {
            t += 13;
            if (!lone) {
                t += 6; c->cyc -= t; t = 0;
                c->r[29] = sp - 0xD0; TURN; guest_call(c, AT(2), out, corners, 0, 0); if (g_quit) return;
                c->r[29] = sp;
            }
        }
        t += 7;
        if (!size) FINISH;
        t += 7;
    } while (t += 7, left);
    t += 4 + 3;
    if (!size) FINISH;
    t += 7;
    if (!beside) FINISH;

    /* A ball beside two surfaces that meet touches the edge between them. */
    t += 10 + 2;
    for (u32 i = 0; i < n; i++, t += 3) {
        const u32 o = list + i * 16;
        TOP(0xCA8); t += 7;
        if (!beside) break;
        const s32 m = (s32)(s8)rd8(o + 2);
        t += 7;
        if (m < 0) { t++; continue; }
        t += 3; beside--;
        if (m >= 6) { t++; continue; }
        static const u8 back[6] = {2, 3, 0, 1, 5, 4}, cost[6] = {3, 9, 3, 9, 2, 1};
        const u32 where = rd32(o + 4), want = back[m]; const bool ground = (rd8(o) & 0xF) < 6;
        s32 col = (s32)(where << 16) >> 24, along = (s32)where >> 16; u32 other = 0; bool meet = false;
        t += 10 + 9 + cost[m];
        if (m == 0) along--; else if (m == 2) along++;
        else if (m == 1 || m == 3) { if (ground) { t += 2; col += m == 1 ? 1 : -1; } }
        if (ground) {
            t += 9 + 2;
            if (along < 0) meet = true;
            else {
                t += 25;
                if (along >= (s32)rd32(rd32(rd32(rd32(AT(4))) + (where & 0xFF) * 4) + 0xC)) meet = true;
                else t += 2;
            }
        } else {
            if (m != 1 && m != 3) t += 9;
            t += 2;
            if (!m) { t++; continue; }
            t += 2;
            if (m == 2) { t++; continue; }
            t++;
        }
        if (!meet) {
            const u32 there = (where & 0xFF) | (u32)along << 16 | ((u32)col & 0xFF) << 8;
            t += 14;
            for (u32 k = 0; k < n && !meet; k++) {
                const u32 b = list + k * 16;
                TOP(0xDFC); t += 7;
                if (rd32(b + 4) != there) { t += 1 + 2; continue; }
                t += 2;
                if (k == i) { t += 1 + 2; continue; }
                const s32 w = (s32)(s8)rd8(b + 2);
                t += 10;
                if (w >= 16) { t += 3; if ((u32)(w >> 4) == want) { meet = true; other = b; break; } }
                t += 2;
                if ((u32)(w & 0xF) == want) { meet = true; other = b; break; }
                t += 2;
            }
            if (!meet) { t++; continue; }
        }
        t += 18; c->cyc -= t; t = 2;
        const u32 fp = sp - 0xD0;
        wr32(fp + 0x40, (u32)best); wr32(fp + 0x44, result);
        wr32(fp + 0x10, o); wr32(fp + 0x14, other); wr32(fp + 0x18, list);
        c->r[29] = fp; TURN; guest_call(c, AT(5), body, out, fp + 0x40, fp + 0x44); if (g_quit) return;
        c->r[29] = sp;
        best = (s32)rd32(fp + 0x40); result = rd32(fp + 0x44);
    }
    FINISH;
}

Native contact_reach = {.addr = 0x80022354, .size = 0xFC, .hash = 0x786E3759, .fn = reach};
Native contact_find = {.addr = 0x80021338, .size = 0x9C4, .hash = 0x0D51E93E, .fn = find};
Native contact_hit = {.addr = 0x8001F814, .size = 0xEC8, .hash = 0x5FBAC92A, .table = 1, .entries = 14, .fn = hit};
