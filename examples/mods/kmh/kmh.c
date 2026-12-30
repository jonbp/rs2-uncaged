/* The race display draws your speed with DRAW_SPEED(miles per hour, ...).
 * This mod changes the number on its way in; mod.json changes the label. */
#include "rs2_mod.h"

#define DRAW_SPEED 0x80095730

static void to_kmh(Rs2Regs *c, void *user) {
    (void)user;
    uint32_t kmh = (c->r[RS2_A0] * 1609 + 500) / 1000;
    c->r[RS2_A0] = kmh > 999 ? 999 : kmh;                /* the display has three digits */
}

RS2_EXPORT bool rs2_mod_init(const Rs2Api *api) {
    return api->hook(api->self, "game", DRAW_SPEED, to_kmh, NULL, NULL);
}
