/* CD-ROM controller: command/response FIFOs, data sectors, XA-ADPCM, CD-DA. */
#include "runtime.h"
#include "mods.h"

#define BCD(v) (u8)(((v) / 10 << 4) | (v) % 10)
#define UNBCD(v) (((v) >> 4) * 10 + ((v) & 15))
enum { S_ERR = 1, S_MOTOR = 2, S_SEEKERR = 4, S_IDERR = 8, S_SHELL = 16, S_READ = 32, S_SEEK = 64, S_PLAY = 128 };

typedef struct { u8 type, len, d[16]; u64 at; } Resp;
static struct {
    u8 index, ie, iflag, stat, mode, filt_file, filt_chan;
    u8 param[16], np, resp[16], nresp, presp;
    Resp q[8]; int nq;
    int setloc; bool setloc_pending;
    int lba; bool reading, playing, muted;
    u8 sector[2352], fifo[2352]; int fifo_len, fifo_pos; bool sector_ready;
    u8 head[8]; int play_track, report_n;
    u8 vol[4], vol_new[4];               /* LL, LR, RR, RL */
    s32 xa_hist[2][2]; double xa_pos; s16 xa_prev[2];
} cd;
int g_cd_speedup = 1;                    /* >1: data reads arrive faster than hardware */

static void queue(u8 type, const u8 *d, int n, u64 delay) {
    if (cd.nq == 8) return;
    Resp *r = &cd.q[cd.nq++];
    r->type = type; r->len = (u8)n; r->at = rs_now() + delay;
    if (n) memcpy(r->d, d, (size_t)n);
    if (cd.nq > 1 && r->at < cd.q[cd.nq - 2].at) r->at = cd.q[cd.nq - 2].at + 100;
    if (cd.nq == 1 && !cd.iflag) ev_at(EV_CD, r->at);
}
static void queue_stat(u8 type, u64 delay) { queue(type, &cd.stat, 1, delay); }
void cd_event(void) {
    ev_at(EV_CD, EV_NEVER);
    if (cd.iflag || !cd.nq) return;
    if (cd.q[0].at > rs_now()) { ev_at(EV_CD, cd.q[0].at); return; }
    Resp r = cd.q[0];
    memmove(cd.q, cd.q + 1, sizeof(Resp) * (size_t)--cd.nq);
    memcpy(cd.resp, r.d, 16);
    cd.nresp = r.len; cd.presp = 0;
    cd.iflag = r.type;
    rs_log("cd: INT%d stat=%02x\n", r.type, r.d[0]);
    if (cd.ie & r.type) irq_raise(IRQ_CD);
}
static u64 sector_cycles(void) {
    u64 t = CPU_HZ / (cd.mode & 0x80 ? 150 : 75);
    if (cd.reading && !(cd.mode & 0x40)) t /= (u64)g_cd_speedup;
    return t;
}
static void drop_int1(void) {            /* a stale data-ready must not outlive its read */
    int k = 0;
    for (int i = 0; i < cd.nq; i++) if (cd.q[i].type != 1) cd.q[k++] = cd.q[i];
    cd.nq = k;
}
static void stop_all(void) { cd.reading = cd.playing = false; cd.stat &= ~(S_READ | S_PLAY | S_SEEK); ev_at(EV_CD_SECTOR, EV_NEVER); drop_int1(); }
static void do_seek(void) { if (cd.setloc_pending) { cd.lba = cd.setloc; cd.setloc_pending = false; } }

