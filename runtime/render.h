/* Vulkan renderer (through SDL3's GPU API). */
#pragma once
#include "gpu.h"
#include <SDL3/SDL.h>
typedef struct {
    int width, height;       /* output size in pixels */
    float aspect;            /* 0 = follow the output; else e.g. 4.0/3 */
    int lines;               /* in fullscreen, draw as on a screen with so many lines, and scale that to the real one; 0 = as many as it has */
    int msaa;                /* 1, 2, 4, 8 */
    int filter;              /* 0 nearest, 1 bilinear, 2 sharp-bilinear */
    bool precise;            /* sub-pixel vertices and perspective-correct textures */
    bool low_power;          /* on a computer with two graphics chips, use the one that needs less power */
    bool vsync;
    bool prompt;             /* with vsync: keep few pictures waiting for the display, so that the player sees sooner what they did */
    bool smooth;             /* draw in-between frames at the display rate */
    int max_fps;             /* cap when vsync is off; 0 = none */
    bool stats;              /* print what each frame is made of */
} RenderConfig;
extern RenderConfig g_render;
void render_parse_args(int argc, char **argv);
bool render_init(SDL_Window *win);            /* NULL: draw without a window */
/* At every vblank, after gpu_commit(): notes what the game shows now. */
void render_vblank(void);
/* Draws the picture for a moment in emulated time, counted in vblanks (g_frame + fraction).
 * The guest must have run past that moment by the last render_vblank(). RENDER_IF_READY: shows it,
 * or does nothing and returns false if that would mean waiting for the display or the GPU. */
enum { RENDER_ONLY, RENDER_SHOW, RENDER_IF_READY };
bool render_frame(double when, int how);
u64 render_waited(void);                      /* how long the last one had to wait for the display or the GPU, in ns */
extern u16 g_texels[512][1024];               /* video memory as the queued primitives see it, without what was drawn */
bool render_read(u32 *argb, int *w, int *h);  /* last finished frame */
void render_dark(float dark);                 /* from now on the game's picture is this much darker: 0 as it is, 1 black */
void render_size(int *w, int *h);             /* size render_read will return */
void render_resize(int w, int h);
void render_quit(void);
