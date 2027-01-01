/* Races with players on other computers.
 *
 * Every computer runs the whole race itself. The game works in steps, 30 a second, and a
 * step depends on nothing but the one before it and the controllers. So only the
 * controllers travel: each computer sends what its player does, and takes a step when it
 * has that of everybody. The same steps from the same start give the same race.
 *
 *   host    chooses a race in the game's own menus. That choice, the players' cars and
 *           controller layouts and the random numbers go to everybody (START).
 *   guest   waits in the menus' screen for choosing a car, puts the host's choice in place
 *           of its own, and from there on the game starts that race as always.
 *
 * All messages go through the host, who passes them on. They go by TCP, which brings everything,
 * and in order, but makes the rest wait when something is lost on the way. So what the players do
 * also goes by UDP, each time with the last few steps again: whichever comes first counts (see
 * "quick messages"). If a router lets no UDP through, TCP is enough.
 *
 * What a player does now counts a few
 * steps later (race.delay), so that it has time to arrive. If it is late, everybody waits,
 * and if that happens again and again, it counts later still (see "gaps in a connection").
 * From time to time the host sends a sum of the positions of all cars (CHECK): a guest whose
 * race is not the same any more leaves it. Who leaves is replaced by the computer.
 *
 * Who is not in a race gets a small picture of the host's game a few times a second (SCREEN,
 * preview.c), and everybody gets what the others do and how far away they are (STATE).
 *
 * The game knows two controllers and one full-screen view, which is that of the first car.
 * Here every player's car gets a controller of its own in memory, and the view is moved to
 * the car of the player who sits at this computer. Three things in the game depend on the
 * view and are changed: see "the same race everywhere" below. */
#include "online.h"
#include "host.h"
#include "mods.h"
#include "net.h"
#include "overlay.h"
#include "preview.h"
#include "runtime.h"
#include "secret.h"
#include "ui.h"
#include <SDL3/SDL.h>
#include <math.h>
#include <stdlib.h>

enum { PROTOCOL = 6 };                                   /* one more whenever a race can come out differently, or a message changes */
/* In the race on the USA disc some times are longer. Everybody needs the same disc, so the other byte says which one it is. */
static u32 version(void) { return PROTOCOL | (images_disc()->lines == 240 ? 0x100 : 0); }
enum { CARS = 5, PAD = 7, RING = 256, LAYOUT = 0x30, SILENCE = 12 };      /* most cars in a race; bytes of a controller; steps kept; seconds */

/* ---- the game's memory --------------------------------------------------------------- */
#define RACE 0x80019A00u                                 /* what race to run, and the options; in both parts of the game */
enum { R_DRIVER = 0, R_PLACE = 6, R_MODEL = 0x30, R_TEAM = 0x48, R_FULL = 0x268, R_POINTS = 0xDC, R_ROUNDS = 0x108, R_TIMES = 0x110, TIMES = 0x34, R_WON = 0x264, R_CARS = 0x269, R_MODE = 0x26D, R_SPLIT = 0x26E, R_PHASE = 0x29C,
       R_TIMER = 0x2A0, R_LEVEL = 0x2A5, R_LAPS = 0x2A6, R_KIND = 0x2AC, R_SEED = 0x2B8, R_PROGRESS = 0x3EC, R_LAYOUT = 0xEA0, R_OPTIONS = 0xF0A, BLOCK = 0x2C0 };
static const struct { u16 at, end; } chosen[] = {{0, 0x110}, {0x248, 0x274}, {0x28C, 0x2C0}};      /* the race; the rest is addresses and records */
enum { ENTRY = 0x800D226C, ENTRY_SIZE = 0x1B0, SEED_VIEW = 0x800B252C, SEED_RACE = 0x800B2530, SEED_AI = 0x800B2424, PORT_1 = 0x800C2A4A, THINGS = 0x800B27F4, N_THINGS = 0x800B27F8, TRACK = 0x800B2994 };
enum { C_PLACE = 0x2C, C_NUMBER = 0x63A, C_PORT = 0x6DE, C_DRIVER = 0x6E0, C_MOTORS = 0x6E4, C_PAD = 0x6F0, FIRST_MODEL = 0x45 };
enum { E_LAP = 8, E_PLACE = 9, E_ALONG = 0x10, E_CLOCK = 0x18, E_FLAGS = 0x19C, FINISHED = 1, OUT = 8, SECOND = 20480 };      /* of an entry in the list of cars; the race clock's unit */
enum { D_PAD = 10, D_COMPUTER = 8, REPLAY = 2 };         /* kinds of driver; a kind of race */
enum { LEAGUE = 0, TIME_ATTACK = 1, COMBAT = 3, COMBAT_2 = 7, ROUNDS = 8, PURSUIT = 9, TOURNAMENT = 12, BONUS = 13, CAMPAIGN = 15 };      /* kinds of game */
enum { RACING = 4, OVER = 7 };                           /* phases */
/* The menus. A screen's list: which line is chosen, the same for drawing, the screen to go back to, and on the car screen, which of a team's cars. */
enum { M_PLAYERS = 0x801CEC04, M_SCREEN = 0x801CED5C, M_MODE = 0x801CEBAC, M_CAR = 0x801CEBA4, M_CAR_2 = 0x801CEBA5, M_DOWN = 0x801F8D36, M_READY = 0x801CEBBC, M_READY_2 = 0x801CEC10, M_DRAW_2 = 0x801CEC20,
       BEGIN_SCREEN = 10, CAR_SCREEN = 11, CAR_LIST = 0x801B5C3C, L_LINE = 0x10, L_DRAWN = 0x11, L_BACK = 0x13, L_CAR = 0x1A, TEAMS = 0x801B6BF0, TEAM_CARS = 12, B_CROSS = 0x40, B_START = 0x800, B_TRIANGLE = 0x10, B_SQUARE = 0x80, B_CIRCLE = 0x20 };
#define PADS 0x8000C000u                                 /* unused kernel memory: the players' controllers, as the game reads them from a port */
#define PAD_STEP 0x24u

typedef struct { const RecompImage *im; u32 more; } Build;      /* game_a, and game_b for mirrored tracks; how much further its variables are */
static Build builds[2]; static const Build *game = &builds[0];
/* From the addresses here, which are the European disc's, to where things are now: a variable and a function of the race, and anything in the menus. */
static u32 V(u32 a) { return a + game->more; }
static u32 F(u32 a) { return mods_address(game->im, a); }
static u32 M(u32 a) { return mods_address(image_find("front"), a); }
static u32 entry(int car) { return V(ENTRY) + (u32)car * ENTRY_SIZE; }
static u32 call(u32 fn, u32 a0, u32 a1) {                /* a function of the game, from inside a hook */
    Cpu *c = &g_cpu;
    u32 r[32], tag[32], hi = c->hi, lo = c->lo;
    memcpy(r, c->r, sizeof r); memcpy(tag, c->tag, sizeof tag);
    c->r[29] -= 32;
    u32 v = guest_call(c, fn, a0, a1, 0, 0);
    memcpy(c->r, r, sizeof r); memcpy(c->tag, tag, sizeof tag); c->hi = hi; c->lo = lo;
    return v;
}

/* ---- options --------------------------------------------------------------------------- */
static enum { ALONE, HOST, GUEST } role;
static char address[256], my_name[ONLINE_NAME + 1] = "Player", password[128];
static int port = ONLINE_PORT, my_car, my_type, fixed_delay;      /* my_type: the one that was chosen, where all are allowed */
static bool robot; static FILE *steps_log; static u32 last_step; static int wait_for_players;      /* for tests */
bool online_wanted(void) { return role != ALONE; }
static void set_name(char out[ONLINE_NAME + 1], const char *s, size_t n) {      /* no more than it can hold, and only whole letters */
    size_t k = 0;
    while (k < n && k < ONLINE_NAME && (u8)s[k] >= 32 && s[k] != 127) { out[k] = s[k]; k++; }
    out[k] = 0;
    if (k == ONLINE_NAME && k < n && ((u8)s[k] & 0xC0) == 0x80) { while (k && ((u8)out[k - 1] & 0xC0) == 0x80) k--; if (k) k--; out[k] = 0; }
    if (!*out) strcpy(out, "Player");
}
bool online_option(const char *k, const char *v) {
    if (!strcmp(k, "--host")) role = HOST;
    else if (!v) return false;
    else if (!strcmp(k, "--join")) { role = GUEST; snprintf(address, sizeof address, "%s", v); }
    else if (!strcmp(k, "--port")) port = atoi(v);
    else if (!strcmp(k, "--password")) snprintf(password, sizeof password, "%s", v);
    else if (!strcmp(k, "--name")) set_name(my_name, v, strlen(v));
    else if (!strcmp(k, "--car")) { my_car = SDL_clamp(atoi(v), 0, ONLINE_CARS - 1); my_type = my_car % 3; }
    else if (!strcmp(k, "--delay")) fixed_delay = SDL_clamp(atoi(v), 0, 30);
    else if (!strcmp(k, "--names")) g_names = strcmp(v, "off") != 0;
    else if (!strcmp(k, "--online-robot")) robot = strcmp(v, "off") != 0;
    else if (!strcmp(k, "--online-log")) steps_log = fopen(v, "w");
    else if (!strcmp(k, "--online-steps")) last_step = (u32)atoi(v);
    else if (!strcmp(k, "--online-players")) wait_for_players = atoi(v);
    else return false;
    return true;
}
/* ---- players and messages ------------------------------------------------------------------ */
enum { HELLO = 1, WELCOME, REFUSED, PLAYERS, READY, START, INPUT, CHECK, LEFT, PING, PONG, PACE, NEWS, CAR, STATE, SCREEN, SEEN, LATE, DELAY, ASK, PROOF };
static const char magic[8] = "RS2U-MP";
/* The host's list: everybody who is here. player[0] is the host; a guest only has the names. */
typedef struct {
    bool here, ready, timed, looking; int link, car, slot; char name[ONLINE_NAME + 1]; u8 layout[LAYOUT]; u64 heard, asked; float trip, off; u32 seen; u16 trips[32]; u32 n_trips;      /* timed: trip is known; looking: at the picture `seen`, which has not arrived yet */
    char wish[ONLINE_NAME + 1]; u8 numbers[2 * SECRET_NUMBER], proof[SECRET_PROOF]; bool hello, proved; u64 since, refused;      /* before they are let in, which is when they get their name */
    u64 quick_heard, quick_asked; u8 quick_no, quick_last; bool quick;      /* quick: messages by UDP have come back */
} Player;
enum { MAX_PLAYERS = NET_LINKS + 1 };
static Player player[MAX_PLAYERS]; static int n_names; static char names[MAX_PLAYERS][ONLINE_NAME + 1];
static int server = -1; static bool welcome, lost; static u64 server_heard, server_asked, quick_asked; static u8 quick_no, my_number[SECRET_NUMBER];
/* What the host tells everybody about everybody, in the order of the names. slot: in the race, or NOBODY; ping: to the host and back, in ms; peak: when it takes long */
enum { NOBODY = 0xFF, NO_PING = 0xFFFF, ALL_TYPES = 7 }; typedef enum { CHOOSING, DRIVING_ALONE, SHARED } Doing;
static struct { u8 doing, types, me, n, slot[MAX_PLAYERS]; u16 ping[MAX_PLAYERS], peak[MAX_PLAYERS]; } state = {.types = ALL_TYPES};      /* types: a bit for each type of car that the race is for */
static bool joined(int i) { return player[i].here && *player[i].name; }      /* the others are at the door: they get to know nothing */
static u32 picture_no; static bool has_picture;           /* a guest has got a picture of the host's game */

/* The race that was chosen, or is running. */
static struct {
    int n, me, delay, first, least; u16 run; bool ntsc; u32 seed; bool pending;      /* n: players in it, 0 for a race that is not shared; delay: at the start it is first, and it does not get less than least; pending: a guest has not started it yet */
    char name[CARS][ONLINE_NAME + 1]; u8 layout[CARS][LAYOUT], block[BLOCK], options[2];
} race;
/* What the players did, by run: a race and one started again from its pause menu are two runs.
 * Somebody can be in the next run already while this computer is still at the end of this one. */
