/* Runs the game's code as it is on the disc, for a program that has no translated
 * code in it (RS2_STANDALONE in CMakeLists.txt).
 *
 * When a part of the game has been loaded, play_load() turns every instruction of it
 * into an Op, which rs_play() can carry out quickly. This does exactly what the C code
 * from recomp/recomp.py does: it counts the same cycles, looks for hardware events at
 * the same places, moves vertex tags along (prov.c), makes the changes for wide pictures
 * and the longer view, and follows the same rules for calls. A race therefore runs the
 * same way in both. What the translator had to work out about the game, such as where
 * those changes go, is in standalone/images.c. */
#include "runtime.h"

typedef struct { u8 op, a, b, d; u32 imm; s32 jump; u32 cost; } Op;    /* cost: cycles from here to the end of the block */
static Op code[RAM_SIZE / 4], real[RAM_SIZE / 4];                      /* real: what a POLL or START in code[] stands in front of */

#define EA (r[o->a] + o->imm)
#define SET(tag, value) do { u32 t_ = (tag), v_ = (value); T[o->d] = t_; r[o->d] = v_; } while (0)
#define EITHER (T[o->a] ? T[o->a] : T[o->b])
#define GT(n) c->gt[(n) > 14 ? 2 : (n) - 12]
/* Everything but jumps. a, b and d are rs, rt and the register that is written. */
#define SIMPLE(X) \
    X(NOP, ) \
    X(MOVE, SET(T[o->a], r[o->a])) \
    X(LI, SET(0, o->imm)) \
    X(SLL, SET(T[o->b], r[o->b] << o->imm)) \
    X(SRL, SET(T[o->b], r[o->b] >> o->imm)) \
    X(SRA, SET(T[o->b], (u32)((s32)r[o->b] >> o->imm))) \
    X(SLLV, SET(0, r[o->b] << (r[o->a] & 31))) \
    X(SRLV, SET(0, r[o->b] >> (r[o->a] & 31))) \
    X(SRAV, SET(0, (u32)((s32)r[o->b] >> (r[o->a] & 31)))) \
    X(MFHI, SET(0, c->hi)) \
    X(MFLO, SET(0, c->lo)) \
    X(MTHI, c->hi = r[o->a]) \
    X(MTLO, c->lo = r[o->a]) \
    X(MULT, rs_mult(c, r[o->a], r[o->b])) \
    X(MULTU, rs_multu(c, r[o->a], r[o->b])) \
    X(DIV, rs_div(c, r[o->a], r[o->b])) \
    X(DIVU, rs_divu(c, r[o->a], r[o->b])) \
    X(ADD, SET(EITHER, r[o->a] + r[o->b])) \
    X(SUB, SET(EITHER, r[o->a] - r[o->b])) \
    X(AND, SET(EITHER, r[o->a] & r[o->b])) \
    X(OR, SET(EITHER, r[o->a] | r[o->b])) \
    X(XOR, SET(0, r[o->a] ^ r[o->b])) \
    X(NOR, SET(0, ~(r[o->a] | r[o->b]))) \
    X(SLT, SET(0, (s32)r[o->a] < (s32)r[o->b])) \
    X(SLTU, SET(0, r[o->a] < r[o->b])) \
    X(ADDI, SET(T[o->a], r[o->a] + o->imm)) \
    X(ANDI, SET(T[o->a], r[o->a] & o->imm)) \
    X(ORI, SET(T[o->a], r[o->a] | o->imm)) \
    X(XORI, SET(0, r[o->a] ^ o->imm)) \
    X(SLTI, SET(0, (s32)r[o->a] < (s32)o->imm)) \
    X(SLTIU, SET(0, r[o->a] < o->imm)) \
    X(LB, SET(0, (u32)(s32)(s8)rd8(EA))) \
    X(LBU, SET(0, rd8(EA))) \
    X(LH, u32 e = EA; SET(tag_rd(e), (u32)(s32)(s16)rd16(e))) \
    X(LHU, u32 e = EA; SET(tag_rd(e), rd16(e))) \
    X(LW, u32 e = EA; SET(tag_rd(e), rd32(e))) \
    X(LWL, SET(0, rs_lwl(EA, r[o->d]))) \
    X(LWR, SET(0, rs_lwr(EA, r[o->d]))) \
    X(LB_0, (void)rd8(EA)) \
    X(LH_0, (void)rd16(EA)) \
    X(LW_0, (void)rd32(EA)) \
    X(SB, wr8(EA, r[o->b])) \
    X(SH, u32 e = EA; tag_wr(e, T[o->b]); wr16(e, r[o->b])) \
    X(SW, u32 e = EA; tag_wr(e, T[o->b]); wr32(e, r[o->b])) \
    X(SWL, rs_swl(EA, r[o->b])) \
    X(SWR, rs_swr(EA, r[o->b])) \
    X(MFC0, SET(0, c->cop0[o->a])) \
    X(MTC0, rs_mtc0(c, o->a, r[o->b])) \
    X(RFE, rs_rfe(c)) \
    X(GTE, gte_op(c, o->imm)) \
    X(MFC2, SET(0, gte_mfc2(c, o->a))) \
    X(MFC2_XY, T[o->d] = GT(o->a); r[o->d] = gte_mfc2(c, o->a)) \
    X(CFC2, r[o->d] = c->gc[o->a]) \
    X(MTC2, gte_mtc2(c, o->a, r[o->b])) \
    X(MTC2_V0, c->v0src = 0; gte_mtc2(c, 0, r[o->b])) \
    X(MTC2_XY, c->gt[o->a - 12] = T[o->b]; gte_mtc2(c, o->a, r[o->b])) \
    X(CTC2, gte_ctc2(c, o->a, r[o->b])) \
    X(LWC2, gte_mtc2(c, o->d, rd32(EA))) \
    X(LWC2_V0, u32 e = EA; c->v0src = e; gte_mtc2(c, 0, rd32(e))) \
    X(LWC2_XY, u32 e = EA; c->gt[o->d - 12] = tag_rd(e); gte_mtc2(c, o->d, rd32(e))) \
    X(SWC2, u32 e = EA; tag_wr(e, 0); wr32(e, gte_mfc2(c, o->d))) \
    X(SWC2_XY, u32 e = EA; tag_wr(e, GT(o->d)); wr32(e, gte_mfc2(c, o->d))) \
    X(BREAK, rs_break(c, (u32)o->jump)) \
    X(ILLEGAL, rs_illegal(c, (u32)o->jump, o->imm)) \
    /* changes to the game: see WideCull, shock_sites and place_sites in recomp.py. jump is the operation that was here */ \
    X(WIDE_LIMIT, u32 e = EA; SET(tag_rd(e), rs_wide_limit(rd32(e)))) \
    X(WIDE_S, SET(EITHER, rs_wide_x(r[o->a]) & r[o->b])) \
    X(WIDE_T, SET(EITHER, r[o->a] & rs_wide_x(r[o->b]))) \
    X(WIDE_ST, SET(EITHER, rs_wide_x(r[o->a]) & rs_wide_x(r[o->b]))) \
    X(WIDE_D, step(c, o, (u32)o->jump); r[o->d] = rs_wide_x(r[o->d])) \
    X(RING, step(c, o, (u32)o->jump); rs_ring(c)) \
    X(RING_LEFT, SET(T[o->a], rs_ring_left(r[12], r[6], r[8], r[5], rd32(r[29] + 0x290u)))) \
    X(PLACE, T[o->d] = T[o->a]; r[o->d] = rs_track_place(r[o->b] + (u32)o->jump, r[o->a] & o->imm))
