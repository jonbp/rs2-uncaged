/* Pictures in place of the game's textures.
 *
 * Like the drawings in vectors.c, each stands for a rectangle of texels in video memory and is
 * only used while exactly those are there. But tracks have hundreds of textures, with the same
 * places used for something else on the next track, and the same texels in other colours. So
 * they are known by their colours, a file is read when its texture arrives in video memory,
 * and it makes room again for others when that is gone.
 *
 * Every picture has a layer of its own in an array texture, with all its smaller versions.
 * Nothing next to it can shine through at its edges that way, however far away or slanted it is. */
#include "textures.h"
#include "render.h"
#include "json.h"
#include <stdlib.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 2048
#include "../third_party/stb_image.h"
#pragma clang diagnostic pop

enum { SMALLEST = 5, ARRAYS = 7, MAX_LAYERS = 2048, IDLE = 120 };      /* arrays of 32x32 to 2048x2048; IDLE: frames after which a layer may be used again */
enum { UNKNOWN, SAME, OTHER };
enum { AWAY, WANTED, READING, HERE, BROKEN };
typedef struct {
    char *path; char who[64], file[64];
    int bits, x, y, w, h, clut; u32 was;                 /* texels, counted across all of video memory; clut: y * 64 + x / 16 */
    u8 state, load; bool glass, whole, told;
    u8 *px; int array, layer; u64 used;
} Tex;
static Tex *texs; static int n_texs; static u32 cap_texs;
static bool changed, wanted;                             /* some state is UNKNOWN; some load is WANTED */
static struct { SDL_GPUTexture *tex; int layers; int *holds; } arrays[ARRAYS];       /* holds: whose picture each layer has, or -1 */
static u64 now;                                          /* counts pictures shown */
static SDL_GPUDevice *gpu;
/* The textures in each part of video memory, by depth, 32 rows, 32 words: the later ones first, 0: no more. */
typedef struct { u32 next; int tex; } Near;
static Near *nears; static u32 n_nears = 1; static u32 near_at[3][16][32];

