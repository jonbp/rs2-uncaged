/* "Quit Game" at the end of the main menu, which the console had no use for. The game asks in the
 * pop-up it has for Records and Password, with the "No" and "Yes" of a list that it loads here and
 * never shows. The lines' texts are in texts.c. A mod that brings text files of its own may lack
 * them: then the menu just ends where it used to. */
#include "mods.h"
#include "runtime.h"

enum { LIST = 0x8018827C, PICTURES = 0x8017FB54,                    /* one step of a list of lines; draws the main menu's pictures, a0 and a1 are where the first one is */
       MAIN_MENU = 0x801B519C, POP_UP = 0x801B618C, NO_YES = 0x801B607C, CANCELLED = 0x801CEB8C, BUFFER = 0x801CEA1C, CLIP = 0x801EC71C };
enum { L_TEXT = 4, L_LINE = 0x10, L_DOES = 0x48, ASK = 0x500, BACK = 0x800, GO_ON = 0x400 };      /* of a list: its text, the chosen line, and what each line does */
enum { LINE = 8, STEP_X = 160, STEP_Y = 128 };                      /* the pictures lie in a slanted row, and the view moves along it */
#define PACKETS 0x8000D000u                                         /* unused kernel memory */

static const RecompImage *front;
static u32 M(u32 a) { return mods_address(front, a); }
static bool asking; static u32 text_was, does_was;

static void before_list(Rs2Regs *r, void *user) {
    (void)user;
    const u32 list = r->r[RS2_A0], menu = M(MAIN_MENU);
    if (list == menu) wr16(menu + L_DOES + LINE * 2, ASK);
    asking = list == M(POP_UP) && rd8(menu + L_LINE) == LINE;
    if (!asking) return;
    text_was = rd32(list + L_TEXT); does_was = rd32(list + L_DOES);
    wr32(list + L_TEXT, rd32(M(NO_YES) + L_TEXT)); wr32(list + L_DOES, BACK | GO_ON << 16);
}
static void after_list(Rs2Regs *r, void *user) {
    (void)user;
    if (!asking) return;
    asking = false;
    wr32(M(POP_UP) + L_TEXT, text_was); wr32(M(POP_UP) + L_DOES, does_was);
    if ((r->r[RS2_V0] & 0xFF) && !rd8(M(CANCELLED))) g_quit = true;      /* the pop-up has closed */
}

/* The picture: an arrow out of a door, in the style of the others. Each layer is a bit smaller than the one below it. */
static const s16 boxes[][4] = {{12, 24, 28, 106}, {12, 24, 70, 35}, {12, 95, 70, 106}, {54, 24, 70, 45}, {54, 85, 70, 106}, {44, 58, 90, 72}};
static const struct { s16 x, y, head[3]; u32 colour; } layers[] = {{6, 4, {80, 33, 129}, 0x080808}, {4, 3, {82, 36, 126}, 0xFFFFFF}, {0, 0, {86, 42, 120}, 0x5A5A5A}};      /* head: its left edge, its top, its tip */
enum { MIDDLE = 65, PACKET = 24 };
static s16 x0, y0;

static u32 quad(u32 at, u32 colour, int l, int t, int r, int r_t, int b, int r_b) {
    const int v[4][2] = {{l, t}, {r, r_t}, {l, b}, {r, r_b}};
    wr32(at, 5u << 24 | ((at + PACKET) & 0xFFFFFF)); wr32(at + 4, 0x28u << 24 | colour);
    for (u32 i = 0; i < 4; i++) wr32(at + 8 + i * 4, (u32)(u16)(x0 + v[i][0]) | (u32)(u16)(y0 + v[i][1]) << 16);
    return at + PACKET;
}
static void before_pictures(Rs2Regs *r, void *user) {
    (void)user;
    x0 = (s16)(r->r[RS2_A0] + LINE * STEP_X); y0 = (s16)(r->r[RS2_A1] + LINE * STEP_Y);
}
static void after_pictures(Rs2Regs *r, void *user) {
    (void)r; (void)user;
    if (x0 <= -STEP_X || x0 >= 512 || y0 <= -STEP_Y || y0 >= 256) return;
    const u32 k = rd32(M(BUFFER)) & 1, clip = M(CLIP) + k * 24, first = PACKETS + k * 0x200;      /* behind the packet that keeps the pictures in their frame */
    u32 at = first;
    for (size_t i = 0; i < sizeof layers / sizeof *layers; i++) {
        const int x = layers[i].x, y = layers[i].y; const s16 *h = layers[i].head; const u32 c = layers[i].colour;
        for (size_t j = 0; j < sizeof boxes / sizeof *boxes; j++) { const s16 *b = boxes[j]; at = quad(at, c, b[0] - x, b[1] - y, b[2] + x, b[1] - y, b[3] + y, b[3] + y); }
        at = quad(at, c, h[0], h[1], h[2], MIDDLE, 2 * MIDDLE - h[1], MIDDLE);
    }
    wr32(at - PACKET, 5u << 24 | (rd32(clip) & 0xFFFFFF));
    wr32(clip, (rd32(clip) & 0xFF000000u) | (first & 0xFFFFFF));
}
void quit_init(void) {
    front = image_find("front");
    hooks_add(front, M(LIST), before_list, after_list, NULL, NULL);
    hooks_add(front, M(PICTURES), before_pictures, after_pictures, NULL, NULL);
}
