/* Bus, interrupt controller, DMA, timers, event scheduler, dispatcher. */
#include "runtime.h"
#include <stdarg.h>
#include <stdlib.h>

u8 g_ram[RAM_SIZE];
u8 g_scratch[0x400];
GuestFn g_fn[RAM_SIZE / 4];
Cpu g_cpu;
bool g_quit, g_verbose;
u32 g_stop_pc;
u32 g_istat, g_imask;
u64 g_frame, g_interp_entries;

void rs_log(const char *fmt, ...) {
    if (!g_verbose) return;
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
}
void rs_fatal(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fprintf(stderr, "\n  pc=%08x ra=%08x sp=%08x frame=%llu\n", g_cpu.pc, g_cpu.r[31], g_cpu.r[29], (unsigned long long)g_frame);
    exit(1);
}

/* ---- events ---------------------------------------------------------- */
static u64 ev_time[EV_COUNT];
static u64 t_base;         /* time when the current slice began */
static s32 t_slice;        /* length of the slice, in CPU cycles */
/* CPU cycles per clock tick. Above 1 the game gets through more work per frame
 * than a PS1 could, so it never misses a vblank; hardware timing is unchanged. */
int g_cpu_speed = 1;
static int cpu_extra = 1;
static int g_cpu_boost = 1;                              /* what is in force now */
bool g_in_menus;                                         /* the menus draw as often as they can, so there a faster CPU would speed them up */

u64 rs_now(void) { return t_base + (u64)((s64)(t_slice - g_cpu.cyc) / g_cpu_boost); }
void rs_poke(void) { if (g_cpu.cyc > 0) { t_slice -= g_cpu.cyc; g_cpu.cyc = 0; } }
void ev_at(int ev, u64 when) {
    ev_time[ev] = when;
    if (when == EV_NEVER) return;
    u64 now = rs_now();
    s64 d = (s64)(when - now);
    if (d * g_cpu_boost < g_cpu.cyc) {   /* shorten the running slice */
        s32 nd = d < 0 ? 0 : (s32)d * g_cpu_boost;
        if (g_cpu.cyc > nd) { t_slice -= g_cpu.cyc - nd; g_cpu.cyc = nd; }
    }
}
void ev_in(int ev, u64 cycles) { ev_at(ev, rs_now() + cycles); }

/* ---- interrupts ------------------------------------------------------ */
void irq_raise(int n) { g_istat |= 1u << n; if (g_istat & g_imask) rs_poke(); }
static bool irq_ready(const Cpu *c) {
    return (g_istat & g_imask & 0x7FF) && (c->cop0[12] & 0x401) == 0x401;
}
void rs_mtc0(Cpu *c, int reg, u32 v) {
    if (reg == 13) v = (c->cop0[13] & ~0x300u) | (v & 0x300);
    c->cop0[reg] = v;
    if (reg == 12) rs_poke();
}

/* ---- timers ---------------------------------------------------------- */
typedef struct { u32 mode, target, count; u64 last; } Timer;   /* last: tick index at last sync */
static Timer tmr[3];

#define PAL_LINE_NUM 3406ull
#define VIDEO_PAL 53203425ull
#define VIDEO_NTSC 53693182ull
static u64 line_cycles_q16(void) {
    return gpu_is_pal() ? (3406ull * CPU_HZ << 16) / VIDEO_PAL : (3413ull * CPU_HZ << 16) / VIDEO_NTSC;
}
/* The game advances by a fixed amount every two vblanks, so the vblank rate sets
 * its speed. The European version runs its 30-per-second logic at PAL's 25;
 * --speed ntsc gives it NTSC's shorter frames. Sound and disc keep their own clocks. */
