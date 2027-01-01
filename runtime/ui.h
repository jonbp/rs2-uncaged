/* 2D drawing for the launcher: anti-aliased shapes and text on an SDL_Renderer.
 * All positions are in layout units; ui_frame sets how many pixels one unit is. */
#pragma once
#include <SDL3/SDL.h>
typedef enum { F_TITLE, F_TEXT, F_COUNT } Font;                               /* titles have no accented letters: use F_TEXT for names */
/* Small pictures for use in any text: they count as letters. Text from others must not have control characters in it. */
#define UI_CROSS "\1"
#define UI_TRIANGLE "\2"
#define UI_SQUARE "\3"
#define UI_TAB "\4"
#define UI_EUROPE "\13"                                    /* flags; 9 and 10 are a tab and a new line */
#define UI_USA "\14"
#define UI_DOWNLOAD "\16"                                  /* 13 is a return */
#define UI_EXIT "\17"
enum { UI_SIGNAL = 4 };                                    /* + 1 to 4: the letter for a signal with that many bars */
#define UI_LEAN 0.45f                                                        /* of the bars in the logo, and of titles */
bool ui_init(SDL_Renderer *r);
void ui_quit(void);
void ui_frame(float scale);
void ui_poly(const SDL_FPoint *p, int n, SDL_FColor c);                     /* convex */
void ui_rect(float x, float y, float w, float h, SDL_FColor c);
void ui_slant(float x, float y, float w, float h, SDL_FColor c);            /* a bar as in the game's logo: leaning, with rounded corners */
void ui_disc(float x, float y, float radius, SDL_FColor c);
void ui_line(float x0, float y0, float x1, float y1, float width, SDL_FColor c);
float ui_text(Font f, float size, float x, float baseline, SDL_FColor c, const char *s);     /* returns the width */
float ui_width(Font f, float size, const char *s);
float ui_fit(Font f, float size, float max, const char *s, char *out, size_t n);              /* shortens s in the middle to fit */
int ui_wrap(Font f, float size, float x, float baseline, float width, float line, int max_lines, SDL_FColor c, const char *s);     /* lines used */
void ui_logo(float x, float y, float w, SDL_FColor page);                    /* this project's logo, w wide, in shades of the page's colour instead of its blues */
void ui_clip(float x, float y, float w, float h);                           /* w = 0: no clipping */
