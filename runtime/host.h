#pragma once
#include "runtime.h"
const HostApi *headless_init(int argc, char **argv);
void headless_report(double seconds);
const HostApi *window_init(int argc, char **argv);
struct SDL_Window;
void window_icon(struct SDL_Window *w);
void window_quit(void);
const char *find_vulkan(void);                 /* the library to load, or NULL to leave that to SDL */
void write_png(const char *path, const u32 *argb, int w, int h);
void script_parse_args(int argc, char **argv);
u16 script_buttons(int pad);
bool script_has_pad(int pad);
bool script_shot(void);
const char *script_shot_dir(void);
void window_report(void);
void window_pictures(u64 *shown, u64 *late);              /* so far; late: after more than one and a half times as long as usual */
int launcher_main(int argc, char **argv);
