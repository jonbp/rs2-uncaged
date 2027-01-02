/* What the player chose in the launcher, and where the game keeps its files. */
#pragma once
#include "recomp.h"
#include <SDL3/SDL.h>
typedef struct { const char *value, *label; } Choice;
typedef struct { const char *key, *page, *label, *help; const Choice *choice; int n, def; } Setting;
extern const Setting settings_table[]; extern const int n_settings;
typedef struct { const char *key, *label, *help, *def; int max; } TextSetting;      /* max: bytes */
enum { T_ADDRESS, T_PASSWORD, T_NAME, T_PORT, N_TEXTS };
extern const TextSetting text_settings[N_TEXTS];

typedef struct { const char *id, *label; u16 bit; SDL_Scancode def; } PadKey;
enum { N_PAD_KEYS = 14 };
extern const PadKey pad_keys[N_PAD_KEYS];

void data_init(const char *dir);                       /* NULL: decide where */
const char *data_path(const char *name);               /* a file in the data folder; "" for the folder. Good for 8 calls */
bool program_path(char *out, size_t n);                /* this program's own file */
const char *own_mods(void);                            /* the folder with the mods that came with the program; "" if there is none */
void console_init(void);                               /* Windows: print to the terminal the program was started from, if any */

void settings_load(void);
bool settings_save(void);
int  settings_get(int i);                              /* chosen position */
void settings_set(int i, int choice);
const char *settings_chosen(const char *key);          /* the value, by the name in settings.json */
const char *settings_text(int i);                      /* what was typed in, or the usual */
void settings_set_text(int i, const char *text);       /* "": back to the usual */
int  settings_car(void);                               /* the last one chosen for a game that was joined */
void settings_set_car(int car);
const char *settings_disc(void);                       /* "" if none */
void settings_set_disc(const char *cue);
SDL_Scancode settings_key(int i);
void settings_set_key(int i, SDL_Scancode k);
void settings_reset_keys(void);
int  settings_args(char **out, int max);               /* as command line options; the strings are never freed */
