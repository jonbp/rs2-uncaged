#!/usr/bin/env python3
"""Static recompiler: PlayStation (R3000A + GTE) code images -> C.

usage: recomp.py <config/images.json> <extracted disc dir> <output dir>
       recomp.py --standalone <config/images.json> <extracted disc dir> <output dir>

--standalone writes no code, only what runtime/play.c needs to run the game's code from
the disc: addresses of functions and of changes (SITE_ in runtime/recomp.h), and checksums to
recognise each image. The result is part of the repository, in standalone/, with a file for each
version of the disc. Make them again, each from its own disc, after a change to config/images.json or
to what is changed in the game's code.

Execution model of the emitted code
-----------------------------------
Each guest function becomes `void <image>_<addr>(Cpu *c)`. Guest registers live
in *c. Calls go through g_fn[], a table indexed by guest address, so that mods
can replace any function at run time and so that images which share an address
range can be swapped.

  * A caller sets r31 and c->pc, calls g_fn[target], then checks that c->pc is
    the return address. If not (longjmp, thread switch, exception return), it
    returns too, so the C stack unwinds to the dispatcher in the runtime, which
    resumes at c->pc.
  * To make that possible, every call-return point and loop header is also an
    entry point: functions start with a switch on c->pc.
  * Loop headers and function entries count cycles and poll for hardware events.
    Loops that only wait for an interrupt skip to the next event (waits).
"""
import collections, concurrent.futures, json, os, struct, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
from rs2archive import Archive  # noqa: E402

RA = 31


def s16(x):
    return x - 0x10000 if x & 0x8000 else x


class Insn:
    __slots__ = ("a", "w", "op", "rs", "rt", "rd", "sh", "fn", "imm", "simm")

    def __init__(self, a, w):
        self.a, self.w = a, w
        self.op, self.rs, self.rt = w >> 26, (w >> 21) & 31, (w >> 16) & 31
        self.rd, self.sh, self.fn = (w >> 11) & 31, (w >> 6) & 31, w & 63
        self.imm = w & 0xFFFF
        self.simm = s16(self.imm)

    @property
    def btarget(self):
        return (self.a + 4 + (self.simm << 2)) & 0xFFFFFFFF

    @property
    def jtarget(self):
        return (self.a + 4) & 0xF0000000 | (self.w & 0x3FFFFFF) << 2

    def is_branch(self):
        return self.op in (1, 4, 5, 6, 7)

    def is_jump(self):
        return self.op in (2, 3) or self.op == 0 and self.fn in (8, 9)

    def has_delay(self):
        return self.is_branch() or self.is_jump()

    def is_always(self):          # beq $x,$x
        return self.op == 4 and self.rs == self.rt

    def links(self):
        return self.op == 1 and self.rt in (16, 17)

    def is_load(self):            # results that arrive after a delay slot
        return self.op in (32, 33, 35, 36, 37) or \
            self.op in (0x10, 0x12) and self.rs in (0, 2) and not self.w >> 25 & 1

    def valid(self):
        op, fn = self.op, self.fn
        if op == 0:
            if fn in (0, 2, 3):
                return self.rs == 0
            return fn in (4, 6, 7, 8, 9, 12, 13, 16, 17, 18, 19, 24, 25, 26, 27,
                          32, 33, 34, 35, 36, 37, 38, 39, 42, 43)
        if op == 1:
            return self.rt in (0, 1, 16, 17)
        if op == 0x10:
            return self.rs in (0, 4) or self.rs == 16 and fn == 16
        if op == 0x12:
            return bool(self.w >> 25 & 1) or self.rs in (0, 2, 4, 6)
        return op in (2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 32, 33, 34, 35,
                      36, 37, 38, 40, 41, 42, 43, 46, 0x32, 0x3A)

    def cycles(self):
        """Approximate cost. Loads stall for the RAM access; code is assumed cached."""
        if 32 <= self.op <= 38 or self.op == 0x32:
            return 4
        if self.op == 0 and self.fn in (24, 25):
            return 6
        if self.op == 0 and self.fn in (26, 27):
            return 20
        if self.op == 0x12 and self.w >> 25 & 1:
            return {0x01: 15, 0x30: 23, 0x06: 8, 0x12: 8, 0x28: 5}.get(self.w & 63, 10)
        return 1

    def reads(self):
        op, fn = self.op, self.fn
        if op == 0:
            if fn in (0, 2, 3):
                return {self.rt}
            if fn in (8, 9, 17, 19):
                return {self.rs}
            if fn in (12, 13, 16, 18):
                return set()
            return {self.rs, self.rt}
        if op in (2, 3, 15):
            return set()
        if op in (4, 5) or op in (34, 38, 40, 41, 42, 43, 46):
            return {self.rs, self.rt}
        if op in (0x10, 0x12):
            return {self.rt} if not self.w >> 25 & 1 and self.rs in (4, 6) else set()
        return {self.rs}

    def writes(self):
        op, fn = self.op, self.fn
        if op == 0:
            return None if fn in (8, 12, 13, 17, 19, 24, 25, 26, 27) else self.rd
        if op in (8, 9, 10, 11, 12, 13, 14, 15, 32, 33, 34, 35, 36, 37, 38):
            return self.rt
        if op in (0x10, 0x12) and not self.w >> 25 & 1 and self.rs in (0, 2):
            return self.rt
        return RA if op == 3 or self.links() else None