#define JUMPS(X) \
    X(BEQ) X(BNE) X(BLEZ) X(BGTZ) X(BLTZ) X(BGEZ) X(BLTZAL) X(BGEZAL) X(J) X(JAL) X(JR) X(JR_RA) X(JALR) X(SYSCALL) \
    X(INTERP)   /* the next instruction still sees the old value of a loaded register: only in code that a mod changed */ \
    X(WAIT)     /* a branch back to the start of a loop that only waits: d is the branch, cost what one round takes */ \
    X(BLOCK)    /* jumped to from elsewhere: count the cycles from here on, then do real[] */ \
    X(BEQ_N) X(BNE_N) X(BLEZ_N) X(BGTZ_N) X(BLTZ_N) X(BGEZ_N) X(J_N) X(JAL_N) X(JR_RA_N)      /* their delay slot is done already: see slots_first() */ \
    X(POLL)     /* top of a loop: the same, but look for hardware events first */ \
    X(START)    /* the same at the start of a function, which a mod may have a hook on */

enum {
    LEAVE,                                               /* 0: nothing was loaded here */
#define X(n, ...) n,
    SIMPLE(X)
#undef X
#define X(n) n,
    JUMPS(X)
#undef X
};

/* One instruction that is not a jump: for delay slots. */
static __attribute__((noinline)) void step(Cpu *c, const Op *o, u32 op) {
    u32 *const r = c->r, *const T = c->tag;
    if (op == BLOCK || op == POLL || op == START) { o = &real[o - code]; op = o->op; }
    switch (op) {
#define X(n, ...) case n: { __VA_ARGS__; } break;
    SIMPLE(X)
#undef X
    default: rs_fatal("jump in a delay slot");
    }
}

