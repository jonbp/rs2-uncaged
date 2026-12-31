#include "overlay.h"
#include "ui.h"
#include <math.h>
#include <stdio.h>

bool g_names = true;
u32 g_overlay_view;

/* Everything is drawn on one picture, in units of 1/720 of the output's height, and only
 * again when a text or the size changes. The parts of that picture then go where they belong. */
enum { SHEET_W = 1200, NAME_W = 240, NAME_H = 40, NOTE_Y = 46, NOTE_H = 32, PANEL_Y = 86, PANEL_W = 640, PANEL_H = 270, SHEET_H = PANEL_Y + PANEL_H };
static char name[OVERLAY_CARS][64], note[400], title[80], text[400];
static BoardRow rows[OVERLAY_CARS]; static int n_rows;
static float name_w[OVERLAY_CARS], note_w, panel_h;
static bool stale = true; static float scale;
static SDL_Surface *sheet; static SDL_Renderer *ren;
static SDL_GPUTexture *tex; static SDL_GPUTransferBuffer *up; static int tex_w, tex_h;

typedef struct { u32 no; bool has[OVERLAY_CARS]; float x[OVERLAY_CARS], y[OVERLAY_CARS], z[OVERLAY_CARS]; } View;
static View views[8];

static void set(char *to, size_t n, const char *s) {
    if (!strncmp(to, s, n)) return;
    snprintf(to, n, "%s", s); stale = true;
}
void overlay_note(const char *s) { set(note, sizeof note, s); }
void overlay_board(const char *t, const BoardRow *r, int n, const char *s) {
    n = SDL_clamp(n, 0, OVERLAY_CARS);
    set(title, sizeof title, t); set(text, sizeof text, s);
    stale |= n != n_rows;
    for (int i = 0; i < n; i++) if (strcmp(rows[i].place, r[i].place) || strcmp(rows[i].name, r[i].name) || strcmp(rows[i].value, r[i].value) || rows[i].mine != r[i].mine) { rows[i] = r[i]; stale = true; }
    n_rows = n;
}
void overlay_panel(const char *t, const char *s) { overlay_board(t, NULL, 0, s); }
void overlay_name(int i, const char *s) { if (i >= 0 && i < OVERLAY_CARS) set(name[i], sizeof name[i], s); }
void overlay_view(void) { g_overlay_view++; views[g_overlay_view & 7] = (View){.no = g_overlay_view}; }
void overlay_mark(int i, float x, float y, float z) {
    View *v = &views[g_overlay_view & 7];
    v->has[i] = true; v->x[i] = x; v->y[i] = y; v->z[i] = z;
}

