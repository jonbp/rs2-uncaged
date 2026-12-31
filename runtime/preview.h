/* The host's picture for the players who wait: small, and a few times a second. online.c sends it. */
#pragma once
#include "recomp.h"
enum { PREVIEW_W = 320, PREVIEW_H = 240, PREVIEW_PART = 1024 };      /* preview_pack needs at least this much room */
u32 preview_take(void);                                /* looks at what the game shows; the picture's number, from 1 on */
/* Writes what is different from the picture with the number `since` (0: all of it), from *next on. When all is written, *next is negative. */
size_t preview_pack(u32 since, int *next, u8 *out, size_t max);
void preview_unpack(const u8 *d, size_t n);            /* any bytes will do: what makes no sense is left out */
const u32 *preview_pixels(void);                       /* what was unpacked so far: 0xAARRGGBB */