def waits(top, end, insn, leaders):
    """Whether the branch at `end` closes a loop that does nothing but wait: it only reads RAM, at
    addresses it spells out, and every round starts from the same values, so all rounds are the
    same until an interrupt changes that memory. The same rule as waits() in runtime/play.c."""
    if not 0 <= end - top <= 32 or any(a in leaders for a in range(top + 4, end + 8, 4)):
        return False
    value, written, used_first = {0: 0}, set(), set()
    for a in range(top, end + 8, 4):
        i = insn(a)
        used_first |= {x for x in i.reads() if x and x not in written}
        w = i.writes()
        if a == end or not w:
            if a != end and not (i.op == 0 and i.fn in (0, 2, 3) or i.op in (8, 9, 10, 11, 12, 13, 14, 15)):
                return False
            continue
        v = None
        if i.op == 15:
            v = i.imm << 16
        elif i.op in (8, 9) and i.rs in value:
            v = value[i.rs] + i.simm
        elif i.op in (32, 33, 35, 36, 37):
            if i.rs not in value or (value[i.rs] + i.simm) & 0x1FFFFFFF >= 0x800000:
                return False
            n = insn(a + 4)
            if a + 4 <= end + 4 and w in n.reads():
                return False                    # sees the old value: not worth the trouble
        elif not (i.op == 0 and i.fn in (0, 2, 3, 32, 33, 34, 35, 36, 37, 38, 39, 42, 43) or i.op in (8, 9, 10, 11, 12, 13, 14)):
            return False
        written.add(w)
        value.pop(w, None)
        if v is not None:
            value[w] = v
    return not used_first & written


def R(n):
    return f"r[{n}]" if n else "0u"


def body(i):
    """C statement for one non-control instruction ('' for nop)."""
    op, fn, rs, rt, rd, sh = i.op, i.fn, i.rs, i.rt, i.rd, i.sh
    if i.w == 0:
        return ""
    ea = f"{R(rs)} + {i.simm & 0xFFFFFFFF:#x}u" if i.simm else R(rs)
    if op == 0:
        D = f"r[{rd}] = "
        if fn == 16: e = "c->hi"
        elif fn == 18: e = "c->lo"
        elif fn == 17: return f"c->hi = {R(rs)};"
        elif fn == 19: return f"c->lo = {R(rs)};"
        elif fn == 24: return f"rs_mult(c, {R(rs)}, {R(rt)});"
        elif fn == 25: return f"rs_multu(c, {R(rs)}, {R(rt)});"
        elif fn == 26: return f"rs_div(c, {R(rs)}, {R(rt)});"
        elif fn == 27: return f"rs_divu(c, {R(rs)}, {R(rt)});"
        elif fn == 13: return f"rs_break(c, {i.a:#x}u);"
        elif fn == 0: e = f"{R(rt)} << {sh}"
        elif fn == 2: e = f"{R(rt)} >> {sh}"
        elif fn == 3: e = f"(u32)((s32){R(rt)} >> {sh})"
        elif fn == 4: e = f"{R(rt)} << ({R(rs)} & 31)"
        elif fn == 6: e = f"{R(rt)} >> ({R(rs)} & 31)"
        elif fn == 7: e = f"(u32)((s32){R(rt)} >> ({R(rs)} & 31))"
        elif fn in (32, 33): e = R(rs) if rt == 0 else R(rt) if rs == 0 else f"{R(rs)} + {R(rt)}"
        elif fn in (34, 35): e = f"{R(rs)} - {R(rt)}"
        elif fn == 36: e = f"{R(rs)} & {R(rt)}"
        elif fn == 37: e = R(rs) if rt == 0 else R(rt) if rs == 0 else f"{R(rs)} | {R(rt)}"
        elif fn == 38: e = f"{R(rs)} ^ {R(rt)}"
        elif fn == 39: e = f"~({R(rs)} | {R(rt)})"
        elif fn == 42: e = f"(s32){R(rs)} < (s32){R(rt)}"
        elif fn == 43: e = f"{R(rs)} < {R(rt)}"
        else: return f"rs_illegal(c, {i.a:#x}u, {i.w:#x}u);"
        return D + e + ";" if rd else ""
    if op in (0x10, 0x12):
        co = i.w >> 25 & 1
        if op == 0x10:
            if co: return "rs_rfe(c);"
            if rs == 0: return f"r[{rt}] = c->cop0[{rd}];" if rt else ""
            return f"rs_mtc0(c, {rd}, {R(rt)});"
        if co: return f"gte_op(c, {i.w & 0x1FFFFFF:#x}u);"
        if rs == 0: return f"r[{rt}] = gte_mfc2(c, {rd});" if rt else ""
        if rs == 2: return f"r[{rt}] = c->gc[{rd}];" if rt else ""
        if rs == 4: return f"gte_mtc2(c, {rd}, {R(rt)});"
        return f"gte_ctc2(c, {rd}, {R(rt)});"
    if op in (8, 9): e = f"{i.simm & 0xFFFFFFFF:#x}u" if rs == 0 else ea
    elif op == 10: e = f"(s32){R(rs)} < {i.simm}"
    elif op == 11: e = f"{R(rs)} < {i.simm & 0xFFFFFFFF:#x}u"
    elif op == 12: e = f"{R(rs)} & {i.imm:#x}u"
    elif op == 13: e = f"{R(rs)} | {i.imm:#x}u"
    elif op == 14: e = f"{R(rs)} ^ {i.imm:#x}u"
    elif op == 15: e = f"{i.imm << 16:#x}u"
    elif op == 32: e = f"(u32)(s32)(s8)rd8({ea})"
    elif op == 33: e = f"(u32)(s32)(s16)rd16({ea})"
    elif op == 35: e = f"rd32({ea})"
    elif op == 36: e = f"rd8({ea})"
    elif op == 37: e = f"rd16({ea})"
    elif op == 34: e = f"rs_lwl({ea}, {R(rt)})"
    elif op == 38: e = f"rs_lwr({ea}, {R(rt)})"
    elif op == 40: return f"wr8({ea}, {R(rt)});"
    elif op == 41: return f"wr16({ea}, {R(rt)});"
    elif op == 43: return f"wr32({ea}, {R(rt)});"
    elif op == 42: return f"rs_swl({ea}, {R(rt)});"
    elif op == 46: return f"rs_swr({ea}, {R(rt)});"
    elif op == 0x32: return f"gte_mtc2(c, {rt}, rd32({ea}));"
    elif op == 0x3A: return f"wr32({ea}, gte_mfc2(c, {rt}));"
    else: return f"rs_illegal(c, {i.a:#x}u, {i.w:#x}u);"
    if rt == 0:
        return f"(void)({e});" if 32 <= op <= 38 else ""
    return f"r[{rt}] = {e};"