static const SDL_FColor white = {1, 1, 1, 1}, orange = {.973f, .608f, 0, 1}, shade = {0, 0, 0, .62f}, dark = {0, 0, 0, .78f};
static void draw(void) {
    char fit[400];
    ui_frame(scale);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
    SDL_RenderClear(ren);
    for (int i = 0; i < OVERLAY_CARS; i++) {
        name_w[i] = 0;
        if (!*name[i]) continue;
        const float w = ui_fit(F_TEXT, 19, NAME_W - 40, name[i], fit, sizeof fit), x = (float)(i * NAME_W), mid = x + (w + 34) / 2;
        name_w[i] = w + 34;
        ui_slant(x + 1, 1, w + 32, 28, shade);
        ui_text(F_TEXT, 19, x + 17, 21.5f, white, fit);
        ui_poly((SDL_FPoint[3]){{mid - 7, 31}, {mid + 7, 31}, {mid, 39}}, 3, orange);
    }
    note_w = 0;
    if (*note) {
        const float w = ui_fit(F_TEXT, 17, SHEET_W - 50, note, fit, sizeof fit);
        note_w = w + 42;
        ui_slant(0, NOTE_Y, w + 42, NOTE_H - 2, shade);
        ui_text(F_TEXT, 17, 21, NOTE_Y + 21, white, fit);
    }
    panel_h = 0;
    if (*title || *text) {
        const int lines = ui_wrap(F_TEXT, 19, 0, -1000, PANEL_W - 80, 27, 4, white, text);      /* only counts */
        const float top = *title ? 52 : 16, head = top + (float)n_rows * 30 + (n_rows && *text ? 6 : 0);
        panel_h = head + (*text ? (float)lines * 27 : 0) + 18;
        ui_rect(0, PANEL_Y, PANEL_W, panel_h, dark);
        ui_rect(0, PANEL_Y, 5, panel_h, orange);
        if (*title) ui_text(F_TITLE, 22, 40, PANEL_Y + 40, white, title);
        for (int i = 0; i < n_rows; i++) {
            const BoardRow *r = &rows[i]; const float y = PANEL_Y + top + (float)i * 30 + 21; const SDL_FColor c = r->mine ? orange : white;
            ui_text(F_TEXT, 19, 40, y, c, r->place);
            ui_fit(F_TEXT, 19, PANEL_W - 250, r->name, fit, sizeof fit);
            ui_text(F_TEXT, 19, 80, y, c, fit);
            ui_text(F_TEXT, 19, PANEL_W - 40 - ui_width(F_TEXT, 19, r->value), y, c, r->value);
        }
        ui_wrap(F_TEXT, 19, 40, PANEL_Y + head + 20, PANEL_W - 80, 27, 4, white, text);
    }
    SDL_RenderPresent(ren);
}
void overlay_quit(void) {
    if (ren) { ui_quit(); SDL_DestroyRenderer(ren); SDL_DestroySurface(sheet); }
    ren = NULL; sheet = NULL;
}
SDL_GPUTexture *overlay_prepare(SDL_GPUDevice *dev, SDL_GPUCommandBuffer *cmd, int out_h) {
    bool any = *note || *title || *text;
    for (int i = 0; i < OVERLAY_CARS; i++) any |= *name[i] != 0;
    if (!any) return NULL;
    const float s = SDL_clamp((float)out_h / 720, 0.5f, 4.f);
    if (s != scale || !ren) {
        overlay_quit();
        scale = s; tex_w = (int)ceilf(SHEET_W * s); tex_h = (int)ceilf(SHEET_H * s);
        sheet = SDL_CreateSurface(tex_w, tex_h, SDL_PIXELFORMAT_ARGB8888);
        ren = sheet ? SDL_CreateSoftwareRenderer(sheet) : NULL;
        if (!ren || !ui_init(ren)) { overlay_quit(); return NULL; }
        SDL_ReleaseGPUTexture(dev, tex); SDL_ReleaseGPUTransferBuffer(dev, up);
        tex = SDL_CreateGPUTexture(dev, &(SDL_GPUTextureCreateInfo){.type = SDL_GPU_TEXTURETYPE_2D, .format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
                                                                     .width = (Uint32)tex_w, .height = (Uint32)tex_h, .layer_count_or_depth = 1, .num_levels = 1});
        up = SDL_CreateGPUTransferBuffer(dev, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = (Uint32)(tex_w * tex_h * 4)});
        stale = true;
    }
    if (!tex || !up) return NULL;
    if (stale) {
        draw();
        u8 *to = SDL_MapGPUTransferBuffer(dev, up, true);
        if (!to) return NULL;
        for (int y = 0; y < tex_h; y++) memcpy(to + y * tex_w * 4, (const u8 *)sheet->pixels + y * sheet->pitch, (size_t)tex_w * 4);
        SDL_UnmapGPUTransferBuffer(dev, up);
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
        SDL_UploadToGPUTexture(cp, &(SDL_GPUTextureTransferInfo){.transfer_buffer = up, .pixels_per_row = (Uint32)tex_w}, &(SDL_GPUTextureRegion){.texture = tex, .w = (Uint32)tex_w, .h = (Uint32)tex_h, .d = 1}, true);
        SDL_EndGPUCopyPass(cp);
        stale = false;
    }
    return tex;
}
static OverlayQuad part(float x, float y, float w, float h, float at_x, float at_y, float size, float alpha) {      /* a part of the sheet; where its corner goes; size 1 is as it was drawn */
    const float fw = (float)tex_w / scale, fh = (float)tex_h / scale;
    return (OverlayQuad){at_x, at_y, at_x + w * scale * size, at_y + h * scale * size, x / fw, y / fh, (x + w) / fw, (y + h) / fh, alpha};
}
int overlay_quads(OverlayQuad *q, int max, u32 from, u32 to, float t, int out_w, int out_h, float sx, float sy, float ox) {
    int n = 0;
    const View *a = &views[from & 7], *b = &views[to & 7];
    if (g_names && a->no == from && from) for (int k = 0; k < OVERLAY_CARS && n < max; k++) {
        if (!name_w[k] || !a->has[k]) continue;
        float x = a->x[k], y = a->y[k], z = a->z[k];
        if (b->no == to && b->has[k]) { x += (b->x[k] - x) * t; y += (b->y[k] - y) * t; z += (b->z[k] - z) * t; }
        const float size = SDL_clamp(1.15f - z / 24000, 0.68f, 1.f), alpha = SDL_clamp((30000 - z) / 8000, 0.f, 1.f), px = (x + ox) * sx, py = y * sy;
        const float w = name_w[k] * scale * size, h = NAME_H * scale * size;
        if (alpha <= 0 || px < 0 || px > (float)out_w || py < 0 || py > (float)out_h) continue;
        q[n++] = part((float)(k * NAME_W), 0, name_w[k], NAME_H, SDL_clamp(px - w / 2, 0, fmaxf(0, (float)out_w - w)), fmaxf(0, py - h), size, alpha);
    }
    if (note_w > 0 && n < max) q[n++] = part(0, NOTE_Y, note_w, NOTE_H, roundf(16 * scale), roundf(14 * scale), 1, 1);
    if (panel_h > 0 && n < max) q[n++] = part(0, PANEL_Y, PANEL_W, panel_h, roundf(((float)out_w - PANEL_W * scale) / 2), roundf((float)out_h * 0.56f), 1, 1);
    return n;
}
