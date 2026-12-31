/* Races with players on other computers. How it works: the top of online.c. */
#pragma once
#include "recomp.h"
#define ONLINE_PORT_ 25022
enum { ONLINE_PORT = ONLINE_PORT_, ONLINE_NAME = 16, ONLINE_CARS = 60 };     /* usual port; longest name; cars to choose from */
bool online_option(const char *key, const char *value);     /* a command line option; false: not one of these */
bool online_wanted(void);                                   /* --host or --join was given */
bool online_init(void);                                     /* before the game starts; false: it said why not */
void online_vblank(void);                                   /* at every video frame, before the controllers are read */
void online_poll(void);                                     /* as often as possible */
bool online_hurry(void);                                    /* the way to the waiting room: no need to show it at its normal speed */
u64  online_trim(u64 period);                               /* the length of a video frame, changed a little to stay level with the host */
void online_sleep(u64 ns);                                  /* waits, and passes on what arrives meanwhile */
void online_report(void);
void online_list(bool show);                                /* the list of players, while a key is held */
int  online_car(void);                                      /* the car this player has chosen as a guest, or -1 */
const char *online_failed(void);                            /* why there is no connection to the host any more; NULL if all is well */
const char *online_address(void);                           /* of this computer in its own network, "" if there is none */
