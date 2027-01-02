/* The sky. The game fills the screen with the colour below the horizon, covers everything
 * above it with a few flat triangles, and hides the line between the two behind a ring of
 * 32 x 2 shaded pieces around the camera. All of that is made for the 4:3 picture it knows:
 * it cuts the triangles to that and rounds them to whole pixels, and it leaves out a piece
 * of the ring if one of its corners is behind the camera. In a wide picture the triangles
 * end too early, or at the wrong angle, and there are gaps in the ring, as soon as the car
 * leans or drives up a wall.
 *
 * So the renderer gets the places of the camera and of the corners instead. It draws all
 * that is above the horizon as a real shape around the camera, and then the whole ring. The
 * plain 4:3 picture uses what the game draws. */
#include "gpu.h"
#include "mods.h"
#include "render.h"
#include "runtime.h"

typedef struct { u32 data; } Build;                     /* how much further the variables are */
static Build builds[2];                                  /* game_a and game_b of this disc */
enum { ABOVE = 0x80050AA0, RING = 0x80050674 };          /* the functions that make the triangles and the ring, and variables, as in the European game_a */
enum { SCREEN = 0x800C1D20, SCREEN_0 = 0x800C0C40, TRIANGLES = 0x800BE0A0, LIST = 0x868, PLACE = 0x2E };
enum { ROOM = 0x78, PATIENCE = 30 };                     /* bytes of triangles for each picture; frames until a list is surely an old one */
enum { KIND = 0x800BE014, CORNERS = 0x800BE058, TEXTURED = 0x800BE060, SHADED = 0x800BE06C };       /* kind 1: textured, 3: shaded; a list of pieces for each picture */
enum { AROUND = 32, ROWS = 3 };

typedef struct { u32 list, triangles, rec, rgb, ring, size, corner; bool begun; u64 frame; } Cap;    /* ring: its first piece, or 0; size: bytes of each; corner: record of the first */
static Cap caps[4]; static u32 next; static const Cap *shown;

static u32 screen_of(const Build *b) { return rd32(SCREEN + b->data); }
static bool second(const Build *b) { return screen_of(b) != SCREEN_0 + b->data; }
static Cap *cap_of(const Build *b) {
    const u32 list = rd32(screen_of(b) + LIST) & 0xFFFFFC;      /* it can be the last piece of distant scenery, outside the game's memory (view.c) */
    u32 i = 0;
    while (i < 4 && caps[i].list != list) i++;
    Cap *s = &caps[i < 4 ? i : next++ % 4];
    if (s->list != list) *s = (Cap){.list = list};
    return s;
}
/* The ring comes first. */
static void ring(Rs2Regs *regs, void *user) {
    Cpu *c = (Cpu *)regs; const Build *b = user;
    const u32 kind = rd32(KIND + b->data);
    Cap *s = cap_of(b);
    *s = (Cap){.list = s->list, .begun = true};
    if ((!g_wide && !g_tall) || !g_render.precise || (kind != 1 && kind != 3)) return;
    const u32 from = rd32(CORNERS + b->data), sxy = c->gd[14];
    u32 tags[3]; memcpy(tags, c->gt, sizeof tags);
    s->corner = prov_latest() + 1;
    for (u32 i = 0; i < AROUND; i++) for (u32 k = 0; k < ROWS; k++) {          /* from the lowest row up */
        const u32 p = from + i * 8;
        const s32 v[3] = {(s16)(rd16(c->r[4] + PLACE) + rd16(p)), (s16)(rd16(c->r[4] + PLACE + 4) - rd16(p + 2) - k * rd16(p + 6)), (s16)(rd16(c->r[4] + PLACE + 8) + rd16(p + 4))};
        c->gd[14] = (i * ROWS + k) * 8;                  /* any place on the screen, but not the same: see stitched() in render.c */
        prov_vertex(c, v, p + k * 2, false);
    }
    c->gd[14] = sxy; memcpy(c->gt, tags, sizeof tags);
    s->size = kind == 1 ? 0x28 : 0x24;
    s->ring = rd32((kind == 1 ? TEXTURED : SHADED) + b->data + second(b) * 4u) & 0x1FFFFC;
}
static void above(Rs2Regs *regs, void *user) {
    Cpu *c = (Cpu *)regs; const Build *b = user;
    Cap *s = cap_of(b);
    if (!s->begun) *s = (Cap){.list = s->list};
    s->begun = false; s->rec = 0;
    if (!g_wide && !g_tall) return;
    s32 at[3];
    for (u32 k = 0; k < 3; k++) at[k] = (s16)rd16(c->r[4] + PLACE + k * 4);
    u32 tags[3]; memcpy(tags, c->gt, sizeof tags);
    prov_vertex(c, at, 0, false);                        /* the game has set up the view for this function */
    memcpy(c->gt, tags, sizeof tags);
    s->rec = prov_latest();
    s->triangles = (rd32(TRIANGLES + b->data) & 0x1FFFFC) + (second(b) ? ROOM : 0);
    s->rgb = rd32(0x80000000u + s->triangles + 4) & 0xFFFFFF;
    s->frame = g_frame;
}
/* The GPU is done with this packet of a drawing list. Returns the camera's vertex record if the sky comes next. */
u32 sky_at(u32 packet, u32 *rgb) {
    for (const Cap *s = caps; s < caps + 4; s++) if (s->rec && s->list == packet && g_frame - s->frame < PATIENCE) { shown = s; *rgb = s->rgb; return s->rec; }
    return 0;
}
/* Gives all pieces of the ring to the GPU: the game's own, which are made in advance, with the true corners. */
void sky_ring(void (*word)(u32 w, u32 tag)) {
    if (!shown || !shown->ring) return;
    for (u32 i = 0; i < AROUND * 2; i++) {
        const u32 a = 0x80000000u + shown->ring + i * shown->size, row = ROWS - 1 - i % 2;
        const u32 at[4] = {i / 2 * ROWS + row, (i / 2 + 1) % AROUND * ROWS + row, i / 2 * ROWS + row - 1, (i / 2 + 1) % AROUND * ROWS + row - 1};
        for (u32 k = 1; k < shown->size / 4; k++) {
            const bool corner = !(k & 1);
            word(corner ? at[k / 2 - 1] * 8 : rd32(a + k * 4), corner ? shown->corner + at[k / 2 - 1] : 0);
        }
    }
}
void sky_list(void) { shown = NULL; }
bool sky_replaces(u32 packet) { return shown && (packet - shown->triangles < ROOM || (shown->ring && packet - shown->ring < AROUND * 2 * shown->size)); }
void sky_init(void) {
    for (int i = 0; i < 2; i++) {
        const RecompImage *im = image_find(i ? "game_b" : "game_a");
        builds[i].data = mods_address(im, KIND) - KIND;
        hooks_add(im, mods_address(im, RING), ring, NULL, NULL, &builds[i]);
        hooks_add(im, mods_address(im, ABOVE), above, NULL, NULL, &builds[i]);
    }
}