/* ---- reading the index ------------------------------------------------- */
static void add_texture(const char *dir, const char *who, const Json *j, const Json *group) {
    const char *png = json_str(j, "png", "?"), *was = json_str(j, "was", NULL);
    char path[1300], why[128] = "", *end = NULL; float at[4] = {0}, page[2] = {0}, clut[2] = {0};
    Tex t = {.bits = (int)json_number_in(j, group, "bits", 4), .layer = -1};
    if (!json_numbers(json_find(j, "page", J_ARR) ? json_find(j, "page", J_ARR) : json_find(group, "page", J_ARR), page, 2) || !json_numbers(json_find(j, "at", J_ARR), at, 4)) snprintf(why, sizeof why, "it needs \"page\": [0-15, 0-1] and \"at\": [x, y, width, height]");
    if (t.bits != 4 && t.bits != 8 && t.bits != 16) snprintf(why, sizeof why, "\"bits\" must be 4, 8 or 16");
    else if (t.bits != 16 && !json_numbers(json_find(j, "clut", J_ARR) ? json_find(j, "clut", J_ARR) : json_find(group, "clut", J_ARR), clut, 2)) snprintf(why, sizeof why, "it needs \"clut\": [x, y]");
    if (!was) snprintf(why, sizeof why, "it needs \"was\"");
    t.w = (int)at[2]; t.h = (int)at[3];
    t.x = (int)page[0] * 64 * 16 / (t.bits ? t.bits : 16) + (int)at[0]; t.y = (int)page[1] * 256 + (int)at[1];
    if (!*why && (at[0] < 0 || at[1] < 0 || page[0] < 0 || page[1] < 0 || t.w < 1 || t.h < 1 || t.w > 256 || t.h > 256 || t.x + t.w > 1024 * 16 / t.bits || t.y + t.h > 512 ||
                  clut[0] < 0 || clut[1] < 0 || clut[0] + (t.bits == 8 ? 256 : 16) > 1024 || clut[1] > 511)) snprintf(why, sizeof why, "it is outside video memory");
    t.clut = (int)clut[1] * 64 + (int)clut[0] / 16;
    if (was) { t.was = (u32)strtoul(was, &end, 16); if (!*was || *end) t.was = 0; }
    if (strchr(png, '\\') || strstr(png, "..") || *png == '/') snprintf(why, sizeof why, "the file must be in the mod's textures folder");
    snprintf(path, sizeof path, "%s/textures/%s", dir, png);
    if (!*why && t.was && !SDL_GetPathInfo(path, NULL)) snprintf(why, sizeof why, "the file is not there");
    if (*why) { printf("mods: %s: textures/%s: %s\n", who, png, why); return; }
    snprintf(t.who, sizeof t.who, "%s", who); snprintf(t.file, sizeof t.file, "%s", png);
    if (!(t.path = SDL_strdup(path))) rs_fatal("out of memory");
    if ((u32)n_texs == cap_texs && !(texs = realloc(texs, (cap_texs = cap_texs ? cap_texs * 2 : 256) * sizeof *texs))) rs_fatal("out of memory");
    texs[n_texs++] = t; changed = true;
    const int d = t.bits == 4 ? 0 : t.bits == 8 ? 1 : 2, per = 16 / t.bits;
    for (int y = t.y / 32; y <= (t.y + t.h - 1) / 32; y++) for (int x = t.x / per / 32; x <= (t.x + t.w - 1) / per / 32; x++) {
        if (!(nears = realloc(nears, (n_nears + 1) * sizeof *nears))) rs_fatal("out of memory");
        nears[n_nears] = (Near){near_at[d][y][x], n_texs - 1}; near_at[d][y][x] = n_nears++;
    }
}
void textures_add(const char *dir, const char *who, bool (*on)(const void *, const char *), const void *mod) {
    char path[1300], err[128];
    snprintf(path, sizeof path, "%s/textures/index.json", dir);
    if (!SDL_GetPathInfo(path, NULL)) return;
    char *text = SDL_LoadFile(path, NULL);
    Json *all = text ? json_parse(text, err, sizeof err) : NULL;
    if (!all) printf("mods: %s: textures/index.json: %s\n", who, text ? err : "cannot be read");
    SDL_free(text);
    const int before = n_texs;
    for (const Json *g = all && all->kind == J_ARR ? all->child : NULL; g; g = g->next) {
        const char *option = json_str(g, "if", "");
        if (*option && !on(mod, option)) continue;
        const Json *l = json_find(g, "textures", J_ARR);
        for (l = l ? l->child : NULL; l; l = l->next) add_texture(dir, who, l, g);
    }
    json_free(all);
    if (n_texs > before) printf("mods: %s: %d textures\n", who, n_texs - before);
}

