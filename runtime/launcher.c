/* The launcher: choose the disc, change settings and mods, start the game.
 *
 * Each page is laid out like one of the game's loading screens, with that screen's
 * colour and photo read from the player's disc. The game runs as a separate process
 * (this program with --play), so nothing it does can take the launcher down. */
#include "art.h"
#include "host.h"
#include "json.h"
#include "mods.h"
#include "online.h"
#include "settings.h"
#include "ui.h"
#include "update.h"
#include <math.h>
#include <stdlib.h>

enum { PLAY, ONLINE, PICTURE, GAME, CONTROLS, MODS, N_PAGES };
static const struct { const char *name; int art; } pages[N_PAGES] = {{"Play", 7}, {"Multiplayer", 17}, {"Picture", 14}, {"Game", 18}, {"Controls", 13}, {"Mods", 9}};
typedef enum { R_START, R_HOST, R_JOIN, R_TEXT, R_CHOOSE, R_SETTING, R_KEY, R_RESET_KEYS, R_MOD, R_OPTION, R_FOLDER, R_UPDATE } Kind;
typedef struct { Kind kind; int i; char label[96], value[128], help[400], key[140]; const Json *def; } Row;      /* key: which mod and option */

static SDL_Window *win; static SDL_Renderer *ren;
static float W = 1280, H = 720, px = 1;                  /* layout size, pixels per unit */
static int page; static bool in_nav; static int sel;     /* focus: the page list, or a row */
static bool at_exit;                                    /* in the page list: on Exit, below the pages */
static Row rows[600]; static int n_rows; static bool stale = true;
static float scroll;
static SDL_FColor field;
static int capture = -1;                                 /* control waiting for a key */
static int typing = -1; static char typed[256]; static bool then_join;      /* text being typed in, and whether it is the last thing needed to join */
static char note[1500], key_note[400]; static bool note_bad;
static bool quit; static SDL_Process *game;
static float mouse_x = -1, mouse_y = -1;
static u64 clock_ms, last_ms;

static const SDL_FColor white = {1, 1, 1, 1}, black = {0, 0, 0, 1}, orange = {.973f, .608f, 0, 1};
static SDL_FColor fade(SDL_FColor c, float a) { c.a *= a; return c; }
static SDL_FColor pale(float a) { return (SDL_FColor){field.r + (1 - field.r) * a, field.g + (1 - field.g) * a, field.b + (1 - field.b) * a, 1}; }      /* as white with this alpha on the page, for lines that overlap */

/* What is drawn follows what is true: everything the player does counts for where things are going to be, so nobody has to wait for a movement.
 * step() moves these. Those from 0 to 1 say how much of something is there. */
static float side;                                       /* 0 on the Play page, 1 on the others */
static float come = 1, come_from;                        /* the page's rows, and where they come from: 1 below, -1 above */
static int photo_was; static float photo_in = 1;         /* the page whose photo is still under this page's */
static float scroll_at, bar_at, bar_in, help_in;         /* the list, and the bar behind the row with the focus */
static SDL_FRect nav_bar; static float nav_in, light[N_PAGES + 1];      /* the same for the page list, and how bright its names are */
static float lit[R_UPDATE + 1];                          /* the frame of each button that has the focus */
static Row play_rows[3]; static int n_play;              /* the Play page's buttons, which are still there for a moment after it */

/* ---- what is on the page -------------------------------------------------- */
static Row *add(Kind k, int i, const char *label) {
    if (n_rows == (int)SDL_arraysize(rows)) n_rows--;
    Row *r = &rows[n_rows++];
    *r = (Row){.kind = k, .i = i};
    SDL_strlcpy(r->label, label, sizeof r->label);
    return r;
}
static void number_text(double v, char *o, size_t n) { snprintf(o, n, "%.6g", v); }
static void add_settings(void) {                          /* those of this page */
    for (int i = 0; i < n_settings; i++) {
        const Setting *s = &settings_table[i];
        if (strcmp(s->page, pages[page].name) || (!strcmp(s->key, "updates") && !update_possible())) continue;
        Row *r = add(R_SETTING, i, s->label);
        SDL_strlcpy(r->value, s->choice[settings_get(i)].label, sizeof r->value);
        SDL_strlcpy(r->help, s->help, sizeof r->help);
    }
}
static void add_text(int i) {
    const char *t = settings_text(i);
    Row *r = add(R_TEXT, i, text_settings[i].label);
    SDL_strlcpy(r->value, typing == i ? typed : *t ? t : "Not set", sizeof r->value);
    SDL_strlcpy(r->help, typing == i ? "Type it in and press Enter. Esc keeps the old one." : text_settings[i].help, sizeof r->help);
}
static void build(void) {
    char was[140] = "";                                  /* the list of mods can change: stay on the same one */
    if (page == MODS && sel < n_rows) SDL_strlcpy(was, rows[sel].key, sizeof was);
    n_rows = 0; stale = false;
    if (page == PLAY) {
        if (art_ready() || (*settings_disc() && !note_bad)) add(R_START, 0, "Start game");
        add(R_CHOOSE, 0, n_rows ? "Change disc" : "Choose disc");
        if (*update_version()) {
            char get[48];
            snprintf(get, sizeof get, "Get version %s", update_version());
            add(R_UPDATE, 0, get);                       /* always the last one, though it is above the others */
        }
    } else if (page == ONLINE) {
        const char *own = online_address(), *port = settings_text(T_PORT);
        const bool usual = !strcmp(port, text_settings[T_PORT].def);
        snprintf(add(R_HOST, 0, "Host a game")->help, sizeof rows->help, "You choose the races in the game's own menus. Up to four others can join%s%s%s%s.", *own ? " at " : "", own, *own && !usual ? ":" : "", *own && !usual ? port : "");
        snprintf(add(R_JOIN, 0, "Join a game")->help, sizeof rows->help, "Joins the host at %s. You choose a car and are in the next race that the host starts.", *settings_text(T_ADDRESS) ? settings_text(T_ADDRESS) : "the address you type in");
        for (int i = 0; i < T_PORT; i++) add_text(i);
        add_settings();
        add_text(T_PORT);
    } else if (page == CONTROLS) {
        for (int i = 0; i < N_PAD_KEYS; i++) {
            Row *r = add(R_KEY, i, pad_keys[i].label);
            snprintf(r->value, sizeof r->value, "%s", capture == i ? "Press a key" : SDL_GetScancodeName(settings_key(i)));
            snprintf(r->help, sizeof r->help, "%s", capture == i ? "Esc keeps the old key." : "Press Enter, then the key you want. Gamepads work without any setup.");
        }
        add(R_RESET_KEYS, 0, "Put the original keys back");
    } else if (page == MODS) {
        int n = mods_list(data_path("mods"));
        for (int i = 0; i < n; i++) {
            ModInfo m;
            mods_info(i, &m);
            Row *r = add(R_MOD, i, m.name);
            snprintf(r->key, sizeof r->key, "%s", m.id);
            snprintf(r->value, sizeof r->value, "%s", *m.problem ? "Not working" : m.on ? "On" : "Off");
            int k = 0;
            if (*m.problem) k = snprintf(r->help, sizeof r->help, "Cannot be used: %s.", m.problem);
            else k = snprintf(r->help, sizeof r->help, "%s%s%s%s%s", m.about, *m.about ? " " : "", *m.version ? "Version " : "", m.version, *m.version ? "." : "");
            if (*m.author && k < (int)sizeof r->help) k += snprintf(r->help + k, sizeof r->help - (size_t)k, " By %s.", m.author);
            if (n > 1 && k < (int)sizeof r->help) snprintf(r->help + k, sizeof r->help - (size_t)k, "\nShift with up or down moves it. The lower mod wins.");
            if (m.on && !*m.problem) for (const Json *o = m.options ? m.options->child : NULL; o; o = o->next) {
                const char *id = json_str(o, "id", ""), *type = json_str(o, "type", "toggle");
                if (!*id) continue;
                Row *q = add(R_OPTION, i, json_str(o, "name", id));
                double v = mods_get_option(i, id);
                q->def = o;
                snprintf(q->key, sizeof q->key, "%s/%s", m.id, id);
                if (!strcmp(type, "toggle")) SDL_strlcpy(q->value, v ? "On" : "Off", sizeof q->value);
                else if (!strcmp(type, "choice")) {
                    const Json *c = json_find(o, "choices", J_ARR); int at = (int)v;
                    for (c = c ? c->child : NULL; c && at; c = c->next) at--;
                    SDL_strlcpy(q->value, c && c->kind == J_STR ? c->str : "?", sizeof q->value);
                } else number_text(v, q->value, sizeof q->value);
                SDL_strlcpy(q->help, json_str(o, "description", ""), sizeof q->help);
            }
        }
        add(R_FOLDER, 0, "Open the mods folder");
    } else add_settings();
    if (*was) for (int k = 0; k < n_rows; k++) if (!strcmp(rows[k].key, was)) sel = k;
    if (sel >= n_rows) sel = n_rows - 1;
    if (sel < 0) sel = 0;
    if (page == PLAY) memcpy(play_rows, rows, sizeof *rows * (size_t)(n_play = n_rows));
}
static void save(void) {
    if (!settings_save()) { snprintf(note, sizeof note, "Your settings cannot be saved in %s.", data_path("")); note_bad = false; }
    stale = true;
}
static void go(int p) {
    if (p < 0 || p >= N_PAGES || p == page) return;
    if (p == photo_was) { photo_was = page; photo_in = 1 - photo_in; }      /* back again, perhaps before it had gone */
    else { if (photo_in > .5f) photo_was = page; photo_in = 0; }
    come_from = p > page ? 1 : -1; come = bar_in = scroll_at = 0;
    page = p; at_exit = false; typing = -1; sel = n_rows = 0; scroll = 0; capture = -1; key_note[0] = 0; stale = true;
}