/* ---- audio ----------------------------------------------------------- */
static void push_audio(s32 l, s32 r) {
    if (cd.muted) l = r = 0;
    s32 ol = (l * cd.vol[0] + r * cd.vol[3]) >> 7, or = (r * cd.vol[2] + l * cd.vol[1]) >> 7;
    ol = ol < -32768 ? -32768 : ol > 32767 ? 32767 : ol;
    or = or < -32768 ? -32768 : or > 32767 ? 32767 : or;
    spu_cd_push((s16)ol, (s16)or);
}
static void xa_out(const s16 *l, const s16 *r, int n, double step) {
    for (int i = 0; i < n; i++) {
        while (cd.xa_pos < 1.0) {
            double f = cd.xa_pos;
            push_audio((s32)(cd.xa_prev[0] + (l[i] - cd.xa_prev[0]) * f), (s32)(cd.xa_prev[1] + (r[i] - cd.xa_prev[1]) * f));
            cd.xa_pos += step;
        }
        cd.xa_pos -= 1.0;
        cd.xa_prev[0] = l[i]; cd.xa_prev[1] = r[i];
    }
}
static void xa_decode(const u8 *s) {
    static const s32 k0[4] = {0, 60, 115, 98}, k1[4] = {0, 0, -52, -55};
    u8 ci = s[19];
    bool stereo = ci & 1, half = ci & 4, b8 = ci & 16;
    double step = (half ? 18900.0 : 37800.0) / 44100.0;
    static s16 out[2][18 * 8 * 28];
    int n[2] = {0, 0};
    for (int g = 0; g < 18; g++) {
        const u8 *p = s + 24 + g * 128;
        for (int u = 0; u < (b8 ? 4 : 8); u++) {
            u8 h = p[4 + u];
            int sh = h & 15, f = h >> 4 & 3, ch = stereo ? u & 1 : 0;
            if (sh > 12) sh = 9;
            for (int i = 0; i < 28; i++) {
                s32 v;
                if (b8) v = (s32)(s16)(p[16 + i * 4 + u] << 8) >> sh;
                else { u8 b = p[16 + i * 4 + u / 2]; v = (s32)(s16)((u & 1 ? b >> 4 : b & 15) << 12) >> sh; }
                v += (cd.xa_hist[ch][0] * k0[f] + cd.xa_hist[ch][1] * k1[f] + 32) >> 6;
                v = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
                cd.xa_hist[ch][1] = cd.xa_hist[ch][0]; cd.xa_hist[ch][0] = v;
                out[ch][n[ch]++] = (s16)v;
            }
        }
    }
    xa_out(out[0], stereo ? out[1] : out[0], n[0], step);
}

void cd_sector_event(void) {
    ev_at(EV_CD_SECTOR, EV_NEVER);
    if (cd.playing) {
        u8 raw[2352];
        cd.stat = (cd.stat & ~S_SEEK) | S_PLAY;
        int t = disc_track_of(cd.lba);
        if (t != cd.play_track && cd.mode & 2) { stop_all(); queue_stat(4, 1000); return; }   /* autopause */
        if (cd.lba >= disc_track_start(0)) { stop_all(); queue_stat(4, 1000); return; }
        cd.play_track = t;
        int start = disc_track_start(t), next = cd.lba + 1 - start;
        if (!mods_music_sector(t, cd.lba - start, disc_track_end(t) - start, raw, &next)) disc_read_raw(cd.lba, raw);
        if (disc_is_audio(cd.lba)) for (int i = 0; i < 588; i++) {
            s16 l, r; memcpy(&l, raw + i * 4, 2); memcpy(&r, raw + i * 4 + 2, 2);
            push_audio(l, r);
        }
        if (cd.mode & 4 && ++cd.report_n >= 10) {
            cd.report_n = 0;
            int a = cd.lba + 150, r = cd.lba - disc_track_start(t);
            bool rel = (a % 75 / 10) & 1; int m = rel ? (r < 0 ? -r : r) : a;
            u8 d[8] = {cd.stat, BCD(t), r >= 0, BCD(m / 4500), (u8)(BCD(m / 75 % 60) | (rel ? 0x80 : 0)), BCD(m % 75), 0, 0};
            queue(1, d, 8, 0);
        }
        cd.lba = start + next;
        ev_in(EV_CD_SECTOR, CPU_HZ / 75);
        return;
    }
    if (!cd.reading) return;
    cd.stat = (cd.stat & ~S_SEEK) | S_READ;
    u8 raw[2352];
    if (!mods_disc_sector(cd.lba, raw) && !disc_read_raw(cd.lba, raw)) { stop_all(); u8 d[2] = {cd.stat | S_ERR, 4}; queue(5, d, 2, 1000); return; }
    cd.lba++;
    ev_in(EV_CD_SECTOR, sector_cycles());
    memcpy(cd.head, raw + 12, 8);
    bool xa = raw[15] == 2 && (raw[18] & 0x44) == 0x44;
    if (cd.mode & 0x40 && xa) {
        if (!(cd.mode & 8) || (raw[16] == cd.filt_file && raw[17] == cd.filt_chan)) xa_decode(raw);
        return;                                   /* audio sectors are not passed to the host */
    }
    if (cd.mode & 8 && xa) return;
    memcpy(cd.sector, raw, 2352);
    cd.sector_ready = true;
    drop_int1();
    queue_stat(1, 0);
}

