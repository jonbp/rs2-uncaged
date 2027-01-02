#include "settings.h"
#include "json.h"
#include "online.h"
#include <stdio.h>
#include <stdlib.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

/* ---- what can be set --------------------------------------------------- */
#define CHOICES(name, ...) static const Choice name[] = {__VA_ARGS__}
#define C(name) name, SDL_arraysize(name)
CHOICES(on_off, {"on", "On"}, {"off", "Off"});
CHOICES(window_, {"window", "Window"}, {"full", "Fullscreen"});
CHOICES(size_, {"960x720", "960 × 720"}, {"1280x720", "1280 × 720"}, {"1600x900", "1600 × 900"}, {"1920x1080", "1920 × 1080"}, {"2560x1440", "2560 × 1440"});
CHOICES(resolution_, {"screen", "Same as the screen"}, {"720", "720p"}, {"900", "900p"}, {"1080", "1080p"}, {"1440", "1440p"}, {"2160", "4K"});
CHOICES(aspect_, {"auto", "Fill the window"}, {"4:3", "4:3, as on a PlayStation"}, {"16:9", "16:9"}, {"21:9", "21:9"});
CHOICES(rate_, {"display", "Match the display"}, {"60", "Up to 60"}, {"90", "Up to 90"}, {"120", "Up to 120"}, {"144", "Up to 144"}, {"165", "Up to 165"}, {"240", "Up to 240"}, {"free", "Unlimited"});
CHOICES(chip_, {"fast", "Fastest"}, {"saving", "Power saving"});
CHOICES(msaa_, {"1", "Off"}, {"2", "2×"}, {"4", "4×"}, {"8", "8×"});
CHOICES(filter_, {"sharp", "Sharp"}, {"bilinear", "Soft"}, {"nearest", "Raw pixels"});
CHOICES(distance_, {"original", "As on a PlayStation"}, {"far", "Far"}, {"full", "Full detail"});
CHOICES(speed_, {"pal", "PAL"}, {"ntsc", "NTSC"});
CHOICES(cpu_, {"1", "As on a PlayStation"}, {"2", "No slowdown"});
CHOICES(lag_, {"short", "Short"}, {"original", "Original"});
CHOICES(volume_, {"0", "Off"}, {"10", "10%"}, {"20", "20%"}, {"30", "30%"}, {"40", "40%"}, {"50", "50%"}, {"60", "60%"}, {"70", "70%"}, {"80", "80%"}, {"90", "90%"}, {"100", "100%"});
const Setting settings_table[] = {
    {"window", "Picture", "Show the game in", "F11 switches while you play.", C(window_), 0},
    {"resolution", "Picture", "Fullscreen resolution", "Lower needs less from the graphics chip. Higher than the screen has gives smoother edges.", C(resolution_), 0},
    {"size", "Picture", "Window size", "You can also drag the window to any size.", C(size_), 1},
    {"aspect", "Picture", "Picture shape", "Wider shapes show more of the track. Nothing is stretched.", C(aspect_), 0},
    {"smooth", "Picture", "Smooth motion", "The game moves 30 times a second, or 25 at PAL speed. This draws the frames in between.", C(on_off), 0},
    {"rate", "Picture", "Frame rate", "Matching the display looks smoothest. The others can tear.", C(rate_), 0},
    {"chip", "Picture", "Graphics chip", "For computers with two. Power saving is cooler and easier on the battery.", C(chip_), 0},
    {"msaa", "Picture", "Smooth edges", "Higher is smoother and needs more from the graphics chip.", C(msaa_), 2},
    {"filter", "Picture", "Textures", "How the original textures are enlarged.", C(filter_), 0},
    {"precise", "Picture", "Steady textures", "Off brings back the PlayStation's wobble.", C(on_off), 0},
    {"distance", "Picture", "View distance", "Far and full detail also draw track that the original leaves out.", C(distance_), 1},
    {"speed", "Game", "Speed", "NTSC is 20% faster than PAL, the European disc's own speed, and keeps the race clock true. The USA disc always has NTSC speed.", C(speed_), 1},
    {"cpu", "Game", "Console processor", "A PlayStation slows down a little when there is a lot to draw.", C(cpu_), 1},
    {"lag", "Game", "Input lag", "Short shows what you press sooner. Original is for those used to earlier versions. Only if the frame rate matches the display.", C(lag_), 0},
    {"skip-intro", "Game", "Skip intro videos", "Goes straight to the menus, without the two logos and the film. The films you win are always shown.", C(on_off), 0},
    {"volume", "Game", "Volume", "M turns the sound off and on while you play.", C(volume_), 10},
    {"updates", "Game", "Look for updates", "The launcher asks GitHub for the newest version when it starts. Nothing is downloaded.", C(on_off), 0},
    {"names", "Multiplayer", "Names above the cars", "Shows who drives which car during a race, and their ping.", C(on_off), 0},
};
const int n_settings = SDL_arraysize(settings_table);
#define QUOTED(x) QUOTED_(x)
#define QUOTED_(x) #x
const TextSetting text_settings[N_TEXTS] = {
    {"address", "Host's address", "The number the host sees at the top of the game's menus, or the host's address on the internet.", "", 120},
    {"password", "Password", "Whoever joins needs the host's password. If the host has none, the address is enough.", "", 40},
    {"name", "Your name", "The others see it above your car.", "Player", ONLINE_NAME},
    {"port", "Port", "The same for everybody. To play over the internet, the host's router must pass this port on to the host's computer, TCP and UDP.", QUOTED(ONLINE_PORT_), 5}};