bool g_ntsc_speed;
static u64 frame_cycles(void) {
    if (gpu_is_pal() && g_ntsc_speed) return 3413ull * 263 * CPU_HZ / VIDEO_NTSC;
    return line_cycles_q16() * (gpu_is_pal() ? 314 : 263) >> 16;
}
u64 vblank_ns(void) { return frame_cycles() * 1000000000ull / CPU_HZ; }
static u64 ticks_at(int n, u64 t) {
    u32 src = tmr[n].mode >> 8 & 3;
    if (n == 2) return src & 2 ? t >> 3 : t;
    if (!(src & 1)) return t;
    if (n == 1) return (u64)(((unsigned __int128)t << 16) / line_cycles_q16());
    return (u64)((unsigned __int128)t * (gpu_is_pal() ? VIDEO_PAL : VIDEO_NTSC) / CPU_HZ / 8);
}
static void timer_sync(int n) {
    Timer *t = &tmr[n];
    u64 now = ticks_at(n, rs_now()), d = now - t->last;
    t->last = now;
    if (!d) return;
    u32 period = t->mode & 8 ? t->target + 1 : 0x10000;
    u64 c = t->count + d;
    bool hit = t->count < t->target ? c >= t->target : c >= (u64)t->target + period;
    bool ovf = !(t->mode & 8) && c >= 0xFFFF;
    if (hit) t->mode |= 0x800;
    if (ovf) t->mode |= 0x1000;
    t->count = (u32)(c % period);
    if ((hit && t->mode & 0x10) || (ovf && t->mode & 0x20)) {
        t->mode &= ~0x400u;
        irq_raise(IRQ_TMR0 + n);
        if (!(t->mode & 0x40)) t->mode &= ~0x30u;           /* one-shot */
        t->mode |= 0x400;
    }
}
static void timer_schedule(void) {
    u64 best = EV_NEVER, now = rs_now();
    for (int n = 0; n < 3; n++) {
        Timer *t = &tmr[n];
        if (!(t->mode & 0x30)) continue;
        u32 period = t->mode & 8 ? t->target + 1 : 0x10000, goal = t->mode & 0x10 ? t->target : 0xFFFF;
        u64 left = t->count < goal ? goal - t->count : goal + period - t->count;
        u32 src = t->mode >> 8 & 3;
        u64 cyc = left;
        if (n == 2 && src & 2) cyc = left * 8;
        else if (n == 1 && src & 1) cyc = left * line_cycles_q16() >> 16;
        else if (n == 0 && src & 1) cyc = left * 5;
        if (now + cyc + 1 < best) best = now + cyc + 1;
    }
    ev_at(EV_TIMER, best);
}
static u32 timer_rd(u32 a) {
    int n = a >> 4 & 3;
    if (n > 2) return 0;
    timer_sync(n);
    switch (a & 0xC) {
    case 0: return tmr[n].count & 0xFFFF;
    case 4: { u32 m = tmr[n].mode; tmr[n].mode &= ~0x1800u; return m; }
    case 8: return tmr[n].target;
    }
    return 0;
}
static void timer_wr(u32 a, u32 v) {
    int n = a >> 4 & 3;
    if (n > 2) return;
    timer_sync(n);
    switch (a & 0xC) {
    case 0: tmr[n].count = v & 0xFFFF; break;
    case 4: tmr[n].mode = (v & 0x3FF) | 0x400; tmr[n].count = 0; tmr[n].last = ticks_at(n, rs_now()); break;
    case 8: tmr[n].target = v & 0xFFFF; break;
    }
    timer_schedule();
}

/* ---- DMA ------------------------------------------------------------- */
static struct { u32 madr, bcr, chcr; } dma[7];
static u32 dpcr = 0x07654321, dicr;
static const bool g_trace_dma = false;
static u32 dma_pending;                  /* channels whose completion interrupt is due */

