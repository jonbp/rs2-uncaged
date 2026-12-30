/* Pictures for the launcher, taken from the player's own disc. */
#pragma once
#include <SDL3/SDL.h>
/* The loading screens all have a photo in a ring and the logo across it. In units
 * of the ring's radius, from its centre: */
#define ART_LOGO_X -0.840f
#define ART_LOGO_Y -0.063f
#define ART_LOGO_W 1.668f
#define ART_LOGO_H 0.339f
bool art_open(const char *cue, char *why, size_t n);                        /* false: why this disc cannot be used */
bool art_ready(void);
SDL_FColor art_colour(int entry);                                           /* background of loading screen 5-18 */
SDL_Texture *art_photo(SDL_Renderer *r, int entry, int diameter, float dot, bool behind_logo);     /* the photo as a disc of printed dots */
SDL_Texture *art_logo(SDL_Renderer *r, int width);                          /* the whole of ART_LOGO_W x ART_LOGO_H */
