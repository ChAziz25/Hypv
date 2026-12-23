#include "image.hpp"
#include "wayland.hpp"

int main() {
  struct our_state state;

  if (!wayland_init(&state)) {
    return 1;
  }

  const char *image_path =
      "/home/shadow/Pictures/Wallpaper/wallhaven-jer65q.png";
  if (!load_image(image_path, &state.image)) {
    wayland_cleanup(&state);
    return 1;
  }

  wayland_create_surface(&state);
  wayland_run(&state);
  wayland_cleanup(&state);
  return 0;
}
