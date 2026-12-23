#pragma once

#include "image.hpp"
#include <cstdint>

void draw_image(uint32_t *pixels, int screen_w, int screen_h,
                const struct image &img);
