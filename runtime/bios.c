/* High-level BIOS: the kernel services Rollcage Stage II relies on. */
#include "runtime.h"
#include <stdlib.h>

#define SENT_RET 0x8000BEE0u      /* return address of guest_call() */
#define SENT_EXC 0x8000BEE8u      /* pc after ReturnFromException */
#define A0 c->r[4]
#define A1 c->r[5]
#define A2 c->r[6]
#define A3 c->r[7]
#define V0 c->r[2]

static u8 *gptr(u32 a) { u32 p = PHYS(a); return IS_SPAD(p) ? g_scratch + (p & 0x3FF) : g_ram + (p & 0x1FFFFF); }
static char *gstr(u32 a) { return (char *)gptr(a); }       /* the game also keeps strings on a scratchpad stack */

/* Sentinels are reached only as c->pc; the functions here do nothing. */
static void sentinel(Cpu *c) { (void)c; }

u32 guest_call(Cpu *c, u32 fn, u32 a0, u32 a1, u32 a2, u32 a3) {
    u32 ra = c->r[31], pc = c->pc;
    c->r[4] = a0; c->r[5] = a1; c->r[6] = a2; c->r[7] = a3;
    c->r[31] = SENT_RET;
    c->pc = fn;
    while (c->pc != SENT_RET && c->pc != SENT_EXC && !g_quit) g_fn[FN_INDEX(c->pc)](c);
    if (c->pc == SENT_RET) { c->pc = pc; c->r[31] = ra; }
    return V0;
}

/* ---- events ---------------------------------------------------------- */
typedef struct { u32 cls, spec, mode, func, status; } Event;      /* status 0 free, 0x1000 off, 0x2000 on, 0x4000 ready */
static Event evcb[32];

static void bios_deliver_event(Cpu *c, u32 cls, u32 spec) {
    for (int i = 0; i < 32; i++) {
        Event *e = &evcb[i];
        if (e->status != 0x2000 || e->cls != cls || e->spec != spec) continue;
        if (e->mode == 0x1000) guest_call(c, e->func, 0, 0, 0, 0);
        else e->status = 0x4000;
    }
}

/* ---- interrupt chains ------------------------------------------------ */
static u32 chain[4], hook_buf, default_exit_pad = 1, clear_rcnt[4] = {1, 1, 1, 1};

static void run_chain(Cpu *c, int prio) {
    for (u32 p = chain[prio]; p && c->pc != SENT_EXC; p = rd32(p)) {
        u32 f2 = rd32(p + 4), f1 = rd32(p + 8), r = 0;
        if (f1) r = guest_call(c, f1, 0, 0, 0, 0);
        if (r && f2 && c->pc != SENT_EXC) guest_call(c, f2, r, 0, 0, 0);
    }
}
void bios_exception(Cpu *c) {
    Cpu saved = *c;
    static int depth;
    if (++depth > 8) rs_fatal("interrupt nesting too deep");
    c->cop0[12] = (c->cop0[12] & ~0x3Fu) | ((c->cop0[12] << 2) & 0x3F);
    c->cop0[13] = 0x400;
    c->cop0[14] = c->pc;
    c->r[29] = 0x8000F000u - (u32)depth * 0x400;      /* kernel exception stack */
    c->pc = 0x80000080u;
    run_chain(c, 0);
    if (c->pc != SENT_EXC) {
        u32 pend = g_istat & g_imask;
        for (int n = 0; n < 3; n++)
            if (pend >> (4 + n) & 1) {
                bios_deliver_event(c, 0xF2000000u + (u32)n, 2);
                if (clear_rcnt[n]) g_istat &= ~(1u << (4 + n));
            }
        if (pend & 1) {
            bios_deliver_event(c, 0xF2000003u, 2);
            if (clear_rcnt[3]) g_istat &= ~1u;
        }
        run_chain(c, 1);
    }
    if (c->pc != SENT_EXC) run_chain(c, 2);
    if (c->pc != SENT_EXC) run_chain(c, 3);
    if (c->pc != SENT_EXC && hook_buf) {              /* HookEntryInt: longjmp to the library handler */
        c->r[31] = rd32(hook_buf); c->r[29] = rd32(hook_buf + 4); c->r[30] = rd32(hook_buf + 8);
        for (u32 i = 0; i < 8; i++) c->r[16 + i] = rd32(hook_buf + 12 + i * 4);
        c->r[28] = rd32(hook_buf + 44);
        V0 = 1;
        c->pc = c->r[31];
        while (c->pc != SENT_EXC && !g_quit) g_fn[FN_INDEX(c->pc)](c);
    } else if (c->pc != SENT_EXC) {
        /* Nobody took it: acknowledge so the machine does not livelock. */
        g_istat &= ~(g_istat & g_imask);
    }
    depth--;
    /* ReturnFromException: registers come back exactly; time and COP2 carry on. */
    memcpy(c->r, saved.r, sizeof c->r);
    c->hi = saved.hi; c->lo = saved.lo; c->pc = saved.pc;
    c->cop0[12] = (c->cop0[12] & ~0xFu) | ((c->cop0[12] >> 2) & 0xF);
    if (g_istat & g_imask) rs_poke();
}

