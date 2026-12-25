#include "mpv.hpp"
#include "wayland.hpp"

#include <EGL/egl.h>
#include <cstdint>
#include <glad/glad.h>
#include <iostream>
#include <mpv/render_gl.h>
#include <system_error>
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

static void mpv_wakeup_callback(void *ctx) {
  struct mpv_state *video = static_cast<struct mpv_state *>(ctx);
  uint64_t one = 1;
  ssize_t ignored = write(video->wake_fd, &one, sizeof(one));
  (void)ignored;
}

// Worker-thread safe: no OpenGL or Wayland calls.
static bool mpv_core_init(struct mpv_state *video) {
  video->mpv = mpv_create();
  if (!video->mpv) {
    std::cerr << "mpv_create failed\n";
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
    r = mpv_set_option_string(video->mpv, "image-display-duration", "inf");
  }
  if (r >= 0) {
    r = mpv_set_option_string(video->mpv, "audio-client-name",
                              MPV_AUDIO_CLIENT_NAME);
  }
  if (r < 0) {
    std::cerr << "Failed to set mpv options: " << mpv_error_string(r) << "\n";
    return false;
  }

  mpv_set_option_string(video->mpv, "panscan", "1.0");
  r = mpv_initialize(video->mpv);
  if (r < 0) {
    std::cerr << "mpv_initialize failed: " << mpv_error_string(r) << "\n";
    return false;
  }
  video->initialized = true;
  mpv_set_wakeup_callback(video->mpv, mpv_wakeup_callback, video);
  return true;
}

bool mpv_start_core_async(struct mpv_state *video) {
  if (video->core_thread.joinable() || video->mpv) {
    return true;
  }

  video->wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (video->wake_fd < 0) {
    perror("eventfd");
    return false;
  }

  video->init_wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (video->init_wake_fd < 0) {
    perror("eventfd");
    close(video->wake_fd);
    video->wake_fd = -1;
    return false;
  }

  video->core_done.store(false);
  video->core_ok.store(false);

  try {
    video->core_thread = std::thread([video]() {
      bool ok = mpv_core_init(video);
      video->core_ok.store(ok);
      video->core_done.store(true);

      uint64_t one = 1;
      ssize_t ignored = write(video->init_wake_fd, &one, sizeof(one));
      (void)ignored;
    });
  } catch (const std::system_error &e) {
    std::cerr << "Failed to start mpv init thread: " << e.what() << "\n";
    close(video->init_wake_fd);
    video->init_wake_fd = -1;
    close(video->wake_fd);
    video->wake_fd = -1;
    return false;
  }

  return true;
}

bool mpv_join_core(struct mpv_state *video) {
  if (video->core_thread.joinable()) {
    video->core_thread.join();
  }
  if (video->init_wake_fd >= 0) {
    close(video->init_wake_fd);
    video->init_wake_fd = -1;
  }
  return video->core_ok.load();
}

void mpv_drain_init_wakeup(struct mpv_state *video) {
  if (video->init_wake_fd < 0) {
    return;
  }
  uint64_t value;
  while (read(video->init_wake_fd, &value, sizeof(value)) > 0) {
  }
}

// Must run on the GL thread with the EGL context current.
bool mpv_render_init(struct our_state *state) {
  struct mpv_state *video = &state->mpv;
  if (!video->mpv || !video->initialized) {
    return false;
  }
  if (video->render_ctx) {
    return true;
  }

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

  int r =
      mpv_render_context_create(&video->render_ctx, video->mpv, create_params);
  if (r < 0) {
    std::cerr << "mpv_render_context_create failed: " << mpv_error_string(r)
              << "\n";
    return false;
  }

  mpv_render_context_set_update_callback(video->render_ctx, mpv_update_callback,
                                         video);
  return true;
}

static void apply_pause(struct mpv_state *video, bool paused) {
  if (!video || !video->mpv || !video->initialized) {
    return;
  }

  int flag = paused ? 1 : 0;
  int r = mpv_set_property(video->mpv, "pause", MPV_FORMAT_FLAG, &flag);
  if (r < 0) {
    std::cerr << "mpv pause setup failed: " << mpv_error_string(r) << "\n";
    return;
  }
  video->paused = paused;
}

