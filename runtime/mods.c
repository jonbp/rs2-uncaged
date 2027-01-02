/* Mod loader: finds mods/<folder>/mod.json, works out the load order, and applies
 * what each mod contains. docs/MODDING.md describes the format. */
#include "mods.h"
#include "json.h"
#include "runtime.h"
#include "settings.h"
#include "vectors.h"
#include "textures.h"
#include <SDL3/SDL.h>
#include <stdlib.h>

#define MAX_MODS 256
typedef struct Mod { char dir[1024], id[64]; const char *version; Json *json; bool loaded, failed, off; char problem[256]; Rs2Api api; } Mod;
typedef struct { const Mod *mod; char image[16]; u32 addr; u8 n, old_n; u8 bytes[64], old[64]; bool every, refused; } Patch;
typedef struct { const Mod *mod; char image[16]; Rs2Callback fn; void *user; } Call;

static Mod mods[MAX_MODS]; static int n_mods;
static Json *settings;
static struct { char mod[64], opt[64], value[128]; } cli[64]; static int n_cli;
static Patch *patches; static u32 n_patches, cap_patches;
static Call frame_calls[256], image_calls[256]; static int n_frame, n_image;
static bool started, in_frame;

/* ---- addresses -------------------------------------------------------- */
/* The two builds of the race code have the same functions in the same order, and
 * the data after them is shifted by the difference in code size. */
static u32 twin(const RecompImage *a, const RecompImage *b, u32 addr) {
    if (addr < a->text_lo) return addr;
    if (addr >= a->text_hi) return addr + (b->text_hi - a->text_hi);
    for (size_t i = 0; i < a->n_funcs && i < b->n_funcs; i++) {
        const RecompFunc *f = &a->funcs[i], *g = &b->funcs[i];
        if (addr < f->lo || addr >= f->hi) continue;
        return addr == f->lo || f->hi - f->lo == g->hi - g->lo ? g->lo + (addr - f->lo) : 0;
    }
    return 0;
}
/* From the European disc, whose addresses the runtime and mods use, to the one in the drive. */
static u32 moved(const RecompImage *im, u32 addr) {
    s32 by = 0;
    for (size_t i = 0; i < im->n_moves && im->moves[i].from <= addr; i++) by = im->moves[i].by;
    return by == MOVED_AWAY ? 0 : addr + (u32)by;
}
static bool is_image(const RecompImage *im, const char *name) {
    return !strcmp(im->name, name) || (!strcmp(name, "game") && !strncmp(im->name, "game_", 5));
}
static u32 resolve(const RecompImage *im, const char *name, u32 addr) {      /* 0: not in this image */
    if (!is_image(im, name)) return 0;
    const RecompImage *a = !strcmp(name, "game") ? image_find("game_a") : im;
    addr = moved(a, addr);
    return addr && im != a ? twin(a, im, addr) : addr;
}
static const char *const image_names[] = {"loader", "front", "game_a", "game_b"};
u32 mods_address(const RecompImage *im, u32 addr) { return resolve(im, is_image(im, "game") ? "game" : im->name, addr); }
static bool known_image(const char *name) {
    for (size_t i = 0; i < SDL_arraysize(image_names); i++) if (is_image(image_find(image_names[i]), name)) return true;
    return false;
}

