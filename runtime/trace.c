/* Developer aid: logs guest calls as an indented tree for a range of frames,
 * and the frame number of every display flip (--trace FROM:TO --trace-depth N). */
#include "runtime.h"
#include "images.h"
#include <stdlib.h>

u64 g_trace_from, g_trace_to; int g_trace_depth = 3;
static GuestFn *orig; static int depth; static bool on;

static void tramp(Cpu *c) {
    u32 pc = c->pc, ra = c->r[31];
    GuestFn f = orig[FN_INDEX(pc)];
    if (depth < g_trace_depth) {
        u64 t0 = rs_now();
        printf("%*s%08x (%x, %x, %x) from %08x\n", depth * 2, "", pc, c->r[4], c->r[5], c->r[6], ra);
        depth++; f(c); depth--;
        u64 dt = rs_now() - t0;
        if (dt > 3000) printf("%*s^ %08x took %llu cycles\n", depth * 2, "", pc, (unsigned long long)dt);
    } else { depth++; f(c); depth--; }
}
void trace_frame(void) {
    if (!g_trace_to) return;
    if (!on && g_frame >= g_trace_from && g_frame < g_trace_to) {
        orig = malloc(sizeof g_fn);
        if (!orig) return;
        memcpy(orig, g_fn, sizeof g_fn);
        for (size_t i = 0; i < RAM_SIZE / 4; i++) if (g_fn[i] != rs_interp) g_fn[i] = tramp;
        on = true;
    }
    if (on) printf("---- vblank %llu\n", (unsigned long long)g_frame);
    if (on && g_frame >= g_trace_to) { memcpy(g_fn, orig, sizeof g_fn); on = false; g_trace_to = 0; }
}
void trace_flip(int x, int y) {
    static u64 last; static int lx = -1, ly = -1;
    if (g_trace_from && g_frame + 400 >= g_trace_from && (x != lx || y != ly)) printf("FLIP %llu +%llu -> %d,%d\n", (unsigned long long)g_frame, (unsigned long long)(g_frame - last), x, y);
    if (x != lx || y != ly) last = g_frame;
    lx = x; ly = y;
}
