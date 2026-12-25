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

static const char *overlay_vs_src = R"(#version 430 core
out vec2 vUV;
void main() {
  vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  vUV = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";

static const char *overlay_fs_src = R"(#version 430 core
uniform sampler2D uTex;
uniform float uAlpha;
in vec2 vUV;
out vec4 color;
void main() {
  vec4 c = texture(uTex, vUV);
  color = vec4(c.rgb, uAlpha);
})";

static GLuint tex = 0;
static GLuint program = 0;
static GLuint vao = 0;
static GLint u_scale = -1;
static GLint u_tex = -1;

static GLuint overlay_program = 0;
static GLint u_overlay_tex = -1;
static GLint u_overlay_alpha = -1;

static GLuint snapshot_tex = 0;
static GLuint snapshot_fbo = 0;
static int snapshot_w = 0;
static int snapshot_h = 0;
static bool snapshot_valid = false;

static GLuint capture_tex = 0;
static GLuint capture_fbo = 0;
static int capture_w = 0;
static int capture_h = 0;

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

static GLuint link_program(const char *vs_src, const char *fs_src) {
  GLuint vs = compile(GL_VERTEX_SHADER, vs_src);
  GLuint fs = compile(GL_FRAGMENT_SHADER, fs_src);
  if (!vs || !fs) {
    if (vs) {
      glDeleteShader(vs);
    }
    if (fs) {
      glDeleteShader(fs);
    }
    return 0;
  }

  GLuint p = glCreateProgram();
  glAttachShader(p, vs);
  glAttachShader(p, fs);
  glLinkProgram(p);
  glDeleteShader(vs);
  glDeleteShader(fs);

  GLint linked = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &linked);
  if (!linked) {
    char log[1024];
    glGetProgramInfoLog(p, sizeof(log), nullptr, log);
    std::cerr << "Link error: " << log << "\n";
    glDeleteProgram(p);
    return 0;
  }
  return p;
}

bool render_init() {
  if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(eglGetProcAddress))) {
    std::cerr << "Failed to load OpenGL functions\n";
    return false;
  }

  program = link_program(vs_src, fs_src);
  if (!program) {
    return false;
  }

  u_scale = glGetUniformLocation(program, "uScale");
  u_tex = glGetUniformLocation(program, "uTex");

  overlay_program = link_program(overlay_vs_src, overlay_fs_src);
  if (!overlay_program) {
    return false;
  }
  u_overlay_tex = glGetUniformLocation(overlay_program, "uTex");
  u_overlay_alpha = glGetUniformLocation(overlay_program, "uAlpha");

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

  glUseProgram(program);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glUniform1i(u_tex, 0);
  glUniform2f(u_scale, sx, sy);
  glBindVertexArray(vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

bool render_snapshot_begin(int width, int height) {
  if (!overlay_program || width <= 0 || height <= 0) {
    return false;
  }
  if (capture_fbo) {
    glDeleteFramebuffers(1, &capture_fbo);
    capture_fbo = 0;
  }
  if (capture_tex) {
    glDeleteTextures(1, &capture_tex);
    capture_tex = 0;
  }

  glGenTextures(1, &capture_tex);
  glBindTexture(GL_TEXTURE_2D, capture_tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);

  glGenFramebuffers(1, &capture_fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, capture_fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         capture_tex, 0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    std::cerr << "Snapshot framebuffer is incomplete\n";
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &capture_fbo);
    capture_fbo = 0;
    glDeleteTextures(1, &capture_tex);
    capture_tex = 0;
    return false;
  }

  capture_w = width;
  capture_h = height;
  glViewport(0, 0, width, height);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  return true;
}

unsigned int render_snapshot_target_fbo() { return capture_fbo; }

void render_snapshot_end(int width, int height, bool blend_existing,
                         float existing_alpha) {
  if (!capture_fbo) {
    return;
  }

  glBindFramebuffer(GL_FRAMEBUFFER, capture_fbo);
  glViewport(0, 0, width, height);
  if (blend_existing && snapshot_valid && existing_alpha > 0.0f) {
    render_draw_snapshot(width, height, existing_alpha);
  }

  if (snapshot_fbo) {
    glDeleteFramebuffers(1, &snapshot_fbo);
  }
  if (snapshot_tex) {
    glDeleteTextures(1, &snapshot_tex);
  }
  snapshot_tex = capture_tex;
  snapshot_fbo = capture_fbo;
  snapshot_w = capture_w;
  snapshot_h = capture_h;
  snapshot_valid = true;

  capture_tex = 0;
  capture_fbo = 0;
  capture_w = 0;
  capture_h = 0;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void render_draw_snapshot(int screen_w, int screen_h, float alpha) {
  if (!overlay_program || !snapshot_valid || screen_w <= 0 || screen_h <= 0) {
    return;
  }
  if (alpha <= 0.0f) {
    return;
  }
  if (alpha > 1.0f) {
    alpha = 1.0f;
  }

  glViewport(0, 0, screen_w, screen_h);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glUseProgram(overlay_program);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, snapshot_tex);
  glUniform1i(u_overlay_tex, 0);
  glUniform1f(u_overlay_alpha, alpha);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisable(GL_BLEND);
  glUseProgram(0);
}

void render_snapshot_release() {
  if (snapshot_fbo) {
    glDeleteFramebuffers(1, &snapshot_fbo);
    snapshot_fbo = 0;
  }
  if (snapshot_tex) {
    glDeleteTextures(1, &snapshot_tex);
    snapshot_tex = 0;
  }
  snapshot_w = 0;
  snapshot_h = 0;
  snapshot_valid = false;
}

void render_cleanup() {
  render_snapshot_release();
  if (capture_fbo) {
    glDeleteFramebuffers(1, &capture_fbo);
    capture_fbo = 0;
  }
  if (capture_tex) {
    glDeleteTextures(1, &capture_tex);
    capture_tex = 0;
  }
  if (tex) {
    glDeleteTextures(1, &tex);
    tex = 0;
  }
  if (vao) {
    glDeleteVertexArrays(1, &vao);
    vao = 0;
  }
  if (overlay_program) {
    glDeleteProgram(overlay_program);
    overlay_program = 0;
  }
  if (program) {
    glDeleteProgram(program);
    program = 0;
  }
}
