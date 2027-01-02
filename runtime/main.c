/* rs2: Rollcage Stage II on today's computers. */
#include "host.h"
#include "mods.h"
#include "online.h"
#include "settings.h"
#include <stdlib.h>
#include <time.h>

static const HostApi *host;
void host_vblank(void) { mods_frame(); trace_frame(); host->vblank(); online_vblank(); }
void host_poll(void) { online_poll(); if (host->poll) host->poll(); }
void host_audio(const s16 *s, int n) { host->audio(s, n); }

/* The game plays all its videos with one function, by number: the first three are the two logos and the film
 * before the menus, the others are won. */
enum { PLAY_VIDEO = 0x8019FEA4, INTRO_VIDEOS = 3 };
static void skip_intro(Rs2Regs *c, void *user) { (void)user; if (c->r[RS2_A0] < INTRO_VIDEOS) hooks_skip(); }

static void usage(void) {
    puts("usage: rs2                          open the launcher\n"
         "       rs2 --play [options]         play with the launcher's settings\n"
         "       rs2 --disc <game.cue> [options]\n"
         "  --data DIR         folder for settings, mods, saved games and pictures\n"
         "  --mods DIR         mod folder (default: mods in the data folder)\n"
         "  --no-mods          play without mods\n"
         "  --mod-option M.O=V set option O of mod M\n"
         "  --card FILE        saved games, as an image of a memory card (default: rs2.mcd in the data folder)\n"
         "  --speed ntsc|pal   speed of the European disc: ntsc keeps the race clock true (default), pal is slower, as on the console\n"
         "  --cpu 1..8         speed of the emulated processor (default 2; 1 = PS1, may slow down)\n"
         "  --skip-intro on|off  start without the three videos before the menus (default on)\n"
         "  --verbose          log runtime and game debug output\n"
         "  --fullscreen       start in fullscreen (F11 toggles)\n"
         "  --size WxH         window size (default 1280x720)\n"
         "  --resolution N|screen   in fullscreen, draw N lines, such as 900, and scale the picture to the screen (default screen: as many as it has)\n"
         "  --aspect W:H|auto  picture shape (default auto: fill the window)\n"
         "  --chip fast|saving which graphics chip to use, on a computer with two (default fast)\n"
         "  --msaa 1|2|4|8     anti-aliasing (default 4)\n"
         "  --filter nearest|bilinear|sharp   texture filter (default sharp)\n"
         "  --precise on|off   sub-pixel vertices, perspective-correct textures (default on)\n"
         "  --distance original|far|full   how much of the track is drawn, and in what detail (default original)\n"
         "  --vsync on|off     (default on)\n"
         "  --lag short|original   how long pictures may wait for the display with --vsync on: short shows sooner what you press,\n"
         "                     original is as in earlier versions (default short)\n"
         "  --smooth on|off    draw in-between frames at the display's rate (default on)\n"
         "  --max-fps N        frame cap with --vsync off (default none)\n"
         "  --volume 0..100    (default 100)\n"
         "  --mute             no sound\n"
         "  --key BUTTON=KEY   keyboard control, such as cross=Space\n"
         "  --host             play with others: they join this computer\n"
         "  --join ADDRESS     play in the game that is hosted at ADDRESS, a name or number, with :PORT if it is not the usual one\n"
         "  --port N           the port for --host and --join (default 25022)\n"
         "  --password WORD    with --host: the others need it to join; with --join: the host's\n"
         "  --name NAME        your name for the others\n"
         "  --car 0..59        the car you start with when you join\n"
         "  --names on|off     names above the other players' cars (default on)\n"
         "  --delay N          steps between the controller and the car in a shared race (default: as few as the connection allows)\n"
         "  --headless         no window\n"
         "testing: --frames N --fast-until N --input FILE --shot N --shot-every N --shot-dir DIR --subframes N --stats on --gpu --wav FILE\n         --online-robot on --online-log FILE --online-steps N --online-players N\n");
}
static void boot(void) {
    int lba; u32 size, h[16];
    static u8 exe[0x200000];
    if (!disc_find(images_disc()->exe, &lba, &size)) rs_fatal("cannot find the boot executable");
    if (size > sizeof exe || size < 0x800 || !disc_read_data(lba, exe, size) || memcmp(exe, "PS-X EXE", 8)) rs_fatal("cannot read the boot executable");
    memcpy(h, exe + 0x10, sizeof h);                     /* pc, gp, text address, text size, ... */
    if (h[3] > size - 0x800) h[3] = size - 0x800;
    if ((h[2] & 0x1FFFFF) + h[3] > RAM_SIZE) rs_fatal("bad executable header");
    memcpy(g_ram + (h[2] & 0x1FFFFF), exe + 0x800, h[3]);
    g_cpu.pc = h[0]; g_cpu.r[28] = h[1];
    g_cpu.r[29] = g_cpu.r[30] = 0x801FFF00u;             /* STACK= in SYSTEM.CNF */
    g_cpu.r[4] = 1;
    images_refresh();
}
int main(int argc, char **argv) {
    const char *data = NULL;
    bool play = false, launcher = argc == 1;
    console_init();
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) { data = argv[i + 1]; launcher |= argc == 3; }
        else if (!strcmp(argv[i], "--play")) play = true;
        else if (!strcmp(argv[i], "--ui-script")) launcher = true;
        else if (!strcmp(argv[i], "--help")) { usage(); return 0; }
    }
    data_init(data);
    SDL_SetHint(SDL_HINT_APP_ID, "rs2-uncaged");         /* how a Linux desktop finds rs2-uncaged.desktop and its icon */
    if (launcher) return launcher_main(argc, argv);
    if (play) {                                          /* the saved settings, then whatever else was given */
        static char *all[512]; int n = 1;
        settings_load();
        all[0] = argv[0];
        n += settings_args(all + 1, 256);
        for (int i = 1; i < argc && n < 511; i++) all[n++] = argv[i];
        argc = n; argv = all;
    }
    const char *disc = getenv("RS2_DISC"), *mods = data_path("mods"), *card = data_path("rs2.mcd");
    bool headless = false; int cpu = 0, ntsc = -1, skip = -1;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--disc") && v) disc = v;
        else if (!strcmp(argv[i], "--mods") && v) mods = v;
        else if (!strcmp(argv[i], "--no-mods")) mods = NULL;
        else if (!strcmp(argv[i], "--mod-option") && v) { if (!mods_option(v)) { fprintf(stderr, "--mod-option takes MOD.OPTION=VALUE\n"); return 2; } }
        else if (!strcmp(argv[i], "--card") && v) card = v;
        else if (!strcmp(argv[i], "--cpu") && v) cpu = atoi(v);
        else if (!strcmp(argv[i], "--distance") && v) { if (!view_option(v)) { fprintf(stderr, "--distance must be original, far or full\n"); return 2; } }
        else if (!strcmp(argv[i], "--speed") && v) {
            if (strcmp(v, "pal") && strcmp(v, "ntsc")) { fprintf(stderr, "--speed must be pal or ntsc\n"); return 2; }
            ntsc = !strcmp(v, "ntsc");
        }
        else if (!strcmp(argv[i], "--skip-intro") && v) {
            if (strcmp(v, "on") && strcmp(v, "off")) { fprintf(stderr, "--skip-intro must be on or off\n"); return 2; }
            skip = !strcmp(v, "on");
        }
        else if (!strcmp(argv[i], "--verbose")) g_verbose = true;
        else if (!strcmp(argv[i], "--headless")) headless = true;
        else online_option(argv[i], v);
    }
    g_cpu_speed = cpu >= 1 && cpu <= 8 ? cpu : headless ? 1 : 2;      /* tests run as on a PlayStation with this disc */
    g_ntsc_speed = ntsc < 0 ? !headless : ntsc;
    if (!disc) { usage(); return 2; }
    if (!disc_open(disc)) { fprintf(stderr, "%s\n", disc_error()); return 1; }
    char why[300];
    if (!images_find_disc(why, sizeof why)) { fprintf(stderr, "%s\n", why); return 1; }
    if (!headless) host = window_init(argc, argv);
    if (headless) host = headless_init(argc, argv);
    if (!host) return 1;
    images_init();
    hw_reset();
    bios_init();
    card_open_images(card, NULL);
    texts_init();
    if (mods) mods_init(mods); else modfiles_finish();
    view_init();
    cars_init();
    sky_init();
    wipe_init();
    quit_init();
    const RecompImage *front = image_find("front");
    if (skip < 0 ? !headless : skip) hooks_add(front, mods_address(front, PLAY_VIDEO), skip_intro, NULL, NULL, NULL);
    if (!online_init()) return 3;
    boot();
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    rs_run(&g_cpu);
    clock_gettime(CLOCK_MONOTONIC, &b);
    online_report();
    if (play && online_car() >= 0) { settings_set_car(online_car()); settings_save(); }      /* for the next time */
    if (headless) headless_report((double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) * 1e-9);
    else { window_report(); window_quit(); }
    if (!online_failed()) return 0;
    fflush(stdout);
    fprintf(stderr, "%s\n", online_failed());            /* the last line: the launcher shows it */
    return 3;
}
