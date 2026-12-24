#pragma once

#include <cstdint>
#include <vector>

struct image {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
};

bool load_png(const char *path, struct image *img);
bool load_jpeg(const char *path, struct image *img);
bool load_image(const char *path, struct image *img);
