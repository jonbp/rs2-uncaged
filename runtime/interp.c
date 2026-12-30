/* R3000A interpreter: runs code that has no recompiled version (patched by a
 * mod, copied to RAM, or missed by the recompiler). Follows the same calling
 * protocol as generated code: returns once c->pc leaves this activation. */
#include "runtime.h"

void rs_interp(Cpu *c) {
    u32 *r = c->r, pc = c->pc;
    int ld_reg = 0; u32 ld_val = 0;              /* load in flight */
    if (images_is_entry(pc)) {                   /* a freshly loaded image is being started */
        images_refresh();
        if (g_fn[FN_INDEX(pc)] != rs_interp) { g_fn[FN_INDEX(pc)](c); return; }
    }
    rs_note_interp(pc);
    for (;;) {
        u32 w = rd32(pc), op = w >> 26, rs = w >> 21 & 31, rt = w >> 16 & 31, rd = w >> 11 & 31, imm = w & 0xFFFF;
        u32 simm = (u32)(s32)(s16)imm, a = r[rs], b = r[rt];
        int nreg = 0; u32 nval = 0;              /* load issued by this instruction */
        int wreg = 0; u32 wval = 0;              /* ordinary result */
        bool is_br = false, taken = false, call = false, jr = false;
        u32 target = 0;
        int lnk = 0;
        switch (op) {
        case 0:
            wreg = (int)rd;
            switch (w & 63) {
            case 0: wval = b << (w >> 6 & 31); break;
            case 2: wval = b >> (w >> 6 & 31); break;
            case 3: wval = (u32)((s32)b >> (w >> 6 & 31)); break;
            case 4: wval = b << (a & 31); break;
            case 6: wval = b >> (a & 31); break;
            case 7: wval = (u32)((s32)b >> (a & 31)); break;
            case 8: wreg = 0; is_br = taken = true; jr = rs == 31; target = a; break;
            case 9: wreg = 0; lnk = (int)rd; is_br = taken = call = true; target = a; break;
            case 12: wreg = 0; if (ld_reg) r[ld_reg] = ld_val; ld_reg = 0; r[0] = 0;
                c->pc = pc + 4; rs_syscall(c); if (c->pc != pc + 4) return; break;
            case 13: wreg = 0; rs_break(c, pc); break;
            case 16: wval = c->hi; break;
            case 17: wreg = 0; c->hi = a; break;
            case 18: wval = c->lo; break;
            case 19: wreg = 0; c->lo = a; break;
            case 24: wreg = 0; rs_mult(c, a, b); break;
            case 25: wreg = 0; rs_multu(c, a, b); break;
            case 26: wreg = 0; rs_div(c, a, b); break;
            case 27: wreg = 0; rs_divu(c, a, b); break;
            case 32: case 33: wval = a + b; break;
            case 34: case 35: wval = a - b; break;
            case 36: wval = a & b; break;
            case 37: wval = a | b; break;
            case 38: wval = a ^ b; break;
            case 39: wval = ~(a | b); break;
            case 42: wval = (s32)a < (s32)b; break;
            case 43: wval = a < b; break;
            default: wreg = 0; rs_illegal(c, pc, w); break;
            }
            break;
        case 1: is_br = true; taken = rt & 1 ? (s32)a >= 0 : (s32)a < 0; target = pc + 4 + (simm << 2);
            if ((rt & 0x1E) == 0x10) { lnk = 31; call = taken; } break;
        case 2: is_br = taken = true; target = ((pc + 4) & 0xF0000000u) | (w & 0x3FFFFFF) << 2; break;
        case 3: is_br = taken = call = true; lnk = 31; target = ((pc + 4) & 0xF0000000u) | (w & 0x3FFFFFF) << 2; break;
        case 4: is_br = true; taken = a == b; target = pc + 4 + (simm << 2); break;
        case 5: is_br = true; taken = a != b; target = pc + 4 + (simm << 2); break;
        case 6: is_br = true; taken = (s32)a <= 0; target = pc + 4 + (simm << 2); break;
        case 7: is_br = true; taken = (s32)a > 0; target = pc + 4 + (simm << 2); break;
        case 8: case 9: wreg = (int)rt; wval = a + simm; break;
        case 10: wreg = (int)rt; wval = (s32)a < (s32)simm; break;
        case 11: wreg = (int)rt; wval = a < simm; break;
        case 12: wreg = (int)rt; wval = a & imm; break;
        case 13: wreg = (int)rt; wval = a | imm; break;
        case 14: wreg = (int)rt; wval = a ^ imm; break;
        case 15: wreg = (int)rt; wval = imm << 16; break;
        case 16:
            if (w >> 25 & 1) rs_rfe(c);
            else if (rs == 0) { nreg = (int)rt; nval = c->cop0[rd]; }
            else if (rs == 4) rs_mtc0(c, (int)rd, b);
            break;
        case 18:
            if (w >> 25 & 1) gte_op(c, w & 0x1FFFFFF);
            else if (rs == 0) { nreg = (int)rt; nval = gte_mfc2(c, (int)rd); }
            else if (rs == 2) { nreg = (int)rt; nval = c->gc[rd]; }
            else if (rs == 4) gte_mtc2(c, (int)rd, b);
            else if (rs == 6) gte_ctc2(c, (int)rd, b);
            break;
        case 32: nreg = (int)rt; nval = (u32)(s32)(s8)rd8(a + simm); break;
        case 33: nreg = (int)rt; nval = (u32)(s32)(s16)rd16(a + simm); break;
        case 35: nreg = (int)rt; nval = rd32(a + simm); break;
        case 36: nreg = (int)rt; nval = rd8(a + simm); break;
        case 37: nreg = (int)rt; nval = rd16(a + simm); break;
        case 34: nreg = (int)rt; nval = rs_lwl(a + simm, ld_reg == (int)rt ? ld_val : b); break;
        case 38: nreg = (int)rt; nval = rs_lwr(a + simm, ld_reg == (int)rt ? ld_val : b); break;
        case 40: wr8(a + simm, b); break;
        case 41: wr16(a + simm, b); break;
        case 43: wr32(a + simm, b); break;
        case 42: rs_swl(a + simm, b); break;
        case 46: rs_swr(a + simm, b); break;
        case 0x32: gte_mtc2(c, (int)rt, rd32(a + simm)); break;
        case 0x3A: wr32(a + simm, gte_mfc2(c, (int)rt)); break;
        default: rs_illegal(c, pc, w); break;
        }
        if (ld_reg && ld_reg != nreg) r[ld_reg] = ld_val;
        if (wreg) r[wreg] = wval;
        r[0] = 0;
        ld_reg = nreg; ld_val = nval;
        if (!is_br) { pc += 4; c->cyc -= op >= 32 && op <= 38 ? 5 : 1; continue; }

        /* branch: run the delay slot, then transfer */
        u32 next = pc + 8;
        if (lnk) r[lnk] = next;
        {
            u32 dpc = pc + 4, dw = rd32(dpc);
            if (dw) {                              /* one-instruction activation */
                extern void rs_step_delay(Cpu *c, u32 pc, u32 w, int *ld_reg, u32 *ld_val);
                rs_step_delay(c, dpc, dw, &ld_reg, &ld_val);
            } else if (ld_reg) { r[ld_reg] = ld_val; ld_reg = 0; }
        }
        c->cyc -= 2;
        if (!taken) { pc = next; continue; }
        if (call) {
            if (ld_reg) { r[ld_reg] = ld_val; ld_reg = 0; }
            c->pc = target;
            g_fn[FN_INDEX(target)](c);
            if (c->pc != next) return;
            pc = next;
        } else if (jr) {
            if (ld_reg) { r[ld_reg] = ld_val; ld_reg = 0; }
            c->pc = target;
            return;                                /* dispatcher or caller continues at c->pc */
        } else {
            pc = target;
            GuestFn f = g_fn[FN_INDEX(pc)];
            if (f != rs_interp) {                  /* control entered native code */
                if (ld_reg) r[ld_reg] = ld_val;
                c->pc = pc;
                f(c);
                return;
            }
        }
        if (c->cyc <= 0) {
            c->pc = pc;
            rs_event(c);
            if (c->pc != pc) return;
        }
    }
}

