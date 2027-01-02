/* Desktop host: SDL3 window, audio, gamepad and keyboard input, frame pacing. */
#include "host.h"
#include "online.h"
#include "render.h"
#include "settings.h"
#include <stdlib.h>

#if !defined(__APPLE__) && !defined(_WIN32)
#include "window_icon.h"
void window_icon(SDL_Window *w) {
    SDL_Surface *s = SDL_LoadBMP_IO(SDL_IOFromConstMem(window_icon_bmp, sizeof window_icon_bmp), true);
    if (s) SDL_SetWindowIcon(w, s);
    SDL_DestroySurface(s);
}
#else
void window_icon(SDL_Window *w) { (void)w; }            /* macOS takes it from the app, Windows from the program file */
#endif

static SDL_Window *win;
static SDL_AudioStream *aud;
static SDL_Gamepad *pads[2];
static bool turbo, muted;
static u64 next_ns;
static u64 max_frames, fast_until;                      /* --frames / --fast-until, for tests */
static struct { u64 n, late, sum, worst, worst_at, last, render, starved; } pace;

static SDL_Scancode keys[N_PAD_KEYS]; static float volume = 1;
static const struct { SDL_GamepadButton g; u16 b; } gpb[] = {
    {SDL_GAMEPAD_BUTTON_DPAD_UP, 0x10}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x20}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x40}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x80},
    {SDL_GAMEPAD_BUTTON_SOUTH, 0x4000}, {SDL_GAMEPAD_BUTTON_EAST, 0x2000}, {SDL_GAMEPAD_BUTTON_WEST, 0x8000}, {SDL_GAMEPAD_BUTTON_NORTH, 0x1000},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x400}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x800}, {SDL_GAMEPAD_BUTTON_START, 8}, {SDL_GAMEPAD_BUTTON_BACK, 1},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, 2}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 4}};