typedef struct { bool used; u16 run; u32 have[CARS], gone[CARS]; u8 pad[CARS][RING][PAD]; } Inputs;
static Inputs inputs[2];
static bool left[CARS];                                  /* not in the race any more */
static bool on, replay; static int shared;               /* replay: the host watches the last race again, which had this many players */
/* The game records two players for its replays. This is what the others did, and when they left. */
static u8 (*film)[CARS][PAD]; static u32 film_n, film_room, film_gone[CARS];
static u32 step; static u16 run;      /* a shared race is running */
static u32 sums[RING], checks[RING], summed; static bool checked[RING]; static bool strayed;
static u64 taken_at[RING], came_at[CARS][RING]; static float off, host_off; static bool off_known, host_off_known;
static struct { u32 waits; u64 waited, worst; } stats;
static struct { u32 n, by[CARS]; u64 all, worst, shown, late; int least, most; } stops;      /* of this race: when everybody had to wait for somebody, for long enough to see it */
/* How the last race ended, for the board that everybody gets. */
static BoardRow board[CARS]; static int n_board, best_other = 1; static bool host_won; static u32 done_at[CARS];

static u64 now_ns(void) { return SDL_GetTicksNS(); }
static u16 g16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static u32 g32(const u8 *p) { return g16(p) | (u32)g16(p + 2) << 16; }
static void p16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void p32(u8 *p, u32 v) { p16(p, v); p16(p + 2, v >> 16); }
static const u8 idle[PAD] = {0x41, 0xFF, 0xFF, 0x80, 0x80, 0x80, 0x80};

static Inputs *inputs_of(u16 r) {
    Inputs *in = &inputs[r & 1];
    if (in->used && in->run == r) return in;
    in->used = true; in->run = r;
    for (int i = 0; i < CARS; i++) {                     /* nobody can have done anything that counts in the first steps */
        in->have[i] = (u32)race.first; in->gone[i] = left[i] ? (u32)race.first : ~0u;
        for (int k = 0; k < race.first; k++) memcpy(in->pad[i][k], idle, PAD);
    }
    return in;
}

/* A message on the picture. news: for some seconds, then what it was before. */
static char news[200]; static u64 news_until;
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt); vsnprintf(news, sizeof news, fmt, ap); va_end(ap);
    news_until = now_ns() + 5000000000u;
    printf("online: %s\n", news); fflush(stdout);
}
static void to_all(u8 type, const void *d, size_t n, int but) {
    for (int i = 1; i < MAX_PLAYERS; i++) if (joined(i) && i != but) net_send(player[i].link, type, d, n);
}
static void announce(const char *text) { say("%s", text); to_all(NEWS, text, strlen(text), 0); }
static void send_names(void) {
    n_names = 0;
    for (int i = 0; i < MAX_PLAYERS; i++) if (joined(i)) strcpy(names[n_names++], player[i].name);
    to_all(PLAYERS, names, (size_t)n_names * sizeof *names, 0);
}

/* The host: a guest is out of the race. The computer takes the wheel after the last thing they did. */
static void leave_slot(int i) {
    Player *p = &player[i];
    for (int s = 1; s < race.n; s++) if (p->slot == s && !left[s]) {
        for (int k = 0; k < 2; k++) {
            Inputs *in = inputs_of((u16)(run + k)); u8 m[8];
            in->gone[s] = in->have[s];
            m[0] = (u8)s; p16(m + 1, run + (u32)k); p32(m + 3, in->gone[s]);
            to_all(LEFT, m, 7, i);
        }
        left[s] = true;
    }
    p->slot = 0;
}
static void remove_player(int i, const char *why) {
    Player *p = &player[i];
    char t[120];
    net_close(p->link);
    p->here = false;
    leave_slot(i);
    snprintf(t, sizeof t, "%s %s", p->name, why);
    send_names();
    announce(t);
}
/* How much later than here somebody did the same step, and the way (see "keeping pace"). It
 * comes from the times at which their input arrives and this computer's own is read,
 * whichever is first. */
static void measure(int slot, u32 s) {
    const float ms = SDL_clamp((float)((s64)(came_at[slot][s % RING] - taken_at[s % RING]) / 1000) / 1000.f, -200.f, 200.f);
    if (role == GUEST) { if (!slot) { off = off_known ? off + (ms - off) / 8 : ms; off_known = true; } return; }
    for (int i = 1; i < MAX_PLAYERS; i++) if (joined(i) && player[i].slot == slot) {
        player[i].off += (ms - player[i].off) / 8;
        if (s % 8 == 0) { u8 b[4]; memcpy(b, &player[i].off, 4); net_send(player[i].link, PACE, b, 4); }
    }
}
static void came(const Inputs *in, int slot, u32 s) {
    came_at[slot][s % RING] = now_ns();
    if (on && in->run == run && in->have[race.me] > s) measure(slot, s);
}
/* ---- gaps in a connection ------------------------------------------------------------------------
 * A connection can be quick and still go quiet for a moment, again and again. Wi-Fi does that. The
 * race then stops on all computers until what is late has come. So when it has stopped twice within
 * a few seconds, the host lets what the players do count one or two steps later, for everybody, and
 * a step earlier again when nothing has happened for a while. Every player sends one thing for
 * each step in any case, so this changes nothing about the race being the same everywhere. */
enum { MOST_DELAY = 5, SETTLED = 90 };                   /* steps; from which step on a race runs evenly */
static u64 last_stop, calm_since, calm;                  /* calm: how long nothing has to happen, in ns */
static float tick_ms(void) { return 2 * (float)vblank_ns() / 1e6f; }
static void set_delay(int d) {
    u8 m[3];
    race.delay = d; stops.least = SDL_min(stops.least, d); stops.most = SDL_max(stops.most, d); calm_since = now_ns();
    p16(m, run); m[2] = (u8)d;
    printf("online: from step %u on, what players do counts %d steps later\n", step, d);
    to_all(DELAY, m, 3, 0);
}
static void held_up(float ms) {                          /* the host: somebody has had to wait */
    const u64 t = now_ns(); const int most = SDL_max((int)MOST_DELAY, race.least + 1);
    if (fixed_delay || !on || step < SETTLED || ms > 500) return;
    calm_since = t;
    if (t - last_stop < 300000000u) return;              /* the same gap, on another computer */
    const bool again = t - last_stop < 5000000000u;
    last_stop = t;
    if (!again || race.delay >= most) return;            /* it stays at the most then: going back would only make it stop more often */
    if (stops.most > race.delay) calm = SDL_min(calm * 2, 160000000000u);          /* it was too early to go back */
    set_delay(SDL_min(race.delay + (ms > tick_ms() ? 2 : 1), most));
}
static void calm_down(void) { if (!fixed_delay && race.delay > race.least && now_ns() - calm_since > calm) set_delay(race.delay - 1); }
static void race_report(void) {
    char who[200] = ""; u64 shown, late; size_t k = 0;
    window_pictures(&shown, &late);
    for (int i = 0; i < race.n && k < sizeof who; i++) if (stops.by[i]) k += (size_t)snprintf(who + k, sizeof who - k, "%s%s %u times", k ? ", " : ": for ", race.name[i], stops.by[i]);
    printf("online: race %u has ended after %u steps. It had to wait %u times, %.0f ms at most and %.0f ms in all%s. What players do counted %d to %d steps later. %llu pictures, %llu of them late\n",
           run, step, stops.n, (double)stops.worst / 1e6, (double)stops.all / 1e6, who, stops.least, stops.most, (unsigned long long)(shown - stops.shown), (unsigned long long)(late - stops.late));
    fflush(stdout);
}
static bool check_sum(u32 s) {                            /* false: this computer's race is not the host's */
    const bool known = checked[s % RING];
    checked[s % RING] = false;
    return !known || checks[s % RING] == sums[s % RING];
}
static void note_trip(Player *p, float ms) {
    p->trip = p->timed ? p->trip + (ms - p->trip) / 8 : ms; p->timed = true;
    p->trips[p->n_trips++ % SDL_arraysize(p->trips)] = (u16)SDL_min(ms + .5f, 9999.f);
}
static void pass_on(int from, u16 r, u32 s, const u8 pad[PAD]) {      /* by TCP, to everybody else */
    u8 m[7 + PAD] = {(u8)player[from].slot};
    p16(m + 1, r); p32(m + 3, s); memcpy(m + 7, pad, PAD);
    to_all(INPUT, m, sizeof m, from);
}
/* What the players do, as it arrives by TCP or UDP. false: it is here already, or something before it is still missing. */
static bool new_input(int slot, u16 r, u32 s, const u8 pad[PAD]) {
    if (r != run && r != (u16)(run + 1)) return false;
    Inputs *in = inputs_of(r);
    if (s != in->have[slot] || (r == run && s >= step + RING - 1) || (r != run && s >= RING - 1)) return false;
    memcpy(in->pad[slot][s % RING], pad, PAD); in->have[slot]++;
    came(in, slot, s);
    return true;
}
/* ---- quick messages -------------------------------------------------------------------------------
 * By UDP. What a player did goes out with the last steps before it, so that the next message makes
 * up for a lost one. The way to a player is measured with them too. */
enum { Q_PING = 1, Q_PONG, Q_INPUT, Q_HEAD = 9, Q_STEPS = 8 };
static void quick_input(int slot, u16 r, int but) {
    const Inputs *in = inputs_of(r); const u32 end = in->have[slot], from = end > Q_STEPS ? end - Q_STEPS : 0;
    u8 m[Q_HEAD + Q_STEPS * PAD] = {Q_INPUT, (u8)slot}; const size_t n = Q_HEAD + (end - from) * PAD;
    p16(m + 2, r); p32(m + 4, from); m[8] = (u8)(end - from);
    for (u32 s = from; s < end; s++) memcpy(m + Q_HEAD + (s - from) * PAD, in->pad[slot][s % RING], PAD);
    if (role == GUEST) net_quick_send(server, m, n);
    else for (int i = 1; i < MAX_PLAYERS; i++) if (joined(i) && player[i].slot && i != but) net_quick_send(player[i].link, m, n);
}
static void quick_again(void) {                          /* while the race waits, nobody has anything new to send, and the last message may be the lost one */
    if (role == GUEST) { quick_input(race.me, run, 0); return; }
    quick_input(0, run, 0);
    for (int i = 1; i < MAX_PLAYERS; i++) if (joined(i) && player[i].slot && player[i].slot < race.n && !left[player[i].slot]) quick_input(player[i].slot, run, i);
}
static void quick_ping(int link, u64 *asked, u64 every, u8 *no) {
    const u64 t = now_ns(); u8 m[10] = {Q_PING};
    if (t - *asked < every) return;
    *asked = t; memcpy(m + 1, &t, 8); m[9] = (*no)++;
    net_quick_send(link, m, sizeof m);
}
static void quick_pong(Player *p, const u8 *m, u64 t) {
    u64 was; memcpy(&was, m + 1, 8);
    const float ms = (float)((s64)(t - was) / 1000) / 1000.f; const u8 lost_ones = (u8)(m[9] - p->quick_last - 1);
    if (ms < 0 || ms >= 5000 || (p->quick && lost_ones >= 100)) return;      /* or overtaken by a later one */
    if (p->quick) for (int k = 0; k < SDL_min(lost_ones, 3); k++) note_trip(p, p->trip + tick_ms());      /* what a lost message says comes with the next, a step later */
    if (!p->quick) { p->timed = false; p->n_trips = 0; }
    p->quick = true; p->quick_last = m[9]; p->quick_heard = t;
    note_trip(p, ms);
}
static void handle_quick(u64 t) {
    int k; size_t n; const u8 *d;
    for (int most = 300; most-- && (d = net_quick_next(&k, &n));) {
        int i = 0;
        if (role == HOST) { i = 1; while (i < MAX_PLAYERS && !(joined(i) && player[i].link == k)) i++; if (i == MAX_PLAYERS) continue; }
        if (n == 10 && *d == Q_PING) { u8 m[10]; memcpy(m, d, 10); *m = Q_PONG; net_quick_send(k, m, 10); }
        else if (n == 10 && *d == Q_PONG) { if (i) quick_pong(&player[i], d, t); }
        else if (n >= Q_HEAD && *d == Q_INPUT && d[8] <= Q_STEPS && n == Q_HEAD + (size_t)d[8] * PAD) {
            const int slot = i ? player[i].slot : d[1]; const u16 r = g16(d + 2); const u32 from = g32(d + 4); u8 count = d[8]; bool some = false;
            if (!race.n || slot >= race.n || left[slot] || (i ? !slot : slot == race.me)) continue;
            for (u32 c = 0; c < count; c++) if (new_input(slot, r, from + c, d + Q_HEAD + c * PAD)) { some = true; if (i) pass_on(i, r, from + c, d + Q_HEAD + c * PAD); }
            if (some && i) quick_input(slot, r, i);
        }
    }
}

/* ---- joining ---------------------------------------------------------------------------------------
 * A guest says HELLO, with a random number. If the game has a password, the host answers with a
 * number of its own (ASK), and the guest proves with both that it knows the password (PROOF). */
