/* Drawings in place of the game's flat pictures.
 *
 * The game keeps its menu and race display pictures in fixed places in video memory.
 * A mod says which rectangle of texels each drawing stands for, and what those texels
 * must be ("was"), so that a drawing is only used while the picture it was made for is
 * there. All drawings are rasterised at the size of the window into one array texture,
 * and the renderer reads that instead of video memory. */
#include "vectors.h"
#include "render.h"
#include "json.h"
#include <math.h>
#include <stdlib.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include "../third_party/nanosvg.h"
#include "../third_party/nanosvgrast.h"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../third_party/stb_truetype.h"
#pragma clang diagnostic pop

enum { MAX_PICS = 1024, SOLID = 0, GLASS = 1, UNKNOWN = 0, SAME, OTHER };
typedef struct { char *path, *text; } Source;
typedef struct {
    int src; char who[64], file[64];
    int bits, x, y, w, h, clut;                          /* texels, counted across all of video memory; -1: any palette */
    bool screen, loose, check; u32 was;                  /* loose: known by its size and texels alone, wherever the game puts it */
    float view[4], width, detail;                        /* view: part of the drawing, all of it if empty; width: of the game's picture at the time */
    u8 state; bool told;
} Pic;
typedef struct { bool used, solid; u8 layer; float x, y, sx, sy; int w, h; u8 *px; } Cell;
/* The last two layers hold full-screen pictures. Those are large and only one is ever seen, so each gets there when
 * the game shows it, in the layer that was not used last. See draw_ahead. */
typedef struct { SDL_GPUTexture *tex; int size, layers, out_w, out_h; float aspect; Cell (*cell)[2]; int shown[2], turn; } Atlas;

static Source *src; static int n_src;
static Pic *pics; static int n_pics;
static Atlas atlas[2]; static int slot; static bool ready;
static SDL_GPUTexture *blank; static SDL_GPUDevice *gpu;
static int n_screens;
static bool loose_w[257], loose_h[257];
typedef struct { int bits, x, y, w, h; u32 hash; } Seen;
static Seen seen[64]; static int n_seen;                 /* checksums of places that may hold a loose picture; bits 0: empty */
/* The pictures in each part of video memory, by depth, 32 rows, 32 words: the later ones first, 0: no more. */
typedef struct { u32 next; int pic; } Near;
static Near *nears; static u32 n_nears = 1; static u32 near_at[3][16][32];

/* ---- reading the index ------------------------------------------------- */
static u32 hash(const Pic *p) {                          /* FNV-1a of the texels */
    u32 h = 2166136261u;
    int sh = p->bits == 4 ? 2 : p->bits == 8 ? 1 : 0;
    for (int y = p->y; y < p->y + p->h; y++) for (int x = p->x; x < p->x + p->w; x++) {
        u16 w = g_texels[y & 511][x >> sh & 1023];
        if (sh) h = (h ^ (u32)(w >> (x & ((1 << sh) - 1)) * p->bits & ((1 << p->bits) - 1))) * 16777619u;
        else { h = (h ^ (w & 255u)) * 16777619u; h = (h ^ (u32)(w >> 8)) * 16777619u; }
    }
    return h;
}
static int add_source(const char *path, char *text) {
    for (int i = 0; path && i < n_src; i++) if (src[i].path && !strcmp(src[i].path, path)) return i;
    if (path && !(text = SDL_LoadFile(path, NULL))) return -1;
    src = realloc(src, (size_t)(n_src + 1) * sizeof *src);
    if (!src) rs_fatal("out of memory");
    src[n_src] = (Source){path ? SDL_strdup(path) : NULL, text};
    return n_src++;
}
static bool numbers(const Json *j, float *o, int n) {
    int i = 0;
    for (j = j && j->kind == J_ARR ? j->child : NULL; j && i < n; j = j->next) { if (j->kind != J_NUM) return false; o[i++] = (float)j->num; }
    return i == n && !j;
}
static float number(const Json *a, const Json *b, const char *key, float otherwise) {
    const Json *j = json_find(a, key, J_NUM);
    if (!j) j = json_find(b, key, J_NUM);
    return j ? (float)j->num : otherwise;
}

