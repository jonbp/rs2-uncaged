#include "ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include "../third_party/stb_truetype.h"
#include "../third_party/nanosvg.h"               /* the code of these two is in vectors.c */
#include "../third_party/nanosvgrast.h"
#pragma clang diagnostic pop
#include "font_title.h"
#include "font_text.h"
#include "button_cross.h"
#include "button_triangle.h"
#include "button_square.h"
#include "button_tab.h"
#include "button_signal_1.h"
#include "button_signal_2.h"
#include "button_signal_3.h"
#include "button_signal_4.h"
#include "button_download.h"
#include "button_exit.h"
#include "flag_europe.h"
#include "flag_usa.h"
#include "logo.h"

static SDL_Renderer *ren;
static float S = 1;                                      /* pixels per unit */
static stbtt_fontinfo font[F_COUNT];

/* ---- shapes ------------------------------------------------------------ */
enum { MAX_POINTS = 256 };
/* Fills the shape half a pixel in and fades out over the pixel around its edge. */
void ui_poly(const SDL_FPoint *p, int n, SDL_FColor c) {
    static SDL_Vertex v[MAX_POINTS * 2]; static int ix[MAX_POINTS * 9];
    if (n < 3 || n > MAX_POINTS) return;
    float area = 0;
    for (int i = 0; i < n; i++) { const SDL_FPoint *a = &p[i], *b = &p[(i + 1) % n]; area += a->x * b->y - b->x * a->y; }
    float side = area > 0 ? 1.f : -1.f;
    int k = 0;
    for (int i = 0; i < n; i++) {
        const SDL_FPoint *a = &p[(i + n - 1) % n], *b = &p[i], *d = &p[(i + 1) % n];
        float ax = b->y - a->y, ay = a->x - b->x, bx = d->y - b->y, by = b->x - d->x, la = hypotf(ax, ay), lb = hypotf(bx, by);
        if (la > 0) { ax /= la; ay /= la; }
        if (lb > 0) { bx /= lb; by /= lb; }
        float mx = ax + bx, my = ay + by, m2 = mx * mx + my * my, f = m2 > 0.2f ? side / m2 : 0;     /* (a+b)/|a+b|^2 is half the miter */
        v[i] = (SDL_Vertex){{b->x * S - mx * f, b->y * S - my * f}, c, {0, 0}};
        v[n + i] = (SDL_Vertex){{b->x * S + mx * f, b->y * S + my * f}, {c.r, c.g, c.b, 0}, {0, 0}};
    }
    for (int i = 2; i < n; i++) { ix[k++] = 0; ix[k++] = i - 1; ix[k++] = i; }
    for (int i = 0; i < n; i++) { int j = (i + 1) % n; ix[k++] = i; ix[k++] = j; ix[k++] = n + j; ix[k++] = i; ix[k++] = n + j; ix[k++] = n + i; }
    SDL_RenderGeometry(ren, NULL, v, n * 2, ix, k);
}
void ui_rect(float x, float y, float w, float h, SDL_FColor c) { ui_poly((SDL_FPoint[4]){{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}, 4, c); }
void ui_slant(float x, float y, float w, float h, SDL_FColor c) {
    enum { STEPS = 6 };
    SDL_FPoint p[4 * STEPS];
    float r = h * 0.08f, right = w - h * UI_LEAN;        /* a rounded rectangle, then leaned over */
    for (int i = 0; i < 4 * STEPS; i++) {
        int k = i / STEPS;                               /* bottom right, bottom left, top left, top right */
        float a = SDL_PI_F / 2 * ((float)k + (float)(i % STEPS) / (STEPS - 1));
        float px = (k == 0 || k == 3 ? right - r : r) + r * cosf(a), py = (k < 2 ? h - r : r) + r * sinf(a);
        p[i] = (SDL_FPoint){x + px + (h - py) * UI_LEAN, y + py};
    }
    ui_poly(p, 4 * STEPS, c);
}
void ui_disc(float x, float y, float r, SDL_FColor c) {
    SDL_FPoint p[MAX_POINTS];
    int n = SDL_clamp((int)(r * S), 24, MAX_POINTS);
    for (int i = 0; i < n; i++) { float a = 2 * SDL_PI_F * (float)i / (float)n; p[i] = (SDL_FPoint){x + r * cosf(a), y + r * sinf(a)}; }
    ui_poly(p, n, c);
}
void ui_line(float x0, float y0, float x1, float y1, float w, SDL_FColor c) {
    float dx = x1 - x0, dy = y1 - y0, l = hypotf(dx, dy);
    if (l <= 0) return;
    float nx = -dy / l * w / 2, ny = dx / l * w / 2;
    ui_poly((SDL_FPoint[4]){{x0 + nx, y0 + ny}, {x1 + nx, y1 + ny}, {x1 - nx, y1 - ny}, {x0 - nx, y0 - ny}}, 4, c);
}
void ui_clip(float x, float y, float w, float h) {
    if (w <= 0) { SDL_SetRenderClipRect(ren, NULL); return; }
    SDL_SetRenderClipRect(ren, &(SDL_Rect){(int)floorf(x * S), (int)floorf(y * S), (int)ceilf(w * S), (int)ceilf(h * S)});
}

/* ---- text ---------------------------------------------------------------- */
enum { ATLAS = 1024, SLOTS = 2048 };
typedef struct { Uint32 key; short x, y, w, h, ox, oy; } Glyph;
static Glyph glyph[SLOTS]; static int n_glyph, shelf_x, shelf_y, shelf_h;
static SDL_Texture *atlas;

static void forget_glyphs(void) { memset(glyph, 0, sizeof glyph); n_glyph = 0; shelf_x = shelf_y = 1; shelf_h = 0; }
static int next_char(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++, more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (more) c &= 0x3F >> more;
    while (more-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 63);
    *s = (const char *)p;
    return c;
}
/* ---- pictures in a text ---- */
enum { ICON = F_COUNT, ICONS = 15 };                     /* in place of a font; the characters 1 to 8, 11, 12, 14 and 15 */
static const struct { const unsigned char *svg; size_t n; } icon_file[ICONS] = {
    {button_cross, sizeof button_cross}, {button_triangle, sizeof button_triangle}, {button_square, sizeof button_square}, {button_tab, sizeof button_tab},
    {button_signal_1, sizeof button_signal_1}, {button_signal_2, sizeof button_signal_2}, {button_signal_3, sizeof button_signal_3}, {button_signal_4, sizeof button_signal_4},
    [10] = {flag_europe, sizeof flag_europe}, [11] = {flag_usa, sizeof flag_usa},
    [13] = {button_download, sizeof button_download}, [14] = {button_exit, sizeof button_exit}};
static NSVGimage *icon[ICONS];
static NSVGimage *parse(const unsigned char *svg, size_t n) {
    char *t = calloc(n + 1, 1);                          /* nanosvg writes into the text, and needs an end */
    NSVGimage *im = NULL;
    if (t) { memcpy(t, svg, n); im = nsvgParse(t, "px", 96); }
    free(t);
    return im;
}
static bool is_icon(int c) { return c >= 1 && c <= ICONS && icon[c - 1]; }
static bool load_icons(void) {
    for (int i = 0; i < ICONS; i++) if (icon_file[i].svg && !icon[i]) {
        icon[i] = parse(icon_file[i].svg, icon_file[i].n);
        if (!icon[i] || icon[i]->height <= 0) return false;
    }
    return true;
}
static int icon_height(int px) { return (int)lroundf((float)px * 1.32f); }      /* a little higher than the letters, around their middle */
static int icon_width(int c, int px) { return (int)ceilf(icon[c - 1]->width / icon[c - 1]->height * (float)icon_height(px)); }
static void rasterize(NSVGimage *im, Uint32 *t, int w, int h) {
    unsigned char *a = calloc((size_t)w * (size_t)h, 4); NSVGrasterizer *r = nsvgCreateRasterizer();
    if (a && r) nsvgRasterize(r, im, 0, 0, (float)h / im->height, a, w, h, w * 4);
    for (int k = 0; k < w * h; k++) t[k] = a ? (Uint32)a[k * 4 + 3] << 24 | (Uint32)a[k * 4] << 16 | (Uint32)a[k * 4 + 1] << 8 | a[k * 4 + 2] : 0;
    nsvgDeleteRasterizer(r); free(a);
}

static const Glyph *get(int f, int px, int index) {      /* f: a font, or ICON */
    Uint32 key = 1u << 31 | (Uint32)f << 28 | (Uint32)px << 16 | (Uint32)index;
    if (n_glyph > SLOTS * 3 / 4) forget_glyphs();
    Uint32 i = key * 0x9E3779B1u >> 21;
    for (; glyph[i].key; i = (i + 1) % SLOTS) if (glyph[i].key == key) return &glyph[i];
    float sc = 0, lean = f == F_TITLE ? UI_LEAN : 0;
    int x0 = 0, x1, y0, y1;
    if (f == ICON) { x1 = icon_width(index, px); y0 = -(int)lroundf((float)px * .364f + (float)icon_height(px) / 2); y1 = y0 + icon_height(px); }
    else {
        int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;          /* in font units, y up */
        sc = stbtt_ScaleForMappingEmToPixels(&font[f], (float)px);
        stbtt_GetGlyphBox(&font[f], index, &bx0, &by0, &bx1, &by1);
        x0 = (int)floorf(((float)bx0 + lean * (float)by0) * sc); x1 = (int)ceilf(((float)bx1 + lean * (float)by1) * sc);
        y0 = (int)floorf((float)-by1 * sc); y1 = (int)ceilf((float)-by0 * sc);
    }
    int w = x1 - x0, h = y1 - y0;
    if (w >= ATLAS - 2 || h >= ATLAS - 2) w = h = 0;
    if (shelf_x + w + 1 > ATLAS) { shelf_x = 1; shelf_y += shelf_h + 1; shelf_h = 0; }
    if (shelf_y + h + 1 > ATLAS) { SDL_FlushRenderer(ren); forget_glyphs(); i = key * 0x9E3779B1u >> 21; }
    Glyph *g = &glyph[i]; n_glyph++;
    *g = (Glyph){key, (short)shelf_x, (short)shelf_y, (short)w, (short)h, (short)x0, (short)y0};
    if (w && h) {
        unsigned char *a = calloc((size_t)w, (size_t)h); Uint32 *t = malloc((size_t)w * (size_t)h * 4);
        if (t && f == ICON) { rasterize(icon[index - 1], t, w, h); SDL_UpdateTexture(atlas, &(SDL_Rect){shelf_x, shelf_y, w, h}, t, w * 4); }
        else if (a && t) {
            stbtt_vertex *v; int n = stbtt_GetGlyphShape(&font[f], index, &v);
            for (int k = 0; k < n; k++) { v[k].x += (short)lroundf(lean * v[k].y); v[k].cx += (short)lroundf(lean * v[k].cy); }
            stbtt__bitmap bm = {w, h, w, a};
            stbtt_Rasterize(&bm, 0.35f, v, n, sc, sc, 0, 0, x0, y0, 1, NULL);
            stbtt_FreeShape(&font[f], v);
            for (int k = 0; k < w * h; k++) t[k] = 0xFFFFFFu | (Uint32)a[k] << 24;
            SDL_UpdateTexture(atlas, &(SDL_Rect){shelf_x, shelf_y, w, h}, t, w * 4);
        }
        free(a); free(t);
        shelf_x += w + 1; if (h > shelf_h) shelf_h = h;
    }
    return g;
}
static float run(Font f, float size, float x, float y, const SDL_FColor *c, const char *s, const char *end) {     /* c NULL: only measure */
    int px = SDL_clamp((int)lroundf(size * S), 4, 400), last = 0;
    float sc = stbtt_ScaleForMappingEmToPixels(&font[f], (float)px), at = x * S, start = at;
    float base = roundf(y * S);
    while (*s && s < end) {
        const int ch = next_char(&s);
        if (is_icon(ch)) {
            if (c) {
                const Glyph *q = get(ICON, px, ch);
                SDL_SetTextureColorModFloat(atlas, 1, 1, 1); SDL_SetTextureAlphaModFloat(atlas, c->a);
                SDL_RenderTexture(ren, atlas, &(SDL_FRect){q->x, q->y, q->w, q->h}, &(SDL_FRect){roundf(at), base + (float)q->oy, q->w, q->h});
            }
            at += (float)icon_width(ch, px); last = 0;
            continue;
        }
        int g = stbtt_FindGlyphIndex(&font[f], ch), adv, lsb;
        stbtt_GetGlyphHMetrics(&font[f], g, &adv, &lsb);
        if (last) at += sc * (float)stbtt_GetGlyphKernAdvance(&font[f], last, g);
        if (c) {
            const Glyph *q = get(f, px, g);
            if (q->w) {
                SDL_FRect src = {q->x, q->y, q->w, q->h}, dst = {roundf(at) + (float)q->ox, base + (float)q->oy, q->w, q->h};
                SDL_SetTextureColorModFloat(atlas, c->r, c->g, c->b); SDL_SetTextureAlphaModFloat(atlas, c->a);
                SDL_RenderTexture(ren, atlas, &src, &dst);
            }
        }
        at += sc * (float)adv; last = g;
    }
    return (at - start) / S;
}
float ui_text(Font f, float size, float x, float y, SDL_FColor c, const char *s) { return run(f, size, x, y, &c, s, s + strlen(s)); }
float ui_width(Font f, float size, const char *s) { return run(f, size, 0, 0, NULL, s, s + strlen(s)); }
float ui_fit(Font f, float size, float max, const char *s, char *out, size_t n) {
    size_t len = strlen(s);
    snprintf(out, n, "%s", s);
    float w = ui_width(f, size, out);
    for (size_t cut = 1; w > max && cut < len; cut++) {
        size_t a = (len - cut) / 2, b = a + cut;         /* s[a, b) goes */
        while (a && (s[a] & 0xC0) == 0x80) a--;
        while (b < len && (s[b] & 0xC0) == 0x80) b++;
        snprintf(out, n, "%.*s…%s", (int)a, s, s + b);
        w = ui_width(f, size, out);
    }
    return w;
}
int ui_wrap(Font f, float size, float x, float y, float width, float line, int max, SDL_FColor c, const char *s) {
    int n = 0;
    while (*s && n < max) {
        const char *end = s, *p = s;
        while (*p && *p != '\n') {                        /* add words while they fit */
            const char *w = p;
            while (*w == ' ') w++;
            while (*w && *w != ' ' && *w != '\n') w++;
            if (end != s && run(f, size, 0, 0, NULL, s, w) > width) break;
            p = end = w;
        }
        run(f, size, x, y, &c, s, end);
        y += line; n++;
        s = end;
        while (*s == ' ') s++;
        if (*s == '\n') s++;
    }
    return n;
}

bool ui_init(SDL_Renderer *r) {
    ren = r;
    if (!stbtt_InitFont(&font[F_TITLE], font_title, 0) || !stbtt_InitFont(&font[F_TEXT], font_text, 0) || !load_icons()) return false;
    atlas = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, ATLAS, ATLAS);
    if (!atlas) return false;
    SDL_SetTextureBlendMode(atlas, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(atlas, SDL_SCALEMODE_NEAREST);
    forget_glyphs();
    return true;
}
/* ---- the logo ------------------------------------------------------------ */
static SDL_Texture *logo_t; static int logo_w; static Uint32 logo_c;
static unsigned shade(SDL_FColor c, float to, float much) {      /* as nanosvg has its colours; to: 0 black, 1 white */
    const float v[3] = {c.r, c.g, c.b}; unsigned o = 255u << 24;
    for (int i = 0; i < 3; i++) o |= (unsigned)lroundf(SDL_clamp(v[i] + (to - v[i]) * much, 0, 1) * 255) << i * 8;
    return o;
}
void ui_logo(float x, float y, float width, SDL_FColor page) {
    static NSVGimage *im;
    static struct { NSVGshape *s; int blue; } part[64]; static int parts;
    if (!im) {
        if (!(im = parse(logo, sizeof logo)) || im->width <= 0) return;
        static const unsigned blue[] = {0xFFE0B45F, 0xFF946000, 0xFF452E0A};      /* light, the Play page's own, dark; red is the lowest byte */
        for (NSVGshape *s = im->shapes; s; s = s->next) for (int k = 0; k < 3; k++) if (s->fill.type == NSVG_PAINT_COLOR && s->fill.color == blue[k] && parts < 64) { part[parts].s = s; part[parts++].blue = k; }
    }
    const int w = (int)lroundf(width * S), h = (int)lroundf(width * S * im->height / im->width);
    const Uint32 c = shade(page, 0, 0);
    if (w < 1 || h < 1) return;
    if (!logo_t || logo_w != w || logo_c != c) {
        Uint32 *t = malloc((size_t)w * (size_t)h * 4);
        if (!t) return;
        const unsigned to[] = {shade(page, 1, .6f), shade(page, 1, .22f), shade(page, 0, .62f)};
        for (int i = 0; i < parts; i++) part[i].s->fill.color = to[part[i].blue];
        rasterize(im, t, w, h);
        if (logo_w != w || !logo_t) { SDL_DestroyTexture(logo_t); logo_t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h); }
        if (logo_t) SDL_UpdateTexture(logo_t, NULL, t, w * 4);
        free(t);
        logo_w = w; logo_c = c;
    }
    if (logo_t) SDL_RenderTexture(ren, logo_t, NULL, &(SDL_FRect){roundf(x * S), roundf(y * S), (float)w, (float)h});
}

void ui_quit(void) { SDL_DestroyTexture(atlas); SDL_DestroyTexture(logo_t); atlas = logo_t = NULL; }
void ui_frame(float scale) { S = scale; SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND); }
