cmake_minimum_required(VERSION 4.4.4)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
project(mpvpaper-rebuild)

set(CMAKE_CXX_STANDARD 17)

find_package(OpenGL REQUIRED)
find_package(SDL3 REQUIRED)

add_executable(mpvpaper-rebuild
  src/main.cpp
  external/glad/src/glad.c
)

target_include_directories(mpvpaper-rebuild PRIVATE
  external/glad/include
)

target_link_libraries(mpvpaper-rebuild
  OpenGL::GL
  SDL3::SDL3
)