/* ---- options ---------------------------------------------------------- */
bool mods_option(const char *s) {
    const char *dot = strchr(s, '.'), *eq = strchr(s, '=');
    if (!dot || !eq || dot > eq || n_cli == (int)SDL_arraysize(cli)) return false;
    snprintf(cli[n_cli].mod, sizeof cli[0].mod, "%.*s", (int)(dot - s), s);
    snprintf(cli[n_cli].opt, sizeof cli[0].opt, "%.*s", (int)(eq - dot - 1), dot + 1);
    snprintf(cli[n_cli++].value, sizeof cli[0].value, "%s", eq + 1);
    return true;
}
static const Json *option_def(const Mod *m, const char *id) {
    const Json *o = json_find(m->json, "options", J_ARR);
    for (o = o ? o->child : NULL; o; o = o->next) if (!strcmp(json_str(o, "id", ""), id)) return o;
    return NULL;
}
static int choice(const Json *def, const char *text) {
    const Json *c = json_find(def, "choices", J_ARR);
    int i = 0;
    for (c = c ? c->child : NULL; c; c = c->next, i++) if (c->kind == J_STR && !SDL_strcasecmp(c->str, text)) return i;
    return -1;
}
/* Command line, then mods.json, then the mod's own default. */
static double option_value(const Mod *m, const char *id) {
    const Json *def = option_def(m, id);
    if (!def) { printf("mods: %s: no option \"%s\" in its mod.json\n", m->id, id); return 0; }
    const char *type = json_str(def, "type", "toggle");
    const Json *set[2] = {json_get(json_get(json_get(settings, "options"), m->id), id), json_get(def, "default")};
    const char *text = NULL; double v = 0; bool have = false;
    for (int i = 0; i < n_cli; i++) if (!strcmp(cli[i].mod, m->id) && !strcmp(cli[i].opt, id)) text = cli[i].value;
    for (int i = 0; i < 3 && !have; i++) {
        if (i) { if (!set[i - 1]) continue; text = set[i - 1]->kind == J_STR ? set[i - 1]->str : NULL; v = set[i - 1]->num; }
        else if (!text) continue;
        if (!text) have = true;
        else if (!strcmp(type, "choice")) { int c = choice(def, text); have = c >= 0; v = c; }
        else if (!strcmp(type, "toggle")) { bool on = !strcmp(text, "on") || !strcmp(text, "true") || !strcmp(text, "1"); have = on || !strcmp(text, "off") || !strcmp(text, "false") || !strcmp(text, "0"); v = on; }
        else { char *e; v = strtod(text, &e); have = e != text && !*e; }
        if (!have) printf("mods: %s: \"%s\" is not a value for option %s\n", m->id, text, id);
    }
    const Json *lo = json_find(def, "min", J_NUM), *hi = json_find(def, "max", J_NUM);
    if (lo && v < lo->num) v = lo->num;
    if (hi && v > hi->num) v = hi->num;
    return v;
}

/* ---- the interface given to code mods ---------------------------------- */
static void api_log(void *self, const char *text) { printf("[%s] %s\n", ((Mod *)self)->id, text); }
static bool add_hook(const Mod *m, const char *image, u32 addr, Rs2Hook before, Rs2Hook after, Rs2Hook instead, void *user) {
    if (started) { printf("mods: %s: hooks can only be added in rs2_mod_init\n", m->id); return false; }
    if (!known_image(image)) { printf("mods: %s: there is no code called \"%s\"\n", m->id, image); return false; }
    int n = 0;
    for (size_t i = 0; i < SDL_arraysize(image_names); i++) {
        const RecompImage *im = image_find(image_names[i]);
        u32 at = resolve(im, image, addr);
        if (!at) continue;
        bool start = false;
        for (size_t k = 0; k < im->n_funcs && !start; k++) start = im->funcs[k].addr == at;
        if (!start) { printf("mods: %s: %08x is not the start of a function in %s\n", m->id, at, im->name); return false; }
        hooks_add(im, at, before, after, instead, user); n++;
    }
    return n > 0;
}
static bool api_hook(void *self, const char *image, u32 addr, Rs2Hook before, Rs2Hook after, void *user) { return add_hook(self, image, addr, before, after, NULL, user); }
static bool api_replace(void *self, const char *image, u32 addr, Rs2Hook fn, void *user) { return add_hook(self, image, addr, NULL, NULL, fn, user); }
static void api_skip(void *self) { (void)self; hooks_skip(); }
static void add_call(const Mod *m, Call *list, int *n, const char *image, Rs2Callback fn, void *user) {
    if (*n == 256) { printf("mods: %s: too many callbacks\n", m->id); return; }
    list[*n] = (Call){.mod = m, .fn = fn, .user = user};
    snprintf(list[(*n)++].image, sizeof list[0].image, "%s", image);
}
static void api_on_frame(void *self, Rs2Callback fn, void *user) { add_call(self, frame_calls, &n_frame, "", fn, user); }
static void api_on_image(void *self, const char *image, Rs2Callback fn, void *user) {
    if (known_image(image)) add_call(self, image_calls, &n_image, image, fn, user);
    else printf("mods: %s: there is no code called \"%s\"\n", ((Mod *)self)->id, image);
}
static u32 api_address(void *self, const char *image, u32 addr) {
    (void)self;
    for (size_t i = 0; i < SDL_arraysize(image_names); i++) {
        const RecompImage *im = image_find(image_names[i]);
        if (image_resident(im) && is_image(im, image)) return resolve(im, image, addr);
    }
    return 0;
}
static u32 api_call(void *self, u32 fn, u32 a0, u32 a1, u32 a2, u32 a3) {
    Mod *m = self;
    if (!started || in_frame || !fn) { printf("mods: %s: game functions can only be called from inside a hook\n", m->id); return 0; }
    Cpu *c = &g_cpu;
    u32 r[32], tag[32], hi = c->hi, lo = c->lo;
    memcpy(r, c->r, sizeof r); memcpy(tag, c->tag, sizeof tag);
    c->r[29] -= 32;                                      /* room for the callee to store its arguments */
    u32 v = guest_call(c, fn, a0, a1, a2, a3);
    memcpy(c->r, r, sizeof r); memcpy(c->tag, tag, sizeof tag); c->hi = hi; c->lo = lo;
    return v;
}
static double api_option(void *self, const char *id) { return option_value(self, id); }
static const char *api_option_text(void *self, const char *id) {
    int i = (int)option_value(self, id);
    const Json *c = json_find(option_def(self, id), "choices", J_ARR);
    for (c = c ? c->child : NULL; c; c = c->next) if (!i--) return c->kind == J_STR ? c->str : "";
    return "";
}
static const char *api_folder(void *self) { return ((Mod *)self)->dir; }

