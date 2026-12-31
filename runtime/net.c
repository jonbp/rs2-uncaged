#include "net.h"
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET Sock;
#define NO_SOCK INVALID_SOCKET
#define close_sock closesocket
#define poll_socks WSAPoll
static int last_error(void) { return WSAGetLastError(); }
static bool later(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int Sock;
#define NO_SOCK (-1)
#define close_sock close
#define poll_socks poll
static int last_error(void) { return errno; }
static bool later(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == EINPROGRESS || e == EINTR; }
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* A message is its length (2 bytes, low first), its type (1 byte) and its data. */
enum { HEAD = 3, IN_SIZE = 4 * (NET_MAX + HEAD), OUT_LIMIT = 1 << 20 };
typedef struct {
    int state; Sock s;
    struct addrinfo *found, *trying;                     /* a name can have several addresses */
    u8 in[IN_SIZE]; size_t in_n, taken;                  /* taken: bytes of the message that net_next gave out last */
    u8 *out; size_t out_n, out_cap;
    enum { NO_QUICK, KEY_KNOWN, QUICK } quick; bool own_q;      /* KEY_KNOWN: the host does not know yet where to send them */
    u8 key[NET_KEY]; Sock q; struct sockaddr_storage to; socklen_t to_n;      /* own_q: a guest's own socket, otherwise q is one of quick_doors */
} Link;
static Link links[NET_LINKS];
static Sock doors[2] = {NO_SOCK, NO_SOCK}, quick_doors[2] = {NO_SOCK, NO_SOCK};      /* listening: IPv6 and IPv4 */
static char error[256];
const char *net_error(void) { return error; }

static bool start(void) {
#ifdef _WIN32
    static bool done; WSADATA d;
    if (!done && WSAStartup(MAKEWORD(2, 2), &d)) { snprintf(error, sizeof error, "Windows has no network"); return false; }
    done = true;
#endif
    return true;
}
static void set_up(Sock s, bool tcp) {                    /* never wait; send small messages at once */
    int on = 1;
#ifdef _WIN32
    u_long yes = 1;
    ioctlsocket(s, FIONBIO, &yes);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
    fcntl(s, F_SETFD, FD_CLOEXEC);
#endif
#ifdef SO_NOSIGPIPE
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    if (tcp) setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const void *)&on, sizeof on);
}
static void drop(Link *l) {
    if (l->s != NO_SOCK) close_sock(l->s);
    l->s = NO_SOCK; l->state = NET_CLOSED;
    if (l->own_q) close_sock(l->q);
    l->own_q = false; l->quick = NO_QUICK;
    if (l->found) freeaddrinfo(l->found);
    l->found = l->trying = NULL;
}
static int free_link(void) {
    for (int i = 0; i < NET_LINKS; i++) if (links[i].state == NET_NONE) return i;
    return -1;
}

bool net_listen(int port) {
    char p[16]; int e = 0; bool ok = false;
    if (!start()) return false;
    snprintf(p, sizeof p, "%d", port);
    for (int k = 0; k < 4; k++) {
        const int i = k & 1; const bool tcp = k < 2;
        if (!tcp && doors[i] == NO_SOCK) continue;
        struct addrinfo want = {.ai_flags = AI_PASSIVE, .ai_family = i ? AF_INET : AF_INET6, .ai_socktype = tcp ? SOCK_STREAM : SOCK_DGRAM}, *a = NULL;
        if (getaddrinfo(NULL, p, &want, &a) || !a) continue;
        int on = 1;
        Sock s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s != NO_SOCK) {
            if (!i) setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const void *)&on, sizeof on);
#ifdef _WIN32
            setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const void *)&on, sizeof on);
#else
            if (tcp) setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);      /* right after an earlier game ended */
