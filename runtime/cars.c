/* Cars at the sides of a wide picture. Before it draws a car, the game checks whether its
 * middle is inside, or close to, the 4:3 picture it knows, and leaves the car out if not.
 * This runs after that check and brings back the cars that are in the parts it does not
 * know: the sides, and the margin that in-between frames can show. The mark it sets is only
 * used for drawing, so the race is not affected, and the plain 4:3 picture stays as it was. */
#include "gpu.h"
#include "mods.h"
#include "runtime.h"
#include <math.h>

static u32 more[2];                                                 /* how much further the variables are in game_a and game_b of this disc */
enum { CHOOSE = 0x80053D2C };                                       /* the function that checks */
enum { RACE = 0x800B24B0, CARS = 0x800D226C, CAMERA = 0x800BE44C, LIMITS = 0x800C1D94 };
enum { N_CARS = 0x269, CAR_SIZE = 0x1B0, PLACE = 0x2E, DRAWN = 0x632 };
#define RADIUS 96.f                                                 /* of a ball around a car, shadow and smoke included */

static void choose(Rs2Regs *regs, void *user) {
    (void)regs;
    const u32 data = *(const u32 *)user; const Cpu *c = &g_cpu;
    u32 lim = rd32(LIMITS + data), camera = rd32(CAMERA + data), n = rd8(rd32(RACE + data) + N_CARS);
    if ((!g_wide && !g_tall) || (lim & 0xFFFF) < 300) return;       /* full-width views only, as in rs_wide_limit() */
    float r[9], t[3], f = (float)(c->gc[26] & 0xFFFF), ox = (float)(s32)c->gc[24] / 65536.f, oy = (float)(s32)c->gc[25] / 65536.f;
    for (int i = 0; i < 9; i++) r[i] = (float)(s16)(c->gc[i >> 1] >> (i & 1) * 16) / 4096.f;
    for (int i = 0; i < 3; i++) t[i] = (float)(s32)c->gc[5 + i];
    float left = ox + (float)g_wide, right = (float)(lim & 0xFFFF) + (float)g_wide - ox, up = oy + (float)g_tall, down = (float)(lim >> 16) + (float)g_tall - oy;
    float ball = RADIUS * sqrtf(r[6] * r[6] + r[7] * r[7] + r[8] * r[8]);     /* the view enlarges everything by 2 */
    for (u32 i = 0; i < n; i++) {
        u32 car = rd32(CARS + data + i * CAR_SIZE);
        if (rd8(car + DRAWN) || (camera >> 6 & 1 && (camera >> 7 & 15) == i)) continue;     /* the camera is inside this one */
        float q[3], v[3];
        for (u32 k = 0; k < 3; k++) q[k] = (float)(s16)rd16(car + PLACE + k * 4);
        for (int k = 0; k < 3; k++) v[k] = r[k * 3] * q[0] + r[k * 3 + 1] * q[1] + r[k * 3 + 2] * q[2] + t[k];
        if (v[2] > -ball && v[0] * f + left * v[2] > -ball * hypotf(f, left) && right * v[2] - v[0] * f > -ball * hypotf(f, right)
            && v[1] * f + up * v[2] > -ball * hypotf(f, up) && down * v[2] - v[1] * f > -ball * hypotf(f, down)) wr8(car + DRAWN, 1);
    }
}
void cars_init(void) {
    for (int i = 0; i < 2; i++) {
        const RecompImage *im = image_find(i ? "game_b" : "game_a");
        more[i] = mods_address(im, RACE) - RACE;
        hooks_add(im, mods_address(im, CHOOSE), NULL, choose, NULL, &more[i]);
    }
}
