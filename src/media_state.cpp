#include "media_state.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <json-c/json.h>
#include <string>
#include <unistd.h>

static std::string media_state_path() {
  const char *xdg_state = std::getenv("XDG_STATE_HOME");
  if (xdg_state && xdg_state[0]) {
    return std::string(xdg_state) +
           "/hypv/last-media.json";
  }

  const char *home = std::getenv("HOME");
  if (home && home[0]) {
    return std::string(home) +
           "/.local/state/hypv/last-media.json";
  }
  return {};
}

bool media_state_load(struct saved_media *media) {
  media->path.clear();
  media->audio = false;

  std::string path = media_state_path();
  if (path.empty() || access(path.c_str(), F_OK) != 0) {
    return false;
  }

  json_object *root = json_object_from_file(path.c_str());
  if (!root || !json_object_is_type(root, json_type_object)) {
    if (root) {
      json_object_put(root);
    }
    std::cerr << "Failed to parse saved media state: " << path << "\n";
    return false;
  }

  json_object *path_value = nullptr;
  if (!json_object_object_get_ex(root, "path", &path_value) ||
      !json_object_is_type(path_value, json_type_string)) {
    json_object_put(root);
    return false;
  }

  const char *saved_path = json_object_get_string(path_value);
  if (!saved_path || !saved_path[0]) {
    json_object_put(root);
    return false;
  }
  media->path = saved_path;

  json_object *audio_value = nullptr;
  if (json_object_object_get_ex(root, "audio", &audio_value) &&
      json_object_is_type(audio_value, json_type_boolean)) {
    media->audio = json_object_get_boolean(audio_value);
  }

  json_object_put(root);
  return true;
}

bool media_state_save(const char *path, bool audio) {
  if (!path || !path[0]) {
    return false;
  }

  std::string state_path = media_state_path();
  if (state_path.empty()) {
    return false;
  }

  std::filesystem::path target(state_path);
  std::error_code ec;
  std::filesystem::create_directories(target.parent_path(), ec);
  if (ec) {
    std::cerr << "Could not create media state directory: " << ec.message()
              << "\n";
    return false;
  }

  json_object *root = json_object_new_object();
  if (!root) {
    return false;
  }
  json_object_object_add(root, "path", json_object_new_string(path));
  json_object_object_add(root, "audio", json_object_new_boolean(audio));

  const char *text = json_object_to_json_string_ext(
      root, JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_NOSLASHESCAPE);
  std::string temp_path = state_path + ".tmp." + std::to_string(getpid());
  bool ok = false;
  {
    std::ofstream out(temp_path, std::ios::trunc);
    if (out) {
      out << text << "\n";
      ok = static_cast<bool>(out);
    }
  }
  json_object_put(root);

  if (!ok) {
    std::cerr << "Could not write media state: " << temp_path << "\n";
    std::remove(temp_path.c_str());
    return false;
  }

  if (std::rename(temp_path.c_str(), state_path.c_str()) != 0) {
    perror("media state rename");
    std::remove(temp_path.c_str());
    return false;
  }
  return true;
}
