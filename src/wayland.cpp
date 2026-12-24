#include "wayland.hpp"
#include "render.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

// wayland-scanner generates a parameter named "namespace", which is a C++
// keyword. Temporarily rename the token while parsing this C header.
#define namespace layer_namespace
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace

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

static bool init_egl(struct our_state *state) {
  state->egl_display =
      eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, state->display, nullptr);
  if (state->egl_display == EGL_NO_DISPLAY) {
    std::cerr << "eglGetPlatformDisplay failed\n";
    return false;
  }
  if (!eglInitialize(state->egl_display, nullptr, nullptr)) {
    std::cerr << "eglInitialize failed\n";
    state->egl_display = EGL_NO_DISPLAY;
    return false;
  }
  if (!eglBindAPI(EGL_OPENGL_API)) {
    std::cerr << "eglBindAPI failed\n";
    return false;
  }

  const EGLint config_attribs[] = {
      EGL_SURFACE_TYPE,
      EGL_WINDOW_BIT,
      EGL_RENDERABLE_TYPE,
      EGL_OPENGL_BIT,
      EGL_RED_SIZE,
      8,
      EGL_GREEN_SIZE,
      8,
      EGL_BLUE_SIZE,
      8,
      EGL_NONE,
  };
  EGLint num_configs = 0;
  if (!eglChooseConfig(state->egl_display, config_attribs, &state->egl_config,
                       1, &num_configs) ||
      num_configs < 1) {
    std::cerr << "eglChooseConfig failed\n";
    return false;
  }

  const EGLint context_attribs[] = {
      EGL_CONTEXT_MAJOR_VERSION,
      4,
      EGL_CONTEXT_MINOR_VERSION,
      3,
      EGL_CONTEXT_OPENGL_PROFILE_MASK,
      EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
      EGL_NONE,
  };
  state->egl_context = eglCreateContext(state->egl_display, state->egl_config,
                                        EGL_NO_CONTEXT, context_attribs);
  if (state->egl_context == EGL_NO_CONTEXT) {
    std::cerr << "eglCreateContext failed\n";
    return false;
  }
  return true;
}

static void draw_image_frame(struct our_state *state) {
  render_draw(state->width, state->height, state->image);
  eglSwapBuffers(state->egl_display, state->egl_surface);
}

static void draw_video_frame(struct our_state *state) {
  if (!state->mpv.render_ctx || state->egl_surface == EGL_NO_SURFACE) {
    return;
  }
  mpv_draw(state, state->width, state->height);
  eglSwapBuffers(state->egl_display, state->egl_surface);
  mpv_report_swap(&state->mpv);
}