def tag_code(i):
    """Moves vertex tags (runtime/prov.c) the way instruction i moves its value.

    Projected vertices are copied, offset (sprites) and split into halves on the
    way to a GPU packet, so those operations keep the tag; anything else drops it.
    Runs before the instruction, while its address registers are still intact.
    """
    if i.w == 0:
        return ""
    op, fn, rs, rt, rd = i.op, i.fn, i.rs, i.rt, i.rd
    ea = f"{R(rs)} + {i.simm & 0xFFFFFFFF:#x}u" if i.simm else R(rs)
    T = lambda n: f"T[{n}]" if n else "0"
    either = lambda a, b: T(a) if not b or a == b else T(b) if not a else f"T[{a}] ? T[{a}] : T[{b}]"
    if op == 0:
        w = i.writes()
        if not w or fn == 9:
            return ""
        if fn in (0, 2, 3): e = T(rt)
        elif fn in (32, 33, 34, 35, 36, 37): e = either(rs, rt)
        else: e = "0"
        return "" if e == f"T[{w}]" else f"T[{w}] = {e};"
    if op == 0x12 and not i.w >> 25 & 1:
        if rs == 0:
            return f"T[{rt}] = " + (f"c->gt[{min(rd, 14) - 12}];" if 12 <= rd <= 15 else "0;") if rt else ""
        if rs == 4 and rd == 0:
            return "c->v0src = 0;"
        if rs == 4 and 12 <= rd <= 14:
            return f"c->gt[{rd - 12}] = {T(rt)};"
        return ""
    if op == 0x32:
        if rt == 0:
            return f"c->v0src = {ea};"
        return f"c->gt[{rt - 12}] = tag_rd({ea});" if 12 <= rt <= 14 else ""
    if op == 0x3A:
        return f"tag_wr({ea}, " + (f"c->gt[{min(rt, 14) - 12}]" if 12 <= rt <= 15 else "0") + ");"
    if op in (33, 35, 37):
        return f"T[{rt}] = tag_rd({ea});" if rt else ""
    if op in (41, 43):
        return f"tag_wr({ea}, {T(rt)});"
    if op in (8, 9, 12, 13):
        return f"T[{rt}] = {T(rs)};" if rt and rt != rs else ""
    w = i.writes()
    return f"T[{w}] = 0;" if w and not i.has_delay() else ""


def cond(i):
    a, b = f"(s32){R(i.rs)}", None
    if i.op == 4: return "1" if i.rs == i.rt else f"{R(i.rs)} == {R(i.rt)}"
    if i.op == 5: return f"{R(i.rs)} != {R(i.rt)}"
    if i.op == 6: return f"{a} <= 0"
    if i.op == 7: return f"{a} > 0"
    return f"{a} >= 0" if i.rt & 1 else f"{a} < 0"


class WideCull:
    """Widens the game's off-screen test for pictures wider than 4:3.

    Vertices are packed as y << 16 | x. A polygon is dropped when
        v0 & v1 & v2 [& v3] & 0x80008000   has a bit set (all left of / above 0), or
        (v0 - limit) | (v1 - limit) | ...  shows all of them right of / below the view,
    with limit = height << 16 | width in one global. The first test is traced back
    through its AND chain, and each vertex enters the chain through rs_wide_x(),
    which moves the left and top edges out. Loads of the limit get the margins added.
    """
    MASK = 0x80008000
    CLOBBERED = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 31}

    def __init__(self, im, f, order, limit):
        self.im, self.repl, self.odd, self.sites, self.loads = im, {}, [], 0, 0
        self.kinds = {}
        for a in order:
            i = im.insn(a)
            if i.op == 35 and i.rt and i.simm == s16(limit & 0xFFFF):
                self.repl[a] = f"r[{i.rt}] = rs_wide_limit(rd32({R(i.rs)} + {i.simm & 0xFFFFFFFF:#x}u));"
        ands = [a for a in order if im.insn(a).op == 0 and im.insn(a).fn == 36 and im.insn(a).rd]
        if not ands or not self.repl and not any(im.insn(a).w & 0xFE00003F in (0x4A000001, 0x4A000030) for a in order):
            self.repl = {}
            return
        self.preds = self.build_preds(f, order)
        for a in list(self.repl):
            i = im.insn(a)
            hi = self.const(i.rs, a)
            if hi is None or (hi + i.simm) & 0xFFFFFFFF != limit:
                del self.repl[a]
        self.loads = len(self.repl)
        self.kinds = dict.fromkeys(self.repl, "LIMIT")
        wrap, chain = collections.defaultdict(set), set()
        for a in ands:
            i = im.insn(a)
            k = i.rt if self.const(i.rt, a) == self.MASK else i.rs if self.const(i.rs, a) == self.MASK else None
            if k is None:
                continue
            self.sites += 1
            self.trace(i.rs if k == i.rt else i.rt, a, a, wrap, chain)
        for a in set(wrap):
            i = im.insn(a)
            if i.op == 0 and i.fn == 36:
                v = [f"rs_wide_x({R(n)})" if n in wrap[a] else R(n) for n in (i.rs, i.rt)]
                self.repl[a] = f"r[{i.rd}] = {v[0]} & {v[1]};"
                self.kinds[a] = "AND_" + "S" * (i.rs in wrap[a]) + "T" * (i.rt in wrap[a])
            else:                                   # first vertex of an accumulating loop
                w = i.writes()
                self.repl[a] = f"{body(i)} r[{w}] = rs_wide_x(r[{w}]);"
                self.kinds[a] = "VERTEX"

    def build_preds(self, f, order):
        """preds[a] = [(previous instruction, True if a call happened in between)]"""
        P, have = collections.defaultdict(list), set(order)
        slots = {a + 4 for a in order if self.im.insn(a).has_delay()}

        def edge(a, b, call=False):
            if b in f.addrs or b in slots:
                P[b].append((a, call))
        for a in sorted(have | slots):
            i = self.im.insn(a)
            if i.has_delay() and a in have:
                d = a + 4
                edge(a, d)
                if i.is_branch():
                    if not i.is_always():
                        edge(d, a + 8, i.links())
                    if not i.links():
                        edge(d, i.btarget)
                elif i.op == 2:
                    edge(d, i.jtarget)
                elif i.op == 3 or i.fn == 9:
                    edge(d, a + 8, True)
                else:
                    for t in f.tables.get(a, ()):
                        edge(d, t)
            elif a in have:
                edge(a, a + 4)
        return P

    def defs(self, reg, at):
        """Instructions whose value of reg can reach `at`; None stands for unknown."""
        out, seen, todo = set(), set(), [at]
        if at not in self.preds:
            out.add(None)
        while todo:
            for p, call in self.preds.get(todo.pop(), ()):
                if call and reg in self.CLOBBERED:
                    out.add(None)
                elif self.im.insn(p).writes() == reg:
                    out.add(p)
                elif p not in seen:
                    seen.add(p)
                    todo.append(p)
                    if p not in self.preds:
                        out.add(None)
        return out

    def const(self, reg, at):
        if reg == 0:
            return 0
        vals = set()
        for a in self.defs(reg, at):
            i = self.im.insn(a) if a is not None else None
            v = None
            if i is not None and i.op == 15:
                v = i.imm << 16
            elif i is not None and i.op in (9, 13):
                b = self.const(i.rs, a) if i.rs != reg or a != at else None
                if b is not None:
                    v = (b + i.simm) & 0xFFFFFFFF if i.op == 9 else b | i.imm
            vals.add(v)
        return vals.pop() if len(vals) == 1 else None

    def trace(self, reg, at, site, wrap, chain):
        """Follow reg, used at `at`, back to the vertices that were ANDed into it."""
        if reg == 0:
            return
        D = self.defs(reg, at)
        isand = {a for a in D if a is not None and self.im.insn(a).op == 0 and self.im.insn(a).fn == 36}
        if not isand:
            if self.const(reg, at) is None:         # a constant is only the chain's start value
                wrap[at].add(reg)
        else:
            for a in D - isand:                     # start value of an accumulator
                i = self.im.insn(a) if a is not None else None
                if i is None:
                    self.odd.append((site, "unknown start value"))
                elif not (i.op in (9, 13, 15) and i.rs == 0):
                    wrap[a].add(reg)
        for a in isand - chain:
            chain.add(a)
            i = self.im.insn(a)
            self.trace(i.rs, a, site, wrap, chain)
            if i.rt != i.rs:
                self.trace(i.rt, a, site, wrap, chain)