/* ---- the disc ----------------------------------------------------------------- */
static void use_disc(const char *cue, bool keep) {
    char why[1400];
    bool ok = art_open(cue, why, sizeof why);
    snprintf(note, sizeof note, "%s", why);
    note_bad = !ok;
    if (ok && keep) { settings_set_disc(cue); save(); sel = 0; in_nav = false; }
    stale = true;
}
static Uint32 ev_disc;
static void SDLCALL picked(void *user, const char *const *files, int filter) {     /* may be another thread */
    (void)user; (void)filter;
    if (!files || !files[0]) return;
    SDL_Event e = {.type = ev_disc};
    e.user.data1 = SDL_strdup(files[0]);
    SDL_PushEvent(&e);
}
static void choose_disc(void) {
    static const SDL_DialogFileFilter f[] = {{"Disc image", "cue"}};
    if (win) SDL_ShowOpenFileDialog(picked, NULL, win, f, 1, NULL, false);
}

/* ---- running the game ------------------------------------------------------------ */
static void start_game(Kind how) {
    static char self[1024];
    if (!*settings_disc()) { snprintf(key_note, sizeof key_note, "Choose your disc on the Play page first."); return; }
    if (game || !program_path(self, sizeof self)) return;
    const char *args[] = {self, "--play", "--data", data_path(""), how == R_HOST ? "--host" : how == R_JOIN ? "--join" : NULL, how == R_JOIN ? settings_text(T_ADDRESS) : NULL, NULL};
    SDL_IOStream *log = SDL_IOFromFile(data_path("rs2.log"), "w");
    SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
    if (log) {
        SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_REDIRECT);
        SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_STDOUT_POINTER, log);
        SDL_SetBooleanProperty(p, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    }
    game = SDL_CreateProcessWithProperties(p);
    SDL_DestroyProperties(p);
    if (log) SDL_CloseIO(log);
    if (!game) { go(PLAY); snprintf(note, sizeof note, "The game could not be started: %s", SDL_GetError()); return; }
    note[0] = key_note[0] = 0;
    if (win) SDL_HideWindow(win);
}
static void game_ended(int code) {
    SDL_DestroyProcess(game); game = NULL;
    settings_load();                                     /* the game keeps the car that was chosen last */
    if (win) { SDL_ShowWindow(win); SDL_RaiseWindow(win); }
    stale = true;
    if (!code) return;
    char *t = SDL_LoadFile(data_path("rs2.log"), NULL), last[400] = "";
    for (char *save_ = NULL, *l = t ? SDL_strtok_r(t, "\r\n", &save_) : NULL; l; l = SDL_strtok_r(NULL, "\r\n", &save_)) if (*l != ' ') SDL_strlcpy(last, l, sizeof last);
    SDL_free(t);
    if (code == 3) { SDL_strlcpy(key_note, last, sizeof key_note); return; }      /* no connection */
    go(PLAY);
    int on = 0, n = mods_list(data_path("mods"));
    for (int i = 0; i < n; i++) { ModInfo m; mods_info(i, &m); on += m.on; }
    snprintf(note, sizeof note, "The game stopped because of an error: %s.%s\nFull report: %s", *last ? last : "no details", on ? " Try it with your mods off." : "", data_path("rs2.log"));
}

/* ---- a newer version ------------------------------------------------------------- */
static bool asking;
static void look_for_update(void) { asking = !strcmp(settings_chosen("updates"), "on") && update_start(); }
static bool update_answered(void) {
    if (!asking || !update_done()) return false;
    asking = false; stale = true;
    return true;
}

