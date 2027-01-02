/* Files supplied by mods, served to the game as if they were on the disc.
 *
 * Nearly everything the game loads is an entry of the archive SPEED.IMG, listed in
 * SPEED.IDX as {offset, bytes on disc, size, margin}. The game often reads a run of
 * neighbouring entries in one go, so when a mod changes any entry the game is shown
 * a complete copy of the archive, in the same order, at disc addresses past the end
 * of the real disc. Unchanged entries are still read from the real one. */
#include "mods.h"
#include "runtime.h"
#include <SDL3/SDL.h>
#include <stdlib.h>

#define MAX_ENTRIES 1024
typedef struct { u8 *data; u32 size; char who[64]; u8 *disc; u32 stored, margin; int lba, old_lba; bool packed; } Entry;     /* disc: data as stored */
static Entry entry[MAX_ENTRIES];
static u8 *idx; static u32 idx_size; static int n_entries, idx_lba, img_lba, first_lba, end_lba;

static struct { char path[1024], who[64]; } song[100];

static bool open_index(void) {
    static int state;
    if (state) return state > 0;
    u32 img_size;
    state = -1;
    if (!disc_find("SPEED.IDX", &idx_lba, &idx_size) || !disc_find("SPEED.IMG", &img_lba, &img_size)) return false;
    if (!(idx = calloc(1, (idx_size + 2047) & ~2047u)) || !disc_read_data(idx_lba, idx, idx_size)) return false;
    n_entries = (int)(idx_size / 16);
    if (n_entries > MAX_ENTRIES) n_entries = MAX_ENTRIES;
    state = 1;
    return true;
}
static void take(int i, u8 *data, u32 size, const char *who) {
    Entry *e = &entry[i];
    if (e->data && strcmp(e->who, who) && strcmp(e->who, TEXTS_OWN)) printf("mods: %s and %s both change archive entry %03d; using %s\n", e->who, who, i, who);
    if (e->data != data) free(e->data);
    e->data = data; e->size = size;
    snprintf(e->who, sizeof e->who, "%s", who);
}
void modfiles_archive(int i, const char *path, const char *who) {
    size_t n = 0;
    if (!open_index()) return;
    if (i < 0 || i >= n_entries) { printf("mods: %s: there is no archive entry %d\n", who, i); return; }
    void *sdl = SDL_LoadFile(path, &n);
    u8 *d = sdl && n && n <= RAM_SIZE ? malloc(n) : NULL;
    if (d) { memcpy(d, sdl, n); take(i, d, (u32)n, who); }
    else printf("mods: %s: cannot use %s (it must hold 1 byte to 2 MB)\n", who, path);
    SDL_free(sdl);
}