/* ---- contents of a mod --------------------------------------------------- */
static bool number(const Json *j, u32 *v) {               /* 123 or "0x7B" */
    if (!j) return false;
    if (j->kind == J_NUM) { if (j->num < -2147483648.0 || j->num > 4294967295.0) return false; *v = j->num < 0 ? (u32)(s32)j->num : (u32)j->num; return true; }
    if (j->kind != J_STR || !*j->str) return false;
    char *e; *v = (u32)strtoul(j->str, &e, 0);
    return !*e;
}
static int value_bytes(const Json *p, const char *const keys[4], u8 *out) {     /* u8/u16/u32 number or hex bytes; 0 if absent, -1 if bad */
    for (int k = 0; k < 3; k++) {
        const Json *j = json_get(p, keys[k]); u32 v;
        if (!j) continue;
        if (!number(j, &v)) return -1;
        memcpy(out, &v, 4);
        return 1 << k;
    }
    const char *h = json_str(p, keys[3], NULL);
    if (!h) return 0;
    int n = 0;
    while (*h) {
        unsigned b; int used = 0;
        if (*h == ' ') { h++; continue; }
        if (n == 64 || sscanf(h, "%2x%n", &b, &used) != 1 || used != 2) return -1;
        out[n++] = (u8)b; h += 2;
    }
    return n ? n : -1;
}
static void read_patches(const Mod *m) {
    static const char *const now[4] = {"u8", "u16", "u32", "hex"}, *const was[4] = {"was_u8", "was_u16", "was_u32", "was_hex"};
    const Json *p = json_find(m->json, "patches", J_ARR);
    int i = 0;
    for (p = p ? p->child : NULL; p; p = p->next, i++) {
        Patch q = {.mod = m};
        const char *image = json_str(p, "image", "game"), *toggle = json_str(p, "if", "");
        int n = value_bytes(p, now, q.bytes), o = value_bytes(p, was, q.old);
        if (n <= 0 || o < 0 || (o && o != n) || !number(json_get(p, "address"), &q.addr) || !known_image(image) || (q.addr & 0x1FFFFF) + (u32)n > RAM_SIZE) {
            printf("mods: %s: patch %d is not valid\n", m->id, i + 1); continue;
        }
        if (*toggle && !option_def(m, toggle)) { printf("mods: %s: patch %d depends on an unknown option \"%s\"\n", m->id, i + 1, toggle); continue; }
        if (*toggle && !option_value(m, toggle)) continue;
        q.n = (u8)n; q.old_n = (u8)o;
        const Json *e = json_get(p, "every_frame"); q.every = e && e->num;
        snprintf(q.image, sizeof q.image, "%s", image);
        if (n_patches == cap_patches) { cap_patches = cap_patches ? cap_patches * 2 : 32; patches = realloc(patches, cap_patches * sizeof *patches); if (!patches) rs_fatal("out of memory"); }
        patches[n_patches++] = q;
    }
}
static void apply(Patch *p, const RecompImage *im, bool first) {
    u32 at = resolve(im, p->image, p->addr);
    if (!at) { if (first && is_image(im, p->image)) printf("mods: %s: %08x has no counterpart in %s\n", p->mod->id, p->addr, im->name); return; }
    u8 *d = g_ram + (at & 0x1FFFFF);
    bool code = at < im->text_hi && at + p->n > im->text_lo;
    if (first) {
        if (p->old_n && memcmp(d, p->old, p->n)) { printf("mods: %s: the bytes at %08x are not what the patch expects; skipped\n", p->mod->id, at); p->refused = true; return; }
        p->refused = false;
        if (code && p->every) printf("mods: %s: %08x is code, so it is patched once, not every frame\n", p->mod->id, at);
    } else if (code || p->refused) return;
    memcpy(d, p->bytes, p->n);
    if (code) images_modified(im, at, at + p->n);
}
static bool option_on(const void *mod, const char *id) {
    if (option_def(mod, id)) return option_value(mod, id) != 0;
    printf("mods: %s: an index.json depends on an unknown option \"%s\"\n", ((const Mod *)mod)->id, id);
    return false;
}
static char **list(const char *dir, const char *glob, int *n) {      /* SDL has \ between the names on Windows */
    char **f = SDL_GlobDirectory(dir, glob, 0, n);
#ifdef _WIN32
    for (int i = 0; f && i < *n; i++) for (char *c = f[i]; *c; c++) if (*c == '\\') *c = '/';
#endif
    return f;
}
static void read_files(const Mod *m) {
    vectors_add(m->dir, m->id, option_on, m);
    textures_add(m->dir, m->id, option_on, m);
    static const struct { const char *glob; bool music; } kinds[2] = {{"files/*", false}, {"music/*", true}};
    for (int k = 0; k < 2; k++) {
        int n = 0;
        char **f = list(m->dir, kinds[k].glob, &n);
        for (int i = 0; f && i < n; i++) {
            char path[2100], *e; const char *base = strrchr(f[i], '/') + 1;
            if (*base == '.') continue;                  /* .DS_Store and friends */
            long id = strtol(base, &e, 10);
            snprintf(path, sizeof path, "%s/%s", m->dir, f[i]);
            if (e == base || (*e && !strchr(" .-_", *e))) printf("mods: %s: %s does not start with a number; ignored\n", m->id, f[i]);
            else if (kinds[k].music) modfiles_music((int)id, path, m->id);
            else modfiles_archive((int)id, path, m->id);
        }
        SDL_free(f);
    }
    const Json *l = json_find(m->json, "text", J_OBJ);
    for (l = l ? l->child : NULL; l; l = l->next)
        for (const Json *t = l->child; t; t = t->next)
            if (l->kind == J_OBJ && t->kind == J_STR) modfiles_text(l->key, t->key, t->str, m->id);
}
static bool find_code(const Mod *m, char *path, size_t n, char *why, size_t nw) {      /* false: it has none, or why says what is wrong */
    const char *lib = json_str(m->json, "library", NULL);
    *why = 0;
    if (!lib) return false;
#if defined(_WIN32)
    const char *ext = "dll";
#elif defined(__APPLE__)
    const char *ext = "dylib";
#else
    const char *ext = "so";
#endif
    if (strchr(lib, '/') || strchr(lib, '\\')) { snprintf(why, nw, "\"library\" must be a plain name"); return false; }
    snprintf(path, n, "%s/%s.%s", m->dir, lib, ext);
    if (!SDL_GetPathInfo(path, NULL)) { snprintf(why, nw, "it has no %s.%s, so it cannot run on this system", lib, ext); return false; }
    return true;
}
static bool load_code(Mod *m) {
    char path[1200], why[256];
    if (!find_code(m, path, sizeof path, why, sizeof why)) {
        if (*why) printf("mods: %s: %s\n", m->id, why);
        return !*why;
    }
    SDL_SharedObject *so = SDL_LoadObject(path);
    if (!so) { printf("mods: %s: cannot load its code: %s\n", m->id, SDL_GetError()); return false; }
    Rs2ModInit init = (Rs2ModInit)SDL_LoadFunction(so, "rs2_mod_init");
    if (!init) { printf("mods: %s: %s has no rs2_mod_init\n", m->id, path); SDL_UnloadObject(so); return false; }
    m->api = (Rs2Api){RS2_MOD_API, sizeof(Rs2Api), m, g_ram, g_scratch, api_log, api_hook, api_skip, api_replace, api_on_frame, api_on_image, api_address, api_call,
                      api_option, api_option_text, api_folder};
    if (!init(&m->api)) { printf("mods: %s: its code refused to start\n", m->id); return false; }     /* stays in memory: it may have added hooks */
    return true;
}