/* ---- finding the picture for a texture ----------------------------------- */
void textures_touched(int x, int y, int w, int h) {
    for (int i = 0; i < n_texs; i++) {
        Tex *t = &texs[i]; const int per = 16 / t->bits, cx = t->clut % 64 * 16, cy = t->clut / 64, cw = t->bits == 4 ? 16 : t->bits == 8 ? 256 : 0;
        if ((x * per < t->x + t->w && (x + w) * per > t->x && y < t->y + t->h && y + h > t->y) || (x < cx + cw && x + w > cx && y <= cy && y + h > cy)) { t->state = UNKNOWN; changed = true; }
    }
}
/* FNV-1a of the colours, 15 bits and the one that says whether it can be see-through. */
static u32 hash(const Tex *t, bool *glass) {
    const int sh = t->bits == 4 ? 2 : t->bits == 8 ? 1 : 0;
    const u16 *clut = &g_texels[t->clut / 64][t->clut % 64 * 16];
    u32 h = 2166136261u; int can = 0, seen = 0;
    for (int y = t->y; y < t->y + t->h; y++) for (int x = t->x; x < t->x + t->w; x++) {
        u16 c = g_texels[y][x >> sh];
        if (sh) c = clut[c >> (x & ((1 << sh) - 1)) * t->bits & ((1 << t->bits) - 1)];
        h = (h ^ (c & 255u)) * 16777619u; h = (h ^ (u32)(c >> 8)) * 16777619u;
        can += c >> 15; seen += c != 0;
    }
    *glass = can * 2 > seen;
    return h;
}
static bool same(Tex *t) {
    if (t->state == UNKNOWN) {
        const u32 h = hash(t, &t->glass);
        t->state = h == t->was ? SAME : OTHER;
        if (t->state == SAME && t->load == AWAY) { t->load = WANTED; wanted = true; }
    }
    return t->state == SAME;
}
bool textures_use(const GpuState *s, int u0, int v0, int u1, int v1, bool last, TexPart *out) {
    if (!n_texs || s->tw_mx != 255 || s->tw_my != 255) return false;
    const int depth = s->tp.depth > 2 ? 2 : s->tp.depth, per = 4 >> depth, px = s->tp.x * per, x0 = px + u0, x1 = px + u1, y0 = s->tp.y + v0, y1 = s->tp.y + v1, clut = s->clut_y * 64 + s->clut_x / 16;
    for (u32 k = near_at[depth][y0 >> 5 & 15][x0 / per >> 5 & 31]; k; k = nears[k].next) {      /* the later mod wins */
        Tex *t = &texs[nears[k].tex];
        if (x0 < t->x || y0 < t->y || x1 >= t->x + t->w || y1 >= t->y + t->h || (depth < 2 && t->clut != clut)) continue;
        if (!same(t)) {
            if (!t->was && !t->told) { bool g; printf("mods: %s: textures/%s: the texture here is \"was\": \"%08X\"\n", t->who, t->file, hash(t, &g)); t->told = true; }
            continue;
        }
        if (t->load == BROKEN) continue;
        t->used = now;
        if (t->load != HERE) return false;               /* the game's own until it has been read */
        /* The corners of a texture's polygons name its first and last texel. The picture goes from edge to edge between
         * them, and where the game splits a polygon in the middle, both halves name the same texel, so they still meet. */
        *out = (TexPart){(u8)t->array, (u16)t->layer, t->glass, t->whole, (float)(t->x - px), (float)(t->y - s->tp.y), 1.f / (float)SDL_max(t->w - last, 1), 1.f / (float)SDL_max(t->h - last, 1)};
        return true;
    }
    return false;
}