/* ---- texts ----------------------------------------------------------- */
/* Entries 20-24 hold every message as  STRING(ID) [ LANGUAGE [ : text~~ ... ] ]  in Latin-1. */
static const char *const languages[] = {"english", "french", "german", "italian", "spanish"};
static bool latin1(const char *u, char *o, size_t n) {
    size_t k = 0;
    for (const u8 *p = (const u8 *)u; *p && k + 1 < n; p++) {
        if (*p < 0x80) o[k++] = (char)*p;
        else if ((*p == 0xC2 || *p == 0xC3) && (p[1] & 0xC0) == 0x80) { o[k++] = (char)((*p & 3) << 6 | (p[1] & 63)); p++; }
        else return false;
    }
    o[k] = 0;
    return true;
}
static bool set_text(int i, const char *id, int line, const char *text, const char *who) {
    Entry *e = &entry[i];
    if (!e->data) {
        u32 off, size, type;
        memcpy(&off, idx + i * 16, 4); memcpy(&size, idx + i * 16 + 8, 4); memcpy(&type, idx + i * 16 + 12, 4);
        u8 *d = type == 0 && size < RAM_SIZE ? malloc(size) : NULL;
        if (!d || !disc_read_data(img_lba + (int)(off / 2048), d, size)) { free(d); return false; }
        e->data = d; e->size = size;
        snprintf(e->who, sizeof e->who, "%s", who);
    }
    char tag[160];
    size_t nt = (size_t)snprintf(tag, sizeof tag, "STRING(%s)", id), n = strlen(text);
    const char *b = (const char *)e->data, *end = b + e->size, *p = NULL;
    for (const char *q = b; q + nt < end; q++) if (!memcmp(q, tag, nt)) { p = q + nt; break; }
    if (!p) return false;
    for (int k = 0; k < 2 && p < end; p++) k += *p == '[';                     /* past "[ LANGUAGE [" */
    const char *stop = p, *after = p;                                          /* after: behind the line before */
    while (stop < end && *stop != ']') stop++;
    for (; ; line--) {                                                          /* find the line's text */
        while (p < stop && strchr(" \t\r\n:", *p)) p++;
        const char *t = p;
        while (t + 1 < stop && !(t[0] == '~' && t[1] == '~')) t++;
        const bool none = t + 1 >= stop;
        if (none && (line || strcmp(who, TEXTS_OWN))) return false;            /* only this program adds a line, and only as the next one */
        if (line) { p = after = t + 2; continue; }
        char own[1030];
        if (none) { n = (size_t)snprintf(own, sizeof own, "\r\n%s~~", text); text = own; p = t = after; }
        u32 at = (u32)(p - b), old = (u32)(t - p), size = e->size - old + (u32)n;
        u8 *d = malloc(size);
        if (!d) return false;
        memcpy(d, b, at); memcpy(d + at, text, n); memcpy(d + at + n, t, e->size - at - old);
        free(e->data); e->data = d; e->size = size;
        return true;
    }
}
void modfiles_text(const char *language, const char *id, const char *utf8, const char *who) {
    char name[128], text[1024];
    int line = 0; bool all = !strcmp(language, "all"), known = false, done = false;
    if (!open_index()) return;
    snprintf(name, sizeof name, "%s", id);
    char *h = strchr(name, '#');
    if (h) { line = atoi(h + 1); *h = 0; }
    if (line < 0 || !latin1(utf8, text, sizeof text) || strstr(text, "~~") || strchr(text, ']')) { printf("mods: %s: text for %s has characters the game cannot show\n", who, id); return; }
    for (int i = 0; i < 5; i++) {
        if (!all && strcmp(language, languages[i])) continue;
        known = true;
        done |= set_text(20 + i, name, line, text, who);
    }
    if (!known) printf("mods: %s: unknown language \"%s\"\n", who, language);
    else if (!done) printf("mods: %s: the game has no text %s in %s\n", who, id, language);
}