void rs_syscall(Cpu *c) {
    switch (A0) {
    case 0: break;
    case 1: V0 = (c->cop0[12] & 0x404) == 0x404 || (c->cop0[12] & 0x401) == 0x401;     /* EnterCriticalSection */
        c->cop0[12] &= ~0x404u; c->cop0[12] &= ~1u; break;
    case 2: c->cop0[12] |= 0x401u; rs_poke(); break;                                    /* ExitCriticalSection */
    default: rs_log("syscall %u\n", A0); break;
    }
}

/* ---- printf ---------------------------------------------------------- */
static u32 vararg(Cpu *c, int i) { return i < 4 ? c->r[4 + i] : rd32(c->r[29] + (u32)i * 4); }
static void bios_printf(Cpu *c) {
    const char *f = gstr(A0);
    char out[1024], spec[32];
    size_t n = 0;
    int arg = 1;
    while (*f && n < sizeof out - 128) {
        if (*f != '%') { out[n++] = *f++; continue; }
        size_t k = 0;
        spec[k++] = *f++;
        while (*f && strchr("-+ #0123456789.*lh", *f) && k < 20) {
            if (*f == '*') { k += (size_t)snprintf(spec + k, 10, "%d", (s32)vararg(c, arg++)); f++; }
            else if (*f == 'l' || *f == 'h') f++;
            else spec[k++] = *f++;
        }
        char t = *f ? *f++ : 0;
        spec[k++] = t; spec[k] = 0;
        if (t == 's') { u32 p = vararg(c, arg++); n += (size_t)snprintf(out + n, 120, spec, p ? gstr(p) : "(null)"); }
        else if (t == '%') out[n++] = '%';
        else if (t && strchr("dixXucop", t)) { if (t == 'p') spec[k - 1] = 'x'; n += (size_t)snprintf(out + n, 120, spec, vararg(c, arg++)); }
    }
    out[n] = 0;
    if (g_verbose) fprintf(stderr, "tty: %s%s", out, n && out[n - 1] == '\n' ? "" : "\n");
}

/* ---- memory cards ---------------------------------------------------- */
#define CARD_BYTES 0x20000
static struct { u8 d[CARD_BYTES]; char path[1024]; bool present; } card[2];
typedef struct { bool used, async; int port, block; u32 pos, size; } File;
static File files[16];
static struct { char pat[24]; int port, next; } find_state;