static void layer_surface_handle_configure(
    void *data, struct zwlr_layer_surface_v1 *layer_surface, uint32_t serial,
    uint32_t width, uint32_t height) {
  struct our_state *state = static_cast<struct our_state *>(data);
  zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
  if (width == 0 || height == 0) {
    return;
  }

  int w = static_cast<int>(width);
  int h = static_cast<int>(height);

  if (!state->egl_window) {
    state->egl_window = wl_egl_window_create(state->surface, w, h);
    if (!state->egl_window) {
      state->running = false;
      return;
    }
    state->egl_surface = eglCreateWindowSurface(
        state->egl_display, state->egl_config,
        reinterpret_cast<EGLNativeWindowType>(state->egl_window), nullptr);
    if (state->egl_surface == EGL_NO_SURFACE) {
      std::cerr << "eglCreateWindowSurface failed\n";
      state->running = false;
      return;
    }
    if (!eglMakeCurrent(state->egl_display, state->egl_surface,
                        state->egl_surface, state->egl_context)) {
      std::cerr << "eglMakeCurrent failed\n";
      state->running = false;
      return;
    }
    eglSwapInterval(state->egl_display, 1);
    if (!render_init()) {
      state->running = false;
      return;
    }
    if (state->video_path && !mpv_init(state, state->video_path)) {
      state->running = false;
      return;
    }
  } else if (state->width != w || state->height != h) {
    wl_egl_window_resize(state->egl_window, w, h, 0, 0);
  }

  state->width = w;
  state->height = h;

  if (state->mpv.render_ctx) {
    draw_video_frame(state);
  } else {
    draw_image_frame(state);
  }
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

void wayland_cleanup(struct our_state *state) {
  if (state->egl_display != EGL_NO_DISPLAY) {
    if (state->egl_surface != EGL_NO_SURFACE &&
        state->egl_context != EGL_NO_CONTEXT) {
      eglMakeCurrent(state->egl_display, state->egl_surface, state->egl_surface,
                     state->egl_context);
      mpv_cleanup(&state->mpv);
      render_cleanup();
      eglMakeCurrent(state->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE,
                     EGL_NO_CONTEXT);
    }
    if (state->egl_surface != EGL_NO_SURFACE) {
      eglDestroySurface(state->egl_display, state->egl_surface);
    }
    if (state->egl_context != EGL_NO_CONTEXT) {
      eglDestroyContext(state->egl_display, state->egl_context);
    }
    eglTerminate(state->egl_display);
  }
  if (state->egl_window) {
    wl_egl_window_destroy(state->egl_window);
  }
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
  state->current = nullptr;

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

bool wayland_init(struct our_state *state) {
  state->display = wl_display_connect(nullptr);
  if (!state->display) {
    std::cerr << "Could not connect to Wayland display\n";
    return false;
  }

  state->registry = wl_display_get_registry(state->display);
  if (!state->registry) {
    std::cerr << "Could not get wl_registry\n";
    wayland_cleanup(state);
    return false;
  }

  wl_registry_add_listener(state->registry, &registry_listener, state);
  wl_display_roundtrip(state->display);

  if (!state->compositor || !state->shm || !state->layer_shell ||
      !state->output) {
    std::cerr << "Missing required Wayland globals "
                 "(compositor/shm/output/wlr-layer-shell)\n";
    wayland_cleanup(state);
    return false;
  }

  if (!init_egl(state)) {
    wayland_cleanup(state);
    return false;
  }

  return true;
}

void wayland_create_surface(struct our_state *state) {
  state->surface = wl_compositor_create_surface(state->compositor);
  state->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      state->layer_shell, state->surface, state->output,
      ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "mpvpaper-rebuild");

  zwlr_layer_surface_v1_add_listener(state->layer_surface,
                                     &layer_surface_listener, state);
  zwlr_layer_surface_v1_set_anchor(state->layer_surface,
                                   ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                       ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
  zwlr_layer_surface_v1_set_size(state->layer_surface, 0, 0);
  zwlr_layer_surface_v1_set_exclusive_zone(state->layer_surface, -1);
  zwlr_layer_surface_v1_set_keyboard_interactivity(
      state->layer_surface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);

  // Initial commit without a buffer; compositor replies with configure.
  wl_surface_commit(state->surface);
}

void wayland_run(struct our_state *state) {
  int wl_fd = wl_display_get_fd(state->display);

  while (state->running) {
    if (state->mpv.render_ctx && mpv_take_redraw_request(&state->mpv)) {
      draw_video_frame(state);
    }

    while (wl_display_prepare_read(state->display) != 0) {
      if (wl_display_dispatch_pending(state->display) < 0) {
        state->running = false;
        break;
      }
    }
    if (!state->running) {
      break;
    }

    if (wl_display_flush(state->display) < 0 && errno != EAGAIN) {
      state->running = false;
      break;
    }

    struct pollfd fds[2];
    fds[0].fd = wl_fd;
    fds[0].events = POLLIN;
    fds[0].revents = 0;
    fds[1].fd = state->mpv.wake_fd; // -1 is ignored by poll()
    fds[1].events = POLLIN;
    fds[1].revents = 0;

    int ret = poll(fds, 2, -1);
    if (ret < 0) {
      wl_display_cancel_read(state->display);
      if (errno == EINTR) {
        continue;
      }
      state->running = false;
      break;
    }

    if (fds[0].revents & POLLIN) {
      if (wl_display_read_events(state->display) < 0) {
        state->running = false;
        break;
      }
    } else {
      wl_display_cancel_read(state->display);
      if (fds[0].revents & (POLLERR | POLLHUP)) {
        state->running = false;
        break;
      }
    }

    if (fds[1].revents & POLLIN) {
      mpv_drain_wakeup(&state->mpv);
    }

    if (wl_display_dispatch_pending(state->display) < 0) {
      state->running = false;
      break;
    }
  }
}