#endif
            set_up(s, tcp);
            if (bind(s, a->ai_addr, (socklen_t)a->ai_addrlen) || (tcp && listen(s, 8))) { if (tcp) e = last_error(); close_sock(s); }
            else if (tcp) { doors[i] = s; ok = true; }
            else quick_doors[i] = s;                     /* without it everything goes by TCP */
        }
        freeaddrinfo(a);
    }
    if (!ok) snprintf(error, sizeof error, "port %d cannot be used (error %d). Is another game being hosted on this computer?", port, e);
    return ok;
}
int net_accept(void) {
    for (int i = 0; i < 2; i++) {
        if (doors[i] == NO_SOCK) continue;
        Sock s = accept(doors[i], NULL, NULL);
        if (s == NO_SOCK) continue;
        int k = free_link();
        if (k < 0) { close_sock(s); continue; }
        set_up(s, true);
        links[k].s = s; links[k].state = NET_OPEN; links[k].in_n = links[k].taken = links[k].out_n = 0;
        return k;
    }
    return -1;
}
static void try_next(Link *l) {                           /* the next address of the name */
    for (; l->trying; l->trying = l->trying->ai_next) {
        const struct addrinfo *a = l->trying;
        if (l->s != NO_SOCK) close_sock(l->s);
        l->s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (l->s == NO_SOCK) continue;
        set_up(l->s, true);
        if (!connect(l->s, a->ai_addr, (socklen_t)a->ai_addrlen) || later(last_error())) return;
    }
    snprintf(error, sizeof error, "nobody is hosting a game there");
    drop(l);
}
int net_connect(const char *address, int port) {
    char host[256], p[16]; const char *at = address, *colon = strrchr(address, ':');
    int k = free_link();
    if (k < 0 || !start()) return -1;
    snprintf(p, sizeof p, "%d", port);
    size_t n = strlen(address);
    if (*at == '[') {                                    /* [IPv6 address]:port */
        const char *end = strchr(++at, ']');
        n = end ? (size_t)(end - at) : strlen(at);
        if (end && end[1] == ':') snprintf(p, sizeof p, "%s", end + 2);
    } else if (colon && strchr(address, ':') == colon) { n = (size_t)(colon - address); snprintf(p, sizeof p, "%s", colon + 1); }
    snprintf(host, sizeof host, "%.*s", (int)(n < sizeof host ? n : sizeof host - 1), at);
    struct addrinfo want = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *a = NULL;
    if (!*host || getaddrinfo(host, p, &want, &a) || !a) { snprintf(error, sizeof error, "there is no computer with the address %s", address); return -1; }
    Link *l = &links[k];
    l->state = NET_CONNECTING; l->s = NO_SOCK; l->found = l->trying = a; l->in_n = l->taken = l->out_n = 0;
    try_next(l);
    return k;
}
static void flush(Link *l) {
    size_t at = 0;
    while (at < l->out_n) {
        long k = (long)send(l->s, (const char *)l->out + at, l->out_n - at, MSG_NOSIGNAL);
        if (k <= 0) { if (!later(last_error())) { snprintf(error, sizeof error, "the connection was lost"); drop(l); } break; }
        at += (size_t)k;
    }
    memmove(l->out, l->out + at, l->out_n - at);
    l->out_n -= at;
}
static void receive(Link *l) {
    if (l->taken) { memmove(l->in, l->in + l->taken, l->in_n - l->taken); l->in_n -= l->taken; l->taken = 0; }
    while (l->state == NET_OPEN && l->in_n < IN_SIZE) {
        long k = (long)recv(l->s, (char *)l->in + l->in_n, IN_SIZE - l->in_n, 0);
        if (k > 0) { l->in_n += (size_t)k; continue; }
        if (k == 0 || !later(last_error())) { snprintf(error, sizeof error, "the connection was lost"); drop(l); }
        return;
    }
}
void net_poll(void) {
    for (int i = 0; i < NET_LINKS; i++) {
        Link *l = &links[i];
        if (l->state == NET_CONNECTING) {
            struct pollfd f = {.fd = l->s, .events = POLLOUT};
            if (poll_socks(&f, 1, 0) <= 0) continue;
            int e = 0; socklen_t n = sizeof e;
            getsockopt(l->s, SOL_SOCKET, SO_ERROR, (void *)&e, &n);
            if (e || f.revents & (POLLERR | POLLHUP | POLLNVAL)) { l->trying = l->trying->ai_next; try_next(l); continue; }
            l->state = NET_OPEN;
            freeaddrinfo(l->found); l->found = l->trying = NULL;
        }
        if (l->state != NET_OPEN) continue;
        receive(l);
        if (l->state == NET_OPEN && l->out_n) flush(l);
    }
}
int net_state(int k) { return k < 0 ? NET_NONE : links[k].state; }
void net_send(int k, u8 type, const void *data, size_t n) {
    if (k < 0 || n > NET_MAX) return;
    Link *l = &links[k];
    if (l->state != NET_OPEN && l->state != NET_CONNECTING) return;
    if (l->out_n + n + HEAD > l->out_cap) {
        size_t cap = (l->out_n + n + HEAD) * 2; u8 *p = cap > OUT_LIMIT ? NULL : realloc(l->out, cap);
        if (!p) { snprintf(error, sizeof error, "the other computer does not answer"); drop(l); return; }
        l->out = p; l->out_cap = cap;
    }
    u8 *o = l->out + l->out_n;
    o[0] = (u8)n; o[1] = (u8)(n >> 8); o[2] = type;
    if (n) memcpy(o + HEAD, data, n);
    l->out_n += n + HEAD;
    if (l->state == NET_OPEN) flush(l);
}
const u8 *net_next(int k, u8 *type, size_t *n) {
    if (k < 0) return NULL;
    Link *l = &links[k];
    if (l->taken) { memmove(l->in, l->in + l->taken, l->in_n - l->taken); l->in_n -= l->taken; l->taken = 0; }
    if (l->in_n < HEAD) return NULL;
    size_t len = l->in[0] | (size_t)l->in[1] << 8;
    if (len > NET_MAX) { snprintf(error, sizeof error, "the other computer sent something else than this game does"); drop(l); l->in_n = 0; return NULL; }
    if (l->in_n < len + HEAD) return NULL;
    l->taken = len + HEAD;
    *type = l->in[2]; *n = len;
    return l->in + HEAD;
}
void net_close(int k) {
    if (k < 0 || links[k].state == NET_NONE) return;
    Link *l = &links[k];
    if (l->state == NET_OPEN && l->out_n) flush(l);
    drop(l);
    l->state = NET_NONE; l->in_n = l->taken = l->out_n = 0;
}
/* A quick message is the key of its link and its data. */
void net_quick_open(int k, const u8 key[NET_KEY]) {
    if (k < 0 || links[k].state != NET_OPEN || links[k].quick) return;
    Link *l = &links[k];
    memcpy(l->key, key, NET_KEY); l->quick = KEY_KNOWN;
    if (doors[0] != NO_SOCK || doors[1] != NO_SOCK) return;      /* the host answers to where the guest's come from, since routers change that */
    l->to_n = sizeof l->to;
    if (getpeername(l->s, (struct sockaddr *)&l->to, &l->to_n)) return;
    l->q = socket(l->to.ss_family, SOCK_DGRAM, 0);
    if (l->q == NO_SOCK) return;
    set_up(l->q, false);
    if (connect(l->q, (struct sockaddr *)&l->to, l->to_n)) { close_sock(l->q); return; }
    l->own_q = true; l->quick = QUICK;
}
void net_quick_send(int k, const void *data, size_t n) {
    u8 b[NET_KEY + NET_QUICK];
    if (k < 0 || n > NET_QUICK || links[k].quick != QUICK) return;
    const Link *l = &links[k];
    memcpy(b, l->key, NET_KEY); memcpy(b + NET_KEY, data, n); n += NET_KEY;
    if (l->own_q) (void)!send(l->q, (const char *)b, n, MSG_NOSIGNAL);
    else (void)!sendto(l->q, (const char *)b, n, MSG_NOSIGNAL, (const struct sockaddr *)&l->to, l->to_n);
}
const u8 *net_quick_next(int *k, size_t *n) {
    static u8 b[NET_KEY + NET_QUICK];
    for (int i = -2; i < NET_LINKS; i++) {
        const Sock s = i < 0 ? quick_doors[i + 2] : links[i].own_q ? links[i].q : NO_SOCK;
        for (int most = 100; s != NO_SOCK && most--;) {  /* strangers can send as many as they like */
            struct sockaddr_storage from; socklen_t from_n = sizeof from;
            const long got = (long)recvfrom(s, (char *)b, sizeof b, 0, (struct sockaddr *)&from, &from_n);
            if (got < 0) break;
            if (got < NET_KEY) continue;
            for (int j = i < 0 ? 0 : i; j < (i < 0 ? NET_LINKS : i + 1); j++) {
                Link *l = &links[j];
                if (l->state != NET_OPEN || !l->quick || memcmp(b, l->key, NET_KEY)) continue;
                if (i < 0) { l->q = s; l->to = from; l->to_n = from_n; l->quick = QUICK; }
                *k = j; *n = (size_t)got - NET_KEY;
                return b + NET_KEY;
            }
        }
    }
    return NULL;
}
void net_wait(int ms) {
    struct pollfd f[2 * NET_LINKS + 4]; unsigned n = 0;
    for (int i = 0; i < 2; i++) { if (doors[i] != NO_SOCK) f[n++] = (struct pollfd){.fd = doors[i], .events = POLLIN}; if (quick_doors[i] != NO_SOCK) f[n++] = (struct pollfd){.fd = quick_doors[i], .events = POLLIN}; }
    for (int i = 0; i < NET_LINKS; i++) if (links[i].own_q) f[n++] = (struct pollfd){.fd = links[i].q, .events = POLLIN};
    for (int i = 0; i < NET_LINKS; i++) if (links[i].state == NET_OPEN || links[i].state == NET_CONNECTING) f[n++] = (struct pollfd){.fd = links[i].s, .events = links[i].state == NET_OPEN ? POLLIN : POLLOUT};
    if (n) poll_socks(f, n, ms);
#ifdef _WIN32
    else Sleep((DWORD)ms);
#else
    else poll(NULL, 0, ms);
#endif
}
/* The address this computer would use to reach the internet. Choosing where a datagram would go sends nothing. */
const char *net_own_address(void) {
    static char out[64]; static bool done;
    if (done || !start()) return out;
    done = true;
    struct sockaddr_in far_ = {.sin_family = AF_INET, .sin_port = htons(9)}, own; socklen_t n = sizeof own;
    far_.sin_addr.s_addr = htonl(0xC0000201);            /* 192.0.2.1: set aside for examples, nobody has it */
    Sock s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == NO_SOCK) return out;
    if (!connect(s, (struct sockaddr *)&far_, sizeof far_) && !getsockname(s, (struct sockaddr *)&own, &n)) {
        const u32 a = ntohl(own.sin_addr.s_addr);
        if (a && a >> 24 != 127) snprintf(out, sizeof out, "%u.%u.%u.%u", a >> 24, a >> 16 & 255, a >> 8 & 255, a & 255);
    }
    close_sock(s);
    return out;
}