static void update_pad(int i) {
    PadState *p = &g_pad[i];
    u16 b = 0;
    p->lx = p->ly = p->rx = p->ry = 0x80;
    if (i == 0) {
        const bool *ks = SDL_GetKeyboardState(NULL);
        for (int k = 0; k < N_PAD_KEYS; k++) if (ks[keys[k]]) b |= pad_keys[k].bit;
    }
    if (pads[i]) {
        for (size_t k = 0; k < SDL_arraysize(gpb); k++) if (SDL_GetGamepadButton(pads[i], gpb[k].g)) b |= gpb[k].b;
        if (SDL_GetGamepadAxis(pads[i], SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 8000) b |= 0x100;
        if (SDL_GetGamepadAxis(pads[i], SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8000) b |= 0x200;
        p->lx = (u8)((SDL_GetGamepadAxis(pads[i], SDL_GAMEPAD_AXIS_LEFTX) + 32768) >> 8);
        p->ly = (u8)((SDL_GetGamepadAxis(pads[i], SDL_GAMEPAD_AXIS_LEFTY) + 32768) >> 8);
        p->rx = (u8)((SDL_GetGamepadAxis(pads[i], SDL_GAMEPAD_AXIS_RIGHTX) + 32768) >> 8);
        p->ry = (u8)((SDL_GetGamepadAxis(pads[i], SDL_GAMEPAD_AXIS_RIGHTY) + 32768) >> 8);
        SDL_RumbleGamepad(pads[i], (Uint16)(p->rumble_big * 257), (Uint16)(p->rumble_small * 257), 100);
    }
    b |= script_buttons(i);
    p->analog = pads[i] != NULL;
    p->connected = pads[i] || script_has_pad(i);
    p->buttons = b;
}
static void screenshot(const char *dir, u64 frame) {
    static u32 *px;
    int w, h; char path[1200];
    render_size(&w, &h);
    px = realloc(px, (size_t)w * (size_t)h * 4);
    if (!px || !render_read(px, &w, &h)) return;
    snprintf(path, sizeof path, "%s/rs2-%06llu.png", dir, (unsigned long long)frame);
    write_png(path, px, w, h);
}
static void events(void) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) switch (e.type) {
    case SDL_EVENT_QUIT: g_quit = true; break;
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN: SDL_HideCursor(); break;
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN: SDL_ShowCursor(); break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: render_resize(e.window.data1, e.window.data2); break;
    case SDL_EVENT_GAMEPAD_ADDED:
        for (int i = 0; i < 2; i++) if (!pads[i]) { pads[i] = SDL_OpenGamepad(e.gdevice.which); break; }
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        for (int i = 0; i < 2; i++) if (pads[i] && SDL_GetGamepadID(pads[i]) == e.gdevice.which) { SDL_CloseGamepad(pads[i]); pads[i] = NULL; }
        break;
    case SDL_EVENT_KEY_DOWN:
        if (e.key.repeat) break;
        if (e.key.scancode == SDL_SCANCODE_F11 || (e.key.scancode == SDL_SCANCODE_RETURN && e.key.mod & SDL_KMOD_ALT)) SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN));
        else if (e.key.scancode == SDL_SCANCODE_TAB) { if (online_wanted()) online_list(true); else turbo = true; }      /* nobody can be faster than the others */
        else if (e.key.scancode == SDL_SCANCODE_F12) screenshot(data_path(""), g_frame);
        else if (e.key.scancode == SDL_SCANCODE_M) muted = !muted;
        break;
    case SDL_EVENT_KEY_UP: if (e.key.scancode == SDL_SCANCODE_TAB) { turbo = false; online_list(false); } break;
    }
}
static u64 refresh_ns(void) {
    const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win));
    float hz = m && m->refresh_rate > 10 ? m->refresh_rate : 60;
    return (u64)(1e9f / hz);
}
static void note_picture(u64 now, u64 expect) {
    if (pace.last) {
        u64 d = now - pace.last;
        pace.n++; pace.sum += d;
        if (d > pace.worst) { pace.worst = d; pace.worst_at = g_frame; }
        if (d > expect * 3 / 2) pace.late++;
        if (aud && !muted && SDL_GetAudioStreamQueued(aud) == 0) pace.starved++;
    }
    pace.last = now;
}
/* Shows the game at the display's own rate. Each displayed picture stands for a
 * moment of game time; that moment advances by one refresh at a time and is only
 * nudged towards the clock, so scheduling noise never becomes visible judder.
 *
 * Working out a vblank can take the game longer than a refresh. So the pictures up to one
 * vblank are shown while the game is already at work on the next: poll() is called all
 * through that work and shows what is due. What is left when the work is done, the next
 * vblank() waits for. The player's buttons are read as late as if the work took no time.
 *
 * The display takes pictures in turn, and about three can wait for it, each for one refresh longer than the one before.
 * So many do wait if they come a little early, as they once did: the display then sets the pace, but the player sees
 * everything three refreshes late. With g_render.prompt they come a tiny bit late instead, and hardly any wait. Once in
 * thousands of pictures one is then seen twice, and has the next wait for a refresh, which is enough for a long time.
 * If more wait all the same, because the display is slower than it says, then pictures come later for a while. Each
 * still stands for the moment it is made at, so nothing of this can be seen. */