static void card_save(int p) {
    if (!card[p].path[0]) return;
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", card[p].path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    bool ok = fwrite(card[p].d, 1, CARD_BYTES, f) == CARD_BYTES;
    ok = fclose(f) == 0 && ok;
    if (ok) rename(tmp, card[p].path); else remove(tmp);
}
static u8 *dirent(int p, int i) { return card[p].d + i * 128; }        /* i = 1..15 */
static void frame_sum(u8 *f) { u8 x = 0; for (int i = 0; i < 127; i++) x ^= f[i]; f[127] = x; }
static void card_format(int p) {
    u8 *d = card[p].d;
    memset(d, 0, CARD_BYTES);
    d[0] = 'M'; d[1] = 'C'; frame_sum(d);
    for (int i = 1; i < 16; i++) { u8 *f = dirent(p, i); f[0] = 0xA0; f[8] = f[9] = 0xFF; frame_sum(f); }
    for (int i = 16; i < 36; i++) { u8 *f = d + i * 128; memset(f, 0xFF, 4); f[8] = f[9] = 0xFF; frame_sum(f); }
    memcpy(d + 63 * 128, d, 128);
}
void card_open_images(const char *p0, const char *p1) {
    const char *ps[2] = {p0, p1};
    for (int p = 0; p < 2; p++) {
        card[p].present = ps[p] != NULL;
        if (!ps[p]) continue;
        snprintf(card[p].path, sizeof card[p].path, "%s", ps[p]);
        FILE *f = fopen(ps[p], "rb");
        size_t n = f ? fread(card[p].d, 1, CARD_BYTES, f) : 0;
        if (f) fclose(f);
        if (n != CARD_BYTES) { card_format(p); card_save(p); }
    }
}
static int file_find(int p, const char *name) {
    for (int i = 1; i < 16; i++) { u8 *f = dirent(p, i); if (f[0] == 0x51 && !strncmp((char *)f + 10, name, 20)) return i; }
    return 0;
}
static int parse_dev(const char *s, const char **name) {
    if (strncmp(s, "bu", 2)) return -1;
    const char *colon = strchr(s, ':');
    if (!colon) return -1;
    *name = colon + 1;
    return s[2] == '1' ? 1 : 0;
}
/* Position in file -> address in the card image, following the block chain. */
static u8 *file_ptr(File *f, u32 pos) {
    int b = f->block;
    for (u32 k = pos >> 13; k; k--) { u8 *d = dirent(f->port, b); int nx = d[8] | d[9] << 8; if (nx > 14) return NULL; b = nx + 1; }
    return card[f->port].d + b * 0x2000 + (pos & 0x1FFF);
}
static u32 bios_open(const char *path, u32 mode) {
    const char *name;
    int p = parse_dev(path, &name);
    if (p < 0 || !card[p].present) return (u32)-1;
    int b = file_find(p, name);
    if (mode & 0x200) {
        if (b) return (u32)-1;
        int need = (int)(mode >> 16), list[15], n = 0;
        if (need < 1) need = 1;
        for (int i = 1; i < 16 && n < need; i++) if ((dirent(p, i)[0] & 0xF0) == 0xA0) list[n++] = i;
        if (n < need) return (u32)-1;
        for (int k = 0; k < n; k++) {
            u8 *d = dirent(p, list[k]);
            memset(d, 0, 128);
            d[0] = k == 0 ? 0x51 : k == n - 1 ? 0x53 : 0x52;
            int nx = k + 1 < n ? list[k + 1] - 1 : 0xFFFF;
            d[8] = (u8)nx; d[9] = (u8)(nx >> 8);
            if (!k) { u32 sz = (u32)n * 0x2000; memcpy(d + 4, &sz, 4); strncpy((char *)d + 10, name, 20); }
            frame_sum(d);
        }
        card_save(p);
        b = list[0];
    }
    if (!b) return (u32)-1;
    for (int i = 2; i < 16; i++) if (!files[i].used) {
        u32 sz; memcpy(&sz, dirent(p, b) + 4, 4);
        files[i] = (File){true, (mode & 0x8000) != 0, p, b, 0, sz};
        return (u32)i;
    }
    return (u32)-1;
}
static void card_ok(Cpu *c) { bios_deliver_event(c, 0xF4000001u, 4); bios_deliver_event(c, 0xF0000011u, 4); }
static u32 bios_rw(Cpu *c, u32 fd, u32 addr, u32 len, bool wr) {
    if (fd == 1 && wr) { if (g_verbose) fwrite(gstr(addr), 1, len, stderr); return len; }
    if (fd > 15 || !files[fd].used) return (u32)-1;
    File *f = &files[fd];
    u32 done = 0;
    for (; done < len && f->pos < f->size; done++, f->pos++) {
        u8 *p = file_ptr(f, f->pos);
        if (!p) break;
        if (wr) *p = *gptr(addr + done); else *gptr(addr + done) = *p;
    }
    if (wr) card_save(f->port);
    if (f->async) { card_ok(c); return 0; }
    return done;
}
static bool wild(const char *p, const char *s) {
    for (int i = 0; i < 20; i++, p++, s++) {
        if (*p == '*') return true;
        if (*p != '?' && *p != *s) return false;
        if (!*s) return true;
    }
    return true;
}
static u32 bios_nextfile(u32 de) {
    int p = find_state.port;
    for (int i = find_state.next; i < 16; i++) {
        u8 *d = dirent(p, i);
        if (d[0] != 0x51 || !wild(find_state.pat, (char *)d + 10)) continue;
        find_state.next = i + 1;
        u8 *o = gptr(de);
        memset(o, 0, 40);
        memcpy(o, d + 10, 20);
        u32 attr = 0x50, sz, head = (u32)i; memcpy(&sz, d + 4, 4);
        memcpy(o + 20, &attr, 4); memcpy(o + 24, &sz, 4); memcpy(o + 32, &head, 4);
        return de;
    }
    find_state.next = 16;
    return 0;
}
static u32 bios_firstfile(const char *path, u32 de) {
    const char *name;
    int p = parse_dev(path, &name);
    if (p < 0 || !card[p].present) return 0;
    find_state.port = p; find_state.next = 1;
    snprintf(find_state.pat, sizeof find_state.pat, "%s", *name ? name : "*");
    return bios_nextfile(de);
}
static u32 bios_erase(const char *path) {
    const char *name;
    int p = parse_dev(path, &name), b = p < 0 || !card[p].present ? 0 : file_find(p, name);
    if (!b) return 0;
    for (;;) {
        u8 *d = dirent(p, b);
        int nx = d[8] | d[9] << 8;
        d[0] = (u8)(0xA0 | (d[0] & 0xF));
        frame_sum(d);
        if (nx > 14) break;
        b = nx + 1;
    }
    card_save(p);
    return 1;
}

