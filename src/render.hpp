#pragma once

#include "image.hpp"
#include <cstdint>

bool render_init();
void render_draw(int screen_w, int screen_h, const struct image &img);
void render_cleanup();
