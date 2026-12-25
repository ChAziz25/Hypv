#pragma once

#include <string>

struct saved_media {
  std::string path;
  bool audio = false;
};

bool media_state_load(struct saved_media *media);
bool media_state_save(const char *path, bool audio);
