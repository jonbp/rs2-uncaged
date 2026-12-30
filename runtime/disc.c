/* CUE/BIN disc image with multiple files and tracks. */
#include "runtime.h"
#include <stdlib.h>

typedef struct { FILE *f; int file_lba, pre, start, len; bool audio; } Track;   /* LBAs count from disc start (LBA 0 = 00:02:00) */
static Track trk[100];
static int n_trk, leadout;
static char why[1400];
const char *disc_error(void) { return why; }
void disc_close(void) {
    for (int i = 0; i < n_trk; i++) if (!i || trk[i].f != trk[i - 1].f) fclose(trk[i].f);
    n_trk = leadout = 0;
}

static int msf(const char *s) { int m, x, f; return sscanf(s, "%d:%d:%d", &m, &x, &f) == 3 ? (m * 60 + x) * 75 + f : 0; }

bool disc_open(const char *cue) {
    disc_close();
    FILE *q = fopen(cue, "r");
    if (!q) { snprintf(why, sizeof why, "Cannot open %s", cue); return false; }
    char line[1024], dir[1024];
    snprintf(dir, sizeof dir, "%s", cue);
    char *sl = strrchr(dir, '/');
#ifdef _WIN32
    char *bs = strrchr(dir, '\\'); if (bs > sl) sl = bs;
#endif
    if (sl) sl[1] = 0; else dir[0] = 0;
    FILE *cur = NULL;
    int base = 0, size = 0;
    while (fgets(line, sizeof line, q)) {
        char *p = line + strspn(line, " \t"), *a = strchr(p, '"');
        if (!strncmp(p, "FILE", 4) && a) {
            char *b = strrchr(a + 1, '"');
            if (!b || b == a) { snprintf(why, sizeof why, "%s is damaged", cue); fclose(q); return false; }
            *b = 0;
            char path[2100];
            snprintf(path, sizeof path, "%s%s", a[1] == '/' ? "" : dir, a + 1);
            base += size;
            if (!(cur = fopen(path, "rb"))) { snprintf(why, sizeof why, "Cannot open %s", path); fclose(q); return false; }
            fseek(cur, 0, SEEK_END); size = (int)(ftell(cur) / 2352);
        } else if (!strncmp(p, "TRACK", 5) && cur && n_trk < 99) {
            trk[n_trk++] = (Track){cur, base, -1, base, size, strstr(p, "AUDIO") != NULL};
        } else if (!strncmp(p, "INDEX 00", 8) && n_trk) trk[n_trk - 1].pre = base + msf(p + 9);
        else if (!strncmp(p, "INDEX 01", 8) && n_trk) {
            Track *t = &trk[n_trk - 1];
            t->start = base + msf(p + 9);
            if (t->pre < 0) t->pre = t->start;
        }
    }
    fclose(q);
    leadout = base + size;
    if (!n_trk) snprintf(why, sizeof why, "%s is not a disc image", cue);
    return n_trk > 0;
}
static const Track *at(int lba) {
    const Track *t = NULL;
    for (int i = 0; i < n_trk; i++) if (lba >= trk[i].file_lba) t = &trk[i];
    return t;
}
bool disc_read_raw(int lba, u8 out[2352]) {
    const Track *t = at(lba);
    if (!t || lba < 0 || lba >= leadout) { memset(out, 0, 2352); return false; }
    fseek(t->f, (long)(lba - t->file_lba) * 2352, SEEK_SET);
    return fread(out, 1, 2352, t->f) == 2352;
}
int  disc_track_count(void) { return n_trk; }
int  disc_track_start(int n) { return n < 1 || n > n_trk ? leadout : trk[n - 1].start; }
int  disc_track_end(int n) { return n < 1 || n >= n_trk ? leadout : trk[n].pre; }
/* Track playing at an LBA. The lead-in before a song (INDEX 00) belongs to that
 * song: the game starts music at whole seconds, which falls inside it. */
int  disc_track_of(int lba) { int t = 1; for (int i = 0; i < n_trk; i++) if (lba >= trk[i].pre) t = i + 1; return t; }
bool disc_is_audio(int lba) { const Track *t = at(lba); return t && t->audio; }
/* Finds a file in the root directory of the ISO9660 file system. */
bool disc_find(const char *name, int *lba, u32 *size) {
    u8 raw[2352], *d = raw + 24;
    if (!disc_read_raw(16, raw) || memcmp(d + 1, "CD001", 5)) return false;
    int dir = (int)(d[158] | d[159] << 8 | d[160] << 16), n = (int)(d[166] | d[167] << 8 | d[168] << 16) / 2048;
    for (int s = 0; s < n; s++) {
        if (!disc_read_raw(dir + s, raw)) return false;
        for (int o = 0; o < 2048 && d[o]; o += d[o]) {
            size_t k = d[o + 32];
            if (k >= strlen(name) && !strncmp((char *)d + o + 33, name, strlen(name)) && (k == strlen(name) || d[o + 33 + strlen(name)] == ';')) {
                memcpy(lba, d + o + 2, 4); memcpy(size, d + o + 10, 4);
                return true;
            }
        }
    }
    return false;
}
bool disc_read_data(int lba, void *out, u32 size) {
    u8 raw[2352];
    for (u8 *o = out; size; lba++) {
        if (!disc_read_raw(lba, raw)) return false;
        u32 n = size < 2048 ? size : 2048;
        memcpy(o, raw + 24, n); o += n; size -= n;
    }
    return true;
}