static u64 wrong_at;
static void refuse(Player *p, const char *why) { net_send(p->link, REFUSED, why, strlen(why)); p->refused = now_ns(); }      /* the link stays for a second, or they might only see that it was closed */
static void let_in(int i) {
    Player *p = &player[i]; u8 key[NET_KEY]; int k = 0; char t[120];
    for (int q = 0; q < MAX_PLAYERS; q++) k += joined(q);
    if (k >= CARS) { refuse(p, "The game is full. Five players can be in it."); return; }
    strcpy(p->name, p->wish);
    for (int again = 2, q = 0; q < MAX_PLAYERS; q++) if (q != i && player[q].here && !strcmp(player[q].name, p->name)) {      /* two with the same name */
        char base[ONLINE_NAME + 1];
        set_name(base, p->name, ONLINE_NAME - 3); base[ONLINE_NAME - 3] = 0;
        snprintf(p->name, sizeof p->name, "%.13s %d", base, again++); q = -1;
    }
    const bool quick = secret_random(key, sizeof key);
    net_send(p->link, WELCOME, key, quick ? sizeof key : 0);
    if (quick) net_quick_open(p->link, key);
    send_names();
    snprintf(t, sizeof t, on || race.n ? "%s is here and will be in the next race" : "%s is here", p->name);
    announce(t);
}
static void at_the_door(int i, u8 type, const u8 *d, size_t n) {
    Player *p = &player[i];
    if (p->refused) return;
    if (type == HELLO && !p->hello) {
        if (n < 10 || memcmp(d, magic, 8)) refuse(p, "That is not a game of Rollcage Stage II.");
        else if ((g16(d + 8) & 0xFF) != PROTOCOL) refuse(p, "The host has another version of rs2-uncaged. Everybody needs the same one.");
        else if (g16(d + 8) != version()) {
            char t[120];
            snprintf(t, sizeof t, "The host plays with the %s disc. Everybody needs the same one.", images_disc()->name);
            refuse(p, t);
        }
        else if (n != 11 + ONLINE_NAME + SECRET_NUMBER) refuse(p, "That is not a game of Rollcage Stage II.");
        else {
            p->hello = true; p->car = SDL_min(d[10], ONLINE_CARS - 1);
            set_name(p->wish, (const char *)d + 11, strnlen((const char *)d + 11, ONLINE_NAME));
            memcpy(p->numbers + SECRET_NUMBER, d + 11 + ONLINE_NAME, SECRET_NUMBER);
            if (!*password) let_in(i);
            else if (secret_random(p->numbers, SECRET_NUMBER)) net_send(p->link, ASK, p->numbers, SECRET_NUMBER);
            else refuse(p, "The host cannot check the password.");
        }
    } else if (type == PROOF && p->hello && !p->proved && n == SECRET_PROOF) { memcpy(p->proof, d, n); p->proved = true; }
    else { net_close(p->link); p->here = false; }
}
static void check_proof(int i) {                          /* after a wrong one, a second goes by before the next is looked at: that is too slow for guessing */
    Player *p = &player[i]; u8 right[SECRET_PROOF];
    if (wrong_at && now_ns() - wrong_at < 1000000000u) return;
    secret_proof(right, password, p->numbers, sizeof p->numbers);
    if (secret_same(right, p->proof, sizeof right)) { let_in(i); return; }
    wrong_at = now_ns();
    printf("online: somebody who called themselves %s did not know the password\n", p->wish); fflush(stdout);
    refuse(p, "The password is wrong. It is on the Multiplayer page.");
}
static void from_guest(int i, u8 type, const u8 *d, size_t n) {
    Player *p = &player[i];
    if (!joined(i)) at_the_door(i, type, d, n);
    else if (type == LEFT && p->slot) { char t[120]; snprintf(t, sizeof t, "%s is out of the race: it was not the same there any more", p->name); leave_slot(i); announce(t); }
    else if (type == READY && n == LAYOUT) { memcpy(p->layout, d, LAYOUT); p->ready = true; }
    else if (type == CAR && n == 1) p->car = SDL_min(d[0], ONLINE_CARS - 1);
    else if (type == SEEN) p->looking = false;
    else if (type == LATE && n == 4 && g16(d) == run && p->slot) held_up((float)g16(d + 2));
    else if (type == INPUT && n == 7 + PAD && p->slot && p->slot < race.n && !left[p->slot]) {
        u16 r = g16(d + 1); u32 s = g32(d + 3);
        if (r != run && r != (u16)(run + 1)) return;
        if (s < inputs_of(r)->have[p->slot]) return;     /* has come by UDP */
        if (!new_input(p->slot, r, s, d + 7)) { remove_player(i, "sent something wrong and is out"); return; }
        pass_on(i, r, s, d + 7); quick_input(p->slot, r, i);
    }
}
static void start_message(const u8 *d, size_t n) {
    if (n < 12 + BLOCK + CARS * (ONLINE_NAME + 1 + LAYOUT)) return;
    race.run = g16(d); race.n = SDL_clamp(d[2], 2, CARS); race.me = SDL_clamp(d[3], 1, race.n - 1); race.delay = race.first = SDL_clamp(d[4], 1, 30); race.ntsc = d[5];
    race.seed = g32(d + 6); memcpy(race.options, d + 10, 2); d += 12;
    memcpy(race.block, d, BLOCK); d += BLOCK;
    for (int i = 0; i < CARS; i++, d += ONLINE_NAME + 1 + LAYOUT) { set_name(race.name[i], (const char *)d, strnlen((const char *)d, ONLINE_NAME)); memcpy(race.layout[i], d + ONLINE_NAME + 1, LAYOUT); }
    memset(left, 0, sizeof left); memset(inputs, 0, sizeof inputs);
    run = race.run; race.pending = true; has_picture = false;
}
static void from_host(u8 type, const u8 *d, size_t n) {
    char t[200];
    snprintf(t, sizeof t, "%.*s", (int)SDL_min(n, sizeof t - 1), (const char *)d);
    for (char *s = t; *s; s++) if ((u8)*s < 32) *s = ' ';
    if (type == WELCOME) { welcome = true; if (n == NET_KEY) net_quick_open(server, d); }
    else if (type == ASK && n == SECRET_NUMBER && !welcome) {
        u8 numbers[2 * SECRET_NUMBER], proof[SECRET_PROOF];
        if (!*password) { say("The host's game has a password. Type it in on the Multiplayer page."); lost = true; return; }
        memcpy(numbers, d, SECRET_NUMBER); memcpy(numbers + SECRET_NUMBER, my_number, SECRET_NUMBER);
        secret_proof(proof, password, numbers, sizeof numbers);
        net_send(server, PROOF, proof, sizeof proof);
    }
    else if (type == REFUSED) { say("%s", t); lost = true; }
    else if (type == NEWS) say("%s", t);
    else if (type == PLAYERS) {
        n_names = (int)SDL_min(n / sizeof *names, (size_t)MAX_PLAYERS);
        for (int i = 0; i < n_names; i++) set_name(names[i], (const char *)d + (size_t)i * sizeof *names, strnlen((const char *)d + (size_t)i * sizeof *names, ONLINE_NAME));
    } else if (type == STATE && n >= 4 && d[3] <= MAX_PLAYERS && n == 4 + (size_t)d[3] * 5) {
        state.doing = d[0]; state.types = d[1] & ALL_TYPES ? d[1] & ALL_TYPES : ALL_TYPES; state.me = d[2]; state.n = d[3];
        for (int i = 0; i < state.n; i++) { state.slot[i] = d[4 + i * 5]; state.ping[i] = g16(d + 5 + i * 5); state.peak[i] = g16(d + 7 + i * 5); }
    } else if (type == SCREEN && n) {
        preview_unpack(d + 1, n - 1);
        if (d[0]) { picture_no++; has_picture = true; net_send(server, SEEN, NULL, 0); }      /* that was the last part: ready for the next picture */
    } else if (type == START && !on) start_message(d, n);
    else if (!race.n) return;
    else if (type == INPUT && n == 7 + PAD && d[0] < race.n && d[0] != race.me) {
        const u16 r = g16(d + 1); const u32 s = g32(d + 3); const int k = d[0];
        new_input(k, r, s, d + 7);
    } else if (type == LEFT && n == 7 && d[0] && d[0] < race.n) {
        u16 r = g16(d + 1); int k = d[0];
        if (r != run && r != (u16)(run + 1)) return;
        inputs_of(r)->gone[k] = g32(d + 3);
        if (r != run) left[k] = true;                    /* the second of the two messages */
    } else if (type == CHECK && n == 10 && g16(d) == run && on) {
        u32 s = g32(d + 2);
        if (s + RING <= summed || s >= summed + RING) return;
        checks[s % RING] = g32(d + 6); checked[s % RING] = true;
        if (s < summed && !check_sum(s)) strayed = true;      /* otherwise when this computer gets there */
    } else if (type == PACE && n == 4) { memcpy(&host_off, d, 4); host_off_known = host_off > -1000 && host_off < 1000; }
    else if (type == DELAY && n == 3 && g16(d) == run) { race.delay = SDL_clamp(d[2], 1, 30); stops.least = SDL_min(stops.least, race.delay); stops.most = SDL_max(stops.most, race.delay); }
}
static void ping(int link, u64 *asked, u64 every) {
    const u64 t = now_ns();
    if (t - *asked < every) return;
    *asked = t;
    net_send(link, PING, &t, 8);
}
static u16 peak_of(const Player *p) {                    /* the third longest way of the last few seconds: once can be chance */
    u16 top[3] = {0};
    for (u32 i = 0; i < SDL_min(p->n_trips, SDL_arraysize(p->trips)); i++) {
        u16 v = p->trips[i];
        for (int k = 0; k < 3; k++) if (v > top[k]) { const u16 t = top[k]; top[k] = v; v = t; }
    }
    return SDL_max(top[2], (u16)(p->trip + .5f));
}
static u64 begun, tried;
static bool join(void) {
    u8 m[11 + ONLINE_NAME + SECRET_NUMBER] = {0};
    tried = server_heard = now_ns();
    net_close(server);
    if ((server = net_connect(address, port)) < 0) return false;
    memcpy(m, magic, 8); p16(m + 8, version()); m[10] = (u8)my_car; memcpy(m + 11, my_name, strlen(my_name));
    if (*password && !secret_random(my_number, sizeof my_number)) return false;
    memcpy(m + 11 + ONLINE_NAME, my_number, sizeof my_number);
    net_send(server, HELLO, m, sizeof m);
    return true;
}
static void handle(void) {
    const u8 *d; u8 type; size_t n; const u64 t = now_ns();
    net_poll();
    handle_quick(t);
    if (role == HOST) {
        for (int k; (k = net_accept()) >= 0;) {
            int i = 1;
            while (i < MAX_PLAYERS && player[i].here) i++;
            if (i == MAX_PLAYERS) { net_close(k); continue; }
            player[i] = (Player){.here = true, .link = k, .heard = t, .since = t, .trip = 20};
        }
        for (int i = 1; i < MAX_PLAYERS; i++) {
            Player *p = &player[i];
            while (p->here && (d = net_next(p->link, &type, &n))) {
                p->heard = t;
                if (type == PING && n == 8) net_send(p->link, PONG, d, n);
                else if (type == PONG && n == 8) { u64 was; memcpy(&was, d, 8); float ms = (float)((s64)(t - was) / 1000) / 1000.f; if (!p->quick && ms >= 0 && ms < 5000) note_trip(p, ms); }
                else from_guest(i, type, d, n);
            }
            if (!p->here) continue;
            if (!joined(i) && p->proved && !p->refused) check_proof(i);
            if (!p->here) continue;
            if (!joined(i)) { if (net_state(p->link) != NET_OPEN || t - p->since > 10000000000u || (p->refused && t - p->refused > 1000000000u)) { net_close(p->link); p->here = false; } continue; }
            if (p->quick && t - p->quick_heard > 3000000000u) p->quick = p->timed = false;      /* no longer by UDP: measured anew */
            quick_ping(p->link, &p->quick_asked, 130000000, &p->quick_no);      /* so that they fall into all parts of a gap that comes twice a second */
            ping(p->link, &p->asked, p->quick ? 1000000000 : 130000000);
            if (net_state(p->link) != NET_OPEN) remove_player(i, "has left");
            else if (t - p->heard > SILENCE * 1000000000ull) remove_player(i, "does not answer any more");
        }
    } else {
        while ((d = net_next(server, &type, &n))) {
            server_heard = t;
            if (type == PING && n == 8) net_send(server, PONG, d, n);
            else if (type != PONG) from_host(type, d, n);
        }
        if (!welcome && !lost && net_state(server) != NET_OPEN && net_state(server) != NET_CONNECTING && t - begun < 10000000000u) {      /* the host may be starting just now */
            if (t - tried > 1000000000u) join();
            return;
        }
        ping(server, &server_asked, 500000000);
        quick_ping(server, &quick_asked, 500000000, &quick_no);      /* tells the host where to send, and the routers in between */
        const int st = net_state(server);
        if (!lost && (st == NET_CLOSED || (t - server_heard > SILENCE * 1000000000ull))) {
            if (welcome) say("The connection to the host was lost."); else say("Cannot join %s: %s.", address, st == NET_CLOSED ? net_error() : "it does not answer");
            lost = true;
        }
    }
}
void online_poll(void) {                                 /* called very often: look for messages 2000 times a second */
    static u64 last;
    if (role == ALONE) return;
    const u64 t = now_ns();
    if (t - last < 500000) return;
    last = t;
    handle();
}
void online_sleep(u64 ns) {
    if (role == ALONE) { SDL_DelayPrecise(ns); return; }
    const u64 end = now_ns() + ns;
    for (u64 t; (t = now_ns()) < end;) {
        if (end - t > 2000000) net_wait(1); else { SDL_DelayPrecise(end - t); break; }
        handle();
    }
}

