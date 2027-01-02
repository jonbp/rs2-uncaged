/* Geometry Transformation Engine (COP2), bit-exact integer model. */
#include "runtime.h"

#define FLAG c->gc[31]
#define MAC(n) c->gd[24 + (n)]
#define IR(n) c->gd[8 + (n)]
#define SX16(v) ((s32)(s16)(v))

/* (0x40000 / (i + 0x100) + 1) / 2 - 0x101 */
static const u8 unr[257] = {
    0xFF,0xFD,0xFB,0xF9,0xF7,0xF5,0xF3,0xF1,0xEF,0xEE,0xEC,0xEA,0xE8,0xE6,0xE4,0xE3,
    0xE1,0xDF,0xDD,0xDC,0xDA,0xD8,0xD6,0xD5,0xD3,0xD1,0xD0,0xCE,0xCD,0xCB,0xC9,0xC8,
    0xC6,0xC5,0xC3,0xC1,0xC0,0xBE,0xBD,0xBB,0xBA,0xB8,0xB7,0xB5,0xB4,0xB2,0xB1,0xB0,
    0xAE,0xAD,0xAB,0xAA,0xA9,0xA7,0xA6,0xA4,0xA3,0xA2,0xA0,0x9F,0x9E,0x9C,0x9B,0x9A,
    0x99,0x97,0x96,0x95,0x94,0x92,0x91,0x90,0x8F,0x8D,0x8C,0x8B,0x8A,0x89,0x87,0x86,
    0x85,0x84,0x83,0x82,0x81,0x7F,0x7E,0x7D,0x7C,0x7B,0x7A,0x79,0x78,0x77,0x75,0x74,
    0x73,0x72,0x71,0x70,0x6F,0x6E,0x6D,0x6C,0x6B,0x6A,0x69,0x68,0x67,0x66,0x65,0x64,
    0x63,0x62,0x61,0x60,0x5F,0x5E,0x5D,0x5D,0x5C,0x5B,0x5A,0x59,0x58,0x57,0x56,0x55,
    0x54,0x53,0x53,0x52,0x51,0x50,0x4F,0x4E,0x4D,0x4D,0x4C,0x4B,0x4A,0x49,0x48,0x48,
    0x47,0x46,0x45,0x44,0x43,0x43,0x42,0x41,0x40,0x3F,0x3F,0x3E,0x3D,0x3C,0x3C,0x3B,
    0x3A,0x39,0x39,0x38,0x37,0x36,0x36,0x35,0x34,0x33,0x33,0x32,0x31,0x31,0x30,0x2F,
    0x2E,0x2E,0x2D,0x2C,0x2C,0x2B,0x2A,0x2A,0x29,0x28,0x28,0x27,0x26,0x26,0x25,0x24,
    0x24,0x23,0x22,0x22,0x21,0x20,0x20,0x1F,0x1E,0x1E,0x1D,0x1D,0x1C,0x1B,0x1B,0x1A,
    0x19,0x19,0x18,0x18,0x17,0x16,0x16,0x15,0x15,0x14,0x14,0x13,0x12,0x12,0x11,0x11,
    0x10,0x0F,0x0F,0x0E,0x0E,0x0D,0x0D,0x0C,0x0C,0x0B,0x0A,0x0A,0x09,0x09,0x08,0x08,
    0x07,0x07,0x06,0x06,0x05,0x05,0x04,0x04,0x03,0x03,0x02,0x02,0x01,0x01,0x00,0x00,
    0x00,
};