static struct { bool on; u64 start, end, period, step; double from; } span;     /* the vblank being shown; from: its first moment, as render_frame counts */
static u64 at, prev;                                    /* moment the next picture stands for; when the last one was shown, or was due */
enum { WAITED = 500000, FEWER = 32 };                   /* ns that mean that pictures are waiting; with so many pictures later by 1/16, two fewer wait */
static int fewer;                                       /* pictures that still have to come later */
static bool prompt(void) { return g_render.vsync && g_render.prompt; }
static u64 spacing(u64 step) { return !prompt() ? step * 15 / 16 : fewer > 0 ? step * 17 / 16 : step + step / 2000; }
static void show(bool all) {
    if (!span.on) return;
    u64 now = SDL_GetTicksNS();
    if (!at || at + 100000000 < now || at > now + 100000000) at = now > span.start ? now : span.start;
    /* Without a limit, the game's work still needs some time. */
    const u64 apart = g_render.vsync ? spacing(span.step) : g_render.max_fps > 0 ? (u64)(1e9 / g_render.max_fps) : all ? 0 : 2000000;
    while (at < span.end && !g_quit) {
        const u64 due = prev + apart;
        if (now < due) {
            if (!all) return;
            if (!g_render.vsync && due >= span.end) break;
            online_sleep(due - now);
        }
        const u64 t0 = SDL_GetTicksNS();
        if (!g_render.vsync) at = t0;
        if (at >= span.end) break;
        if (!render_frame(span.from + (at > span.start ? (double)(at - span.start) / (double)span.period : 0), all ? RENDER_SHOW : RENDER_IF_READY)) { fewer = FEWER; return; }
        now = SDL_GetTicksNS();
        if (render_waited() > WAITED) fewer = FEWER; else if (fewer) fewer--;
        pace.render += now - t0;
        note_picture(now, g_render.vsync ? span.step : 1000000000);
        if (g_render.vsync) {
            prev = prompt() && t0 < due + span.step ? due : now;
            const u64 to = prompt() ? prev + apart : now;            /* when the next one will be made. It can stand for that very moment, but once stood for one a refresh before */
            at += span.step;
            s64 err = (s64)(to - at);
            at = err > (s64)span.step || err < -(s64)span.step ? to : (u64)((s64)at + err / 16);
        } else prev = now < due + apart / 2 ? due : now; /* a limit is kept on average: being a little late does not add up */
    }
    now = SDL_GetTicksNS();
    if (all && !g_render.vsync && now < span.end) online_sleep(span.end - now);
}

/* A PS1 reads its disc at 300 KB a second, and the game's loading screens are there for that long. All of
 * it happens on the game's own clock, so the game cannot tell how fast that clock runs: with a loading screen
 * or nothing at all to see, and nothing to hear, it runs as fast as this computer can. The loading screen
 * fades in meanwhile. Only for it to fade out does the game have to wait. */