static bool holds(u32 op, u32 a, u32 b) {
    switch (op) {
    case BEQ: return a == b; case BNE: return a != b;
    case BLEZ: return (s32)a <= 0; case BGTZ: return (s32)a > 0; case BLTZ: return (s32)a < 0; default: return (s32)a >= 0;
    }
}

#define ADDRESS(q) (0x80000000u | (u32)((q) - code) << 2)
#define SLOT do { if (p[1].op != NOP) step(c, p + 1, p[1].op); } while (0)
#define DO goto *go[o->op]
#define NEXT do { o = ++p; DO; } while (0)
#define ENTER(q) do { o = p = (q); c->cyc -= (s32)p->cost; DO; } while (0)
#define BRANCH(cond) do { bool t_ = (cond); s32 j_ = o->jump; SLOT; ENTER(p + (t_ ? j_ : 2)); } while (0)
#define BRANCH_N(cond) ENTER(p + ((cond) ? o->jump : 1))
#define CALL_TO(target) do { u32 back_ = ADDRESS(p + 2); c->pc = (target); g_fn[FN_INDEX(c->pc)](c); if (c->pc != back_) return; ENTER(p + 2); } while (0)
#define LINK_IF(cond) do { bool t_ = (cond); u32 to_ = o->imm; r[31] = ADDRESS(p + 2); SLOT; if (t_) CALL_TO(to_); ENTER(p + 2); } while (0)

void rs_play(Cpu *c) {
    static const void *const go[] = {
        &&L_LEAVE,
#define X(n, ...) &&L_##n,
        SIMPLE(X)
#undef X
#define X(n) &&L_##n,
        JUMPS(X)
#undef X
    };
    u32 *const r = c->r, *const T = c->tag;
    const Op *p = &code[FN_INDEX(c->pc)], *o;
    if (p->op == START) goto L_POLL;                     /* called, so any hooks have already run */
    ENTER(p);

#define X(n, ...) L_##n: { __VA_ARGS__; } NEXT;
    SIMPLE(X)
#undef X
L_START:
    if (g_fn[p - code] != rs_play) goto L_LEAVE;
L_POLL:
    if (__builtin_expect(c->cyc <= 0, 0)) {
        u32 at = ADDRESS(p);
        c->pc = at; rs_event(c);
        if (c->pc != at) return;
    }
L_BLOCK:
    o = &real[p - code];
    c->cyc -= (s32)o->cost;
    DO;
L_BEQ:  BRANCH(r[o->a] == r[o->b]);
L_BNE:  BRANCH(r[o->a] != r[o->b]);
L_BLEZ: BRANCH((s32)r[o->a] <= 0);
L_BGTZ: BRANCH((s32)r[o->a] > 0);
L_BLTZ: BRANCH((s32)r[o->a] < 0);
L_BGEZ: BRANCH((s32)r[o->a] >= 0);
L_J:    BRANCH(true);
L_BEQ_N:  BRANCH_N(r[o->a] == r[o->b]);
L_BNE_N:  BRANCH_N(r[o->a] != r[o->b]);
L_BLEZ_N: BRANCH_N((s32)r[o->a] <= 0);
L_BGTZ_N: BRANCH_N((s32)r[o->a] > 0);
L_BLTZ_N: BRANCH_N((s32)r[o->a] < 0);
L_BGEZ_N: BRANCH_N((s32)r[o->a] >= 0);
L_J_N:    ENTER(p + o->jump);
L_JAL_N: {
        u32 back = ADDRESS(p + 1);
        r[31] = back; c->pc = o->imm; g_fn[FN_INDEX(c->pc)](c);
        if (c->pc != back) return;
        ENTER(p + 1);
    }
L_JR_RA_N: c->pc = r[31]; return;
L_WAIT: {
        bool again = holds(o->d, r[o->a], r[o->b]); s32 back = o->jump, n = (s32)o->cost;
        SLOT;
        if (!again) ENTER(p + 2);
        WAIT_LOOP(n);
        ENTER(p + back);
    }
L_BLTZAL: LINK_IF((s32)r[o->a] < 0);
L_BGEZAL: LINK_IF((s32)r[o->a] >= 0);
L_JAL:  LINK_IF(true);
L_JALR: { u32 to = r[o->a]; r[o->d] = ADDRESS(p + 2); r[0] = 0; SLOT; CALL_TO(to); }
L_JR_RA: { u32 to = r[31]; SLOT; c->pc = to; return; }
L_JR: {
        u32 to = r[o->a]; SLOT; c->pc = to;
        if (g_fn[FN_INDEX(to)] != rs_play) MUSTTAIL return g_fn[FN_INDEX(to)](c);
        ENTER(&code[FN_INDEX(to)]);
    }
L_SYSCALL: {
        u32 next = ADDRESS(p + 1);
        c->pc = next; rs_syscall(c);
        if (c->pc != next) return;
        ENTER(p + 1);
    }
L_INTERP: c->pc = ADDRESS(p); MUSTTAIL return rs_interp(c);
L_LEAVE:  c->pc = ADDRESS(p); MUSTTAIL return g_fn[FN_INDEX(c->pc)](c);
}