static inline s64 chk44(Cpu *c, int n, s64 v) {
    if (v > 0x7FFFFFFFFFFll) FLAG |= 1u << (31 - n);
    else if (v < -0x80000000000ll) FLAG |= 1u << (28 - n);
    return (s64)((u64)v << 20) >> 20;
}
static inline void set_ir(Cpu *c, int n, s32 v, int lm) {
    s32 lo = lm ? 0 : -0x8000;
    if (v < lo) { v = lo; FLAG |= 1u << (25 - n); }
    else if (v > 0x7FFF) { v = 0x7FFF; FLAG |= 1u << (25 - n); }
    IR(n) = (u32)v;
}
static inline void set_mac(Cpu *c, int n, s64 v, int sf) { MAC(n) = (u32)(s32)(chk44(c, n, v) >> sf); }
static inline void mac_ir(Cpu *c, int n, s64 v, int sf, int lm) {
    set_mac(c, n, v, sf);
    set_ir(c, n, (s32)MAC(n), lm);
}
static inline s32 set_mac0(Cpu *c, s64 v) {
    if (v > 0x7FFFFFFFll) FLAG |= 1u << 16;
    else if (v < -0x80000000ll) FLAG |= 1u << 15;
    MAC(0) = (u32)v;
    return (s32)v;
}
static inline u32 sat(Cpu *c, s32 v, s32 lo, s32 hi, int bit) {
    if (v < lo) { FLAG |= 1u << bit; return (u32)lo; }
    if (v > hi) { FLAG |= 1u << bit; return (u32)hi; }
    return (u32)v;
}
static inline void push_sz(Cpu *c, s32 z) {
    c->gd[16] = c->gd[17]; c->gd[17] = c->gd[18]; c->gd[18] = c->gd[19];
    c->gd[19] = sat(c, z, 0, 0xFFFF, 18);
}
static void push_rgb(Cpu *c) {
    u32 r = sat(c, (s32)MAC(1) >> 4, 0, 255, 21), g = sat(c, (s32)MAC(2) >> 4, 0, 255, 20), b = sat(c, (s32)MAC(3) >> 4, 0, 255, 19);
    c->gd[20] = c->gd[21]; c->gd[21] = c->gd[22];
    c->gd[22] = r | g << 8 | b << 16 | (c->gd[6] & 0xFF000000u);
}

/* 3x3 matrix held in five control registers from `base`. */
static inline s32 mat(const Cpu *c, int base, int row, int col) {
    int k = row * 3 + col;
    u32 w = c->gc[base + k / 2];
    return k & 1 ? (s32)(s16)(w >> 16) : (s32)(s16)w;
}
static inline void get_v(const Cpu *c, int n, s32 v[3]) {
    if (n == 3) { v[0] = SX16(IR(1)); v[1] = SX16(IR(2)); v[2] = SX16(IR(3)); return; }
    v[0] = SX16(c->gd[n * 2]); v[1] = SX16(c->gd[n * 2] >> 16); v[2] = SX16(c->gd[n * 2 + 1]);
}
static void mul_mv(Cpu *c, int mbase, const s32 v[3], int tbase, int sf, int lm) {
    for (int i = 0; i < 3; i++) {
        s64 t = tbase >= 0 ? (s64)(s32)c->gc[tbase + i] << 12 : 0;
        t = chk44(c, i + 1, t + (s64)mat(c, mbase, i, 0) * v[0]);
        t = chk44(c, i + 1, t + (s64)mat(c, mbase, i, 1) * v[1]);
        mac_ir(c, i + 1, t + (s64)mat(c, mbase, i, 2) * v[2], sf, lm);
    }
}

static u32 divide(Cpu *c, u32 h, u32 sz) {
    if (h >= sz * 2) { FLAG |= 1u << 17; return 0x1FFFF; }
    int z = __builtin_clz(sz) - 16;
    u64 n = (u64)h << z;
    u32 d = sz << z;
    u32 u = unr[(d - 0x7FC0) >> 7] + 0x101;
    d = (0x2000080 - d * u) >> 8;
    d = (0x0000080 + d * u) >> 8;
    n = (n * d + 0x8000) >> 16;
    return n > 0x1FFFF ? 0x1FFFF : (u32)n;
}

static void rtp(Cpu *c, int n, int sf, int lm, int last) {
    s32 v[3];
    s64 m[3];
    get_v(c, n, v);
    for (int i = 0; i < 3; i++) {
        s64 t = chk44(c, i + 1, ((s64)(s32)c->gc[5 + i] << 12) + (s64)mat(c, 0, i, 0) * v[0]);
        t = chk44(c, i + 1, t + (s64)mat(c, 0, i, 1) * v[1]);
        m[i] = chk44(c, i + 1, t + (s64)mat(c, 0, i, 2) * v[2]);
        MAC(i + 1) = (u32)(s32)(m[i] >> sf);
    }
    set_ir(c, 1, (s32)MAC(1), lm);
    set_ir(c, 2, (s32)MAC(2), lm);
    /* IR3's saturation flag is computed from the sf=1 value even when sf=0. */
    s32 z = (s32)(m[2] >> 12);
    if (z < -0x8000 || z > 0x7FFF) FLAG |= 1u << 22;
    s32 i3 = (s32)MAC(3), lo = lm ? 0 : -0x8000;
    IR(3) = (u32)(i3 < lo ? lo : i3 > 0x7FFF ? 0x7FFF : i3);
    push_sz(c, z);
    u32 q = divide(c, c->gc[26] & 0xFFFF, c->gd[19]);
    s64 fx = (s64)(s32)IR(1) * q + (s32)c->gc[24], fy = (s64)(s32)IR(2) * q + (s32)c->gc[25];
    s32 sx = set_mac0(c, fx) >> 16, sy = set_mac0(c, fy) >> 16;
    c->gd[12] = c->gd[13]; c->gd[13] = c->gd[14];
    u32 ux = sat(c, sx, -0x400, 0x3FF, 14), uy = sat(c, sy, -0x400, 0x3FF, 13);
    c->gd[14] = (ux & 0xFFFF) | uy << 16;
    prov_vertex(c, v, n == 0 ? c->v0src : 0, n == 0 && last);
    if (last) {
        s64 p = (s64)SX16(c->gc[27]) * q + (s32)c->gc[28];
        set_mac0(c, p);
        IR(0) = sat(c, (s32)(p >> 12) , 0, 0x1000, 12);
    }
}

