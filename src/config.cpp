#include "config.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <json-c/json.h>
#include <string>
#include <unistd.h>

static std::string config_path() {
  const char *xdg_config = std::getenv("XDG_CONFIG_HOME");
  if (xdg_config && xdg_config[0]) {
    return std::string(xdg_config) + "/hypv/config.json";
  }

  const char *home = std::getenv("HOME");
  if (home && home[0]) {
    return std::string(home) + "/.config/hypv/config.json";
  }
  return {};
}

static void load_string_set(json_object *root, const char *key,
                            std::unordered_set<std::string> *out) {
  json_object *value = nullptr;
  if (!json_object_object_get_ex(root, key, &value)) {
    return;
  }

  if (!json_object_is_type(value, json_type_array)) {
    std::cerr << "Config key \"" << key << "\" must be an array of strings\n";
    return;
  }

  size_t count = json_object_array_length(value);
  for (size_t i = 0; i < count; ++i) {
    json_object *item = json_object_array_get_idx(value, i);
    if (!json_object_is_type(item, json_type_string)) {
      std::cerr << "Ignoring non-string entry in config key \"" << key
                << "\"\n";
      continue;
    }

    const char *text = json_object_get_string(item);
    if (text && text[0]) {
      out->insert(text);
    }
  }
}

static void load_string(json_object *root, const char *key,
                        std::string *out) {
  json_object *value = nullptr;
  if (!json_object_object_get_ex(root, key, &value)) {
    return;
  }

  if (!json_object_is_type(value, json_type_string)) {
    std::cerr << "Config key \"" << key << "\" must be a string\n";
    return;
  }

  const char *text = json_object_get_string(value);
  if (text && text[0]) {
    *out = text;
  }
}

static void load_int(json_object *root, const char *key, int *out) {
  json_object *value = nullptr;
  if (!json_object_object_get_ex(root, key, &value)) {
    return;
  }

  if (!json_object_is_type(value, json_type_int)) {
    std::cerr << "Config key \"" << key << "\" must be an integer\n";
    return;
  }

  *out = json_object_get_int(value);
}

static std::string resolve_media_path(const std::string &media,
                                      const std::string &config_file) {
  if (media.empty()) {
    return {};
  }

  if (media[0] == '~' && (media.size() == 1 || media[1] == '/')) {
    const char *home = std::getenv("HOME");
    if (home && home[0]) {
      return std::string(home) + media.substr(1);
    }
  }

  std::filesystem::path media_path(media);
  if (media_path.is_relative()) {
    media_path = std::filesystem::path(config_file).parent_path() / media_path;
  }
  return media_path.lexically_normal().string();
}

bool config_load(struct app_config *config) {
  config->ignore_pause.clear();
  config->ignore_mute.clear();
  config->default_media.clear();
  config->transition = "fade";
  config->transition_duration_ms = 500;

  std::string path = config_path();
  if (path.empty()) {
    return true;
  }

  if (access(path.c_str(), F_OK) != 0) {
    return true;
  }

  json_object *root = json_object_from_file(path.c_str());
  if (!root) {
    std::cerr << "Failed to parse config: " << path << "\n";
    return false;
  }

  if (!json_object_is_type(root, json_type_object)) {
    std::cerr << "Ignoring config: top-level value must be an object\n";
    json_object_put(root);
    return false;
  }

  load_string_set(root, "ignore-pause", &config->ignore_pause);
  load_string_set(root, "ignore-mute", &config->ignore_mute);
  load_string(root, "default-media", &config->default_media);
  if (!config->default_media.empty()) {
    config->default_media =
        resolve_media_path(config->default_media, path);
  }

  std::string transition;
  load_string(root, "transition", &transition);
  if (!transition.empty()) {
    if (transition == "fade" || transition == "none") {
      config->transition = transition;
    } else {
      std::cerr << "Unknown transition \"" << transition
                << "\"; using fade\n";
    }
  }
  load_int(root, "transition-duration", &config->transition_duration_ms);
  if (config->transition_duration_ms < 0) {
    std::cerr << "transition-duration must be >= 0; using 0\n";
    config->transition_duration_ms = 0;
  } else if (config->transition_duration_ms > 60000) {
    std::cerr << "transition-duration must be <= 60000; using 60000\n";
    config->transition_duration_ms = 60000;
  }
  if (config->transition == "none") {
    config->transition_duration_ms = 0;
  }

  json_object_put(root);
  return true;
}
