cmake_minimum_required(VERSION 4.4.4)

project(mpvpaper-rebuild)

set(CMAKE_CXX_STANDARD 17)

find_package(OpenGL REQUIRED)
find_package(SDL3 REQUIRED)

add_executable(mpvpaper-rebuild
  src/main.cpp
)

target_link_libraries(mpvpaper-rebuild
  OpenGL::GL
  SDL3::SDL3
)
