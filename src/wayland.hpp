#pragma once

#include "image.hpp"
#include <vector>
#include <wayland-client.h>

// Forward declarations for types from the generated layer-shell header.
struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;

struct shm_buffer {
  struct wl_buffer *buffer = nullptr;
  void *data = nullptr;
  size_t size = 0;
};

struct our_state {
  struct wl_display *display = nullptr;
  struct wl_registry *registry = nullptr;
  struct wl_compositor *compositor = nullptr;
  struct wl_shm *shm = nullptr;
  struct wl_output *output = nullptr;
  struct zwlr_layer_shell_v1 *layer_shell = nullptr;

  struct wl_surface *surface = nullptr;
  struct zwlr_layer_surface_v1 *layer_surface = nullptr;

  std::vector<struct shm_buffer *> buffers;
  struct shm_buffer *current = nullptr;
  struct image image;

  int width = 0;
  int height = 0;
  bool running = true;
};

bool wayland_init(struct our_state *state);
void wayland_create_surface(struct our_state *state);
void wayland_run(struct our_state *state);
void wayland_cleanup(struct our_state *state);