/* ---- what the player does ----------------------------------------------------------- */
static void change(Row *r, int by, bool wrap) {
    if (r->kind == R_SETTING) {
        const Setting *s = &settings_table[r->i];
        int c = settings_get(r->i) + by;
        if (wrap || s->n == 2) c = (c + s->n) % s->n;
        if (c < 0 || c >= s->n) return;
        settings_set(r->i, c); save();
    } else if (r->kind == R_MOD) {
        ModInfo m;
        mods_info(r->i, &m);
        mods_enable(r->i, !m.on); mods_save(data_path("mods")); stale = true;
    } else if (r->kind == R_OPTION) {
        const char *id = json_str(r->def, "id", ""), *type = json_str(r->def, "type", "toggle");
        double v = mods_get_option(r->i, id);
        if (!strcmp(type, "toggle")) v = !v;
        else if (!strcmp(type, "choice")) {
            const Json *c = json_find(r->def, "choices", J_ARR); int n = 0;
            for (c = c ? c->child : NULL; c; c = c->next) n++;
            if (n) v = ((int)v + by + n) % n;
        } else {
            const Json *lo = json_find(r->def, "min", J_NUM), *hi = json_find(r->def, "max", J_NUM), *st = json_find(r->def, "step", J_NUM);
            v += by * (st && st->num > 0 ? st->num : 1);
            if (lo && v < lo->num) v = lo->num;
            if (hi && v > hi->num) v = hi->num;
        }
        mods_set_option(r->i, id, v); mods_save(data_path("mods")); stale = true;
    }
}
/* Typing. A gamepad can only start it: consoles you hold in your hands then show a keyboard. */
static void type_in(int i, bool join) {
    typing = i; then_join = join; key_note[0] = 0; stale = true;
    SDL_strlcpy(typed, strcmp(settings_text(i), text_settings[i].def) ? settings_text(i) : "", sizeof typed);
    for (int k = 0; k < n_rows; k++) if (rows[k].kind == R_TEXT && rows[k].i == i) sel = k;
    if (win) SDL_StartTextInput(win);
}
static void type_text(const char *t) {
    for (int k; *t; t += k) {
        k = 1;
        while (((u8)t[k] & 0xC0) == 0x80) k++;            /* a whole letter */
        const size_t n = strlen(typed); const u8 c = (u8)*t;
        if (c < 32 || c == 127 || (c == ' ' && (!n || (typing != T_NAME && typing != T_PASSWORD))) || (typing == T_PORT && !SDL_isdigit(c)) || (int)n + k > text_settings[typing].max) continue;
        memcpy(typed + n, t, (size_t)k); typed[n + (size_t)k] = 0;
    }
    stale = true;
}
static void end_typing(bool keep) {
    if (typing < 0) return;
    size_t n = strlen(typed);
    while (n && typed[n - 1] == ' ') typed[--n] = 0;
    if (typing == T_PORT && (atoi(typed) < 1 || atoi(typed) > 65535)) typed[0] = 0;
    if (keep) { settings_set_text(typing, typed); save(); }
    typing = -1; stale = true;
    if (win) SDL_StopTextInput(win);
}
static void enter(void) {
    end_typing(true);
    if (then_join && *settings_text(T_ADDRESS)) start_game(R_JOIN);
}
static bool type_key(const SDL_KeyboardEvent *k) {        /* false: the key does what it always does */
    if (typing < 0) return false;
    switch (k->scancode) {
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: enter(); return true;
    case SDL_SCANCODE_ESCAPE: end_typing(false); return true;
    case SDL_SCANCODE_UP: case SDL_SCANCODE_DOWN: case SDL_SCANCODE_TAB: end_typing(true); return false;
    case SDL_SCANCODE_BACKSPACE: {
        size_t n = strlen(typed);
        while (n && ((u8)typed[--n] & 0xC0) == 0x80) {}
        typed[n] = 0; stale = true;
        return true;
    }
    default:
        if (k->key == SDLK_V && k->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) { char *t = SDL_GetClipboardText(); if (t) type_text(t); SDL_free(t); }
        return true;
    }
}
static void activate(Row *r) {
    switch (r->kind) {
    case R_START: case R_HOST: start_game(r->kind); break;
    case R_JOIN: if (*settings_text(T_ADDRESS)) start_game(R_JOIN); else type_in(T_ADDRESS, true); break;
    case R_TEXT: type_in(r->i, false); break;
    case R_CHOOSE: choose_disc(); break;
    case R_KEY: capture = r->i; key_note[0] = 0; stale = true; break;
    case R_RESET_KEYS: settings_reset_keys(); key_note[0] = 0; save(); break;
    case R_UPDATE:
        if (win && !SDL_OpenURL(RELEASES_PAGE)) { snprintf(note, sizeof note, "Your browser could not be opened. The new version is at %s", RELEASES_PAGE); note_bad = false; }
        break;
    case R_FOLDER: {
        char url[1300];
        SDL_CreateDirectory(data_path("mods"));
        snprintf(url, sizeof url, "file://%s%s", *data_path("") == '/' ? "" : "/", data_path("mods"));      /* file:///C:/... on Windows */
        for (char *s; (s = strchr(url, ' '));) { memmove(s + 3, s + 1, strlen(s)); memcpy(s, "%20", 3); if (strlen(url) > sizeof url - 8) break; }
        if (win) SDL_OpenURL(url);
        break;
    }
    default: change(r, 1, true);
    }
}
static void move_mod(int by) {
    if (in_nav || rows[sel].kind != R_MOD) return;
    if (!mods_move(rows[sel].i, by)) return;
    mods_save(data_path("mods"));
    build();
}
enum { UP, DOWN, LEFT, RIGHT, YES, BACK };
static void press(int what) {
    if (stale) build();
    if (in_nav) {
        if (at_exit) { if (what == UP) at_exit = false; else if (what == YES) quit = true; return; }
        if (what == UP) go(page - 1);
        else if (what == DOWN) { if (page == N_PAGES - 1) at_exit = true; else go(page + 1); }
        else if (what == RIGHT || what == YES) { in_nav = false; if (what == YES && page == PLAY) { build(); activate(&rows[0]); } }
        return;
    }
    Row *r = &rows[sel];
    if (page == ONLINE) {                                /* the two buttons are next to each other */
        key_note[0] = 0;
        if (r->kind == R_HOST && what == RIGHT) { sel++; return; }
        if (r->kind == R_JOIN && what == LEFT) { sel--; return; }
        if (r->kind == R_JOIN && what == UP) return;
        if (r->kind == R_HOST && what == DOWN) sel++;
        if (sel == 2 && what == UP) sel--;
    }
    bool steps = r->kind == R_SETTING || r->kind == R_MOD || r->kind == R_OPTION, update = rows[n_rows - 1].kind == R_UPDATE;
    if (update && what == UP) sel = sel && r->kind != R_UPDATE ? sel - 1 : n_rows - 1;
    else if (update && what == DOWN) sel = r->kind == R_UPDATE ? 0 : SDL_min(sel + 1, n_rows - 2);
    else if (what == UP && sel) sel--;
    else if (what == DOWN && sel < n_rows - 1) sel++;
    else if (what == LEFT && steps) change(r, -1, false);
    else if (what == RIGHT && steps) change(r, 1, false);
    else if (what == LEFT || what == BACK) { in_nav = true; at_exit = false; }
    else if (what == YES) activate(r);
}
static void take_key(SDL_Scancode k) {
    int i = capture;
    static const SDL_Scancode reserved[] = {SDL_SCANCODE_F11, SDL_SCANCODE_F12, SDL_SCANCODE_TAB, SDL_SCANCODE_M};
    if (k == SDL_SCANCODE_ESCAPE) { capture = -1; key_note[0] = 0; stale = true; return; }
    if (!*SDL_GetScancodeName(k)) return;
    for (size_t n = 0; n < SDL_arraysize(reserved); n++) if (k == reserved[n]) { snprintf(key_note, sizeof key_note, "%s already does something else while you play. Choose another key.", SDL_GetScancodeName(k)); return; }
    key_note[0] = 0;
    for (int n = 0; n < N_PAD_KEYS; n++) if (n != i && settings_key(n) == k) {      /* the two controls trade keys */
        settings_set_key(n, settings_key(i));
        snprintf(key_note, sizeof key_note, "%s now uses %s.", pad_keys[n].label, SDL_GetScancodeName(settings_key(n)));
    }
    settings_set_key(i, k);
    capture = -1;
    save();
}

