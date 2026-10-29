#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <glad/glad.h>

static SDL_Window *window = nullptr;
static SDL_GLContext glc = nullptr;
static int texture_width = 0;
static int texture_height = 0;
static GLuint tex = 0;
static GLuint program = 0, vao = 0;
static GLint u_scale = -1;

#define WINDOW_WIDTH 640
#define WINDOW_HEIGHT 480

static const char *vs_src = R"(#version 430 core
uniform vec2 uScale;
out vec2 vUV;
void main() {
  vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  vUV = vec2(p.x, 1.0 -p.y);
  gl_Position = vec4((p * 2.0 - 1.0) * uScale, 0.0, 1.0);
})";

static const char *fs_src = R"(#version 430 core
uniform sampler2D uTex;
in vec2 vUV;
out vec4 color;
void main() { color = texture(uTex, vUV); })";

static GLuint compile(GLenum type, const char *src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024];
    glGetShaderInfoLog(s, sizeof(log), nullptr, log);
    SDL_Log("Shader error: %s", log);
  }
  return s;
}

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[]) {
  SDL_Surface *loaded = nullptr;
  SDL_Surface *surface = nullptr;

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);

  SDL_SetAppMetadata("mpvpaper-rebuild", "0.1", "com.example.mpvpaper-rebuild");

  if (!SDL_Init(SDL_INIT_VIDEO)) {
    SDL_Log("Couldn't initialize SDL : %s", SDL_GetError());
    return SDL_APP_FAILURE;
  }

  window = SDL_CreateWindow("mpvpaper-rebuild", WINDOW_WIDTH, WINDOW_HEIGHT,
                            SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
  if (!window) {
    SDL_Log("Couldn't create window: %s", SDL_GetError());
    return SDL_APP_FAILURE;
  }

  glc = SDL_GL_CreateContext(window);
  if (!glc) {
    SDL_Log("GL context failed: %s", SDL_GetError());
    return SDL_APP_FAILURE;
  }

  if (!gladLoadGLLoader((GLADloadproc)SDL_GL_GetProcAddress)) {
    SDL_Log("glad failed");
    return SDL_APP_FAILURE;
  }

  SDL_GL_SetSwapInterval(1);
  loaded = SDL_LoadPNG("/home/shadow/Pictures/Screenshot 2026-02-28 at "
                       "23-01-10 All Posts • Instagram.png");
  if (!loaded) {
    SDL_Log("Couldn't load png: %s", SDL_GetError());
    return SDL_APP_FAILURE;
  }

  surface = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
  if (!surface) {
    SDL_Log("Couldn't convert surface: %s", SDL_GetError());
    return SDL_APP_FAILURE;
  }
  SDL_DestroySurface(loaded);

  texture_width = surface->w;
  texture_height = surface->h;

  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);

  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  glPixelStorei(GL_UNPACK_ROW_LENGTH, surface->pitch / 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, texture_width, texture_height, 0,
               GL_RGBA, GL_UNSIGNED_BYTE, surface->pixels);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

  SDL_DestroySurface(surface);
  SDL_Log("texture %d: %dx%d, glError=%u", tex, texture_width, texture_height,
          glGetError());

  GLuint vs = compile(GL_VERTEX_SHADER, vs_src);
  GLuint fs = compile(GL_FRAGMENT_SHADER, fs_src);
  program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fs);

  u_scale = glGetUniformLocation(program, "uScale");
  glGenVertexArrays(1, &vao);

  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event) {
  if (event->type == SDL_EVENT_QUIT) {
    return SDL_APP_SUCCESS;
  }
  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void *appstate) {
  int w, h;
  SDL_GetWindowSizeInPixels(window, &w, &h);
  glViewport(0, 0, w, h);

  glClearColor(0.13f, 0.13f, 0.13f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  float win_aspect = (float)w / h;
  float img_aspect = (float)texture_width / texture_height;
  float sx = 1.0f, sy = 1.0f;
  if (win_aspect > img_aspect)
    sx = img_aspect / win_aspect;
  else
    sy = win_aspect / img_aspect;

  glUseProgram(program);
  glUniform2f(u_scale, sx, sy);
  glBindTexture(GL_TEXTURE_2D, tex);
  glBindVertexArray(vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  SDL_GL_SwapWindow(window);
  return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result) {
  if (glc)
    SDL_GL_DestroyContext(glc);
  glDeleteTextures(1, &tex);
  glDeleteVertexArrays(1, &vao);
  glDeleteProgram(program);
}
