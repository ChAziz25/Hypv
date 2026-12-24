#include "mpv.hpp"
#include "wayland.hpp"

#include <EGL/egl.h>
#include <cstdint>
#include <mpv/render_gl.h>
#include <glad/glad.h>
#include <iostream>
#include <sys/eventfd.h>
#include <unistd.h>

static void *get_proc_address(void *ctx, const char *name) {
  (void)ctx;
  return reinterpret_cast<void *>(eglGetProcAddress(name));
}

// Runs on an mpv thread. Only set a flag and wake the Wayland loop.
// Do not call GL or mpv API functions here.
static void mpv_update_callback(void *ctx) {
  struct mpv_state *video = static_cast<struct mpv_state *>(ctx);
  video->redraw_requested.store(true);

  uint64_t one = 1;
  ssize_t ignored = write(video->wake_fd, &one, sizeof(one));
  (void)ignored;
}

bool mpv_init(struct our_state *state, const char *video_path) {
  struct mpv_state *video = &state->mpv;
  if (video->mpv) {
    return true;
  }

  video->wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (video->wake_fd < 0) {
    perror("eventfd");
    return false;
  }

  video->mpv = mpv_create();
  if (!video->mpv) {
    std::cerr << "mpv_create failed\n";
    mpv_cleanup(video);
    return false;
  }

  int r = 0;
  r = mpv_set_option_string(video->mpv, "vo", "libmpv");
  if (r >= 0) {
    r = mpv_set_option_string(video->mpv, "idle", "yes");
  }
  if (r >= 0) {
    r = mpv_set_option_string(video->mpv, "loop-file", "inf");
  }
  if (r >= 0) {
    r = mpv_set_option_string(video->mpv, "audio", "no");
  }
  if (r < 0) {
    std::cerr << "Failed to set mpv options: " << mpv_error_string(r) << "\n";
    mpv_cleanup(video);
    return false;
  }

  r = mpv_initialize(video->mpv);
  if (r < 0) {
    std::cerr << "mpv_initialize failed: " << mpv_error_string(r) << "\n";
    mpv_cleanup(video);
    return false;
  }
  video->initialized = true;

  mpv_opengl_init_params gl_init{};
  gl_init.get_proc_address = get_proc_address;
  gl_init.get_proc_address_ctx = nullptr;

  mpv_render_param create_params[] = {
      {MPV_RENDER_PARAM_API_TYPE,
       const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
      {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
      {MPV_RENDER_PARAM_WL_DISPLAY, state->display},
      {MPV_RENDER_PARAM_INVALID, nullptr},
  };

  r = mpv_render_context_create(&video->render_ctx, video->mpv, create_params);
  if (r < 0) {
    std::cerr << "mpv_render_context_create failed: " << mpv_error_string(r)
              << "\n";
    mpv_cleanup(video);
    return false;
  }

  mpv_render_context_set_update_callback(video->render_ctx, mpv_update_callback,
                                         video);

  const char *cmd[] = {"loadfile", video_path, "replace", nullptr};
  r = mpv_command(video->mpv, cmd);
  if (r < 0) {
    std::cerr << "mpv loadfile failed: " << mpv_error_string(r) << "\n";
    mpv_cleanup(video);
    return false;
  }

  return true;
}

void mpv_draw(struct our_state *state, int screen_w, int screen_h) {
  struct mpv_state *video = &state->mpv;
  if (!video->render_ctx || screen_w <= 0 || screen_h <= 0) {
    return;
  }

  glViewport(0, 0, screen_w, screen_h);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  mpv_opengl_fbo fbo{};
  fbo.fbo = 0; // default framebuffer
  fbo.w = screen_w;
  fbo.h = screen_h;
  fbo.internal_format = 0;

  int flip_y = 1; // needed when rendering to the GL default framebuffer
  mpv_render_param params[] = {
      {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
      {MPV_RENDER_PARAM_FLIP_Y, &flip_y},
      {MPV_RENDER_PARAM_INVALID, nullptr},
  };

  int r = mpv_render_context_render(video->render_ctx, params);
  if (r < 0) {
    std::cerr << "mpv_render_context_render failed: " << mpv_error_string(r)
              << "\n";
  }
}

void mpv_report_swap(struct mpv_state *video) {
  if (video->render_ctx) {
    mpv_render_context_report_swap(video->render_ctx);
  }
}

bool mpv_take_redraw_request(struct mpv_state *video) {
  if (!video->render_ctx) {
    return false;
  }
  return video->redraw_requested.exchange(false);
}

void mpv_drain_wakeup(struct mpv_state *video) {
  if (video->wake_fd < 0) {
    return;
  }
  uint64_t value;
  while (read(video->wake_fd, &value, sizeof(value)) > 0) {
  }
}

void mpv_cleanup(struct mpv_state *video) {
  if (video->render_ctx) {
    mpv_render_context_set_update_callback(video->render_ctx, nullptr, nullptr);
    mpv_render_context_free(video->render_ctx);
    video->render_ctx = nullptr;
  }
  if (video->mpv) {
    if (video->initialized) {
      mpv_terminate_destroy(video->mpv);
    } else {
      mpv_destroy(video->mpv);
    }
    video->mpv = nullptr;
    video->initialized = false;
  }
  if (video->wake_fd >= 0) {
    close(video->wake_fd);
    video->wake_fd = -1;
  }
  video->redraw_requested.store(false);
}