/* ---- reading the files --------------------------------------------------- */
static struct { int *list, n, threads; SDL_Thread *thread[8]; SDL_AtomicInt next, done; bool running; } job;
/* Square, a power of two, and the colours multiplied by alpha. */
static void fit(const u8 *in, int w, int h, u8 *out, int size) {
    for (int y = 0; y < size; y++) for (int x = 0; x < size; x++) {
        const float fx = SDL_clamp(((float)x + .5f) * (float)w / (float)size - .5f, 0, (float)(w - 1)), fy = SDL_clamp(((float)y + .5f) * (float)h / (float)size - .5f, 0, (float)(h - 1));
        const int ix = (int)fx, iy = (int)fy;
        float sum[4] = {0};
        for (int k = 0; k < 4; k++) {
            const float part = (k & 1 ? fx - (float)ix : 1 - fx + (float)ix) * (k & 2 ? fy - (float)iy : 1 - fy + (float)iy);
            if (part <= 0) continue;
            const u8 *p = in + ((size_t)(iy + (k >> 1)) * (size_t)w + (size_t)(ix + (k & 1))) * 4;
            for (int c = 0; c < 3; c++) sum[c] += part * (float)p[c] * (float)p[3] / 255;
            sum[3] += part * (float)p[3];
        }
        for (int c = 0; c < 4; c++) *out++ = (u8)(sum[c] + .5f);
    }
}
static void read_file(Tex *t) {
    size_t n = 0; int w = 0, h = 0, channels;
    void *file = SDL_LoadFile(t->path, &n);
    u8 *in = file && n < 1u << 30 ? stbi_load_from_memory(file, (int)n, &w, &h, &channels, 4) : NULL;
    SDL_free(file);
    if (!in) { printf("mods: %s: textures/%s: %s\n", t->who, t->file, file ? "this is not a PNG file of at most 2048x2048" : "cannot be read"); return; }
    t->array = 0;
    while (1 << (SMALLEST + t->array) < SDL_max(w, h)) t->array++;
    const int size = 1 << (SMALLEST + t->array);
    if (!(t->px = malloc((size_t)size * (size_t)size * 4))) rs_fatal("out of memory");
    fit(in, w, h, t->px, size);
    t->whole = true;
    for (int i = 0; i < size * size && t->whole; i++) t->whole = t->px[i * 4 + 3] == 255;
    stbi_image_free(in);
}
static int SDLCALL read_some(void *unused) {
    (void)unused;
    for (int i; (i = SDL_AddAtomicInt(&job.next, 1)) < job.n;) read_file(&texs[job.list[i]]);
    SDL_AddAtomicInt(&job.done, 1);
    return 0;
}
static void start(void) {
    if (!(job.list = malloc((size_t)n_texs * sizeof *job.list))) rs_fatal("out of memory");
    job.n = 0; wanted = false;
    for (int i = 0; i < n_texs; i++) if (texs[i].load == WANTED) { texs[i].load = READING; job.list[job.n++] = i; }
    SDL_SetAtomicInt(&job.next, 0); SDL_SetAtomicInt(&job.done, 0);
    job.threads = SDL_clamp(SDL_GetNumLogicalCPUCores() / 2, 1, SDL_min(job.n, 8));
    for (int i = 0; i < job.threads; i++) if (!(job.thread[i] = SDL_CreateThread(read_some, "textures", NULL))) read_some(NULL);
    job.running = true;
}
static void join(void) { for (int i = 0; i < job.threads; i++) if (job.thread[i]) SDL_WaitThread(job.thread[i], NULL); job.running = false; }

