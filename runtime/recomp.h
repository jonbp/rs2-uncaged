/* Interface between recompiled guest code and the runtime. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>


typedef uint8_t u8;   typedef int8_t s8;
typedef uint16_t u16; typedef int16_t s16;
typedef uint32_t u32; typedef int32_t s32;
typedef uint64_t u64; typedef int64_t s64;

typedef struct Cpu {
    u32 r[32];
    u32 hi, lo;
    u32 pc;
    s32 cyc;            /* cycles left until the next hardware event */
    u32 cop0[16];
    u32 gd[32], gc[32]; /* GTE data / control registers */
    u32 tag[32];        /* vertex record each register's value came from, 0 if none (prov.c) */
    u32 gt[3], v0src;   /* same for SXY0-2; guest address VXY0 was loaded from */
} Cpu;

typedef void (*GuestFn)(Cpu *c);

typedef struct { u32 addr; GuestFn fn; } RecompEntry;
typedef struct { u32 addr, lo, hi, hash; GuestFn fn; } RecompFunc;
/* Where standalone code must differ from the disc's (play.c). Translated code has these changes in it. */
enum { SITE_LIMIT, SITE_AND_S, SITE_AND_T, SITE_AND_ST, SITE_VERTEX, SITE_RING, SITE_RING_LEFT, SITE_PLACE_1, SITE_PLACE_2 };
typedef struct { u32 addr, kind; } RecompSite;
/* On other versions of the disc: from here on, things are this much further than on the European one. */
typedef struct { u32 from; s32 by; } RecompMove;
#define MOVED_AWAY INT32_MIN                       /* there is no counterpart */
typedef struct RecompImage {
    const char *name;
    u32 text_lo, text_hi, text_hash;
    const RecompEntry *entries; size_t n_entries;  /* function starts and resume points */
    const RecompFunc *funcs;    size_t n_funcs;
    const u32 *image_entries;   size_t n_image_entries;
    /* only in standalone/, where entries is empty and funcs has no code */
    const RecompSite *sites;    size_t n_sites;
    /* in both, but not for the European disc */
    const RecompMove *moves;    size_t n_moves;
} RecompImage;
/* A version of the disc. */
typedef struct RecompDisc {
    const char *name, *code, *exe;                 /* European, SCES-01922, and the program on it, which tells the versions apart */
    int lines;                                     /* height of its pictures */
    const RecompImage *images[4];                  /* loader, front, game_a, game_b */
} RecompDisc;

#define RAM_SIZE 0x200000u
#define FN_INDEX(a) (((a) & 0x1FFFFFu) >> 2)

extern u8 g_ram[RAM_SIZE];
extern u8 g_scratch[0x400];
extern GuestFn g_fn[RAM_SIZE / 4];

/* ---- control flow --------------------------------------------------- */
#define MUSTTAIL __attribute__((musttail))

#define CALL(target, ret) \
    do { c->pc = (target); g_fn[FN_INDEX(c->pc)](c); if (__builtin_expect(c->pc != (ret), 0)) return; } while (0)
#define TAIL(target) \
    do { c->pc = (target); MUSTTAIL return g_fn[FN_INDEX(c->pc)](c); } while (0)
#define RET(target) do { c->pc = (target); return; } while (0)
#define SYSCALL(next) \
    do { c->pc = (next); rs_syscall(c); if (c->pc != (next)) return; } while (0)
/* Runs pending hardware events; an interrupt handler may switch threads. */
#define POLL(at) \
    do { if (__builtin_expect(c->cyc <= 0, 0)) { \
        c->pc = (at); rs_event(c); if (c->pc != (at)) return; } } while (0)

/* At the end of a loop that only waits for an interrupt to change something in memory, and would
 * go round again: nothing can happen before the next hardware event, so go straight to it. The
 * cycles come out as if the loop had run, n at a time. */
#define WAIT_LOOP(n) \
    do { if (c->cyc > 0) c->cyc -= (c->cyc + (n) - 1) / (n) * (n); } while (0)