/* ---- where things are ------------------------------------------------------------------ */
#define NAV_X 84.f
#define NAV_Y (H / 2 - 158)                                              /* the page list is in the middle of the window's height */
#define NAV_STEP 68.f
#define EXIT_Y (H - 40 - (*note ? note_h() * (1 - away()) : 0))          /* in the bottom left corner, above a message */
#define LOGO_W 236.f
#define LOGO_X (NAV_X - 46)                                              /* its letters above the names */
#define LOGO_Y 30.f                                                      /* level with the button for a new version */
#define LIST_X 344.f
#define LIST_W 446.f
#define ROW_H 44.f
#define FOOT_Y (H - 72)                                                  /* first line of the text at the bottom */
#define LIST_Y (NAV_Y - 34)                                             /* the first row is level with the first page */
static float away(void) { return side * side * (3 - 2 * side); }         /* from the Play page: side with a soft start and end */
static float play_in(void) { return fmaxf(0, 1 - side * 1.6f); }         /* how much of the Play page is there: gone before the ring has left it behind */
static float rows_in(void) { return come * fmaxf(0, (side - .25f) / .75f); }      /* and of the other pages' rows, which wait for the ring to make room */
static float note_h(void) { return ui_width(F_TEXT, 16, note) > W - 2 * NAV_X ? 68 : 44; }
static float list_h(void) { return ROW_H * floorf((H - LIST_Y - 110) / ROW_H); }      /* whole rows */
static void ring(float *x, float *y, float *r) {
    float t = away();
    *r = 430 + (400 - 430) * t;
    *x = W - 350 + (306 * t); *y = 250 + (H - 720) / 2 + 60 * t;
}
static SDL_FRect play_rect(const Row *b, bool first) {
    if (b->kind == R_UPDATE) {                                       /* in the top right corner */
        float w = ui_width(F_TITLE, 17, b->label) + 74;
        return (SDL_FRect){W - w - 40, 32, w, 40};
    }
    float x, y, r;                                                   /* in the ring, under the logo */
    ring(&x, &y, &r);
    return first ? (SDL_FRect){x - 145, y + 160, 290, 62} : (SDL_FRect){x - 108, y + 252, 216, 44};
}
static SDL_FRect row_rect(int i) {
    if (page == PLAY) return play_rect(&rows[i], !i);
    if (rows[i].kind == R_HOST || rows[i].kind == R_JOIN) return (SDL_FRect){LIST_X + 8 + 226 * (float)i, LIST_Y + 10, 204, 52};      /* as high as two rows */
    return (SDL_FRect){LIST_X, LIST_Y + ROW_H * (float)i - scroll, LIST_W, ROW_H};
}
static bool inside(SDL_FRect r, float x, float y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static SDL_FRect nav_rect(int i) {                                      /* the bar: as far from the first letter, or the door, as from the last */
    enum { ROOM = 18, TALL = 48 };
    const bool leave = i == N_PAGES;
    const float y = leave ? EXIT_Y : NAV_Y + NAV_STEP * (float)i, size = leave ? 26 : 33, lean = TALL * UI_LEAN / 2, over_x = size * .36f * UI_LEAN;
    const float from = leave ? NAV_X - 36.5f : NAV_X + size * .06f + over_x, to = NAV_X + ui_width(F_TITLE, size, leave ? "Exit" : pages[i].name) + over_x;      /* half way up */
    return (SDL_FRect){from - ROOM - lean, y - size * .36f - TALL / 2, to - from + 2 * (ROOM + lean), TALL};
}
static int nav_at(float x, float y) {                                   /* N_PAGES: Exit */
    int i = (int)floorf((y - NAV_Y + 46) / NAV_STEP);
    if (x <= 30 || x >= LIST_X - 30) return -1;
    return i >= 0 && i < N_PAGES ? i : y > EXIT_Y - 40 && y < EXIT_Y + 18 ? N_PAGES : -1;
}
static int row_at(float x, float y) {
    if (page != PLAY && (y < LIST_Y || y >= LIST_Y + list_h())) return -1;
    for (int i = 0; i < n_rows; i++) if (inside(row_rect(i), x, y)) return i;
    return -1;
}
static bool has_arrows(const Row *r) { return r->kind == R_SETTING || r->kind == R_OPTION; }
static float value_left(const Row *r) { return LIST_X + LIST_W - 44 - ui_width(F_TEXT, 18, r->value); }     /* start of the value */
static SDL_FRect mover(int i, int which) { SDL_FRect r = row_rect(i); return (SDL_FRect){LIST_X - 34, r.y + (which ? 22.f : 0.f), 30, 22}; }     /* the mod's up and down arrows */
static void click(float x, float y) {
    if (stale) build();
    int n = nav_at(x, y), i = row_at(x, y);
    end_typing(true);
    if (stale) build();
    capture = -1; stale = true;
    if (page == ONLINE) key_note[0] = 0;
    if (n == N_PAGES) { quit = true; return; }
    if (n >= 0) { go(n); in_nav = true; at_exit = false; return; }
    if (page == MODS && !in_nav && rows[sel].kind == R_MOD) for (int w = 0; w < 2; w++) if (inside(mover(sel, w), x, y)) { move_mod(w ? 1 : -1); return; }
    if (i >= 0) {
        in_nav = false; sel = i;
        if (has_arrows(&rows[i])) change(&rows[i], x < value_left(&rows[i]) - 4 && x > value_left(&rows[i]) - 40 ? -1 : 1, x < value_left(&rows[i]) - 40);
        else activate(&rows[i]);
        return;
    }
    float rx, ry, rr;
    ring(&rx, &ry, &rr);
    if (page == PLAY && !art_ready() && hypotf(x - rx, y - ry) < rr) choose_disc();
}

/* ---- events -------------------------------------------------------------------------------- */
static SDL_Gamepad *pads[4]; static int held = -1; static u64 repeat_at;
static void hold(int what) { held = what; repeat_at = clock_ms + 380; press(what); }
static void event(const SDL_Event *e) {
    if (e->type == ev_disc) { use_disc(e->user.data1, true); SDL_free(e->user.data1); return; }
    switch (e->type) {
    case SDL_EVENT_QUIT: end_typing(true); quit = true; break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: stale = true; break;             /* the mods folder may have changed */
    case SDL_EVENT_DROP_FILE: go(PLAY); use_disc(e->drop.data, true); break;
    case SDL_EVENT_KEY_DOWN:
        if (capture >= 0) { if (!e->key.repeat) take_key(e->key.scancode); break; }
        if (type_key(&e->key)) break;
        switch (e->key.scancode) {
        case SDL_SCANCODE_UP: if (e->key.mod & SDL_KMOD_SHIFT) move_mod(-1); else press(UP); break;
        case SDL_SCANCODE_DOWN: if (e->key.mod & SDL_KMOD_SHIFT) move_mod(1); else press(DOWN); break;
        case SDL_SCANCODE_LEFT: press(LEFT); break;
        case SDL_SCANCODE_RIGHT: press(RIGHT); break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: if (!e->key.repeat) press(YES); break;
        case SDL_SCANCODE_ESCAPE: press(BACK); break;
        case SDL_SCANCODE_TAB: go((page + (e->key.mod & SDL_KMOD_SHIFT ? N_PAGES - 1 : 1)) % N_PAGES); break;
        default: break;
        }
        break;
    case SDL_EVENT_TEXT_INPUT: if (typing >= 0) type_text(e->text.text); break;
    case SDL_EVENT_MOUSE_MOTION: {
        mouse_x = e->motion.x; mouse_y = e->motion.y;
        if (stale) build();
        int i = capture < 0 && typing < 0 ? row_at(mouse_x, mouse_y) : -1;
        if (i >= 0) { sel = i; in_nav = false; }
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: if (e->button.button == SDL_BUTTON_LEFT) click(e->button.x, e->button.y); break;
    case SDL_EVENT_MOUSE_WHEEL:
        scroll = SDL_clamp(scroll - e->wheel.y * 40, 0, fmaxf(0, ROW_H * (float)n_rows - list_h()));
        if (page != PLAY) {                                          /* the focus stays on screen */
            int first = (int)ceilf(scroll / ROW_H), last = (int)((scroll + list_h()) / ROW_H) - 1;
            sel = SDL_clamp(sel, SDL_min(first, n_rows - 1), SDL_max(SDL_min(last, n_rows - 1), 0));
        }
        break;
    case SDL_EVENT_GAMEPAD_ADDED: for (int i = 0; i < 4; i++) if (!pads[i]) { pads[i] = SDL_OpenGamepad(e->gdevice.which); break; } break;
    case SDL_EVENT_GAMEPAD_REMOVED: for (int i = 0; i < 4; i++) if (pads[i] && SDL_GetGamepadID(pads[i]) == e->gdevice.which) { SDL_CloseGamepad(pads[i]); pads[i] = NULL; } break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (capture >= 0) { if (e->gbutton.button == SDL_GAMEPAD_BUTTON_EAST) take_key(SDL_SCANCODE_ESCAPE); break; }
        if (typing >= 0) { if (e->gbutton.button == SDL_GAMEPAD_BUTTON_EAST) end_typing(false); else enter(); break; }
        switch (e->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: hold(UP); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: hold(DOWN); break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: hold(LEFT); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: hold(RIGHT); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_START: press(YES); break;
        case SDL_GAMEPAD_BUTTON_EAST: press(BACK); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: go(page - 1); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: go(page + 1); break;
        default: break;
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_UP: held = -1; break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        static int leaning = -1;
        if (e->gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX && e->gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY) break;
        bool x = e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX; int v = e->gaxis.value, dir = x ? (v < 0 ? LEFT : RIGHT) : v < 0 ? UP : DOWN;
        if (abs(v) > 20000 && leaning != dir && capture < 0 && typing < 0) { leaning = dir; hold(dir); }
        else if (abs(v) < 12000 && leaning >= 0 && (leaning >= LEFT) == x) { leaning = held = -1; }
        break;
    }
    }
}

/* ---- drawing --------------------------------------------------------------------------------- */
static void triangle(float x, float y, float r, float dir, SDL_FColor c) {      /* dir: 0 right, 1 down, 2 left, 3 up */
    float a = dir * SDL_PI_F / 2; SDL_FPoint p[3];
    for (int i = 0; i < 3; i++) p[i] = (SDL_FPoint){x + r * cosf(a + (float)i * 2 * SDL_PI_F / 3), y + r * sinf(a + (float)i * 2 * SDL_PI_F / 3)};
    ui_poly(p, 3, c);
}
static void pad_symbol(const char *id, float x, float y, SDL_FColor c) {                 /* the shapes on the PlayStation's buttons */
    float r = 7.5f, w = 2.4f;
    if (!strcmp(id, "cross")) { ui_line(x - 6, y - 6, x + 6, y + 6, w, c); ui_line(x - 6, y + 6, x + 6, y - 6, w, c); }
    else if (!strcmp(id, "circle")) for (int i = 0; i < 24; i++) { float a = (float)i * SDL_PI_F / 12, b = (float)(i + 1) * SDL_PI_F / 12; ui_line(x + r * cosf(a), y + r * sinf(a), x + r * cosf(b), y + r * sinf(b), w, c); }
    else if (!strcmp(id, "square")) { ui_line(x - 7.2f, y - 6, x + 7.2f, y - 6, w, c); ui_line(x - 7.2f, y + 6, x + 7.2f, y + 6, w, c); ui_line(x - 6, y - 6, x - 6, y + 6, w, c); ui_line(x + 6, y - 6, x + 6, y + 6, w, c); }
    else if (!strcmp(id, "triangle")) { ui_line(x, y - 7.5f, x + 8, y + 6, w, c); ui_line(x, y - 7.5f, x - 8, y + 6, w, c); ui_line(x - 9, y + 6, x + 9, y + 6, w, c); }
}
static void draw_ring(void) {
    static SDL_Texture *photo[32], *logo; static int size[32], logo_w;
    float x, y, r;
    ring(&x, &y, &r);
    int art = pages[page].art, was = pages[photo_was].art;
    ui_disc(x, y, r + 14, black);
    ui_disc(x, y, r + 3, white);
    ui_disc(x, y, r - 8, black);
    if (art_ready()) {
        int d = SDL_min((int)(2 * (430 - 8) * px), 4096);
        if (size[art] != d) {
            SDL_Texture *t = art_photo(ren, art, d, 6 * px, page == PLAY);
            if (t) { SDL_DestroyTexture(photo[art]); photo[art] = t; }
            size[art] = d;
            last_ms = SDL_GetTicks();                                    /* movements go on from here, not from before this work */
        }
        const SDL_FRect at = {(x - r + 8) * px, (y - r + 8) * px, 2 * (r - 8) * px, 2 * (r - 8) * px};
        if (photo[was] && photo_in < 1) { SDL_SetTextureAlphaModFloat(photo[was], photo[art] ? 1 : 1 - photo_in); SDL_RenderTexture(ren, photo[was], NULL, &at); }
        if (photo[art]) { SDL_SetTextureAlphaModFloat(photo[art], photo_in); SDL_RenderTexture(ren, photo[art], NULL, &at); }
        int w = (int)(ART_LOGO_W * 430 * px);
        if (logo_w != w) { SDL_DestroyTexture(logo); logo = art_logo(ren, w); logo_w = w; }
        if (logo && play_in() > 0) {
            SDL_SetTextureAlphaModFloat(logo, play_in());
            SDL_RenderTexture(ren, logo, NULL, &(SDL_FRect){(x + ART_LOGO_X * r) * px, (y + ART_LOGO_Y * r) * px, ART_LOGO_W * r * px, ART_LOGO_H * r * px});
        }
    } else if (play_in() > 0) {
        static const char *const l[] = {"Drop your disc image here", "The .cue file of Rollcage Stage II, European or USA version.", "Keep its .bin files in the same folder."};
        ui_text(F_TITLE, 30, x - ui_width(F_TITLE, 30, l[0]) / 2, y + 6, fade(white, play_in()), l[0]);
        for (int i = 1; i < 3; i++) ui_text(F_TEXT, 18, x - ui_width(F_TEXT, 18, l[i]) / 2, y + 18 + 26 * (float)i, fade(white, .85f * play_in()), l[i]);
    }
}
static void draw_icon(const char *icon, float x, float y, SDL_FColor c) {      /* one of 24 units, around this point; only c's alpha counts */
    ui_text(F_TEXT, 18, x - 11.5f, y + 18 * .364f + .5f, c, icon);      /* their strokes are 3 wide, in the middle of a pixel: the picture is half a one to the left and above */
}
static void draw_nav(void) {
    ui_logo(LOGO_X, LOGO_Y, LOGO_W, field);
    ui_text(F_TEXT, 15, LOGO_X + LOGO_W + 14, LOGO_Y + 32, fade(white, .58f), update_mine());      /* on the line of its letters */
    if (nav_in > 0) ui_slant(nav_bar.x, nav_bar.y, nav_bar.w, nav_bar.h, fade(black, nav_in));
    for (int i = 0; i < N_PAGES; i++) ui_text(F_TITLE, 33, NAV_X, NAV_Y + NAV_STEP * (float)i, fade(white, light[i]), pages[i].name);
    ui_text(F_TITLE, 26, NAV_X, EXIT_Y, fade(white, light[N_PAGES]), "Exit");
    draw_icon(UI_EXIT, NAV_X - 25, EXIT_Y - 26 * .36f, fade(white, light[N_PAGES]));
}
static void draw_face(SDL_FRect r, float focus, SDL_FColor face, float a) {      /* with the focus, a white frame in a wider black one */
    const float bx = 8.5f + 6.5f * focus, by = 4.5f + 3.5f * focus;
    ui_slant(r.x - bx, r.y - by, r.w + 2 * bx, r.h + 2 * by, fade(black, a));
    if (focus > 0) ui_slant(r.x - 8.5f, r.y - 4.5f, r.w + 17, r.h + 9, fade(white, a * focus));
    ui_slant(r.x, r.y, r.w, r.h, fade(face, a));
}
static void draw_button(SDL_FRect r, float focus, const char *label, float size, SDL_FColor face, SDL_FColor ink, float a) {
    draw_face(r, focus, face, a);
    ui_text(F_TITLE, size, r.x + (r.w - ui_width(F_TITLE, size, label)) / 2 - size * .16f, r.y + r.h / 2 + size * .36f, fade(ink, a), label);
}
static void draw_shadow(float x, float y, float w, float h, float a) {          /* darkens a photo behind text, with a broad soft edge: half as dark on the edge of the box as inside */
    enum { LAYERS = 28, STEPS = 8 };
    for (int l = 0; l < LAYERS; l++) {
        const float at = ((float)l + .5f) / LAYERS, out = 26 - 52 * at, r = 40 + out; SDL_FPoint p[4 * STEPS];
        for (int i = 0; i < 4 * STEPS; i++) {
            const int k = i / STEPS; const float t = SDL_PI_F / 2 * ((float)k + (float)(i % STEPS) / (STEPS - 1));      /* bottom right, bottom left, top left, top right */
            p[i] = (SDL_FPoint){(k == 0 || k == 3 ? x + w + out - r : x - out + r) + r * cosf(t), (k < 2 ? y + h + out - r : y - out + r) + r * sinf(t)};
        }
        ui_poly(p, 4 * STEPS, fade(black, a * .18f * at * (1 - at)));
    }
}
static void draw_update(SDL_FRect r, float focus, const char *label, float a) {
    float x = r.x + 31, y = r.y + r.h / 2;
    static const char what[] = "Update available";
    const float wide = ui_width(F_TITLE, 20, what), from = r.x - 34 - wide;
    draw_shadow(from - 28, y - 43, wide + 56, 86, a);
    ui_text(F_TITLE, 20, from, y + 20 * .36f, fade(white, a), what);
    draw_face(r, focus, black, a);
    draw_icon(UI_DOWNLOAD, x, y, fade(white, a));
    ui_text(F_TITLE, 17, x + 20, y + 17 * .36f, fade(white, a), label);
}
static void draw_play(void) {
    if (*settings_disc() && art_ready()) {                               /* in the top right corner, over the photo */
        const char *b = settings_disc(); char lines[3][300]; int n = 2;
        for (const char *p = b; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
        ui_fit(F_TEXT, 16, 440, b, lines[0], sizeof lines[0]);
        int on = 0, bad = 0; ModInfo m;
        static int counted_on, counted_bad; static bool counted; static u64 at;
        if (page == PLAY && (!counted || clock_ms - at > 1000)) {        /* not while the Mods page uses the list */
            int k = mods_list(data_path("mods"));
            for (int i = 0; i < k; i++) { mods_info(i, &m); on += m.on && !*m.problem; bad += (*m.problem != 0); }
            counted_on = on; counted_bad = bad; counted = true; at = clock_ms;
        }
        int sp = 0; while (strcmp(settings_table[sp].key, "speed")) sp++;
        const int ntsc = images_disc()->lines == 240;                    /* the speed of that disc is always the same */
        int k = snprintf(lines[1], sizeof lines[1], "%s disc, %s speed", images_disc()->name, settings_table[sp].choice[ntsc ? 1 : settings_get(sp)].label);
        if (counted_on) snprintf(lines[1] + k, sizeof lines[1] - (size_t)k, ", %d mod%s on", counted_on, counted_on == 1 ? "" : "s");
        if (counted_bad) snprintf(lines[n++], sizeof lines[2], "%d mod%s not working", counted_bad, counted_bad == 1 ? "" : "s");
        const char *flag = ntsc ? UI_USA : UI_EUROPE;
        const float right = W - LOGO_X, flag_x = right - 16 - ui_width(F_TEXT, 32, flag), text_right = flag_x - 14, top = n_play && play_rows[n_play - 1].kind == R_UPDATE ? 96 : LOGO_Y - 4;
        float wide = 0;
        for (int i = 0; i < n; i++) wide = fmaxf(wide, ui_width(F_TEXT, 16, lines[i]));
        draw_shadow(text_right - wide - 32, top - 14, right - text_right + wide + 48, 22 * (float)n + 42, play_in());
        for (int i = 0; i < n; i++) ui_text(F_TEXT, 16, text_right - ui_width(F_TEXT, 16, lines[i]), top + 24 + 22 * (float)i, fade(white, (i ? .8f : 1) * play_in()), lines[i]);
        ui_text(F_TEXT, 32, flag_x, top + 20 + 11 * (float)n, fade(white, play_in()), flag);      /* half way up the lines */
    }
    for (int i = 0; i < n_play; i++) {
        const Row *b = &play_rows[i];
        if (b->kind == R_UPDATE) draw_update(play_rect(b, !i), lit[b->kind], b->label, play_in());
        else draw_button(play_rect(b, !i), lit[b->kind], b->label, i ? 19 : 26, i ? black : orange, i ? white : black, play_in());
    }
    if (*note) {                                                         /* over the ring's lower edge, where there is room */
        float w = W - 2 * NAV_X, h = note_h(), y = H - h * (1 - away());
        ui_rect(0, y, W, h, black);
        ui_wrap(F_TEXT, 16, NAV_X, y + 28, w, 24, 2, white, note);
    }
}
static void draw_rows(void) {
    float h = list_h(), all = ROW_H * (float)n_rows;
    const float shift = roundf((scroll - scroll_at + come_from * 18 * (1 - come)) * px) / px;      /* from where they are going to be; whole pixels, as letters cannot be between two */
    const float in = rows_in(); const SDL_FColor ink = fade(white, in);
    ui_clip(LIST_X - 40, LIST_Y, LIST_W + 80, h);
    if (bar_in > 0) ui_slant(LIST_X - 12, LIST_Y + bar_at - scroll + shift, LIST_W + 24, ROW_H, fade(black, bar_in * in));
    for (int i = 0; i < n_rows; i++) {
        const Row *r = &rows[i];
        SDL_FRect b = row_rect(i);
        b.y += shift;
        if (b.y + b.h < LIST_Y || b.y > LIST_Y + h) continue;
        const float focus = bar_in * in * fmaxf(0, 1 - fabsf(bar_at - ROW_H * (float)i) / ROW_H);      /* how much of the bar is behind it */
        bool lone = r->kind == R_FOLDER || r->kind == R_RESET_KEYS;
        float x = LIST_X + 18 + (r->kind == R_OPTION ? 26.f : 0), base = b.y + 29, right = LIST_X + LIST_W - 44;
        if (r->kind == R_HOST || r->kind == R_JOIN) { draw_button(b, lit[r->kind], r->label, 22, orange, black, in); continue; }
        if (r->kind == R_KEY && r->i >= 4 && r->i < 8) { pad_symbol(pad_keys[r->i].id, x + 8, b.y + 22, pale(in)); x += 28; }
        if (r->kind == R_MOD && focus > 0 && n_rows > 2) for (int w = 0; w < 2; w++) { SDL_FRect m = mover(i, w); triangle(m.x + 12, m.y + shift + 11, 7, w ? 1 : 3, fade(white, focus)); }
        char t[200], value[200];
        const float both = right - 40 - x;                               /* a long value is shortened before its name is */
        float vw = lone ? 0 : ui_fit(F_TEXT, 18, SDL_clamp(both - ui_width(F_TEXT, 18, r->label), 160, 300), r->value, value, sizeof value), room = both - vw;
        ui_fit(F_TEXT, 18, lone ? LIST_W - 40 : room, r->label, t, sizeof t);
        ui_text(F_TEXT, 18, x, base, ink, t);
        if (lone) continue;
        const bool busy = r->kind == R_TEXT && typing == r->i;
        ui_text(F_TEXT, 18, right - vw, base, busy || (r->kind == R_KEY && capture == r->i) ? fade(orange, in) : ink, value);
        if (busy) ui_rect(right + 3, b.y + 12, 2, 21, fade(orange, in));
        if (focus > 0 && has_arrows(r)) { triangle(right - vw - 18, b.y + 22, 7, 2, fade(white, focus)); triangle(right + 18, b.y + 22, 7, 0, fade(white, focus)); }
    }
    ui_clip(0, 0, 0, 0);
    if (all > h) {
        float len = h * h / all;
        ui_rect(LIST_X + LIST_W + 14, LIST_Y + (h - len) * scroll_at / (all - h), 4, len, fade(white, .7f * in));
    }
    const char *all_page = *key_note && (page == CONTROLS || page == ONLINE) ? key_note : page == MODS && n_rows == 1 ? "No mods yet. Put each one in its own folder inside the mods folder, then come back." : NULL;
    ui_wrap(F_TEXT, 16, LIST_X + 18, FOOT_Y, LIST_W + 68, 24, 3, fade(white, all_page ? in : in * help_in), all_page ? all_page : rows[sel].help);
}
static bool layout(int w, int h) {                                       /* true: the window has another size */
    const float old_w = W, old_h = H;
    px = fmaxf(.4f, fminf((float)w / 1280, (float)h / 720));
    W = (float)w / px; H = (float)h / px;
    if (stale) build();
    if (page != PLAY) {
        const float top = ROW_H * (float)sel;
        if (!in_nav) scroll = fmaxf(fminf(scroll, top), top + ROW_H - list_h());      /* keep the focus in view */
        scroll = SDL_clamp(scroll, 0, fmaxf(0, ROW_H * (float)n_rows - list_h()));
    }
    return W != old_w || H != old_h;
}
static bool moving;                                      /* something did in the last step */
static void ease(float *v, float to, float dt, float time, float enough) {      /* fast at first, then slower: after 3 times this time, 5% is left */
    if (*v == to) return;
    moving = true;
    *v += (to - *v) * (1 - expf(-dt / time));
    if (fabsf(to - *v) < enough) *v = to;
}
static void step(float dt, int w, int h) {
    moving = held >= 0;
    if (moving && clock_ms >= repeat_at) { repeat_at = clock_ms + 110; press(held); }
    const float there = layout(w, h) ? 100 : dt;                         /* places: at once if the window changes, or if nothing is to be seen there yet */
    const float to = page == PLAY ? 0.f : 1.f, d = dt / 0.22f;
    moving |= side != to;
    side = side < to ? fminf(to, side + d) : fmaxf(to, side - d);
    const SDL_FColor c = art_colour(pages[page].art);
    ease(&field.r, c.r, dt, .055f, .003f); ease(&field.g, c.g, dt, .055f, .003f); ease(&field.b, c.b, dt, .055f, .003f);
    ease(&photo_in, 1, dt, .055f, .01f); ease(&come, 1, dt, .055f, .01f);
    /* the page list */
    const int at = !in_nav ? -1 : at_exit ? N_PAGES : page, over = nav_at(mouse_x, mouse_y);
    if (at >= 0) {
        const SDL_FRect n = nav_rect(at); const float t = nav_in > 0 ? there : 100;
        ease(&nav_bar.x, n.x, t, .04f, .1f); ease(&nav_bar.y, n.y, t, .04f, .1f); ease(&nav_bar.w, n.w, t, .04f, .1f); nav_bar.h = n.h;
    }
    ease(&nav_in, at >= 0, dt, .035f, .01f);
    for (int i = 0; i <= N_PAGES; i++) ease(&light[i], i == page || i == at ? 1 : i == over ? .85f : .58f, dt, .035f, .01f);
    /* the rows: the bar and the list take the same time, so that the bar stays where it is while the list moves under it */
    const Kind k = rows[sel].kind; const bool bar = page != PLAY && !in_nav && k != R_HOST && k != R_JOIN;
    if (bar) ease(&bar_at, ROW_H * (float)sel, bar_in > 0 ? there : 100, .04f, .1f);
    ease(&scroll_at, scroll, there, .04f, .1f); ease(&bar_in, bar, dt, .035f, .01f); ease(&help_in, !in_nav, dt, .035f, .01f);
    for (int i = 0; i <= R_UPDATE; i++) ease(&lit[i], !in_nav && i == (int)k, dt, .035f, .01f);
}
static void draw(void) {
    ui_frame(px);
    SDL_SetRenderDrawColorFloat(ren, field.r, field.g, field.b, 1);
    SDL_RenderClear(ren);
    draw_ring();
    draw_nav();
    if (side < 1) draw_play();
    if (page != PLAY) draw_rows();
}

/* ---- tests: draw into memory and follow a script ------------------------------------------------ */
static int run_script(const char *path, const char *dir, int w, int h, bool gpu) {
    char *t = SDL_LoadFile(path, NULL);
    SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ARGB8888);
    if (gpu) SDL_CreateWindowAndRenderer("rs2 test", 640, 360, SDL_WINDOW_HIDDEN, &win, &ren);
    else if (s) ren = SDL_CreateSoftwareRenderer(s);
    SDL_Texture *target = gpu && ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h) : NULL;
    if (target) SDL_SetRenderTarget(ren, target);
    win = NULL;                                          /* no dialogs, and it stays hidden */
    if (!t || !s || !ren || !ui_init(ren)) { fprintf(stderr, "ui script: %s\n", SDL_GetError()); return 1; }
    if (*settings_disc()) use_disc(settings_disc(), false);
    step(100, w, h);
    draw();
    for (char *sv = NULL, *l = SDL_strtok_r(t, "\r\n", &sv); l; l = SDL_strtok_r(NULL, "\r\n", &sv)) {
        char a[1100]; float x = 640, y; SDL_Event e = {0};
        if (sscanf(l, "key %1099[^\n]", a) == 1) {
            char *k = a; e.type = SDL_EVENT_KEY_DOWN;
            if (!strncmp(a, "Shift+", 6)) { k += 6; e.key.mod = SDL_KMOD_LSHIFT; }
            e.key.scancode = SDL_GetScancodeFromName(k);
            if (!e.key.scancode) { fprintf(stderr, "ui script: no key %s\n", k); return 1; }
        } else if (sscanf(l, "move %f %f", &x, &y) == 2) { e.type = SDL_EVENT_MOUSE_MOTION; e.motion.x = x; e.motion.y = y; }
        else if (sscanf(l, "click %f %f", &x, &y) == 2) { e.type = SDL_EVENT_MOUSE_BUTTON_DOWN; e.button.button = SDL_BUTTON_LEFT; e.button.x = x; e.button.y = y; }
        else if (sscanf(l, "type %1099[^\n]", a) == 1) { e.type = SDL_EVENT_TEXT_INPUT; e.text.text = a; }
        else if (sscanf(l, "wheel %f", &y) == 1) { e.type = SDL_EVENT_MOUSE_WHEEL; e.wheel.y = y; }
        else if (sscanf(l, "drop %1099[^\n]", a) == 1) { e.type = SDL_EVENT_DROP_FILE; e.drop.data = a; }
        else if (sscanf(l, "shot %1000s", a) == 1 || sscanf(l, "frame %f %1000s", &x, a) == 2) {      /* when nothing moves any more, or after this many milliseconds */
            char p[2200];
            for (; x > 0; x -= 8) { clock_ms += 8; step(.008f, w, h); }
            draw(); SDL_FlushRenderer(ren);
            snprintf(p, sizeof p, "%s/%s.png", dir, a);
            SDL_Surface *g = gpu ? SDL_RenderReadPixels(ren, NULL) : NULL, *c = g ? SDL_ConvertSurface(g, SDL_PIXELFORMAT_ARGB8888) : NULL;
            write_png(p, c ? c->pixels : s->pixels, w, h);
            SDL_DestroySurface(g); SDL_DestroySurface(c);
            continue;
        } else if (!strcmp(l, "update")) {
            look_for_update();
            while (asking && !update_answered()) SDL_Delay(10);
            printf("update: %s\n", *update_version() ? update_version() : "none");
            step(0, w, h); draw();
            continue;
        } else if (sscanf(l, "wait %f", &x) == 1) {                      /* let a started game finish */
            int code = -1;
            for (u64 end = SDL_GetTicks() + (u64)x; game && SDL_GetTicks() < end;) if (SDL_WaitProcess(game, false, &code)) game_ended(code); else SDL_Delay(20);
            printf("game: %s, exit code %d\n", game ? "still running" : "ended", code);
            continue;
        } else { fprintf(stderr, "ui script: %s?\n", l); return 1; }
        event(&e);
        if (quit) { puts("closed"); break; }
        step(0, w, h); draw();
    }
    if (game) SDL_KillProcess(game, false);
    ui_quit();
    return 0;
}

static int no_window(void) {                             /* nobody sees a terminal when they double-click a program */
    char why[600];
    snprintf(why, sizeof why, "The launcher cannot open its window: %s", SDL_GetError());
    fprintf(stderr, "%s\n", why);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Rollcage Stage II", why, NULL);
    return 1;
}

int launcher_main(int argc, char **argv) {
    const char *script = NULL, *dir = "."; int w = 1280, h = 720;
    for (int i = 1; i + 1 < argc; i++) {
        if (!strcmp(argv[i], "--ui-script")) script = argv[i + 1];
        else if (!strcmp(argv[i], "--shot-dir")) dir = argv[i + 1];
        else if (!strcmp(argv[i], "--size")) sscanf(argv[i + 1], "%dx%d", &w, &h);
    }
    settings_load();
    if (script) {
        bool gpu = false;
        for (int i = 1; i < argc; i++) gpu |= !strcmp(argv[i], "--gpu");
        SDL_Init(gpu ? SDL_INIT_VIDEO : 0); ev_disc = SDL_RegisterEvents(1);
        return run_script(script, dir, w, h, gpu);
    }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) return no_window();
    ev_disc = SDL_RegisterEvents(1);
    if (!SDL_CreateWindowAndRenderer("Rollcage Stage II", 1280, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &win, &ren) || !ui_init(ren)) return no_window();
    window_icon(win);
    SDL_SetWindowMinimumSize(win, 800, 450);
    SDL_SetRenderVSync(ren, 1);
    if (*settings_disc()) use_disc(settings_disc(), false);
    SDL_GetRenderOutputSize(ren, &w, &h);
    step(100, w, h);                                     /* nothing moves yet */
    look_for_update();
    last_ms = SDL_GetTicks();
    for (bool dirty = true; !quit;) {
        SDL_Event e;
        bool got = dirty || moving ? SDL_PollEvent(&e) : SDL_WaitEventTimeout(&e, game || asking ? 100 : 1000);
        for (; got; got = SDL_PollEvent(&e)) {
            float d = SDL_GetWindowPixelDensity(win) / px;               /* the mouse is in window points */
            if (e.type == SDL_EVENT_MOUSE_MOTION) { e.motion.x *= d; e.motion.y *= d; }
            else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) { e.button.x *= d; e.button.y *= d; }
            if (!game || e.type == SDL_EVENT_QUIT) event(&e);
            dirty = true;
        }
        dirty |= update_answered();
        u64 now = SDL_GetTicks();
        clock_ms = now;
        int code;
        if (game) {
            if (SDL_WaitProcess(game, false, &code)) { game_ended(code); dirty = true; }
            else { last_ms = now; dirty = false; moving = false; continue; }
        }
        SDL_GetRenderOutputSize(ren, &w, &h);
        step(moving ? fminf(.05f, (float)(now - last_ms) / 1000) : .016f, w, h);      /* a movement starts with its first step, however long nothing moved */
        last_ms = now;
        if (!dirty && !moving) continue;
        draw();
        SDL_RenderPresent(ren);
        dirty = false;
    }
    ui_quit();
    SDL_Quit();
    return 0;
}
