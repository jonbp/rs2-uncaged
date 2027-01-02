#include "overlay.h"
#include "ui.h"
#include <math.h>
#include <stdio.h>

bool g_names = true;
u32 g_overlay_view;

/* Everything is drawn on one sheet, in units of 1/720 of the output's height, and each part
 * of it only again when its text or the size changes. The parts then go where they belong. */
enum { NAME_W = 290, NAME_H = 40, SHEET_W = OVERLAY_CARS * NAME_W, NOTE_Y = 46, NOTE_W = 1200, NOTE_H = 32, PANEL_Y = 86, PANEL_W = 640, PANEL_H = 316,
       TITLE_Y = PANEL_Y + PANEL_H, TITLE_W = 400, TITLE_H = 30, SOLID_X = TITLE_W + 4, SOLID = 16, SHEET_H = TITLE_Y + TITLE_H };      /* the title of the picture, and a spot without anything on it */
enum { NOTE = OVERLAY_CARS, PANEL, TITLE, PARTS };       /* the names come first */
static const SDL_Rect place[PARTS] = {{0, 0, NAME_W, NAME_H}, {NAME_W, 0, NAME_W, NAME_H}, {NAME_W * 2, 0, NAME_W, NAME_H}, {NAME_W * 3, 0, NAME_W, NAME_H}, {NAME_W * 4, 0, NAME_W, NAME_H},
                                      {0, NOTE_Y, NOTE_W, NOTE_H}, {0, PANEL_Y, SHEET_W, PANEL_H}, {0, TITLE_Y, SOLID_X + SOLID, TITLE_H}};
static char name[OVERLAY_CARS][64], more[OVERLAY_CARS][16], note[400], title[80], text[400], pic_title[80];
static BoardRow rows[BOARD_ROWS]; static int n_rows; static char head[BOARD_HEADS][16];
static float name_w[OVERLAY_CARS], note_w, panel_w = PANEL_W, panel_h, title_w; static bool low, wide;
static bool stale[PARTS]; static float scale;
static SDL_Surface *sheet; static SDL_Renderer *ren;
static SDL_GPUTexture *tex; static SDL_GPUTransferBuffer *up; static int tex_w, tex_h;
static const u32 *pic; static int pic_w, pic_h; static u32 pic_no, pic_shown; static bool pic_large;
static SDL_GPUTexture *pic_tex; static SDL_GPUTransferBuffer *pic_up;

typedef struct { u32 no; bool has[OVERLAY_CARS]; float x[OVERLAY_CARS], y[OVERLAY_CARS], z[OVERLAY_CARS]; } View;
static View views[8];

static void set(char *to, size_t n, const char *s, int part) {
    if (!strncmp(to, s, n)) return;
    snprintf(to, n, "%s", s); stale[part] = true;
}
void overlay_note(const char *s) { set(note, sizeof note, s, NOTE); }
void overlay_board(const char *t, const char *const heads[BOARD_HEADS], const BoardRow *r, int n, const char *s) {
    n = SDL_clamp(n, 0, BOARD_ROWS);
    for (int i = 0; i < BOARD_HEADS; i++) set(head[i], sizeof head[i], heads ? heads[i] : "", PANEL);
    low = !s; stale[PANEL] |= wide != (heads != NULL); wide = heads;
    set(title, sizeof title, t, PANEL); set(text, sizeof text, s ? s : "", PANEL);
    stale[PANEL] |= n != n_rows;
    for (int i = 0; i < n; i++) if (strcmp(rows[i].place, r[i].place) || strcmp(rows[i].name, r[i].name) || strcmp(rows[i].more, r[i].more) || strcmp(rows[i].lap, r[i].lap) || strcmp(rows[i].score, r[i].score) || strcmp(rows[i].value, r[i].value) || rows[i].mine != r[i].mine) { rows[i] = r[i]; stale[PANEL] = true; }
    n_rows = n;
}
void overlay_panel(const char *t, const char *s) { overlay_board(t, NULL, NULL, 0, s); }
void overlay_name(int i, const char *s, const char *m) { if (i >= 0 && i < OVERLAY_CARS) { set(name[i], sizeof name[i], s, i); set(more[i], sizeof more[i], m, i); } }
void overlay_picture(const char *t, const u32 *px, int w, int h, u32 no, bool large) {
    if (px) set(pic_title, sizeof pic_title, t, TITLE);
    pic = px; pic_w = w; pic_h = h; pic_no = no; pic_large = large;
}
void overlay_view(void) { g_overlay_view++; views[g_overlay_view & 7] = (View){.no = g_overlay_view}; }
void overlay_mark(int i, float x, float y, float z) {
    View *v = &views[g_overlay_view & 7];
    v->has[i] = true; v->x[i] = x; v->y[i] = y; v->z[i] = z;
}