/* ---- from instructions to operations --------------------------------------- */
#define RS(w) ((w) >> 21 & 31)
#define RT(w) ((w) >> 16 & 31)
#define RD(w) ((w) >> 11 & 31)
#define SIMM(w) ((u32)(s32)(s16)(w))
static bool is_jump(u32 w) { u32 op = w >> 26; return (op >= 1 && op <= 7) || (!op && ((w & 63) == 8 || (w & 63) == 9)); }
static bool is_load(u32 w) {                             /* the ones whose result arrives an instruction late */
    u32 op = w >> 26;
    return ((op == 32 || op == 33 || op == 35 || op == 36 || op == 37) || ((op == 16 || op == 18) && !(w >> 25 & 1) && (RS(w) == 0 || RS(w) == 2))) && RT(w);
}
static bool reads(u32 w, u32 reg) {
    u32 op = w >> 26, fn = w & 63; bool s = RS(w) == reg, t = RT(w) == reg;
    if (op == 0) return fn == 12 || fn == 13 || fn == 16 || fn == 18 ? false : fn < 4 ? t : fn == 8 || fn == 9 || fn == 17 || fn == 19 ? s : s || t;
    if (op == 2 || op == 3 || op == 15) return false;
    if (op == 16 || op == 18) return !(w >> 25 & 1) && (RS(w) == 4 || RS(w) == 6) && t;
    if (op == 34 || op == 38) return s;                  /* these do see a value that is still on its way */
    return op == 4 || op == 5 || op == 40 || op == 41 || op == 42 || op == 43 || op == 46 ? s || t : s;
}
static u32 cycles(u32 w) {                               /* as Insn.cycles in recomp.py */
    u32 op = w >> 26, fn = w & 63;
    if ((op >= 32 && op <= 38) || op == 0x32) return 4;
    if (!op) return fn == 24 || fn == 25 ? 6 : fn == 26 || fn == 27 ? 20 : 1;
    if (op == 0x12 && w >> 25 & 1) return fn == 0x01 ? 15 : fn == 0x30 ? 23 : fn == 0x06 || fn == 0x12 ? 8 : fn == 0x28 ? 5 : 10;
    return 1;
}
static u32 word(u32 a) { u32 w; memcpy(&w, g_ram + (a & 0x1FFFFC), 4); return w; }
static u32 target(u32 a, u32 w) { u32 op = w >> 26; return op == 2 || op == 3 ? ((a + 4) & 0xF0000000u) | (w & 0x3FFFFFF) << 2 : a + 4 + (SIMM(w) << 2); }