bool gte_lens(const Cpu *c, GteLens *l) {
    for (int i = 0; i < 9; i++) l->m[i] = mat(c, 0, i / 3, i % 3);
    for (int i = 0; i < 3; i++) {
        s32 t = (s32)c->gc[5 + i];
        if (t > 0x7FF00000 || t < -0x7FF00000) return false;     /* the sums below cannot leave the GTE's 44 bits */
        l->t[i] = (s64)t << 12;
    }
    l->ox = (s32)c->gc[24]; l->oy = (s32)c->gc[25]; l->h = c->gc[26] & 0xFFFF;
    return true;
}
static inline s32 within(s32 v, s32 lo, s32 hi) { return v < lo ? lo : v > hi ? hi : v; }
u32 gte_corner(Cpu *c, const GteLens *l, const u8 *at, u32 src, u32 *z) {
    s16 in[3]; memcpy(in, at, sizeof in);
    const s32 v[3] = {in[0], in[1], in[2]}; s32 k[3];
    for (int i = 0; i < 3; i++) k[i] = (s32)((l->t[i] + (s64)l->m[i * 3] * v[0] + (s64)l->m[i * 3 + 1] * v[1] + (s64)l->m[i * 3 + 2] * v[2]) >> 12);
    u32 sz = (u32)within(k[2], 0, 0xFFFF), q = 0x1FFFF;
    if (l->h < sz * 2) {                                         /* as in divide() */
        int s = __builtin_clz(sz) - 16;
        u32 d = sz << s, u = unr[(d - 0x7FC0) >> 7] + 0x101;
        d = (0x2000080 - d * u) >> 8; d = (0x0000080 + d * u) >> 8;
        u64 n = (((u64)l->h << s) * d + 0x8000) >> 16;
        if (n < q) q = (u32)n;
    }
    s32 x = (s32)(u32)((s64)within(k[0], -0x8000, 0x7FFF) * q + l->ox) >> 16, y = (s32)(u32)((s64)within(k[1], -0x8000, 0x7FFF) * q + l->oy) >> 16;
    c->gd[19] = *z = sz;
    c->gd[14] = ((u32)within(x, -0x400, 0x3FF) & 0xFFFF) | (u32)within(y, -0x400, 0x3FF) << 16;
    prov_vertex(c, v, src, true);
    return c->gd[14];
}

static void interp(Cpu *c, s32 r, s32 g, s32 b, int sf, int lm) {
    /* [MAC] = [r,g,b] + ([FC] - [r,g,b]) * IR0 */
    s32 in[3] = {r, g, b};
    for (int i = 0; i < 3; i++)
        mac_ir(c, i + 1, ((s64)(s32)c->gc[21 + i] << 12) - in[i], sf, 0);
    for (int i = 0; i < 3; i++)
        mac_ir(c, i + 1, (s64)(s32)IR(i + 1) * (s32)IR(0) + in[i], sf, lm);
}
static void light(Cpu *c, int n, int sf, int lm) {
    s32 v[3];
    get_v(c, n, v);
    mul_mv(c, 8, v, -1, sf, lm);
    get_v(c, 3, v);
    mul_mv(c, 16, v, 13, sf, lm);
}
static void colour_mul(Cpu *c, s32 out[3]) {
    for (int i = 0; i < 3; i++)
        out[i] = (s32)((c->gd[6] >> (8 * i)) & 0xFF) * (s32)IR(i + 1) * 16;
}
static void nccx(Cpu *c, int n, int depth, int sf, int lm) {
    s32 k[3];
    if (n >= 0) light(c, n, sf, lm);
    else { s32 v[3]; get_v(c, 3, v); mul_mv(c, 16, v, 13, sf, lm); }
    colour_mul(c, k);
    if (depth) interp(c, k[0], k[1], k[2], sf, lm);
    else for (int i = 0; i < 3; i++) mac_ir(c, i + 1, k[i], sf, lm);
    push_rgb(c);
}

