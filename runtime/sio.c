/* SIO0: controller port, byte-level protocol of digital and DualShock pads. */
#include "runtime.h"

PadState g_pad[2];
static u16 mode_r, ctrl, baud;
static u8 rx; static bool rx_full, irq_flag;
static int phase; static bool active;
static u8 tx_pending; static int ev_stage;
typedef struct { bool config, analog, locked; u8 cmd, map[6]; u8 reply[8]; int len; } PadDev;
static PadDev dev[2];

void sio_reset(void) {
    memset(dev, 0, sizeof dev);
    for (int i = 0; i < 2; i++) memset(dev[i].map, 0xFF, 6);
    mode_r = ctrl = baud = 0; rx = 0xFF; rx_full = irq_flag = active = false; phase = 0; ev_stage = 0;
}
static int cur_port(void) { return ctrl >> 13 & 1; }

/* One byte exchange. Returns true if the device acknowledges (more to come). */
static bool pad_byte(int port, u8 tx, u8 *out) {
    PadState *p = &g_pad[port];
    PadDev *d = &dev[port];
    *out = 0xFF;
    if (phase == 0) { active = tx == 0x01 && p->connected; if (active) phase = 1; return active; }
    if (!active) return false;
    bool analog = d->analog && p->analog;
    if (phase == 1) {
        d->cmd = tx;
        bool ok = tx == 0x42 || (p->analog && (tx == 0x43 || (d->config && tx >= 0x40 && tx <= 0x4F)));
        *out = d->config ? 0xF3 : analog ? 0x73 : 0x41;
        d->len = d->config || analog ? 6 : 2;
        if (!ok) { active = false; phase = 0; return false; }
        u16 b = (u16)~p->buttons;
        if (!analog && !d->config) b |= 0x0006;       /* no L3/R3 on a digital pad */
        u8 *r = d->reply;
        memset(r, 0, 8);
        r[0] = (u8)b; r[1] = (u8)(b >> 8); r[2] = p->rx; r[3] = p->ry; r[4] = p->lx; r[5] = p->ly;
        if (d->config) switch (tx) {
            case 0x42: case 0x43: if (tx == 0x43) memset(r, 0, 6); break;
            case 0x45: r[0] = 1; r[1] = 2; r[2] = d->analog; r[3] = 2; r[4] = 1; r[5] = 0; break;
            case 0x4D: memcpy(r, d->map, 6); break;
            default: memset(r, 0, 6); break;
        }
        phase = 2;
        return true;
    }
    if (phase == 2) { *out = 0x5A; phase = 3; return true; }
    int i = phase - 3;
    *out = d->reply[i];
    switch (d->cmd) {
    case 0x42:
        if (d->map[i] == 0x00) p->rumble_small = tx ? 0xFF : 0;
        else if (d->map[i] == 0x01) p->rumble_big = tx;
        break;
    case 0x43: if (i == 0) d->config = tx == 1; break;
    case 0x44: if (i == 0) d->analog = tx == 1; else if (i == 1) d->locked = tx == 3; break;
    case 0x46: if (i == 0) { static const u8 a[2][4] = {{1, 2, 0, 0x0A}, {1, 1, 1, 0x14}}; if (tx < 2) memcpy(d->reply + 2, a[tx], 4); } break;
    case 0x47: if (i == 0) { static const u8 a[4] = {2, 0, 1, 0}; memcpy(d->reply + 2, a, 4); } break;
    case 0x4C: if (i == 0) { d->reply[3] = tx == 0 ? 4 : 7; } break;
    case 0x4D: d->map[i] = tx; break;
    }
    if (++phase - 3 >= d->len) { active = false; phase = 0x100; return false; }
    return true;
}

void sio_event(void) {
    ev_at(EV_SIO, EV_NEVER);
    if (ev_stage == 1) {                       /* byte transferred */
        bool ack = pad_byte(cur_port(), tx_pending, &rx);
        rx_full = true;
        ev_stage = 0;
        if (ack) { ev_stage = 2; ev_in(EV_SIO, 170); }
        if (ctrl & 0x800) { irq_flag = true; irq_raise(IRQ_SIO0); }
    } else if (ev_stage == 2) {                /* /ACK pulse */
        ev_stage = 0;
        if (ctrl & 0x1000) { irq_flag = true; irq_raise(IRQ_SIO0); }
    }
}
u32 sio_rd(u32 a) {
    switch (a & 0x1F) {
    case 0x00: { u32 v = rx_full ? rx : 0xFF; rx_full = false; return v; }
    case 0x04: return 5u | (u32)rx_full << 1 | (ev_stage == 2 ? 0x80u : 0) | (u32)irq_flag << 9;
    case 0x08: return mode_r;
    case 0x0A: return ctrl;
    case 0x0E: return baud;
    case 0x14: return 5;                       /* SIO1 (link cable): idle */
    default: return 0;
    }
}
void sio_wr(u32 a, u32 v) {
    switch (a & 0x1F) {
    case 0x00:
        if (!(ctrl & 2) && !(ctrl & 1)) return;
        tx_pending = (u8)v; ev_stage = 1; rx_full = false;
        ev_in(EV_SIO, (baud ? baud : 0x88) * 8u);
        break;
    case 0x08: mode_r = (u16)v; break;
    case 0x0A: {
        u16 old = ctrl;
        ctrl = (u16)(v & ~0x50u);
        if (v & 0x10) irq_flag = false;
        if (v & 0x40) { mode_r = ctrl = baud = 0; ev_stage = 0; rx_full = irq_flag = false; ev_at(EV_SIO, EV_NEVER); }
        if (!(ctrl & 2) || (old ^ ctrl) & 0x2000) { phase = 0; active = false; }   /* deselected */
        break;
    }
    case 0x0E: baud = (u16)v; break;
    }
}