class Func:
    def __init__(self, start):
        self.start = start
        self.addrs = set()        # instruction addresses reached in sequence
        self.tables = {}          # jr address -> list of targets
        self.span = (start, start)


class Image:
    def __init__(self, name, data, base, text, entries, extra=()):
        self.name, self.base = name, base
        self.data = data
        n = len(data) // 4
        self.W = struct.unpack(f"<{n}I", data[:n * 4])
        self.t0, self.t1 = text[0], min(text[1], base + n * 4)
        self.entries = list(entries)
        self.starts = set(entries) | set(extra)
        self.funcs = {}
        self.icache = {}
        self.unresolved = []
        self.wait_loops = 0
        self.warn = []
        self.view_limit = self.shock_wave = None
        self.track_places = []
        self.changes = {}         # address -> kind, a SITE_ in runtime/recomp.h without that prefix
        self.tags = False
        self.wide_sites = [0, 0]
        self.wide_odd = []

    def word(self, a):
        return self.W[(a - self.base) >> 2]

    def insn(self, a):
        i = self.icache.get(a)
        if i is None:
            i = self.icache[a] = Insn(a, self.word(a))
        return i

    def in_text(self, a):
        return self.t0 <= a < self.t1 and a & 3 == 0

    def shock_sites(self, f, order):
        """The shock wave's own off-screen test (runtime/shock.c). Its corners are not packed:
        a piece goes when x0 & x1 & x2 & x3 & 0x8000. Its loop starts after the ring is complete."""
        def first(w):
            return next((a for a in order if self.word(a) == w), None)
        loop, left = first(0x27B500E0), first(0x30628000)       # addiu s5, sp, 0xe0; andi v0, v1, 0x8000
        if loop is None or left is None or left < loop:
            raise SystemExit(f"{self.name}: the shock wave at {f.start:#x} does not look as expected")
        self.changes.update({loop: "RING", left: "RING_LEFT"})
        return {loop: body(self.insn(loop)) + " rs_ring(c);",
                left: "r[2] = rs_ring_left(r[12], r[6], r[8], r[5], rd32(r[29] + 0x290u));"}

    def place_sites(self, f, order):
        """Where the track's polygons get the number of their packets: lw rs, off(base); andi rd, rs, 0x7ff
        or 0xfff. The view distance setting (runtime/view.c) gives them other numbers."""
        out = {}
        for a in range(order[0], order[-1] + 4, 4):             # order leaves out delay slots
            i = self.insn(a)
            if i.op != 12 or i.imm not in (0x7FF, 0xFFF):
                continue
            lw = next((p for p in (self.insn(a - 4), self.insn(a - 8)) if p.op == 35 and p.rt == i.rs), None)
            if lw is None or lw.rs == lw.rt:
                raise SystemExit(f"{self.name}: no load for the packet number at {a:#x}")
            self.changes[a] = "PLACE_1" if self.insn(a - 4) is lw else "PLACE_2"
            out[a] = f"r[{i.rt}] = rs_track_place(r[{lw.rs}] + {lw.simm & 0xFFFFFFFF:#x}u, r[{i.rs}] & {i.imm:#x}u);"
        if len(out) != 2:
            raise SystemExit(f"{self.name}: {len(out)} packet numbers in {f.start:#x}, not 2")
        return out

    # -- analysis ---------------------------------------------------------
    def jump_table(self, a, reg):
        """Targets of `jr reg` at a when it is a compiler switch, else None."""
        return self.near_table(a, reg) or self.hoisted_table(a, reg)

    def def_of(self, a, reg, limit=700):
        """Nearest earlier instruction (in address order) that writes reg."""
        for p in range(a - 4, max(self.t0, a - 4 * limit) - 4, -4):
            i = self.insn(p)
            if i.valid() and i.writes() == reg:
                return i
        return None

    def const_of(self, a, reg):
        """Value of reg at a when built by lui+addiu, possibly copied."""
        for _ in range(4):
            d = self.def_of(a, reg)
            if d is None:
                return None
            if d.op == 9 and d.rs:
                h = self.def_of(d.a, d.rs)
                return (h.imm << 16) + d.simm & 0xFFFFFFFF if h and h.op == 15 else None
            if d.op == 0 and d.fn in (33, 37) and 0 in (d.rs, d.rt):
                a, reg = d.a, d.rs or d.rt
                continue
            return None
        return None

    def hoisted_table(self, a, reg):
        """Switch whose table base was moved out of a loop into another register."""
        lw = self.def_of(a, reg, 8)
        if lw is None or lw.op != 35:
            return None
        bases = []
        add = self.def_of(lw.a, lw.rs, 8)
        if add is not None and add.op == 0 and add.fn == 33:
            bases = [self.const_of(add.a, x) for x in (add.rs, add.rt) if x]
        bases.append(self.const_of(lw.a, lw.rs))
        # A pointer stepped through the table: skip its own increments.
        p = lw.a
        for _ in range(4):
            d = self.def_of(p, lw.rs)
            if d is None or not (d.op == 9 and d.rs == lw.rs):
                break
            p = d.a
            bases.append(self.const_of(p, lw.rs))
        bound = next((self.insn(q).imm for q in range(a - 4, a - 100, -4)
                      if self.insn(q).op == 11), 256)
        for b in bases:
            if b is None:
                continue
            b = (b + lw.simm) & 0xFFFFFFFF
            out = []
            while len(out) < bound and self.base <= b < self.base + len(self.data) - 3 and \
                    b & 3 == 0 and self.in_text(self.word(b)):
                out.append(self.word(b))
                self.table_words.add(b)
                b += 4
            if out:
                return out
        return None

    def near_table(self, a, reg):
        lo = None
        bound = None
        hi = {}
        for k in range(1, 40):
            p = a - 4 * k
            if p < self.t0:
                break
            i = self.insn(p)
            if lo is None:
                if i.op == 35 and i.rt == reg:
                    lo = i.simm
                elif i.writes() == reg:
                    return None
                continue
            if bound is None and i.op == 11:
                bound = i.imm
            if i.op == 9 and i.rs == i.rt and i.rt not in hi:
                hi[i.rt] = i.simm
            if i.op == 15:
                base = ((i.imm << 16) + hi.get(i.rt, 0) + lo) & 0xFFFFFFFF
                if self.base <= base < self.base + len(self.data) - 4 and \
                        self.in_text(self.word(base)):
                    for q in range(k, min(k + 14, (a - self.t0) >> 2)):
                        if bound is not None:
                            break
                        j = self.insn(a - 4 * q)
                        if j.op == 11:
                            bound = j.imm
                    out = []
                    n = bound if bound else 256
                    for t in range(n):
                        if base + 4 * t >= self.base + len(self.data):
                            break
                        w = self.word(base + 4 * t)
                        if not self.in_text(w):
                            break
                        out.append(w)
                    self.table_words.update(base + 4 * t for t in range(len(out)))
                    return out
                hi.pop(i.rt, None)
            if i.w == 0x03E00008:
                break
        return None

    def explore(self, start):
        f = Func(start)
        work = [start]
        ok = True
        while work:
            pc = work.pop()
            while True:
                if pc in f.addrs or not self.in_text(pc):
                    break
                if pc != start and pc in self.starts:
                    break
                i = self.insn(pc)
                if not i.valid():
                    ok = False
                    break
                f.addrs.add(pc)
                if not i.has_delay():
                    pc += 4
                    continue
                if i.is_branch():
                    work.append(i.btarget)
                    if i.is_always():
                        break
                    pc += 8
                elif i.op == 2:
                    work.append(i.jtarget)
                    break
                elif i.op == 3 or i.fn == 9:
                    pc += 8
                else:
                    if i.rs != RA:
                        t = self.jump_table(pc, i.rs)
                        if t:
                            f.tables[pc] = t
                            work.extend(t)
                    break
        f.span = (min(f.addrs, default=start), max(f.addrs, default=start) + 4)
        f.ok = ok
        return f

    def looks_like_start(self, a):
        """True when straight-line code before a cannot fall into it."""
        if not self.in_text(a) or not self.insn(a).valid():
            return False
        p = a - 4
        while p >= self.t0 and self.word(p) == 0:
            p -= 4
        for q in (p, p - 4):         # nop delay slot, or a filled one
            if q >= self.t0:
                i = self.insn(q)
                if i.op == 2 or i.op == 0 and i.fn == 8 and i.w >> 26 == 0:
                    return True
        return a == self.t0

    def analyse(self):
        self.table_words = set()
        # 1. direct call targets, found by following code from known starts
        done = {}
        work = list(self.starts)
        while True:
            while work:
                s = work.pop()
                if s in done or not self.in_text(s):
                    continue
                f = self.explore(s)
                done[s] = f
                for a in f.addrs:
                    i = self.insn(a)
                    if i.op == 3 and self.in_text(i.jtarget) and i.jtarget not in self.starts:
                        self.starts.add(i.jtarget)
                        work.append(i.jtarget)
            # 2. code addresses built with lui/addiu or stored in data
            new = set()
            covered = set()
            for f in done.values():
                covered |= f.addrs
            for f in done.values():
                his = {}
                for a in sorted(f.addrs):
                    for i in (self.insn(a), self.insn(a + 4)) if self.insn(a).has_delay() else (self.insn(a),):
                        if i.op == 15:
                            his[i.rt] = i.imm << 16
                        elif i.op in (9, 13) and i.rs in his:
                            v = (his[i.rs] + i.simm) & 0xFFFFFFFF if i.op == 9 else his[i.rs] | i.imm
                            if v not in self.starts and self.looks_like_start(v):
                                new.add(v)
                            if i.rt != i.rs:
                                continue
                            his.pop(i.rs)
            for k, w in enumerate(self.W):
                a = self.base + 4 * k
                if self.in_text(w) and w not in self.starts and w not in new and \
                        a not in self.table_words and a not in covered and self.looks_like_start(w):
                    new.add(w)
            # 3. unreached code between functions
            if not new:
                a = self.t0
                for f in done.values():
                    for x in list(f.addrs):
                        if self.insn(x).has_delay():
                            covered.add(x + 4)
                while a < self.t1:
                    if a in covered or self.word(a) == 0:
                        a += 4
                        continue
                    if self.looks_like_start(a) and a not in self.starts:
                        f = self.explore(a)
                        if f.ok and len(f.addrs) > 1 and any(
                                self.insn(x).op in (2, 3) or self.insn(x).fn in (8, 9) and self.insn(x).op == 0
                                for x in f.addrs):
                            new.add(a)
                            break
                    a += 4
            new -= self.starts
            if not new:
                break
            self.starts |= new
            work.extend(new)
            # A new start can split functions already explored: redo those.
            for s in [s for s, f in done.items() if f.addrs & new]:
                del done[s]
                work.append(s)
        # Starts found late may cut into earlier functions: one final pass.
        self.funcs = {s: self.explore(s) for s in sorted(self.starts) if self.in_text(s)}
        self.funcs = {s: f for s, f in self.funcs.items() if f.addrs}

    # -- emission ---------------------------------------------------------
    def emit(self, f):
        nm = f"{self.name}_{f.start:08X}"
        order = sorted(f.addrs)
        wide = {}
        if self.view_limit is not None:
            wc = WideCull(self, f, order, self.view_limit)
            wide = wc.repl
            self.changes.update(wc.kinds)
            self.wide_odd += wc.odd
            self.wide_sites[0] += wc.sites
            self.wide_sites[1] += wc.loads
        if f.start == self.shock_wave:
            wide.update(self.shock_sites(f, order))
        if f.start in self.track_places:
            wide.update(self.place_sites(f, order))

        def body(i):
            t = wide.get(i.a) or globals()["body"](i)
            return (tag_code(i) + " " + t).strip() if self.tags else t

        used, resume, chunks = set(), set(), {}
        polls = {f.start}
        for a in order:                       # loop headers
            i = self.insn(a)
            t = i.btarget if i.is_branch() else i.jtarget if i.op == 2 else None
            if t is not None and t <= a and t in f.addrs:
                polls.add(t)

        def go(t):
            if t in f.addrs:
                used.add(t)
                return f"goto L_{t:08X};"
            return f"TAIL({t:#x}u);"

        for pos, a in enumerate(order):
            i = self.insn(a)
            out = []
            nxt = order[pos + 1] if pos + 1 < len(order) else None
            fall = a + 4
            if not i.has_delay():
                n = self.insn(a + 4) if self.in_text(a + 4) else None
                w = i.writes()
                if i.is_load() and w and n and a + 4 in f.addrs and \
                        w in n.reads() and not (n.op in (34, 38) and n.rt == w and n.rs != w):
                    raise SystemExit(f"{self.name}: the instruction after {a:#x} needs the value from before that load, which is not supported")
                if i.op == 0 and i.fn == 12:
                    resume.add(a + 4)
                    used.add(a + 4)
                    out.append(f"SYSCALL({a + 4:#x}u);")
                else:
                    b = body(i)
                    if b:
                        out.append(b)
                if fall != nxt or fall not in f.addrs:
                    out.append(go(fall))
                chunks[a] = out
                continue
            d = self.insn(a + 4)
            if d.has_delay():
                self.warn.append(f"{a:#x}: branch in delay slot")
            db = body(d)
            fall = a + 8
            if d.is_load() and d.writes():
                t0 = i.btarget if i.is_branch() else i.jtarget if i.op in (2, 3) else None
                for t in (t0, fall if i.is_branch() else None):
                    if t and self.in_text(t) and d.writes() in self.insn(t).reads():
                        self.warn.append(f"{a:#x}: load in delay slot used at target {t:#x}")
            if i.is_branch():
                if i.links():
                    out.append(f"{{ int t = {cond(i)}; r[31] = {fall:#x}u; {db} if (t) CALL({i.btarget:#x}u, {fall:#x}u); }}")
                    resume.add(fall)
                    used.add(fall)
                elif i.is_always():
                    out += [db] if db else []
                    out.append(go(i.btarget))
                    chunks[a] = out
                    continue
                elif db:
                    out.append(f"{{ int t = {cond(i)}; {db} if (t) {go(i.btarget)} }}")
                else:
                    out.append(f"if ({cond(i)}) {go(i.btarget)}")
                if fall != nxt:
                    out.append(go(fall))
            elif i.op == 2:
                out += [db] if db else []
                out.append(go(i.jtarget))
            elif i.op == 3 or i.fn == 9:
                link = i.rd if i.op == 0 else RA
                if i.op == 3:
                    out.append(f"r[31] = {fall:#x}u; {db}")
                    out.append(f"CALL({i.jtarget:#x}u, {fall:#x}u);")
                else:
                    out.append(f"{{ u32 t = {R(i.rs)}; r[{link}] = {fall:#x}u; {db} CALL(t, {fall:#x}u); }}")
                resume.add(fall)
                used.add(fall)
                if fall != nxt or fall not in f.addrs:
                    out.append(go(fall))
            else:
                tab = f.tables.get(a)
                if i.rs == RA:
                    out.append(f"{{ u32 t = r[31]; {db} RET(t); }}" if d.writes() == RA else f"{db} RET(r[31]);")
                elif tab:
                    cs = " ".join(f"case {t:#x}u: {go(t)}" for t in sorted(set(tab)))
                    out.append(f"{{ u32 t = {R(i.rs)}; {db} switch (t) {{ {cs} default: TAIL(t); }} }}")
                else:
                    if self.bios_stub(a) is None:
                        self.unresolved.append(a)
                    out.append(f"{{ u32 t = {R(i.rs)}; {db} TAIL(t); }}")
            chunks[a] = out

        resume = {a for a in resume | polls if a in f.addrs}
        # Block lengths, for cycle counting at poll points.
        L = [f"/* {f.start:#x}..{f.span[1]:#x} */", f"void {nm}(Cpu *c) {{",
             "  u32 *const r = c->r, *const T = c->tag;" if self.tags else "  u32 *const r = c->r;"]
        others = sorted(resume - {f.start})
        if others:
            L.append("  switch (c->pc) {")
            L.append(f"  case {f.start:#x}u: break;")
            for a in others:
                used.add(a)
                L.append(f"  case {a:#x}u: goto L_{a:08X};")
            L.append("  default: break;")
            L.append("  }")
        first = order[0]
        if first != f.start:
            used.add(f.start)
            L.append(f"  goto L_{f.start:08X};")
        block_cost = self.block_costs(order, used | polls | resume)
        for a in order:
            i = self.insn(a)
            if i.is_branch() and not i.links() and i.btarget in polls and i.btarget != f.start and \
                    waits(i.btarget, a, self.insn, used | polls | resume):
                label = f"goto L_{i.btarget:08X};"
                chunks[a] = [x.replace(label, f"{{ WAIT_LOOP({block_cost[i.btarget]}); {label} }}") for x in chunks[a]]
                self.wait_loops += 1
        for a in order:
            if a in used:
                L.append(f"L_{a:08X}:;")
            if a in polls:
                L.append(f"  POLL({a:#x}u);")
            if a in block_cost:
                L.append(f"  c->cyc -= {block_cost[a]};")
            for x in chunks[a]:
                if x.strip():
                    L.append("  " + x.strip())
        L.append("}")
        text = "\n".join(L)
        # `used` can grow while emitting; labels must exist for every goto.
        missing = {a for a in used if f"L_{a:08X}:;" not in text and f"goto L_{a:08X};" in text}
        if missing:
            raise RuntimeError(f"{nm}: missing labels {[hex(m) for m in missing]}")
        return nm, text, sorted(resume)

    def bios_stub(self, a):
        p = self.word(a - 4)
        return p & 0xFF if p in (0x240A00A0, 0x240A00B0, 0x240A00C0) else None

    def block_costs(self, order, leaders):
        """Cycle cost of each basic block, keyed by the address it starts at."""
        cost = collections.Counter()
        cur, prev = None, None
        for a in order:
            i = self.insn(a)
            if cur is None or a in leaders or prev.has_delay() or a != prev.a + 4:
                cur = a
            cost[cur] += i.cycles() + (self.insn(a + 4).cycles() if i.has_delay() else 0)
            prev = i
        return cost


