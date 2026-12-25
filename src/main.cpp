#include "config.hpp"
#include "hyprland.hpp"
#include "ipc.hpp"
#include "media_state.hpp"
#include "pulse.hpp"
#include "wayland.hpp"

#include <iostream>
#include <unistd.h>

static void queue_startup_media(struct our_state *state) {
  struct saved_media saved;
  if (media_state_load(&saved)) {
    if (access(saved.path.c_str(), R_OK) == 0) {
      state->pending_media = saved.path;
      state->pending_media_audio = saved.audio;
      state->has_pending_media = true;
      return;
    }
    std::cerr << "Saved media is not readable: " << saved.path << "\n";
  }

  if (!state->config.default_media.empty()) {
    if (access(state->config.default_media.c_str(), R_OK) == 0) {
      state->pending_media = state->config.default_media;
      state->pending_media_audio = false;
      state->has_pending_media = true;
      return;
    }
    std::cerr << "Default media is not readable: "
              << state->config.default_media << "\n";
  }
}

int main() {
  struct our_state state;

  if (!signals_init(&state)) {
    return 1;
  }
  config_load(&state.config);
  queue_startup_media(&state);
  if (!mpv_start_core_async(&state.mpv)) {
    std::cerr << "Failed to start mpv initialization thread\n";
    wayland_cleanup(&state);
    return 1;
  }
  if (!wayland_init(&state)) {
    wayland_cleanup(&state);
    return 1;
  }

  wayland_create_surface(&state);

  if (!wayland_init_egl(&state)) {
    wayland_cleanup(&state);
    return 1;
  }
  if (!ipc_server_init(&state)) {
    wayland_cleanup(&state);
    return 1;
  }

  pulse_init(&state);
  hyprland_init(&state);
  wayland_run(&state);

  hyprland_cleanup(&state);
  pulse_cleanup(&state);
  ipc_server_cleanup(&state);
  wayland_cleanup(&state);
  return 0;
}