static void dma_done(int ch, u32 words) {
    dma[ch].chcr &= ~0x11000000u;
    dma_pending |= 1u << ch;
    ev_in(EV_DMA, 200 + (words < 4096 ? words : 4096));
}
static void dma_event(void) {
    ev_at(EV_DMA, EV_NEVER);
    bool before = dicr >> 31;
    for (int ch = 0; ch < 7; ch++)
        if (dma_pending >> ch & 1 && dicr >> (16 + ch) & 1) dicr |= 1u << (24 + ch);
    dma_pending = 0;
    bool m = (dicr >> 15 & 1) || ((dicr >> 23 & 1) && ((dicr >> 16) & (dicr >> 24) & 0x7F));
    dicr = (dicr & 0x7FFFFFFFu) | (u32)m << 31;
    if (m && !before) irq_raise(IRQ_DMA);
}
static void dma_start(int ch) {
    u32 chcr = dma[ch].chcr, madr = dma[ch].madr & 0x1FFFFC, bcr = dma[ch].bcr;
    u32 sync = chcr >> 9 & 3, bs = bcr & 0xFFFF, bc = bcr >> 16;
    u32 words = sync == 1 ? bs * (bc ? bc : 0x10000) : (bs ? bs : 0x10000);
    if (g_trace_dma) rs_log("dma%d chcr=%08x madr=%06x words=%u dpcr=%08x dicr=%08x\n", ch, chcr, madr, words, dpcr, dicr);
    if (!(chcr & 0x01000000)) return;
    if (sync == 0 && !(chcr & 0x10000000)) return;
    if (!(dpcr >> (ch * 4 + 3) & 1)) return;
    switch (ch) {
    case 0:
        mdec_dma_in(madr, words);
        dma_done(0, words);
        if (dma[1].chcr & 0x01000000) dma_start(1);   /* output was waiting for this */
        return;
    case 1:
        if (mdec_available() < words) return;         /* stays busy until input arrives */
        mdec_dma_out(madr, words);
        break;
    case 2: gpu_dma(madr, bcr, chcr); if (sync == 2) dma[ch].madr = 0xFFFFFF; break;
    case 3: cd_dma(madr, words); break;
    case 4: spu_dma(madr, words, !(chcr & 1)); break;
    case 6:                               /* ordering table clear */
        for (u32 i = 0; i < words; i++, madr = (madr - 4) & 0x1FFFFC) {
            u32 v = i == words - 1 ? 0xFFFFFF : (madr - 4) & 0x1FFFFF;
            memcpy(g_ram + madr, &v, 4);
        }
        break;
    default: break;
    }
    dma_done(ch, words);
}
static u32 dma_rd(u32 a) {
    int ch = a >> 4 & 7;
    if (ch == 7) return (a & 0xF) == 0 ? dpcr : (a & 0xF) == 4 ? dicr : 0;
    switch (a & 0xC) { case 0: return dma[ch].madr; case 4: return dma[ch].bcr; default: return dma[ch].chcr; }
}
static void dma_wr(u32 a, u32 v) {
    int ch = a >> 4 & 7;
    if (ch == 7) {
        if ((a & 0xF) == 0) { dpcr = v; for (int i = 0; i < 7; i++) if (dma[i].chcr & 0x01000000) dma_start(i); }
        else if ((a & 0xF) == 4) {
            u32 flags = (dicr & 0x7F000000u) & ~(v & 0x7F000000u);
            dicr = (v & 0x00FF803Fu) | flags;
            bool m = (dicr >> 15 & 1) || ((dicr >> 23 & 1) && ((dicr >> 16) & (dicr >> 24) & 0x7F));
            dicr |= (u32)m << 31;
        }
        return;
    }
    switch (a & 0xC) {
    case 0: dma[ch].madr = v & 0xFFFFFF; break;
    case 4: dma[ch].bcr = v; break;
    default: dma[ch].chcr = ch == 6 ? (v & 0x51000000) | 2 : v & 0x71770703; dma_start(ch); break;
    }
}

/* Byte or halfword write: the other bytes keep their value. DICR's top byte is
 * write-1-to-clear, so it must read as zero here unless it is being written. */
static void dma_wr_part(u32 p, u32 v, u32 mask) {
    u32 s = (p & 3) * 8, o = dma_rd(p & ~3u);
    if ((p & 0x7C) == 0x74) o &= 0x00FFFFFFu;
    dma_wr(p & ~3u, (o & ~(mask << s)) | (v & mask) << s);
}

/* ---- I/O bus --------------------------------------------------------- */
static u32 memctl[16], ramsize = 0xB88, cachectl;