void gte_op(Cpu *c, u32 cmd) {
    int sf = (cmd >> 19 & 1) * 12, lm = cmd >> 10 & 1;
    s32 v[3];
    FLAG = 0;
    switch (cmd & 0x3F) {
    case 0x01: rtp(c, 0, sf, lm, 1); break;
    case 0x30: rtp(c, 0, sf, lm, 0); rtp(c, 1, sf, lm, 0); rtp(c, 2, sf, lm, 1); break;
    case 0x06: {                                              /* NCLIP */
        s64 x0 = SX16(c->gd[12]), y0 = SX16(c->gd[12] >> 16), x1 = SX16(c->gd[13]), y1 = SX16(c->gd[13] >> 16),
            x2 = SX16(c->gd[14]), y2 = SX16(c->gd[14] >> 16);
        s32 area = set_mac0(c, x0 * (y1 - y2) + x1 * (y2 - y0) + x2 * (y0 - y1));
        if (g_exact_cull) MAC(0) = (u32)prov_facing(c, area);
        break;
    }
    case 0x0C: {                                              /* OP */
        s32 d1 = mat(c, 0, 0, 0), d2 = mat(c, 0, 1, 1), d3 = mat(c, 0, 2, 2);
        s32 a = (s32)IR(1), b = (s32)IR(2), e = (s32)IR(3);
        mac_ir(c, 1, (s64)e * d2 - (s64)b * d3, sf, lm);
        mac_ir(c, 2, (s64)a * d3 - (s64)e * d1, sf, lm);
        mac_ir(c, 3, (s64)b * d1 - (s64)a * d2, sf, lm);
        break;
    }
    case 0x10:                                                /* DPCS */
        interp(c, (c->gd[6] & 0xFF) << 16, (c->gd[6] >> 8 & 0xFF) << 16, (c->gd[6] >> 16 & 0xFF) << 16, sf, lm);
        push_rgb(c);
        break;
    case 0x2A:                                                /* DPCT */
        for (int i = 0; i < 3; i++) {
            u32 k = c->gd[20];
            interp(c, (k & 0xFF) << 16, (k >> 8 & 0xFF) << 16, (k >> 16 & 0xFF) << 16, sf, lm);
            push_rgb(c);
        }
        break;
    case 0x11: interp(c, (s32)IR(1) << 12, (s32)IR(2) << 12, (s32)IR(3) << 12, sf, lm); push_rgb(c); break;
    case 0x29: { s32 k[3]; colour_mul(c, k); interp(c, k[0], k[1], k[2], sf, lm); push_rgb(c); break; }
    case 0x12: {                                              /* MVMVA */
        static const s8 mb[4] = {0, 8, 16, -1}, tb[4] = {5, 13, 21, -1};
        int mx = cmd >> 17 & 3, vx = cmd >> 15 & 3, cv = cmd >> 13 & 3;
        get_v(c, vx, v);
        if (mx == 3) {                                        /* documented garbage matrix */
            s32 r = (s32)(c->gd[6] & 0xFF) << 4, m[3][3] = {{-r, r, (s32)IR(0)},
                {mat(c, 0, 0, 2), mat(c, 0, 0, 2), mat(c, 0, 0, 2)}, {mat(c, 0, 1, 1), mat(c, 0, 1, 1), mat(c, 0, 1, 1)}};
            for (int i = 0; i < 3; i++)
                mac_ir(c, i + 1, (tb[cv] >= 0 ? (s64)(s32)c->gc[tb[cv] + i] << 12 : 0) +
                       (s64)m[i][0] * v[0] + (s64)m[i][1] * v[1] + (s64)m[i][2] * v[2], sf, lm);
        } else if (cv == 2) {                                 /* far-colour bug: first column is lost */
            for (int i = 0; i < 3; i++) {
                s64 t = chk44(c, i + 1, ((s64)(s32)c->gc[21 + i] << 12) + (s64)mat(c, mb[mx], i, 0) * v[0]);
                set_ir(c, i + 1, (s32)(t >> sf), 0);
                t = chk44(c, i + 1, (s64)mat(c, mb[mx], i, 1) * v[1]);
                mac_ir(c, i + 1, t + (s64)mat(c, mb[mx], i, 2) * v[2], sf, lm);
            }
        } else mul_mv(c, mb[mx], v, tb[cv], sf, lm);
        break;
    }
    case 0x13: nccx(c, 0, 1, sf, lm); break;                  /* NCDS */
    case 0x16: for (int i = 0; i < 3; i++) nccx(c, i, 1, sf, lm); break;
    case 0x1B: nccx(c, 0, 0, sf, lm); break;                  /* NCCS */
    case 0x3F: for (int i = 0; i < 3; i++) nccx(c, i, 0, sf, lm); break;
    case 0x14: nccx(c, -1, 1, sf, lm); break;                 /* CDP */
    case 0x1C: nccx(c, -1, 0, sf, lm); break;                 /* CC */
    case 0x1E: light(c, 0, sf, lm); push_rgb(c); break;       /* NCS */
    case 0x20: for (int i = 0; i < 3; i++) { light(c, i, sf, lm); push_rgb(c); } break;
    case 0x28: for (int i = 1; i <= 3; i++) mac_ir(c, i, (s64)(s32)IR(i) * (s32)IR(i), sf, lm); break;
    case 0x2D: {                                              /* AVSZ3 */
        s32 m = set_mac0(c, (s64)SX16(c->gc[29]) * (c->gd[17] + c->gd[18] + c->gd[19]));
        c->gd[7] = sat(c, m >> 12, 0, 0xFFFF, 18);
        break;
    }
    case 0x2E: {                                              /* AVSZ4 */
        s32 m = set_mac0(c, (s64)SX16(c->gc[30]) * (c->gd[16] + c->gd[17] + c->gd[18] + c->gd[19]));
        c->gd[7] = sat(c, m >> 12, 0, 0xFFFF, 18);
        break;
    }
    case 0x3D: for (int i = 1; i <= 3; i++) mac_ir(c, i, (s64)(s32)IR(0) * (s32)IR(i), sf, lm); push_rgb(c); break;
    case 0x3E:
        for (int i = 1; i <= 3; i++) mac_ir(c, i, ((s64)(s32)MAC(i) << sf) + (s64)(s32)IR(0) * (s32)IR(i), sf, lm);
        push_rgb(c);
        break;
    default: rs_log("gte: unknown op %#x\n", cmd); break;
    }
    if (FLAG & 0x7F87E000u) FLAG |= 0x80000000u;
}

