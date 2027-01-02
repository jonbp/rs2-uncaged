/* Puts the functions of track.c and contacts.c in the place of the game's own.
 *
 * Each does exactly what the original does, and takes the same number of cycles, so
 * nothing else can tell the difference; only the processor time is saved. They go
 * into g_fn[] under any hooks, so a mod can still hook or replace the function. If a
 * mod (or another version of the disc) has different code there, the original runs.
 *
 * Build with -DRS2_CHECK_NATIVE=ON to run both on every call and compare what they did. */
#include "native.h"
#include "mods.h"

static Native *const all[] = {&track_lights, &track_paint, &track_draw, &contact_reach, &contact_find, &contact_hit};
enum { N = sizeof all / sizeof *all };

/* Addresses differ between game_a, game_b and the versions of the disc, so the hash leaves them out and they are kept in at[]. */
static u32 look(Native *n, u32 lo) {
    u32 h = 0x811C9DC5u, high[32]; bool known[32] = {false}; int k = 0;
    memset(n->at, 0, sizeof n->at);
    for (u32 a = lo; a < lo + n->size; a += 4) {
        u32 w = rd32(a), op = w >> 26, rs = w >> 21 & 31, rt = w >> 16 & 31, low = (u32)(s32)(s16)w, found = 0;
        bool sets = op < 40;
        if (op == 15) {
            known[rt] = (w & 0xFFFF) - 0x8001 < 0x1F; high[rt] = w << 16; sets = false;
            if (known[rt]) w &= 0xFFFF0000u;
        } else if (op == 2) w = op << 26 | ((w << 2 & 0xFFFFFFF) - (lo & 0xFFFFFFF)) >> 2;
        else if (op == 3) { found = 0x80000000u | (w << 2 & 0xFFFFFFF); w = op << 26; sets = false; }
        else if (op == 9 || op >= 32) {
            if (known[rs]) found = high[rs] + low; else if (rs == 28) found = low & 0xFFFF;
            if (known[rs] || rs == 28) w &= 0xFFFF0000u;
        } else if (op == 0) rt = w >> 11 & 31;
        else if (op >= 1 && op <= 7) sets = false;
        if (sets) known[rt] = false;
        if (found) { if (k == sizeof n->at / sizeof *n->at) return 0; n->at[k++] = found; }
        h = (h ^ w) * 0x01000193u;
    }
    for (u32 i = 0; i < n->entries; i++) h = (h ^ (rd32(n->at[n->table] + i * 4) - lo)) * 0x01000193u;
    return h;
}
static u32 place(const RecompImage *im, const Native *n) { return strncmp(im->name, "game", 4) ? 0 : mods_address(im, n->addr); }
static void check(Native *n, u32 a) {
    u32 h = look(n, a);
    n->same = h == n->hash;
    if (!n->same) rs_log("native: %08x is not the function that was expected (%08x), leaving it\n", a, h);
}

bool native_pause(Cpu *c, u32 at) {
    c->pc = at; rs_event(c);
    while (c->pc != at && !g_quit) g_fn[FN_INDEX(c->pc)](c);    /* an interrupt may have started another thread */
    return !g_quit;
}

#ifdef RS2_CHECK_NATIVE
static void checked(Cpu *c);
#define INSTALL(n) checked
#else
#define INSTALL(n) (n)->fn
#endif
void native_map(const RecompImage *im) {
    for (int i = 0; i < N; i++) {
        Native *n = all[i]; u32 a = place(im, n);
        if (!a) continue;
        check(n, a);
        if (!n->same) continue;
        n->orig = g_fn[FN_INDEX(a)];
        g_fn[FN_INDEX(a)] = INSTALL(n);
    }
}
void native_modified(const RecompImage *im, u32 lo, u32 hi) {
    for (int i = 0; i < N; i++) {
        Native *n = all[i]; u32 a = place(im, n);
        if (!a || !n->orig || a + n->size <= lo || a >= hi) continue;
        check(n, a);
        if (!n->same && im->n_entries) n->orig = rs_interp;
    }
}
bool native_plain(const Native *n) {
#ifdef RS2_CHECK_NATIVE
    return n->same;
#else
    for (int i = 0; i < 2 && n->same; i++) {
        const RecompImage *im = image_find(i ? "game_b" : "game_a");
        if (image_resident(im)) return g_fn[FN_INDEX(place(im, n))] == n->fn;
    }
    return false;
#endif
}