def fnv(words):
    h = 0x811C9DC5
    for w in words:
        h = ((h ^ w) * 0x01000193) & 0xFFFFFFFF
    return h


def find_disc(cfg, folder):
    """The version of the disc that was extracted to this folder."""
    for d in cfg["discs"]:
        if os.path.isfile(os.path.join(folder, d["exe"])):
            return d
    sys.exit(f"{folder}: no disc that is in the config; they have one of these: {', '.join(d['exe'] for d in cfg['discs'])}")


def load_images(cfg, disc):
    """The images of one version, as find_disc() gives it."""
    arc = Archive(os.path.join(disc, "SPEED.IDX"), os.path.join(disc, "SPEED.IMG"))
    for im in cfg["images"]:
        src = im["source"]
        if "exe" in src:
            d = open(os.path.join(disc, src["exe"]), "rb").read()[0x800:]
        else:
            d = arc.read(src["archive"])
        H = lambda x: int(x, 16)
        img = Image(im["name"], d, H(im["base"]), [H(x) for x in im["text"]],
                    [H(x) for x in im["entries"]], [H(x) for x in im.get("functions", [])])
        if "view_limit" in im:
            img.view_limit = H(im["view_limit"])
        if "shock_wave" in im:
            img.shock_wave = H(im["shock_wave"])
        img.track_places = [H(x) for x in im.get("track_places", [])]
        img.tags = im.get("vertex_tags", False)
        yield img


