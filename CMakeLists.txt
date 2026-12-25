cmake_minimum_required(VERSION 4.4.4)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
project(hypv)

set(CMAKE_CXX_STANDARD 17)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WAYLAND_EGL REQUIRED IMPORTED_TARGET wayland-egl)
pkg_check_modules(EGL REQUIRED IMPORTED_TARGET egl)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse)
pkg_check_modules(JSONC REQUIRED IMPORTED_TARGET json-c)

find_package(OpenGL REQUIRED)
find_package(PNG REQUIRED)
find_package(JPEG REQUIRED)
find_package(Threads REQUIRED)

find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

set(WLR_LAYER_SHELL_XML
  ${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-layer-shell-unstable-v1.xml)
set(GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GENERATED_DIR})

set(WLR_LAYER_SHELL_HEADER
  ${GENERATED_DIR}/wlr-layer-shell-unstable-v1-client-protocol.h)
set(WLR_LAYER_SHELL_CODE
  ${GENERATED_DIR}/wlr-layer-shell-unstable-v1-protocol.c)

add_custom_command(
  OUTPUT ${WLR_LAYER_SHELL_HEADER} ${WLR_LAYER_SHELL_CODE}
  COMMAND ${WAYLAND_SCANNER} client-header
          ${WLR_LAYER_SHELL_XML} ${WLR_LAYER_SHELL_HEADER}
  COMMAND ${WAYLAND_SCANNER} private-code
          ${WLR_LAYER_SHELL_XML} ${WLR_LAYER_SHELL_CODE}
  DEPENDS ${WLR_LAYER_SHELL_XML}
  COMMENT "Generating wlr-layer-shell protocol files"
  VERBATIM
)

pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
set(XDG_SHELL_XML ${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml)
set(XDG_SHELL_HEADER ${GENERATED_DIR}/xdg-shell-client-protocol.h)
set(XDG_SHELL_CODE ${GENERATED_DIR}/xdg-shell-protocol.c)

add_custom_command(
  OUTPUT ${XDG_SHELL_HEADER} ${XDG_SHELL_CODE}
  COMMAND ${WAYLAND_SCANNER} client-header
          ${XDG_SHELL_XML} ${XDG_SHELL_HEADER}
  COMMAND ${WAYLAND_SCANNER} private-code
          ${XDG_SHELL_XML} ${XDG_SHELL_CODE}
  DEPENDS ${XDG_SHELL_XML}
  COMMENT "Generating xdg-shell protocol files"
  VERBATIM
)

add_executable(hypv
  src/main.cpp
  src/image.cpp
  src/render.cpp
  src/config.cpp
  src/media_state.cpp
  src/mpv.cpp
  src/ipc_server.cpp
  src/hyprland.cpp
  src/pulse.cpp
  src/wayland.cpp
  external/glad/src/glad.c
  ${WLR_LAYER_SHELL_HEADER}
  ${WLR_LAYER_SHELL_CODE}
  ${XDG_SHELL_HEADER}
  ${XDG_SHELL_CODE}
)

add_executable(hypv-ctl
  src/client.cpp
)

target_include_directories(hypv PRIVATE
  external/glad/include
  ${GENERATED_DIR}
)

target_link_libraries(hypv
  PkgConfig::WAYLAND_CLIENT
  PkgConfig::WAYLAND_EGL
  PkgConfig::EGL
  PkgConfig::MPV
  PkgConfig::PULSE
  PkgConfig::JSONC
  OpenGL::GL
  PNG::PNG
  JPEG::JPEG
  Threads::Threads
)