/* ---- commands -------------------------------------------------------- */
static void fail(u8 why) { u8 d[2] = {cd.stat | S_ERR, why}; queue(5, d, 2, 20000); }
static void start_sectors(u64 delay) { ev_in(EV_CD_SECTOR, delay); }

static void command(u8 cmd) {
    const u64 ACK = 20000;
    u8 *p = cd.param;
    rs_log("cd: cmd %02x (%02x %02x %02x) if=%d ie=%02x frame=%llu\n", cmd, p[0], p[1], p[2], cd.iflag, cd.ie, (unsigned long long)g_frame);
    switch (cmd) {
    case 0x01: queue_stat(3, ACK); break;
    case 0x02: cd.setloc = (UNBCD(p[0]) * 60 + UNBCD(p[1])) * 75 + UNBCD(p[2]) - 150; cd.setloc_pending = true; queue_stat(3, ACK); break;
    case 0x03: {
        int t = cd.np ? UNBCD(p[0]) : 0;
        stop_all();
        if (t && t <= disc_track_count()) { cd.lba = disc_track_start(t); cd.setloc_pending = false; } else do_seek();
        cd.playing = true; cd.play_track = disc_track_of(cd.lba); cd.report_n = 0;
        cd.stat |= S_MOTOR | S_PLAY;
        queue_stat(3, ACK); start_sectors(200000); break;
    }
    case 0x06: case 0x1B: {
        bool moved = cd.setloc_pending;
        stop_all(); do_seek();
        cd.reading = true; cd.stat |= S_MOTOR | S_READ;
        cd.xa_pos = 0; memset(cd.xa_hist, 0, sizeof cd.xa_hist);
        queue_stat(3, ACK); start_sectors(ACK + (moved ? 300000 / (u64)g_cd_speedup : 0) + sector_cycles()); break;
    }
    case 0x07: cd.stat |= S_MOTOR; queue_stat(3, ACK); queue_stat(2, 100000); break;
    case 0x08: stop_all(); queue_stat(3, ACK); cd.stat &= ~S_MOTOR; queue_stat(2, 200000); break;
    case 0x09: queue_stat(3, ACK); stop_all(); queue_stat(3, ACK); cd.nq--; queue_stat(2, cd.mode & 0x80 ? 200000 : 400000); break;
    case 0x0A: stop_all(); cd.mode = 0x20; cd.muted = false; cd.stat = S_MOTOR; queue_stat(3, ACK); queue_stat(2, 200000); break;
    case 0x0B: cd.muted = true; queue_stat(3, ACK); break;
    case 0x0C: cd.muted = false; queue_stat(3, ACK); break;
    case 0x0D: cd.filt_file = p[0]; cd.filt_chan = p[1]; queue_stat(3, ACK); break;
    case 0x0E: cd.mode = p[0]; queue_stat(3, ACK); break;
    case 0x0F: { u8 d[5] = {cd.stat, cd.mode, 0, cd.filt_file, cd.filt_chan}; queue(3, d, 5, ACK); break; }
    case 0x10: queue(3, cd.head, 8, ACK); break;
    case 0x11: {
        int t = disc_track_of(cd.lba), r = cd.lba - disc_track_start(t), a = cd.lba + 150;
        u8 idx = r >= 0;
        if (r < 0) r = -r;
        u8 d[8] = {BCD(t), idx, BCD(r / 4500), BCD(r / 75 % 60), BCD(r % 75), BCD(a / 4500), BCD(a / 75 % 60), BCD(a % 75)};
        queue(3, d, 8, ACK); break;
    }
    case 0x13: { u8 d[3] = {cd.stat, 1, BCD(disc_track_count())}; queue(3, d, 3, ACK); break; }
    case 0x14: {
        int t = UNBCD(p[0]);
        if (t > disc_track_count()) { fail(0x10); break; }
        int a = disc_track_start(t) + 150;
        u8 d[3] = {cd.stat, BCD(a / 4500), BCD(a / 75 % 60)}; queue(3, d, 3, ACK); break;
    }
    case 0x15: case 0x16: stop_all(); do_seek(); cd.stat |= S_MOTOR; queue_stat(3, ACK); queue_stat(2, 300000); break;
    case 0x19:
        if (p[0] == 0x20) { u8 d[4] = {0x94, 0x09, 0x19, 0xC0}; queue(3, d, 4, ACK); }
        else fail(0x10);
        break;
    case 0x1A: { u8 d[8] = {2, 0, 0x20, 0, 'S', 'C', 'E', 'E'}; queue_stat(3, ACK); queue(2, d, 8, 50000); break; }
    case 0x1E: queue_stat(3, ACK); queue_stat(2, 1000000); break;
    default: rs_log("cd: unknown command %02x\n", cmd); fail(0x40); break;
    }
    cd.np = 0;
}

