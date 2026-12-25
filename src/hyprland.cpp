#include "hyprland.hpp"
#include "mpv.hpp"
#include "wayland.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <json-c/json.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static std::string hypr_socket_path(const char *name) {
  const char *runtime_dir = std::getenv("XDG_RUNTIME_DIR");
  const char *signature = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
  if (!runtime_dir || !runtime_dir[0] || !signature || !signature[0]) {
    return {};
  }
  return std::string(runtime_dir) + "/hypr/" + signature + "/" + name;
}

static int connect_unix(const std::string &path) {
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path)) {
    return -1;
  }
  std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return -1;
  }
  if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) <
      0) {
    close(fd);
    return -1;
  }
  return fd;
}

static bool set_nonblocking(int fd) {
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static bool write_all(int fd, const char *data, size_t len) {
  size_t done = 0;
  while (done < len) {
    ssize_t n = write(fd, data + done, len - done);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    if (n == 0) {
      return false;
    }
    done += static_cast<size_t>(n);
  }
  return true;
}

static bool query_hyprland(const char *command, std::string *response) {
  std::string path = hypr_socket_path(".socket.sock");
  if (path.empty()) {
    return false;
  }

  int fd = connect_unix(path);
  if (fd < 0) {
    return false;
  }

  if (!write_all(fd, command, std::strlen(command))) {
    close(fd);
    return false;
  }
  shutdown(fd, SHUT_WR);

  response->clear();
  struct pollfd pfd{};
  pfd.fd = fd;
  pfd.events = POLLIN;

  while (true) {
    int ret = poll(&pfd, 1, 100);
    if (ret < 0) {
      if (errno == EINTR) {
        continue;
      }
      close(fd);
      return false;
    }
    if (ret == 0) {
      close(fd);
      return false;
    }

    char buf[4096];
    ssize_t n = read(fd, buf, sizeof(buf));
    if (n > 0) {
      response->append(buf, static_cast<size_t>(n));
      if (response->size() > 512 * 1024) {
        close(fd);
        return false;
      }
    } else if (n == 0) {
      break;
    } else if (errno == EINTR) {
      continue;
    } else {
      close(fd);
      return false;
    }
  }
  close(fd);
  return true;
}

static std::string get_string(json_object *object, const char *key) {
  json_object *value = nullptr;
  if (!object || !json_object_is_type(object, json_type_object) ||
      !json_object_object_get_ex(object, key, &value) ||
      !json_object_is_type(value, json_type_string)) {
    return {};
  }
  return json_object_get_string(value);
}

static bool get_bool(json_object *object, const char *key, bool fallback) {
  json_object *value = nullptr;
  if (!object || !json_object_is_type(object, json_type_object) ||
      !json_object_object_get_ex(object, key, &value) ||
      !json_object_is_type(value, json_type_boolean)) {
    return fallback;
  }
  return json_object_get_boolean(value);
}

static std::string get_workspace_name(json_object *window) {
  json_object *workspace = nullptr;
  if (!window || !json_object_is_type(window, json_type_object) ||
      !json_object_object_get_ex(window, "workspace", &workspace)) {
    return {};
  }
  return get_string(workspace, "name");
}

static bool has_non_ignored_window_on_workspace(struct our_state *state,
                                                const std::string &workspace,
                                                bool *found) {
  *found = false;
  std::string response;
  if (!query_hyprland("j/clients", &response)) {
    return false;
  }

  json_object *root = json_tokener_parse(response.c_str());
  if (!root || !json_object_is_type(root, json_type_array)) {
    if (root) {
      json_object_put(root);
    }
    return false;
  }

  size_t count = json_object_array_length(root);
  for (size_t i = 0; i < count && !*found; ++i) {
    json_object *client = json_object_array_get_idx(root, i);
    if (!json_object_is_type(client, json_type_object)) {
      continue;
    }
    if (!get_bool(client, "mapped", true) ||
        get_bool(client, "hidden", false)) {
      continue;
    }
    if (get_workspace_name(client) != workspace) {
      continue;
    }

    std::string window_class = get_string(client, "class");
    if (state->config.ignore_pause.find(window_class) ==
        state->config.ignore_pause.end()) {
      *found = true;
    }
  }

  json_object_put(root);
  return true;
}

static bool query_current_workspace(std::string *workspace) {
  std::string response;
  if (!query_hyprland("j/monitors", &response)) {
    return false;
  }

  json_object *root = json_tokener_parse(response.c_str());
  if (!root || !json_object_is_type(root, json_type_array)) {
    if (root) {
      json_object_put(root);
    }
    return false;
  }

  bool ok = false;
  size_t count = json_object_array_length(root);
  for (size_t i = 0; i < count; ++i) {
    json_object *monitor = json_object_array_get_idx(root, i);
    if (!json_object_is_type(monitor, json_type_object) ||
        !get_bool(monitor, "focused", false)) {
      continue;
    }

    json_object *special = nullptr;
    if (json_object_object_get_ex(monitor, "specialWorkspace", &special)) {
      std::string special_name = get_string(special, "name");
      if (!special_name.empty()) {
        *workspace = special_name;
        ok = true;
        break;
      }
    }

    json_object *active = nullptr;
    if (json_object_object_get_ex(monitor, "activeWorkspace", &active)) {
      std::string active_name = get_string(active, "name");
      if (!active_name.empty()) {
        *workspace = active_name;
        ok = true;
        break;
      }
    }
  }

  json_object_put(root);
  return ok;
}

static bool query_has_active_window(struct our_state *state,
                                    bool *has_active_window) {
  std::string workspace;
  if (!query_current_workspace(&workspace)) {
    return false;
  }
  return has_non_ignored_window_on_workspace(state, workspace,
                                             has_active_window);
}

static void apply_active_window(struct our_state *state,
                                bool has_active_window) {
  if (state->has_active_window == has_active_window) {
    return;
  }
  state->has_active_window = has_active_window;

  if (state->mpv.has_media) {
    mpv_set_paused(&state->mpv, has_active_window);
  }
}

static void refresh_active_window(struct our_state *state) {
  bool has_active_window = false;
  if (query_has_active_window(state, &has_active_window)) {
    apply_active_window(state, has_active_window);
  }
}

static bool event_needs_refresh(const std::string &event) {
  return event == "activewindow" || event == "activewindowv2" ||
         event == "workspace" || event == "workspacev2" ||
         event == "focusedmon" || event == "focusedmonv2" ||
         event == "openwindow" || event == "closewindow" ||
         event == "movewindow" || event == "movewindowv2" ||
         event == "fullscreen" || event == "fullscreenState" ||
         event == "activespecial" || event == "activespecialv2" ||
         event == "monitoradded" || event == "monitoraddedv2" ||
         event == "monitorremoved" || event == "monitorremovedv2";
}

static void handle_event_line(struct our_state *state,
                              const std::string &line) {
  size_t separator = line.find(">>");
  std::string event =
      separator == std::string::npos ? line : line.substr(0, separator);
  if (event_needs_refresh(event)) {
    refresh_active_window(state);
  }
}

static void process_buffered_events(struct our_state *state) {
  size_t pos = 0;
  while ((pos = state->hypr_buffer.find('\n')) != std::string::npos) {
    std::string line = state->hypr_buffer.substr(0, pos);
    state->hypr_buffer.erase(0, pos + 1);
    handle_event_line(state, line);
  }
}

void hyprland_init(struct our_state *state) {
  if (state->hypr_fd >= 0) {
    return;
  }

  std::string path = hypr_socket_path(".socket2.sock");
  if (path.empty()) {
    return;
  }

  int fd = connect_unix(path);
  if (fd < 0) {
    std::cerr << "Could not connect to Hyprland event socket; "
                 "window pause disabled\n";
    return;
  }
  if (!set_nonblocking(fd)) {
    std::cerr << "Could not make Hyprland event socket nonblocking\n";
    close(fd);
    return;
  }

  state->hypr_fd = fd;
  state->hypr_buffer.clear();
  refresh_active_window(state);
}

void hyprland_handle(struct our_state *state) {
  if (state->hypr_fd < 0) {
    return;
  }

  char buf[4096];
  for (;;) {
    ssize_t n = read(state->hypr_fd, buf, sizeof(buf));
    if (n > 0) {
      state->hypr_buffer.append(buf, static_cast<size_t>(n));
      if (state->hypr_buffer.size() > 256 * 1024) {
        state->hypr_buffer.clear();
      }
      process_buffered_events(state);
    } else if (n == 0) {
      close(state->hypr_fd);
      state->hypr_fd = -1;
      state->hypr_buffer.clear();
      return;
    } else if (errno == EINTR) {
      continue;
    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
      return;
    } else {
      close(state->hypr_fd);
      state->hypr_fd = -1;
      state->hypr_buffer.clear();
      return;
    }
  }
}

void hyprland_cleanup(struct our_state *state) {
  if (state->hypr_fd >= 0) {
    close(state->hypr_fd);
    state->hypr_fd = -1;
  }
  state->hypr_buffer.clear();
  state->has_active_window = false;
}
