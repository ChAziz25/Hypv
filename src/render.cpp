#include "render.hpp"

void draw_image(uint32_t *pixels, int screen_w, int screen_h,
                const struct image &img) {
  for (size_t i = 0; i < static_cast<size_t>(screen_w) * screen_h; i++) {
    pixels[i] = 0x00131313;
  }

  if (img.width <= 0 || img.height <= 0 || screen_w <= 0 || screen_h <= 0) {
    return;
  }

  int draw_w, draw_h;
  if (static_cast<long long>(screen_w) * img.height <=
      static_cast<long long>(img.width) * screen_h) {
    // Image is wider than (or same aspect as) the screen: width limits.
    draw_w = screen_w;
    draw_h = static_cast<int>(static_cast<long long>(screen_w) * img.height /
                              img.width);
  } else {
    // Image is taller/narrower: height limits.
    draw_h = screen_h;
    draw_w = static_cast<int>(static_cast<long long>(screen_h) * img.width /
                              img.height);
  }

  if (draw_w <= 0 || draw_h <= 0) {
    return;
  }

  int off_x = (screen_w - draw_w) / 2;
  int off_y = (screen_h - draw_h) / 2;

  for (int y = 0; y < draw_h; y++) {
    int src_y =
        static_cast<int>(static_cast<long long>(y) * img.height / draw_h);
    for (int x = 0; x < draw_w; x++) {
      int src_x =
          static_cast<int>(static_cast<long long>(x) * img.width / draw_w);
      const uint8_t *p =
          &img.rgba[(static_cast<size_t>(src_y) * img.width + src_x) * 4];

      // Screen buffer is XRGB8888 = 0x00RRGGBB; alpha is ignored for now.
      uint32_t color = (static_cast<uint32_t>(p[0]) << 16) |
                       (static_cast<uint32_t>(p[1]) << 8) |
                       static_cast<uint32_t>(p[2]);
      pixels[static_cast<size_t>(off_y + y) * screen_w + (off_x + x)] = color;
    }
  }
}
