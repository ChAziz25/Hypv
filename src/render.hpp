#pragma once

#include "image.hpp"

bool render_init();
void render_draw(int screen_w, int screen_h, const struct image &img);
bool render_snapshot_begin(int width, int height);
unsigned int render_snapshot_target_fbo();
void render_snapshot_end(int width, int height, bool blend_existing,
                         float existing_alpha);
void render_draw_snapshot(int screen_w, int screen_h, float alpha);
void render_snapshot_release();
void render_cleanup();