/* A font becomes a drawing too: every character is fitted into the box the game's own has. */
typedef struct { char *s; size_t n, cap; } Text;
static void put(Text *t, const char *f, ...) {
    char b[256]; va_list v;
    va_start(v, f); int n = vsnprintf(b, sizeof b, f, v); va_end(v);
    if (t->n + (size_t)n + 1 > t->cap) { t->cap = (t->cap + (size_t)n + 1) * 2; t->s = realloc(t->s, t->cap); if (!t->s) rs_fatal("out of memory"); }
    memcpy(t->s + t->n, b, (size_t)n + 1); t->n += (size_t)n;
}
static int utf8(const char *s) {
    const u8 *p = (const u8 *)s;
    if (p[0] < 0x80) return p[0];
    if (p[0] >> 5 == 6) return (p[0] & 31) << 6 | (p[1] & 63);
    return p[0] >> 4 == 14 ? (p[0] & 15) << 12 | (p[1] & 63) << 6 | (p[2] & 63) : 0;
}
/* An outline of the mod's own, as if it were a character of the font: 1000 units for each of its own, y up. */
static stbtt_vertex *shape_of(const char *d, int *n, int *x0, int *y0, int *x1, int *y1) {
    enum { UNIT = 1000, MOST = 32 };
    char *t = NULL; stbtt_vertex *v = NULL; int k = 0;
    if (SDL_asprintf(&t, "<svg width=\"1\" height=\"1\" viewBox=\"0 0 1 1\"><path d=\"%s\"/></svg>", d) < 0) return NULL;
    NSVGimage *im = nsvgParse(t, "px", 96); const NSVGshape *s = im ? im->shapes : NULL;
    SDL_free(t);
    if (s && s->bounds[0] >= -MOST && s->bounds[1] >= -MOST && s->bounds[2] <= MOST && s->bounds[3] <= MOST && s->bounds[2] > s->bounds[0] && s->bounds[3] > s->bounds[1]) {
        #define AT(F) (short)lrintf((F) * UNIT)
        *x0 = AT(s->bounds[0]); *x1 = AT(s->bounds[2]); *y0 = AT(-s->bounds[3]); *y1 = AT(-s->bounds[1]);
        for (const NSVGpath *p = s->paths; p; p = p->next) k += 1 + (p->npts - 1) / 3;
        if (!(v = malloc((size_t)k * sizeof *v))) rs_fatal("out of memory");
        k = 0;
        for (const NSVGpath *p = s->paths; p; p = p->next) {
            const float *q = p->pts;
            v[k++] = (stbtt_vertex){.type = STBTT_vmove, .x = AT(q[0]), .y = AT(-q[1])};
            for (int i = 1; i + 2 < p->npts; i += 3) v[k++] = (stbtt_vertex){.type = STBTT_vcubic, .cx = AT(q[i * 2]), .cy = AT(-q[i * 2 + 1]), .cx1 = AT(q[i * 2 + 2]), .cy1 = AT(-q[i * 2 + 3]), .x = AT(q[i * 2 + 4]), .y = AT(-q[i * 2 + 5])};
        }
        #undef AT
    }
    nsvgDelete(im);
    *n = k;
    return v;
}
static int by_value(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return (x > y) - (x < y); }
static char *font_drawing(const char *path, const Json *f, const Json *group, const float at[4], char *why, size_t nw) {
    size_t size; u8 *data = SDL_LoadFile(path, &size); stbtt_fontinfo fi;
    if (!data || !stbtt_InitFont(&fi, data, stbtt_GetFontOffsetForIndex(data, 0))) { snprintf(why, nw, "cannot read the font %s", path); SDL_free(data); return NULL; }
    const char *fill = json_str(f, "fill", json_str(group, "fill", "#fff")), *stroke = json_str(f, "stroke", json_str(group, "stroke", "")), *shade = json_str(f, "shadow", json_str(group, "shadow", ""));
    float line = *stroke ? number(f, group, "stroke_width", 1) : 0, lean = number(f, group, "lean", 0), sh[2] = {0, 0}, scale[256]; int n = 0;
    if (*shade) numbers(json_find(f, "shadow_offset", J_ARR) ? json_find(f, "shadow_offset", J_ARR) : json_find(group, "shadow_offset", J_ARR), sh, 2);
    Text t = {0};
    put(&t, "<svg viewBox=\"0 0 %g %g\">", at[2], at[3]);
    const Json *cells = json_find(f, "cells", J_ARR), *shapes = json_find(f, "shapes", J_OBJ);
    if (!shapes) shapes = json_find(group, "shapes", J_OBJ);
    for (int pass = 0; pass < 2; pass++) {               /* first the usual width of a character, then the drawing */
        float usual = 1;
        if (pass && n) { qsort(scale, (size_t)n, sizeof *scale, by_value); usual = scale[n / 2]; }
        for (const Json *c = cells ? cells->child : NULL; c; c = c->next) {
            float b[5]; const Json *k = c->kind == J_ARR ? c->child : NULL; bool based;
            int g = 0, x0, y0, x1, y1;
            Json box = {.kind = J_ARR, .child = k ? k->next : NULL};
            based = numbers(&box, b, 5);                 /* with the line it stands on: what hangs below that is fitted on its own */
            if (!k || k->kind != J_STR || (!based && !numbers(&box, b, 4))) { snprintf(why, nw, "a cell is not [\"character\", x, y, width, height] or that and a baseline"); break; }
            const char *own = json_str(shapes, k->str, NULL); stbtt_vertex *v = NULL; int nv = 0;
            if (own && !(v = shape_of(own, &nv, &x0, &y0, &x1, &y1))) { snprintf(why, nw, "the shape of \"%s\" is not a path of at most 32 by 32", k->str); break; }
            if (!own && (!(g = stbtt_FindGlyphIndex(&fi, utf8(k->str))) || !stbtt_GetGlyphBox(&fi, g, &x0, &y0, &x1, &y1))) { if (!pass) printf("mods: %s has no character %s\n", path, k->str); continue; }
            float gx0 = (float)x0 + lean * (float)y0, gx1 = (float)x1 + lean * (float)y1;             /* of a leaning character, roughly */
            float w = b[2] - 2 * line - fabsf(sh[0]), h = b[3] - 2 * line - fabsf(sh[1]), ky = h / (float)(y1 - y0), kx = w / (gx1 - gx0);
            float hang = ky;
            if (based && y1 > 0) {
                float up = b[4] - (b[1] + line + (sh[1] < 0 ? -sh[1] : 0));
                ky = up / (float)y1; hang = y0 < 0 ? SDL_clamp((h - up) / (float)-y0, 0, ky) : ky;
            }
            if (!pass) { if (n < 256 && !own) scale[n++] = kx / ky; free(v); continue; }
            float r = kx / ky / usual;
            if (r > 1.25f && !own) kx *= 1.25f / r;       /* a full stop does not become a bar */
            float ox = b[0] - at[0] + line + (sh[0] < 0 ? -sh[0] : 0) + (w - kx * (gx1 - gx0)) / 2 - gx0 * kx, oy = b[1] - at[1] + line + (sh[1] < 0 ? -sh[1] : 0) + (float)y1 * ky;
            if (!own) nv = stbtt_GetGlyphShape(&fi, g, &v);
            for (int layer = 0; layer < 3; layer++) {
                float dx = layer ? 0 : sh[0], dy = layer ? 0 : sh[1];
                if ((layer == 0 && !*shade) || (layer == 1 && !*stroke)) continue;
                put(&t, "<path stroke-linejoin=\"round\" fill=\"%s\" d=\"", layer == 0 ? shade : layer == 1 ? stroke : fill);
                #define PX(X, Y) (double)(ox + dx + ((float)(X) + lean * (float)(Y)) * kx), (double)(oy + dy - (float)(Y) * ((Y) < 0 ? hang : ky))
                for (int i = 0; i < nv; i++) switch (v[i].type) {
                    case STBTT_vmove: put(&t, "%sM%.3f %.3f", i ? "Z" : "", PX(v[i].x, v[i].y)); break;
                    case STBTT_vline: put(&t, "L%.3f %.3f", PX(v[i].x, v[i].y)); break;
                    case STBTT_vcurve: put(&t, "Q%.3f %.3f", PX(v[i].cx, v[i].cy)); put(&t, " %.3f %.3f", PX(v[i].x, v[i].y)); break;
                    case STBTT_vcubic: put(&t, "C%.3f %.3f", PX(v[i].cx, v[i].cy)); put(&t, " %.3f %.3f", PX(v[i].cx1, v[i].cy1)); put(&t, " %.3f %.3f", PX(v[i].x, v[i].y)); break;
                }
                #undef PX
                put(&t, "Z\"");
                if (layer < 2 && line > 0) put(&t, " stroke=\"%s\" stroke-width=\"%g\"", layer ? stroke : shade, (double)line * 2);
                put(&t, "/>");
            }
            if (own) free(v); else stbtt_FreeShape(&fi, v);
        }
    }
    put(&t, "</svg>");
    SDL_free(data);
    if (!cells) snprintf(why, nw, "a font needs \"cells\"");
    return t.s;
}
static void add_picture(const char *dir, const char *who, const Json *j, const Json *group, bool screen) {
    const char *svg = json_str(j, "svg", NULL), *ttf = json_str(j, "font", json_str(group, "font", NULL)), *name = svg ? svg : ttf ? ttf : "?";
    char path[1300], why[256] = ""; float at[4] = {0}, page[2] = {0}, clut[2];
    Pic p = {.clut = -1, .bits = screen ? 16 : (int)number(j, group, "bits", 4), .screen = screen, .width = number(j, group, "width", 320), .detail = number(j, group, "detail", 1)};
    if (screen) { if (numbers(json_find(j, "size", J_ARR), at + 2, 2)) p.width = number(j, group, "width", at[2] > 320 ? 512 : 320); else snprintf(why, sizeof why, "\"size\" must be [width, height]"); }
    else if (svg && numbers(json_find(j, "size", J_ARR), at + 2, 2)) {
        p.loose = true;
        if (at[2] > 256 || at[3] > 256) snprintf(why, sizeof why, "\"size\" can be up to [256, 256]");
        else if (!json_str(j, "was", NULL)) snprintf(why, sizeof why, "a picture without a place needs \"was\"");
    }
    else if (!numbers(json_find(j, "page", J_ARR) ? json_find(j, "page", J_ARR) : json_find(group, "page", J_ARR), page, 2) || !numbers(json_find(j, "at", J_ARR), at, 4)) snprintf(why, sizeof why, "it needs \"page\": [0-15, 0-1] and \"at\": [x, y, width, height]");
    if (p.bits != 4 && p.bits != 8 && p.bits != 16) snprintf(why, sizeof why, "\"bits\" must be 4, 8 or 16");
    p.w = (int)at[2]; p.h = (int)at[3];
    p.x = (int)page[0] * 64 * 16 / p.bits + (int)at[0]; p.y = (int)page[1] * 256 + (int)at[1];
    if (!*why && (at[0] < 0 || at[1] < 0 || page[0] < 0 || page[1] < 0 || p.w < 1 || p.h < 1 || p.x + p.w > 1024 * 16 / p.bits || p.y + p.h > 512)) snprintf(why, sizeof why, "it is outside video memory");
    if (numbers(json_find(j, "clut", J_ARR), clut, 2)) p.clut = (int)clut[1] * 64 + (int)clut[0] / 16;
    if (json_get(j, "view") && !numbers(json_get(j, "view"), p.view, 4)) snprintf(why, sizeof why, "\"view\" must be [x, y, width, height]");
    const char *was = json_str(j, "was", NULL);
    if (was) { char *e; p.check = true; p.was = (u32)strtoul(was, &e, 16); if (!*was || *e) p.was = 0; }
    if (strchr(name, '\\') || strstr(name, "..") || *name == '/') snprintf(why, sizeof why, "the file must be in the mod's vectors folder");
    snprintf(path, sizeof path, "%s/vectors/%s", dir, name);
    if (!*why) {
        char *text = svg ? NULL : font_drawing(path, j, group, at, why, sizeof why);
        p.src = svg ? add_source(path, NULL) : text ? add_source(NULL, text) : -1;
        if (p.src < 0 && !*why) snprintf(why, sizeof why, "the file cannot be read");
    }
    if (!*why && n_pics == MAX_PICS) snprintf(why, sizeof why, "there are too many drawings");
    if (*why) { printf("mods: %s: vectors/%s: %s\n", who, name, why); return; }
    snprintf(p.who, sizeof p.who, "%s", who); snprintf(p.file, sizeof p.file, "%s", name);
    if (!pics && !(pics = calloc(MAX_PICS, sizeof *pics))) rs_fatal("out of memory");
    pics[n_pics++] = p;
    n_screens += screen;
    if (p.loose) loose_w[p.w] = loose_h[p.h] = true;
    if (screen || p.loose) return;
    int d = p.bits == 4 ? 0 : p.bits == 8 ? 1 : 2, per = 16 / p.bits;
    for (int y = p.y / 32; y <= (p.y + p.h - 1) / 32; y++) for (int x = p.x / per / 32; x <= (p.x + p.w - 1) / per / 32; x++) {
        if (!(nears = realloc(nears, (n_nears + 1) * sizeof *nears))) rs_fatal("out of memory");
        nears[n_nears] = (Near){near_at[d][y][x], n_pics - 1}; near_at[d][y][x] = n_nears++;
    }
}
void vectors_add(const char *dir, const char *who, bool (*on)(const void *, const char *), const void *mod) {
    char path[1300], err[128];
    snprintf(path, sizeof path, "%s/vectors/index.json", dir);
    if (!SDL_GetPathInfo(path, NULL)) return;
    char *t = SDL_LoadFile(path, NULL);
    Json *all = t ? json_parse(t, err, sizeof err) : NULL;
    if (!all) printf("mods: %s: vectors/index.json: %s\n", who, t ? err : "cannot be read");
    SDL_free(t);
    static const char *const kinds[3] = {"pictures", "fonts", "screens"};
    int before = n_pics;
    for (const Json *g = all && all->kind == J_ARR ? all->child : NULL; g; g = g->next) {
        const char *option = json_str(g, "if", "");
        if (*option && !on(mod, option)) continue;
        for (int k = 0; k < 3; k++) {
            const Json *l = json_find(g, kinds[k], J_ARR);
            for (l = l ? l->child : NULL; l; l = l->next) add_picture(dir, who, l, g, k == 2);
        }
    }
    json_free(all);
    if (n_pics > before) printf("mods: %s: %d drawings\n", who, n_pics - before);
}