/* ---- keeping pace ------------------------------------------------------------------------------
 * No two computers' clocks are the same, and the faster one would have to wait for the other
 * again and again, which is a jerk each time. So a guest measures how much later the host does
 * the same step, which includes the way there, and the host measures the same for the guest. Half
 * the difference is how far the guest is ahead: it runs up to 2% slower or faster until that is 0. */
u64 online_trim(u64 period) {
    if (role != GUEST || !on || !off_known || !host_off_known) return period;
    float ahead = (off - host_off) / 2;                  /* ms */
    if (fabsf(ahead) < 0.5f) return period;
    return (u64)((double)period * (1 + (double)SDL_clamp(ahead / 1000, -0.02f, 0.02f)));
}

/* ---- for those who wait ------------------------------------------------------------------------------ */
/* In the first two levels of a league everybody has to drive a car of the same type, as in the original. */
static int types_for(u32 mode, u32 level) { return (mode == LEAGUE || mode == BONUS || mode == CAMPAIGN) && level < 2 ? 1 << level : ALL_TYPES; }
static int fitting(int car, int types) {                 /* the same car, of a type that may take part */
    for (int t = 0; !(types >> car % 3 & 1) && t < 3; t++) if (types >> t & 1) car = car / 3 * 3 + t;
    return car;
}
static bool alone;                                       /* the host has gone into a race that is not for the others */
static bool choosing_race(void) { const u32 s = rd32(M(M_SCREEN)); return s >= 7 && s <= 15; }      /* what kind of game it is has been chosen */
static void tell_state(void) {                           /* the host, at every video frame */
    static u64 last; static u8 sent[4 + MAX_PLAYERS]; static int sent_n;
    u8 m[4 + MAX_PLAYERS * 5], now[4 + MAX_PLAYERS]; int n = 0; const u64 t = now_ns();
    now[0] = race.n ? SHARED : alone ? DRIVING_ALONE : CHOOSING;
    now[1] = (u8)(g_in_menus ? choosing_race() ? types_for(rd8(M(M_MODE)), rd8(RACE + R_LEVEL)) : ALL_TYPES : race.n ? types_for(rd8(RACE + R_MODE), rd8(RACE + R_LEVEL)) : ALL_TYPES);
    now[2] = 0;
    for (int i = 0; i < MAX_PLAYERS; i++) if (player[i].here && *player[i].name) now[4 + n++] = race.n && (!i || player[i].slot) ? (u8)player[i].slot : NOBODY;
    now[3] = (u8)n;
    if (t - last < 1000000000u && sent_n == n && !memcmp(sent, now, 4 + (size_t)n)) return;
    last = t; sent_n = n; memcpy(sent, now, 4 + (size_t)n);
    state.doing = now[0]; state.types = now[1]; state.me = 0; state.n = (u8)n; memcpy(state.slot, now + 4, (size_t)n);
    memcpy(m, now, 4);
    for (int i = 0, k = 0; i < MAX_PLAYERS; i++) if (player[i].here && *player[i].name) {
        state.ping[k] = !i ? 0 : player[i].timed ? (u16)(player[i].trip + .5f) : NO_PING;
        state.peak[k] = !i ? 0 : player[i].timed ? peak_of(&player[i]) : NO_PING;
        m[4 + k * 5] = now[4 + k]; p16(m + 5 + k * 5, state.ping[k]); p16(m + 7 + k * 5, state.peak[k]); k++;
    }
    for (int i = 0, k = 0; i < MAX_PLAYERS; i++) if (player[i].here && *player[i].name) {
        m[2] = (u8)k++;
        if (i) net_send(player[i].link, STATE, m, 4 + (size_t)n * 5);
    }
}
static void show_screen(void) {                          /* the host's picture goes to whoever has the last one and is not in the race */
    static u64 last; const u64 t = now_ns(); bool any = false; u8 m[NET_MAX];
    if (t - last < (race.n ? 250000000u : 80000000u)) return;      /* in a shared race the connection is for the race */
    #define WATCHES(p) ((p)->here && (p)->ready && !(p)->looking && !(race.n && (p)->slot))
    for (int i = 1; i < MAX_PLAYERS; i++) any |= WATCHES(&player[i]);
    if (!any) return;
    last = t;
    const u32 no = preview_take();
    for (int i = 1; i < MAX_PLAYERS; i++) if (WATCHES(&player[i])) {
        Player *p = &player[i];
        for (int next = 0; next >= 0;) {
            const size_t n = preview_pack(p->seen, &next, m + 1, sizeof m - 1);
            m[0] = next < 0;
            if (n || p->looking) { net_send(p->link, SCREEN, m, 1 + n); p->looking = true; }
        }
        p->seen = no;
    }
}
static int ping_to(int k) {                              /* there and back between this player and the one at place k; -1: not known */
    if (k < 0 || k >= state.n || state.me >= state.n || k == state.me) return -1;
    const int own = state.ping[state.me], other = state.ping[k];
    return own == NO_PING || other == NO_PING ? -1 : own + other;      /* the host is in between, and has 0 */
}
static const char *ping_text(int k) {                    /* the bars are for how it plays: a quick connection with gaps has fewer */
    static char t[16]; const int ms = ping_to(k);
    if (ms < 0) return "";
    const int peak = state.peak[state.me] + state.peak[k];
    snprintf(t, sizeof t, "%c %d ms", UI_SIGNAL + (peak <= 45 ? 4 : peak <= 90 ? 3 : peak <= 170 ? 2 : 1), SDL_min(ms, 9999));
    return t;
}

/* ---- what is said on the picture ------------------------------------------------------------------ */
static bool list_held;
void online_list(bool show) { list_held = show; }
static bool is_out(int i) { return rd8(entry(i) + E_FLAGS) & OUT; }
static bool done(int car) { return rd8(entry(car) + E_FLAGS) & (FINISHED | OUT); }
static bool by_points(u32 mode) { return mode == COMBAT || mode == COMBAT_2 || mode == ROUNDS; }      /* it is the points that win, not the place on the track */
static u32 points_of(int i, u32 mode) { return mode == ROUNDS ? rd16(RACE + R_ROUNDS + (u32)i * 2) : rd32(RACE + R_POINTS + (u32)i * 8) + (mode == CAMPAIGN ? rd16(RACE + R_POINTS - 2 + (u32)i * 8) : 0); }
static const char *car_name(int car);
static int show_race(BoardRow *rows) {                   /* all cars in the race, the first one first */
    const u32 mode = rd8(RACE + R_MODE), laps = rd8(RACE + R_LAPS); const int n = (int)SDL_min(rd8(RACE + R_CARS), (u32)CARS);
    const bool points = by_points(mode); int order[CARS]; u32 key[CARS];
    for (int i = 0; i < n; i++) {
        key[i] = points ? ~points_of(i, mode) : rd8(entry(i) + E_PLACE);
        int k = i;
        for (; k && key[order[k - 1]] > key[i]; k--) order[k] = order[k - 1];
        order[k] = i;
    }
    for (int k = 0; k < n; k++) {
        const int i = order[k]; BoardRow *r = &rows[k]; char what[24] = ""; int who = 0;
        const char *is = i >= race.n ? "computer" : left[i] ? "has left" : i ? "" : "host";
        *r = (BoardRow){.mine = i == race.me};
        snprintf(r->place, sizeof r->place, "%d", k && key[i] == key[order[k - 1]] ? atoi(rows[k - 1].place) : k + 1);
        SDL_strlcpy(r->name, i < race.n ? race.name[i] : car_name((int)rd8(RACE + R_MODEL + (u32)i) - FIRST_MODEL), sizeof r->name);
        if (i < race.n && left[i]) ;
        else if (is_out(i)) strcpy(what, mode == PURSUIT ? "caught" : "out");
        else if (done(i)) strcpy(what, "finished");
        else if (!points && mode != PURSUIT && laps && laps < 100) snprintf(r->lap, sizeof r->lap, "%u/%u", SDL_clamp(rd8(entry(i) + E_LAP), 1, laps), laps);
        snprintf(r->more, sizeof r->more, "%s%s%s", is, *is && *what ? " · " : "", what);
        if (points || mode == CAMPAIGN) snprintf(r->score, sizeof r->score, "%u", points_of(i, mode));
        while (who < state.n && state.slot[who] != i) who++;
        if (i < race.n && !left[i]) SDL_strlcpy(r->value, ping_text(who), sizeof r->value);
    }
    return n;
}
static void show_players(void) {
    static BoardRow rows[BOARD_ROWS]; const int n = SDL_min(SDL_min(n_names, (int)state.n), BOARD_ROWS);
    static const char *const host_does[] = {"choosing a race", "driving alone", "racing"};
    if (on) {
        const u32 mode = rd8(RACE + R_MODE); int k = show_race(rows);
        for (int i = 0; i < n && k < BOARD_ROWS; i++) if (state.slot[i] == NOBODY) {      /* and who waits for the next one */
            rows[k] = (BoardRow){.more = "waiting"};
            SDL_strlcpy(rows[k].name, names[i], sizeof rows[k].name); SDL_strlcpy(rows[k++].value, ping_text(i), sizeof rows[0].value);
        }
        bool laps = false;
        for (int i = 0; i < k; i++) laps |= *rows[i].lap != 0;
        overlay_board("Players", (const char *const[BOARD_HEADS]){laps ? "Lap" : "", mode == ROUNDS ? "Goals" : by_points(mode) || mode == CAMPAIGN ? "Points" : "", "Ping"}, rows, k, NULL);
        return;
    }
    for (int i = 0; i < n; i++) {
        const bool racing = state.slot[i] != NOBODY;
        rows[i] = (BoardRow){.mine = i == state.me};
        SDL_strlcpy(rows[i].name, names[i], sizeof rows[i].name);
        snprintf(rows[i].more, sizeof rows[i].more, "%s%s", i ? "" : "host · ", !i ? host_does[SDL_min(state.doing, 2)] : racing ? "racing" : "waiting");
        SDL_strlcpy(rows[i].value, ping_text(i), sizeof rows[i].value);
    }
    overlay_board("Players", (const char *const[BOARD_HEADS]){"", "", "Ping"}, rows, n, NULL);
}
static bool show_racing(void) {                          /* this player is at the end of the race, or out, and others are not */
    BoardRow rows[CARS]; int n = 0; const u32 phase = rd32(RACE + R_PHASE), laps = rd8(RACE + R_LAPS);
    if (!on || phase < RACING || phase >= OVER || !done(race.me)) return false;
    for (int i = 0; i < race.n; i++) if (!left[i] && !done(i)) {
        BoardRow *r = &rows[n++];
        *r = (BoardRow){0};
        SDL_strlcpy(r->name, race.name[i], sizeof r->name);
        if (laps && laps < 100 && rd8(RACE + R_MODE) != PURSUIT) snprintf(r->value, sizeof r->value, "lap %u of %u", SDL_clamp(rd8(entry(i) + E_LAP), 1, laps), laps);
    }
    if (n) overlay_board("Still racing", NULL, rows, n, NULL);
    return n > 0;
}
static void list_names(char *out, size_t n, int from) {
    size_t k = 0;
    *out = 0;
    for (int i = from; i < n_names && k < n; i++) k += (size_t)snprintf(out + k, n - k, "%s%s", i > from ? ", " : "", names[i]);
}
static bool waiting_room, board_away, large;              /* a guest between races; it has put the last race's results away; it has the host's picture in the middle */
static u32 held;                                          /* the buttons that were down when the guest's screen last looked at them */
static u64 paused_at;                                     /* g_frame */
static char waiting_for[80], lost_why[200]; static u64 lost_at;
static void show_messages(void) {
    char all[200], t[400] = "";
    const u64 now = now_ns();
    if (lost) {
        if (!lost_at) { lost_at = now; SDL_strlcpy(lost_why, news, sizeof lost_why); }
        overlay_panel("Disconnected", lost_why); overlay_note(""); overlay_picture("", NULL, 0, 0, 0, false);
        if (now - lost_at > 4000000000u) g_quit = true;
        return;
    }
    const bool picture = waiting_room && welcome && has_picture; const char *host = n_names ? names[0] : "The host";
    if (picture) snprintf(t, sizeof t, "%s's screen · " UI_SQUARE " %s", host, large ? "smaller" : "larger");
    overlay_picture(t, picture ? preview_pixels() : NULL, PREVIEW_W, PREVIEW_H, picture_no, large);
    for (int i = 0; on && i < race.n; i++) if (i != race.me) {
        int k = 0;
        while (k < state.n && state.slot[k] != i) k++;
        overlay_name(i, left[i] ? "" : race.name[i], ping_text(k));
    }
    if (role == GUEST && !welcome) overlay_panel("Joining", address);
    else if (*waiting_for) overlay_panel("", waiting_for);
    else if (list_held) show_players();
    else if (n_board && waiting_room && !board_away && !(large && picture)) overlay_board("Results", NULL, board, n_board, "Press " UI_CROSS " to choose your car");
    else if (g_frame - paused_at > 8 && show_racing()) ;
    else if (n_board && on && rd32(RACE + R_PHASE) == OVER && rd8(RACE + R_MODE) != CAMPAIGN) {      /* there the game's own points are in the same place */
        snprintf(t, sizeof t, "%s goes on to the next race", race.name[0]);
        overlay_board("Results", NULL, board, n_board, race.me ? t : "");
    } else overlay_panel("", "");
    if (now < news_until) snprintf(t, sizeof t, "%s", news);
    else if (waiting_room && welcome) {
        static const char *const does[] = {"%s chooses the race", "%s is driving alone", "You are in the race after this one"};
        size_t k = (size_t)snprintf(t, sizeof t, "The car you see is yours · ");
        k += (size_t)snprintf(t + k, sizeof t - k, does[SDL_min(state.doing, 2)], host);
        if (state.types != ALL_TYPES) k += (size_t)snprintf(t + k, sizeof t - k, " · This campaign is for cars of type %s", state.types & 1 ? "I" : "II");
        snprintf(t + k, sizeof t - k, "%s · " UI_TAB " players", n_board ? " · " UI_TRIANGLE " results" : "");
    }
    else if (role == HOST && g_in_menus) {
        const char *own = online_address();
        int k = port == ONLINE_PORT ? snprintf(t, sizeof t, "Others can join at %s", *own ? own : "this computer") : snprintf(t, sizeof t, "Others can join at %s:%d", *own ? own : "this computer", port);
        if (n_names > 1 && k < (int)sizeof t) { list_names(all, sizeof all, 1); snprintf(t + k, sizeof t - (size_t)k, " · With you: %s · " UI_TAB " players", all); }
    } else t[0] = 0;
    overlay_note(t);
}
void online_vblank(void) {
    if (role == ALONE) return;
    handle();
    if (role == HOST) { tell_state(); show_screen(); }
    show_messages();
    if (role == HOST && !g_pad[1].connected) {           /* games for two are there only with a second controller, and ask both players to choose */
        g_pad[1] = g_pad[0];
        if (!g_in_menus) g_pad[1] = (PadState){.lx = 0x80, .ly = 0x80, .rx = 0x80, .ry = 0x80};
        g_pad[1].connected = true;
    }
    if (role == GUEST && !waiting_room && !on && (!race.n || race.pending) && !lost) {      /* past the films and the title, and out of the results of the last race */
        u16 b = g_frame % 24 < 4 ? 8 : g_frame % 24 >= 12 && g_frame % 24 < 16 ? 0x4000 : 0;
        g_pad[0].buttons = b; g_pad[0].connected = true;
    }
}
bool online_hurry(void) { return role == GUEST && !waiting_room && !on && !race.n && !lost; }

