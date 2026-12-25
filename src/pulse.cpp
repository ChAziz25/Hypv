#include "pulse.hpp"
#include "config.hpp"
#include "mpv.hpp"
#include "wayland.hpp"

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <new>
#include <string>
#include <sys/eventfd.h>
#include <unistd.h>

#include <pulse/pulseaudio.h>

struct pulse_monitor {
  struct our_state *state = nullptr;
  pa_threaded_mainloop *mainloop = nullptr;
  pa_context *context = nullptr;

  std::atomic<bool> other_audio_active{false};
  int wake_fd = -1;

  bool query_in_progress = false;
  bool query_again = false;
  bool query_any = false;
};

static bool is_own_stream(const pa_sink_input_info *info) {
  const char *app_name =
      pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME);
  if (app_name && std::strcmp(app_name, MPV_AUDIO_CLIENT_NAME) == 0) {
    return true;
  }

  const char *app_pid =
      pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_ID);
  if (app_pid) {
    char *end = nullptr;
    long pid = std::strtol(app_pid, &end, 10);
    if (end != app_pid && *end == '\0' &&
        pid == static_cast<long>(getpid())) {
      return true;
    }
  }

  return false;
}

static bool is_dummy_stream(const pa_sink_input_info *info) {
  const char *app_name =
      pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME);
  if (app_name &&
      std::strstr(app_name, "speech-dispatcher-dummy") != nullptr) {
    return true;
  }

  const char *binary =
      pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_BINARY);
  if (binary && std::strcmp(binary, "sd_dummy") == 0) {
    return true;
  }

  return false;
}

static bool is_ignored_audio_source(const pa_sink_input_info *info,
                                    const struct app_config &config) {
  const char *app_name =
      pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME);
  if (app_name && config.ignore_mute.find(app_name) != config.ignore_mute.end()) {
    return true;
  }

  const char *binary =
      pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_BINARY);
  if (binary && config.ignore_mute.find(binary) != config.ignore_mute.end()) {
    return true;
  }

  return false;
}

static bool is_other_audio_playing(const pa_sink_input_info *info,
                                   const struct app_config &config) {
  if (info->corked || info->mute) {
    return false;
  }
  if (pa_cvolume_avg(&info->volume) == 0) {
    return false;
  }
  if (is_own_stream(info) || is_dummy_stream(info) ||
      is_ignored_audio_source(info, config)) {
    return false;
  }
  return true;
}

static void publish_other_audio(pulse_monitor *monitor, bool active) {
  bool previous = monitor->other_audio_active.exchange(active);
  if (previous == active) {
    return;
  }

  uint64_t one = 1;
  ssize_t ignored = write(monitor->wake_fd, &one, sizeof(one));
  (void)ignored;
}

static void start_sink_input_query(pulse_monitor *monitor);

static void sink_input_info_cb(pa_context *context,
                               const pa_sink_input_info *info, int eol,
                               void *userdata) {
  (void)context;
  pulse_monitor *monitor = static_cast<pulse_monitor *>(userdata);

  if (eol < 0) {
    monitor->query_in_progress = false;
    return;
  }

  if (eol > 0) {
    monitor->query_in_progress = false;
    publish_other_audio(monitor, monitor->query_any);
    if (monitor->query_again) {
      monitor->query_again = false;
      start_sink_input_query(monitor);
    }
    return;
  }

  if (info && is_other_audio_playing(info, monitor->state->config)) {
    monitor->query_any = true;
  }
}

static void start_sink_input_query(pulse_monitor *monitor) {
  if (!monitor->context ||
      pa_context_get_state(monitor->context) != PA_CONTEXT_READY) {
    return;
  }

  monitor->query_in_progress = true;
  monitor->query_again = false;
  monitor->query_any = false;

  pa_operation *operation = pa_context_get_sink_input_info_list(
      monitor->context, sink_input_info_cb, monitor);
  if (!operation) {
    monitor->query_in_progress = false;
    return;
  }
  pa_operation_unref(operation);
}

static void schedule_sink_input_query(pulse_monitor *monitor) {
  if (monitor->query_in_progress) {
    monitor->query_again = true;
    return;
  }
  start_sink_input_query(monitor);
}

static void subscribe_cb(pa_context *context, pa_subscription_event_type_t type,
                         uint32_t index, void *userdata) {
  (void)context;
  (void)index;
  pulse_monitor *monitor = static_cast<pulse_monitor *>(userdata);

  unsigned facility = type & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
  if (facility == PA_SUBSCRIPTION_EVENT_SINK_INPUT) {
    schedule_sink_input_query(monitor);
  }
}