const PadKey pad_keys[N_PAD_KEYS] = {
    {"up", "Up", 0x10, SDL_SCANCODE_UP}, {"down", "Down", 0x40, SDL_SCANCODE_DOWN}, {"left", "Left", 0x80, SDL_SCANCODE_LEFT}, {"right", "Right", 0x20, SDL_SCANCODE_RIGHT},
    {"cross", "Cross", 0x4000, SDL_SCANCODE_X}, {"circle", "Circle", 0x2000, SDL_SCANCODE_C}, {"square", "Square", 0x8000, SDL_SCANCODE_Z}, {"triangle", "Triangle", 0x1000, SDL_SCANCODE_S},
    {"l1", "L1", 0x400, SDL_SCANCODE_Q}, {"r1", "R1", 0x800, SDL_SCANCODE_W}, {"l2", "L2", 0x100, SDL_SCANCODE_1}, {"r2", "R2", 0x200, SDL_SCANCODE_2},
    {"start", "Start", 8, SDL_SCANCODE_RETURN}, {"select", "Select", 1, SDL_SCANCODE_BACKSPACE}};

/* ---- the data folder: settings, mods, memory card, log ------------------- */
static char data[1024];
bool program_path(char *out, size_t n) {
#if defined(__APPLE__)
    char raw[1024]; uint32_t k = sizeof raw;
    char *full = _NSGetExecutablePath(raw, &k) ? NULL : realpath(raw, NULL);
    if (!full) return false;
    bool ok = snprintf(out, n, "%s", full) < (int)n;
    free(full);
    return ok;
#elif defined(_WIN32)
    DWORD k = GetModuleFileNameA(NULL, out, (DWORD)n);
    for (char *p = out; *p; p++) if (*p == '\\') *p = '/';
    return k && k < n;
#else
    ssize_t k = readlink("/proc/self/exe", out, n - 1);
    if (k < 0) return false;
    out[k] = 0;
    return true;
#endif
}
const char *own_mods(void) {
    static const char *const at[] = {"../Resources/mods", "mods", "../share/rs2-uncaged/mods"};     /* a Mac app, a folder, install.sh */
    static char out[1200]; static bool done;
    char p[1024], *sl;
    if (done) return out;
    done = true;
    if (!program_path(p, sizeof p) || !(sl = strrchr(p, '/'))) return out;
    *sl = 0;
    for (size_t i = 0; i < SDL_arraysize(at); i++) {
        snprintf(out, sizeof out, "%s/%s", p, at[i]);
        if (SDL_GetPathInfo(out, NULL)) return out;
    }
    out[0] = 0;
    return out;
}
void console_init(void) {
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);          /* there already is one if the output goes to a file or another program */
    if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN) return;
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
    if (!freopen("CONOUT$", "w", stdout) || !freopen("CONOUT$", "w", stderr)) return;
    setvbuf(stderr, NULL, _IONBF, 0);
#endif
}
static bool there(const char *dir, const char *name) { char p[1200]; snprintf(p, sizeof p, "%s/%s", dir, name); return SDL_GetPathInfo(p, NULL); }
/* 1. what the command line says; 2. a folder with portable.txt next to the program;
 * 3. the project's folder, if the program is still inside it; 4. the user's own. */