/* ---- a step ------------------------------------------------------------------------------------------ */
static u32 mix(u32 x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; return x ^ x >> 16; }
static void read_pad(u8 p[PAD], bool paused) {                        /* as the game has read it from the port */
    const u32 a = V(PORT_1); const u32 id = rd8(a + 1);
    memcpy(p, idle, PAD);
    if (!rd8(a) && (id == 0x41 || id == 0x73)) for (u32 k = 0; k < PAD; k++) p[k] = (u8)rd8(a + 1 + k);
    if (robot && !paused) {                                         /* full throttle, and anything else at random */
        const u32 r = mix((step / 12) * 31 + (u32)race.me * 977 + 5), q = mix(step * 7 + (u32)race.me); u32 b = r & 15 ? 0x4000 : 0x8000;
        if ((r >> 4 & 7) == 1) b |= 0x80;
        if ((r >> 4 & 7) == 2) b |= 0x20;
        for (u32 k = 0; k < 4; k++) if (!(q >> 5 * k & 31)) b |= (u32[]){0x2000, 0x1000, 0x400, 0x800}[k];
        p[1] &= (u8)~b; p[2] &= (u8)(~b >> 8);
    }
    if (race.me && !(p[1] & 8)) {                        /* Start stops the race for everybody */
        static u64 said;
        p[1] |= 8;
        if (now_ns() - said > 5000000000u) { said = now_ns(); say(rd32(RACE + R_PHASE) < 6 ? "Only %s can pause the race" : "%s goes on to the next race", race.name[0]); }
    }
}
static int missing(const Inputs *in) {                    /* a player whose controller for this step is not here yet, or -1 */
    for (int i = 0; i < race.n; i++) if (in->have[i] <= step && in->gone[i] > step) return i;
    return -1;
}
static u32 sum_up(void) {
    u32 h = 0x811C9DC5u;
    #define ADD(v) h = (h ^ (v)) * 0x01000193u
    ADD(rd32(V(SEED_RACE))); ADD(rd32(V(SEED_AI))); ADD(rd32(RACE + R_PHASE));
    for (int i = 0; i < (int)rd8(RACE + R_CARS) && i < CARS; i++) {
        const u32 car = rd32(entry(i));
        ADD(car);                                        /* the game puts some things in the order of their addresses */
        for (u32 k = 0; k < 24; k += 4) ADD(rd32(car + C_PLACE + k));      /* where it is, how fast it moves */
    }
    return h;
}
static void write_log(u32 h) {
    if (!steps_log) return;
    fprintf(steps_log, "%u %u %u %08x %08x %08x", run, step, rd32(RACE + R_PHASE), h, rd32(V(SEED_RACE)), rd32(V(SEED_AI)));
    for (int i = 0; i < (int)rd8(RACE + R_CARS) && i < CARS; i++) { const u32 c = rd32(entry(i)); fprintf(steps_log, " %d,%d,%d/%u%s", (s16)rd16(c + 0x2E), (s16)rd16(c + 0x32), (s16)rd16(c + 0x36), rd8(c + C_DRIVER), rd8(entry(i) + 0x19C) & 1 ? "f" : ""); }
    fputc('\n', steps_log);
}
static void use_pad(int i, const u8 p[PAD]) {
    const u32 a = PADS + (u32)i * PAD_STEP;
    wr8(a, 0);
    for (u32 k = 0; k < PAD; k++) wr8(a + 1 + k, k == 1 && i ? p[k] | 8 : p[k]);
}
static void computer_drives(int i) {                      /* the player has left: as when a player has finished */
    const u32 car = rd32(entry(i));
    use_pad(i, idle);
    if (rd8(car + C_DRIVER) == D_COMPUTER) return;
    call(F(0x8006C570), car, 0); call(F(0x8006B844), car, 0); call(F(0x8006B844), car, 0);
    wr8(car + C_DRIVER, D_COMPUTER);
}
static void take_step(bool paused) {
    if (lost) return;
    Inputs *in = inputs_of(run);
    u8 m[7 + PAD]; const u32 at = step + (u32)race.delay, h = sum_up();
    write_log(h);
    sums[step % RING] = h; summed = step + 1;
    if (role == HOST) calm_down();
    if (role == HOST) { if (step % 32 == 0) { u8 b[10]; p16(b, run); p32(b + 2, step); p32(b + 6, h); to_all(CHECK, b, 10, 0); } }
    else if (!check_sum(step)) strayed = true;
    m[0] = (u8)race.me; p16(m + 1, run);
    read_pad(m + 7, paused);
    for (u32 s; (s = in->have[race.me]) <= at;) {        /* one, but more or none when the delay has changed */
        p32(m + 3, s); taken_at[s % RING] = now_ns();
        memcpy(in->pad[race.me][s % RING], m + 7, PAD); in->have[race.me]++;
        if (role == HOST) to_all(INPUT, m, sizeof m, 0); else net_send(server, INPUT, m, sizeof m);
        for (int i = 0; i < race.n; i++) if (i != race.me && in->have[i] > s) measure(i, s);
    }
    quick_input(race.me, run, 0);
    handle();
    const u64 since = now_ns(); int who, first_who = -1; u64 again = 10000000;
    for (bool first = true; (who = missing(in)) >= 0 && !g_quit && !lost && !strayed; first = false) {
        if (first) { stats.waits++; first_who = who; }
        const u64 waited = now_ns() - since;
        if (waited > again) { quick_again(); again += waited < 500000000 ? 10000000 : 100000000; }
        if (waited > 1000000000u) snprintf(waiting_for, sizeof waiting_for, "Waiting for %s", race.name[who]);
        if (waited < 5000000) { host_poll(); net_wait(1); handle(); }
        else { net_wait(1); call(F(0x8009EE40), 0, 0); handle(); }      /* a video frame goes by: the sound and the window go on */
    }
    const u64 waited = now_ns() - since;
    waiting_for[0] = 0; stats.waited += waited; stats.worst = SDL_max(stats.worst, waited);
    if (lost || strayed || g_quit) return;
    if (first_who >= 0 && waited > 5000000 && step >= SETTLED && !paused) {
        stops.n++; stops.by[first_who]++; stops.all += waited; stops.worst = SDL_max(stops.worst, waited);
        const float ms = SDL_min((float)waited / 1e6f, 9999.f); u8 l[4];
        p16(l, run); p16(l + 2, (u32)ms);
        if (role == HOST) held_up(ms); else net_send(server, LATE, l, 4);
    }
    if (!paused && film_n == film_room) {
        void *more = realloc(film, (film_room * 2 + 4096) * sizeof *film);
        if (more) { film = more; film_room = film_room * 2 + 4096; }
    }
    for (int i = 0; i < race.n; i++) {
        if (step >= in->gone[i]) { computer_drives(i); film_gone[i] = SDL_min(film_gone[i], film_n); }
        else use_pad(i, in->pad[i][step % RING]);
        if (!paused && film_n < film_room) memcpy(film[film_n][i], in->pad[i][step % RING], PAD);
    }
    if (!paused && film_n < film_room) film_n++;
    step++;
    if (last_step && step >= last_step) g_quit = true;
}
/* The game has these only as pictures. In its own order; each comes in three types. */
static const char *car_name(int car) {
    static const char *const name[ONLINE_CARS / 3] = {"Taipan", "Python", "Viking", "Knight", "Panther", "Nemesis", "Cutter", "Viper", "Blade", "Raptor",
                                                      "Claw Fist", "Cobra", "Stinger", "Reaper", "Phoenix", "Hawk", "Black Widow", "Scorpion", "Wolf", "Genesis"};
    return car >= 0 && car < ONLINE_CARS ? name[car / 3] : "Car";
}
/* Who won. All computers have the same race, so they all come to the same list. */
static void note_results(void) {
    const u32 phase = rd32(RACE + R_PHASE), mode = rd8(RACE + R_MODE); const int n = (int)SDL_min(rd8(RACE + R_CARS), (u32)CARS);
    const bool points = by_points(mode);
    u32 key[CARS]; int order[CARS];
    for (int i = 0; i < n; i++) if (!done_at[i] && rd8(entry(i) + E_FLAGS) & FINISHED) done_at[i] = SDL_max(rd32(entry(i) + E_CLOCK), 1);
    bool any = points;
    for (int i = 0; i < n; i++) any |= done_at[i] != 0;
    if (phase < RACING || phase > OVER || !any || ((mode == PURSUIT || mode == BONUS) && phase < OVER)) return;  /* the host may also end it before all have finished */
    for (int i = 0; i < n; i++) {                        /* the smallest is first */
        const u32 place = rd8(entry(i) + E_PLACE);
        key[i] = points ? ~points_of(i, mode) : mode == CAMPAIGN || mode == PURSUIT || mode == BONUS ? place : (done_at[i] ? done_at[i] : 0x1FFFFFFF) * 8 + place;
        order[i] = i;
    }
    for (int i = 1; i < n; i++) for (int k = i; k && key[order[k]] < key[order[k - 1]]; k--) { const int o = order[k]; order[k] = order[k - 1]; order[k - 1] = o; }
    n_board = n;
    best_other = order[0] || n < 2 ? order[0] : order[1]; host_won = key[0] <= key[best_other];
    for (int k = 0; k < n; k++) {
        const int i = order[k]; BoardRow *b = &board[k];
        snprintf(b->place, sizeof b->place, "%d", k && key[i] == key[order[k - 1]] ? atoi(b[-1].place) : k + 1);
        if (i < race.n) snprintf(b->name, sizeof b->name, "%s", race.name[i]);
        else snprintf(b->name, sizeof b->name, "%s (computer)", car_name((int)rd8(RACE + R_MODEL + (u32)i) - FIRST_MODEL));
        const u32 t = (u32)((u64)done_at[i] * 100 / SECOND);
        if (points) snprintf(b->value, sizeof b->value, "%u", ~key[i]);
        else if (mode == CAMPAIGN) snprintf(b->value, sizeof b->value, "%u", points_of(i, mode));
        else if (mode == PURSUIT || mode == BONUS) strcpy(b->value, is_out(i) ? mode == PURSUIT ? "caught" : "out" : key[i] == 1 ? "winner" : "–");
        else if (done_at[i]) snprintf(b->value, sizeof b->value, "%u:%02u.%02u", t / 6000, t / 100 % 60, t % 100);
        else strcpy(b->value, "–");
        b->mine = i == race.me;
    }
}
/* The game's own winner screen has the first two players only. So the second one there is the
 * best of all others, until the action replay, which can be started from there, or the next race. */
