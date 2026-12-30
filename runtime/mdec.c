/* Motion decoder. Output is decoded eagerly into a queue drained by DMA1. */
#include "runtime.h"
#include <stdlib.h>

static u8 qy[64], quv[64]; static s16 scale[64];
static u32 cmd; static int need;
static u16 *in; static size_t n_in, cap_in;
static u8 *out; static size_t n_out, p_out, cap_out;
static int depth, sgn, bit15, tbl_pos;
static const u8 zz[64] = {0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63};

static void emit(u8 b) {
    if (n_out == cap_out) { cap_out = cap_out ? cap_out * 2 : 1 << 20; out = realloc(out, cap_out); if (!out) rs_fatal("out of memory"); }
    out[n_out++] = b;
}
static s32 sx10(u32 v) { return (s32)(v << 22) >> 22; }

static bool block(size_t *p, s32 *b, const u8 *q) {
    memset(b, 0, 64 * sizeof *b);
    while (*p < n_in && in[*p] == 0xFE00) ++*p;
    if (*p >= n_in) return false;
    u16 w = in[(*p)++];
    int qs = w >> 10, k = 0;
    s32 v = sx10(w & 0x3FF) * (qs ? q[0] : 2);
    for (;;) {
        v = v < -0x400 ? -0x400 : v > 0x3FF ? 0x3FF : v;
        b[qs ? zz[k] : k] = v;
        if (*p >= n_in) return false;
        w = in[(*p)++];
        k += (w >> 10) + 1;
        if (k > 63) break;
        v = qs ? (sx10(w & 0x3FF) * q[k] * qs + 4) >> 3 : sx10(w & 0x3FF) * 2;
    }
    s32 t[64];
    for (int pass = 0; pass < 2; pass++) {               /* separable IDCT with the uploaded matrix */
        for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++) {
            s64 s = 0;
            for (int z = 0; z < 8; z++) s += (s64)(pass ? t[y + z * 8] : b[y + z * 8]) * (scale[x + z * 8] / 8);
            s = (s + 0xFFF) >> 13;
            if (pass) b[x + y * 8] = (s32)s; else t[x + y * 8] = (s32)s;
        }
    }
    for (int i = 0; i < 64; i++) { s32 x = (s32)(b[i] << 23) >> 23; (void)x; b[i] = b[i] < -128 ? -128 : b[i] > 127 ? 127 : b[i]; }
    return true;
}
/* Decodes every complete macroblock received so far and keeps the remainder. */
static void decode_all(void) {
    size_t p = 0, done = 0;
    static s32 cr[64], cb[64], y[4][64];
    if (p_out == n_out) p_out = n_out = 0;
    if (depth < 2) {
        while (block(&p, y[0], qy)) {
            done = p;
            for (int i = 0; i < 64; i += depth ? 1 : 2) {
                int a = y[0][i] + (sgn ? 0 : 128);
                if (depth) emit((u8)a); else emit((u8)((a & 0xFF) >> 4 | (((y[0][i + 1] + (sgn ? 0 : 128)) & 0xFF) & 0xF0)));
            }
        }
    } else while (block(&p, cr, quv) && block(&p, cb, quv) && block(&p, y[0], qy) && block(&p, y[1], qy) && block(&p, y[2], qy) && block(&p, y[3], qy)) {
        done = p;
        for (int py = 0; py < 16; py++) for (int px = 0; px < 16; px++) {
            s32 r = cr[px / 2 + py / 2 * 8], b = cb[px / 2 + py / 2 * 8], l = y[(py >> 3) * 2 + (px >> 3)][(px & 7) + (py & 7) * 8];
            s32 k[3] = {l + (s32)(1.402 * r), l + (s32)(-0.3437 * b - 0.7143 * r), l + (s32)(1.772 * b)};
            for (int i = 0; i < 3; i++) { k[i] = k[i] < -128 ? -128 : k[i] > 127 ? 127 : k[i]; if (!sgn) k[i] += 128; k[i] &= 0xFF; }
            if (depth == 2) { emit((u8)k[0]); emit((u8)k[1]); emit((u8)k[2]); }
            else { u16 h = (u16)(k[0] >> 3 | k[1] >> 3 << 5 | k[2] >> 3 << 10 | bit15 << 15); emit((u8)h); emit((u8)(h >> 8)); }
        }
    }
    memmove(in, in + done, (n_in - done) * 2);
    n_in -= done;
}
static void feed(u32 w) {
    if (need == 0) {
        cmd = w >> 29;
        depth = w >> 27 & 3; sgn = w >> 26 & 1; bit15 = w >> 25 & 1;
        tbl_pos = 0;
        need = cmd == 1 ? (int)(w & 0xFFFF) : cmd == 2 ? (w & 1 ? 32 : 16) : cmd == 3 ? 32 : 0;
        return;
    }
    need--;
    if (cmd == 1) {
        if (n_in + 2 > cap_in) { cap_in = cap_in ? cap_in * 2 : 1 << 16; in = realloc(in, cap_in * 2); if (!in) rs_fatal("out of memory"); }
        in[n_in++] = (u16)w; in[n_in++] = (u16)(w >> 16);
        if (!need) { decode_all(); n_in = 0; }
    } else if (cmd == 2) { for (int i = 0; i < 4; i++, tbl_pos++) (tbl_pos < 64 ? qy : quv)[tbl_pos & 63] = (u8)(w >> (8 * i)); }
    else if (cmd == 3) { scale[tbl_pos++ & 63] = (s16)w; scale[tbl_pos++ & 63] = (s16)(w >> 16); }
}
void mdec_reset(void) { need = 0; n_in = n_out = p_out = 0; cmd = 0; }
void mdec_wr(u32 a, u32 v) { if (a & 4) { if (v & 0x80000000u) mdec_reset(); } else feed(v); }
size_t mdec_available(void) { return (n_out - p_out) / 4; }
static u32 take(void) { u32 v = 0; if (n_out - p_out >= 4) { memcpy(&v, out + p_out, 4); p_out += 4; } return v; }
u32 mdec_rd(u32 a) {
    if (!(a & 4)) return take();
    return (p_out == n_out ? 1u << 31 : 0) | (need ? 1u << 29 : 0) | 1u << 28 | (p_out != n_out ? 1u << 27 : 0) | (u32)depth << 25 | (u32)sgn << 24 | (u32)bit15 << 23 | (u32)((need - 1) & 0xFFFF);
}
void mdec_dma_in(u32 m, u32 words) { for (u32 i = 0; i < words; i++, m += 4) { u32 w; memcpy(&w, g_ram + (m & 0x1FFFFC), 4); feed(w); } if (n_in) decode_all(); }
void mdec_dma_out(u32 m, u32 words) { for (u32 i = 0; i < words; i++, m += 4) { u32 w = take(); memcpy(g_ram + (m & 0x1FFFFC), &w, 4); } }
