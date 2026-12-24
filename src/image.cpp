#include "image.hpp"

#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <jpeglib.h>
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

struct jpeg_error_ctx {
  struct jpeg_error_mgr pub;
  jmp_buf jump;
};

static void jpeg_error_exit(j_common_ptr cinfo) {
  struct jpeg_error_ctx *err =
      reinterpret_cast<struct jpeg_error_ctx *>(cinfo->err);
  char msg[JMSG_LENGTH_MAX];
  (*cinfo->err->format_message)(cinfo, msg);
  std::cerr << "JPEG: " << msg << "\n";
  longjmp(err->jump, 1);
}

bool load_jpeg(const char *path, struct image *img) {
  FILE *file = std::fopen(path, "rb");
  if (!file) {
    perror("fopen");
    return false;
  }

  struct jpeg_decompress_struct cinfo;
  struct jpeg_error_ctx err;
  cinfo.err = jpeg_std_error(&err.pub);
  err.pub.error_exit = jpeg_error_exit;
  uint8_t *row = nullptr;
  bool created = false;

  if (setjmp(err.jump)) {
    std::free(row);
    if (created) {
      jpeg_destroy_decompress(&cinfo);
    }
    std::fclose(file);
    return false;
  }

  jpeg_create_decompress(&cinfo);
  created = true;
  jpeg_stdio_src(&cinfo, file);
  jpeg_read_header(&cinfo, TRUE);
  cinfo.out_color_space = JCS_RGB;
  jpeg_start_decompress(&cinfo);

  img->width = static_cast<int>(cinfo.output_width);
  img->height = static_cast<int>(cinfo.output_height);
  img->rgba.resize(static_cast<size_t>(img->width) * img->height * 4);

  size_t row_size = static_cast<size_t>(cinfo.output_width) * 3;
  row = static_cast<uint8_t *>(std::malloc(row_size));

  while (cinfo.output_scanline < cinfo.output_height) {
    uint8_t *row_ptr = row;
    jpeg_read_scanlines(&cinfo, &row_ptr, 1);
    size_t y = cinfo.output_scanline - 1;
    uint8_t *dst = &img->rgba[y * img->width * 4];

    for (int x = 0; x < img->width; x++) {
      dst[x * 4 + 0] = row[x * 3 + 0];
      dst[x * 4 + 1] = row[x * 3 + 1];
      dst[x * 4 + 2] = row[x * 3 + 2];
      dst[x * 4 + 3] = 255;
    }
  }

  jpeg_finish_decompress(&cinfo);
  jpeg_destroy_decompress(&cinfo);
  std::free(row);
  std::fclose(file);
  return true;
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
  if (ends_with_ci(path, ".jpg") || ends_with_ci(path, ".jpeg")) {
    return load_jpeg(path, img);
  }

  std::cerr << "Unsupported image extension: " << path << "\n";
  return false;
}