PER_FILE = 120


def write_if_changed(path, text):
    """Leave identical files alone so the C build stays incremental."""
    try:
        if open(path).read() == text:
            return
    except OSError:
        pass
    with open(path, "w") as f:
        f.write(text)


class Out:
    """Collects a file in memory; writes it on close if it differs."""
    def __init__(self, path):
        self.path, self.parts = path, []
        self.write = self.parts.append

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        if exc[0] is None:
            write_if_changed(self.path, "".join(self.parts))


def process(job):
    im, out, moves = job
    im.analyse()
    names, entries, texts = [], [], []
    owner = {}
    for s, f in im.funcs.items():
        nm, text, resume = im.emit(f)
        names.append((s, nm, f.span))
        texts.append(text)
        for a in resume:
            if a != s:
                owner.setdefault(a, nm)
    for s, nm, _ in names:
        owner[s] = nm
    decl = "".join(f"void {nm}(Cpu *c);\n" for _, nm, _ in names)
    for k in range(0, len(texts), PER_FILE):
        with Out(os.path.join(out, f"{im.name}_{k // PER_FILE:02d}.c")) as fo:
            fo.write('#include "recomp.h"\n\n' + "\n\n".join(texts[k:k + PER_FILE]) + "\n")
    with Out(os.path.join(out, f"{im.name}_table.c")) as fo:
        fo.write('#include "recomp.h"\n#include "images.h"\n\n' + decl)
        fo.write(f"\nstatic const RecompEntry entries[] = {{\n")
        for a in sorted(owner):
            fo.write(f"  {{{a:#x}u, {owner[a]}}},\n")
        fo.write("};\n\nstatic const RecompFunc funcs[] = {\n")
        for s, nm, (lo, hi) in names:
            h = fnv(im.W[(lo - im.base) >> 2:(hi - im.base) >> 2])
            fo.write(f"  {{{s:#x}u, {lo:#x}u, {hi:#x}u, {h:#x}u, {nm}}},\n")
        text_words = im.W[(im.t0 - im.base) >> 2:(im.t1 - im.base) >> 2]
        fo.write("};\n\n")
        ents = ", ".join(f"{e:#x}u" for e in im.entries)
        fo.write(f"static const u32 image_entries[] = {{{ents}}};\n")
        if moves:
            fo.write(f"static const RecompMove moves[] = {{{', '.join(moves)}}};\n")
        fo.write(f"const RecompImage image_{im.name} = {{\n"
                 f"  \"{im.name}\", {im.t0:#x}u, {im.t1:#x}u, {fnv(text_words):#x}u,\n"
                 f"  entries, sizeof entries / sizeof *entries, funcs, sizeof funcs / sizeof *funcs,\n"
                 f"  image_entries, {len(im.entries)},\n" + (f"  .moves = moves, .n_moves = {len(moves)},\n" if moves else "") + "};\n")
    covered = set()
    for f in im.funcs.values():
        covered |= f.addrs
    ntab = sum(len(f.tables) for f in im.funcs.values())
    log = []
    say = log.append
    say(f"{im.name:8s} {len(im.funcs):5d} functions {len(covered):7d} instructions "
          f"{ntab:3d} jump tables, {im.wait_loops} wait loops, {len(set(im.unresolved))} computed jumps, {len(set(im.warn))} warnings")
    if im.view_limit is not None:
        say(f"    widescreen: {im.wide_sites[0]} edge tests and {im.wide_sites[1]} limit loads widened" +
            "".join(f"\n    widescreen: unusual edge test at {a:#x}: {n}" for a, n in im.wide_odd))
    for a in sorted(set(im.unresolved)):
        say(f"    computed jump at {a:#x}")
    for w in sorted(set(im.warn)):
        say("    " + w)
    return log


