/* Looks for a newer version on the project's Releases page. */
#pragma once
#include <SDL3/SDL.h>
#define RELEASES_PAGE "https://github.com/jonbp/rs2-uncaged/releases/latest"
bool update_possible(void);                            /* false: this program does not know its own version */
bool update_start(void);                               /* asks in the background. false: that is not possible */
bool update_done(void);                                /* after update_start: call until it returns true */
const char *update_mine(void);                         /* this program's version, or in a build of one's own "1.2.1+12": 12 commits after it; "" if unknown */
const char *update_version(void);                      /* the newer version, such as "1.2.0"; "" if there is none */