/* ---- the disc as the game sees it ------------------------------------ */
static bool in_run(int i) { return i >= 32 && i <= 128; }      /* read 32-46, 47-68 and 69-128 at a time, always unpacked */
static int SDLCALL pack_some(void *next) {                      /* one of several threads sharing the counter */
    for (int i; (i = SDL_AddAtomicInt(next, 1)) < n_entries;) {
        Entry *e = &entry[i];
        if (!e->data || !e->packed) continue;
        e->disc = gt20_pack(e->data, e->size, &e->stored, &e->margin);
        if (e->disc && e->margin > 14 && !in_run(i)) { free(e->disc); e->disc = NULL; }
    }
    return 0;
}
void modfiles_finish(void) {
    int changed = 0;
    for (int i = 0; i < n_entries; i++) {
        u32 rec[4];
        memcpy(rec, idx + i * 16, sizeof rec);
        entry[i].packed = rec[1] != rec[2];
        changed += entry[i].data != NULL;
    }
    if (!changed) return;
    SDL_AtomicInt counter = {0};
    SDL_Thread *th[15]; int nt = SDL_min(SDL_min(SDL_GetNumLogicalCPUCores(), changed) - 1, 15);
    for (int i = 0; i < nt; i++) th[i] = SDL_CreateThread(pack_some, "pack", &counter);
    pack_some(&counter);
    for (int i = 0; i < nt; i++) SDL_WaitThread(th[i], NULL);
    int next = disc_track_start(0) + 150;
    for (int i = 0; i < n_entries; i++) {
        Entry *e = &entry[i];
        u32 rec[4];
        memcpy(rec, idx + i * 16, sizeof rec);
        e->old_lba = img_lba + (int)(rec[0] / 2048);
        if (e->data) {
            if (e->disc) free(e->data);
            else { e->disc = e->data; e->stored = e->size; e->margin = 0; }  /* unpacked entries are loaded as they are */
            e->data = NULL;
            rec[1] = e->stored; rec[2] = e->size; rec[3] = e->margin;
        } else e->stored = rec[1];
        if (!first_lba) first_lba = next;
        rec[0] = (u32)(next - img_lba) * 2048u;
        memcpy(idx + i * 16, rec, sizeof rec);
        e->lba = next; next += (int)((e->stored + 2047) / 2048);
    }
    end_lba = next;
    if (end_lba + 150 > 99 * 60 * 75) { printf("mods: the changed files do not fit on a disc; the originals are used\n"); first_lba = 0; }
}
static u8 bcd(int v) { return (u8)(v / 10 << 4 | v % 10); }
static void sector_address(int lba, u8 raw[2352]) { int a = lba + 150; raw[12] = bcd(a / 4500); raw[13] = bcd(a / 75 % 60); raw[14] = bcd(a % 75); }
bool mods_disc_sector(int lba, u8 raw[2352]) {
    if (!first_lba) return false;
    const u8 *src = NULL; u32 n = 0;
    if (lba >= idx_lba && lba < idx_lba + (int)((idx_size + 2047) / 2048)) {
        u32 o = (u32)(lba - idx_lba) * 2048;
        src = idx + o; n = idx_size - o;
    } else if (lba >= first_lba && lba < end_lba) {
        int i = 0, hi = n_entries - 1;
        while (i < hi) { int m = (i + hi + 1) / 2; if (entry[m].lba <= lba) i = m; else hi = m - 1; }
        const Entry *e = &entry[i];
        u32 o = (u32)(lba - e->lba) * 2048;
        if (o >= e->stored) return false;
        if (e->disc) { src = e->disc + o; n = e->stored - o; }
        else if (!disc_read_raw(e->old_lba + (lba - e->lba), raw)) return false;
        else { sector_address(lba, raw); return true; }
    }
    if (!src) return false;
    memset(raw, 0, 2352);
    memset(raw + 1, 0xFF, 10);
    sector_address(lba, raw); raw[15] = 2;
    raw[18] = raw[22] = 8;                                                      /* mode 2 form 1 data */
    memcpy(raw + 24, src, n < 2048 ? n : 2048);
    return true;
}

/* ---- music ------------------------------------------------------------ */
void modfiles_music(int t, const char *path, const char *who) {
    if (t < 2 || t > disc_track_count() || t > 99) { printf("mods: %s: music tracks are 02 to %02d, not %02d\n", who, disc_track_count(), t); return; }
    if (song[t].path[0]) printf("mods: %s and %s both replace music track %02d; using %s\n", song[t].who, who, t, who);
    snprintf(song[t].path, sizeof song[t].path, "%s", path);
    snprintf(song[t].who, sizeof song[t].who, "%s", who);
}
bool mods_music_sector(int t, int rel, int len, u8 raw[2352], int *next) {
    static int cur, expect; static u8 *pcm; static int sectors, pos;
    if (t < 0 || t > 99 || !song[t].path[0]) return false;
    if (t != cur) {
        SDL_AudioSpec in, out = {SDL_AUDIO_S16LE, 2, 44100};
        Uint8 *wav = NULL, *conv = NULL; Uint32 n = 0; int m = 0;
        free(pcm); pcm = NULL; cur = t; expect = -1000000;
        if (SDL_LoadWAV(song[t].path, &in, &wav, &n) && SDL_ConvertAudioSamples(&in, wav, (int)n, &out, &conv, &m)) {
            sectors = (m + 2351) / 2352;
            if ((pcm = calloc((size_t)sectors + 1, 2352))) memcpy(pcm, conv, (size_t)m);
        }
        SDL_free(wav); SDL_free(conv);
        if (!pcm || !sectors) { printf("mods: %s: cannot play %s: %s\n", song[t].who, song[t].path, SDL_GetError()); song[t].path[0] = 0; cur = 0; return false; }
    }
    if (rel < 0) { memset(raw, 0, 2352); *next = expect = rel + 1; return true; }      /* lead-in */
    if (rel != expect || rel == 0) pos = rel;                                         /* the game moved to another point */
    if (pos >= sectors) { memset(raw, 0, 2352); *next = expect = len; return true; }
    memcpy(raw, pcm + (size_t)pos * 2352, 2352);
    pos++;
    *next = expect = pos >= sectors ? len : rel + 1 < len ? rel + 1 : rel;            /* a longer song waits at the last sector */
    return true;
}
