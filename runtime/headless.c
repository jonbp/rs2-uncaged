/* Windowless host for automated tests: scripted input, screenshots, WAV dump.
 *
 * Input script (--input FILE), one event per line:  <frame> <buttons|-> [hold]
 *   e.g.  "600 START 10"   presses Start at frame 600 for 10 frames
 *         "600 2:LEFT+CROSS"   the same for the second player, who then has a controller
 */
#include "host.h"
#include <stdlib.h>
#ifdef RS2_WINDOW
#include "render.h"
void render_parse_args(int argc, char **argv);
const char *find_vulkan(void);
static bool use_gpu; static int subframes;
#endif

enum { MAX_PRESS = 4096 };
typedef struct { u64 frame; u32 hold; u16 btn; u8 pad; } Press;
static Press press[MAX_PRESS]; static int n_press; static bool two_pads;
static u64 last_frame = 600;
static struct { u64 frame; } shots[256]; static int n_shots;
static u64 shot_every; static const char *shot_dir = ".";
static bool dump_vram; static FILE *wav; static u32 wav_bytes;
static double audio_energy; static u64 audio_n;

static const struct { const char *n; u16 b; } names[] = {
    {"SELECT", 1}, {"L3", 2}, {"R3", 4}, {"START", 8}, {"UP", 0x10}, {"RIGHT", 0x20}, {"DOWN", 0x40}, {"LEFT", 0x80},
    {"L2", 0x100}, {"R2", 0x200}, {"L1", 0x400}, {"R1", 0x800}, {"TRIANGLE", 0x1000}, {"CIRCLE", 0x2000}, {"CROSS", 0x4000}, {"SQUARE", 0x8000}};

u16 pad_button_by_name(const char *s) {
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (!strcmp(names[i].n, s)) return names[i].b;
    return 0;
}
static void load_script(const char *path) {
    FILE *f = fopen(path, "r");
    char line[256];
    if (!f) rs_fatal("cannot open %s", path);
    while (fgets(line, sizeof line, f) && n_press < MAX_PRESS) {
        char b[128]; unsigned long long fr; unsigned hold = 4;
        if (line[0] == '#' || sscanf(line, "%llu %127s %u", &fr, b, &hold) < 2) continue;
        u16 m = 0; u8 pad = !strncmp(b, "2:", 2);
        for (char *t = strtok(b + pad * 2, "+"); t; t = strtok(NULL, "+")) m |= pad_button_by_name(t);
        press[n_press++] = (Press){fr, hold, m, pad}; two_pads |= pad;
    }
    fclose(f);
}
void write_png(const char *path, const u32 *argb, int w, int h) {           /* stored (uncompressed) deflate */
    static u32 crct[256];
    if (!crct[1]) for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1; crct[i] = c; }
    size_t row = (size_t)w * 3 + 1, raw = row * (size_t)h, cap = raw + raw / 65535 * 5 + 64;
    u8 *z = malloc(cap), *line = malloc(raw);
    FILE *f = fopen(path, "wb");
    if (!z || !line || !f) { free(z); free(line); if (f) fclose(f); return; }
    for (int y = 0; y < h; y++) { u8 *o = line + row * (size_t)y; *o++ = 0; for (int x = 0; x < w; x++) { u32 c = argb[y * w + x]; *o++ = (u8)(c >> 16); *o++ = (u8)(c >> 8); *o++ = (u8)c; } }
    size_t n = 0; z[n++] = 0x78; z[n++] = 1;
    for (size_t p = 0; p < raw;) {
        size_t k = raw - p > 65535 ? 65535 : raw - p;
        z[n++] = p + k == raw; z[n++] = (u8)k; z[n++] = (u8)(k >> 8); z[n++] = (u8)~k; z[n++] = (u8)(~k >> 8);
        memcpy(z + n, line + p, k); n += k; p += k;
    }
    u32 a = 1, b = 0;
    for (size_t i = 0; i < raw; i++) { a = (a + line[i]) % 65521; b = (b + a) % 65521; }
    u32 ad = b << 16 | a;
    for (int i = 3; i >= 0; i--) z[n++] = (u8)(ad >> (8 * i));
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    struct { const char *t; const u8 *d; size_t n; } ch[3];
    u8 hd[13] = {(u8)(w >> 24), (u8)(w >> 16), (u8)(w >> 8), (u8)w, (u8)(h >> 24), (u8)(h >> 16), (u8)(h >> 8), (u8)h, 8, 2, 0, 0, 0};
    ch[0].t = "IHDR"; ch[0].d = hd; ch[0].n = 13; ch[1].t = "IDAT"; ch[1].d = z; ch[1].n = n; ch[2].t = "IEND"; ch[2].d = z; ch[2].n = 0;
    for (int i = 0; i < 3; i++) {
        u8 l[4] = {(u8)(ch[i].n >> 24), (u8)(ch[i].n >> 16), (u8)(ch[i].n >> 8), (u8)ch[i].n};
        u32 c = ~0u;
        for (int k = 0; k < 4; k++) c = crct[(c ^ (u8)ch[i].t[k]) & 255] ^ c >> 8;
        for (size_t k = 0; k < ch[i].n; k++) c = crct[(c ^ ch[i].d[k]) & 255] ^ c >> 8;
        c = ~c;
        u8 e[4] = {(u8)(c >> 24), (u8)(c >> 16), (u8)(c >> 8), (u8)c};
        fwrite(l, 1, 4, f); fwrite(ch[i].t, 1, 4, f); fwrite(ch[i].d, 1, ch[i].n, f); fwrite(e, 1, 4, f);
    }
    fclose(f); free(z); free(line);
}

