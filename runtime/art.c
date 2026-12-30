#include "art.h"
#include "runtime.h"
#include <math.h>
#include <stdlib.h>

/* ---- reading the archive ------------------------------------------------- */
/* GT20 unpacker, see tools/rs2archive.py. Stops at anything out of bounds. */
typedef struct { const u8 *p, *end; u32 bits; int left; bool bad; } Gt;
static u8 gb(Gt *g) { if (g->p >= g->end) { g->bad = true; return 0; } return *g->p++; }
static void more(Gt *g) { if (g->left) return; u32 w = 0; for (int i = 0; i < 4; i++) w |= (u32)gb(g) << (8 * i); g->bits = w; g->left = 32; }
static u32 bit(Gt *g) { u32 b = g->bits & 1; g->bits >>= 1; g->left--; return b; }
static u8 *unpack(const u8 *d, u32 n, u32 *size) {
    u32 h[4];
    if (n < 20) return NULL;
    memcpy(h, d, 16);
    if (h[0] != 0x30325447 || h[1] > RAM_SIZE || h[3] > n - 16) return NULL;
    u8 *out = malloc(h[1] + 1); u32 at = 0;
    Gt g = {d + 16 + h[3], d + n, 0, 0, false};
    if (!out) return NULL;
    for (more(&g); !g.bad;) {
        u32 dist, len;
        if (!bit(&g)) { if (at >= h[1]) break; out[at++] = gb(&g); more(&g); continue; }
        more(&g);
        if (bit(&g)) {
            u32 w = gb(&g); w |= (u32)gb(&g) << 8;
            dist = 0x2000 - (w >> 3); len = w & 7;
            if (len) len += 2;
            else {
                u32 c = gb(&g);
                if (c & 0x80) dist += 0x2000;
                if ((c & 127) == 1) { *size = at; if (at == h[1] && !g.bad) return out; break; }
                if (c & 127) len = (c & 127) + 2;
                else { len = gb(&g); len |= (u32)gb(&g) << 8; }
            }
        } else {
            dist = 0x100 - gb(&g); len = 2;
            more(&g); if (bit(&g)) len += 2;
            more(&g); if (bit(&g)) len += 1;
        }
        more(&g);
        if (dist > at || len > h[1] - at) break;
        for (; len; len--, at++) out[at] = out[at - dist];
    }
    free(out);
    return NULL;
}
static u32 (*idx)[4]; static int n_idx, img;
typedef struct { float *px; int w, h; } Image;            /* RGB, 0-1 */
static bool load_tim(int entry, int w, int h, Image *o) { /* a 16-bit TIM of the given size */
    if (entry >= n_idx) return false;
    const u32 *e = idx[entry];
    u8 *raw = e[1] && e[1] <= RAM_SIZE ? malloc(e[1]) : NULL, *d = NULL;
    u32 n = 0;
    if (raw && disc_read_data(img + (int)(e[0] / 2048), raw, e[1])) {
        if (e[1] == e[2]) { d = raw; n = e[1]; raw = NULL; } else d = unpack(raw, e[1], &n);
    }
    free(raw);
    u16 q[2];
    bool ok = d && n >= 20 + (u32)(w * h) * 2 && d[0] == 0x10 && (d[4] & 15) == 2;
    if (ok) { memcpy(q, d + 16, 4); ok = q[0] == w && q[1] == h && (o->px = malloc((size_t)(w * h) * 3 * sizeof(float))); }
    if (ok) {
        o->w = w; o->h = h;
        for (int i = 0; i < w * h; i++) { u16 c; memcpy(&c, d + 20 + i * 2, 2); for (int k = 0; k < 3; k++) o->px[i * 3 + k] = (float)(c >> (5 * k) & 31) / 31.f; }
    }
    free(d);
    return ok;
}

/* ---- pictures --------------------------------------------------------------- */
/* Where things are in the 320x256 loading screens. */
#define RING_X 217.8f
#define RING_Y 80.9f
#define RING_R 108.1f
#define LOGO_SCALE 0.374f                                /* the logo there, compared to entry 30 */
#define LOGO_X 127.f
#define LOGO_Y 74.1f
static Image logo; static bool ready;

