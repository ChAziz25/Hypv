#include "image.hpp"

#include <cstring>
#include <iostream>
#include <png.h>
#include <string>

bool load_png(const char *path, struct image *img) {
  png_image png = {};
  png.version = PNG_IMAGE_VERSION;

  if (!png_image_begin_read_from_file(&png, path)) {
    std::cerr << "PNG: " << png.message << "\n";
    return false;
  }

  png.format = PNG_FORMAT_RGBA;
  img->width = static_cast<int>(png.width);
  img->height = static_cast<int>(png.height);
  img->rgba.resize(PNG_IMAGE_SIZE(png));

  bool ok = png_image_finish_read(&png, nullptr, img->rgba.data(), 0, nullptr);
  if (!ok) {
    std::cerr << "PNG: " << png.message << "\n";
  }
  png_image_free(&png);
  return ok;
}

static bool ends_with_ci(const std::string &path, const char *ext) {
  size_t n = std::strlen(ext);
  if (path.size() < n) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    char a = path[path.size() - n + i];
    char b = ext[i];
    if (a >= 'A' && a <= 'Z')
      a = static_cast<char>(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z')
      b = static_cast<char>(b - 'A' + 'a');
    if (a != b) {
      return false;
    }
  }
  return true;
}

bool load_image(const char *path, struct image *img) {
  if (ends_with_ci(path, ".png")) {
    return load_png(path, img);
  }

  std::cerr << "Unsupported image extension: " << path << "\n";
  return false;
}
