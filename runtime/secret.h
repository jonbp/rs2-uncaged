/* For the password of a hosted game: it never travels itself. The host sends a random number, and
 * whoever wants to join sends back a proof, worked out from that number and the password. */
#pragma once
#include "recomp.h"
enum { SECRET_NUMBER = 16, SECRET_PROOF = 32 };
bool secret_random(void *to, size_t n);                /* numbers that nobody can guess; false: this computer has none */
/* HMAC-SHA-256 of a text with a password. */
void secret_proof(u8 out[SECRET_PROOF], const char *password, const void *text, size_t n);
bool secret_same(const u8 *a, const u8 *b, size_t n);  /* takes the same time wherever they differ */