static const SDL_FColor white = {1, 1, 1, 1}, stripe = {1, 1, 1, .06f}, grey = {.72f, .74f, .78f, 1}, orange = {.973f, .608f, 0, 1}, shade = {0, 0, 0, .62f}, dark = {0, 0, 0, .78f}, darker = {.02f, .02f, .03f, .97f};
static void draw_name(int i) {
    char fit[400];
    name_w[i] = 0;
    if (!*name[i]) return;
    const float w = ui_fit(F_TEXT, 19, NAME_W - 110, name[i], fit, sizeof fit), wide = w + (*more[i] ? 8 + ui_width(F_TEXT, 14, more[i]) : 0), x = (float)(i * NAME_W), mid = x + (wide + 34) / 2;
    name_w[i] = wide + 34;
    ui_slant(x + 1, 1, wide + 32, 28, shade);
    ui_text(F_TEXT, 19, x + 17, 21.5f, white, fit);
    ui_text(F_TEXT, 14, x + 25 + w, 21, grey, more[i]);
    ui_poly((SDL_FPoint[3]){{mid - 7, 31}, {mid + 7, 31}, {mid, 39}}, 3, orange);
}
static void draw_note(void) {
    char fit[400];
    note_w = 0;
    if (!*note) return;
    const float w = ui_fit(F_TEXT, 17, NOTE_W - 50, note, fit, sizeof fit);
    note_w = w + 42;
    ui_slant(0, NOTE_Y, w + 42, NOTE_H - 2, shade);
    ui_text(F_TEXT, 17, 21, NOTE_Y + 21, white, fit);
}
static void draw_panel(void) {
    char fit[400];
    panel_h = 0;
    if (!*title && !*text) return;
    const int lines = ui_wrap(F_TEXT, 19, 0, -1000, panel_w - 80, 27, 4, white, text);      /* only counts */
    const float top = *title ? 52 : 16, below = top + (float)n_rows * 30 + (n_rows && *text ? 6 : 0);
    panel_h = SDL_min(below + (*text ? (float)lines * 27 : 0) + 18, PANEL_H);
    ui_rect(0, PANEL_Y, panel_w, panel_h, wide ? darker : dark);      /* a wide one is on top of the game's own numbers */
    ui_rect(0, PANEL_Y, 5, panel_h, orange);
    if (*title) ui_text(F_TITLE, 22, 40, PANEL_Y + 40, white, title);
    const float right[BOARD_HEADS] = {panel_w * .66f, panel_w * .82f, panel_w - 40}, what = wide ? panel_w * .36f : 270;      /* where the columns on the right end, and where "more" begins */
    for (int i = 0; i < BOARD_HEADS; i++) ui_text(F_TEXT, 14, right[i] - ui_width(F_TEXT, 14, head[i]), PANEL_Y + 40, grey, head[i]);
    for (int i = 0; i < n_rows; i++) {
        const BoardRow *r = &rows[i]; const float y = PANEL_Y + top + (float)i * 30 + 21, x = *r->place ? 80 : 40; const SDL_FColor c = r->mine ? orange : white;
        if (wide && !(i & 1)) ui_rect(20, y - 21, panel_w - 40, 30, stripe);      /* helps to follow a line all the way */
        ui_text(F_TEXT, 19, 40, y, c, r->place);
        ui_fit(F_TEXT, 19, (*r->more || wide ? what - 16 : panel_w - 170) - x, r->name, fit, sizeof fit);
        ui_text(F_TEXT, 19, x, y, c, fit);
        ui_fit(F_TEXT, 17, (wide ? right[BOARD_LAP] - 70 : panel_w - 40 - ui_width(F_TEXT, 19, r->value) - 16) - what, r->more, fit, sizeof fit);
        ui_text(F_TEXT, 17, what, y, grey, fit);
        const char *const cell[BOARD_HEADS] = {r->lap, r->score, r->value};
        for (int k = wide ? 0 : BOARD_VALUE; k < BOARD_HEADS; k++) ui_text(F_TEXT, 19, right[k] - ui_width(F_TEXT, 19, cell[k]), y, c, cell[k]);
    }
    ui_wrap(F_TEXT, 19, 40, PANEL_Y + below + 20, panel_w - 80, 27, 4, white, text);
}
static void draw_title(void) {
    char fit[400];
    title_w = ui_fit(F_TEXT, 17, TITLE_W - 50, pic_title, fit, sizeof fit) + 42;
    ui_slant(0, TITLE_Y, title_w, TITLE_H - 2, dark);
    ui_text(F_TEXT, 17, 21, TITLE_Y + 20, white, fit);
    ui_rect(SOLID_X, TITLE_Y, SOLID, SOLID, dark);
}
static SDL_Rect pixels(int part) {                       /* where it is on the sheet */
    const SDL_Rect *r = &place[part];
    const int x = (int)((float)r->x * scale), y = (int)((float)r->y * scale), x1 = SDL_min((int)ceilf((float)(r->x + r->w) * scale), tex_w), y1 = SDL_min((int)ceilf((float)(r->y + r->h) * scale), tex_h);
    return (SDL_Rect){x, y, x1 - x, y1 - y};
}
static void draw(int part) {
    const SDL_Rect r = pixels(part);
    SDL_SetRenderClipRect(ren, &r);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
    SDL_RenderFillRect(ren, &(SDL_FRect){(float)r.x, (float)r.y, (float)r.w, (float)r.h});
    ui_frame(scale);
    if (part < OVERLAY_CARS) draw_name(part); else if (part == NOTE) draw_note(); else if (part == PANEL) draw_panel(); else draw_title();
    SDL_RenderPresent(ren);
}
static void drop_sheet(void) {
    if (ren) { ui_quit(); SDL_DestroyRenderer(ren); SDL_DestroySurface(sheet); }
    ren = NULL; sheet = NULL;
}
void overlay_quit(void) { drop_sheet(); }
static SDL_GPUTexture *new_texture(SDL_GPUDevice *dev, int w, int h) {
    return SDL_CreateGPUTexture(dev, &(SDL_GPUTextureCreateInfo){.type = SDL_GPU_TEXTURETYPE_2D, .format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
                                                                 .width = (Uint32)w, .height = (Uint32)h, .layer_count_or_depth = 1, .num_levels = 1});
}
static SDL_GPUTransferBuffer *new_buffer(SDL_GPUDevice *dev, int w, int h) { return SDL_CreateGPUTransferBuffer(dev, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = (Uint32)(w * h * 4)}); }
static void prepare_picture(SDL_GPUDevice *dev, SDL_GPUCommandBuffer *cmd) {
    static int w, h;
    if (w != pic_w || h != pic_h) {
        SDL_ReleaseGPUTexture(dev, pic_tex); SDL_ReleaseGPUTransferBuffer(dev, pic_up);
        w = pic_w; h = pic_h; pic_tex = new_texture(dev, w, h); pic_up = new_buffer(dev, w, h); pic_shown = pic_no - 1;
    }
    if (pic_shown == pic_no || !pic_tex || !pic_up) return;
    void *to = SDL_MapGPUTransferBuffer(dev, pic_up, true);
    if (!to) return;
    memcpy(to, pic, (size_t)w * (size_t)h * 4);
    SDL_UnmapGPUTransferBuffer(dev, pic_up);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    SDL_UploadToGPUTexture(cp, &(SDL_GPUTextureTransferInfo){.transfer_buffer = pic_up, .pixels_per_row = (Uint32)w}, &(SDL_GPUTextureRegion){.texture = pic_tex, .w = (Uint32)w, .h = (Uint32)h, .d = 1}, true);
    SDL_EndGPUCopyPass(cp);
    pic_shown = pic_no;
}
bool overlay_prepare(SDL_GPUDevice *dev, SDL_GPUCommandBuffer *cmd, int out_w, int out_h) {
    bool any = *note || *title || *text || pic;
    for (int i = 0; i < OVERLAY_CARS; i++) any |= *name[i] != 0;
    if (!any) return false;
    const float s = SDL_clamp((float)out_h / 720, 0.5f, 4.f);
    if (s != scale || !ren) {
        drop_sheet();
        scale = s; tex_w = (int)ceilf(SHEET_W * s); tex_h = (int)ceilf(SHEET_H * s);
        sheet = SDL_CreateSurface(tex_w, tex_h, SDL_PIXELFORMAT_ARGB8888);
        ren = sheet ? SDL_CreateSoftwareRenderer(sheet) : NULL;
        if (!ren || !ui_init(ren)) { drop_sheet(); return false; }
        SDL_ReleaseGPUTexture(dev, tex); SDL_ReleaseGPUTransferBuffer(dev, up);
        tex = new_texture(dev, tex_w, tex_h); up = new_buffer(dev, tex_w, tex_h);
        for (int i = 0; i < PARTS; i++) stale[i] = true;
    }
    const float pw = wide ? SDL_clamp((float)out_w / scale - 28, PANEL_W, SHEET_W) : PANEL_W;
    if (pw != panel_w) { panel_w = pw; stale[PANEL] = true; }
    if (!tex || !up) return false;
    if (pic) prepare_picture(dev, cmd);
    bool some = false;
    for (int i = 0; i < PARTS; i++) some |= stale[i];
    if (!some) return true;
    u8 *to = SDL_MapGPUTransferBuffer(dev, up, true);
    if (!to) return false;
    for (int i = 0; i < PARTS; i++) if (stale[i]) {
        const SDL_Rect r = pixels(i);
        draw(i);
        for (int y = r.y; y < r.y + r.h; y++) memcpy(to + (y * tex_w + r.x) * 4, (const u8 *)sheet->pixels + y * sheet->pitch + r.x * 4, (size_t)r.w * 4);
    }
    SDL_UnmapGPUTransferBuffer(dev, up);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    for (int i = 0; i < PARTS; i++) if (stale[i]) {      /* the rest of the texture stays */
        const SDL_Rect r = pixels(i);
        SDL_UploadToGPUTexture(cp, &(SDL_GPUTextureTransferInfo){.transfer_buffer = up, .offset = (Uint32)((r.y * tex_w + r.x) * 4), .pixels_per_row = (Uint32)tex_w, .rows_per_layer = (Uint32)r.h},
                               &(SDL_GPUTextureRegion){.texture = tex, .x = (Uint32)r.x, .y = (Uint32)r.y, .w = (Uint32)r.w, .h = (Uint32)r.h, .d = 1}, false);
        stale[i] = false;
    }
    SDL_EndGPUCopyPass(cp);
    return true;
}
static OverlayQuad part(float x, float y, float w, float h, float at_x, float at_y, float size, float alpha) {      /* a part of the sheet; where its corner goes; size 1 is as it was drawn */
    const float fw = (float)tex_w / scale, fh = (float)tex_h / scale;
    return (OverlayQuad){tex, at_x, at_y, at_x + w * scale * size, at_y + h * scale * size, x / fw, y / fh, (x + w) / fw, (y + h) / fh, alpha};
}
static int picture_quads(OverlayQuad *q, int out_w, int out_h) {      /* 3 of them */
    const float all_w = (float)out_w / scale, all_h = (float)out_h / scale;
    const float w = pic_large ? SDL_min(SDL_min(all_w - 40, (all_h - 130) * 4 / 3), 860) : SDL_min(300, all_w / 3), h = w * 3 / 4;
    const bool crowded = panel_h > 0 && all_w - w - 14 < (all_w + panel_w) / 2;      /* the panel is in the way, in a narrow window */
    const float x = roundf((pic_large ? (all_w - w) / 2 : all_w - w - 14) * scale), y = roundf((pic_large ? (all_h - h) / 2 + 24 : crowded ? 84 : all_h - h - 14) * scale), x1 = x + roundf(w * scale), y1 = y + roundf(h * scale), edge = roundf(3 * scale);
    q[0] = part(SOLID_X + SOLID / 4, TITLE_Y + SOLID / 4, SOLID / 2, SOLID / 2, 0, 0, 1, 1);
    q[0].x0 = x - edge; q[0].y0 = y - edge; q[0].x1 = x1 + edge; q[0].y1 = y1 + edge;
    q[1] = (OverlayQuad){pic_tex, x, y, x1, y1, 0, 0, 1, 1, 1};
    q[2] = part(0, TITLE_Y, title_w, TITLE_H, x - edge, y - edge - roundf(TITLE_H * scale), 1, 1);
    return 3;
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
    if (pic && pic_tex && n + 3 <= max) n += picture_quads(q + n, out_w, out_h);
    if (note_w > 0 && n < max) q[n++] = part(0, NOTE_Y, note_w, NOTE_H, roundf(16 * scale), roundf(14 * scale), 1, 1);
    if (panel_h > 0 && n < max) q[n++] = part(0, PANEL_Y, panel_w, panel_h, roundf(((float)out_w - panel_w * scale) / 2), roundf(low ? (float)out_h - (panel_h + 14) * scale : (float)out_h * 0.56f), 1, 1);
    return n;
}