static const struct { u16 at, size; } of_player[] = {{R_MODEL, 1}, {R_TEAM, 1}, {R_POINTS - 4, 8}, {R_ROUNDS, 2}, {R_TIMES, TIMES}};
static bool was_split, winner_screen, moved; static u8 second_was[80];
static int team_of(int car) { for (u32 i = 0; i < 5 * TEAM_CARS; i++) if (rd8(M(TEAMS) + i * 2) == (u32)(FIRST_MODEL + car)) return (int)(i / TEAM_CARS); return 0; }
static void show_second(int i) {
    u8 *k = second_was;
    for (size_t f = 0; f < SDL_arraysize(of_player); f++) {
        const u32 n = of_player[f].size; u8 *first = g_ram + PHYS(RACE) + of_player[f].at;
        memcpy(k, first + n, n); k += n;
        memmove(first + n, first + (u32)i * n, n);
    }
    wr8(RACE + R_TEAM + 1, (u32)team_of((int)rd8(RACE + R_MODEL + 1) - FIRST_MODEL));
    wr8(RACE + R_PLACE, host_won ? 1 : 2); wr8(RACE + R_PLACE + 1, host_won ? 2 : 1);
    moved = true;
}
static void second_back(void) {
    const u8 *k = second_was;
    for (size_t f = 0; moved && f < SDL_arraysize(of_player); f++) { memcpy(g_ram + PHYS(RACE) + of_player[f].at + of_player[f].size, k, of_player[f].size); k += of_player[f].size; }
    moved = false;
}
static bool sharing(void) { return race.n > 0 && !rd8(RACE + R_KIND); }
static void leave_race(void) { wr32(RACE + R_PHASE, 8); wr32(RACE + R_TIMER, 0); }      /* as "Quit race" does */

static int eye_was; static u32 view_was;                 /* whose car this player sees, and what was in the place for its camera */

/* ---- hooks: the race ----------------------------------------------------------------------------------- */
static void before_setup(Rs2Regs *r, void *u) {          /* the race is about to be loaded, for the first time or again */
    (void)r;
    game = u;
    on = sharing();
    replay = shared && rd8(RACE + R_KIND) == REPLAY;
    if (replay) {
        second_back();
        if (rd8(RACE + R_SPLIT)) { was_split = true; wr8(RACE + R_SPLIT, 0); wr8(RACE + R_FULL, 1); }      /* as in the race itself */
    } else { shared = on ? race.n : 0; winner_screen = moved = false; }
    for (int i = 0; i < CARS; i++) overlay_name(i, on && i < race.n && i != race.me ? race.name[i] : "", "");
    overlay_view();                                      /* nothing to see yet: the last race's names are gone */
    step = 0; eye_was = 0;
    if (on || replay) for (int i = 0; i < CARS; i++) use_pad(i, idle);
    if (!on) return;
    n_board = 0; best_other = 1; memset(done_at, 0, sizeof done_at);
    summed = film_n = 0; strayed = false; race.pending = false; off_known = host_off_known = false;
    memset(checked, 0, sizeof checked); memset(taken_at, 0, sizeof taken_at);
    for (int i = 1; i < MAX_PLAYERS; i++) player[i].off = 0;
    inputs_of(run);
    for (int i = 0; i < CARS; i++) film_gone[i] = ~0u;
    memset(&stops, 0, sizeof stops); stops.least = stops.most = race.delay; window_pictures(&stops.shown, &stops.late);
    calm = 20000000000u; calm_since = now_ns(); last_stop = 0;
    const u32 seed = mix(race.seed + run) & 0x7FFFFFFF;
    wr32(V(SEED_VIEW), seed); wr32(V(SEED_RACE), seed); wr32(RACE + R_SEED, seed);
    printf("online: race %u with %d players, this is number %d, delay %d, mode %u\n", run, race.n, race.me + 1, race.delay, rd8(RACE + R_MODE)); fflush(stdout);
}
static void pads_found(Rs2Regs *r, void *u) {            /* the game has given each car a controller */
    (void)r; (void)u;
    for (int i = replay ? 2 : 0; (on || replay) && i < shared; i++) {
        const u32 car = rd32(entry(i));
        wr8(car + C_DRIVER, D_PAD); wr32(car + C_PAD, PADS + (u32)i * PAD_STEP);
        if (replay || i != race.me) { wr16(car + C_PORT, 4); wr16(car + C_MOTORS, 0); }      /* only this player's controller shakes */
    }
}
/* Whose car this player sees: the own one. When that is out of the race and gone, the first of the players that is not. */
static int eye(void) {
    if (!on || !is_out(race.me)) return race.me;
    for (int i = 0; i < race.n; i++) if (!left[i] && !is_out(i)) return i;
    return eye_was;
}
static void before_step(Rs2Regs *r, void *u) {
    (void)r; (void)u;
    if (replay) {
        write_log(sum_up());
        for (int i = 1; i < shared; i++) if (step >= film_gone[i]) computer_drives(i); else if (i > 1 && step < film_n) use_pad(i, film[step][i]);
        step++;
    }
    if (!on) return;
    const int e = eye(); const u32 cam = rd32(entry(0) + 4);
    if (e != eye_was) {                                  /* the camera belongs to the car that this player watches */
        if (eye_was) wr32(entry(eye_was) + 4, view_was);
        view_was = rd32(entry(e) + 4); eye_was = e;
        wr32(entry(e) + 4, cam); wr32(cam + 4, rd32(entry(e)));
    }
    take_step(false);
    note_results();
    if (strayed) { printf("online: not the same any more, noticed at step %u of race %u, mode %u\n", step, run, rd8(RACE + R_MODE)); race_report(); say("Your race is not the same as the host's any more. Do you all have the same mods?"); leave_race(); on = false; race.n = 0; net_send(server, LEFT, NULL, 0); }
}
/* Whatever has fallen out of the world is about to be put back, which is also marked in it. The
 * camera counts as well, and when it is one of them, the game leaves the cars for the next
 * step. But every computer has another camera, so this one is done before. */
enum { T_KIND = 0x1FF, KIND_CAMERA = 4, T_CAMERA = 0x144, T_MARK = 0x114, PUT_BACK = 0x20 };
static void spread_out(int i) {                          /* Pursuit has only two places to start from: here everybody is as far away from the next as from the one behind */
    const u32 path = rd32(rd32(V(TRACK)) + 0x60) + 12, points = rd32(path + 8), n = rd16(path);
    u32 first = 0; s64 nearest = INT64_MAX;
    #define AT(a, k) ((s64)(s16)rd16((a) + (k)))
    for (u32 i = 0; i < n; i++) {
        s64 away = 0;
        for (u32 k = 0; k < 3; k++) { const s64 d = AT(points + i * 16, k * 2) - AT(rd32(entry(0)) + C_PLACE, k * 4 + 2); away += d * d; }
        if (away < nearest) { nearest = away; first = i; }
    }
    if (!n) return;
    const u32 car = rd32(entry(i)), p = points + (first + n * (u32)i / (u32)shared) % n * 16;
    for (u32 k = 0; k < 3; k++) wr32(car + C_PLACE + k * 4, rd16(p + k * 2) << 16);
    wr32(car + T_MARK, PUT_BACK);                        /* the game does the rest, and turns it the right way */
}
static void before_put_back(Rs2Regs *r, void *u) {
    (void)r; (void)u;
    if (!on && !replay) return;
    const u32 list = rd32(V(THINGS)), n = rd16(V(N_THINGS));
    for (u32 i = 0; i < n; i++) {
        const u32 t = rd32(list + i * 4);
        if (rd32(t + T_MARK) == PUT_BACK && (rd32(t) & T_KIND) == KIND_CAMERA) { call(F(0x8004535C), rd32(t + T_CAMERA), 0); wr32(t + T_MARK, 0); }
    }
    if (step && step < (u32)shared && shared > 2 && rd8(RACE + R_MODE) == PURSUIT) spread_out((int)step);      /* the game can find the right place for only one at a time */
}
/* ---- the games in which a player can be out before the others -------------------------------------------- */
enum { E_END = 0x19D };
static void end_of_drive(int i) {                        /* what the game does with a player who is at the end; the computer drives on */
    computer_drives(i);
    call(F(0x80095A9C), entry(i), 0); wr8(entry(i) + E_END, 1); call(F(0x8002D13C), entry(i), 0);
}
/* Pursuit. The game compares two players only: who has caught up all that was between them has
 * won. Here that takes the other one out of the race, and the last one wins. */
static s32 along(int i) { return (s32)((rd8(entry(i) + E_LAP) << 16) + rd32(entry(i) + E_ALONG)); }      /* laps, 65536 each */
static void pursuit(Rs2Regs *r, void *u) {
    static s32 from[CARS];
    (void)r; (void)u;
    if ((!on && !replay) || shared < 3) return;
    hooks_skip();
    const u32 phase = rd32(RACE + R_PHASE); const int n = SDL_min(shared, CARS); int in = 0;
    if (phase >= OVER) return;
    if (phase < RACING) { for (int i = 0; i < n; i++) from[i] = along(i); return; }
    for (int i = 0; i < n; i++) in += !is_out(i);
    for (int i = 0; i < n; i++) for (int k = 0; k < n && in > 1 && !is_out(i); k++) {
        if (k == i || is_out(k) || along(k) - along(i) <= (((from[k] - from[i]) >> 16) + 1) * 65536) continue;
        wr8(entry(i) + E_PLACE, (u32)in--);
        call(F(0x80079A38), (u32)i, 0);
        wr8(rd32(entry(i)) + C_DRIVER, D_COMPUTER);
    }
    if (in > 1) return;
    wr32(RACE + R_PHASE, OVER); wr32(RACE + R_TIMER, 0);
    for (int i = 0; i < n; i++) {
        if (!is_out(i)) { wr8(entry(i) + E_PLACE, 1); if (!rd8(RACE + R_KIND)) end_of_drive(i); }
        wr8(entry(i) + E_FLAGS, rd8(entry(i) + E_FLAGS) | FINISHED);
    }
    call(F(0x80045CD0), 1, 0); call(F(0x80045A18), 0, 0);
}
/* The bonus race of a league, where the last one of each lap is out. The race is over when the player is: here, when the last of them is. a0: whose place it is. */
static void before_out(Rs2Regs *r, void *u) {
    (void)u;
    if (!on && !replay) return;
    int who = -1, others = 0;
    for (int i = 0; i < SDL_min(shared, CARS); i++) if (!is_out(i) && rd8(rd32(entry(i)) + C_DRIVER) != D_COMPUTER) { if (rd8(entry(i) + E_PLACE) == r->r[RS2_A0]) who = i; else others++; }
    if (who >= 0 && others) end_of_drive(who);
}
static void after_step(Rs2Regs *r, void *u) {
    (void)u;
    if (r->r[RS2_V0] || !on) return;                      /* 0: the race is over */
    race_report();
    on = false; run++;
    for (int i = 0; i < CARS; i++) overlay_name(i, "", "");
}
static void before_pause_step(Rs2Regs *r, void *u) { (void)r; (void)u; paused_at = g_frame; if (on) take_step(true); }
static void any_button(Rs2Regs *r, void *u) {            /* "press Start": in a shared race it is the host who can */
    (void)u;
    if (!on) return;
    hooks_skip();
    r->r[RS2_V0] = ~(rd8(PADS + 2) << 8 | rd8(PADS + 3)) & 0xFFFF;
}
/* The game has room for the controller layouts of two players. */
static u8 layout_was[LAYOUT]; static int layout_of = -1;
static void before_control(Rs2Regs *r, void *u) {
    (void)u;
    const u32 i = r->r[RS2_A1];
    layout_of = -1;
    if (i >= (u32)shared) return;                        /* also in the last steps after this player has left a race that goes on without them */
    u8 *p = g_ram + PHYS(RACE) + R_LAYOUT + i * LAYOUT;
    memcpy(layout_was, p, LAYOUT); memcpy(p, race.layout[i], LAYOUT);
    layout_of = (int)i;
}
static void after_control(Rs2Regs *r, void *u) {
    (void)r; (void)u;
    if (layout_of >= 0) memcpy(g_ram + PHYS(RACE) + R_LAYOUT + (u32)layout_of * LAYOUT, layout_was, LAYOUT);
    layout_of = -1;
}
/* The view: wherever the game asks for the first car to look at, it gets this player's. */
static bool swapped;
static void seen_car_in(Rs2Regs *r, void *u) { (void)u; if (on && !swapped && r->r[RS2_A0] == entry(0)) r->r[RS2_A0] = entry(eye_was); }
static void seen_car_out(Rs2Regs *r, void *u) { (void)u; if (on && !swapped && r->r[RS2_V0] == entry(0)) r->r[RS2_V0] = entry(eye_was); }
/* The camera that flies in before the start, and circles after the finish, picks cars by their
 * number, and it is for the first. So the first and the one that is watched change places while
 * it is at work. */
