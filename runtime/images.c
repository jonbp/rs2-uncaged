/* Tracks which part of the game's code occupies RAM and fills g_fn[] to match: with the
 * translated functions, or with rs_play in a program that has none (standalone). */
#include "runtime.h"
#include "images.h"
#include "mods.h"
#include "native.h"

static const RecompDisc *const discs[] = { RECOMP_DISCS }, *disc = NULL;
#define N_DISCS (int)(sizeof discs / sizeof *discs)
enum { N_IMAGES = sizeof disc->images / sizeof *disc->images };
static const RecompImage *const *all;                    /* of this disc */
static bool resident[N_IMAGES];
static bool standalone(const RecompImage *im) { return !im->n_entries; }

bool images_find_disc(char *why, size_t n) {
    int lba; u32 size; size_t k = 0;
    for (int i = 0; i < N_DISCS; i++) if (disc_find(discs[i]->exe, &lba, &size)) { disc = discs[i]; all = disc->images; return true; }
    for (int i = 0; i < N_DISCS && k < n; i++) k += (size_t)snprintf(why + k, n - k, "%s %s (%s)", i ? " or" : "This disc is not Rollcage Stage II for PlayStation,", discs[i]->name, discs[i]->code);
    if (k < n) snprintf(why + k, n - k, ".");
    return false;
}
const RecompDisc *images_disc(void) { return disc; }

static u32 fnv(u32 lo, u32 hi) {
    u32 h = 0x811C9DC5u, w;
    for (u32 a = lo; a < hi; a += 4) { memcpy(&w, g_ram + (a & 0x1FFFFC), 4); h = (h ^ w) * 0x01000193u; }
    return h;
}
const RecompImage *image_find(const char *name) {
    for (int i = 0; i < N_IMAGES; i++) if (!strcmp(all[i]->name, name)) return all[i];
    return NULL;
}
bool image_resident(const RecompImage *im) {
    for (int i = 0; i < N_IMAGES; i++) if (all[i] == im) return resident[i];
    return false;
}
bool images_is_entry(u32 pc) {
    for (int i = 0; i < N_IMAGES; i++)
        for (size_t k = 0; k < all[i]->n_image_entries; k++) if (all[i]->image_entries[k] == pc) return true;
    return false;
}
static void unmap(const RecompImage *im) {
    for (u32 a = im->text_lo; a < im->text_hi; a += 4) g_fn[FN_INDEX(a)] = rs_interp;
    if (standalone(im)) play_unload(im);
}
static void map(const RecompImage *im, bool exact) {
    if (standalone(im)) {
        play_load(im);
        for (u32 a = im->text_lo; a < im->text_hi; a += 4) g_fn[FN_INDEX(a)] = rs_play;
        for (int i = 0; i < N_IMAGES; i++)               /* where another image starts, rs_interp must notice that it was loaded */
            for (size_t k = 0; k < all[i]->n_image_entries; k++) {
                u32 a = all[i]->image_entries[k];
                if (all[i] != im && a >= im->text_lo && a < im->text_hi) g_fn[FN_INDEX(a)] = rs_interp;
            }
        return;
    }
    for (size_t i = 0; i < im->n_entries; i++) g_fn[FN_INDEX(im->entries[i].addr)] = im->entries[i].fn;
    if (exact) return;
    /* Some code was patched in RAM: interpret just the functions that changed. */
    for (size_t i = 0; i < im->n_funcs; i++) {
        const RecompFunc *f = &im->funcs[i];
        if (fnv(f->lo, f->hi) == f->hash) continue;
        rs_log("images: %s function %08x is modified, interpreting it\n", im->name, f->addr);
        for (size_t k = 0; k < im->n_entries; k++)
            if (im->entries[k].fn == f->fn) g_fn[FN_INDEX(im->entries[k].addr)] = rs_interp;
    }
}
/* A mod changed code between lo and hi: interpret the functions that are different now. */
void images_modified(const RecompImage *im, u32 lo, u32 hi) {
    if (standalone(im)) play_load(im);
    for (size_t i = 0; i < im->n_funcs; i++) {
        const RecompFunc *f = &im->funcs[i];
        if (f->hi <= lo || f->lo >= hi || fnv(f->lo, f->hi) == f->hash) continue;
        for (size_t k = 0; k < im->n_entries; k++)
            if (im->entries[k].fn == f->fn) g_fn[FN_INDEX(im->entries[k].addr)] = rs_interp;
    }
    native_modified(im, lo, hi);
}
/* Fraction of sampled functions whose bytes match, in 1/256ths. */
static int similarity(const RecompImage *im) {
    int n = 0, ok = 0;
    for (size_t i = 0; i < im->n_funcs; i += 16, n++)
        ok += fnv(im->funcs[i].lo, im->funcs[i].hi) == im->funcs[i].hash;
    return n ? ok * 256 / n : 0;
}
void images_refresh(void) {
    for (int i = 0; i < N_IMAGES; i++) {
        bool exact = fnv(all[i]->text_lo, all[i]->text_hi) == all[i]->text_hash;
        bool now = exact || similarity(all[i]) >= 192;
        if (now == resident[i]) continue;
        if (!now) { unmap(all[i]); rs_log("images: %s left RAM\n", all[i]->name); mods_image_event(all[i], false); }
        resident[i] = now;
    }
    for (int i = 0; i < N_IMAGES; i++) {
        if (!resident[i]) continue;
        const RecompImage *im = all[i];
        if (g_fn[FN_INDEX(im->image_entries[0])] != rs_interp) continue;   /* already mapped */
        bool exact = fnv(im->text_lo, im->text_hi) == im->text_hash;
        rs_log("images: %s resident (%s)%s\n", im->name, exact ? "unmodified" : "patched", standalone(im) ? ", from the disc" : "");
        map(im, exact);
        native_map(im);
        mods_image_event(im, true);
    }
    g_in_menus = image_resident(image_find("front"));
}
void images_init(void) {
    for (size_t i = 0; i < RAM_SIZE / 4; i++) g_fn[i] = rs_interp;
    memset(resident, 0, sizeof resident);
    g_in_menus = false;
}