def standalone(im, moves):
    """What runtime/play.c cannot see for itself, as C."""
    im.analyse()
    for f in im.funcs.values():
        im.emit(f)                                          # finds im.changes
    funcs = []
    for s in sorted(im.funcs):
        lo, hi = im.funcs[s].span
        funcs.append(f"{{{s:#x}, {lo:#x}, {hi:#x}, {fnv(im.W[(lo - im.base) >> 2:(hi - im.base) >> 2]):#x}, NULL}}")

    def rows(items, per):
        return "".join("    " + ", ".join(items[k:k + per]) + ",\n" for k in range(0, len(items), per))
    n, text = im.name, fnv(im.W[(im.t0 - im.base) >> 2:(im.t1 - im.base) >> 2])
    out = f"\nstatic const u32 {n}_entries[] = {{{', '.join(f'{e:#x}' for e in im.entries)}}};\n"
    out += f"static const RecompFunc {n}_funcs[] = {{\n{rows(funcs, 3)}}};\n"
    if im.changes:
        out += f"static const RecompSite {n}_sites[] = {{\n{rows([f'{{{a:#x}, SITE_{k}}}' for a, k in sorted(im.changes.items())], 5)}}};\n"
    if moves:
        out += f"static const RecompMove {n}_moves[] = {{\n{rows(moves, 6)}}};\n"
    out += (f"static const RecompImage {n} = {{\n    .name = \"{n}\", .text_lo = {im.t0:#x}, .text_hi = {im.t1:#x}, .text_hash = {text:#x},\n"
            f"    .funcs = {n}_funcs, .n_funcs = N({n}_funcs), .image_entries = {n}_entries, .n_image_entries = N({n}_entries),\n"
            + (f"    .sites = {n}_sites, .n_sites = N({n}_sites),\n" if im.changes else "")
            + (f"    .moves = {n}_moves, .n_moves = N({n}_moves),\n" if moves else "") + "};\n")
    return out, f"{n:8s} {len(im.funcs):5d} functions, {len(im.changes)} changes"