static void swap_cars(void) {
    u8 *a = g_ram + PHYS(entry(0)), *b = g_ram + PHYS(entry(eye_was)), t[ENTRY_SIZE];
    memcpy(t, a, ENTRY_SIZE); memcpy(a, b, ENTRY_SIZE); memcpy(b, t, ENTRY_SIZE);
    wr16(rd32(entry(0)) + C_NUMBER, 0); wr16(rd32(entry(eye_was)) + C_NUMBER, (u32)eye_was);
    swapped = !swapped;
}
static void director_in(Rs2Regs *r, void *u) { (void)r; (void)u; if (on && eye_was && !swapped) swap_cars(); }
static void director_out(Rs2Regs *r, void *u) { (void)r; (void)u; if (swapped) swap_cars(); }
/* The race display has room for two players. It is only this player's that is drawn: as the
 * first one's, and the others get no labels, of which there can be 24. */
static void display_in(Rs2Regs *r, void *u) {
    (void)u;
    if (!on || !race.me) return;
    if (r->r[RS2_A0] == entry(0)) r->r[RS2_A0] = entry(race.me);
    wr16(rd32(entry(race.me)) + C_NUMBER, 0);
}
static void display_out(Rs2Regs *r, void *u) { (void)r; (void)u; if (on && race.me) wr16(rd32(entry(race.me)) + C_NUMBER, (u32)race.me); }
/* Points, rounds and races won are kept by the car's number, so these are swapped as well while they are drawn. One of the two functions calls itself. */
static int points_depth;
static void swap_points(void) {
    static const struct { u16 at, size; } kept[] = {{R_POINTS, 8}, {R_ROUNDS, 2}, {R_WON, 1}};
    for (size_t i = 0; i < SDL_arraysize(kept); i++) for (u32 k = 0; k < (kept[i].size == 8 ? 4 : kept[i].size); k++) {
        const u32 a = RACE + kept[i].at + k, b = a + (u32)race.me * kept[i].size, v = rd8(a);
        wr8(a, rd8(b)); wr8(b, v);
    }
}
static void points_in(Rs2Regs *r, void *u) { (void)r; (void)u; if (on && race.me && !points_depth++) swap_points(); }
static void points_out(Rs2Regs *r, void *u) { (void)r; (void)u; if (on && race.me && !--points_depth) swap_points(); }
static void new_label(Rs2Regs *r, void *u) {
    (void)u;
    for (int i = 0; on && i < race.n; i++) if (i != race.me && r->r[RS2_A1] == entry(i)) { hooks_skip(); r->r[RS2_V0] = 23; }      /* its place in the list: the last one, always free */
}

static void view_done(Rs2Regs *r, void *u) {             /* the game has set up the view and looked which cars are in it: where do the names go? */
    (void)r; (void)u;
    const Cpu *c = &g_cpu;
    if (!on) return;
    overlay_view();
    float m[9], t[3], f = (float)(c->gc[26] & 0xFFFF), ox = (float)(s32)c->gc[24] / 65536.f, oy = (float)(s32)c->gc[25] / 65536.f;
    for (int i = 0; i < 9; i++) m[i] = (float)(s16)(c->gc[i >> 1] >> (i & 1) * 16) / 4096.f;
    for (int i = 0; i < 3; i++) t[i] = (float)(s32)c->gc[5 + i];
    const float tall = 70 * sqrtf(m[6] * m[6] + m[7] * m[7] + m[8] * m[8]);
    for (int i = 0; i < race.n; i++) {
        const u32 car = rd32(entry(i));
        float q[3], v[3];
        for (u32 k = 0; k < 3; k++) q[k] = (float)(s16)rd16(car + 0x2E + k * 4);
        for (int k = 0; k < 3; k++) v[k] = m[k * 3] * q[0] + m[k * 3 + 1] * q[1] + m[k * 3 + 2] * q[2] + t[k];
        if (i != race.me && v[2] > 200) overlay_mark(i, ox + v[0] * f / v[2], oy + (v[1] - tall) * f / v[2], v[2]);
    }
}

/* ---- hooks: the same race everywhere ------------------------------------------------------------------------
 * The camera bumps into things, so the game moves it together with the cars: what will touch
 * what within a step is kept in a heap, soonest first. When two things happen at the same time,
 * a heap gives them in an order that depends on everything else in it, and so on the camera,
 * which is somewhere else on every computer. A sorted list instead gives the one that was added
 * first. Which record an event gets differs too, so they start out empty. The heap: how many, room for, records, words from 1 on (record << 20 | time), free records and the last one's place. */
enum { RECORD = 100 };
static void push(Rs2Regs *r, void *u) {
    (void)u;
    if (!on && !replay) return;
    const u32 q = r->r[RS2_A0], t = r->r[RS2_A1] & 0xFFFFF, list = rd32(q + 12), free_ = rd32(q + 16);
    u32 n = rd32(q), top = rd32(q + 20), k = n + 1;
    hooks_skip();
    const u32 word = (rd32(free_ + top * 4) & 0xFFF00000) | t;
    for (u32 b = 0; b < RECORD; b += 4) wr32(rd32(q + 8) + (word >> 20) * RECORD + b, 0);      /* the game does not fill in all of it, and would use what the last event left there */
    wr32(q + 20, top - 1);
    for (; k > 1 && (rd32(list + (k - 1) * 4) & 0xFFFFF) > t; k--) wr32(list + k * 4, rd32(list + (k - 1) * 4));
    wr32(list + k * 4, word); wr32(q, n + 1);
    r->r[RS2_V0] = word;
}
static u32 take_out(u32 q, u32 k) {
    const u32 list = rd32(q + 12), n = rd32(q), top = rd32(q + 20) + 1, word = rd32(list + k * 4);
    for (; k < n; k++) wr32(list + k * 4, rd32(list + (k + 1) * 4));
    wr32(q, n - 1);
    wr32(q + 20, top); wr32(rd32(q + 16) + top * 4, word);
    return word;
}
static void pop(Rs2Regs *r, void *u) { (void)u; if (on || replay) { hooks_skip(); r->r[RS2_V0] = take_out(r->r[RS2_A0], 1); } }
static void drop_event(Rs2Regs *r, void *u) { (void)u; if (on || replay) { hooks_skip(); r->r[RS2_V0] = take_out(r->r[RS2_A0], r->r[RS2_A1] & 0xFFFF); } }

/* When the camera has to turn round completely, the game throws a dice for the way there, and it
 * is the race's: whoever's camera does that has other random numbers from then on. So the race
 * gets its number back. Only cameras use this function. */
static u32 dice;
static void turn_in(Rs2Regs *r, void *u) { (void)r; (void)u; dice = rd32(V(SEED_RACE)); }
static void turn_out(Rs2Regs *r, void *u) { (void)r; (void)u; if (on || replay) wr32(V(SEED_RACE), dice); }

/* ---- hooks: the menus ------------------------------------------------------------------------------------------- */
static u8 own_block[BLOCK], own_options[2]; static bool borrowed;      /* a guest's own choices, while the host's are in their place */
static void put_block(const u8 *b, const u8 options[2]) {
    for (size_t i = 0; i < SDL_arraysize(chosen); i++) memcpy(g_ram + PHYS(RACE) + chosen[i].at, b + chosen[i].at, (size_t)(chosen[i].end - chosen[i].at));
    memcpy(g_ram + PHYS(RACE) + R_OPTIONS, options, 2);
}
static bool own_speed;
static void menus_start(Rs2Regs *r, void *u) {           /* at the start, and after every race */
    (void)r; (void)u;
    if (borrowed) { put_block(own_block, own_options); g_ntsc_speed = own_speed; }
    if (was_split) {                                     /* the results, and the next race of a tournament */
        wr8(RACE + R_SPLIT, 1); wr8(RACE + R_FULL, 0);
        winner_screen = n_board > 2 && rd8(RACE + R_MODE) != TOURNAMENT;
    }
    if (winner_screen && !moved) show_second(best_other);
    borrowed = on = was_split = false;
    race.n = race.pending ? race.n : 0; alone = false;
}
/* Who hosts can choose everything: all races, levels and cars. For that the game sees, while it
 * is in the screens for choosing, what its own password for everything would have unlocked.
 * What the player has really won is back in place right after, so nothing else gets to see it:
 * not the screens that hand out what was won, and not a memory card. The league's rule for
 * types of cars is not a lock, and stays. */
enum { PROGRESS = 13 };
static u8 won[PROGRESS]; static bool all_open;
static void progress_in(Rs2Regs *r, void *u) {
    (void)u;
    static const u8 everything[PROGRESS] = {0, 0x20, 25, 19, 0x5A};      /* bits for what is locked, the highest level, and how many tracks there are of each kind */
    const u32 screen = r->r[RS2_A0] & 0xFF;
    if (role != HOST || all_open || screen < 1 || screen > 15) return;
    u8 *p = g_ram + PHYS(RACE) + R_PROGRESS;
    memcpy(won, p, PROGRESS); memcpy(p, everything, PROGRESS);
    all_open = true;
}
static void progress_out(Rs2Regs *r, void *u) { (void)r; (void)u; if (all_open) memcpy(g_ram + PHYS(RACE) + R_PROGRESS, won, PROGRESS); all_open = false; }
/* The screen for choosing a car. A guest waits there and has it for itself. The host gets it
 * the same way: in the games for two it would also ask for the second player's car. */
