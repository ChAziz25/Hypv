#pragma once

#include <atomic>
#include <mpv/client.h>
#include <mpv/render.h>
#include <string>
#include <thread>

struct our_state;

static constexpr const char *MPV_AUDIO_CLIENT_NAME = "hypv";

struct mpv_state {
  mpv_handle *mpv = nullptr;
  mpv_render_context *render_ctx = nullptr;
  bool initialized = false;
  bool has_media = false;
  bool audio = false;
  bool paused = false;
  bool desired_paused = false;
  bool awaiting_first_frame = false;
  bool new_file_loaded = false;
  bool media_failed = false;
  bool muted = false;
  std::string requested_path;

  int wake_fd = -1;
  std::atomic<bool> redraw_requested{false};

  std::thread core_thread;
  std::atomic<bool> core_done{false};
  std::atomic<bool> core_ok{false};
  int init_wake_fd = -1;
};

bool mpv_start_core_async(struct mpv_state *video);
bool mpv_join_core(struct mpv_state *video);
void mpv_drain_init_wakeup(struct mpv_state *video);
bool mpv_render_init(struct our_state *state);
int mpv_load_media(struct mpv_state *video, const char *path, bool audio = false);
void mpv_set_paused(struct mpv_state *video, bool paused);
void mpv_first_frame_rendered(struct mpv_state *video);
void mpv_set_muted(struct mpv_state *video, bool muted);
void mpv_draw(struct our_state *state, int screen_w, int screen_h,
              unsigned int fbo = 0);
void mpv_report_swap(struct mpv_state *video);
bool mpv_take_redraw_request(struct mpv_state *video);
void mpv_drain_wakeup(struct mpv_state *video);
void mpv_drain_events(struct mpv_state *video);
void mpv_cleanup(struct mpv_state *video);
