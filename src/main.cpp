#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <wayland-client.h>

#define namespace layer_namespace
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace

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

  int width = 0;
  int height = 0;
  bool running = true;
};

static void registry_handle_global(void *data, struct wl_registry *registry,
                                   uint32_t name, const char *interface,
                                   uint32_t version) {
  struct our_state *state = static_cast<struct our_state *>(data);

  if (std::strcmp(interface, wl_compositor_interface.name) == 0) {
    uint32_t v = version < 4 ? version : 4;
    state->compositor = static_cast<struct wl_compositor *>(
        wl_registry_bind(registry, name, &wl_compositor_interface, v));
  } else if (std::strcmp(interface, wl_shm_interface.name) == 0) {
    state->shm = static_cast<struct wl_shm *>(
        wl_registry_bind(registry, name, &wl_shm_interface, 1));
  } else if (std::strcmp(interface, wl_output_interface.name) == 0) {
    if (!state->output) {
      state->output = static_cast<struct wl_output *>(
          wl_registry_bind(registry, name, &wl_output_interface, 1));
    }
  } else if (std::strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
    uint32_t v = version < 4 ? version : 4;
    state->layer_shell = static_cast<struct zwlr_layer_shell_v1 *>(
        wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, v));
  }
}

static void registry_handle_global_remove(void *data,
                                          struct wl_registry *registry,
                                          uint32_t name) {
  (void)data;
  (void)registry;
  (void)name;
}

static const struct wl_registry_listener registry_listener = {
    registry_handle_global, registry_handle_global_remove};

static struct shm_buffer *create_shm_buffer(struct our_state *state, int width,
                                            int height) {
  int stride = width * 4;
  size_t size = static_cast<size_t>(stride) * static_cast<size_t>(height);

  int fd = memfd_create("mpvpaper-shm", MFD_CLOEXEC);
  if (fd < 0) {
    perror("memfd_create");
    return nullptr;
  }

  if (ftruncate(fd, static_cast<off_t>(size)) < 0) {
    perror("ftruncate");
    close(fd);
    return nullptr;
  }

  void *data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    perror("mmap");
    close(fd);
    return nullptr;
  }

  struct wl_shm_pool *pool =
      wl_shm_create_pool(state->shm, fd, static_cast<int32_t>(size));
  struct wl_buffer *buffer = wl_shm_pool_create_buffer(
      pool, 0, width, height, stride, WL_SHM_FORMAT_XRGB8888);
  wl_shm_pool_destroy(pool);
  close(fd);

  if (!buffer) {
    munmap(data, size);
    return nullptr;
  }

  struct shm_buffer *buf = new shm_buffer();
  buf->buffer = buffer;
  buf->data = data;
  buf->size = size;
  state->buffers.push_back(buf);
  return buf;
}

static void layer_surface_handle_configure(
    void *data, struct zwlr_layer_surface_v1 *layer_surface, uint32_t serial,
    uint32_t width, uint32_t height) {
  struct our_state *state = static_cast<struct our_state *>(data);
  zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
  if (width == 0 || height == 0) {
    return;
  }

  if (!state->current || state->width != static_cast<int>(width) ||
      state->height != static_cast<int>(height)) {
    state->width = static_cast<int>(width);
    state->height = static_cast<int>(height);
    state->current = create_shm_buffer(state, width, height);
    if (!state->current) {
      state->running = false;
      return;
    }
  }

  uint32_t *pixels = static_cast<uint32_t *>(state->current->data);
  for (int i = 0; i < state->width * state->height; i++) {
    pixels[i] = 0x00131313;
  }

  wl_surface_attach(state->surface, state->current->buffer, 0, 0);
  wl_surface_damage_buffer(state->surface, 0, 0, state->width, state->height);
  wl_surface_commit(state->surface);
}

static void
layer_surface_handle_closed(void *data,
                            struct zwlr_layer_surface_v1 *layer_surface) {
  (void)layer_surface;
  struct our_state *state = static_cast<struct our_state *>(data);
  state->running = false;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    layer_surface_handle_configure,
    layer_surface_handle_closed,
};

static void cleanup(struct our_state *state) {
  if (state->layer_surface) {
    zwlr_layer_surface_v1_destroy(state->layer_surface);
  }
  if (state->surface) {
    wl_surface_destroy(state->surface);
  }

  for (struct shm_buffer *buf : state->buffers) {
    wl_buffer_destroy(buf->buffer);
    munmap(buf->data, buf->size);
    delete buf;
  }
  state->buffers.clear();

  if (state->output) {
    wl_output_destroy(state->output);
  }
  if (state->layer_shell) {
    zwlr_layer_shell_v1_destroy(state->layer_shell);
  }
  if (state->shm) {
    wl_shm_destroy(state->shm);
  }
  if (state->compositor) {
    wl_compositor_destroy(state->compositor);
  }
  if (state->registry) {
    wl_registry_destroy(state->registry);
  }
  if (state->display) {
    wl_display_disconnect(state->display);
  }
}

int main(int argc, char *argv[]) {
  struct our_state state;

  state.display = wl_display_connect(nullptr);
  if (!state.display) {
    std::cerr << "Could not connect to Wayland display\n";
    return 1;
  }

  state.registry = wl_display_get_registry(state.display);
  wl_registry_add_listener(state.registry, &registry_listener, &state);
  wl_display_roundtrip(state.display);

  if (!state.compositor || !state.shm || !state.layer_shell || !state.output) {
    std::cerr << "Missing required Wayland globals "
                 "(compositor/shm/output/wlr-layer-shell)\n";
    cleanup(&state);
    return 1;
  }

  state.surface = wl_compositor_create_surface(state.compositor);
  state.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      state.layer_shell, state.surface, state.output,
      ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "mpvpaper-rebuild");

  zwlr_layer_surface_v1_add_listener(state.layer_surface,
                                     &layer_surface_listener, &state);
  zwlr_layer_surface_v1_set_anchor(state.layer_surface,
                                   ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
  zwlr_layer_surface_v1_set_size(state.layer_surface, 0, 0);
  zwlr_layer_surface_v1_set_exclusive_zone(state.layer_surface, -1);
  zwlr_layer_surface_v1_set_keyboard_interactivity(
      state.layer_surface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);

  wl_surface_commit(state.surface);
  while (state.running && wl_display_dispatch(state.display) != -1) {
  }

  cleanup(&state);
  return 0;
}