#ifdef RS2_CHECK_NATIVE
#include <stdlib.h>
typedef struct { Cpu c; u8 ram[RAM_SIZE], spad[0x400]; u32 tram[RAM_SIZE / 4], tspad[256]; } State;
static State *before, *theirs;
static u8 *ext_before, *ext_theirs; static u32 *text_before, *text_theirs;
static u64 calls[N], bad[N], skipped; static int mode;        /* 1: inside an original, 2: inside ours */
static void copy(State *s, u8 *ext, u32 *text, const Cpu *c) {
    s->c = *c; memcpy(s->ram, g_ram, sizeof s->ram); memcpy(s->spad, g_scratch, sizeof s->spad);
    memcpy(s->tram, g_tag_ram, sizeof s->tram); memcpy(s->tspad, g_tag_spad, sizeof s->tspad);
    if (g_ext) { memcpy(ext, g_ext, EXT_SIZE); memcpy(text, g_tag_ext, EXT_SIZE); }
}
static void report(void) {
    for (int i = 0; i < N; i++) printf("check: %08x called %llu times, %llu different\n", all[i]->addr, (unsigned long long)calls[i], (unsigned long long)bad[i]);
    printf("check: %llu calls not looked at\n", (unsigned long long)skipped);
}
static int diff(const char *what, const void *a, const void *b, u32 bytes, u32 base, u32 from, u32 to) {      /* from..to: dead stack */
    const u32 *x = a, *y = b; int d = 0;
    if (!memcmp(a, b, bytes)) return 0;
    for (u32 i = 0; i < bytes / 4; i++) {
        if (x[i] == y[i] || (base + i * 4 >= from && base + i * 4 < to)) continue;
        if (d++ < 4) printf("   %s %08x: %08x should be %08x\n", what, base + i * 4, y[i], x[i]);
    }
    return d;
}
static void checked(Cpu *c) {
    int i = 0;
    while (i < N - 1 && place(image_find(image_resident(image_find("game_a")) ? "game_a" : "game_b"), all[i]) != c->pc) i++;
    Native *n = all[i];
    if (mode || !n->same) { (mode == 2 ? n->fn : n->orig)(c); return; }
    static u64 turn; static int every;
    if (!before) {
        before = malloc(sizeof *before); theirs = malloc(sizeof *theirs); every = getenv("RS2_CHECK_EVERY") ? atoi(getenv("RS2_CHECK_EVERY")) : 1;
        ext_before = malloc(EXT_SIZE); ext_theirs = malloc(EXT_SIZE); text_before = malloc(EXT_SIZE); text_theirs = malloc(EXT_SIZE);
        atexit(report);
    }
    if (turn++ % (u64)every) { skipped++; n->fn(c); return; }
    const s32 cyc = c->cyc; const u32 ra = c->r[31];
    if (getenv("RS2_CHECK_FOG") && (n == &track_paint || n == &track_draw)) wr32(n->at[n == &track_draw ? 4 : 15], 1);      /* few tracks have any; only with --distance full */
    c->cyc = 1 << 30;
    copy(before, ext_before, text_before, c); prov_check(0);
    mode = 1; n->orig(c); mode = 0;
    copy(theirs, ext_theirs, text_theirs, c); prov_check(1);
    if (c->pc != ra) rs_fatal("check: the original did not come back");
    *c = before->c; memcpy(g_ram, before->ram, sizeof before->ram); memcpy(g_scratch, before->spad, sizeof before->spad);
    memcpy(g_tag_ram, before->tram, sizeof before->tram); memcpy(g_tag_spad, before->tspad, sizeof before->tspad);
    if (g_ext) { memcpy(g_ext, ext_before, EXT_SIZE); memcpy(g_tag_ext, text_before, EXT_SIZE); }
    mode = 2; n->fn(c); mode = 0;
    const Cpu *t = &theirs->c; int d = 0;
    u32 sp = PHYS(c->r[29]), from = sp - 0x800, to = sp + 16;
    if (!IS_SPAD(sp)) { sp &= 0x1FFFFF; from = sp - 0x800; to = sp + 16; }
    calls[i]++;
    for (int k = 16; k < 32; k++) if (k != 24 && k != 25 && c->r[k] != t->r[k]) d++, printf("   r%d: %08x should be %08x\n", k, c->r[k], t->r[k]);
    if (n == &contact_reach || n == &contact_hit) if (c->r[2] != t->r[2]) d++, printf("   result: %08x should be %08x\n", c->r[2], t->r[2]);
    if (c->cyc != t->cyc || c->pc != t->pc) d++, printf("   cycles: %d should be %d\n", before->c.cyc - c->cyc, before->c.cyc - t->cyc);
    for (int k = 0; k < 31; k++) if ((k < 13 || k > 20) && c->gc[k] != t->gc[k]) d++, printf("   gc%d: %08x should be %08x\n", k, c->gc[k], t->gc[k]);
    for (int k = 6; k < 8; k++) if (c->gd[k] != t->gd[k]) d++, printf("   gd%d: %08x should be %08x\n", k, c->gd[k], t->gd[k]);      /* rain takes its command from the colour that the track leaves there */
    d += diff("ram", theirs->ram, g_ram, RAM_SIZE, 0, from, to);
    d += diff("spad", theirs->spad, g_scratch, 0x400, 0x1F800000u, from, to);
    d += diff("tag", theirs->tram, g_tag_ram, RAM_SIZE, 0, from, to);
    d += diff("spad tag", theirs->tspad, g_tag_spad, 0x400, 0x1F800000u, from, to);
    if (g_ext) { d += diff("ext", ext_theirs, g_ext, EXT_SIZE, EXT_BASE, 0, 0); d += diff("ext tag", text_theirs, g_tag_ext, EXT_SIZE, EXT_BASE, 0, 0); }
    if (!prov_check(2)) d++, printf("   vertex records differ\n");
    if (d) { if (bad[i]++ < 3) printf("check: %08x, frame %llu: %d differences\n", n->addr, (unsigned long long)g_frame, d); if (bad[i] > 20) exit(1); }
    c->cyc = cyc - (before->c.cyc - c->cyc);
    /* What a function may leave behind must not matter to anybody. */
    if (getenv("RS2_CHECK_JUNK")) {
        for (int k = 1; k < 26; k++) if ((k < 16 || k > 23) && !(k == 2 && (n == &contact_reach || n == &contact_hit))) c->r[k] = 0xDEAD0000u + (u32)k * 4;
        c->hi = c->lo = 0xDEADBEEFu;
        u32 w = 0;                                               /* its place on the stack: as large as the original makes it */
        for (u32 k = 0; k < 64 && w >> 16 != 0x27BD; k += 4) w = rd32(before->c.pc + k);
        if (w >> 16 == 0x27BD) for (u32 k = (u32)(s32)(s16)w; k; k += 4) wr32(c->r[29] + k, 0xDEAD5000u + (k & 0xFFF));
        if (n == &track_draw || n == &track_paint || n == &contact_hit) for (int k = 0; k < 31; k++) if (k < 6 || k > 7) c->gd[k] = 0x5A5A5A5Au;
        if (n == &track_paint) for (int k = 13; k < 21; k++) c->gc[k] = 0x1234567u;
    }
}
#endif