/* ---- finding and ordering --------------------------------------------------- */
static bool has(const char *list, const char *id) {
    const Json *j = json_find(settings, list, J_ARR);
    for (j = j ? j->child : NULL; j; j = j->next) if (j->kind == J_STR && !strcmp(j->str, id)) return true;
    return false;
}
static int rank(const Mod *m) {
    const Json *j = json_find(settings, "order", J_ARR);
    int i = 0;
    for (j = j ? j->child : NULL; j; j = j->next, i++) if (j->kind == J_STR && !strcmp(j->str, m->id)) return i;
    return -1;                                           /* unlisted mods first, so listed ones win */
}
static int by_order(const void *a, const void *b) {
    int x = rank(a), y = rank(b);
    return x != y ? x - y : strcmp(((const Mod *)a)->id, ((const Mod *)b)->id);
}
static Json *read_json(const char *path, char *err, size_t n) {
    snprintf(err, n, "cannot be read");
    char *t = SDL_LoadFile(path, NULL);
    Json *j = t ? json_parse(t, err, n) : NULL;
    SDL_free(t);
    return j;
}
static void add_mod(const char *dir, const char *file) {
    Mod *m = &mods[n_mods];
    char path[1200], err[128];
    if (n_mods == MAX_MODS) { printf("mods: only the first %d are used\n", MAX_MODS); return; }
    memset(m, 0, sizeof *m);
    n_mods++;
    snprintf(path, sizeof path, "%s/%s", dir, file);
    snprintf(m->dir, sizeof m->dir, "%.*s", (int)(strrchr(path, '/') - path), path);
    snprintf(m->id, sizeof m->id, "%s", strrchr(m->dir, '/') + 1);                      /* until it is known */
    m->version = "";
    if (!(m->json = read_json(path, err, sizeof err))) { snprintf(m->problem, sizeof m->problem, "mod.json: %s", err); return; }
    const char *id = json_str(m->json, "id", "");
    const Json *api = json_find(m->json, "api", J_NUM);
    const char *why = NULL;
    if (!*id || strlen(id) >= sizeof m->id || id[strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789_-")]) why = "mod.json needs an \"id\" of a-z, 0-9, - and _";
    else if (!api) why = "mod.json does not say which \"api\" version it was made for";
    else if (api->num > RS2_MOD_API) why = "it was made for a newer version of this game";
    for (int i = 0; i < n_mods - 1 && !why; i++) if (!mods[i].problem[0] && !strcmp(mods[i].id, id)) why = "it has the same id as another mod";
    if (why) { snprintf(m->problem, sizeof m->problem, "%s", why); return; }
    snprintf(m->id, sizeof m->id, "%s", id);
    m->version = json_str(m->json, "version", "");
    m->off = has("disabled", m->id);
}
static bool have(const char *dir, const char *file) {     /* a mod in the player's folder takes the place of one that came with the program */
    char path[1200], err[128];
    snprintf(path, sizeof path, "%s/%s", dir, file);
    Json *j = read_json(path, err, sizeof err);
    const char *id = json_str(j, "id", "");
    bool found = false;
    for (int i = 0; i < n_mods; i++) found |= !strcmp(mods[i].id, id);
    json_free(j);
    return found;
}
static void scan(const char *dir) {
    char path[1200], err[128];
    int n = 0;
    for (int i = 0; i < n_mods; i++) json_free(mods[i].json);
    json_free(settings);
    n_mods = 0; settings = NULL;
    snprintf(path, sizeof path, "%s/mods.json", dir);
    if (SDL_GetPathInfo(path, NULL) && !(settings = read_json(path, err, sizeof err))) printf("mods: %s: %s\n", path, err);
    char **f = list(dir, "*/mod.json", &n);
    for (int i = 0; f && i < n; i++) add_mod(dir, f[i]);
    SDL_free(f);
    if (*own_mods() && strcmp(own_mods(), dir)) {
        n = 0;
        f = list(own_mods(), "*/mod.json", &n);
        for (int i = 0; f && i < n; i++) if (!have(own_mods(), f[i])) add_mod(own_mods(), f[i]);
        SDL_free(f);
    }
    qsort(mods, (size_t)n_mods, sizeof *mods, by_order);
}
static const Json *missing(const Mod *m) {                /* first requirement that is not loaded */
    const Json *r = json_find(m->json, "requires", J_ARR);
    for (r = r ? r->child : NULL; r; r = r->next) {
        bool ok = false;
        for (int i = 0; i < n_mods; i++) ok |= mods[i].loaded && r->kind == J_STR && !strcmp(mods[i].id, r->str);
        if (!ok) return r;
    }
    return NULL;
}
void mods_init(const char *dir) {
    scan(dir);
    for (int i = 0; i < n_mods; i++) {
        Mod *m = &mods[i];
        if (m->problem[0]) printf("mods: %s: %s\n", m->id, m->problem);
        else if (m->off) rs_log("mods: %s is off\n", m->id);
        m->failed = m->problem[0] || m->off;
    }
    for (bool again = true; again;) {                     /* a mod loads once everything it requires has */
        again = false;
        for (int i = 0; i < n_mods; i++) {
            Mod *m = &mods[i];
            if (m->loaded || m->failed || missing(m)) continue;
            again = true;
            if (!load_code(m)) { m->failed = true; continue; }
            m->loaded = true;
            read_patches(m); read_files(m);
            printf("mods: loaded %s %s\n", json_str(m->json, "name", m->id), m->version);
        }
    }
    for (int i = 0; i < n_mods; i++) if (!mods[i].loaded && !mods[i].failed) {
        const Json *r = missing(&mods[i]);
        printf("mods: %s is not loaded: it requires \"%s\"\n", mods[i].id, r->kind == J_STR ? r->str : "?");
    }
    for (int i = 0; i < n_cli; i++) {
        bool ok = false;
        for (int k = 0; k < n_mods; k++) ok |= !strcmp(mods[k].id, cli[i].mod) && option_def(&mods[k], cli[i].opt);
        if (!ok) printf("mods: --mod-option %s.%s: no such option\n", cli[i].mod, cli[i].opt);
    }
    modfiles_finish();
    started = true;
    fflush(stdout);
}

/* ---- while the game runs ------------------------------------------------------ */
void mods_image_event(const RecompImage *im, bool loaded) {
    if (loaded) for (u32 i = 0; i < n_patches; i++) apply(&patches[i], im, true);
    hooks_image(im, loaded);
    if (loaded) for (int i = 0; i < n_image; i++) if (is_image(im, image_calls[i].image)) image_calls[i].fn(image_calls[i].user);
}
void mods_frame(void) {
    if (!n_frame && !n_patches) return;
    in_frame = true;
    for (u32 i = 0; i < n_patches; i++) {
        if (!patches[i].every) continue;
        for (size_t k = 0; k < SDL_arraysize(image_names); k++) { const RecompImage *im = image_find(image_names[k]); if (image_resident(im)) apply(&patches[i], im, false); }
    }
    for (int i = 0; i < n_frame; i++) frame_calls[i].fn(frame_calls[i].user);
    in_frame = false;
}

/* ---- for the launcher ----------------------------------------------------------- */
int mods_list(const char *dir) { scan(dir); return n_mods; }
void mods_info(int i, ModInfo *o) {
    const Mod *m = &mods[i];
    char path[1200];
    memset(o, 0, sizeof *o);
    o->id = m->id; o->name = json_str(m->json, "name", m->id); o->version = m->version;
    o->author = json_str(m->json, "author", ""); o->about = json_str(m->json, "description", "");
    o->on = !m->off && !m->problem[0];
    o->options = json_find(m->json, "options", J_ARR);
    snprintf(o->problem, sizeof o->problem, "%s", m->problem);
    if (!o->on) return;
    if (!find_code(m, path, sizeof path, o->problem, sizeof o->problem) && o->problem[0]) return;
    const Json *r = json_find(m->json, "requires", J_ARR);
    for (r = r ? r->child : NULL; r; r = r->next) {
        bool ok = false;
        for (int k = 0; k < n_mods; k++) ok |= r->kind == J_STR && !mods[k].off && !mods[k].problem[0] && !strcmp(mods[k].id, r->str);
        if (!ok) { snprintf(o->problem, sizeof o->problem, "it needs the mod \"%s\", which is not installed or is off", r->kind == J_STR ? r->str : "?"); return; }
    }
}
static Json *saved(void) {
    if (!settings || settings->kind != J_OBJ) { json_free(settings); settings = json_new(J_OBJ); }
    return settings;
}
static void drop(Json *list, const char *id) {            /* removes id from a list of names */
    for (Json **t = &list->child; *t;) {
        Json *j = *t;
        if (j->kind == J_STR && !strcmp(j->str, id)) { *t = j->next; j->next = NULL; json_free(j); } else t = &j->next;
    }
}
void mods_enable(int i, bool on) {
    Mod *m = &mods[i];
    if (m->problem[0]) return;
    Json *l = json_obj(saved(), "disabled", J_ARR);
    drop(l, m->id);
    if (!on) json_add(l, json_text(m->id));
    m->off = !on;
}
bool mods_move(int i, int by) {
    int k = i + by;
    if (k < 0 || k >= n_mods) return false;
    Mod t = mods[i]; mods[i] = mods[k]; mods[k] = t;
    Json *old = (Json *)json_find(saved(), "order", J_ARR), *l = json_new(J_ARR);
    for (int n = 0; n < n_mods; n++) { if (old) drop(old, mods[n].id); json_add(l, json_text(mods[n].id)); }
    if (old) { Json *gone = old->child; old->child = NULL; json_free(gone); }           /* mods that are no longer installed */
    json_set(settings, "order", l);
    return true;
}
double mods_get_option(int i, const char *id) { return option_value(&mods[i], id); }
void mods_set_option(int i, const char *id, double v) {
    const Mod *m = &mods[i];
    const Json *def = option_def(m, id);
    const char *type = json_str(def, "type", "toggle");
    Json *j = NULL;
    if (!strcmp(type, "choice")) {
        const Json *c = json_find(def, "choices", J_ARR);
        int k = (int)v;
        for (c = c ? c->child : NULL; c && k; c = c->next) k--;
        if (c && c->kind == J_STR) j = json_text(c->str);
    } else j = !strcmp(type, "toggle") ? json_bool(v != 0) : json_number(v);
    if (j) json_set(json_obj(json_obj(saved(), "options", J_OBJ), m->id, J_OBJ), id, j);
}
bool mods_save(const char *dir) {
    char path[1200];
    snprintf(path, sizeof path, "%s/mods.json", dir);
    SDL_CreateDirectory(dir);
    return json_save(saved(), path);
}
