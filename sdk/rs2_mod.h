/* rs2 mod interface, version 1. See docs/MODDING.md.
 *
 * A code mod is a shared library that exports rs2_mod_init(). It reaches the game
 * only through the Rs2Api it is given, so it needs nothing but this header. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RS2_MOD_API 1

/* The game's processor registers, as the hooked function sees them. */
typedef struct Rs2Regs { uint32_t r[32]; } Rs2Regs;
enum { RS2_V0 = 2, RS2_V1, RS2_A0, RS2_A1, RS2_A2, RS2_A3, RS2_S0 = 16, RS2_GP = 28, RS2_SP, RS2_FP, RS2_RA };

typedef void (*Rs2Hook)(Rs2Regs *c, void *user);
typedef void (*Rs2Callback)(void *user);

/* "image" names a part of the game's code: "game" (races), "front" (menus) or
 * "loader". There are two builds of "game" on the disc; give addresses from the
 * first (game_a) and they are translated when the other one is running. The USA
 * disc has its own addresses too: give those of the European one. */
typedef struct Rs2Api {
    uint32_t version, size;                 /* RS2_MOD_API; sizeof(Rs2Api) in the running game */
    void *self;                             /* pass this back as the first argument */
    uint8_t *ram;                           /* 2 MB of main memory */
    uint8_t *scratch;                       /* 1 KB at 0x1F800000 */

    void (*log)(void *self, const char *text);

    /* Runs before/after every call of the game function at addr (either may be NULL).
     * "before" may change arguments, "after" may change the result in r[RS2_V0]. */
    bool (*hook)(void *self, const char *image, uint32_t addr, Rs2Hook before, Rs2Hook after, void *user);
    /* From a "before" hook: do not run the game's function this time. Set r[RS2_V0] if it returns something. */
    void (*skip)(void *self);
    /* Runs fn instead of the game function. Put the result in r[RS2_V0]. */
    bool (*replace)(void *self, const char *image, uint32_t addr, Rs2Hook fn, void *user);

    void (*on_frame)(void *self, Rs2Callback fn, void *user);                       /* every video frame */
    void (*on_image)(void *self, const char *image, Rs2Callback fn, void *user);    /* code was loaded, about to start */

    uint32_t (*address)(void *self, const char *image, uint32_t addr);              /* where addr is now; 0 if not loaded */
    /* Calls a game function by its current address. Only from inside a hook. */
    uint32_t (*call)(void *self, uint32_t addr, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);

    double (*option)(void *self, const char *id);           /* number; 0/1 for a toggle; position for a choice */
    const char *(*option_text)(void *self, const char *id); /* text of the selected choice */
    const char *(*folder)(void *self);                      /* the mod's own folder */
} Rs2Api;

#if defined(_WIN32)
#define RS2_EXPORT __declspec(dllexport)
#else
#define RS2_EXPORT __attribute__((visibility("default")))
#endif
/* Set up hooks here; the game has not started yet. Return false to refuse to load. */
RS2_EXPORT bool rs2_mod_init(const Rs2Api *api);
typedef bool (*Rs2ModInit)(const Rs2Api *api);

/* ---- game memory: addresses as the game uses them (0x80xxxxxx or 0x1F8000xx) ---- */
static inline uint8_t *rs2_ptr(const Rs2Api *g, uint32_t a) {
    return (a & 0x1FFFFC00u) == 0x1F800000u ? g->scratch + (a & 0x3FF) : g->ram + (a & 0x1FFFFF);
}
static inline uint32_t rs2_read32(const Rs2Api *g, uint32_t a) { uint32_t v; memcpy(&v, rs2_ptr(g, a & ~3u), 4); return v; }
static inline uint16_t rs2_read16(const Rs2Api *g, uint32_t a) { uint16_t v; memcpy(&v, rs2_ptr(g, a & ~1u), 2); return v; }
static inline uint8_t rs2_read8(const Rs2Api *g, uint32_t a) { return *rs2_ptr(g, a); }
static inline void rs2_write32(const Rs2Api *g, uint32_t a, uint32_t v) { memcpy(rs2_ptr(g, a & ~3u), &v, 4); }
static inline void rs2_write16(const Rs2Api *g, uint32_t a, uint16_t v) { memcpy(rs2_ptr(g, a & ~1u), &v, 2); }
static inline void rs2_write8(const Rs2Api *g, uint32_t a, uint8_t v) { *rs2_ptr(g, a) = v; }
/* Fifth and later arguments of a hooked function (n = 4, 5, ...); valid in "before" and "replace". */
static inline uint32_t rs2_stack_arg(const Rs2Api *g, const Rs2Regs *c, int n) { return rs2_read32(g, c->r[RS2_SP] + 4u * (uint32_t)n); }

#ifdef __cplusplus
}
#endif
