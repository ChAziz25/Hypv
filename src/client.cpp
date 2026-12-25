#include "ipc.hpp"

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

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

int main(int argc, char **argv) {
  uint32_t command = 0;
  uint32_t flags = 0;
  std::string path;

  if (argc == 2 && std::strcmp(argv[1], "kill") == 0) {
    command = IPC_KILL;
  } else if (argc >= 3 && std::strcmp(argv[1], "set") == 0) {
    command = IPC_SET;
    bool audio = false;
    bool have_path = false;
    bool end_options = false;

    for (int i = 2; i < argc; ++i) {
      if (!end_options && std::strcmp(argv[i], "--") == 0) {
        end_options = true;
      } else if (!end_options && std::strcmp(argv[i], "--audio") == 0) {
        audio = true;
      } else if (!have_path) {
        path = argv[i];
        have_path = true;
      } else {
        std::cerr << "usage:\n"
                  << "  hypv-ctl set [--audio] <media-path>\n"
                  << "  hypv-ctl kill\n";
        return 2;
      }
    }

    if (!have_path) {
      std::cerr << "usage:\n"
                << "  hypv-ctl set [--audio] <media-path>\n"
                << "  hypv-ctl kill\n";
      return 2;
    }
    if (audio) {
      flags |= IPC_SET_FLAG_AUDIO;
    }

    std::error_code ec;
    std::string raw_path = path;
    path = std::filesystem::absolute(raw_path, ec).string();
    if (ec) {
      std::cerr << "Invalid path: " << raw_path << "\n";
      return 2;
    }
    if (path.size() > 4096) {
      std::cerr << "Path too long\n";
      return 2;
    }
  } else {
    std::cerr << "usage:\n"
              << "  hypv-ctl set [--audio] <media-path>\n"
              << "  hypv-ctl kill\n";
    return 2;
  }

  std::string socket_path = ipc_socket_path();
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (socket_path.size() >= sizeof(addr.sun_path)) {
    std::cerr << "Socket path too long\n";
    return 2;
  }
  std::strncpy(addr.sun_path, socket_path.c_str(), sizeof(addr.sun_path) - 1);

  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    perror("socket");
    return 1;
  }

  if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) <
      0) {
    std::cerr << "Could not connect to daemon (is it running?)\n";
    close(fd);
    return 1;
  }

  struct ipc_request req{};
  req.magic = MPV_IPC_MAGIC;
  req.command = command;
  req.path_len = static_cast<uint32_t>(path.size());
  req.flags = flags;

  if (!write_all(fd, &req, sizeof(req)) ||
      (command == IPC_SET && !write_all(fd, path.data(), path.size()))) {
    std::cerr << "Failed to send request\n";
    close(fd);
    return 1;
  }

  char reply[256] = {};
  ssize_t n = read(fd, reply, sizeof(reply) - 1);
  close(fd);

  if (n <= 0) {
    std::cerr << "No response from daemon\n";
    return 1;
  }

  reply[n] = '\0';
  std::cout << reply;
  return std::strncmp(reply, "ok", 2) == 0 ? 0 : 1;
}