def moved(path, disc, im):
    """Rows for RecompImage.moves: where things are that the runtime and mods know by their European address."""
    rows = json.load(open(os.path.join(os.path.dirname(path), disc["moved"])))[im] if "moved" in disc else []
    return [f"{{{a}, {'MOVED_AWAY' if by is None else by}}}" for a, by in rows]


def disc_text(disc):
    images = ", ".join(f"&image_{im['name']}" for im in disc["images"])
    return (f"const RecompDisc disc_{disc['id']} = {{.name = \"{disc['name']}\", .code = \"{disc['code']}\", .exe = \"{disc['exe']}\", .lines = {disc['lines']},\n"
            f"    .images = {{{images}}}}};\n")


def main_standalone(path, folder, out):
    os.makedirs(out, exist_ok=True)
    cfg = json.load(open(path))
    disc = find_disc(cfg, folder)
    text = ("/* Made by: python3 recomp/recomp.py --standalone config/images.json disc standalone\n"
            f" *\n * Where things are in the four parts of the game's code on the {disc['name']} disc, for runtime/play.c.\n"
            " * There is no code from the game in here, only addresses and checksums. */\n"
            '#include "images.h"\n\n#define N(a) (sizeof (a) / sizeof *(a))\n')
    with concurrent.futures.ProcessPoolExecutor() as pool:
        images = list(load_images(disc, folder))
        for t, log in pool.map(standalone, images, [moved(path, disc, im.name) for im in images]):
            text += t
            print(log)
    write_if_changed(os.path.join(out, disc["id"] + ".c"), text + "\n" + disc_text(disc).replace("&image_", "&"))
    ids = [d["id"] for d in cfg["discs"]]
    write_if_changed(os.path.join(out, "images.h"), "/* made by recomp.py --standalone */\n#pragma once\n#include \"recomp.h\"\n"
                     f"extern const RecompDisc {', '.join('disc_' + i for i in ids)};\n"
                     f"#define RECOMP_DISCS {', '.join('&disc_' + i for i in ids)}\n")


def main():
    if sys.argv[1:2] == ["--standalone"]:
        return main_standalone(*sys.argv[2:5])
    path, folder, out = sys.argv[1:4]
    disc = find_disc(json.load(open(path)), folder)
    os.makedirs(out, exist_ok=True)
    names = [im["name"] for im in disc["images"]]
    with concurrent.futures.ProcessPoolExecutor() as pool:
        for log in pool.map(process, ((im, out, moved(path, disc, im.name)) for im in load_images(disc, folder))):
            print("\n".join(log))
    with Out(os.path.join(out, "images.h")) as fo:
        fo.write("/* generated by recomp.py */\n#pragma once\n#include \"recomp.h\"\n")
        fo.write("".join(f"extern const RecompImage image_{n};\n" for n in names))
        fo.write(f"extern const RecompDisc disc_{disc['id']};\n#define RECOMP_DISCS &disc_{disc['id']}\n")
    with Out(os.path.join(out, "disc.c")) as fo:
        fo.write('#include "images.h"\n' + disc_text(disc))


if __name__ == "__main__":
    main()