static float cubic(float t, float a, float b, float c, float d) { return b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a))); }
static float sample(const float *p, int stride, int w, int h, float x, float y) {     /* smooth enlargement of one channel */
    x -= 0.5f; y -= 0.5f;
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - (float)ix, fy = y - (float)iy, r[4];
    for (int j = 0; j < 4; j++) {
        const float *q = p + (size_t)SDL_clamp(iy + j - 1, 0, h - 1) * (size_t)(w * stride);
        #define AT(i) q[SDL_clamp(ix + (i), 0, w - 1) * stride]
        r[j] = cubic(fx, AT(-1), AT(0), AT(1), AT(2));
    }
    return cubic(fy, r[0], r[1], r[2], r[3]);
}
static float unit(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static u32 argb(float a, const float c[3]) { u32 v = (u32)(a * 255 + .5f) << 24; for (int k = 0; k < 3; k++) v |= (u32)(unit(c[k]) * 255 + .5f) << (16 - 8 * k); return v; }
static SDL_Texture *upload(SDL_Renderer *r, const u32 *px, int w, int h) {
    SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (t) { SDL_UpdateTexture(t, NULL, px, w * 4); SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND); SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR); }
    return t;
}

/* Brightness of a loading screen, with the logo that is part of the picture painted
 * over: the pixels under it are filled in from those around it. */
static float *photo(int entry, float colour[3]) {
    static float *cache[32]; static float field[32][3];
    if (entry < 5 || entry > 18) return NULL;
    if (!cache[entry]) {
        Image im;
        if (!load_tim(entry, 320, 256, &im)) return NULL;
        float *l = malloc(320 * 256 * sizeof(float)); static bool hole[256][320];
        if (!l) { free(im.px); return NULL; }
        memcpy(field[entry], &im.px[(250 * 320 + 300) * 3], sizeof field[0]);
        for (int i = 0; i < 320 * 256; i++) l[i] = (im.px[i * 3] + im.px[i * 3 + 1] + im.px[i * 3 + 2]) / 3;
        memset(hole, 0, sizeof hole);
        for (int y = 2; y < 254; y++) for (int x = 2; x < 318; x++) {
            float lx = ((float)x + .5f - LOGO_X) / LOGO_SCALE, ly = ((float)y + .5f - LOGO_Y) / LOGO_SCALE, m = 0;
            if (lx < -9 || ly < -9 || lx > (float)logo.w + 9 || ly > (float)logo.h + 9) continue;
            for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) {               /* a little more than the logo covers */
                float sx = lx + (float)i * 3, sy = ly + (float)j * 3;
                if (sx >= 0 && sy >= 0 && sx < (float)logo.w && sy < (float)logo.h) m = fmaxf(m, logo.px[((int)sy * logo.w + (int)sx) * 3]);
            }
            hole[y][x] = m > 0.12f;
            if (hole[y][x]) l[y * 320 + x] = 0.35f;
        }
        for (int n = 0; n < 200; n++) for (int y = 2; y < 254; y++) for (int x = 2; x < 318; x++) if (hole[y][x]) { float *p = &l[y * 320 + x]; *p = (p[-1] + p[1] + p[-320] + p[320]) / 4; }
        free(im.px);
        cache[entry] = l;
    }
    memcpy(colour, field[entry], sizeof field[0]);
    return cache[entry];
}
SDL_FColor art_colour(int entry) { float c[3] = {0.05f, 0.35f, 0.55f}; if (ready) photo(entry, c); return (SDL_FColor){c[0], c[1], c[2], 1}; }

