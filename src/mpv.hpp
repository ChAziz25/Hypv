#pragma once

#include <atomic>
#include <mpv/client.h>
#include <mpv/render.h>

struct our_state;

struct mpv_state {
  mpv_handle *mpv = nullptr;
  mpv_render_context *render_ctx = nullptr;
  bool initialized = false;

  int wake_fd = -1;
  std::atomic<bool> redraw_requested{false};
};

bool mpv_init(struct our_state *state, const char *video_path);
void mpv_draw(struct our_state *state, int screen_w, int screen_h);
void mpv_report_swap(struct mpv_state *video);
bool mpv_take_redraw_request(struct mpv_state *video);
void mpv_drain_wakeup(struct mpv_state *video);
void mpv_cleanup(struct mpv_state *video);
