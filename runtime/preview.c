/* A picture is cut into blocks of 16 by 16 pixels, and each is packed by itself, much like in a
 * JPEG file: brightness and colour apart, colour at half the size, as cosine waves, with less
 * care for the finer ones. The host remembers in which picture each block last changed. So
 * everybody gets just what is new since their last picture, however long ago that was. */
#include "preview.h"
#include "runtime.h"
#include <SDL3/SDL.h>
#include <math.h>
#include <stdlib.h>

enum { ACROSS = PREVIEW_W / 16, DOWN = PREVIEW_H / 16, BLOCKS = ACROSS * DOWN, ROOM = 640, HEAD = 4 };      /* most bytes of a block; its place and size */
static const u8 zigzag[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
                              35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static float wave[8][8], coarse[2][64];                  /* the cosines; how exactly each wave is kept, for brightness and for colour */
static void set_up(void) {
    if (wave[0][0] > 0) return;
    for (int k = 0; k < 8; k++) for (int x = 0; x < 8; x++) wave[k][x] = (k ? .5f : .35355339f) * cosf((float)((2 * x + 1) * k) * 3.14159265f / 16);
    for (int i = 0; i < 64; i++) { const float f = (float)(i / 8 + i % 8); coarse[0][i] = 5 + 3 * f; coarse[1][i] = 7 + 6 * f; }
}
static void times(const float a[8][8], const float b[8][8], float out[8][8]) {
    for (int i = 0; i < 8; i++) {
        float row[8] = {0};
        for (int k = 0; k < 8; k++) for (int j = 0; j < 8; j++) row[j] += a[i][k] * b[k][j];
        memcpy(out[i], row, sizeof row);
    }
}
static void turned(const float a[8][8], float out[8][8]) { for (int i = 0; i < 8; i++) for (int j = 0; j < 8; j++) out[j][i] = a[i][j]; }

/* ---- bits: a number is as many zeros as it has digits after the first, then the number plus one ------ */
typedef struct { u8 *p; size_t bit, end; } Bits;
static void put(Bits *b, u32 v, int n) {
    while (n--) { if (b->bit < b->end) { u8 *p = &b->p[b->bit >> 3]; if (!(b->bit & 7)) *p = 0; *p |= (u8)((v >> n & 1) << (7 - (b->bit & 7))); } b->bit++; }
}
static u32 get(Bits *b) { const u32 v = b->bit < b->end ? b->p[b->bit >> 3] >> (7 - (b->bit & 7)) & 1 : 1; b->bit++; return v; }      /* after the end: ones, which end everything */
static void put_number(Bits *b, u32 v) { int n = 0; while ((v + 1) >> (n + 1)) n++; put(b, 0, n); put(b, v + 1, n + 1); }
static u32 get_number(Bits *b) {
    int n = 0; u32 v = 1;
    while (n < 16 && !get(b)) n++;
    for (int i = 0; i < n; i++) v = v << 1 | get(b);
    return v - 1;
}
static void put_signed(Bits *b, int v) { put_number(b, v > 0 ? (u32)v * 2 - 1 : (u32)-v * 2); }
static int get_signed(Bits *b) { const u32 v = get_number(b); return v & 1 ? (int)(v / 2 + 1) : -(int)(v / 2); }

/* ---- the host ------------------------------------------------------------------------------------- */
static u8 packed[BLOCKS][ROOM]; static u16 size[BLOCKS]; static u32 changed[BLOCKS], number;
static void pack_8x8(Bits *b, const float px[8][8], int kind, int *before) {
    float t[8][8], back[8][8];
    turned(wave, back); times(wave, px, t); times(t, back, t);
    const int first = (int)lroundf(t[0][0] / 8);
    put_signed(b, first - *before); *before = first;
    int gap = 0;
    for (int i = 1; i < 64; i++) {
        const int z = zigzag[i], v = (int)(t[z / 8][z % 8] / coarse[kind][z]);      /* towards 0: that saves more than it harms */
        if (!v || b->bit > b->end - 400) { gap++; continue; }
        put_number(b, (u32)gap + 1); put_number(b, (u32)abs(v) - 1); put(b, v < 0, 1);
        gap = 0;
    }
    put_number(b, 0);
}
static void shrink(const u32 *from, int w, int h, float (*to)[PREVIEW_W][3]) {      /* each pixel is the average of the area it covers */
    static u32 sum[PREVIEW_W][3]; static int first[PREVIEW_W + 1];
    for (int x = 0; x <= PREVIEW_W; x++) first[x] = x * w * 16 / PREVIEW_W;      /* in sixteenths of a pixel */
    for (int y = 0; y < PREVIEW_H; y++) {
        const int y0 = y * h * 16 / PREVIEW_H, y1 = (y + 1) * h * 16 / PREVIEW_H;
        memset(sum, 0, sizeof sum);
        for (int v = y0 >> 4; v << 4 < y1 && v < h; v++) {
            const u32 tall = (u32)(SDL_min(y1, (v + 1) << 4) - SDL_max(y0, v << 4));
            for (int x = 0; x < PREVIEW_W; x++) for (int u = first[x] >> 4; u << 4 < first[x + 1] && u < w; u++) {
                const u32 c = from[v * w + u], n = tall * (u32)(SDL_min(first[x + 1], (u + 1) << 4) - SDL_max(first[x], u << 4));
                sum[x][0] += (c >> 16 & 255) * n; sum[x][1] += (c >> 8 & 255) * n; sum[x][2] += (c & 255) * n;
            }
        }
        for (int x = 0; x < PREVIEW_W; x++) {
            const float area = 1.f / (float)SDL_max((y1 - y0) * (first[x + 1] - first[x]), 1);
            for (int k = 0; k < 3; k++) to[y][x][k] = (float)sum[x][k] * area;
        }
    }
}
u32 preview_take(void) {
    static u32 shown[512 * 1024]; static float px[PREVIEW_H][PREVIEW_W][3];
    int w, h;
    set_up();
    gpu_screenshot(shown, &w, &h);
    if (w < 1 || h < 1) return number;
    shrink(shown, w, h, px);
    number++;
    for (int i = 0; i < BLOCKS; i++) {
        const int bx = i % ACROSS * 16, by = i / ACROSS * 16;
        float bright[4][8][8], colour[2][8][8] = {0};
        for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
            const float *c = px[by + y][bx + x], l = .299f * c[0] + .587f * c[1] + .114f * c[2];
            bright[y / 8 * 2 + x / 8][y % 8][x % 8] = l - 128;
            colour[0][y / 2][x / 2] += (c[2] - l) * .141f; colour[1][y / 2][x / 2] += (c[0] - l) * .17825f;      /* a quarter of blue and red */
        }
        u8 now[ROOM]; Bits b = {now, 0, ROOM * 8}; int before[3] = {0};
        for (int k = 0; k < 6; k++) pack_8x8(&b, k < 4 ? bright[k] : colour[k - 4], k > 3, &before[k < 4 ? 0 : k - 3]);
        const u16 n = (u16)SDL_min((b.bit + 7) / 8, (size_t)ROOM);
        if (n == size[i] && !memcmp(now, packed[i], n)) continue;
        memcpy(packed[i], now, n); size[i] = n; changed[i] = number;
    }
    return number;
}
size_t preview_pack(u32 since, int *next, u8 *out, size_t max) {
    size_t n = 0; int i = *next;
    for (; i < BLOCKS; i++) {
        if (changed[i] <= since) continue;
        if (n + HEAD + size[i] > max) { *next = i; return n; }
        out[n] = (u8)i; out[n + 1] = (u8)(i >> 8); out[n + 2] = (u8)size[i]; out[n + 3] = (u8)(size[i] >> 8);
        memcpy(out + n + HEAD, packed[i], size[i]);
        n += HEAD + size[i];
    }
    *next = -1;
    return n;
}