u32 cd_rd8(u32 a) {
    switch (a & 3) {
    case 0: return cd.index | (cd.np == 0) << 3 | (cd.np < 16) << 4 | (cd.presp < cd.nresp) << 5 | (cd.fifo_pos < cd.fifo_len) << 6;
    case 1: return cd.presp < cd.nresp ? cd.resp[cd.presp++] : 0;
    case 2: return cd.fifo_pos < cd.fifo_len ? cd.fifo[cd.fifo_pos++] : 0;
    default: return cd.index & 1 ? cd.iflag | 0xE0u : cd.ie | 0xE0u;
    }
}
void cd_wr8(u32 a, u32 v) {
    switch ((a & 3) << 4 | cd.index) {
    case 0x00: case 0x01: case 0x02: case 0x03: cd.index = v & 3; break;
    case 0x10: command((u8)v); break;
    case 0x13: cd.vol_new[2] = (u8)v; break;
    case 0x20: if (cd.np < 16) cd.param[cd.np++] = (u8)v; break;
    case 0x21: cd.ie = v & 0x1F; break;
    case 0x22: cd.vol_new[0] = (u8)v; break;
    case 0x23: cd.vol_new[3] = (u8)v; break;
    case 0x30:
        if (v & 0x80) {
            if (cd.fifo_pos >= cd.fifo_len && cd.sector_ready) {
                bool big = cd.mode & 0x20;
                cd.fifo_len = big ? 2340 : 2048; cd.fifo_pos = 0;
                memcpy(cd.fifo, cd.sector + (big ? 12 : 24), (size_t)cd.fifo_len);
                cd.sector_ready = false;
            }
        } else cd.fifo_len = cd.fifo_pos = 0;
        break;
    case 0x31:
        cd.iflag &= ~v & 0x1F;
        if (v & 0x40) cd.np = 0;
        if (!cd.iflag && cd.nq) { u64 t = rs_now() + 500; ev_at(EV_CD, cd.q[0].at > t ? cd.q[0].at : t); }
        break;
    case 0x32: cd.vol_new[1] = (u8)v; break;
    case 0x33: if (v & 0x20) memcpy(cd.vol, cd.vol_new, 4); break;
    }
}
void cd_dma(u32 madr, u32 words) {
    for (u32 i = 0; i < words * 4; i++) {
        g_ram[(madr + i) & 0x1FFFFF] = cd.fifo_pos < cd.fifo_len ? cd.fifo[cd.fifo_pos++] : 0;
    }
}
void cd_reset(void) {
    memset(&cd, 0, sizeof cd);
    cd.stat = S_MOTOR; cd.mode = 0x20; cd.ie = 0x1F;      /* as the BIOS leaves it */
    cd.vol[0] = cd.vol[2] = cd.vol_new[0] = cd.vol_new[2] = 0x80;
}
