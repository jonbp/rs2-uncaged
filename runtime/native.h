/* Functions of the game that are written again in C because they take the most time. */
#pragma once
#include "runtime.h"

typedef struct Native {
    u32 addr, size, hash;              /* in the European game_a; hash of its code without the addresses in it */
    GuestFn fn;
    u8 table, entries;                 /* which of at[] is a jump table that the C code stands for; 0 entries: none */
    /* worked out when its part of the game is loaded */
    GuestFn orig; bool same; u32 at[40];  /* same: the game's code is what the C was written from; at: the addresses in it, in order. Below 0x10000: from r28 */
} Native;
extern Native track_lights, track_paint, track_draw, contact_reach, contact_find, contact_hit;

/* At the start of a native function: a mod changed the original, so that must run. */
#define NATIVE(n) do { if (__builtin_expect(!(n).same, 0)) { (n).orig(c); return; } } while (0)

/* The places where the original lets interrupts in, at the top of every loop. They must come at the same moments in ours: the sound
 * chip is one of them, and the order in which the game and its interrupts do things would change too. t: cycles not yet counted. */
bool native_pause(Cpu *c, u32 at);                            /* false: the program is being closed */
#define PAUSE(at) do { if (__builtin_expect(c->cyc <= t, 0)) { c->cyc -= t; t = 0; if (!native_pause(c, at)) return; } } while (0)
#define TOP(offset) PAUSE(me + (offset))                      /* me: where the function is */
#define DONE do { c->cyc -= t; c->pc = c->r[31]; return; } while (0)

void native_map(const RecompImage *im);                       /* its functions are in g_fn[] */
void native_modified(const RecompImage *im, u32 lo, u32 hi);
bool native_plain(const Native *n);                           /* nothing else is hooked into it: C can call C */

/* len bytes of guest memory as one piece, with their vertex tags; NULL: not in one piece */
static inline u8 *host(u32 a, u32 len, u32 **tags) {
    u32 p = PHYS(a);
    if (IS_RAM(p)) { p &= 0x1FFFFF; if (len > RAM_SIZE - p) return NULL; if (tags) *tags = g_tag_ram + (p >> 2); return g_ram + p; }
    if (IS_SPAD(p)) { p &= 0x3FF; if (len > 0x400 - p) return NULL; if (tags) *tags = g_tag_spad + (p >> 2); return g_scratch + p; }
    if (g_ext && IS_EXT(p)) { p -= EXT_BASE; if (len > EXT_SIZE - p) return NULL; if (tags) *tags = g_tag_ext + (p >> 2); return g_ext + p; }
    return NULL;
}
static inline u32 get32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static inline void put32(u8 *p, u32 v) { memcpy(p, &v, 4); }