typedef struct { u32 *out; int size; bool shade; float dot; const float *lum; const float *colour; SDL_AtomicInt row; } Print;
static int SDLCALL print_rows(void *data) {
    Print *p = data;
    int D = p->size; float R = (float)D / 2, S = RING_R / R, k = 2 * SDL_PI_F * 0.70711f / p->dot;
    float dark[3], light[3];
    for (int i = 0; i < 3; i++) { dark[i] = p->colour[i] * 0.16f; light[i] = p->colour[i] + (1 - p->colour[i]) * 0.6f; }
    for (int y; (y = SDL_AddAtomicInt(&p->row, 1)) < D;) for (int x = 0; x < D; x++) {
        float dx = (float)x + .5f - R, dy = (float)y + .5f - R, d2 = dx * dx + dy * dy;
        if (d2 > (R + 1) * (R + 1)) { p->out[y * D + x] = 0; continue; }
        float v = sample(p->lum, 1, 320, 256, RING_X + dx * S, RING_Y + dy * S);
        if (p->shade) {                                  /* darker behind the logo, so that it reads on any photo */
            float a = fabsf(RING_Y + dy * S - (LOGO_Y + 49 * LOGO_SCALE)) / 34;
            if (a < 1) { a = 1 - a * a * (3 - 2 * a); v *= 1 - .62f * a; }
        }
        float screen = .5f - .25f * (cosf((dx + dy) * k) + cosf((dx - dy) * k));        /* round dots on a grid at 45 degrees */
        float ink = unit((v - screen) * p->dot * .55f + .5f), body = unit(v * 1.5f), c[3];
        for (int i = 0; i < 3; i++) { float t = dark[i] + (p->colour[i] * .9f - dark[i]) * body; c[i] = t + (light[i] - t) * ink; }
        p->out[y * D + x] = argb(unit(R - sqrtf(d2)), c);
    }
    return 0;
}
SDL_Texture *art_photo(SDL_Renderer *r, int entry, int D, float dot, bool shade) {
    float c[3];
    const float *l = ready ? photo(entry, c) : NULL;
    u32 *px = l && D > 0 ? malloc((size_t)D * (size_t)D * 4) : NULL;
    if (!px) return NULL;
    Print p = {.out = px, .size = D, .shade = shade, .dot = dot, .lum = l, .colour = c};
    SDL_Thread *th[7]; int n = SDL_clamp(SDL_GetNumLogicalCPUCores() - 1, 0, 7);
    for (int i = 0; i < n; i++) th[i] = SDL_CreateThread(print_rows, "print", &p);
    print_rows(&p);
    for (int i = 0; i < n; i++) SDL_WaitThread(th[i], NULL);
    SDL_Texture *t = upload(r, px, D, D);
    free(px);
    return t;
}
SDL_Texture *art_logo(SDL_Renderer *r, int w) {
    if (!ready || w < 8) return NULL;
    int h = w * logo.h / logo.w; float s = (float)logo.w / (float)w;
    u32 *px = malloc((size_t)w * (size_t)h * 4);
    if (!px) return NULL;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float sx = ((float)x + .5f) * s, sy = ((float)y + .5f) * s;
        float a = unit((sample(logo.px, 3, logo.w, logo.h, sx, sy) - .5f) * 1.6f / s + .5f);        /* red is full in both of its colours */
        const float *q = &logo.px[(SDL_min((int)sy, logo.h - 1) * logo.w + SDL_min((int)sx, logo.w - 1)) * 3];
        static const float white[3] = {1, 1, 1}, orange[3] = {.973f, .608f, 0};
        px[y * w + x] = argb(a, q[2] < q[0] * .55f ? orange : white);
    }
    SDL_Texture *t = upload(r, px, w, h);
    free(px);
    return t;
}

bool art_ready(void) { return ready; }
bool art_open(const char *cue, char *why, size_t n) {
    int lba; u32 size;
    if (!disc_open(cue)) { ready = false; snprintf(why, n, "%s", disc_error()); return false; }
    if (!disc_find("SCES_019.22", &lba, &size)) { ready = false; snprintf(why, n, "This is not the European Rollcage Stage II disc (SCES-01922)."); return false; }
    *why = 0;
    if (disc_track_count() < 13) snprintf(why, n, "The music tracks are missing from this disc image. The game runs without music.");
    if (ready) return true;                              /* the same disc, perhaps from another place: pictures are loaded already */
    if (!disc_find("SPEED.IDX", &lba, &size) || !(idx = calloc(1, (size + 2047) & ~2047u)) || !disc_read_data(lba, idx, size)) return true;
    n_idx = (int)(size / 16);
    if (!disc_find("SPEED.IMG", &img, &size)) return true;
    ready = load_tim(30, 482, 98, &logo);
    return true;
}
