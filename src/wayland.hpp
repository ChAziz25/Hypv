#pragma once

#include "config.hpp"
#include "image.hpp"
#include "mpv.hpp"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <string>
#include <vector>
#include <wayland-client.h>
#include <wayland-egl.h>

// Forward declarations for types from the generated layer-shell header.
struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct pulse_monitor;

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

  struct wl_egl_window *egl_window = nullptr;
  EGLDisplay egl_display = EGL_NO_DISPLAY;
  EGLConfig egl_config = nullptr;
  EGLContext egl_context = EGL_NO_CONTEXT;
  EGLSurface egl_surface = EGL_NO_SURFACE;

  bool egl_ready = false;
  bool surface_configured = false;
  bool render_ready = false;
  bool initial_frame_presented = false;
  bool video_frame_presented = false;
  bool has_displayed_frame = false;

  bool transition_pending = false;
  bool transition_active = false;
  double transition_start_time = 0.0;

  bool mpv_core_handled = false;
  bool mpv_core_ok = false;
  bool mpv_render_ready = false;
  bool has_pending_media = false;
  bool pending_media_audio = false;
  std::string pending_media;

  int hypr_fd = -1;
  bool has_active_window = false;
  std::string hypr_buffer;

  struct app_config config;

  struct pulse_monitor *pulse = nullptr;
  int pulse_fd = -1;
  bool other_audio_playing = false;

  struct mpv_state mpv;
  int ipc_fd = -1;
  int sig_fd = -1;
};

bool signals_init(struct our_state *state);
bool wayland_init(struct our_state *state);
void wayland_create_surface(struct our_state *state);
bool wayland_init_egl(struct our_state *state);
void wayland_run(struct our_state *state);
void wayland_cleanup(struct our_state *state);
