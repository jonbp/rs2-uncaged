/* Stands in for generated/images.h in a check-only build. See RS2_CHECK_ONLY in CMakeLists.txt. */
#pragma once
#include "recomp.h"
extern const RecompImage image_loader, image_front, image_game_a, image_game_b;
#define RECOMP_IMAGES &image_loader, &image_front, &image_game_a, &image_game_b