static Op decode(u32 a, u32 w) {
    static const u8 alu[64] = {[0] = SLL, [2] = SRL, [3] = SRA, [4] = SLLV, [6] = SRLV, [7] = SRAV, [16] = MFHI, [18] = MFLO,
        [32] = ADD, [33] = ADD, [34] = SUB, [35] = SUB, [36] = AND, [37] = OR, [38] = XOR, [39] = NOR, [42] = SLT, [43] = SLTU};
    static const u8 rest[64] = {[4] = BEQ, [5] = BNE, [6] = BLEZ, [7] = BGTZ, [8] = ADDI, [9] = ADDI, [10] = SLTI, [11] = SLTIU, [12] = ANDI, [13] = ORI, [14] = XORI,
        [32] = LB, [33] = LH, [34] = LWL, [35] = LW, [36] = LBU, [37] = LHU, [38] = LWR, [40] = SB, [41] = SH, [42] = SWL, [43] = SW, [46] = SWR};
    u32 op = w >> 26, fn = w & 63, s = RS(w), t = RT(w), d = RD(w);
    Op o = {.a = (u8)s, .b = (u8)t, .d = (u8)t, .imm = SIMM(w)};
    const Op bad = {.op = ILLEGAL, .imm = w, .jump = (s32)a}, nop = {.op = NOP};
    if (!w) return nop;
    switch (op) {
    case 0:
        o.d = (u8)d; o.imm = w >> 6 & 31;
        switch (fn) {
        case 8: o.op = s == 31 ? JR_RA : JR; return o;
        case 9: o.op = JALR; return o;
        case 12: o.op = SYSCALL; return o;
        case 13: o.op = BREAK; o.jump = (s32)a; return o;
        case 17: o.op = MTHI; return o;
        case 19: o.op = MTLO; return o;
        case 24: o.op = MULT; return o;
        case 25: o.op = MULTU; return o;
        case 26: o.op = DIV; return o;
        case 27: o.op = DIVU; return o;
        }
        o.op = alu[fn];
        if (!o.op || (fn < 4 && s)) return bad;
        if (!d) return nop;
        if ((fn == 32 || fn == 33 || fn == 37) && (!s || !t)) { o.op = MOVE; o.a = (u8)(s ? s : t); }
        return o;
    case 1:
        if (t != 0 && t != 1 && t != 16 && t != 17) return bad;
        o.op = t == 0 ? BLTZ : t == 1 ? BGEZ : t == 16 ? BLTZAL : BGEZAL;
        break;
    case 2: o.op = J; break;
    case 3: o.op = JAL; break;
    case 15: o.op = LI; o.imm = w << 16; return t ? o : nop;
    case 16:
        o.a = (u8)d;
        if (w >> 25 & 1) { o.op = RFE; return s == 16 && fn == 16 ? o : bad; }
        if (s == 0) { o.op = MFC0; o.a = (u8)(d & 15); return t ? o : nop; }
        o.op = MTC0;
        return s == 4 ? o : bad;
    case 18:
        o.a = (u8)d;
        if (w >> 25 & 1) { o.op = GTE; o.imm = w & 0x1FFFFFF; return o; }
        if (s == 0) { o.op = d >= 12 && d <= 15 ? MFC2_XY : MFC2; return t ? o : nop; }
        if (s == 2) { o.op = CFC2; return t ? o : nop; }
        if (s == 4) { o.op = d == 0 ? MTC2_V0 : d >= 12 && d <= 14 ? MTC2_XY : MTC2; return o; }
        o.op = CTC2;
        return s == 6 ? o : bad;
    case 0x32: o.op = t == 0 ? LWC2_V0 : t >= 12 && t <= 14 ? LWC2_XY : LWC2; return o;
    case 0x3A: o.op = t >= 12 && t <= 15 ? SWC2_XY : SWC2; return o;
    default:
        o.op = rest[op];
        if (!o.op) return bad;
        if (op >= 8 && op <= 14) {
            if (!t) return nop;
            if (op >= 12) o.imm = w & 0xFFFF;
            if (!s && (op == 8 || op == 9 || op == 13)) o.op = LI;
        } else if (op >= 32 && op <= 38 && !t) o.op = op == 32 || op == 36 ? LB_0 : op == 33 || op == 37 ? LH_0 : LW_0;
        if (op > 7) return o;
    }
    u32 to = target(a, w);                               /* branches and direct jumps */
    o.imm = to; o.jump = (s32)FN_INDEX(to) - (s32)FN_INDEX(a);
    return o;
}
/* A change that the translator would have made here. */
static void change(Op *o, u32 a, u32 kind) {
    u8 was = o->op;
    switch (kind) {
    case SITE_LIMIT: if (was == LW) o->op = WIDE_LIMIT; break;
    case SITE_AND_S: case SITE_AND_T: case SITE_AND_ST: if (was == AND) o->op = kind == SITE_AND_S ? WIDE_S : kind == SITE_AND_T ? WIDE_T : WIDE_ST; break;
    case SITE_VERTEX: if (was != NOP && was < BEQ) { o->op = WIDE_D; o->jump = was; } break;
    case SITE_RING: if (was == ADDI) { o->op = RING; o->jump = was; } break;
    case SITE_RING_LEFT: if (was == ANDI) o->op = RING_LEFT; break;
    case SITE_PLACE_1: case SITE_PLACE_2: {              /* the load of the number is one or two instructions back */
        u32 lw = word(a - (kind == SITE_PLACE_1 ? 4 : 8));
        if (was == ANDI && lw >> 26 == 35 && RT(lw) == o->a) { o->op = PLACE; o->b = (u8)RS(lw); o->jump = (s32)SIMM(lw); }
        break;
    }
    }
}

