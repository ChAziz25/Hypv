#pragma once

#include <string>
#include <unordered_set>

struct app_config {
  std::unordered_set<std::string> ignore_pause;
  std::unordered_set<std::string> ignore_mute;
  std::string default_media;
  std::string transition = "fade";
  int transition_duration_ms = 500;
};

bool config_load(struct app_config *config);
