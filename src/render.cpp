#include "render.hpp"

#include <EGL/egl.h>
#include <glad/glad.h>
#include <iostream>

static const char *vs_src = R"(#version 430 core
uniform vec2 uScale;
out vec2 vUV;
void main() {
  vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  vUV = vec2(p.x, 1.0 - p.y);
  gl_Position = vec4((p * 2.0 - 1.0) * uScale, 0.0, 1.0);
})";

static const char *fs_src = R"(#version 430 core
uniform sampler2D uTex;
in vec2 vUV;
out vec4 color;
void main() { color = texture(uTex, vUV); })";

static GLuint tex = 0;
static GLuint program = 0;
static GLuint vao = 0;
static GLint u_scale = -1;
static GLint u_tex = -1;

static GLuint compile(GLenum type, const char *src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024];
    glGetShaderInfoLog(s, sizeof(log), nullptr, log);
    std::cerr << "Shader error: " << log << "\n";
    glDeleteShader(s);
    return 0;
  }
  return s;
}

bool render_init() {
  if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(eglGetProcAddress))) {
    std::cerr << "Failed to load OpenGL functions\n";
    return false;
  }

  GLuint vs = compile(GL_VERTEX_SHADER, vs_src);
  GLuint fs = compile(GL_FRAGMENT_SHADER, fs_src);
  if (!vs || !fs) {
    return false;
  }

  program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fs);

  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  if (!linked) {
    char log[1024];
    glGetProgramInfoLog(program, sizeof(log), nullptr, log);
    std::cerr << "Link error: " << log << "\n";
    return false;
  }

  u_scale = glGetUniformLocation(program, "uScale");
  u_tex = glGetUniformLocation(program, "uTex");

  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  glGenVertexArrays(1, &vao);
  return true;
}

void render_draw(int screen_w, int screen_h, const struct image &img) {
  if (!program || screen_w <= 0 || screen_h <= 0) {
    return;
  }

  glViewport(0, 0, screen_w, screen_h);
  glClearColor(0.13f, 0.13f, 0.13f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  if (img.width <= 0 || img.height <= 0) {
    return;
  }

  // Tightly packed RGBA8: pitch = img.width * 4 bytes.
  // Default GL_UNPACK_ROW_LENGTH (0) means "row length == width".
  glBindTexture(GL_TEXTURE_2D, tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img.width, img.height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, img.rgba.data());

  float win_aspect = static_cast<float>(screen_w) / screen_h;
  float img_aspect = static_cast<float>(img.width) / img.height;
  float sx = 1.0f, sy = 1.0f;
  if (win_aspect > img_aspect) {
    sx = img_aspect / win_aspect;
  } else {
    sy = win_aspect / img_aspect;
  }

  glUseProgram(program);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glUniform1i(u_tex, 0);
  glUniform2f(u_scale, sx, sy);
  glBindVertexArray(vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void render_cleanup() {
  if (tex) {
    glDeleteTextures(1, &tex);
    tex = 0;
  }
  if (vao) {
    glDeleteVertexArrays(1, &vao);
    vao = 0;
  }
  if (program) {
    glDeleteProgram(program);
    program = 0;
  }
}