enum { M_BLOCK = 1, M_POLL = 2, M_START = 4 };
static u8 mark[RAM_SIZE / 4];
/* Whether the branch at `end` closes a loop that does nothing but wait: it only reads RAM, at
 * addresses it spells out, and every round starts from the same values, so all rounds are the
 * same until an interrupt changes that memory. The same rule as waits() in recomp.py. */
static bool waits(u32 top, u32 end) {
    u32 set = 0, known = 1, value[32] = {0}, used_first = 0;     /* registers, one bit each; known: holds value[] */
    if (top > end || end - top > 32 || !(mark[FN_INDEX(top)] & M_POLL) || mark[FN_INDEX(top)] & M_START) return false;
    for (u32 a = top; a <= end + 4; a += 4) {
        const Op *o = &code[FN_INDEX(a)];
        if (a > top && mark[FN_INDEX(a)]) return false;
        u32 w = word(a), in = 0, v = 0; bool sure = false;
        for (u32 k = 1; k < 32; k++) if (reads(w, k)) in |= 1u << k;
        used_first |= in & ~set;
        if (a == end) continue;
        switch (o->op) {
        case NOP: continue;
        case LI: v = o->imm; sure = true; break;
        case ADDI: v = value[o->a] + o->imm; sure = known >> o->a & 1; break;
        case LB: case LBU: case LH: case LHU: case LW: if (!(known >> o->a & 1) || !IS_RAM(PHYS(value[o->a] + o->imm))) return false; break;
        case MOVE: case SLL: case SRL: case SRA: case ADD: case SUB: case AND: case OR: case XOR: case NOR:
        case SLT: case SLTU: case ANDI: case ORI: case XORI: case SLTI: case SLTIU: break;
        default: return false;
        }
        set |= 1u << o->d; value[o->d] = v; known = (known & ~(1u << o->d)) | (u32)sure << o->d;
    }
    return !(used_first & set);
}
/* Whether an operation changes a register. Only for those that are not jumps; when in doubt, it does. */
static bool writes(const Op *o, u32 reg) {
    switch (o->op) {
    case MTHI: case MTLO: case MULT: case MULTU: case DIV: case DIVU: case LB_0: case LH_0: case LW_0: case SB: case SH: case SW: case SWL: case SWR:
    case MTC2: case MTC2_V0: case MTC2_XY: case CTC2: case LWC2: case LWC2_V0: case LWC2_XY: case SWC2: case SWC2_XY: case GTE: return false;
    case RING: return true;
    default: return o->d == reg;
    }
}
/* A branch decides first, and its delay slot runs after that, which takes a detour through step(). Where the
 * slot does not change what the branch looks at, the two change places, and both run like everything else. */
