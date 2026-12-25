#include "ipc.hpp"
#include "media_state.hpp"
#include "mpv.hpp"
#include "wayland.hpp"

#include <cerrno>
#include <cstring>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

static bool read_all(int fd, void *data, size_t len) {
  auto *p = static_cast<char *>(data);
  size_t done = 0;
  while (done < len) {
    ssize_t n = read(fd, p + done, len - done);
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

static bool write_all(int fd, const void *data, size_t len) {
  const auto *p = static_cast<const char *>(data);
  size_t done = 0;
  while (done < len) {
    ssize_t n = write(fd, p + done, len - done);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    done += static_cast<size_t>(n);
  }
  return true;
}

bool ipc_server_init(struct our_state *state) {
  std::string path = ipc_socket_path();

  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path)) {
    std::cerr << "IPC socket path too long\n";
    return false;
  }
  std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    perror("socket");
    return false;
  }

  unlink(path.c_str());
  if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0) {
    perror("bind");
    close(fd);
    return false;
  }
  chmod(path.c_str(), 0600);

  if (listen(fd, 8) < 0) {
    perror("listen");
    close(fd);
    unlink(path.c_str());
    return false;
  }

  state->ipc_fd = fd;
  return true;
}

void ipc_server_handle(struct our_state *state) {
  int client = accept(state->ipc_fd, nullptr, nullptr);
  if (client < 0) {
    if (errno != EINTR) {
      perror("accept");
    }
    return;
  }

  struct timeval tv{};
  tv.tv_sec = 2;
  setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  struct ipc_request req{};
  bool ok = read_all(client, &req, sizeof(req));
  if (ok && (req.magic != MPV_IPC_MAGIC || req.path_len > 4096 ||
             (req.flags & ~IPC_SET_FLAG_AUDIO) != 0 ||
             (req.command != IPC_SET && req.command != IPC_KILL))) {
    ok = false;
  }

  bool quit = false;
  const char *reply = "error: bad request\n";
  std::string media_path;
  bool audio = (req.flags & IPC_SET_FLAG_AUDIO) != 0;

  if (ok && req.command == IPC_KILL) {
    reply = "ok\n";
    quit = true;
  } else if (ok && req.command == IPC_SET) {
    if (req.path_len == 0 || req.path_len > 4096) {
      ok = false;
    } else {
      media_path.resize(req.path_len);
      ok = read_all(client, media_path.data(), req.path_len);
    }

    if (ok) {
      if (access(media_path.c_str(), R_OK) != 0) {
        reply = "error: file not readable\n";
      } else if (state->mpv_core_handled && !state->mpv_core_ok) {
        reply = "error: mpv init failed\n";
      } else {
        state->pending_media = media_path;
        state->pending_media_audio = audio;
        state->has_pending_media = true;
        media_state_save(media_path.c_str(), audio);
        reply = "ok\n";
      }
    }
  }

  write_all(client, reply, std::strlen(reply));
  close(client);

  if (quit) {
    state->running = false;
  }
}

void ipc_server_cleanup(struct our_state *state) {
  if (state->ipc_fd >= 0) {
    close(state->ipc_fd);
    state->ipc_fd = -1;
  }
  unlink(ipc_socket_path().c_str());
}
