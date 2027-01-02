/* Internal interfaces of the runtime (hardware model + BIOS services). */
#pragma once
#include "recomp.h"
#include <stdio.h>

#define CPU_HZ 33868800u

extern Cpu g_cpu;
extern bool g_verbose;
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rs_fatal(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));

/* interpreter / dispatch */
void rs_interp(Cpu *c);
void rs_note_interp(u32 pc);
void rs_play(Cpu *c);                          /* play.c: the same for a whole image, much faster */
void play_load(const RecompImage *im);
void play_unload(const RecompImage *im);
void rs_run(Cpu *c);                           /* dispatch until g_quit */
extern bool g_quit;
extern u32 g_stop_pc;                          /* where the guest was when it was told to stop */
extern u64 g_interp_entries;

/* images */
bool images_find_disc(char *why, size_t n);    /* which version is in the drive; false: none that this program knows */
const RecompDisc *images_disc(void);
void images_init(void);
void images_refresh(void);                     /* re-check which images are resident */
const RecompImage *image_find(const char *name);
bool image_resident(const RecompImage *im);
bool images_is_entry(u32 pc);
void images_modified(const RecompImage *im, u32 lo, u32 hi);
u32  guest_call(Cpu *c, u32 fn, u32 a0, u32 a1, u32 a2, u32 a3); /* run a guest function to completion */

/* time and events */
enum { EV_VBLANK, EV_CD, EV_CD_SECTOR, EV_SIO, EV_SPU, EV_TIMER, EV_DMA, EV_COUNT };
#define EV_NEVER UINT64_MAX
u64  rs_now(void);
extern int g_cpu_speed;                       /* CPU cycles per clock tick in a race; the menus always run at 1 */
extern bool g_in_menus;
void rs_cpu_extra(int n);

/* view.c */
bool view_option(const char *name);
extern u8 *g_ext;                             /* the memory at EXT_BASE, if there is any */
void view_init(void);

/* cars.c */
void cars_init(void);
void sky_init(void);

/* wipe.c */
void wipe_init(void);
/* quit.c */
void quit_init(void);                         /* "Quit Game" in the main menu */

extern bool g_ntsc_speed;
u64  vblank_ns(void);                          /* length of a video frame */
void ev_at(int ev, u64 when);
void ev_in(int ev, u64 cycles);
void rs_poke(void);                            /* force an event check at the next poll */
extern u64 g_frame;                            /* vblanks since reset */

extern u64 g_trace_from, g_trace_to; extern int g_trace_depth;
void trace_frame(void);
void trace_flip(int x, int y);
extern bool g_profile; extern u64 g_profile_from;
void profile_report(void);

/* interrupts */
enum { IRQ_VBLANK, IRQ_GPU, IRQ_CD, IRQ_DMA, IRQ_TMR0, IRQ_TMR1, IRQ_TMR2, IRQ_SIO0, IRQ_SIO1, IRQ_SPU };
extern u32 g_istat, g_imask;
void irq_raise(int n);
void hw_reset(void);

/* bios */
void bios_init(void);
void bios_exception(Cpu *c);
void card_open_images(const char *path0, const char *path1);

/* gpu */
extern u16 g_vram[512][1024];                 /* call gpu_sync() before looking at it */
void gpu_sync(void);                           /* wait until every command so far has been carried out */
void gpu_commit(void);                         /* once per vblank: hand the commands since the last one to the hardware renderer */
void gpu_reset(void);
void gpu_gp0(u32 w);
void gpu_gp1(u32 w);
u32  gpu_read(void);
u32  gpu_stat(void);
void gpu_dma(u32 madr, u32 bcr, u32 chcr);
void gpu_vblank(void);
bool gpu_is_pal(void);
bool gpu_loading(void);                        /* a loading screen is on display */
typedef struct { int x, y, w, h; bool enabled, rgb24, interlace; } GpuDisplay;
void gpu_screenshot(u32 *argb, int *w, int *h); /* buffer >= 1024*512 */
/* vertex provenance (prov.c) */
#define PROV_RECS 262144u
#define PROV_GROUPS 16384u
typedef struct { u32 id, sxy, key, grp, stroke, spot, obj, from; s16 v[3]; bool clamped; } ProvRec;   /* stroke to from are for shapes that the game makes up in the scratchpad: see prov.c; clamped: closer than the GTE can project */
typedef struct { u32 id; float r[9], t[3], h, ox, oy; } ProvGroup;     /* view = r * v + t */
extern bool g_prov_dirty;
void prov_vertex(Cpu *c, const s32 v[3], u32 src, bool alone);                /* alone: not one of three at once, as in most models */
const ProvRec *prov_rec(u32 id);
const ProvGroup *prov_group(u32 id);
u32 prov_key(s32 x, s32 y, s32 z);                                            /* key of a vertex that is not model data */
u32 prov_latest(void);
extern bool g_exact_cull;                                                     /* the picture is drawn from the true corners */
s32 prov_facing(const Cpu *c, s32 area);
bool prov_check(int step);                                                    /* only with RS2_CHECK_NATIVE */

/* gte.c: projecting many vertices with the same matrix (track.c). It gives the same result as RTPS, but leaves the other registers alone. */
typedef struct { s64 t[3], ox, oy; s32 m[9]; u32 h; } GteLens;
bool gte_lens(const Cpu *c, GteLens *l);                                      /* false: numbers so large that only gte_op gets them right */
u32  gte_corner(Cpu *c, const GteLens *l, const u8 *v, u32 src, u32 *z);      /* x and y as in SXY2; the vertex is at src for the guest and at v for us */

/* spu */
void spu_reset(void);
u32  spu_rd16(u32 a);
void spu_wr16(u32 a, u32 v);
void spu_dma(u32 madr, u32 words, bool to_ram);
void spu_run_event(void);
void spu_cd_push(s16 l, s16 r);                /* 44.1 kHz CD audio input */
void host_audio(const s16 *stereo, int frames);

/* cd */
bool disc_open(const char *cue);              /* closes the one that was open */
const char *disc_error(void);                  /* why disc_open failed */
bool disc_read_raw(int lba, u8 out[2352]);
int  disc_track_count(void);
int  disc_track_of(int lba);
int  disc_track_start(int track);              /* 0 = lead-out */
int  disc_track_end(int track);                /* where the next track's lead-in begins */
bool disc_is_audio(int lba);
bool disc_find(const char *name, int *lba, u32 *size);
bool disc_read_data(int lba, void *out, u32 size);
void cd_reset(void);
u32  cd_rd8(u32 a);
void cd_wr8(u32 a, u32 v);
void cd_dma(u32 madr, u32 words);
void cd_event(void);
void cd_sector_event(void);

/* sio0 */
void sio_reset(void);
u32  sio_rd(u32 a);
void sio_wr(u32 a, u32 v);
void sio_event(void);
typedef struct { u16 buttons; u8 lx, ly, rx, ry; bool connected, analog; u8 rumble_small, rumble_big; } PadState;
extern PadState g_pad[2];                      /* buttons: 1 = pressed */

/* mdec */
void mdec_reset(void);
void mdec_wr(u32 a, u32 v);
u32  mdec_rd(u32 a);
size_t mdec_available(void);
void mdec_dma_in(u32 madr, u32 words);
void mdec_dma_out(u32 madr, u32 words);

/* host */
typedef struct HostApi { void (*vblank)(void); void (*audio)(const s16 *s, int frames); void (*poll)(void); } HostApi;
void host_vblank(void);                        /* present, pace, poll input */
void host_poll(void);                          /* called many times in between, whenever the game's code can be interrupted */