void rs_event(Cpu *c);
void rs_syscall(Cpu *c);
void rs_break(Cpu *c, u32 pc);
void rs_illegal(Cpu *c, u32 pc, u32 w);
void rs_mtc0(Cpu *c, int reg, u32 v);
static inline void rs_rfe(Cpu *c) { c->cop0[12] = (c->cop0[12] & ~0xFu) | ((c->cop0[12] >> 2) & 0xF); }

/* ---- memory --------------------------------------------------------- */
u32 io_rd32(u32 a); u32 io_rd16(u32 a); u32 io_rd8(u32 a);
void io_wr32(u32 a, u32 v); void io_wr16(u32 a, u32 v); void io_wr8(u32 a, u32 v);

#define PHYS(a) ((a) & 0x1FFFFFFFu)
#define IS_RAM(p) ((p) < 0x800000u)
#define IS_SPAD(p) (((p) & ~0x3FFu) == 0x1F800000u)
/* Memory a PlayStation does not have, for the view distance setting (view.c). It lies
 * after the RAM's mirrors, where the 24-bit links of a drawing list still reach it. */
#define EXT_BASE 0x800000u
#define EXT_SIZE 0x800000u
#define IS_EXT(p) ((p) - EXT_BASE < EXT_SIZE)

static inline u32 rd32(u32 a) {
    u32 p = PHYS(a), v;
    if (__builtin_expect(IS_RAM(p), 1)) { memcpy(&v, g_ram + (p & 0x1FFFFC), 4); return v; }
    if (IS_SPAD(p)) { memcpy(&v, g_scratch + (p & 0x3FC), 4); return v; }
    return io_rd32(a);
}
static inline u32 rd16(u32 a) {
    u32 p = PHYS(a); u16 v;
    if (__builtin_expect(IS_RAM(p), 1)) { memcpy(&v, g_ram + (p & 0x1FFFFE), 2); return v; }
    if (IS_SPAD(p)) { memcpy(&v, g_scratch + (p & 0x3FE), 2); return v; }
    return io_rd16(a);
}
static inline u32 rd8(u32 a) {
    u32 p = PHYS(a);
    if (__builtin_expect(IS_RAM(p), 1)) return g_ram[p & 0x1FFFFF];
    if (IS_SPAD(p)) return g_scratch[p & 0x3FF];
    return io_rd8(a);
}
static inline void wr32(u32 a, u32 v) {
    u32 p = PHYS(a);
    if (__builtin_expect(IS_RAM(p), 1)) { memcpy(g_ram + (p & 0x1FFFFC), &v, 4); return; }
    if (IS_SPAD(p)) { memcpy(g_scratch + (p & 0x3FC), &v, 4); return; }
    io_wr32(a, v);
}
static inline void wr16(u32 a, u32 v) {
    u32 p = PHYS(a); u16 h = (u16)v;
    if (__builtin_expect(IS_RAM(p), 1)) { memcpy(g_ram + (p & 0x1FFFFE), &h, 2); return; }
    if (IS_SPAD(p)) { memcpy(g_scratch + (p & 0x3FE), &h, 2); return; }
    io_wr16(a, v);
}
static inline void wr8(u32 a, u32 v) {
    u32 p = PHYS(a);
    if (__builtin_expect(IS_RAM(p), 1)) { g_ram[p & 0x1FFFFF] = (u8)v; return; }
    if (IS_SPAD(p)) { g_scratch[p & 0x3FF] = (u8)v; return; }
    io_wr8(a, v);
}

/* ---- vertex tags (prov.c) ------------------------------------------- */
extern u32 g_tag_ram[RAM_SIZE / 4], g_tag_spad[256];
extern u32 g_tag_ext[EXT_SIZE / 4];
static inline u32 tag_rd(u32 a) {
    u32 p = PHYS(a);
    return IS_RAM(p) ? g_tag_ram[(p & 0x1FFFFF) >> 2] : IS_SPAD(p) ? g_tag_spad[(p & 0x3FF) >> 2] : IS_EXT(p) ? g_tag_ext[(p - EXT_BASE) >> 2] : 0;
}
static inline void tag_wr(u32 a, u32 t) {
    u32 p = PHYS(a);
    if (IS_RAM(p)) g_tag_ram[(p & 0x1FFFFF) >> 2] = t; else if (IS_SPAD(p)) g_tag_spad[(p & 0x3FF) >> 2] = t; else if (IS_EXT(p)) g_tag_ext[(p - EXT_BASE) >> 2] = t;
}