/* Executes a single non-branch instruction in a delay slot. */
void rs_step_delay(Cpu *c, u32 pc, u32 w, int *ld_reg, u32 *ld_val) {
    u32 *r = c->r, op = w >> 26, rs = w >> 21 & 31, rt = w >> 16 & 31, rd = w >> 11 & 31, imm = w & 0xFFFF;
    u32 simm = (u32)(s32)(s16)imm, a = r[rs], b = r[rt];
    int nreg = 0, wreg = 0; u32 nval = 0, wval = 0;
    switch (op) {
    case 0:
        wreg = (int)rd;
        switch (w & 63) {
        case 0: wval = b << (w >> 6 & 31); break;
        case 2: wval = b >> (w >> 6 & 31); break;
        case 3: wval = (u32)((s32)b >> (w >> 6 & 31)); break;
        case 4: wval = b << (a & 31); break;
        case 6: wval = b >> (a & 31); break;
        case 7: wval = (u32)((s32)b >> (a & 31)); break;
        case 16: wval = c->hi; break;
        case 17: wreg = 0; c->hi = a; break;
        case 18: wval = c->lo; break;
        case 19: wreg = 0; c->lo = a; break;
        case 24: wreg = 0; rs_mult(c, a, b); break;
        case 25: wreg = 0; rs_multu(c, a, b); break;
        case 26: wreg = 0; rs_div(c, a, b); break;
        case 27: wreg = 0; rs_divu(c, a, b); break;
        case 32: case 33: wval = a + b; break;
        case 34: case 35: wval = a - b; break;
        case 36: wval = a & b; break;
        case 37: wval = a | b; break;
        case 38: wval = a ^ b; break;
        case 39: wval = ~(a | b); break;
        case 42: wval = (s32)a < (s32)b; break;
        case 43: wval = a < b; break;
        default: wreg = 0; rs_illegal(c, pc, w); break;
        }
        break;
    case 8: case 9: wreg = (int)rt; wval = a + simm; break;
    case 10: wreg = (int)rt; wval = (s32)a < (s32)simm; break;
    case 11: wreg = (int)rt; wval = a < simm; break;
    case 12: wreg = (int)rt; wval = a & imm; break;
    case 13: wreg = (int)rt; wval = a | imm; break;
    case 14: wreg = (int)rt; wval = a ^ imm; break;
    case 15: wreg = (int)rt; wval = imm << 16; break;
    case 16:
        if (w >> 25 & 1) rs_rfe(c);
        else if (rs == 0) { nreg = (int)rt; nval = c->cop0[rd]; }
        else if (rs == 4) rs_mtc0(c, (int)rd, b);
        break;
    case 18:
        if (w >> 25 & 1) gte_op(c, w & 0x1FFFFFF);
        else if (rs == 0) { nreg = (int)rt; nval = gte_mfc2(c, (int)rd); }
        else if (rs == 2) { nreg = (int)rt; nval = c->gc[rd]; }
        else if (rs == 4) gte_mtc2(c, (int)rd, b);
        else if (rs == 6) gte_ctc2(c, (int)rd, b);
        break;
    case 32: nreg = (int)rt; nval = (u32)(s32)(s8)rd8(a + simm); break;
    case 33: nreg = (int)rt; nval = (u32)(s32)(s16)rd16(a + simm); break;
    case 35: nreg = (int)rt; nval = rd32(a + simm); break;
    case 36: nreg = (int)rt; nval = rd8(a + simm); break;
    case 37: nreg = (int)rt; nval = rd16(a + simm); break;
    case 34: nreg = (int)rt; nval = rs_lwl(a + simm, *ld_reg == (int)rt ? *ld_val : b); break;
    case 38: nreg = (int)rt; nval = rs_lwr(a + simm, *ld_reg == (int)rt ? *ld_val : b); break;
    case 40: wr8(a + simm, b); break;
    case 41: wr16(a + simm, b); break;
    case 43: wr32(a + simm, b); break;
    case 42: rs_swl(a + simm, b); break;
    case 46: rs_swr(a + simm, b); break;
    case 0x32: gte_mtc2(c, (int)rt, rd32(a + simm)); break;
    case 0x3A: wr32(a + simm, gte_mfc2(c, (int)rt)); break;
    default: rs_illegal(c, pc, w); break;
    }
    if (*ld_reg && *ld_reg != nreg) r[*ld_reg] = *ld_val;
    if (wreg) r[wreg] = wval;
    r[0] = 0;
    *ld_reg = nreg; *ld_val = nval;
}
