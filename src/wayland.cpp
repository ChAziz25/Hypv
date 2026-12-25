#include "wayland.hpp"
#include "hyprland.hpp"
#include "ipc.hpp"
#include "pulse.hpp"
#include "render.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

// wayland-scanner generates a parameter named "namespace", which is a C++
// keyword. Temporarily rename the token while parsing this C header.
#define namespace layer_namespace
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace

bool signals_init(struct our_state *state) {
  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGINT);
  sigaddset(&mask, SIGTERM);

  if (sigprocmask(SIG_BLOCK, &mask, nullptr) < 0) {
    perror("sigprocmask");
    return false;
  }

  state->sig_fd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
  if (state->sig_fd < 0) {
    perror("signalfd");
    return false;
  }

  signal(SIGPIPE, SIG_IGN);
  return true;
}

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

  int fd = memfd_create("hypv-shm", MFD_CLOEXEC);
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

static double now_seconds() {
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static float transition_progress(const struct our_state *state) {
  if (!state->transition_active ||
      state->config.transition_duration_ms <= 0) {
    return 1.0f;
  }
  double elapsed = now_seconds() - state->transition_start_time;
  if (elapsed <= 0.0) {
    return 0.0f;
  }
  float progress = static_cast<float>(
      elapsed * 1000.0 / state->config.transition_duration_ms);
  if (progress >= 1.0f) {
    return 1.0f;
  }
  return progress < 0.0f ? 0.0f : progress;
}

static float transition_overlay_alpha(const struct our_state *state) {
  if (state->transition_pending) {
    return 1.0f;
  }
  if (state->transition_active) {
    return 1.0f - transition_progress(state);
  }
  return 0.0f;
}

static void release_transition(struct our_state *state) {
  state->transition_pending = false;
  state->transition_active = false;
  state->transition_start_time = 0.0;
  render_snapshot_release();
}

static bool capture_transition_snapshot(struct our_state *state) {
  if (!state->mpv_render_ready || !state->mpv.has_media ||
      !state->has_displayed_frame || state->width <= 0 || state->height <= 0) {
    return false;
  }

  float old_alpha = 0.0f;
  if (state->transition_active) {
    old_alpha = 1.0f - transition_progress(state);
  } else if (state->transition_pending) {
    old_alpha = 1.0f;
  }

  if (!render_snapshot_begin(state->width, state->height)) {
    return false;
  }
  mpv_draw(state, state->width, state->height,
           render_snapshot_target_fbo());
  render_snapshot_end(state->width, state->height, old_alpha > 0.0f,
                      old_alpha);
  return true;
}

static void draw_image_frame(struct our_state *state) {
  render_draw(state->width, state->height, state->image);
  eglSwapBuffers(state->egl_display, state->egl_surface);
  state->has_displayed_frame = true;
}

static void draw_video_frame(struct our_state *state) {
  if (!state->mpv.render_ctx || !state->mpv.has_media ||
      state->egl_surface == EGL_NO_SURFACE) {
    return;
  }
  mpv_draw(state, state->width, state->height);
  float alpha = transition_overlay_alpha(state);
  if (alpha > 0.0f) {
    render_draw_snapshot(state->width, state->height, alpha);
  }
  eglSwapBuffers(state->egl_display, state->egl_surface);
  mpv_report_swap(&state->mpv);
  state->has_displayed_frame = true;
}

// Runs on the main/GL thread. Each stage waits for its prerequisites via flags
// instead of blocking the event loop on the mpv core worker.
static void advance_init(struct our_state *state) {
  if (!state->running) {
    return;
  }

  if (state->egl_ready && state->surface_configured &&
      !state->render_ready) {
    if (!state->egl_window) {
      state->egl_window =
          wl_egl_window_create(state->surface, state->width, state->height);
      if (!state->egl_window) {
        std::cerr << "wl_egl_window_create failed\n";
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
    }
    state->render_ready = true;
  }

  if (state->mpv.core_done.load() && !state->mpv_core_handled) {
    state->mpv_core_ok = mpv_join_core(&state->mpv);
    state->mpv_core_handled = true;
    if (!state->mpv_core_ok) {
      std::cerr << "mpv core initialization failed\n";
      state->running = false;
      return;
    }
  }

  if (state->render_ready && state->mpv_core_handled &&
      state->mpv_core_ok && !state->mpv_render_ready) {
    if (!mpv_render_init(state)) {
      state->running = false;
      return;
    }
    state->mpv_render_ready = true;
  }

  // Load startup/pending media only after the render context exists, so mpv's
  // first decoded frame produces an update callback for that context.
  if (state->mpv_render_ready && state->has_pending_media) {
    bool fade_enabled = state->config.transition == "fade" &&
                        state->config.transition_duration_ms > 0;
    if (fade_enabled && capture_transition_snapshot(state)) {
      state->transition_pending = true;
      state->transition_active = false;
      state->transition_start_time = 0.0;
    } else {
      release_transition(state);
    }

    int r = mpv_load_media(&state->mpv, state->pending_media.c_str(),
                           state->pending_media_audio);
    if (r < 0) {
      release_transition(state);
    }
    mpv_set_paused(&state->mpv, state->has_active_window);
    mpv_set_muted(&state->mpv, state->other_audio_playing);
    state->has_pending_media = false;
    state->pending_media_audio = false;
    state->pending_media.clear();
  }

  if (state->render_ready && !state->initial_frame_presented &&
      !(state->mpv_render_ready && state->mpv.has_media)) {
    draw_image_frame(state);
    state->initial_frame_presented = true;
  }

  if (state->mpv_render_ready && state->mpv.has_media &&
      !state->mpv.awaiting_first_frame && !state->video_frame_presented) {
    draw_video_frame(state);
    state->initial_frame_presented = true;
    state->video_frame_presented = true;
  }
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
  bool had_window = state->egl_window != nullptr;
  bool size_changed = state->width != w || state->height != h;

  state->width = w;
  state->height = h;
  state->surface_configured = true;

  if (had_window && size_changed) {
    wl_egl_window_resize(state->egl_window, w, h, 0, 0);
  }

  advance_init(state);

  if (state->running && had_window && size_changed && state->render_ready) {
    if (state->mpv_render_ready && state->mpv.has_media) {
      draw_video_frame(state);
    } else {
      draw_image_frame(state);
    }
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
  bool gl_current = false;
  if (state->egl_display != EGL_NO_DISPLAY &&
      state->egl_surface != EGL_NO_SURFACE &&
      state->egl_context != EGL_NO_CONTEXT) {
    gl_current = eglMakeCurrent(state->egl_display, state->egl_surface,
                                state->egl_surface, state->egl_context);
  }

  mpv_cleanup(&state->mpv);

  if (gl_current) {
    if (state->render_ready) {
      render_cleanup();
    }
    eglMakeCurrent(state->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE,
                   EGL_NO_CONTEXT);
  }

  if (state->egl_display != EGL_NO_DISPLAY) {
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
  if (state->sig_fd >= 0) {
    close(state->sig_fd);
    state->sig_fd = -1;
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
    return false;
  }

  wl_registry_add_listener(state->registry, &registry_listener, state);
  wl_display_roundtrip(state->display);

  if (!state->compositor || !state->shm || !state->layer_shell ||
      !state->output) {
    std::cerr << "Missing required Wayland globals "
                 "(compositor/shm/output/wlr-layer-shell)\n";
    return false;
  }

  return true;
}

bool wayland_init_egl(struct our_state *state) {
  if (!init_egl(state)) {
    return false;
  }
  state->egl_ready = true;
  return true;
}

void wayland_create_surface(struct our_state *state) {
  state->surface = wl_compositor_create_surface(state->compositor);
  state->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
      state->layer_shell, state->surface, state->output,
      ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "hypv");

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
    advance_init(state);
    if (!state->running) {
      break;
    }

    if (state->mpv_core_ok && state->mpv_core_handled) {
      mpv_drain_events(&state->mpv);
    }

    if (state->mpv.media_failed) {
      if (state->transition_pending) {
        state->transition_pending = false;
        render_snapshot_release();
      }
      if (state->mpv.awaiting_first_frame) {
        state->mpv.awaiting_first_frame = false;
        state->mpv.new_file_loaded = false;
      }
      state->mpv.media_failed = false;
    }

    bool redraw_requested =
        state->mpv.render_ctx && mpv_take_redraw_request(&state->mpv);

    if (state->transition_active) {
      if (transition_progress(state) >= 1.0f) {
        state->transition_active = false;
        state->transition_start_time = 0.0;
        if (state->mpv_render_ready && state->mpv.has_media) {
          draw_video_frame(state);
        }
        render_snapshot_release();
      } else if (state->mpv_render_ready && state->mpv.has_media) {
        draw_video_frame(state);
      }
    } else if (redraw_requested && state->mpv.has_media) {
      bool first_frame_ready = state->mpv.awaiting_first_frame &&
                               state->mpv.new_file_loaded;
      draw_video_frame(state);
      mpv_first_frame_rendered(&state->mpv);
      if (first_frame_ready && state->transition_pending) {
        state->transition_pending = false;
        state->transition_active = true;
        state->transition_start_time = now_seconds();
      }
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

    struct pollfd fds[7];
    fds[0].fd = wl_fd;
    fds[0].events = POLLIN;
    fds[0].revents = 0;
    fds[1].fd = state->mpv.wake_fd;
    fds[1].events = POLLIN;
    fds[1].revents = 0;
    fds[2].fd = state->ipc_fd;
    fds[2].events = POLLIN;
    fds[2].revents = 0;
    fds[3].fd = state->sig_fd;
    fds[3].events = POLLIN;
    fds[3].revents = 0;
    fds[4].fd = state->mpv.init_wake_fd;
    fds[4].events = POLLIN;
    fds[4].revents = 0;
    fds[5].fd = state->hypr_fd;
    fds[5].events = POLLIN;
    fds[5].revents = 0;
    fds[6].fd = state->pulse_fd;
    fds[6].events = POLLIN;
    fds[6].revents = 0;

    int timeout = state->transition_active ? 0 : -1;
    int ret = poll(fds, 7, timeout);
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
    if (fds[4].revents & POLLIN) {
      mpv_drain_init_wakeup(&state->mpv);
    }

    if (wl_display_dispatch_pending(state->display) < 0) {
      state->running = false;
      break;
    }

    if (fds[2].revents & POLLIN) {
      ipc_server_handle(state);
    }
    if (fds[3].revents & POLLIN) {
      struct signalfd_siginfo si;
      while (read(state->sig_fd, &si, sizeof(si)) ==
             static_cast<ssize_t>(sizeof(si))) {
      }
      state->running = false;
    }
    if (fds[5].revents & (POLLIN | POLLHUP | POLLERR)) {
      hyprland_handle(state);
    }
    if (fds[6].revents & POLLIN) {
      pulse_handle(state);
    }

    if (state->running) {
      advance_init(state);
    }
  }
}