u32 io_rd32(u32 a) {
    u32 p = PHYS(a);
    if (g_ext && IS_EXT(p)) { u32 v; memcpy(&v, g_ext + (p - EXT_BASE & ~3u), 4); return v; }
    if (p >= 0x1F801000 && p < 0x1F803000) {
        if (p < 0x1F801040) return memctl[(p & 0x3F) >> 2];
        if (p < 0x1F801060) return sio_rd(p) | (p & 2 ? 0 : sio_rd(p + 2) << 16);
        if (p == 0x1F801060) return ramsize;
        if (p == 0x1F801070) return g_istat;
        if (p == 0x1F801074) return g_imask;
        if (p >= 0x1F801080 && p < 0x1F801100) return dma_rd(p);
        if (p >= 0x1F801100 && p < 0x1F801130) return timer_rd(p);
        if (p >= 0x1F801800 && p < 0x1F801804) return cd_rd8(p);
        if (p == 0x1F801810) return gpu_read();
        if (p == 0x1F801814) return gpu_stat();
        if (p >= 0x1F801820 && p < 0x1F801828) return mdec_rd(p);
        if (p >= 0x1F801C00 && p < 0x1F802000) return spu_rd16(p) | spu_rd16(p + 2) << 16;
    }
    if (a == 0xFFFE0130) return cachectl;
    rs_log("bus: read32 %08x (pc~%08x)\n", a, g_cpu.pc);
    return p >= 0x1F000000 && p < 0x1F800000 ? 0xFFFFFFFFu : 0;
}
u32 io_rd16(u32 a) {
    u32 p = PHYS(a);
    if (p >= 0x1F801C00 && p < 0x1F802000) return spu_rd16(p);
    if (p >= 0x1F801040 && p < 0x1F801060) return sio_rd(p);
    if (p >= 0x1F801800 && p < 0x1F801804) return cd_rd8(p) | cd_rd8(p + 1) << 8;
    return io_rd32(a & ~3u) >> ((a & 2) * 8) & 0xFFFF;
}
u32 io_rd8(u32 a) {
    u32 p = PHYS(a);
    if (p >= 0x1F801800 && p < 0x1F801804) return cd_rd8(p);
    if (p >= 0x1F801040 && p < 0x1F801060) return sio_rd(p) & 0xFF;
    if (p >= 0x1F801C00 && p < 0x1F802000) return spu_rd16(p & ~1u) >> ((p & 1) * 8) & 0xFF;
    return io_rd32(a & ~3u) >> ((a & 3) * 8) & 0xFF;
}
void io_wr32(u32 a, u32 v) {
    u32 p = PHYS(a);
    if (g_ext && IS_EXT(p)) { memcpy(g_ext + (p - EXT_BASE & ~3u), &v, 4); return; }
    if (p >= 0x1F801000 && p < 0x1F803000) {
        if (p < 0x1F801040) { memctl[(p & 0x3F) >> 2] = v; return; }
        if (p < 0x1F801060) { sio_wr(p, v); return; }
        if (p == 0x1F801060) { ramsize = v; return; }
        if (p == 0x1F801070) { g_istat &= v; return; }
        if (p == 0x1F801074) { g_imask = v & 0x7FF; rs_poke(); return; }
        if (p >= 0x1F801080 && p < 0x1F801100) { dma_wr(p, v); return; }
        if (p >= 0x1F801100 && p < 0x1F801130) { timer_wr(p, v); return; }
        if (p >= 0x1F801800 && p < 0x1F801804) { cd_wr8(p, v); return; }
        if (p == 0x1F801810) { gpu_gp0(v); return; }
        if (p == 0x1F801814) { gpu_gp1(v); return; }
        if (p >= 0x1F801820 && p < 0x1F801828) { mdec_wr(p, v); return; }
        if (p >= 0x1F801C00 && p < 0x1F802000) { spu_wr16(p, v & 0xFFFF); spu_wr16(p + 2, v >> 16); return; }
        if (p >= 0x1F802000) return;       /* expansion 2: POST / debug */
    }
    if (a == 0xFFFE0130) { cachectl = v; return; }
    rs_log("bus: write32 %08x = %08x (pc~%08x)\n", a, v, g_cpu.pc);
}
void io_wr16(u32 a, u32 v) {
    u32 p = PHYS(a);
    v &= 0xFFFF;
    if (g_ext && IS_EXT(p)) { u16 h = (u16)v; memcpy(g_ext + (p - EXT_BASE & ~1u), &h, 2); return; }
    if (p >= 0x1F801C00 && p < 0x1F802000) { spu_wr16(p, v); return; }
    if (p >= 0x1F801040 && p < 0x1F801060) { sio_wr(p, v); return; }
    if (p >= 0x1F801070 && p < 0x1F801078) {
        if (p == 0x1F801070) g_istat &= v | 0xFFFF0000u; else if (p == 0x1F801074) { g_imask = v & 0x7FF; rs_poke(); }
        return;
    }
    if (p >= 0x1F801080 && p < 0x1F801100) {
        dma_wr_part(p, v, 0xFFFF); return;
    }
    io_wr32(a & ~3u, v << ((a & 2) * 8));
}
void io_wr8(u32 a, u32 v) {
    u32 p = PHYS(a);
    v &= 0xFF;
    if (g_ext && IS_EXT(p)) { g_ext[p - EXT_BASE] = (u8)v; return; }
    if (p >= 0x1F801800 && p < 0x1F801804) { cd_wr8(p, v); return; }
    if (p >= 0x1F801040 && p < 0x1F801060) { sio_wr(p, v); return; }
    if (p >= 0x1F801080 && p < 0x1F801100) {
        dma_wr_part(p, v, 0xFF); return;
    }
    if (p >= 0x1F802000 && p < 0x1F803000) return;
    io_wr32(a & ~3u, v << ((a & 3) * 8));
}