enum { FADE = 250000000 };                              /* ns */
static struct { bool on; u64 since; } screen;           /* a loading screen that fades; when it came */
static bool hurry, silent = true;
static float faded_in(u64 now) { return SDL_min(1.f, (float)(now - screen.since) / FADE); }
static void show_hurried(void) {                        /* whatever there is, at the display's rate, but without holding up the game: */
    static u64 took;                                    /* never waiting for the display, and drawing for a quarter of the time at most */
    const u64 now = SDL_GetTicksNS();
    if (now - prev < SDL_max(spacing(span.step), took * 4)) return;
    render_dark(screen.on ? 1 - faded_in(now) : 0);
    if (!render_frame((double)g_frame, RENDER_IF_READY)) return;
    prev = now; took = SDL_GetTicksNS() - now;
}
static void fade_out(void) {
    const u64 from = SDL_max(SDL_GetTicksNS(), screen.since + FADE), step = refresh_ns();       /* it has to be all there first */
    for (u64 now; (now = SDL_GetTicksNS()) < from + FADE && !g_quit; ) {
        render_dark(now < from ? 1 - faded_in(now) : (float)(now - from) / FADE);
        render_frame((double)(g_frame - 1), RENDER_SHOW);
        events();
        const u64 due = now + spacing(step), t = SDL_GetTicksNS();
        if (t < due) online_sleep(due - t);
    }
    render_dark(1); render_frame((double)(g_frame - 1), RENDER_SHOW);
    render_dark(0); screen.on = false; next_ns = 0; pace.last = 0;
}
static void poll(void) { if (hurry) show_hurried(); else show(false); }
static void vblank(void) {
    static bool shot;
    u64 now = SDL_GetTicksNS();
    if (span.on) show(true);
    else if (now < next_ns) online_sleep(next_ns - now);
    span.on = false;
    if (shot) screenshot(script_shot_dir(), g_frame - 1);
    const bool fast = turbo || g_frame < fast_until || online_hurry(), loading = gpu_loading();
    if (screen.on && !loading && !fast) fade_out();      /* before gpu_commit: the renderer still has it */
    if (!loading || fast) { screen.on = false; render_dark(0); }
    else if (!screen.on) { screen.on = true; screen.since = SDL_GetTicksNS(); }
    hurry = !fast && silent && (loading || gs.disp_off);
    gpu_commit();
    render_vblank();
    events();
    update_pad(0); update_pad(1);
    const u64 period = online_trim(vblank_ns());
    shot = script_shot();
    now = SDL_GetTicksNS();
    if (max_frames && g_frame >= max_frames) g_quit = true;
    if (fast) {
        if (g_frame % 8 == 0 || shot) render_frame((double)g_frame, g_frame % 64 == 0 ? RENDER_SHOW : RENDER_ONLY);
        next_ns = 0; pace.last = 0;
        return;
    }
    if (hurry) {
        span.step = refresh_ns();
        if (shot) render_frame((double)g_frame, RENDER_ONLY); else show_hurried();
        next_ns = 0; pace.last = 0;
        return;
    }
    render_dark(screen.on ? 1 - faded_in(now) : 0);
    if (now > next_ns + 200000000 || !next_ns) next_ns = now;
    if (g_render.smooth) {
        span.on = true; span.start = next_ns; span.end = next_ns + period; span.period = period; span.step = refresh_ns(); span.from = (double)(g_frame - 1);
        show(false);
    } else {
        static bool full; static int y;                  /* pictures are waiting; which one was last shown */
        const int seen = gpu_display(&gs).y;
        if (full && prompt() && seen == y) full = false; /* the same again: leaving it out is not seen, and the next ones wait for less long */
        else {
            render_frame((double)g_frame, RENDER_SHOW);
            full = render_waited() > WAITED;
            pace.render += SDL_GetTicksNS() - now;
            note_picture(SDL_GetTicksNS(), period);
        }
        y = seen;
    }
    next_ns += period;
}
void window_pictures(u64 *shown, u64 *late) { *shown = pace.n; *late = pace.late; }
void window_report(void) {
    if (!pace.n) return;
    double n = (double)pace.n; int w, h;
    render_size(&w, &h);
    printf("picture: %dx%d\n", w, h);
    printf("window: %dx%d, %llu pictures at %.2f per second (display %.2f Hz), worst gap %.1f ms at frame %llu, late %llu, audio empty %llu\n",
           g_render.width, g_render.height, (unsigned long long)pace.n, 1e9 * n / (double)pace.sum, 1e9 / (double)refresh_ns(),
           (double)pace.worst / 1e6, (unsigned long long)pace.worst_at, (unsigned long long)pace.late, (unsigned long long)pace.starved);
}
static void audio(const s16 *s, int n) {
    silent = true;
    for (int i = 0; i < n * 2; i++) silent &= !s[i];
    if (!aud || turbo || muted || g_frame < fast_until || (hurry && silent)) return;
    static const s16 quiet[2 * 44100 / 20];              /* 50 ms cushion whenever the queue has run dry */
    int queued = SDL_GetAudioStreamQueued(aud);
    if (queued == 0) SDL_PutAudioStreamData(aud, quiet, sizeof quiet);
    if (queued < 44100 * 4 / 5) SDL_PutAudioStreamData(aud, s, n * 4);
}
static const HostApi api = {vblank, audio, poll};

