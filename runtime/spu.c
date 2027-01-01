/* Sound processing unit: 24 ADPCM voices, ADSR, noise, reverb, CD input. */
#include "runtime.h"
#include <math.h>

enum { OFF, ATTACK, DECAY, SUSTAIN, RELEASE };
typedef struct {
    u32 cur, rep, frac; int phase; s32 env; u32 env_cnt;
    s16 buf[31]; s32 h1, h2; bool fresh, rep_set;
    s16 vol[2]; s32 last;
} Voice;
static Voice vc[24];
static u16 reg[0x200];
static u8 sram[0x80000];
static u32 xfer, endx, kon, koff;
static s16 gauss[512];
static u32 noise_lfsr = 1; static s32 noise_cnt;
static u32 rev_cur; static s32 rev_out[2], rev_in[2]; static int rev_phase;
static u32 cap_pos; static bool irq_flag;
#define CDQ 16384
static s16 cdq[CDQ][2]; static u32 cdq_r, cdq_w;
#define R(o) reg[((o) - 0xC00) >> 1]
#define CNT R(0xDAA)

static void make_gauss(void) {
    double t[512], sum = 0;
    for (int n = 0; n < 512; n++) {
        double k = 0.5 + n, s = sin(M_PI * k * 2.048 / 1024), a = (cos(M_PI * k * 2 / 1023) - 1) * 0.5, b = (cos(M_PI * k * 4 / 1023) - 1) * 0.08;
        t[511 - n] = s * (a + b + 1) / k;
    }
    for (int n = 0; n < 512; n++) sum += t[n];
    for (int n = 0; n < 512; n++) t[n] *= 0x7F80 * 128 / sum;
    for (int p = 0; p < 128; p++) {
        double d = (t[p] + t[p + 256] + t[511 - p] + t[255 - p] - 0x7F80) / 4;
        gauss[p] = (s16)lround(t[p] - d); gauss[p + 256] = (s16)lround(t[p + 256] - d);
        gauss[511 - p] = (s16)lround(t[511 - p] - d); gauss[255 - p] = (s16)lround(t[255 - p] - d);
    }
}
void spu_reset(void) {
    memset(vc, 0, sizeof vc); memset(reg, 0, sizeof reg); memset(sram, 0, sizeof sram);
    xfer = endx = kon = koff = 0; cdq_r = cdq_w = 0; rev_cur = 0; irq_flag = false; cap_pos = 0;
    make_gauss();
    ev_in(EV_SPU, 768 * 32);
}
static void irq_check(u32 a, u32 n) {
    if (!(CNT & 0x40) || irq_flag) return;
    u32 t = (u32)R(0xDA4) << 3;
    if (t >= a && t < a + n) { irq_flag = true; irq_raise(IRQ_SPU); }
}
static s16 clip(s32 v) { return (s16)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

/* ---- ADSR ------------------------------------------------------------ */
static void env_step(Voice *v, int rate, bool down, bool expo) {
    /* rate 0..127: shift and step as documented for the envelope generator */
    int sh = rate >> 2;
    s32 step = down ? -8 + (rate & 3) : 7 - (rate & 3);
    u32 inc = 0x8000;
    if (sh < 11) step <<= 11 - sh; else inc >>= sh - 11;
    if (expo && down) step = (step * v->env) >> 15;
    else if (expo && v->env > 0x6000) { if (rate < 40) step >>= 2; else if (rate >= 44) inc >>= 2; else { step >>= 1; inc >>= 1; } }
    if (inc == 0 && rate < 127) inc = 1;
    v->env_cnt += inc;
    if (!(v->env_cnt & 0x8000)) return;
    v->env_cnt = 0;
    s32 e = v->env + step;
    v->env = e < 0 ? 0 : e > 0x7FFF ? 0x7FFF : e;
}
static void env_run(Voice *v, u32 a1, u32 a2) {
    switch (v->phase) {
    case ATTACK: env_step(v, a1 >> 8 & 0x7F, false, a1 >> 15 & 1); if (v->env >= 0x7FFF) { v->phase = DECAY; v->env_cnt = 0; } break;
    case DECAY: env_step(v, (a1 >> 4 & 15) << 2, true, true); if (v->env <= (s32)(((a1 & 15) + 1) << 11)) { v->phase = SUSTAIN; v->env_cnt = 0; } break;
    case SUSTAIN: env_step(v, a2 >> 6 & 0x7F, a2 >> 14 & 1, a2 >> 15 & 1); break;
    case RELEASE: env_step(v, (a2 & 0x1F) << 2, true, a2 >> 5 & 1); if (!v->env) v->phase = OFF; break;
    }
}

/* ---- voices ---------------------------------------------------------- */
static void decode_block(int n) {
    static const s32 k0[5] = {0, 60, 115, 98, 122}, k1[5] = {0, 0, -52, -55, -60};
    Voice *v = &vc[n];
    u8 *b = sram + (v->cur & 0x7FFF0);
    irq_check(v->cur & 0x7FFF0, 16);
    int sh = b[0] & 15, f = b[0] >> 4 & 7;
    if (sh > 12) sh = 9;
    if (f > 4) f = 4;
    if (b[1] & 4 && !v->rep_set) v->rep = v->cur;
    memmove(v->buf, v->buf + 28, 3 * sizeof(s16));
    for (int i = 0; i < 28; i++) {
        s32 s = (s32)(s16)((i & 1 ? b[2 + i / 2] >> 4 : b[2 + i / 2] & 15) << 12) >> sh;
        s = clip(s + ((v->h1 * k0[f] + v->h2 * k1[f] + 32) >> 6));
        v->h2 = v->h1; v->h1 = s;
        v->buf[3 + i] = (s16)s;
    }
    if (b[1] & 1) {
        endx |= 1u << n;
        v->cur = v->rep & 0x7FFF0;
        if (!(b[1] & 2)) { v->phase = OFF; v->env = 0; }
    } else v->cur = (v->cur + 16) & 0x7FFFF;
}
static void vol_update(Voice *v, int n) {
    for (int i = 0; i < 2; i++) {
        u16 r = R(0xC00 + n * 16 + i * 2);
        if (!(r & 0x8000)) v->vol[i] = (s16)(r << 1);
        else if (v->phase != OFF) {                      /* sweep: approximate with its end point */
            s32 t = r & 0x2000 ? 0 : 0x7FFF, d = (t - v->vol[i]) >> 6;
            v->vol[i] = (s16)(v->vol[i] + (d ? d : t > v->vol[i] ? 1 : t < v->vol[i] ? -1 : 0));
        }
    }
}
static s32 voice_run(int n, s32 noise, s32 prev) {
    Voice *v = &vc[n];
    u32 base = 0xC00 + (u32)n * 16;
    if (v->phase == OFF) { v->last = 0; return 0; }
    if (v->fresh) { v->fresh = false; decode_block(n); v->frac = 0; }
    u32 i = v->frac >> 4 & 0xFF, s = v->frac >> 12;
    s32 o;
    if (R(0xD94 + (n >> 4) * 2) >> (n & 15) & 1) o = noise;
    else {
        const s16 *b = v->buf + s;
        o = (gauss[0xFF - i] * b[0] + gauss[0x1FF - i] * b[1] + gauss[0x100 + i] * b[2] + gauss[i] * b[3]) >> 15;
    }
    o = (o * v->env) >> 15;
    v->last = o;
    u32 step = R(base + 4);
    if (n && R(0xD90 + (n >> 4) * 2) >> (n & 15) & 1) step = (u32)(((s32)(s16)step * (prev + 0x8000)) >> 15) & 0xFFFF;
    if (step > 0x3FFF) step = 0x4000;
    v->frac += step;
    env_run(v, R(base + 8), R(base + 10));
    if (v->frac >> 12 >= 28) { v->frac -= 28 << 12; if (v->phase != OFF) decode_block(n); }
    return o;
}

/* ---- reverb (22.05 kHz) ---------------------------------------------- */
static u32 rev_addr(u32 off) {
    u32 b = (u32)R(0xDA2) << 3, len = 0x80000 - b, a = rev_cur - b + off;
    if (!len) return 0;
    if (a >= len) { a -= len; if (a >= len) a %= len; }  /* hardly ever twice, and dividing is slow */
    return (b + a) & 0x7FFFE;
}
static s32 rrd(s32 off) { u32 b = (u32)R(0xDA2) << 3, len = 0x80000 - b; s16 v; memcpy(&v, sram + rev_addr((u32)(off < 0 ? off + (s32)len : off)), 2); return v; }
static void rwr(u32 off, s32 x) { if (!(CNT & 0x80)) return; s16 v = clip(x); memcpy(sram + rev_addr(off), &v, 2); }
static void reverb_run(void) {
#define RV(o) (s32)(s16)R(o)
#define RA(o) ((u32)R(o) << 3)
#define M(a, b) (((a) * (b)) >> 15)
    s32 iir = RV(0xDC4), wall = RV(0xDCE), a1 = RV(0xDD0), a2 = RV(0xDD2);
    s32 li = M(rev_in[0], RV(0xDFC)), ri = M(rev_in[1], RV(0xDFE));
    u32 mL1 = RA(0xDD4), mR1 = RA(0xDD6), cL1 = RA(0xDD8), cR1 = RA(0xDDA), cL2 = RA(0xDDC), cR2 = RA(0xDDE),
        dL1 = RA(0xDE0), dR1 = RA(0xDE2), mL2 = RA(0xDE4), mR2 = RA(0xDE6), dL2 = RA(0xDE8), dR2 = RA(0xDEA),
        cL3 = RA(0xDEC), cR3 = RA(0xDEE), cL4 = RA(0xDF0), cR4 = RA(0xDF2), aL1 = RA(0xDF4), aR1 = RA(0xDF6), aL2 = RA(0xDF8), aR2 = RA(0xDFA);
    s32 p;
#define SAME(m, d, in) p = rrd((s32)(m) - 2); rwr(m, p + M(clip(in + M(rrd((s32)(d)), wall)) - p, iir))
    SAME(mL1, dL1, li); SAME(mR1, dR1, ri); SAME(mL2, dR2, li); SAME(mR2, dL2, ri);
    s32 l = clip(M(RV(0xDC6), rrd((s32)cL1)) + M(RV(0xDC8), rrd((s32)cL2)) + M(RV(0xDCA), rrd((s32)cL3)) + M(RV(0xDCC), rrd((s32)cL4)));
    s32 r = clip(M(RV(0xDC6), rrd((s32)cR1)) + M(RV(0xDC8), rrd((s32)cR2)) + M(RV(0xDCA), rrd((s32)cR3)) + M(RV(0xDCC), rrd((s32)cR4)));
    s32 d1 = (s32)RA(0xDC0), d2 = (s32)RA(0xDC2), t;
#define APF(x, m, d, g) t = rrd((s32)(m) - (d)); x = clip(x - M(g, t)); rwr(m, x); x = clip(M(x, g) + t)
    APF(l, aL1, d1, a1); APF(r, aR1, d1, a1); APF(l, aL2, d2, a2); APF(r, aR2, d2, a2);
    rev_out[0] = l; rev_out[1] = r;
    rev_cur = (rev_cur + 2) & 0x7FFFE;
    if (rev_cur < (u32)R(0xDA2) << 3) rev_cur = (u32)R(0xDA2) << 3;
}

void spu_cd_push(s16 l, s16 r) {
    if (cdq_w - cdq_r >= CDQ) cdq_r++;
    cdq[cdq_w % CDQ][0] = l; cdq[cdq_w++ % CDQ][1] = r;
}

static void sample(s16 out[2]) {
    if (kon) {
        for (int n = 0; n < 24; n++) if (kon >> n & 1) {
            Voice *v = &vc[n];
            v->cur = (u32)R(0xC06 + n * 16) << 3; if (!v->rep_set) v->rep = v->cur;
            v->rep_set = false;
            v->phase = ATTACK; v->env = 0; v->env_cnt = 0; v->h1 = v->h2 = 0; v->frac = 0; v->fresh = true;
            memset(v->buf, 0, sizeof v->buf);
            endx &= ~(1u << n);
        }
        kon = 0;
    }
    if (koff) { for (int n = 0; n < 24; n++) if (koff >> n & 1 && vc[n].phase != OFF) { vc[n].phase = RELEASE; vc[n].env_cnt = 0; } koff = 0; }
    /* noise generator */
    { int sh = CNT >> 10 & 15, st = (CNT >> 8 & 3) + 4;
      noise_cnt -= st;
      if (noise_cnt < 0) {
          u32 p = (noise_lfsr >> 15 ^ noise_lfsr >> 12 ^ noise_lfsr >> 11 ^ noise_lfsr >> 10 ^ 1) & 1;
          noise_lfsr = (noise_lfsr << 1 | p) & 0xFFFF;
          noise_cnt += 0x20000 >> sh; if (noise_cnt < 0) noise_cnt = 0x20000 >> sh;
      } }
    s32 l = 0, r = 0, rl = 0, rr = 0, prev = 0;
    u32 eon = R(0xD98) | (u32)R(0xD9A) << 16;
    for (int n = 0; n < 24; n++) {
        if (vc[n].phase == OFF) { vc[n].last = prev = 0; continue; }
        vol_update(&vc[n], n);
        prev = voice_run(n, (s16)noise_lfsr, prev);
        s32 a = (prev * vc[n].vol[0]) >> 15, b = (prev * vc[n].vol[1]) >> 15;
        l += a; r += b;
        if (eon >> n & 1) { rl += a; rr += b; }
    }
    s16 cl = 0, cr = 0;
    if (cdq_r != cdq_w) { cl = cdq[cdq_r % CDQ][0]; cr = cdq[cdq_r++ % CDQ][1]; }
    memcpy(sram + cap_pos, &cl, 2); memcpy(sram + 0x400 + cap_pos, &cr, 2);
    { s16 v1 = clip(vc[1].last), v3 = clip(vc[3].last); memcpy(sram + 0x800 + cap_pos, &v1, 2); memcpy(sram + 0xC00 + cap_pos, &v3, 2); }
    for (u32 k = 0; k < 4; k++) irq_check(k * 0x400 + cap_pos, 2);
    cap_pos = (cap_pos + 2) & 0x3FF;
    if (!(CNT & 0x4000)) l = r = rl = rr = 0;
    if (CNT & 1) {
        s32 a = (cl * (s16)R(0xDB0)) >> 15, b = (cr * (s16)R(0xDB2)) >> 15;
        l += a; r += b;
        if (CNT & 4) { rl += a; rr += b; }
    }
    rev_in[0] = clip(rl); rev_in[1] = clip(rr);
    if ((rev_phase ^= 1)) reverb_run();
    l += (rev_out[0] * (s16)R(0xD84)) >> 15; r += (rev_out[1] * (s16)R(0xD86)) >> 15;
    l = clip(l); r = clip(r);
    s16 ml = (s16)(R(0xD80) & 0x8000 ? 0x7FFF : R(0xD80) << 1), mr = (s16)(R(0xD82) & 0x8000 ? 0x7FFF : R(0xD82) << 1);
    out[0] = clip((l * ml) >> 15); out[1] = clip((r * mr) >> 15);
}
void spu_run_event(void) {
    s16 buf[64];
    for (int i = 0; i < 32; i++) { if (CNT & 0x8000) sample(buf + i * 2); else { buf[i * 2] = buf[i * 2 + 1] = 0; if (cdq_r != cdq_w) cdq_r++; } }
    host_audio(buf, 32);
    ev_in(EV_SPU, 768 * 32);
}

/* ---- registers ------------------------------------------------------- */
u32 spu_rd16(u32 a) {
    u32 o = (a & 0xFFF) & ~1u;
    if (o < 0xC00) return 0;
    if (o < 0xD80 && (o & 15) == 12) return (u32)vc[(o - 0xC00) >> 4].env;
    if (o < 0xD80 && (o & 15) == 14) return vc[(o - 0xC00) >> 4].rep >> 3;
    switch (o) {
    case 0xD9C: return endx & 0xFFFF;
    case 0xD9E: return endx >> 16;
    case 0xDA8: { u16 v; memcpy(&v, sram + xfer, 2); xfer = (xfer + 2) & 0x7FFFF; return v; }
    case 0xDAE: return (CNT & 0x3Fu) | (u32)irq_flag << 6 | (CNT & 0x20u) << 2 | (cap_pos >= 0x200 ? 0x800u : 0);
    case 0xDB8: return R(0xD80); case 0xDBA: return R(0xD82);
    }
    return R(o);
}
void spu_wr16(u32 a, u32 v) {
    u32 o = (a & 0xFFF) & ~1u;
    if (o < 0xC00) return;
    R(o) = (u16)v;
    if (o < 0xD80) {
        Voice *w = &vc[(o - 0xC00) >> 4];
        if ((o & 15) == 14) { w->rep = v << 3; w->rep_set = true; }
        if ((o & 15) == 12) w->env = (s16)v;
        if ((o & 15) < 4 && !(v & 0x8000)) w->vol[o >> 1 & 1] = (s16)(v << 1);      /* voices that are off do not get to vol_update() */
        return;
    }
    switch (o) {
    case 0xD88: kon |= v; break;
    case 0xD8A: kon |= (v & 0xFF) << 16; break;
    case 0xD8C: koff |= v; break;
    case 0xD8E: koff |= (v & 0xFF) << 16; break;
    case 0xDA2: rev_cur = v << 3; break;
    case 0xDA6: xfer = v << 3; break;
    case 0xDA8: { u16 h = (u16)v; irq_check(xfer, 2); memcpy(sram + xfer, &h, 2); xfer = (xfer + 2) & 0x7FFFF; break; }
    case 0xDAA: if (!(v & 0x40)) irq_flag = false; break;
    }
}
void spu_dma(u32 madr, u32 words, bool to_ram) {
    irq_check(xfer, words * 4);
    for (u32 i = 0; i < words * 4; i++) {
        if (to_ram) g_ram[(madr + i) & 0x1FFFFF] = sram[xfer]; else sram[xfer] = g_ram[(madr + i) & 0x1FFFFF];
        xfer = (xfer + 1) & 0x7FFFF;
    }
}
