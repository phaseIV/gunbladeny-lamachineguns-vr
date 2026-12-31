#include "HeadsetScene.h"
#include <EGL/egl.h>
#include <cmath>
#include <cstdio>
#include <vector>

static PFNGLCLIPCONTROLEXTPROC s_clipControl;

bool HeadsetScene::FindClipControl() { return (s_clipControl = (PFNGLCLIPCONTROLEXTPROC) eglGetProcAddress("glClipControlEXT")) != nullptr; }
void HeadsetScene::DepthZeroToOne(bool on) { s_clipControl(GL_LOWER_LEFT_EXT, on ? GL_ZERO_TO_ONE_EXT : GL_NEGATIVE_ONE_TO_ONE_EXT); }

GLuint HeadsetScene::Program(const char *vertex, const char *fragment, const char *defines, bool multiview)
{
  GLuint program = glCreateProgram();
  for (int i = 0; i < 2; i++)
  {
    const char *source[] = {"#version 320 es\n", multiview && !i ? "#extension GL_OVR_multiview2 : require\nlayout(num_views = 2) in;\n#define VIEW int(gl_ViewID_OVR)\n" : "",
      defines, "precision highp float;\nprecision highp int;\nprecision highp usampler2DArray;\nprecision highp usampler2D;\nprecision highp sampler2D;\n", i ? fragment : vertex};
    GLuint shader = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
    glShaderSource(shader, 5, source, nullptr);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2000] = ""; glGetShaderInfoLog(shader, sizeof log, nullptr, log); printf("%s shader (%s): %s\n", i ? "fragment" : "vertex", defines, log); return 0; }
    glAttachShader(program, shader);
    glDeleteShader(shader);
  }
  glLinkProgram(program);
  GLint ok;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) { char log[2000] = ""; glGetProgramInfoLog(program, sizeof log, nullptr, log); printf("link (%s): %s\n", defines, log); return 0; }
  return program;
}

// Into the bound vertex array: two triangles per four vertices
GLuint HeadsetScene::QuadIndices(int quads)
{
  GLuint buffer;
  std::vector<uint32_t> indices(quads * 6);
  static constexpr int corners[] = {1, 0, 2, 2, 0, 3};
  for (size_t i = 0; i < indices.size(); i++) indices[i] = (uint32_t) (i / 6 * 4 + corners[i % 6]);
  glGenBuffers(1, &buffer);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * 4, indices.data(), GL_STATIC_DRAW);
  return buffer;
}

HeadsetScene::EyeBlock HeadsetScene::Eyes(const Eye eyes[2], const StereoSettings &set, int width) const
{
  EyeBlock u = {};
  const float cy = std::cos(set.yaw), sy = std::sin(set.yaw), scale = 1 / set.unitsPerMetre;
  for (int e = 0; e < 2; e++)
  {
    const Eye &eye = eyes[e];
    const float x = eye.quat[0], y = eye.quat[1], z = eye.quat[2], w = eye.quat[3];
    // Rows of the inverse of the eye's orientation
    const float r[3][3] = {
      {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
      {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
      {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)}};
    const float dx = eye.pos[0] - set.seat[0], dy = eye.pos[1] - set.seat[1], dz = eye.pos[2] - set.seat[2];
    // The eye from the seat, in the game's units
    u.position[e][0] = (cy * dx - sy * dz) / scale; u.position[e][1] = dy / scale; u.position[e][2] = (sy * dx + cy * dz) / scale; u.position[e][3] = 0;
    for (int i = 0; i < 3; i++)
    {
      u.rows[e][i * 4 + 0] = (r[i][0] * cy - r[i][2] * sy) * scale;
      u.rows[e][i * 4 + 1] = r[i][1] * scale;
      u.rows[e][i * 4 + 2] = (r[i][0] * sy + r[i][2] * cy) * scale;
      u.rows[e][i * 4 + 3] = 0;
    }
    u.frustum[e][0] = 2 / (eye.tanR - eye.tanL); u.frustum[e][1] = 2 / (eye.tanU - eye.tanD);
    u.frustum[e][2] = (eye.tanR + eye.tanL) / (eye.tanR - eye.tanL); u.frustum[e][3] = (eye.tanU + eye.tanD) / (eye.tanU - eye.tanD);
  }
  return u;
}

float HeadsetScene::Finer(const Eye eyes[2], int width) const
{
  float x, y;
  Screen(x, y);
  return (width / (eyes[0].tanR - eyes[0].tanL)) / (248 / x);
}

void HeadsetScene::PanelPictures(GLuint program, GLuint vao, const GLuint pictures[2], const bool used[2], bool scene, int width, int height)
{
  glViewport(0, 0, width, height);
  glDisable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glDisable(GL_STENCIL_TEST); glDisable(GL_DEPTH_TEST);
  glColorMask(1, 1, 1, 1);
  glClearColor(0, 0, 0, scene ? 0 : 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glBindVertexArray(vao);
  glUseProgram(program);
  glActiveTexture(GL_TEXTURE0);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // premultiplied
  for (int i = scene ? 1 : 0; i < 2; i++)
  {
    if (!used[i]) continue;
    glBindTexture(GL_TEXTURE_2D, pictures[i]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  glDisable(GL_BLEND);
  glBindVertexArray(0);
}