/* ---- finding the drawing for a picture ---------------------------------- */
void vectors_touched(int x, int y, int w, int h) {
    for (int i = 0; i < n_pics; i++) {
        Pic *p = &pics[i]; int per = 16 / p->bits;
        if (!p->screen && !p->loose && x * per < p->x + p->w && (x + w) * per > p->x && y < p->y + p->h && y + h > p->y) p->state = UNKNOWN;
    }
    for (int i = 0; i < 64; i++) {
        Seen *p = &seen[i]; int per = p->bits ? 16 / p->bits : 1;
        if (p->bits && x * per < p->x + p->w && (x + w) * per > p->x && y < p->y + p->h && y + h > p->y) p->bits = 0;
    }
}
static u32 hash_at(int bits, int x, int y, int w, int h) {
    for (int i = 0; i < 64; i++) if (seen[i].bits == bits && seen[i].x == x && seen[i].y == y && seen[i].w == w && seen[i].h == h) return seen[i].hash;
    Pic p = {.bits = bits, .x = x, .y = y, .w = w, .h = h};
    Seen *n = &seen[n_seen++ & 63];
    *n = (Seen){bits, x, y, w, h, hash(&p)};
    return n->hash;
}
static bool same(Pic *p) {
    if (p->state != UNKNOWN) return p->state == SAME;
    u32 h = p->check ? hash(p) : 0;
    p->state = !p->check || h == p->was ? SAME : OTHER;
    if (p->state == OTHER && !p->was && !p->told) { printf("mods: %s: vectors/%s: the texels here are \"was\": \"%08X\"\n", p->who, p->file, h); p->told = true; }
    return p->state == SAME;
}
static void show(int i);
static int parts(int i, int from_x, int from_y, VecPart out[2]) {
    int n = 0;
    for (int k = 0; k < 2; k++) {
        const Cell *c = &atlas[slot].cell[i][k];
        if (c->used) out[n++] = (VecPart){k == GLASS, c->solid, (u8)slot, c->layer, c->x - (float)from_x * c->sx, c->y - (float)from_y * c->sy, c->sx, c->sy};
    }
    return n ? n : -1;
}
int vectors_use(const GpuState *s, int u0, int v0, int u1, int v1, VecPart out[2]) {
    if (!ready || s->tw_mx != 255 || s->tw_my != 255) return 0;
    int bits = 4 << s->tp.depth, per = 16 / bits, px = s->tp.x * per, x0 = px + u0, x1 = px + u1, y0 = s->tp.y + v0, y1 = s->tp.y + v1;
    int clut = s->clut_y * 64 + s->clut_x / 16, w = x1 - x0 + 1, h = y1 - y0 + 1;
    if (w > 0 && h > 0 && w <= 256 && h <= 256 && loose_w[w] && loose_h[h]) for (int i = n_pics; i-- > 0;) {
        Pic *p = &pics[i];
        if (!p->loose || p->bits != bits || p->w != w || p->h != h || (p->clut >= 0 && p->clut != clut)) continue;
        u32 now = hash_at(bits, x0, y0, w, h);
        if (now == p->was) return parts(i, u0, v0, out);
        if (!p->was && !p->told) { printf("mods: %s: vectors/%s: the texels here are \"was\": \"%08X\"\n", p->who, p->file, now); p->told = true; }
    }
    for (u32 k = near_at[s->tp.depth][y0 >> 5 & 15][x0 / per >> 5 & 31]; k; k = nears[k].next) {      /* the later mod wins */
        const int i = nears[k].pic; Pic *p = &pics[i];
        if (x0 < p->x || y0 < p->y || x1 >= p->x + p->w || y1 >= p->y + p->h || (p->clut >= 0 && p->clut != clut) || !same(p)) continue;
        return parts(i, p->x - px, p->y - s->tp.y, out);
    }
    return 0;
}
int vectors_screen(int x, int y, int w, int h, VecPart out[2]) {
    if (!ready) return 0;
    for (int i = n_pics; i-- > 0;) {
        Pic *p = &pics[i];
        if (!p->screen || p->w != w || p->h != h) continue;
        p->x = x; p->y = y; p->state = UNKNOWN;
        if (same(p)) { show(i); return parts(i, 0, 0, out); }
    }
    return 0;
}