static void context_state_cb(pa_context *context, void *userdata) {
  pulse_monitor *monitor = static_cast<pulse_monitor *>(userdata);

  switch (pa_context_get_state(context)) {
  case PA_CONTEXT_READY: {
    pa_context_set_subscribe_callback(context, subscribe_cb, monitor);
    pa_operation *operation = pa_context_subscribe(
        context, PA_SUBSCRIPTION_MASK_SINK_INPUT, nullptr, nullptr);
    if (operation) {
      pa_operation_unref(operation);
    }
    schedule_sink_input_query(monitor);
    pa_threaded_mainloop_signal(monitor->mainloop, 0);
    break;
  }
  case PA_CONTEXT_FAILED:
  case PA_CONTEXT_TERMINATED:
    publish_other_audio(monitor, false);
    pa_threaded_mainloop_signal(monitor->mainloop, 0);
    break;
  default:
    break;
  }
}

static void destroy_pulse_monitor(struct our_state *state) {
  pulse_monitor *monitor = state->pulse;
  if (!monitor) {
    if (state->pulse_fd >= 0) {
      close(state->pulse_fd);
      state->pulse_fd = -1;
    }
    state->other_audio_playing = false;
    return;
  }

  if (monitor->mainloop) {
    pa_threaded_mainloop_lock(monitor->mainloop);
    if (monitor->context) {
      pa_context_set_state_callback(monitor->context, nullptr, nullptr);
      pa_context_set_subscribe_callback(monitor->context, nullptr, nullptr);
      pa_context_disconnect(monitor->context);
    }
    pa_threaded_mainloop_unlock(monitor->mainloop);

    pa_threaded_mainloop_stop(monitor->mainloop);
    if (monitor->context) {
      pa_context_unref(monitor->context);
    }
    pa_threaded_mainloop_free(monitor->mainloop);
  }

  if (state->pulse_fd >= 0) {
    close(state->pulse_fd);
    state->pulse_fd = -1;
  }
  state->other_audio_playing = false;
  delete monitor;
  state->pulse = nullptr;
}

void pulse_init(struct our_state *state) {
  if (state->pulse) {
    return;
  }

  state->pulse_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (state->pulse_fd < 0) {
    perror("pulse eventfd");
    return;
  }

  pulse_monitor *monitor = new (std::nothrow) pulse_monitor();
  if (!monitor) {
    close(state->pulse_fd);
    state->pulse_fd = -1;
    return;
  }

  monitor->state = state;
  monitor->wake_fd = state->pulse_fd;
  monitor->mainloop = pa_threaded_mainloop_new();
  if (!monitor->mainloop) {
    std::cerr << "pa_threaded_mainloop_new failed\n";
    state->pulse = monitor;
    destroy_pulse_monitor(state);
    return;
  }

  if (pa_threaded_mainloop_start(monitor->mainloop) < 0) {
    std::cerr << "pa_threaded_mainloop_start failed\n";
    pa_threaded_mainloop_free(monitor->mainloop);
    monitor->mainloop = nullptr;
    state->pulse = monitor;
    destroy_pulse_monitor(state);
    return;
  }

  state->pulse = monitor;

  pa_threaded_mainloop_lock(monitor->mainloop);
  monitor->context = pa_context_new(
      pa_threaded_mainloop_get_api(monitor->mainloop), MPV_AUDIO_CLIENT_NAME);
  if (!monitor->context) {
    pa_threaded_mainloop_unlock(monitor->mainloop);
    std::cerr << "pa_context_new failed\n";
    destroy_pulse_monitor(state);
    return;
  }

  pa_context_set_state_callback(monitor->context, context_state_cb, monitor);
  if (pa_context_connect(monitor->context, nullptr, PA_CONTEXT_NOFLAGS,
                         nullptr) < 0) {
    pa_threaded_mainloop_unlock(monitor->mainloop);
    std::cerr << "pa_context_connect failed: "
              << pa_strerror(pa_context_errno(monitor->context)) << "\n";
    destroy_pulse_monitor(state);
    return;
  }
  pa_threaded_mainloop_unlock(monitor->mainloop);
}

void pulse_handle(struct our_state *state) {
  if (state->pulse_fd >= 0) {
    uint64_t value;
    while (read(state->pulse_fd, &value, sizeof(value)) > 0) {
    }
  }

  if (!state->pulse) {
    return;
  }

  bool active = state->pulse->other_audio_active.load();
  if (state->other_audio_playing == active) {
    return;
  }

  state->other_audio_playing = active;
  if (state->mpv.has_media) {
    mpv_set_muted(&state->mpv, active);
  }
}

void pulse_cleanup(struct our_state *state) {
  destroy_pulse_monitor(state);
}
