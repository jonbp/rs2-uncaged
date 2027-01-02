/* The wipes at the start and the end of a race: a round hole or a star that opens or closes, and
 * a sheet that comes in from the top left corner. The game draws them as black polygons in whole
 * pixels, for the 4:3 picture and for 30 pictures a second. One number says how far a wipe is. It
 * is noted here together with the packets, so that the renderer can draw the shape itself: as wide
 * as the picture, round, and at any moment between two of the game's pictures. The plain 4:3
 * picture without in-between frames uses the game's polygons as they are. */
#include "gpu.h"
#include "mods.h"
#include "runtime.h"
#include <math.h>

static u32 packets[2];                                             /* where the packets' addresses are in game_a and game_b */
enum { DRAW = 0x80096F28, PACKETS = 0x800B2B70, KIND = 0x390, BUFFER = 0x392, AT = 0x74C };     /* the last three from gp */
enum { PACKET = 0x18, OPEN = 1280, RIM = 320 };                     /* a hole of that size is all open; the game's black ends that far out */
static int height;                                                  /* of the game's picture */
typedef struct { u32 base; int kind, x, y, at; u64 frame; bool seen; } Made;
static Made made[2];                                                /* one per framebuffer */
static struct { int kind; u32 view, split; } now;

static void before(Rs2Regs *regs, void *user) {
    (void)regs; (void)user;
    const Cpu *c = &g_cpu;
    now.kind = rd8(c->r[28] + KIND); now.view = c->r[4] & 0xFF; now.split = c->r[5] & 0xFF;     /* it forgets the kind with the last polygon */
}
static void after(Rs2Regs *regs, void *user) {
    (void)regs;
    u32 gp = g_cpu.r[28], k = rd8(gp + BUFFER) & 1;
    made[k].base = 0;
    if ((!g_wide && !g_tall) || now.kind < WIPE_STAR || now.kind > WIPE_SHEET) return;
    /* Two players: one wipe across both halves. */
    int x = 0, y = 0;
    if (now.view == 2) { if (now.split == 1) y = height / 2; else x = 160; }
    if (now.kind != WIPE_SHEET) { x = 160 - x; y = height / 2 - y; } else { x = -x; y = -y; }
    made[k] = (Made){rd32(*(const u32 *)user + k * 4) & 0x1FFFFF, now.kind, x, y, (s32)rd32(gp + AT), g_frame, false};
}
/* Whether a polygon belongs to a wipe. The first one then stands for all of it, and the others for nothing. */
bool wipe_exact(u32 packet, GpuPrim *p, const GpuState *s) {
    for (Made *m = made; m < made + 2; m++) {
        u32 at = packet - m->base;
        if (!m->base || at >= (m->kind == WIPE_SHEET ? 1 : 16) * PACKET || at % PACKET || g_frame - m->frame > 8) continue;
        const GpuVertex *v = p->v;
        if (p->n != 4 || p->textured || p->semi || v[0].r | v[0].g | v[0].b) return false;
        if (!at) {                              /* the memory may have become something else */
            int x = v[0].x - s->off_x, y = v[0].y - s->off_y, r = m->kind == WIPE_STAR ? (m->at + OPEN) / 4 : RIM;
            m->seen = m->kind == WIPE_SHEET ? x == m->x && y == m->y && v[1].x - v[0].x == m->at : x == m->x && y == m->y + r;
        }
        if (!m->seen) return false;
        *p = (GpuPrim){.kind = PRIM_WIPE, .n = at ? 0 : m->kind, .row0 = m->at};
        p->v[0].x = m->x + s->off_x; p->v[0].y = m->y + s->off_y;
        return true;
    }
    return false;
}
/* The black part as triangles, in framebuffer pixels. The picture goes from left to right, and is width pixels wide in 4:3. */
int wipe_shape(const Wipe *w, float at, float left, float right, float width, float (*xy)[2]) {
    int n = 0;
    if (w->kind == WIPE_SHEET) {                /* as in the 4:3 picture, stretched */
        const float k = (right - left) / width, q[4][2] = {{0, 0}, {at, 0}, {0, at}, {at * 2, at * (float)height / 160}};
        static const u8 c[6] = {0, 1, 2, 1, 3, 2};
        for (; n < 6; n++) { xy[n][0] = left + (w->x + q[c[n]][0]) * k; xy[n][1] = w->y + q[c[n]][1]; }
        return n;
    }
    /* On very wide screens everything has to be larger for the open hole to clear the corners. */
    const float reach = hypotf(fmaxf(w->x - left, right - w->x), (float)(height / 2)), size = fmaxf(1, reach / (OPEN / 4));
    const float in = at / 4 * size, tip = in + RIM * size, out = reach * 2 + tip;
    const int parts = w->kind == WIPE_STAR ? 16 : WIPE_ROUND_PARTS;
    for (int i = 0; i < parts; i++) {
        float q[4][2];
        for (int j = 0; j < 2; j++) {
            int k = (i + j) % parts;
            float a = (float)k * (6.2831853f / (float)parts), r = w->kind == WIPE_STAR && !(k & 1) ? tip : in;     /* every other corner of the star is a tip */
            q[j][0] = w->x + sinf(a) * r; q[j][1] = w->y + cosf(a) * r;
            q[j + 2][0] = w->x + sinf(a) * out; q[j + 2][1] = w->y + cosf(a) * out;
        }
        static const u8 c[6] = {0, 1, 2, 1, 3, 2};
        for (int j = 0; j < 6; j++, n++) { xy[n][0] = q[c[j]][0]; xy[n][1] = q[c[j]][1]; }
    }
    return n;
}
void wipe_init(void) {
    height = images_disc()->lines;
    for (int i = 0; i < 2; i++) {
        const RecompImage *im = image_find(i ? "game_b" : "game_a");
        packets[i] = mods_address(im, PACKETS);
        hooks_add(im, mods_address(im, DRAW), before, after, NULL, &packets[i]);
    }
}