void data_init(const char *dir) {
    char p[1024], *sl;
    data[0] = 0;
    if (dir) snprintf(data, sizeof data, "%s", dir);
    else if (program_path(p, sizeof p)) while (!data[0] && (sl = strrchr(p, '/')) && sl != p) {
        *sl = 0;
        if (there(p, "portable.txt") || (there(p, "config/images.json") && there(p, "runtime"))) snprintf(data, sizeof data, "%s", p);
    }
    if (!data[0]) {
        char *u = SDL_GetPrefPath(NULL, "rs2");
        snprintf(data, sizeof data, "%s", u ? u : ".");
        SDL_free(u);
    }
#ifdef _WIN32
    for (char *s = data; *s; s++) if (*s == '\\') *s = '/';
#endif
    size_t n = strlen(data);
    while (n > 1 && data[n - 1] == '/') data[--n] = 0;
    SDL_CreateDirectory(data);
}
const char *data_path(const char *name) {
    static char buf[8][1200]; static int k;
    char *b = buf[k++ & 7];
    snprintf(b, sizeof buf[0], *name ? "%s/%s" : "%s", data, name);
    return b;
}

/* ---- settings.json ------------------------------------------------------- */
static Json *file;
void settings_load(void) {
    char err[128], *t = SDL_LoadFile(data_path("settings.json"), NULL);
    json_free(file);
    file = t ? json_parse(t, err, sizeof err) : NULL;
    if (t && !file) printf("settings.json: %s; using the defaults\n", err);
    SDL_free(t);
    if (!file || file->kind != J_OBJ) { json_free(file); file = json_new(J_OBJ); }
}
bool settings_save(void) { return json_save(file, data_path("settings.json")); }
int settings_get(int i) {
    const Setting *s = &settings_table[i];
    const char *v = json_str(file, s->key, "");
    for (int k = 0; k < s->n; k++) if (!strcmp(s->choice[k].value, v)) return k;
    return s->def;
}
void settings_set(int i, int c) { json_set(file, settings_table[i].key, json_text(settings_table[i].choice[c].value)); }
const char *settings_text(int i) { const char *t = json_str(file, text_settings[i].key, ""); return *t ? t : text_settings[i].def; }
void settings_set_text(int i, const char *text) { json_set(file, text_settings[i].key, *text && strcmp(text, text_settings[i].def) ? json_text(text) : NULL); }
int settings_car(void) { const Json *c = json_find(file, "car", J_NUM); return c ? (int)c->num : 0; }
void settings_set_car(int car) { json_set(file, "car", json_number(car)); }
const char *settings_disc(void) { return json_str(file, "disc", ""); }
void settings_set_disc(const char *cue) { json_set(file, "disc", json_text(cue)); }
SDL_Scancode settings_key(int i) {
    SDL_Scancode k = SDL_GetScancodeFromName(json_str(json_find(file, "keys", J_OBJ), pad_keys[i].id, ""));
    return k ? k : pad_keys[i].def;
}
void settings_set_key(int i, SDL_Scancode k) { json_set(json_obj(file, "keys", J_OBJ), pad_keys[i].id, json_text(SDL_GetScancodeName(k))); }
void settings_reset_keys(void) { json_set(file, "keys", NULL); }

const char *settings_chosen(const char *key) {
    for (int i = 0; i < n_settings; i++) if (!strcmp(settings_table[i].key, key)) return settings_table[i].choice[settings_get(i)].value;
    return "";
}
int settings_args(char **out, int max) {
    static const char *const same[] = {"size", "resolution", "aspect", "smooth", "chip", "msaa", "filter", "precise", "distance", "speed", "cpu", "lag", "skip-intro", "volume", "names"};     /* --key value */
    int n = 0; char b[1200];
    #define ADD(...) do { if (n < max) { snprintf(b, sizeof b, __VA_ARGS__); out[n++] = SDL_strdup(b); } } while (0)
    if (*settings_disc()) { ADD("--disc"); ADD("%s", settings_disc()); }
    for (size_t i = 0; i < SDL_arraysize(same); i++) { ADD("--%s", same[i]); ADD("%s", settings_chosen(same[i])); }
    if (!strcmp(settings_chosen("window"), "full")) ADD("--fullscreen");
    ADD("--car"); ADD("%d", settings_car());
    ADD("--name"); ADD("%s", settings_text(T_NAME));
    ADD("--port"); ADD("%s", settings_text(T_PORT));
    if (*settings_text(T_PASSWORD)) { ADD("--password"); ADD("%s", settings_text(T_PASSWORD)); }
    const char *r = settings_chosen("rate");
    ADD("--vsync"); ADD("%s", strcmp(r, "display") ? "off" : "on");
    if (atoi(r)) { ADD("--max-fps"); ADD("%s", r); }
    for (int i = 0; i < N_PAD_KEYS; i++) if (settings_key(i) != pad_keys[i].def) { ADD("--key"); ADD("%s=%s", pad_keys[i].id, SDL_GetScancodeName(settings_key(i))); }
    return n;
}