/* ---- those who wait --------------------------------------------------------------------------------- */
static u32 picture[PREVIEW_H * PREVIEW_W];
const u32 *preview_pixels(void) { return picture; }
static void unpack_8x8(Bits *b, float px[8][8], int kind, int *before) {
    float t[8][8] = {0}, back[8][8], half[8][8];
    *before += get_signed(b);                            /* at most 65536 more each time: the sum cannot overflow */
    t[0][0] = (float)*before * 8;
    for (int i = 0;;) {
        const u32 gap = get_number(b);
        if (!gap || (i += (int)gap) > 63) break;
        const int z = zigzag[i]; const float v = ((float)get_number(b) + 1.4f) * coarse[kind][z];
        t[z / 8][z % 8] = get(b) ? -v : v;
    }
    turned(wave, back); times(back, t, half); times(half, wave, px);
}
static u32 level(float v) { return (u32)SDL_clamp(v + .5f, 0.f, 255.f); }
void preview_unpack(const u8 *d, size_t n) {
    set_up();
    while (n >= HEAD) {
        const int i = d[0] | d[1] << 8; const size_t k = d[2] | (size_t)d[3] << 8;
        d += HEAD; n -= HEAD;
        if (k > n || i >= BLOCKS) return;
        Bits b = {(u8 *)(uintptr_t)d, 0, k * 8};
        float bright[4][8][8], colour[2][8][8]; int before[3] = {0};
        for (int q = 0; q < 6; q++) unpack_8x8(&b, q < 4 ? bright[q] : colour[q - 4], q > 3, &before[q < 4 ? 0 : q - 3]);
        for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
            const float l = bright[y / 8 * 2 + x / 8][y % 8][x % 8] + 128, blue = l + colour[0][y / 2][x / 2] * 1.773f, red = l + colour[1][y / 2][x / 2] * 1.4025f;
            picture[(i / ACROSS * 16 + y) * PREVIEW_W + i % ACROSS * 16 + x] = 0xFF000000u | level(red) << 16 | level((l - .299f * red - .114f * blue) / .587f) << 8 | level(blue);
        }
        d += k; n -= k;
    }
}