u32 gte_mfc2(Cpu *c, int n) {
    switch (n) {
    case 1: case 3: case 5: case 8: case 9: case 10: case 11: return (u32)SX16(c->gd[n]);
    case 7: case 16: case 17: case 18: case 19: return c->gd[n] & 0xFFFF;
    case 15: return c->gd[14];
    case 28: case 29: {
        u32 o = 0;
        for (int i = 0; i < 3; i++) {
            s32 v = SX16(IR(i + 1)) >> 7;
            o |= (u32)(v < 0 ? 0 : v > 31 ? 31 : v) << (5 * i);
        }
        return o;
    }
    default: return c->gd[n];
    }
}
void gte_mtc2(Cpu *c, int n, u32 v) {
    switch (n) {
    case 15: c->gd[12] = c->gd[13]; c->gd[13] = c->gd[14]; c->gd[14] = v; c->gt[0] = c->gt[1]; c->gt[1] = c->gt[2]; c->gt[2] = 0; break;
    case 28: for (int i = 0; i < 3; i++) IR(i + 1) = (v >> (5 * i) & 0x1F) << 7; c->gd[28] = v; break;
    case 30: c->gd[30] = v; { u32 t = (s32)v < 0 ? ~v : v; c->gd[31] = t ? (u32)__builtin_clz(t) : 32; } break;
    case 29: case 31: break;
    case 8: case 9: case 10: case 11: c->gd[n] = (u32)SX16(v); break;
    case 7: case 16: case 17: case 18: case 19: c->gd[n] = v & 0xFFFF; break;
    default: c->gd[n] = v; break;
    }
}
void gte_ctc2(Cpu *c, int n, u32 v) {
    if ((n < 8 || (n >= 24 && n <= 26)) && c->gc[n] != v) g_prov_dirty = true;
    switch (n) {
    case 4: case 12: case 20: case 27: case 29: case 30: v = (u32)SX16(v); break;
    case 26: v = (u32)SX16(v); break;    /* H reads back sign-extended (hardware quirk) */
    case 31: v &= 0x7FFFF000u; if (v & 0x7F87E000u) v |= 0x80000000u; break;
    }
    c->gc[n] = v;
}
