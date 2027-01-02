/* Hooks the runtime offers to the mod loader. */
#pragma once
#include "recomp.h"
#include "../sdk/rs2_mod.h"
/* mods.c */
bool mods_option(const char *spec);                    /* "mod.option=value" from the command line */
void mods_init(const char *dir);
u32  mods_address(const RecompImage *im, u32 addr);     /* where something is now that is at addr in the European front or game_a; 0: nowhere */

/* The list of installed mods, for the launcher. Changes are kept by mods_save. */
typedef struct { const char *id, *name, *version, *author, *about; char problem[256]; bool on; const struct Json *options; } ModInfo;
int  mods_list(const char *dir);                       /* reads the folder again; how many there are */
void mods_info(int i, ModInfo *out);
void mods_enable(int i, bool on);
bool mods_move(int i, int by);                         /* later mods win; false at either end */
double mods_get_option(int i, const char *id);
void mods_set_option(int i, const char *id, double v); /* v as mods_get_option gives it */
bool mods_save(const char *dir);

void mods_image_event(const RecompImage *im, bool loaded);
void mods_frame(void);
bool mods_disc_sector(int lba, u8 raw[2352]);          /* true: sector supplied by a mod */
/* A CD track replaced by a mod. rel and *next count sectors from the start of the
 * track, len is the original's length; the song ends when *next reaches it. */
bool mods_music_sector(int track, int rel, int len, u8 raw[2352], int *next);

/* modfiles.c: replacement files, texts and music */
void modfiles_archive(int entry, const char *path, const char *who);
void modfiles_text(const char *language, const char *id, const char *utf8, const char *who);
void modfiles_music(int track, const char *path, const char *who);
void modfiles_finish(void);                            /* once, after all of them: mods_init does it */
/* texts.c */
#define TEXTS_OWN "rs2-uncaged"
void texts_init(void);                                 /* before the mods */

/* gt20.c */
u8 *gt20_pack(const u8 *data, u32 size, u32 *stored, u32 *margin);

/* hooks.c */
void hooks_add(const RecompImage *im, u32 addr, Rs2Hook before, Rs2Hook after, Rs2Hook instead, void *user);
void hooks_skip(void);
void hooks_image(const RecompImage *im, bool loaded);
