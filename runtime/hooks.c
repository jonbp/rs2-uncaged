/* Lets mods run code before, after or instead of a game function.
 *
 * Every guest call goes through g_fn[], so a hook only has to swap the entry at
 * the function's first address. The points where a function resumes after an
 * interrupt have entries of their own and stay as they are. */
#include "mods.h"
#include "runtime.h"
#include <stdlib.h>

typedef struct Hook { const RecompImage *im; u32 addr; Rs2Hook before, after, instead; void *user; struct Hook *next; } Hook;
typedef struct { u32 pc; GuestFn orig; Hook *first; bool after; } Slot;
typedef struct { u32 ra, slot; } Frame;

#define RET_BASE 0x8000B000u          /* unused kernel memory: return addresses of functions with an "after" hook */
#define MAX_FRAMES 256u

static Slot *slots; static u32 n_slots;                  /* slot 0 is never used */
static u16 slot_at[RAM_SIZE / 4];
static Frame frames[MAX_FRAMES]; static u32 depth;

_Static_assert(offsetof(Cpu, r) == 0, "Rs2Regs is the start of Cpu");

/* The hooked function has returned: also reached from rs_run if it was interrupted. */
static void returned(Cpu *c) {
    u32 k = (c->pc - RET_BASE) / 4;
    if (k >= depth) rs_fatal("mods: a hooked function returned twice");
    Frame f = frames[k];
    depth = k;                                           /* anything above never returned (the game jumped out of it) */
    for (const Hook *h = slots[f.slot].first; h; h = h->next) if (h->after) h->after((Rs2Regs *)c, h->user);
    c->r[0] = 0; c->r[31] = f.ra;
    if (!g_quit) c->pc = f.ra;
}
static bool skipping;
void hooks_skip(void) { skipping = true; }
static void hooked(Cpu *c) {
    u32 at = slot_at[FN_INDEX(c->pc)];
    const Slot *s = &slots[at];
    const Hook *instead = NULL; bool skip = false;
    for (const Hook *h = s->first; h; h = h->next) {
        if (h->before) { skipping = false; h->before((Rs2Regs *)c, h->user); skip |= skipping; }
        if (h->instead) instead = h;                     /* the last mod loaded wins */
        if (g_quit) return;
    }
    c->r[0] = 0;
    u32 pc = c->pc, ra = c->r[31];
    if (instead || skip) {
        if (!skip) instead->instead((Rs2Regs *)c, instead->user);
        for (const Hook *h = s->first; h && !g_quit; h = h->next) if (h->after) h->after((Rs2Regs *)c, h->user);
        c->r[0] = 0; c->r[31] = ra;
        if (!g_quit) c->pc = ra;
        return;
    }
    if (!s->after || depth == MAX_FRAMES) { s->orig(c); return; }
    u32 k = depth++, back = RET_BASE + k * 4;
    frames[k] = (Frame){ra, at};
    c->r[31] = back; c->pc = pc;
    s->orig(c);
    if (c->pc == back) returned(c);
}
static Hook **all; static u32 n_all, cap_all;            /* in the order they were made; installed when their image is in memory */
static void install(Hook *h) {
    u32 i = FN_INDEX(h->addr), at = slot_at[i];
    if (!at) {
        at = ++n_slots;
        if (at > 0xFFFF) rs_fatal("mods: too many hooks");
        slots[at] = (Slot){h->addr, NULL, NULL, false};
        slot_at[i] = (u16)at;
    }
    Slot *s = &slots[at];
    if (g_fn[i] != hooked) { s->orig = g_fn[i]; g_fn[i] = hooked; }
    if (h->after) s->after = true;
    Hook **t = &s->first;
    while (*t) t = &(*t)->next;
    h->next = NULL; *t = h;
}
/* Only before the game starts: running hooks point into slots[]. */
void hooks_add(const RecompImage *im, u32 addr, Rs2Hook before, Rs2Hook after, Rs2Hook instead, void *user) {
    Hook *h = calloc(1, sizeof *h);
    if (n_all == cap_all) { cap_all = cap_all ? cap_all * 2 : 64; all = realloc(all, cap_all * sizeof *all); }
    if (!h || !all) rs_fatal("out of memory");
    *h = (Hook){im, addr, before, after, instead, user, NULL};
    all[n_all++] = h;
}
void hooks_image(const RecompImage *im, bool loaded) {
    if (!n_all) return;
    if (!slots && !(slots = calloc(n_all + 1, sizeof *slots))) rs_fatal("out of memory");
    if (loaded) {
        for (u32 k = 0; k < MAX_FRAMES; k++) g_fn[FN_INDEX(RET_BASE + k * 4)] = returned;
        for (u32 i = 0; i < n_all; i++) if (all[i]->im == im) install(all[i]);
        return;
    }
    for (u32 a = im->text_lo; a < im->text_hi; a += 4) {  /* images.c has already cleared g_fn here */
        u32 at = slot_at[FN_INDEX(a)];
        if (at) slots[at].first = NULL, slots[at].after = false;
    }
}