/* ---- handing them to the GPU ---------------------------------------------- */
static bool enlarge(int a, int layers, SDL_GPUCopyPass *cp) {
    const Uint32 size = 1u << (SMALLEST + a);
    int *holds = realloc(arrays[a].holds, (size_t)layers * sizeof *holds);
    if (!holds) rs_fatal("out of memory");
    arrays[a].holds = holds;
    SDL_GPUTexture *tex = SDL_CreateGPUTexture(gpu, &(SDL_GPUTextureCreateInfo){.type = SDL_GPU_TEXTURETYPE_2D_ARRAY, .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
        .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, .width = size, .height = size, .layer_count_or_depth = (Uint32)layers, .num_levels = (Uint32)(SMALLEST + a + 1)});
    if (!tex) return false;
    for (int l = 0; l < layers; l++) {
        if (l >= arrays[a].layers) { holds[l] = -1; continue; }
        SDL_CopyGPUTextureToTexture(cp, &(SDL_GPUTextureLocation){.texture = arrays[a].tex, .layer = (Uint32)l}, &(SDL_GPUTextureLocation){.texture = tex, .layer = (Uint32)l}, size, size, 1, false);
    }
    SDL_ReleaseGPUTexture(gpu, arrays[a].tex);
    arrays[a].tex = tex; arrays[a].layers = layers;
    return true;
}
/* An empty layer, or one whose texture the game has replaced and that no picture in the queue still shows. */
static int room(int a) {
    for (int l = 0; l < arrays[a].layers; l++) if (arrays[a].holds[l] < 0) return l;
    for (int l = 0; l < arrays[a].layers; l++) {
        Tex *t = &texs[arrays[a].holds[l]];
        if (t->state == SAME || now < t->used + IDLE) continue;
        t->load = AWAY; t->layer = -1; arrays[a].holds[l] = -1;
        return l;
    }
    return -1;
}
static void hand_over(int a) {                           /* all that were read for this array */
    enum { AT_ONCE = 32 << 20 };
    const Uint32 size = 1u << (SMALLEST + a), bytes = size * size * 4; const int most = SDL_max((int)(AT_ONCE / bytes), 1);
    int need = 0, i = 0;
    for (int k = 0; k < job.n; k++) need += texs[job.list[k]].px && texs[job.list[k]].array == a;
    if (!need) return;
    while (need > 0) {
        const int n = SDL_min(need, most);
        SDL_GPUTransferBuffer *tb = SDL_CreateGPUTransferBuffer(gpu, &(SDL_GPUTransferBufferCreateInfo){.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = (Uint32)n * bytes});
        SDL_GPUCommandBuffer *cb = tb ? SDL_AcquireGPUCommandBuffer(gpu) : NULL;
        u8 *m = cb ? SDL_MapGPUTransferBuffer(gpu, tb, false) : NULL;
        if (!m) rs_fatal("textures: %s", SDL_GetError());
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
        int to[AT_ONCE >> 12], sent = 0;
        for (; sent < n; i++) {
            Tex *t = &texs[job.list[i]];
            if (!t->px || t->array != a) continue;
            int l = room(a);
            if (l < 0 && arrays[a].layers < MAX_LAYERS) { l = arrays[a].layers; if (!enlarge(a, SDL_min(SDL_max(l * 2, need - sent + l), MAX_LAYERS), cp)) rs_fatal("textures: %s", SDL_GetError()); }
            if (l >= 0) { arrays[a].holds[l] = job.list[i]; t->layer = l; t->load = HERE; t->used = now; memcpy(m + (size_t)sent * bytes, t->px, bytes); }
            else t->load = AWAY;
            to[sent++] = l;
            free(t->px); t->px = NULL;
        }
        SDL_UnmapGPUTransferBuffer(gpu, tb);
        for (int k = 0; k < n; k++) if (to[k] >= 0)
            SDL_UploadToGPUTexture(cp, &(SDL_GPUTextureTransferInfo){.transfer_buffer = tb, .offset = (Uint32)k * bytes, .pixels_per_row = size, .rows_per_layer = size},
                                   &(SDL_GPUTextureRegion){.texture = arrays[a].tex, .layer = (Uint32)to[k], .w = size, .h = size, .d = 1}, false);
        SDL_EndGPUCopyPass(cp);
        need -= n;
        if (!need) SDL_GenerateMipmapsForGPUTexture(cb, arrays[a].tex);
        if (!SDL_SubmitGPUCommandBuffer(cb)) rs_fatal("textures: %s", SDL_GetError());
        SDL_ReleaseGPUTransferBuffer(gpu, tb);
    }
}
static void finish(void) {
    join();
    for (int a = 0; a < ARRAYS; a++) hand_over(a);
    int here = 0;
    for (int k = 0; k < job.n; k++) { Tex *t = &texs[job.list[k]]; here += t->load == HERE; if (t->load == READING) t->load = BROKEN; }
    rs_log("textures: %d of %d read\n", here, job.n);
    free(job.list); job.list = NULL;
}
void textures_prepare(SDL_GPUDevice *dev, bool wait) {
    gpu = dev; now++;
    if (!n_texs) return;
    if (changed) { changed = false; for (int i = 0; i < n_texs; i++) same(&texs[i]); }       /* most arrive during a loading screen, which is the time to read them */
    if (job.running && (wait || SDL_GetAtomicInt(&job.done) == job.threads)) finish();
    if (!job.running && wanted) { start(); if (wait) finish(); }
}
void textures_quit(void) { if (job.running) { SDL_SetAtomicInt(&job.next, job.n); join(); } }
SDL_GPUTexture *textures_array(int a) { return arrays[a].tex; }