/* ---- call tables ----------------------------------------------------- */
static u32 rand_seed = 1;

static void unknown(Cpu *c, char t, u32 n) {
    static u8 seen[3][256];
    u8 *s = &seen[t - 'A'][n & 255];
    if (!*s) rs_log("bios: unimplemented %c0:%02X (%x,%x,%x) ra=%08x\n", t, n, A0, A1, A2, c->r[31]);
    *s = 1;
    V0 = 0;
}
static void call_a(Cpu *c, u32 n) {
    switch (n) {
    case 0x00: V0 = bios_open(gstr(A0), A1); break;
    case 0x02: V0 = bios_rw(c, A0, A1, A2, false); break;
    case 0x03: V0 = bios_rw(c, A0, A1, A2, true); break;
    case 0x04: if (A0 < 16) files[A0].used = false; V0 = A0; break;
    case 0x0E: case 0x0F: V0 = (u32)abs((s32)A0); break;
    case 0x10: case 0x11: V0 = (u32)strtol(gstr(A0), NULL, 0); break;
    case 0x13: {                                                         /* setjmp */
        wr32(A0, c->r[31]); wr32(A0 + 4, c->r[29]); wr32(A0 + 8, c->r[30]);
        for (u32 i = 0; i < 8; i++) wr32(A0 + 12 + i * 4, c->r[16 + i]);
        wr32(A0 + 44, c->r[28]); V0 = 0; break;
    }
    case 0x14: {                                                         /* longjmp */
        u32 b = A0, v = A1;
        c->r[31] = rd32(b); c->r[29] = rd32(b + 4); c->r[30] = rd32(b + 8);
        for (u32 i = 0; i < 8; i++) c->r[16 + i] = rd32(b + 12 + i * 4);
        c->r[28] = rd32(b + 44); V0 = v ? v : 1; break;
    }
    case 0x15: strcat(gstr(A0), gstr(A1)); V0 = A0; break;
    case 0x16: strncat(gstr(A0), gstr(A1), A2); V0 = A0; break;
    case 0x17: V0 = (u32)strcmp(gstr(A0), gstr(A1)); break;
    case 0x18: V0 = (u32)strncmp(gstr(A0), gstr(A1), A2); break;
    case 0x19: strcpy(gstr(A0), gstr(A1)); V0 = A0; break;
    case 0x1A: strncpy(gstr(A0), gstr(A1), A2); V0 = A0; break;
    case 0x1B: V0 = A0 ? (u32)strlen(gstr(A0)) : 0; break;
    case 0x28: if ((s32)A1 > 0) memset(gptr(A0), 0, A1); V0 = A0; break;
    case 0x2A: if (A0 && (s32)A2 > 0) for (u32 i = 0; i < A2; i++) wr8(A0 + i, rd8(A1 + i)); V0 = A0; break;
    case 0x2B: if (A0 && (s32)A2 > 0) memset(gptr(A0), (int)A1, A2); V0 = A0; break;
    case 0x2F: rand_seed = rand_seed * 0x41C64E6Du + 0x3039u; V0 = rand_seed >> 16 & 0x7FFF; break;
    case 0x30: rand_seed = A0; break;
    case 0x39: break;                                                    /* InitHeap */
    case 0x3E: rs_log("tty: %s\n", gstr(A0)); break;
    case 0x3F: bios_printf(c); break;
    case 0x44: images_refresh(); break;                                  /* FlushCache: new code may be in RAM */
    case 0x49: gpu_gp0(A0); V0 = 0; break;                               /* GPU_cw */
    case 0x70: case 0x71: case 0x72: break;                              /* _bu_init, _96_init, _96_remove */
    case 0xAB: {                                                         /* _card_info */
        int p = A0 >> 4 & 1;
        if (card[p].present) card_ok(c); else bios_deliver_event(c, 0xF4000001u, 0x100);
        V0 = 1; break;
    }
    case 0xAC: {                                                         /* _card_load */
        int p = A0 >> 4 & 1;
        if (card[p].present) card_ok(c); else bios_deliver_event(c, 0xF4000001u, 0x100);
        V0 = 1; break;
    }
    default: unknown(c, 'A', n);
    }
}
static void call_b(Cpu *c, u32 n) {
    switch (n) {
    case 0x07: bios_deliver_event(c, A0, A1); break;
    case 0x08:
        V0 = (u32)-1;
        for (u32 i = 0; i < 32; i++) if (!evcb[i].status) { evcb[i] = (Event){A0, A1, A2, A3, 0x1000}; V0 = 0xF1000000u | i; break; }
        break;
    case 0x09: evcb[A0 & 31].status = 0; V0 = 1; break;
    case 0x0A: {                                                         /* WaitEvent */
        Event *e = &evcb[A0 & 31];
        while (e->status == 0x2000 && !g_quit) { u32 pc = c->pc; c->cyc = 0; rs_event(c); c->pc = pc; }
        if (e->status == 0x4000) e->status = 0x2000;
        V0 = 1; break;
    }
    case 0x0B: { Event *e = &evcb[A0 & 31]; V0 = e->status == 0x4000; if (V0) e->status = 0x2000; break; }
    case 0x0C: if (evcb[A0 & 31].status) evcb[A0 & 31].status = 0x2000; V0 = 1; break;
    case 0x0D: if (evcb[A0 & 31].status) evcb[A0 & 31].status = 0x1000; V0 = 1; break;
    case 0x17: c->r[31] = SENT_EXC; break;                               /* ReturnFromException */
    case 0x18: hook_buf = 0; break;
    case 0x19: hook_buf = A0; break;
    case 0x20: for (int i = 0; i < 32; i++) if (evcb[i].cls == A0 && evcb[i].spec == A1 && evcb[i].status == 0x4000) evcb[i].status = 0x2000; break;
    case 0x32: V0 = bios_open(gstr(A0), A1); break;
    case 0x33: if (A0 < 16 && files[A0].used) { files[A0].pos = A2 == 1 ? files[A0].pos + A1 : A1; V0 = files[A0].pos; } break;
    case 0x34: V0 = bios_rw(c, A0, A1, A2, false); break;
    case 0x35: V0 = bios_rw(c, A0, A1, A2, true); break;
    case 0x36: if (A0 < 16) files[A0].used = false; V0 = A0; break;
    case 0x38: rs_fatal("guest called exit(%d)", (s32)A0);
    case 0x3D: if (g_verbose) fputc((int)A0, stderr); break;
    case 0x3F: rs_log("tty: %s\n", gstr(A0)); break;
    case 0x41: { const char *nm; int p = parse_dev(gstr(A0), &nm); if (p >= 0 && card[p].present) { card_format(p); card_save(p); V0 = 1; } else V0 = 0; break; }
    case 0x42: V0 = bios_firstfile(gstr(A0), A1); break;
    case 0x43: V0 = bios_nextfile(A0); break;
    case 0x45: V0 = bios_erase(gstr(A0)); break;
    case 0x4A: case 0x4B: case 0x4C: V0 = 1; break;                      /* Init/Start/StopCARD */
    case 0x4E: case 0x4F: {                                              /* raw frame write / read */
        int p = A0 >> 4 & 1;
        if (!card[p].present || A1 >= 1024) { bios_deliver_event(c, 0xF0000011u, 0x100); V0 = 0; break; }
        if (A2) { if (n == 0x4E) { memcpy(card[p].d + A1 * 128, gptr(A2), 128); card_save(p); } else memcpy(gptr(A2), card[p].d + A1 * 128, 128); }
        bios_deliver_event(c, 0xF0000011u, 4);
        V0 = 1; break;
    }
    case 0x50: V0 = 1; break;                                            /* _new_card */
    case 0x56: V0 = 0x674; break;                                        /* GetC0Table */
    case 0x57: V0 = 0x874; break;                                        /* GetB0Table */
    case 0x5B: V0 = default_exit_pad; default_exit_pad = A0; break;      /* ChangeClearPad */
    default: unknown(c, 'B', n);
    }
}
static void call_c(Cpu *c, u32 n) {
    switch (n) {
    case 0x02: { u32 p = A0 & 3; wr32(A1, chain[p]); chain[p] = A1; V0 = 0; break; }   /* SysEnqIntRP */
    case 0x03: {                                                                       /* SysDeqIntRP */
        u32 p = A0 & 3, prev = 0;
        for (u32 q = chain[p]; q; prev = q, q = rd32(q))
            if (q == A1) { if (prev) wr32(prev, rd32(q)); else chain[p] = rd32(q); break; }
        V0 = 0; break;
    }
    case 0x0A: { u32 t = A0 & 3; V0 = clear_rcnt[t]; clear_rcnt[t] = A1; break; }      /* ChangeClearRCnt */
    default: unknown(c, 'C', n);
    }
}
static void bios_call(Cpu *c) {
    u32 t = c->pc & 0xFFFF, n = c->r[9] & 0xFF;
    if (t == 0xA0) call_a(c, n); else if (t == 0xB0) call_b(c, n); else call_c(c, n);
    c->pc = c->r[31];
}
void bios_init(void) {
    memset(evcb, 0, sizeof evcb); memset(chain, 0, sizeof chain); memset(files, 0, sizeof files);
    hook_buf = 0;
    g_fn[FN_INDEX(0xA0)] = g_fn[FN_INDEX(0xB0)] = g_fn[FN_INDEX(0xC0)] = bios_call;
    g_fn[FN_INDEX(SENT_RET)] = g_fn[FN_INDEX(SENT_EXC)] = sentinel;
    /* Library code walks the kernel tables to patch the card driver. Give it
     * somewhere harmless to write: the driver it patches is never executed. */
    for (u32 a = 0x200; a < 0xB00; a += 4) wr32(a, 0x80002000u);
    /* The library looks for the card device ("bu") in the kernel's device table
     * before it searches a card, and reports "no such file" without one. */
    for (u32 a = 0; a < 0x54; a += 4) wr32(0xC00 + a, 0);
    wr32(0xC00, 0xC50); wr32(0xC50, 'b' | 'u' << 8);
    wr32(0x150, 0xC00); wr32(0x154, 0x50);
    g_cpu.cop0[12] = 0x40000401u;
    g_cpu.cop0[15] = 2;
}
