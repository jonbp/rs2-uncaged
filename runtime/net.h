/* Messages between computers, over TCP. Nothing here waits, except net_wait and looking up
 * an address: call net_poll() often. What arrives comes from strangers, so check it. */
#pragma once
#include "recomp.h"
enum { NET_LINKS = 8, NET_MAX = 8192 };                /* connections at a time; longest message */
enum { NET_NONE, NET_CONNECTING, NET_OPEN, NET_CLOSED };
bool net_listen(int port);
int  net_connect(const char *address, int port);       /* a link, or -1; "name", "name:port" or "[1:2::3]:port" */
int  net_accept(void);                                 /* a link with somebody new, or -1 */
void net_poll(void);
int  net_state(int link);                              /* NET_CLOSED: messages that arrived before can still be read */
void net_send(int link, u8 type, const void *data, size_t n);
const u8 *net_next(int link, u8 *type, size_t *n);     /* the next message, or NULL; good until the next net_next or net_poll */
void net_close(int link);                              /* the link is free again. What was sent still goes out, if it can */
void net_wait(int ms);                                 /* until something arrives, at most this long */
const char *net_error(void);
const char *net_own_address(void);                     /* in the local network, "" if there is none */