int mpv_load_media(struct mpv_state *video, const char *path, bool audio) {
  if (!video || !video->mpv) {
    return MPV_ERROR_UNINITIALIZED;
  }

  std::cerr << "[mpv] load: [" << (path ? path : "") << "] audio=" << audio
            << "\n";

  int r = mpv_set_property_string(video->mpv, "aid", audio ? "auto" : "no");
  if (r < 0) {
    std::cerr << "mpv audio setup failed: " << mpv_error_string(r) << "\n";
    return r;
  }

  // Start unpaused so mpv decodes and renders the first frame. A requested
  // pause is applied right after that frame has been presented.
  video->awaiting_first_frame = true;
  video->new_file_loaded = false;
  video->media_failed = false;
  video->requested_path = path ? path : "";
  video->desired_paused = false;
  apply_pause(video, false);

  const char *cmd[] = {"loadfile", path, "replace", nullptr};
  r = mpv_command_async(video->mpv, 0, cmd);
  if (r < 0) {
    std::cerr << "mpv loadfile failed: " << mpv_error_string(r) << "\n";
    video->awaiting_first_frame = false;
    return r;
  }

  video->has_media = true;
  video->audio = audio;
  return 0;
}

void mpv_set_paused(struct mpv_state *video, bool paused) {
  if (!video || !video->mpv || !video->initialized) {
    return;
  }

  video->desired_paused = paused;
  if (video->awaiting_first_frame) {
    return;
  }
  apply_pause(video, paused);
}

void mpv_first_frame_rendered(struct mpv_state *video) {
  if (!video || !video->mpv || !video->awaiting_first_frame) {
    return;
  }
  // Do not treat a frame from the previous media as the new file's frame.
  if (!video->new_file_loaded) {
    return;
  }

  video->awaiting_first_frame = false;
  video->new_file_loaded = false;
  apply_pause(video, video->desired_paused);
}

void mpv_set_muted(struct mpv_state *video, bool muted) {
  if (!video || !video->mpv || !video->initialized) {
    return;
  }

  int flag = muted ? 1 : 0;
  int r = mpv_set_property(video->mpv, "mute", MPV_FORMAT_FLAG, &flag);
  if (r < 0) {
    std::cerr << "mpv mute setup failed: " << mpv_error_string(r) << "\n";
    return;
  }
  video->muted = muted;
}

void mpv_draw(struct our_state *state, int screen_w, int screen_h,
              unsigned int fbo_id) {
  struct mpv_state *video = &state->mpv;
  if (!video->render_ctx || screen_w <= 0 || screen_h <= 0) {
    return;
  }

  glViewport(0, 0, screen_w, screen_h);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  mpv_opengl_fbo fbo{};
  fbo.fbo = static_cast<int>(fbo_id);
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
  if (!video->redraw_requested.exchange(false)) {
    return false;
  }

  uint64_t flags = mpv_render_context_update(video->render_ctx);
  return (flags & MPV_RENDER_UPDATE_FRAME) != 0;
}

void mpv_drain_wakeup(struct mpv_state *video) {
  if (video->wake_fd < 0) {
    return;
  }
  uint64_t value;
  while (read(video->wake_fd, &value, sizeof(value)) > 0) {
  }
}

void mpv_drain_events(struct mpv_state *video) {
  if (!video || !video->mpv || !video->initialized) {
    return;
  }

  for (;;) {
    mpv_event *event = mpv_wait_event(video->mpv, 0);
    if (!event || event->event_id == MPV_EVENT_NONE) {
      break;
    }

    if (event->event_id == MPV_EVENT_FILE_LOADED) {
      char *loaded_path = nullptr;
      int r = mpv_get_property(video->mpv, "path", MPV_FORMAT_STRING,
                               &loaded_path);
      std::string current = (r >= 0 && loaded_path) ? loaded_path : "";
      if (loaded_path) {
        mpv_free(loaded_path);
      }
      if (current == video->requested_path) {
        video->new_file_loaded = true;
      }
    } else if (event->event_id == MPV_EVENT_END_FILE) {
      auto *end = static_cast<mpv_event_end_file *>(event->data);
      if (end && end->reason == MPV_END_FILE_REASON_ERROR && end->error < 0) {
        std::cerr << "mpv playback error: " << mpv_error_string(end->error)
                  << "\n";
        video->media_failed = true;
      }
    }
  }
}

void mpv_cleanup(struct mpv_state *video) {
  if (video->core_thread.joinable()) {
    video->core_thread.join();
  }
  if (video->init_wake_fd >= 0) {
    close(video->init_wake_fd);
    video->init_wake_fd = -1;
  }
  video->core_done.store(false);
  video->core_ok.store(false);

  if (video->render_ctx) {
    mpv_render_context_set_update_callback(video->render_ctx, nullptr, nullptr);
    mpv_render_context_free(video->render_ctx);
    video->render_ctx = nullptr;
  }
  if (video->mpv) {
    if (video->initialized) {
      mpv_set_wakeup_callback(video->mpv, nullptr, nullptr);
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
  video->has_media = false;
  video->audio = false;
  video->paused = false;
  video->desired_paused = false;
  video->awaiting_first_frame = false;
  video->new_file_loaded = false;
  video->media_failed = false;
  video->muted = false;
  video->requested_path.clear();
  video->redraw_requested.store(false);
}
