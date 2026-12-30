/* Vulkan renderer (through SDL3's GPU API). */
#pragma once
#include "gpu.h"
#include <SDL3/SDL.h>
typedef struct {
    int width, height;       /* output size in pixels */
    float aspect;            /* 0 = follow the output; else e.g. 4.0/3 */
    int msaa;                /* 1, 2, 4, 8 */
    int filter;              /* 0 nearest, 1 bilinear, 2 sharp-bilinear */
    bool precise;            /* sub-pixel vertices and perspective-correct textures */
    bool vsync;
    bool smooth;             /* draw in-between frames at the display rate */
    int max_fps;             /* cap when vsync is off; 0 = none */
    bool stats;              /* print what each frame is made of */
} RenderConfig;
extern RenderConfig g_render;
bool render_init(SDL_Window *win, const char *driver);
/* Draws the picture for a moment in emulated time, counted in vblanks (g_frame + fraction),
 * and optionally shows it. The guest must already have run past that moment. */
void render_frame(double when, bool present);
bool render_read(u32 *argb, int *w, int *h);  /* last finished frame */
void render_size(int *w, int *h);             /* size render_read will return */
void render_resize(int w, int h);
void render_quit(void);
float render_wide_margin(void);               /* extra framebuffer pixels on each side */