/* ---- unaligned access ----------------------------------------------- */
static inline u32 rs_lwl(u32 a, u32 old) {
    u32 m = rd32(a & ~3u), s = (a & 3) * 8;
    return (old & (0x00FFFFFFu >> s)) | (m << (24 - s));
}
static inline u32 rs_lwr(u32 a, u32 old) {
    u32 m = rd32(a & ~3u), s = (a & 3) * 8;
    return s ? (old & (0xFFFFFF00u << (24 - s))) | (m >> s) : m;
}
static inline void rs_swl(u32 a, u32 v) {
    u32 b = a & ~3u, m = rd32(b), s = (a & 3) * 8;
    wr32(b, s == 24 ? v : (m & (0xFFFFFF00u << s)) | (v >> (24 - s)));
}
static inline void rs_swr(u32 a, u32 v) {
    u32 b = a & ~3u, m = rd32(b), s = (a & 3) * 8;
    wr32(b, s ? (m & (0x00FFFFFFu >> (24 - s))) | (v << s) : v);
}

/* ---- multiply / divide ---------------------------------------------- */
static inline void rs_mult(Cpu *c, u32 a, u32 b) { s64 p = (s64)(s32)a * (s32)b; c->lo = (u32)p; c->hi = (u32)((u64)p >> 32); }
static inline void rs_multu(Cpu *c, u32 a, u32 b) { u64 p = (u64)a * b; c->lo = (u32)p; c->hi = (u32)(p >> 32); }
static inline void rs_div(Cpu *c, u32 a, u32 b) {
    if (b == 0) { c->lo = (s32)a < 0 ? 1u : 0xFFFFFFFFu; c->hi = a; }
    else if (a == 0x80000000u && b == 0xFFFFFFFFu) { c->lo = a; c->hi = 0; }
    else { c->lo = (u32)((s32)a / (s32)b); c->hi = (u32)((s32)a % (s32)b); }
}
static inline void rs_divu(Cpu *c, u32 a, u32 b) {
    if (b == 0) { c->lo = 0xFFFFFFFFu; c->hi = a; } else { c->lo = a / b; c->hi = a % b; }
}

/* ---- geometry coprocessor ------------------------------------------- */
void gte_op(Cpu *c, u32 cmd);
u32  gte_mfc2(Cpu *c, int reg);
void gte_mtc2(Cpu *c, int reg, u32 v);
void gte_ctc2(Cpu *c, int reg, u32 v);


/* Polygons are kept this many framebuffer pixels outside the 4:3 picture: wide on
 * each side, tall above and below. See WideCull in recomp/recomp.py. */
extern u32 g_wide, g_tall;
static inline u32 rs_wide_x(u32 v) { return (v & 0x7FFF7FFFu) | ((v + g_wide) & 0x8000u) | ((v + (g_tall << 16)) & 0x80000000u); }
/* Pieces of the shock wave (shock.c), whose corners are not packed. */
void rs_ring(Cpu *c);
static inline u32 rs_ring_left(u32 a, u32 b, u32 d, u32 e, u32 lim) { u32 m = (lim & 0xFFFFu) >= 300 ? g_wide : 0; return (a + m) & (b + m) & (d + m) & (e + m) & 0x8000u; }
/* The place of a track polygon's packets, by the address of its entry (view.c). */
extern bool g_view_on;
u32 view_place(u32 entry, u32 place);
static inline u32 rs_track_place(u32 entry, u32 place) { return __builtin_expect(g_view_on, 0) ? view_place(entry, place) : place; }
static inline u32 rs_wide_limit(u32 lim) { return (lim & 0xFFFFu) >= 300 ? lim + g_wide + (g_tall << 16) : lim; }   /* full-width views only */