/* Shared with the windowed host so it can be driven by the same scripts. */
bool script_has_pad(int pad) { return pad == 0 || two_pads; }
u16 script_buttons(int pad) {
    u16 b = 0;
    for (int i = 0; i < n_press; i++) if (press[i].pad == pad && g_frame >= press[i].frame && g_frame < press[i].frame + press[i].hold) b |= press[i].btn;
    return b;
}
bool script_shot(void) {
    bool shot = shot_every && g_frame % shot_every == 0;
    for (int i = 0; i < n_shots; i++) shot |= shots[i].frame == g_frame;
    return shot;
}
const char *script_shot_dir(void) { return shot_dir; }
static void vblank(void) {
    static u32 px[1024 * 512];
    for (int i = 0; i < 2; i++) g_pad[i].buttons = script_buttons(i);
    bool shot = script_shot();
    if (shot) {
        int w, h; char path[1200];
        gpu_screenshot(px, &w, &h);
#ifdef RS2_WINDOW
        if (use_gpu) {
            static u32 *big;
            for (int i = 1; i < subframes; i++) {        /* moments between vblanks */
                render_frame((double)(g_frame - 1) + (double)i / subframes, false);
                render_size(&w, &h);
                big = realloc(big, (size_t)w * (size_t)h * 4);
                snprintf(path, sizeof path, "%s/g%06llu.%d.png", shot_dir, (unsigned long long)g_frame - 1, i);
                if (big && render_read(big, &w, &h)) write_png(path, big, w, h);
            }
            render_frame((double)g_frame, false);
            render_size(&w, &h);
            big = realloc(big, (size_t)w * (size_t)h * 4);
            if (big && render_read(big, &w, &h)) {
                snprintf(path, sizeof path, "%s/g%06llu.png", shot_dir, (unsigned long long)g_frame);
                write_png(path, big, w, h);
            }
            gpu_screenshot(px, &w, &h);
        }
#endif
        snprintf(path, sizeof path, "%s/f%06llu.png", shot_dir, (unsigned long long)g_frame);
        write_png(path, px, w, h);
        GpuDisplay d = gpu_display();
        rs_log("shot %llu: display %d,%d %dx%d on=%d rgb24=%d\n", (unsigned long long)g_frame, d.x, d.y, d.w, d.h, d.enabled, d.rgb24);
        if (dump_vram) {
            for (int y = 0; y < 512; y++) for (int x = 0; x < 1024; x++) { u32 t = g_vram[y][x]; px[y * 1024 + x] = (t & 31) << 19 | (t >> 5 & 31) << 11 | (t >> 10 & 31) << 3; }
            snprintf(path, sizeof path, "%s/v%06llu.png", shot_dir, (unsigned long long)g_frame);
            write_png(path, px, 1024, 512);
        }
    }
#ifdef RS2_WINDOW
    if (use_gpu && !shot) render_frame((double)g_frame, false);
#endif
    if (g_frame >= last_frame) g_quit = true;
}
static void audio(const s16 *s, int n) {
    for (int i = 0; i < n * 2; i++) audio_energy += (double)s[i] * s[i];
    audio_n += (u64)n * 2;
    if (wav) { fwrite(s, 4, (size_t)n, wav); wav_bytes += (u32)n * 4; }
}
static const HostApi api = {vblank, audio};

