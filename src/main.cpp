#include "image.hpp"
#include "wayland.hpp"

int main() {
  struct our_state state;

  if (!wayland_init(&state)) {
    return 1;
  }

  state.video_path =
      "/home/shadow/Pictures/Wallpaper/eyes-of-revenge-moewalls-com.mp4";

  wayland_create_surface(&state);
  wayland_run(&state);
  wayland_cleanup(&state);
  return 0;
}