/* ---- drawing ------------------------------------------------------------ */
typedef struct { Atlas to; SDL_AtomicInt next, done, sent, stop; SDL_Thread *thread[16]; int n, drawn; bool running; char error[256]; } Work;      /* sent: the GPU has it all */
static Work work;
/* Averages areas, colours multiplied by alpha. The picture is ew x eh pixels of the iw x ih there are: the
 * last column and row may be covered in part, which their alpha already says, so they count in full. */
static void shrink(const u8 *in, int iw, int ih, float ew, float eh, u8 *out, int ow, int oh) {
    float *row = calloc((size_t)ow * 4, sizeof(float)), *sum = calloc((size_t)ow * 4, sizeof(float));
    if (!row || !sum) rs_fatal("out of memory");
    float kx = ew / (float)ow, ky = eh / (float)oh;
    for (int y = 0; y < oh; y++) {
        float a = (float)y * ky, b = y == oh - 1 ? (float)ih : a + ky;
        memset(sum, 0, (size_t)ow * 4 * sizeof(float));
        for (int j = (int)a; j < ih && (float)j < b; j++) {
            float wy = fminf(b, (float)j + 1) - fmaxf(a, (float)j);
            const u8 *p = in + (size_t)j * (size_t)iw * 4;
            for (int x = 0; x < ow; x++) {
                float c = (float)x * kx, d = x == ow - 1 ? (float)iw : c + kx;
                for (int i = (int)c; i < iw && (float)i < d; i++) {
                    float w = (fminf(d, (float)i + 1) - fmaxf(c, (float)i)) * wy, al = p[i * 4 + 3];
                    if (al == 0) continue;
                    for (int k = 0; k < 3; k++) sum[x * 4 + k] += p[i * 4 + k] * al / 255 * w;
                    sum[x * 4 + 3] += al * w;
                }
            }
        }
        for (int i = 0; i < ow * 4; i++) out[(size_t)y * (size_t)ow * 4 + (size_t)i] = (u8)fminf(255, sum[i] / (kx * ky) + 0.5f);
    }
    free(row); free(sum);
}
static NSVGimage *clip_of(const char *text) {            /* the clipPath, as a drawing of its own: nanosvg leaves it out. It cuts the whole picture */
    const char *root = strstr(text, "<svg"), *root_end = root ? strchr(root, '>') : NULL, *a = strstr(text, "<clipPath");
    if (!root_end || !a || !strstr(text, "clip-path=")) return NULL;
    const char *from = strchr(a, '>'), *to = strstr(a, "</clipPath>");
    if (!from || !to || from > to) return NULL;
    char *t = NULL;
    if (SDL_asprintf(&t, "%.*s%.*s</svg>", (int)(root_end + 1 - root), root, (int)(to - from - 1), from + 1) < 0) return NULL;
    NSVGimage *im = nsvgParse(t, "px", 96);
    SDL_free(t);
    return im;
}
static bool is_glass(const NSVGshape *s) { return !strncmp(s->id, "glass", 5); }
static void draw(Atlas *to, int i, NSVGrasterizer *r) {
    const Pic *p = &pics[i];
    char *text = SDL_strdup(src[p->src].text);
    NSVGimage *im = text ? nsvgParse(text, "px", 96) : NULL;
    SDL_free(text);
    if (!im) return;
    NSVGimage *clip = clip_of(src[p->src].text);
    float vx = 0, vy = 0, vw = im->width, vh = im->height;
    if (p->view[2] > 0) { vx = p->view[0]; vy = p->view[1]; vw = p->view[2]; vh = p->view[3]; }
    int W = to->cell[i][0].w, H = to->cell[i][0].h;
    for (int part = 0; part < 2 && vw > 0 && vh > 0; part++) {
        int n = 0; bool solid = false;
        for (NSVGshape *s = im->shapes; s; s = s->next) {
            if (s->fill.type == NSVG_PAINT_NONE && s->stroke.type == NSVG_PAINT_NONE) continue;
            bool mine = (is_glass(s) && !p->screen) == (part == GLASS); n += mine; solid |= mine && !strncmp(s->id, "solid", 5);
            s->flags = (unsigned char)((s->flags & ~NSVG_FLAGS_VISIBLE) | (mine ? NSVG_FLAGS_VISIBLE : 0));
        }
        if (!n) continue;
        float k = (float)W * (float)H > 4e6f ? 1.f : 2.f, scale = fmaxf((float)W * k / vw, (float)H * k / vh);     /* one scale for both directions, then shrunk to fit */
        int rw = (int)ceilf(vw * scale - .01f), rh = (int)ceilf(vh * scale - .01f);
        u8 *big = calloc((size_t)rw * (size_t)rh, 4), *px = malloc((size_t)W * (size_t)H * 4);
        if (!big || !px) rs_fatal("out of memory");
        nsvgRasterize(r, im, -vx * scale, -vy * scale, scale, big, rw, rh, rw * 4);
        if (clip) {
            u8 *cut = calloc((size_t)rw * (size_t)rh, 4);
            if (!cut) rs_fatal("out of memory");
            nsvgRasterize(r, clip, -vx * scale, -vy * scale, scale, cut, rw, rh, rw * 4);
            for (size_t j = 3; j < (size_t)rw * (size_t)rh * 4; j += 4) big[j] = (u8)(big[j] * cut[j] / 255);
            free(cut);
        }
        shrink(big, rw, rh, vw * scale, vh * scale, px, W, H);
        free(big);
        to->cell[i][part].px = px; to->cell[i][part].used = true; to->cell[i][part].solid = solid;
    }
    if (clip) nsvgDelete(clip);
    nsvgDelete(im);
}
static bool hand_over(Work *w);
static int SDLCALL draw_some(void *data) {
    Work *w = data;
    NSVGrasterizer *r = nsvgCreateRasterizer();
    for (int i; r && !SDL_GetAtomicInt(&w->stop) && (i = SDL_AddAtomicInt(&w->next, 1)) < n_pics;) if (!pics[i].screen) draw(&w->to, i, r);
    nsvgDeleteRasterizer(r);
    if (SDL_AddAtomicInt(&w->done, 1) < w->n - 1 || SDL_GetAtomicInt(&w->stop)) return 0;
    if (!hand_over(w)) SDL_strlcpy(w->error, SDL_GetError(), sizeof w->error);       /* the last one does this, with a command buffer of its own */
    SDL_SetAtomicInt(&w->sent, 1);
    return 0;
}
static void start(int out_w, int out_h, float aspect) {
    float wide = aspect > 4.f / 3 ? aspect * .75f : 1;   /* a wide picture shows more, not bigger */
    work.to = (Atlas){.out_w = out_w, .out_h = out_h, .aspect = aspect, .size = out_h > 1100 ? 4096 : 2048, .cell = calloc((size_t)n_pics, sizeof *work.to.cell)};
    if (!work.to.cell) rs_fatal("out of memory");
    for (int i = 0; i < n_pics; i++) {
        const Pic *p = &pics[i];
        float kx = (float)out_w / (p->width * wide) * p->detail, ky = (float)out_h / 240 * p->detail, most = (float)work.to.size - 16;
        for (int k = 0; k < 2; k++) {
            Cell *c = &work.to.cell[i][k];
            c->w = (int)SDL_clamp(ceilf((float)p->w * kx), 1, most); c->h = (int)SDL_clamp(ceilf((float)p->h * ky), 1, most);
            c->sx = (float)c->w / (float)p->w; c->sy = (float)c->h / (float)p->h;
        }
    }
    SDL_SetAtomicInt(&work.next, 0); SDL_SetAtomicInt(&work.done, 0); SDL_SetAtomicInt(&work.sent, 0);
    work.n = SDL_clamp(SDL_GetNumLogicalCPUCores() - 2, 1, 16);
    for (int i = 0; i < work.n; i++) if (!(work.thread[i] = SDL_CreateThread(draw_some, "vectors", &work))) draw_some(&work);
    work.running = true;
}
static const Cell *sorting(int i) { return &work.to.cell[i / 2][i % 2]; }
static int by_height(const void *a, const void *b) {      /* ties keep their order, so that every system packs them the same */
    int i = *(const int *)a, j = *(const int *)b, d = sorting(j)->h - sorting(i)->h;
    return d ? d : i - j;
}
static SDL_GPUTexture *make(SDL_GPUDevice *dev, int size, int layers, int levels) {
    SDL_GPUTexture *t = SDL_CreateGPUTexture(dev, &(SDL_GPUTextureCreateInfo){.type = SDL_GPU_TEXTURETYPE_2D_ARRAY, .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
        .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, .width = (Uint32)size, .height = (Uint32)size, .layer_count_or_depth = (Uint32)layers, .num_levels = (Uint32)levels});
    return t;
}
enum { EDGE = 8 };                                       /* the border of a picture goes on this far around it, for the smaller versions */
static void copy_line(u8 *to, const u8 *from, int w) {
    memcpy(to, from, (size_t)w * 4);
    for (int k = 1; k <= EDGE; k++) { memcpy(to - k * 4, from, 4); memcpy(to + (w - 1 + k) * 4, from + (w - 1) * 4, 4); }
}
static void copy(u8 *to, int row, Cell *c) {             /* to: where its first pixel goes; row: pixels in a line there */
    for (int j = -EDGE; j < c->h + EDGE; j++) copy_line(to + (ptrdiff_t)j * row * 4, c->px + (size_t)SDL_clamp(j, 0, c->h - 1) * (size_t)c->w * 4, c->w);
    free(c->px); c->px = NULL;
}