void script_parse_args(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(argv[i], "--frames")) last_frame = strtoull(v, NULL, 10);
        else if (!strcmp(argv[i], "--input")) load_script(v);
        else if (!strcmp(argv[i], "--shot-dir")) shot_dir = v;
        else if (!strcmp(argv[i], "--shot-every")) shot_every = strtoull(v, NULL, 10);
        else if (!strcmp(argv[i], "--profile")) { g_profile = true; g_profile_from = strtoull(v, NULL, 10); }
        else if (!strcmp(argv[i], "--trace")) { unsigned long long a = 0, b = 0; sscanf(v, "%llu:%llu", &a, &b); g_trace_from = a; g_trace_to = b; }
        else if (!strcmp(argv[i], "--trace-depth")) g_trace_depth = atoi(v);
        else if (!strcmp(argv[i], "--vram")) dump_vram = true;
        else if (!strcmp(argv[i], "--shot") && n_shots < 256) shots[n_shots++].frame = strtoull(v, NULL, 10);
        else if (!strcmp(argv[i], "--wav")) { wav = fopen(v, "wb"); if (wav) { char z[44] = {0}; fwrite(z, 1, 44, wav); } }
    }
}
const HostApi *headless_init(int argc, char **argv) {
    script_parse_args(argc, argv);
#ifdef RS2_WINDOW
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--gpu")) {
        g_render.smooth = false;                         /* tests see the game's own frames unless --smooth on */
        render_parse_args(argc, argv);
        for (int k = 1; k + 1 < argc; k++) if (!strcmp(argv[k], "--subframes")) subframes = atoi(argv[k + 1]);
        if (find_vulkan()) SDL_SetHint(SDL_HINT_VULKAN_LIBRARY, find_vulkan());
        SDL_Init(SDL_INIT_VIDEO);
        use_gpu = render_init(NULL, "vulkan");
        if (!use_gpu) return NULL;
    }
#endif
    for (int i = 0; i < 2; i++) { g_pad[i].connected = script_has_pad(i); g_pad[i].lx = g_pad[i].ly = g_pad[i].rx = g_pad[i].ry = 0x80; }
    return &api;
}
void headless_report(double seconds) {
    if (wav) {
        u32 h[11] = {0x46464952, 36 + wav_bytes, 0x45564157, 0x20746D66, 16, 0x00020001, 44100, 176400, 0x00100004, 0x61746164, wav_bytes};
        fseek(wav, 0, SEEK_SET); fwrite(h, 4, 11, wav); fclose(wav);
    }
    if (g_profile) profile_report();
    printf("pc=%08x ra=%08x sp=%08x istat=%03x imask=%03x sr=%08x\n", g_stop_pc, g_cpu.r[31], g_cpu.r[29], g_istat, g_imask, g_cpu.cop0[12]);
    printf("game time %.2f s, vblank every %.3f ms\n", (double)rs_now() / CPU_HZ, (double)vblank_ns() / 1e6);
    printf("frames=%llu time=%.2fs (%.0f fps) audio_rms=%.1f interpreted_calls=%llu\n", (unsigned long long)g_frame, seconds,
           (double)g_frame / seconds, audio_n ? __builtin_sqrt(audio_energy / (double)audio_n) : 0, (unsigned long long)g_interp_entries);
}
