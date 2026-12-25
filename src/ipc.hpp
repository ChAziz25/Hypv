#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>

struct our_state;

static constexpr uint32_t MPV_IPC_MAGIC = 0x4d505651u;

enum ipc_command : uint32_t {
  IPC_SET = 1,
  IPC_KILL = 2,
};

enum ipc_flags : uint32_t {
  IPC_SET_FLAG_AUDIO = 1u << 0,
};

struct ipc_request {
  uint32_t magic;
  uint32_t command;
  uint32_t path_len;
  uint32_t flags;
};

inline std::string ipc_socket_path() {
  const char *runtime_dir = std::getenv("XDG_RUNTIME_DIR");
  if (!runtime_dir || !runtime_dir[0]) {
    return "/tmp/hypv.sock";
  }
  return std::string(runtime_dir) + "/hypv.sock";
}

bool ipc_server_init(struct our_state *state);
void ipc_server_handle(struct our_state *state);
void ipc_server_cleanup(struct our_state *state);