/* ---- full-screen pictures ------------------------------------------------ */
/* One takes up to a quarter of a second to draw, and the game shows it without notice. So a thread draws them all once
 * the other drawings are done. Together they would take hundreds of megabytes, but they are mostly plain, so each is
 * packed: line by line in runs that are as in the line above, of one colour, or of any pixels. */
enum { ABOVE, PLAIN, EACH };                             /* in the top two bits, with the length below; the colour or the pixels follow */
typedef struct { Atlas to; void **packed; SDL_AtomicInt users, stop; } Ahead;
static Ahead *ahead;                                     /* for atlas[slot] */
static u32 *pack(const u32 *p, int w, int h) {
    u32 *o = NULL; size_t n = 0, cap = 0;
    for (int y = 0; y < h; y++, p += w) {
        if (n + 2 * (size_t)w > cap && !(o = realloc(o, (cap = cap * 2 + 2 * (size_t)w) * sizeof *o))) rs_fatal("out of memory");
        size_t each = 0;                                 /* where the run of any pixels began, + 1 */
        for (int x = 0, same, plain; x < w;) {
            for (same = 0; y && x + same < w && p[x + same] == p[x + same - w]; same++) {}
            for (plain = 1; x + plain < w && p[x + plain] == p[x]; plain++) {}
            if (same > 2 && same >= plain) { o[n++] = (u32)same | (u32)ABOVE << 30; x += same; each = 0; }
            else if (plain > 2) { o[n++] = (u32)plain | (u32)PLAIN << 30; o[n++] = p[x]; x += plain; each = 0; }
            else { if (!each) { o[n++] = (u32)EACH << 30; each = n; } o[each - 1]++; o[n++] = p[x++]; }
        }
    }
    u32 *fit = realloc(o, n * sizeof *o);
    return fit ? fit : o;
}
static void unpack(const u32 *k, int w, int h, u8 *to, int row) {       /* to and row: as for copy() */
    u32 *line = malloc((size_t)w * sizeof *line);        /* not read back from `to`, which is memory for the GPU */
    if (!line) rs_fatal("out of memory");
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w;) {
            const int n = (int)(*k & 0x3FFFFFFF), kind = (int)(*k++ >> 30);
            if (kind == PLAIN) { for (int i = 0; i < n; i++) line[x + i] = *k; k++; }
            if (kind == EACH) { memcpy(line + x, k, (size_t)n * sizeof *k); k += n; }
            x += n;
        }
        for (int j = y ? y : -EDGE; j <= (y < h - 1 ? y : y + EDGE); j++) copy_line(to + (ptrdiff_t)j * row * 4, (const u8 *)line, w);
    }
    free(line);
}
static void draw_packed(Ahead *j, Atlas *in, int i) {     /* in: whose cells to use, as each thread needs its own */
    Cell *c = &in->cell[i][SOLID];
    NSVGrasterizer *r = nsvgCreateRasterizer();
    if (r) draw(in, i, r);
    nsvgDeleteRasterizer(r);
    if (!c->used) return;
    u32 *k = pack((const u32 *)(const void *)c->px, c->w, c->h);
    free(c->px); c->px = NULL; c->used = false;
    if (!SDL_CompareAndSwapAtomicPointer(&j->packed[i], NULL, k)) free(k);      /* the other thread was faster */
}
static void leave(Ahead *j) {                            /* the last one clears up */
    if (!SDL_AtomicDecRef(&j->users)) return;
    for (int i = 0; i < n_pics; i++) free(j->packed[i]);
    free(j->packed); free(j->to.cell); free(j);
}
static int SDLCALL draw_ahead(void *data) {
    Ahead *j = data;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    for (int i = 0; i < n_pics && !SDL_GetAtomicInt(&j->stop); i++) if (pics[i].screen && !SDL_GetAtomicPointer(&j->packed[i])) draw_packed(j, &j->to, i);
    leave(j);
    return 0;
}
static void start_ahead(const Atlas *a) {
    if (ahead) { SDL_SetAtomicInt(&ahead->stop, 1); leave(ahead); }
    ahead = calloc(1, sizeof *ahead);
    if (!ahead || !(ahead->packed = calloc((size_t)n_pics, sizeof *ahead->packed)) || !(ahead->to.cell = malloc((size_t)n_pics * sizeof *a->cell))) rs_fatal("out of memory");
    memcpy(ahead->to.cell, a->cell, (size_t)n_pics * sizeof *a->cell);
    SDL_SetAtomicInt(&ahead->users, 2);
    SDL_Thread *t = SDL_CreateThread(draw_ahead, "screens", ahead);
    if (t) SDL_DetachThread(t); else leave(ahead);       /* then each is drawn when it is shown */
}
static void show(int i) {                                /* has a full-screen picture in the atlas */
    Atlas *a = &atlas[slot]; Cell *c = a->cell[i];
    if (c->used) return;
    if (!SDL_GetAtomicPointer(&ahead->packed[i])) draw_packed(ahead, a, i);
    const u32 *packed = SDL_GetAtomicPointer(&ahead->packed[i]);
    if (!packed) return;
    c->used = true;
    int k = a->turn ^= 1, w = c->w + 2 * EDGE, h = c->h + 2 * EDGE;
    if (a->shown[k] >= 0) a->cell[a->shown[k]][SOLID].used = false;
    a->shown[k] = i; c->x = c->y = EDGE; c->layer = (u8)(a->layers - 2 + k);
    SDL_GPUTransferBuffer *tb = SDL_CreateGPUTransferBuffer(gpu, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = (Uint32)(w * h * 4)});
    SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(gpu);
    u8 *m = tb ? SDL_MapGPUTransferBuffer(gpu, tb, false) : NULL;
    if (!m || !cb) rs_fatal("drawings: %s", SDL_GetError());
    unpack(packed, c->w, c->h, m + (EDGE * w + EDGE) * 4, w);
    SDL_UnmapGPUTransferBuffer(gpu, tb);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    SDL_UploadToGPUTexture(cp, &(SDL_GPUTextureTransferInfo){.transfer_buffer = tb, .pixels_per_row = (Uint32)w, .rows_per_layer = (Uint32)h},
                           &(SDL_GPUTextureRegion){.texture = a->tex, .layer = c->layer, .w = (Uint32)w, .h = (Uint32)h, .d = 1}, false);
    SDL_EndGPUCopyPass(cp);
    SDL_GenerateMipmapsForGPUTexture(cb, a->tex);
    SDL_SubmitGPUCommandBuffer(cb);
    SDL_ReleaseGPUTransferBuffer(gpu, tb);
}
static bool hand_over(Work *to) {                        /* packs the results in rows, and gives them to the GPU */
    Atlas *a = &to->to;
    int *order = malloc((size_t)n_pics * 2 * sizeof(int)), n = 0, x = EDGE, y = EDGE, row = 0, layer = 0;
    if (!order) rs_fatal("out of memory");
    for (int i = 0; i < n_pics * 2; i++) if (sorting(i)->used) order[n++] = i;
    qsort(order, (size_t)n, sizeof *order, by_height);
    for (int i = 0; i < n; i++) {
        Cell *c = (Cell *)sorting(order[i]);
        if (x + c->w + EDGE > a->size) { x = EDGE; y += row + 2 * EDGE; row = 0; }
        if (y + c->h + EDGE > a->size) { x = y = EDGE; row = 0; layer++; }
        c->x = (float)x; c->y = (float)y; c->layer = (u8)layer;
        x += c->w + 2 * EDGE; row = SDL_max(row, c->h);
    }
    const int filled = layer + 1;
    a->layers = filled + (n_screens ? 2 : 0); a->shown[0] = a->shown[1] = -1;
    a->tex = make(gpu, a->size, a->layers, 4);
    size_t bytes = (size_t)a->size * (size_t)a->size * 4;
    SDL_GPUTransferBuffer *tb = SDL_CreateGPUTransferBuffer(gpu, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = (Uint32)bytes});
    SDL_GPUCommandBuffer *cb = a->tex && tb ? SDL_AcquireGPUCommandBuffer(gpu) : NULL;
    if (!cb) return false;
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    for (int l = 0, i = 0; l < filled; l++) {
        u8 *m = SDL_MapGPUTransferBuffer(gpu, tb, true);
        if (!m) return false;
        memset(m, 0, bytes);
        for (; i < n && sorting(order[i])->layer == l; i++) {
            Cell *c = (Cell *)sorting(order[i]);
            copy(m + ((size_t)c->y * (size_t)a->size + (size_t)c->x) * 4, a->size, c);
        }
        SDL_UnmapGPUTransferBuffer(gpu, tb);
        SDL_UploadToGPUTexture(cp, &(SDL_GPUTextureTransferInfo){.transfer_buffer = tb, .pixels_per_row = (Uint32)a->size, .rows_per_layer = (Uint32)a->size},
                               &(SDL_GPUTextureRegion){.texture = a->tex, .layer = (Uint32)l, .w = (Uint32)a->size, .h = (Uint32)a->size, .d = 1}, false);
    }
    SDL_EndGPUCopyPass(cp);
    SDL_GenerateMipmapsForGPUTexture(cb, a->tex);
    const bool sent = SDL_SubmitGPUCommandBuffer(cb);
    SDL_ReleaseGPUTransferBuffer(gpu, tb);
    free(order);
    to->drawn = n;
    return sent;
}
static void wait_for_threads(void) { for (int i = 0; i < work.n; i++) if (work.thread[i]) SDL_WaitThread(work.thread[i], NULL); work.running = false; }
static void finish(void) {                               /* swaps the results in */
    const Atlas *a = &work.to;
    wait_for_threads();
    if (*work.error) rs_fatal("drawings: %s", work.error);
    slot = ready ? slot ^ 1 : slot;                      /* pictures already queued still use the other one */
    SDL_ReleaseGPUTexture(gpu, atlas[slot].tex); free(atlas[slot].cell);
    atlas[slot] = *a; ready = true;
    if (n_screens) start_ahead(a);
    rs_log("drawings: %d in %d layers of %d\n", work.drawn, a->layers, a->size);
}
void vectors_prepare(SDL_GPUDevice *dev, int out_w, int out_h, float aspect, bool wait) {
    static int seen_w, seen_h; static u64 since;
    gpu = dev;
    if (!blank) {
        if (!(blank = make(dev, 1, 1, 1))) rs_fatal("texture for drawings: %s", SDL_GetError());
        SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(dev);
        SDL_GPUColorTargetInfo t = {.texture = blank, .load_op = SDL_GPU_LOADOP_CLEAR, .store_op = SDL_GPU_STOREOP_STORE};
        SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cb, &t, 1, NULL));
        SDL_SubmitGPUCommandBuffer(cb);
    }
    if (!n_pics) return;
    if (work.running && (wait || SDL_GetAtomicInt(&work.sent))) finish();
    if (work.running) return;
    if (out_w != seen_w || out_h != seen_h) { seen_w = out_w; seen_h = out_h; since = SDL_GetTicks(); }
    const Atlas *a = &atlas[slot];
    if (ready && a->out_w == out_w && a->out_h == out_h && a->aspect == aspect) return;
    if (ready && !wait && SDL_GetTicks() < since + 300) return;       /* the window is still being resized */
    start(out_w, out_h, aspect);
    if (wait) finish();
}
void vectors_quit(void) { if (work.running) { SDL_SetAtomicInt(&work.stop, 1); wait_for_threads(); } }
SDL_GPUTexture *vectors_atlas(int s) { return atlas[s].tex ? atlas[s].tex : blank; }