void render_parse_args(int argc, char **argv) {
    for (int i = 1; i + 1 < argc; i++) {
        const char *v = argv[i + 1]; float a, b;
        if (!strcmp(argv[i], "--size")) sscanf(v, "%dx%d", &g_render.width, &g_render.height);
        else if (!strcmp(argv[i], "--aspect")) g_render.aspect = sscanf(v, "%f:%f", &a, &b) == 2 && b > 0 ? a / b : 0;
        else if (!strcmp(argv[i], "--resolution")) { const char *x = strchr(v, 'x'); const int n = atoi(x ? x + 1 : v); g_render.lines = n > 0 ? SDL_clamp(n, 240, 4320) : 0; }      /* 900, 900p or 1600x900 */
        else if (!strcmp(argv[i], "--msaa")) g_render.msaa = atoi(v);
        else if (!strcmp(argv[i], "--filter")) g_render.filter = !strcmp(v, "nearest") ? 0 : !strcmp(v, "bilinear") ? 1 : 2;
        else if (!strcmp(argv[i], "--precise")) g_render.precise = strcmp(v, "off") != 0;
        else if (!strcmp(argv[i], "--smooth")) g_render.smooth = strcmp(v, "off") != 0;
        else if (!strcmp(argv[i], "--max-fps")) g_render.max_fps = atoi(v);
        else if (!strcmp(argv[i], "--stats")) g_render.stats = strcmp(v, "off") != 0;
        else if (!strcmp(argv[i], "--chip")) g_render.low_power = !strcmp(v, "saving");
        else if (!strcmp(argv[i], "--vsync")) g_render.vsync = strcmp(v, "off") != 0;
        else if (!strcmp(argv[i], "--lag")) g_render.prompt = strcmp(v, "original") != 0;
    }
}
const char *find_vulkan(void) {
#ifdef __APPLE__
    /* The app has its own driver; otherwise Homebrew's, which macOS apps do not look for. */
    static char own[1200];
    static const char *const p[] = {own, "/opt/homebrew/lib/libvulkan.1.dylib", "/usr/local/lib/libvulkan.1.dylib", "/opt/homebrew/lib/libMoltenVK.dylib"};
    char *sl;
    if (program_path(own, sizeof own - 40) && (sl = strrchr(own, '/'))) strcpy(sl, "/../Frameworks/libMoltenVK.dylib");
    for (size_t i = 0; i < SDL_arraysize(p); i++) if (*p[i] && SDL_GetPathInfo(p[i], NULL)) return p[i];
#endif
    return NULL;
}
const HostApi *window_init(int argc, char **argv) {
    bool full = false;
    g_render.width = 1280; g_render.height = 720;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--fullscreen")) full = true;
        else if (!strcmp(argv[i], "--mute")) muted = true;
        else if (i + 1 < argc && !strcmp(argv[i], "--frames")) max_frames = strtoull(argv[i + 1], NULL, 10);
        else if (i + 1 < argc && !strcmp(argv[i], "--fast-until")) fast_until = strtoull(argv[i + 1], NULL, 10);
    }
    for (int k = 0; k < N_PAD_KEYS; k++) keys[k] = pad_keys[k].def;
    for (int i = 1; i + 1 < argc; i++) {
        if (!strcmp(argv[i], "--volume")) volume = (float)SDL_clamp(atoi(argv[i + 1]), 0, 100) / 100;
        else if (!strcmp(argv[i], "--key")) {
            const char *eq = strchr(argv[i + 1], '='); bool ok = false;
            for (int k = 0; eq && k < N_PAD_KEYS; k++) if (strlen(pad_keys[k].id) == (size_t)(eq - argv[i + 1]) && !strncmp(pad_keys[k].id, argv[i + 1], strlen(pad_keys[k].id))) { SDL_Scancode c = SDL_GetScancodeFromName(eq + 1); if (c) { keys[k] = c; ok = true; } }
            if (!ok) fprintf(stderr, "--key %s: use a button (cross, l1, start...) and a key name (Space, A...)\n", argv[i + 1]);
        }
    }
    script_parse_args(argc, argv);
    render_parse_args(argc, argv);
    if (find_vulkan()) SDL_SetHint(SDL_HINT_VULKAN_LIBRARY, find_vulkan());
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return NULL; }
    win = SDL_CreateWindow("Rollcage Stage II", g_render.width, g_render.height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (full ? SDL_WINDOW_FULLSCREEN : 0));
    if (!win) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return NULL; }
    window_icon(win);
    if (full) SDL_HideCursor();
    SDL_GetWindowSizeInPixels(win, &g_render.width, &g_render.height);
    if (!render_init(win)) return NULL;
    SDL_AudioSpec sp = {SDL_AUDIO_S16, 2, 44100};
    aud = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &sp, NULL, NULL);
    if (aud) { SDL_SetAudioStreamGain(aud, volume); SDL_ResumeAudioStreamDevice(aud); }
    return &api;
}
void window_quit(void) { render_quit(); SDL_Quit(); }