static void slots_first(u32 lo, u32 hi) {
    static const u8 plain[] = {[BEQ] = BEQ_N, [BNE] = BNE_N, [BLEZ] = BLEZ_N, [BGTZ] = BGTZ_N, [BLTZ] = BLTZ_N, [BGEZ] = BGEZ_N, [J] = J_N, [JAL] = JAL_N, [JR_RA] = JR_RA_N};
    for (u32 a = lo; a + 4 < hi; a += 4) {
        Op *const o = &code[FN_INDEX(a)], *const slot = o + 1, branch = *o;
        const u8 now = branch.op < sizeof plain ? plain[branch.op] : 0;
        if (!now || slot->op == NOP || slot->op >= BEQ || slot->op == MTC0 || slot->op == RFE || slot->op == BREAK || slot->op == ILLEGAL || mark[FN_INDEX(a + 4)]) continue;
        if (now <= BGEZ_N ? writes(slot, branch.a) || writes(slot, branch.b) : now != J_N && (writes(slot, 31) || reads(word(a + 4), 31))) continue;
        *o = *slot; o->cost = branch.cost;
        *slot = branch; slot->op = now; slot->jump--;
        a += 4;
    }
}
void play_load(const RecompImage *im) {
    const u32 lo = im->text_lo, hi = im->text_hi;
    #define IN_TEXT(x) ((x) >= lo && (x) < hi)
    #define MARK(x, m) do { u32 x_ = (x); if (IN_TEXT(x_)) mark[FN_INDEX(x_)] |= (m); } while (0)
    memset(&mark[FN_INDEX(lo)], 0, (hi - lo) / 4);
    for (size_t i = 0; i < im->n_funcs; i++) MARK(im->funcs[i].addr, M_POLL | M_START);
    for (u32 a = lo; a < hi; a += 4) {
        u32 w = word(a), op = w >> 26;
        if (op == 3) MARK(target(a, w), M_POLL | M_START);
        else if ((op == 1 && !(RT(w) & 0x1E)) || op == 2 || (op >= 4 && op <= 7)) MARK(target(a, w), target(a, w) <= a ? M_POLL : M_BLOCK);
    }
    for (u32 a = lo; a < hi; a += 4) {
        u32 w = word(a), after = a + 4 < hi ? word(a + 4) : 0;
        code[FN_INDEX(a)] = decode(a, w);
        if (is_load(w) && reads(after, RT(w)) && !(a > lo && is_jump(word(a - 4)))) code[FN_INDEX(a)].op = INTERP;
    }
    for (size_t i = 0; i < im->n_sites; i++) change(&code[FN_INDEX(im->sites[i].addr)], im->sites[i].addr, im->sites[i].kind);
    u32 cost = 0;
    for (u32 a = hi - 4; a >= lo; a -= 4) {
        u32 w = word(a), i = FN_INDEX(a);
        if (is_jump(w)) cost = cycles(w) + (a + 4 < hi ? cycles(word(a + 4)) : 0);
        else if (code[i].op == SYSCALL || a + 4 >= hi || mark[i + 1]) cost = cycles(w);
        else cost += cycles(w);
        code[i].cost = cost;
    }
    for (u32 a = lo; a + 4 < hi; a += 4) {
        Op *o = &code[FN_INDEX(a)];
        if (o->op < BEQ || o->op > BGEZ || o->jump > 0 || a + (u32)o->jump * 4 < lo || !waits(a + (u32)o->jump * 4, a)) continue;
        o->d = o->op; o->op = WAIT; o->cost = o[o->jump].cost;
    }
    slots_first(lo, hi);
    for (u32 i = FN_INDEX(lo); i < FN_INDEX(lo) + (hi - lo) / 4; i++) if (mark[i]) {
        real[i] = code[i];
        code[i] = (Op){.op = mark[i] & M_START ? START : mark[i] & M_POLL ? POLL : BLOCK};
    }
}
void play_unload(const RecompImage *im) { memset(&code[FN_INDEX(im->text_lo)], 0, (im->text_hi - im->text_lo) / 4 * sizeof *code); }
