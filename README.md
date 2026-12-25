# hypv

A small Hyprland/Wayland wallpaper daemon powered by **mpv** and **OpenGL**.

`hypv` runs as a background daemon and draws a fullscreen layer-shell surface on
one output. It uses libmpv to play videos, GIFs, and images (PNG/JPG) with
fullscreen cropping, and exposes a tiny CLI, `hypv-ctl`, for switching media at
runtime.

## Features

- Wayland layer-shell background surface with an EGL/OpenGL 4.3 renderer
- Images, GIFs, and videos through mpv with `panscan=1.0` fullscreen crop and looping
- Runtime media switching through `hypv-ctl`
- Fade transition between old and new media, including rapid/interrupted switches
- Audio off by default; opt in per `set` with `--audio`
- Automatic pause while a non-ignored window is on the active Hyprland workspace
- Automatic mute while another application is playing audio
- Remember last media/audio setting across restarts
- Optional `default-media` fallback in config
- Single-monitor by design

## Requirements

A Wayland compositor with `wlr-layer-shell` support (Hyprland is the primary
target), OpenGL 4.3, and the following development dependencies:

- C++17 compiler, CMake, pkg-config
- `wayland-client`, `wayland-egl`, `wayland-protocols`, `wayland-scanner`
- `egl`, `opengl`, `egl-wayland`
- `mpv` (libmpv)
- `libpulse`
- `json-c`
- `libpng`
- `libjpeg`

On Arch Linux:

```sh
sudo pacman -S --needed base-devel cmake pkgconf \
  wayland wayland-protocols egl-wayland libglvnd \
  mpv libpulse json-c libpng libjpeg-turbo
```

GLAD and the layer-shell protocol XML are vendored in the repository under
`external/glad` and `protocols/`.

## Build

```sh
cmake -S . -B build
cmake --build build
```

This produces:

```text
build/hypv
build/hypv-ctl
```

## Install / run

Run the daemon directly:

```sh
./build/hypv
```

On a hybrid NVIDIA system, launch it through `prime-run` (or with
`__NV_PRIME_RENDER_OFFLOAD=1`). A typical wrapper at
`/usr/local/bin/hypv`:

```sh
#!/bin/sh
exec /usr/bin/prime-run /home/your-user/path/to/hypv/build/hypv "$@"
```

Make the CLI available on `PATH`:

```sh
sudo ln -sf /home/your-user/path/to/hypv/build/hypv-ctl /usr/local/bin/hypv-ctl
```

Start it from Hyprland (`hyprland.conf`):

```ini
exec-once = hypv
```

If you use a Lua Hyprland config, use the equivalent `exec_cmd` call.

## CLI

```text
hypv-ctl set [--audio] <media-path>
hypv-ctl kill
```

- `set` loads a file relative to the current directory or by absolute path.
  Any media format supported by mpv works (PNG, JPG, GIF, MP4, WebM, etc.).
- `--audio` enables audio for that media. Without it, the file is loaded muted.
- `kill` asks the daemon to exit cleanly.

Examples:

```sh
hypv-ctl set ~/Pictures/Wallpaper/landscape.jpg
hypv-ctl set --audio ~/Videos/live-wallpaper.mp4
hypv-ctl set ~/Pictures/Wallpaper/loop.gif
hypv-ctl kill
```

## Configuration

Config is read from:

```text
${XDG_CONFIG_HOME:-$HOME/.config}/hypv/config.json
```

All keys are optional:

```json
{
  "ignore-pause": ["kitty"],
  "ignore-mute": ["speech-dispatcher-dummy"],
  "default-media": "~/Pictures/Wallpaper/default.jpg",
  "transition": "fade",
  "transition-duration": 500
}
```

### `ignore-pause`

Array of Hyprland window **classes** that should not pause the wallpaper. When
any other mapped, visible window is on the focused monitor's active workspace
(or active special workspace), playback pauses and resumes when the workspace
is clear.

### `ignore-mute`

Array of PulseAudio/PipeWire application names or process binaries ignored when
checking whether another application is playing audio. `hypv`'s own audio
client name is `hypv` and is always ignored.

### `default-media`

Optional fallback media path used when there is no readable saved state.
Relative paths are resolved relative to the config file directory; `~/` is
expanded to `$HOME`.

### `transition` / `transition-duration`

- `transition`: `"fade"` (default) or `"none"`
- `transition-duration`: milliseconds, default `500`, clamped to `0..60000`

Fade captures the last displayed frame and cross-fades it with the first frame
of the new media. Interrupting an active fade captures the current composite
frame so rapid switches stay smooth. Setting `"transition": "none"` disables
the effect.

## Saved state

The last requested media and its audio flag are saved to:

```text
${XDG_STATE_HOME:-$HOME/.local/state}/hypv/last-media.json
```

On startup, media is selected in this order:

1. Saved media, if readable
2. `default-media` from config, if readable
3. Nothing (blank wallpaper)

## Runtime files

- IPC socket: `${XDG_RUNTIME_DIR}/hypv.sock` (falls back to `/tmp/hypv.sock`)
- Config directory: `~/.config/hypv/`
- State directory: `~/.local/state/hypv/`

## How it works

- The daemon owns the Wayland connection, EGL/OpenGL context, libmpv playback,
  Pulse monitoring, Hyprland IPC, and the control socket.
- `hypv-ctl` only sends a tiny request over the Unix socket.
- mpv core initialization runs asynchronously while the Wayland/EGL surface is
  being created; media loads only after the mpv render context and update
  callback are ready.
- Rendering is driven by mpv frame updates and vsync, with timed redraws during
  an active transition.
- Hyprland events refresh the active-window pause state; Pulse sink-input events
  refresh the other-audio mute state.

## Scope / limitations

- Single monitor only.
- Wayland layer-shell (`wlr-layer-shell`) is required.
- Images, GIFs, and videos all use mpv; there is no separate image decoder
  pipeline in normal operation.
- Portrait/mixed-DPI and multi-output layouts are not handled.
- No config hot-reload, status IPC, or external transition plugins yet.
- Fade is the only built-in transition. BiRefNet/outline-style transitions are
  intentionally left to external projects rather than bundled here.
