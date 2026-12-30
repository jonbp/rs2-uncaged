/* The four parts of the game, with no code in them. */
#include "images.h"

static const u32 none[1];
const RecompImage image_loader = {.name = "loader", .image_entries = none};
const RecompImage image_front = {.name = "front", .image_entries = none};
const RecompImage image_game_a = {.name = "game_a", .image_entries = none};
const RecompImage image_game_b = {.name = "game_b", .image_entries = none};
