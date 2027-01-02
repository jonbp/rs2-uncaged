/* Text over the game's picture: messages, and the players' names above their cars. */
#pragma once
#include "recomp.h"
#include <SDL3/SDL.h>
enum { OVERLAY_CARS = 5, BOARD_ROWS = 8 };
extern bool g_names;                                   /* names above the cars: --names */
extern u32 g_overlay_view;                             /* counts the views of the track that the game has worked out */
void overlay_note(const char *text);                   /* a line at the top left; "" for none */
void overlay_panel(const char *title, const char *text);      /* in the middle; "" for none */
enum { BOARD_LAP, BOARD_SCORE, BOARD_VALUE, BOARD_HEADS };
typedef struct { char place[4], name[40], more[32], lap[16], score[16], value[16]; bool mine; } BoardRow;      /* more: less bright, behind the name; lap and score are only in a wide list */
/* A list in the same place, with the text below it; NULL: no text, and at the bottom edge.
 * heads: what is above the laps, the scores and the values. With them the list is as wide as the window, and everything has a column of its own. */
void overlay_board(const char *title, const char *const heads[BOARD_HEADS], const BoardRow *row, int n, const char *text);
void overlay_name(int car, const char *name, const char *more);      /* "" for none; more: smaller, behind the name */
/* A picture of 4:3 with a title: at the bottom right, or large in the middle. px: 0xAARRGGBB, w by h, and has to stay there; no: another number whenever it has changed. NULL: none */
void overlay_picture(const char *title, const u32 *px, int w, int h, u32 no, bool large);
/* Where the names belong in the view that is being worked out. x and y are in the game's pixels, z is the distance. */
void overlay_view(void);                               /* a new view: no names yet */
void overlay_mark(int car, float x, float y, float z);
/* For render.c. */
enum { OVERLAY_QUADS = OVERLAY_CARS + 5 };
typedef struct { SDL_GPUTexture *tex; float x0, y0, x1, y1, u0, v0, u1, v1, alpha; } OverlayQuad;      /* output pixels; parts of the texture, 0 to 1 */
bool overlay_prepare(SDL_GPUDevice *dev, SDL_GPUCommandBuffer *cmd, int out_w, int out_h);      /* outside a render pass; false: nothing to draw */
/* t: how far the picture is from the view "from" to the view "to". sx, sy, ox: game pixels to output pixels, as in render.c */
int overlay_quads(OverlayQuad *q, int max, u32 from, u32 to, float t, int out_w, int out_h, float sx, float sy, float ox);
void overlay_quit(void);