/* ---- event dispatch -------------------------------------------------- */
static void run_due(void) {
    for (int guard = 0; guard < 64; guard++) {
        u64 now = rs_now();
        int k = -1;
        for (int i = 0; i < EV_COUNT; i++)
            if (ev_time[i] <= now && (k < 0 || ev_time[i] < ev_time[k])) k = i;
        if (k < 0) return;
        switch (k) {
        case EV_VBLANK: {
            u64 t = ev_time[EV_VBLANK];
            ev_time[EV_VBLANK] = t + frame_cycles();
            g_frame++;
            gpu_vblank();
            host_vblank();
            irq_raise(IRQ_VBLANK);
            break;
        }
        case EV_CD: cd_event(); break;
        case EV_CD_SECTOR: cd_sector_event(); break;
        case EV_SIO: sio_event(); break;
        case EV_SPU: spu_run_event(); break;
        case EV_DMA: dma_event(); break;
        case EV_TIMER: for (int i = 0; i < 3; i++) timer_sync(i); timer_schedule(); break;
        }
    }
}
/* Guest profile: which function is running at fixed intervals (--profile). */
bool g_profile; u64 g_profile_from;
u32 g_wide, g_tall;
static struct { u32 fn, n; } prof[4096];
static u64 prof_next;
static void prof_pc(u32 pc) {
    for (u32 i = 0, k = pc * 0x9E3779B1u >> 20; i < 4096; i++, k = (k + 1) & 4095)
        if (!prof[k].n || prof[k].fn == pc) { prof[k].fn = pc; prof[k].n++; return; }
}
void profile_report(void) {
    u32 total = 0;
    for (int i = 0; i < 4096; i++) total += prof[i].n;
    for (int r = 0; r < 25 && total; r++) {
        int b = 0;
        for (int i = 1; i < 4096; i++) if (prof[i].n > prof[b].n) b = i;
        if (!prof[b].n) break;
        printf("  %5.1f%%  %08x\n", 100.0 * prof[b].n / total, prof[b].fn); prof[b].n = 0;
    }
}
static void new_slice(Cpu *c) {
    u64 now = rs_now(), next = now + 100000;
    for (int i = 0; i < EV_COUNT; i++) if (ev_time[i] < next) next = ev_time[i];
    if (g_profile && next > now + 2000) next = now + 2000;
    t_base = now;
    g_cpu_boost = (g_in_menus ? 1 : g_cpu_speed) * cpu_extra;
    t_slice = next > now ? (s32)(next - now) * g_cpu_boost : 1;
    c->cyc = t_slice;
}
/* For work that a PS1 never had to do: until this is set back to 1, it takes only 1/n of the time. */
void rs_cpu_extra(int n) { if (n != cpu_extra) { cpu_extra = n; new_slice(&g_cpu); } }
void rs_event(Cpu *c) {
    if (g_profile && rs_now() >= prof_next && g_frame >= g_profile_from) { prof_pc(c->pc); prof_next = rs_now() + 2000; }
    run_due();
    new_slice(c);
    if (irq_ready(c)) { bios_exception(c); if (c->cyc <= 0) new_slice(c); }
    if (g_quit) { if (!g_stop_pc) g_stop_pc = c->pc; c->pc = 0xFFFFFFFCu; }            /* unwind everything */
}

void rs_break(Cpu *c, u32 pc) { (void)c; rs_fatal("break at %08x", pc); }
void rs_illegal(Cpu *c, u32 pc, u32 w) { (void)c; rs_fatal("illegal instruction %08x at %08x", w, pc); }

static u32 seen_interp[256]; static int n_seen;
void rs_note_interp(u32 pc) {
    g_interp_entries++;
    for (int i = 0; i < n_seen; i++) if (seen_interp[i] == pc) return;
    if (n_seen < 256) { seen_interp[n_seen++] = pc; rs_log("interp: entering %08x (ra=%08x)\n", pc, g_cpu.r[31]); }
}

void rs_run(Cpu *c) {
    while (!g_quit) {
        if ((PHYS(c->pc) >= RAM_SIZE * 4 || c->pc & 3)) rs_fatal("jump to bad address %08x", c->pc);
        g_fn[FN_INDEX(c->pc)](c);
    }
}

void hw_reset(void) {
    for (int i = 0; i < EV_COUNT; i++) ev_time[i] = EV_NEVER;
    memset(g_ram, 0, sizeof g_ram);
    gpu_reset(); spu_reset(); cd_reset(); sio_reset(); mdec_reset();
    g_cpu.cyc = t_slice = 0;
    ev_in(EV_VBLANK, frame_cycles());
}