static bool one_panel;
static void one_panel_in(void) { if ((one_panel = rd32(M(M_SCREEN)) == CAR_SCREEN && rd8(M(M_PLAYERS)) == 2)) { wr8(M(M_PLAYERS), 1); wr8(M(M_READY), 0); wr8(M(M_READY_2), 0); } }
static void one_panel_out(void) { if (one_panel) wr8(M(M_PLAYERS), 2); one_panel = false; }
static void lock_types(int types) { for (u32 i = 0; i < 5 * TEAM_CARS; i++) wr8(M(TEAMS) + i * 2 + 1, !(types >> (rd8(M(TEAMS) + i * 2) - FIRST_MODEL) % 3 & 1)); }
static void show_car(int car) {                          /* moves the car screen to it */
    for (u32 i = 0; i < 5 * TEAM_CARS; i++) if (rd8(M(TEAMS) + i * 2) == (u32)(FIRST_MODEL + car)) {
        wr8(M(CAR_LIST) + L_LINE, i / TEAM_CARS); wr8(M(CAR_LIST) + L_DRAWN, i / TEAM_CARS); wr8(M(CAR_LIST) + L_CAR, i % TEAM_CARS);
    }
}
static u32 waited_frames; static bool told;
static void first_screen(Rs2Regs *r, void *u) { (void)u; if (role == GUEST) { r->r[RS2_V0] = CAR_SCREEN; wr8(M(M_PLAYERS), 1); } }      /* where the menus begin */
static void menu_frame(Rs2Regs *r, void *u) {
    (void)u;
    if (role == HOST) {
        const Player *second = NULL;
        for (int i = MAX_PLAYERS - 1; i > 0; i--) if (player[i].here && player[i].ready) second = &player[i];
        static bool there, shared_there;                 /* decided when the car screen opens: somebody may come or go while it is there */
        const bool now_there = rd32(M(M_SCREEN)) == CAR_SCREEN;
        if (now_there && !there) shared_there = second != NULL;
        there = now_there;
        if (there && shared_there) one_panel_in();
        static int shown;                                /* the car next to the host's */
        if (rd32(M(M_SCREEN)) != BEGIN_SCREEN || rd8(M(M_PLAYERS)) != 2 || !second) shown = -1;
        else if (shown != second->car) {
            shown = second->car;
            wr8(M(M_CAR_2), (u32)shown); wr8(RACE + R_TEAM + 1, (u32)team_of(shown)); wr32(M(M_DRAW_2), 1);
        }
        return;
    }
    if (race.pending) {                                  /* a race was chosen */
        hooks_skip();
        waiting_room = false;
        r->r[RS2_V0] = 0;
        return;
    }
    if (!waiting_room) { waiting_room = true; board_away = told = large = false; waited_frames = 0; held = ~0u; }      /* what is down now has to be let go first */
    static int types = ALL_TYPES;
    if (types != state.types) {                          /* the host is about to start a campaign, or something else again */
        types = state.types; waited_frames = 0;
        const u8 c = (u8)(my_car = fitting(my_car / 3 * 3 + my_type, types));
        if (told) net_send(server, CAR, &c, 1);
    }
    if (welcome && !told) {                              /* the host may not be there yet */
        const u8 c = (u8)my_car;
        net_send(server, READY, g_ram + PHYS(RACE) + R_LAYOUT, LAYOUT); net_send(server, CAR, &c, 1);
        told = true;
    }
    wr32(M(M_SCREEN), CAR_SCREEN); wr8(M(CAR_LIST) + L_BACK, 0xFF);      /* there is no way out but a race */
    if (waited_frames++ < 3) show_car(my_car);
    lock_types(types);
}
static void menu_done(Rs2Regs *r, void *u) {
    (void)u;
    one_panel_out();
    if (role != GUEST || !waiting_room) return;
    r->r[RS2_V0] = 1;
    const int car = (int)rd8(M(M_CAR));
    if (waited_frames < 6 || car == my_car || car >= ONLINE_CARS) return;
    const u8 c = (u8)(my_car = car);
    if (state.types == ALL_TYPES) my_type = car % 3;
    if (told) net_send(server, CAR, &c, 1);
}
static void menu_input(Rs2Regs *r, void *u) {            /* a guest's buttons, just before a screen reacts to them */
    (void)r; (void)u;
    if (role != GUEST) return;
    const u32 b = rd16(M(M_DOWN)), now = b & ~held;      /* b: everything that is down, at every frame until it is let go */
    const bool results = n_board && !board_away, big = large && has_picture;
    held = b;
    if (now & B_SQUARE) large = !large;
    if (big) {                                           /* the screen behind it does nothing */
        if (now & (B_CROSS | B_START | B_TRIANGLE | B_CIRCLE)) large = false;
        wr16(M(M_DOWN), 0);
        return;
    }
    if (now & (B_CROSS | B_START)) board_away = true;
    if (now & B_TRIANGLE) board_away = !board_away;
    wr16(M(M_DOWN), results ? 0 : b & ~(u32)(B_CROSS | B_START | B_TRIANGLE | B_SQUARE | B_CIRCLE));
}
static void before_choice(Rs2Regs *r, void *u) {         /* the game writes down what was chosen: for a guest, the host has done that */
    (void)r; (void)u;
    if (role != GUEST || !race.pending) return;
    hooks_skip();
    memcpy(own_block, g_ram + PHYS(RACE), BLOCK); memcpy(own_options, g_ram + PHYS(RACE) + R_OPTIONS, 2); own_speed = g_ntsc_speed;
    borrowed = true;
    put_block(race.block, race.options);
    g_ntsc_speed = race.ntsc;
}
static void after_choice(Rs2Regs *r, void *u) {          /* the host has chosen a race */
    (void)r; (void)u;
    if (role != HOST) return;
    static u32 races;
    int who[CARS] = {0}, n = 1;
    race.n = 0;
    handle();
    for (int here = 1; here < wait_for_players && !g_quit; call(M(0x801A90CC), 0, 0)) { here = 1; for (int i = 1; i < MAX_PLAYERS; i++) here += player[i].here && player[i].ready; }
    for (int i = 1; i < MAX_PLAYERS; i++) { player[i].slot = 0; if (player[i].here && player[i].ready && n < CARS) who[n++] = i; }
    if (n == 1 || rd8(RACE + R_KIND)) return;            /* nobody else, or the game shows a race by itself */
    if (rd8(RACE + R_MODE) == TIME_ATTACK || (!rd8(RACE + R_SPLIT) && rd8(RACE + R_CARS) < 2)) {      /* no other cars, but ghosts */
        char t[120];
        snprintf(t, sizeof t, "%s is driving alone. You are in the next race", my_name);
        to_all(NEWS, t, strlen(t), 0);
        say("This one is for you alone: the others wait");
        alone = true;
        return;
    }
    if (rd8(RACE + R_SPLIT)) {                           /* a game for two on one screen: everybody gets a whole one, and there are only players */
        was_split = true;
        wr8(RACE + R_SPLIT, 0); wr8(RACE + R_FULL, 1); wr8(RACE + R_CARS, (u32)n);
        for (int s = 0; s < CARS; s++) wr8(RACE + R_PLACE + (u32)s, (u32)s);
    }
    const int types = types_for(rd8(RACE + R_MODE), rd8(RACE + R_LEVEL));
    float worst = 0, second = 0;                         /* the way from one player to another goes through the host */
    u8 m[12 + BLOCK + CARS * (ONLINE_NAME + 1 + LAYOUT)] = {0}, *d = m + 12;
    if (rd8(RACE + R_CARS) < (u32)n) wr8(RACE + R_CARS, (u32)n);
    u8 place[CARS]; int k = 0;
    for (u32 i = 0; i < CARS && k < n; i++) for (int s = 0; s < CARS; s++) if (rd8(RACE + R_PLACE + (u32)s) == i && s < n) place[k++] = (u8)i;      /* the players' places at the start, in order */
    for (int s = 0; s < n; s++) {
        const Player *p = &player[who[s]];
        player[who[s]].slot = s; player[who[s]].seen = 0;
        wr8(RACE + R_DRIVER + (u32)s, 0);                /* a controller at the first port */
        if (s) wr8(RACE + R_MODEL + (u32)s, (u32)(FIRST_MODEL + fitting(p->car, types)));
        if (k == n) wr8(RACE + R_PLACE + (u32)s, place[((u32)s + races) % (u32)n]);      /* everybody gets to start first */
        strcpy(race.name[s], p->name); memcpy(race.layout[s], p->layout, LAYOUT);
        if (s && p->trip / 2 > worst) { second = worst; worst = p->trip / 2; } else if (s && p->trip / 2 > second) second = p->trip / 2;
    }
    memcpy(race.layout[0], g_ram + PHYS(RACE) + R_LAYOUT, LAYOUT);
    races++;
    const float tick = tick_ms();
    float gap = 0;                                       /* the longest way to somebody, in one of the gaps of their connection */
    for (int s = 1; s < n; s++) { const Player *p = &player[who[s]]; if (p->timed) gap = SDL_max(gap, peak_of(p) - p->trip / 2); printf("online: %s is %.0f ms away, at times %d ms%s\n", p->name, (double)p->trip, peak_of(p), p->quick ? "" : ", only by TCP"); }
    race.n = n; race.me = 0; race.run = run; race.ntsc = g_ntsc_speed; race.seed = mix((u32)now_ns()) ^ (u32)(now_ns() >> 32);
    race.least = fixed_delay ? fixed_delay : SDL_clamp(1 + (int)((worst + second + 12) / tick), 1, 12);
    race.delay = race.first = fixed_delay ? fixed_delay : SDL_max(race.least, SDL_min(1 + (int)((gap + 12) / tick), (int)MOST_DELAY));
    memset(left, 0, sizeof left); memset(inputs, 0, sizeof inputs);
    memcpy(race.block, g_ram + PHYS(RACE), BLOCK); memcpy(race.options, g_ram + PHYS(RACE) + R_OPTIONS, 2);
    p16(m, run); m[2] = (u8)n; m[4] = (u8)race.delay; m[5] = race.ntsc; p32(m + 6, race.seed); memcpy(m + 10, race.options, 2);
    memcpy(d, race.block, BLOCK); d += BLOCK;
    for (int i = 0; i < CARS; i++, d += ONLINE_NAME + 1 + LAYOUT) { memcpy(d, race.name[i], ONLINE_NAME + 1); memcpy(d + ONLINE_NAME + 1, race.layout[i], LAYOUT); }
    for (int s = 1; s < n; s++) { m[3] = (u8)s; net_send(player[who[s]].link, START, m, sizeof m); }
}

/* ---- start ------------------------------------------------------------------------------------------------------- */
const char *online_address(void) { return net_own_address(); }
bool online_init(void) {
    if (role == ALONE) return true;
    if (port < 1 || port > 65535) { fprintf(stderr, "--port must be a number from 1 to 65535\n"); return false; }
    if (role == HOST) {
        if (!net_listen(port)) { fprintf(stderr, "Cannot host a game: %s\n", net_error()); return false; }
        player[0].here = true; player[0].car = my_car; strcpy(player[0].name, my_name);
        send_names();
        printf("online: hosting on port %d, this computer is %s\n", port, online_address());
    } else {
        begun = now_ns();
        if (!join()) { fprintf(stderr, "Cannot join: %s\n", net_error()); return false; }
    }
    static const struct { u32 at; Rs2Hook before, after; } hook[] = {
        {0x80039F34, before_setup, NULL}, {0x80069E30, NULL, pads_found}, {0x800979F8, before_step, after_step}, {0x8003BE68, before_pause_step, NULL}, {0x800275D0, before_put_back, NULL}, {0x800792D0, pursuit, NULL}, {0x8007945C, before_out, NULL},
        {0x8006C138, any_button, NULL}, {0x8006A998, before_control, after_control},
        {0x80044EDC, seen_car_in, NULL}, {0x80041BD0, director_in, director_out}, {0x800953B8, display_in, display_out}, {0x800906A8, display_in, display_out}, {0x80095D10, new_label, NULL}, {0x80091E10, points_in, points_out}, {0x80091CA0, points_in, points_out}, {0x80043F5C, seen_car_in, NULL}, {0x8005573C, seen_car_in, NULL}, {0x80044DB4, NULL, seen_car_out}, {0x80053D2C, NULL, view_done},
        {0x80045520, turn_in, turn_out}, {0x80047B74, push, NULL}, {0x80047854, pop, NULL}, {0x80047954, drop_event, NULL}};
    for (int b = 0; b < 2; b++) {
        const RecompImage *im = image_find(b ? "game_b" : "game_a");
        builds[b] = (Build){im, mods_address(im, ENTRY) - ENTRY};
        for (size_t i = 0; i < SDL_arraysize(hook); i++) hooks_add(builds[b].im, mods_address(builds[b].im, hook[i].at), hook[i].before, hook[i].after, NULL, &builds[b]);
    }
    const RecompImage *front = image_find("front");
    hooks_add(front, M(0x801A42EC), menus_start, NULL, NULL, NULL);
    hooks_add(front, M(0x80183D80), NULL, first_screen, NULL, NULL);
    hooks_add(front, M(0x801A4B10), menu_frame, menu_done, NULL, NULL);
    hooks_add(front, M(0x80191578), menu_input, NULL, NULL, NULL);
    hooks_add(front, M(0x80191578), progress_in, progress_out, NULL, NULL);
    hooks_add(front, M(0x8018B00C), progress_in, progress_out, NULL, NULL);
    hooks_add(front, M(0x80186D84), before_choice, after_choice, NULL, NULL);
    return true;
}
int online_car(void) { return role == GUEST ? my_car / 3 * 3 + my_type : -1; }
const char *online_failed(void) { return *lost_why ? lost_why : NULL; }
void online_report(void) {
    if (role == ALONE) return;
    if (on) race_report();
    printf("online: %u steps, waited %u times, %.1f ms at most, %.0f ms in all; ahead of the host by %.1f ms\n", step, stats.waits, (double)stats.worst / 1e6, (double)stats.waited / 1e6, (double)(off - host_off) / 2);
    if (steps_log) fclose(steps_log);
}
