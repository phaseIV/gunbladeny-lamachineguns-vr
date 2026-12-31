#include "SpaceScene.h"
#include "SpaceShaders.h"
#include "StereoShaders.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>

#ifndef GL_FRAMEBUFFER_SRGB_EXT
#define GL_FRAMEBUFFER_SRGB_EXT 0x8DB9
#endif

static double Now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static constexpr int SheetLevels = 9;
static const struct { GLenum format, type; int height; } s_tables[] = {   // 256 entries a row
  {GL_R8UI, GL_UNSIGNED_BYTE, 128}, {GL_R16UI, GL_UNSIGNED_SHORT, 96}, {GL_R16UI, GL_UNSIGNED_SHORT, 32}, {GL_R8UI, GL_UNSIGNED_BYTE, 1}};

static GLuint Texture(int levels, GLenum format, int width, int height, GLenum filter)
{
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexStorage2D(GL_TEXTURE_2D, levels, format, width, height);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, levels > 1 ? GL_NEAREST_MIPMAP_NEAREST : filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return t;
}

bool SpaceScene::Init(CModel2 &machine)
{
  machine.Video3D().KeepOutside(true);
  // 2x2 texels in one, the sheet of 2048x1024 with its mip levels
  for (GLuint &t : m_sheets) t = Texture(SheetLevels + 1, GL_R16UI, 1024, 512, GL_NEAREST);
  for (Slot &s : m_slots)
  {
    glGenBuffers(1, &s.polygons); glGenBuffers(1, &s.list);
    for (int i = 0; i < Tables; i++) s.tables[i] = Texture(1, s_tables[i].format, 256, s_tables[i].height, GL_NEAREST);
    for (GLuint &t : s.picture)
    {
      t = Texture(1, GL_RGBA8, 496, 384, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);    // 0xAARRGGBB
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
    }
  }
  return glGetError() == GL_NO_ERROR;
}

// As CModel1Render::UploadModel2Sheet()
void SpaceScene::UploadSheet(int sheet, const uint32_t *ram)
{
  const uint16_t *ram16 = (const uint16_t *) ram;
  glBindTexture(GL_TEXTURE_2D, m_sheets[sheet]);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 512);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 512, GL_RED_INTEGER, GL_UNSIGNED_SHORT, ram16);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 512, 0, 512, 512, GL_RED_INTEGER, GL_UNSIGNED_SHORT, ram16 + 512 * 512);
  for (int level = 1; level <= SheetLevels; level++)
  {
    const int w = 1024 >> level, h = 512 >> level;
    glTexSubImage2D(GL_TEXTURE_2D, level, 0, 0, w, h, GL_RED_INTEGER, GL_UNSIGNED_SHORT, ram16 + (1024 - h) * 512 + (512 - w));
  }
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
}

void SpaceScene::Pack(Slot &slot)
{
  Stats &stats = slot.stats = {};
  m_packed.resize(std::max<size_t>(m_polygons.size(), 1) * PolygonWords);
  for (auto &l : m_list) l.clear();
  std::vector<float> depths;
  bool any = false;
  for (size_t i = 0; i < m_polygons.size(); i++)
  {
    const auto &p = m_polygons[i];
    uint32_t *w = &m_packed[i * PolygonWords];
    for (int c = 0; c < 4; c++, w += 5) { memcpy(w, p.corner[c], 12); memcpy(w + 3, p.uv[c], 8); }
    memcpy(w, p.centre, 8);
    memcpy(w + 2, p.clip, 8);
    w[4] = p.header01; w[5] = p.header23; w[6] = p.lumaLod;
    const bool cut = p.header01 >> 13 & 1, textured = p.header01 >> 14 & 1, checkered = p.header01 >> 15 & 1;
    const bool window = p.clip[0] > 0 || p.clip[1] > 0 || p.clip[2] < 495 || p.clip[3] < 383;
    bool bent = false;
    if (textured && p.corners == 4)
    {
      // Is the texture what the plane through three corners says at the fourth? If so the GPU's way is the same.
      // corner 3 = 0 + s (1 - 0) + t (2 - 0), by least squares
      double a[3], b[3], c[3], aa = 0, ab = 0, bb = 0, ac = 0, bc = 0;
      for (int k = 0; k < 3; k++)
      {
        const double unit = k < 2 ? 1 / 600.0 : 1;
        a[k] = (p.corner[1][k] - p.corner[0][k]) * unit; b[k] = (p.corner[2][k] - p.corner[0][k]) * unit; c[k] = (p.corner[3][k] - p.corner[0][k]) * unit;
        aa += a[k] * a[k]; ab += a[k] * b[k]; bb += b[k] * b[k]; ac += a[k] * c[k]; bc += b[k] * c[k];
      }
      const double d = aa * bb - ab * ab;
      if (d > 1e-9 * aa * bb)
      {
        const double s = (ac * bb - bc * ab) / d, t = (bc * aa - ac * ab) / d;
        for (int k = 0; k < 2; k++)
          bent |= std::fabs(p.uv[3][k] - p.uv[0][k] - s * (p.uv[1][k] - p.uv[0][k]) - t * (p.uv[2][k] - p.uv[0][k])) > 0.25;   // texels
      }
    }
    w[7] = p.single | p.rear << 1 | bent << 2 | window << 3;
    any |= !p.outside;
    stats.bent += bent;
    stats.layer1 += p.outside;
    depths.push_back(std::fabs(p.corner[0][2]));
    if (cut && !textured) continue;     // draws nothing
    m_list[checkered ? Blended : cut || window ? Contour : Plain].push_back((uint32_t) i);
  }
  m_all.clear();
  for (int k = 0; k < Kinds; k++) { slot.count[k] = (int) m_list[k].size(); m_all.insert(m_all.end(), m_list[k].begin(), m_list[k].end()); }
  slot.total = (int) m_polygons.size();
  slot.scene = any && !m_hidden;
  stats.quads = (unsigned) m_all.size(); stats.translucent = slot.count[Blended];
  for (int k : slot.count) stats.batches += k > 0;
  std::sort(depths.begin(), depths.end());
  if (!depths.empty()) for (int i = 0; i < 3; i++) stats.depth[i] = depths[depths.size() * (i * 4 + 1) / 10];
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, slot.polygons);
  glBufferData(GL_SHADER_STORAGE_BUFFER, m_packed.size() * 4, m_packed.data(), GL_STREAM_DRAW);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, slot.list);
  glBufferData(GL_SHADER_STORAGE_BUFFER, std::max<size_t>(m_all.size(), 1) * 4, m_all.empty() ? nullptr : m_all.data(), GL_STREAM_DRAW);
}

void SpaceScene::Capture(CModel2 &machine)
{
  Slot *slot;
  {
    // Not the newest one, and not one the headset may still be drawing
    std::lock_guard<std::mutex> lock(m_slotMutex);
    do slot = &m_slots[m_writing = (m_writing + 1) % 4]; while (slot == m_latest || slot == m_shown || slot == m_shownBefore);
  }
  const double t0 = Now();
  machine.Video3D().BuildSpace(m_polygons);   // without new ones the last stay, as on the arcade
  const double t1 = Now();
  Pack(*slot);
  const double t2 = Now();

  const auto &memory = machine.VideoMemory();
  const uint32_t *sheets[2] = {memory.textureRAM0, memory.textureRAM1};
  for (int i = 0; i < 2; i++) if (memory.textureDirty[i]) { UploadSheet(i, sheets[i]); memory.textureDirty[i] = false; slot->stats.waiting++; }
  const void *tables[Tables] = {memory.lumaRAM, memory.colorXlat, memory.paletteRAM, memory.gamma};
  for (int i = 0; i < Tables; i++)
  {
    glBindTexture(GL_TEXTURE_2D, slot->tables[i]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, s_tables[i].height, GL_RED_INTEGER, s_tables[i].type, tables[i]);
  }
  for (int i = 0; i < 2; i++)
  {
    const uint32_t *p = machine.Picture(i);
    slot->used[i] = p && (i == 0 || std::any_of(p, p + 496 * 384, [](uint32_t c) { return c >> 24; }));
    if (!slot->used[i]) continue;
    glBindTexture(GL_TEXTURE_2D, slot->picture[i]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 496, 384, GL_RGBA, GL_UNSIGNED_BYTE, p);
  }
  slot->stats.frame = ++m_frame;
  slot->stats.build = t1 - t0; slot->stats.pack = t2 - t1; slot->stats.upload = Now() - t2;
  if (slot->ready) glDeleteSync(slot->ready);
  slot->ready = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  glFlush();
  std::lock_guard<std::mutex> lock(m_slotMutex);
  m_latest = slot;
}

// ---------------------------------------------------------------------------------------------------------------------
// Headset thread

bool SpaceScene::CreateDrawing(const char *extra)
{
  if (!FindClipControl()) return false;
  static const char *defines[Kinds] = {"#define PLAIN\n", "", "#define BLENDED\n"};
  for (int k = 0; k < Kinds; k++)
    if (!(m_programs[k] = Program(s_spaceVertex, s_spaceFragment, (std::string(defines[k]) + extra).c_str(), true))) return false;
  m_backdropProgram = Program(s_spaceBackdropVertex, s_spaceBackdropFragment, "", true);
  m_panelProgram = Program(s_panelVertex, s_panelFragment, "", false);
  if (!m_vao)
  {
    glGenVertexArrays(1, &m_vao);
    glBindVertexArray(m_vao);
    m_indices = QuadIndices(MaxPolygons);
    glBindVertexArray(0);
    glGenBuffers(1, &m_eyes);
  }
  return m_backdropProgram && m_panelProgram;
}

bool SpaceScene::Latest()
{
  std::lock_guard<std::mutex> lock(m_slotMutex);
  if (!m_latest) return false;
  if (m_latest != m_shown)
  {
    m_shownBefore = m_shown;
    m_shown = m_latest;
    glWaitSync(m_shown->ready, 0, GL_TIMEOUT_IGNORED);
    stats = m_shown->stats;
  }
  return true;
}

void SpaceScene::Draw(const Eye eyes[2], const StereoSettings &set, int width, int height)
{
  const Slot &s = *m_shown;
  EyeBlock u = Eyes(eyes, set, width);
  u.detail[0] = -128 * std::log2(std::max(Finer(eyes, width), 1.0f)) * set.textureDetail;
  u.detail[1] = (float) s.total + 1;
  Screen(u.detail[2], u.detail[3]);
  glBindBuffer(GL_UNIFORM_BUFFER, m_eyes);
  glBufferData(GL_UNIFORM_BUFFER, sizeof u, &u, GL_STREAM_DRAW);

  glViewport(0, 0, width, height);
  glDisable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glDisable(GL_STENCIL_TEST); glDisable(GL_DEPTH_TEST);
  glColorMask(1, 1, 1, 1); glDepthMask(GL_TRUE); glStencilMask(0xff);
  DepthZeroToOne(true);
  glClearColor(0, 0, 0, 1); glClearDepthf(0); glClearStencil(0);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  glBindVertexArray(m_vao);
  glBindBufferBase(GL_UNIFORM_BUFFER, 0, m_eyes);
  drawnQuads = 0;
  if (s.scene)
  {
    glActiveTexture(GL_TEXTURE0);
    if (s.used[0])
    {
      glUseProgram(m_backdropProgram);
      glBindTexture(GL_TEXTURE_2D, s.picture[0]);
      glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    for (int i = 0; i < 2 + Tables; i++) { glActiveTexture(GL_TEXTURE0 + i); glBindTexture(GL_TEXTURE_2D, i < 2 ? m_sheets[i] : s.tables[i - 2]); }
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, s.polygons);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, s.list);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    size_t first = 0;
    for (int k = 0; k < Kinds; first += s.count[k++])
    {
      if (!s.count[k] || leaveOut >> k & 1) continue;
      if (k == Blended)
      {
        // In the arcade's order, the first at each pixel
        glEnable(GL_BLEND); glEnable(GL_STENCIL_TEST);
        glDepthMask(GL_FALSE);
        // The eye adds the light of a checkerboard's pixels: half of each is brighter than halfway between the two
        // values. With this the GPU blends light and stores values again (the target is sRGB).
        glEnable(GL_FRAMEBUFFER_SRGB_EXT);
        glStencilFunc(GL_EQUAL, 0, 1);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
      }
      glUseProgram(m_programs[k]);
      if (k == Blended) glUniform1f(0, set.seeThrough);
      glDrawElements(GL_TRIANGLES, s.count[k] * 6, GL_UNSIGNED_INT, (void *) (first * 24));
      drawnQuads += s.count[k];
    }
  }
  glActiveTexture(GL_TEXTURE0);
  glDisable(GL_BLEND); glDisable(GL_STENCIL_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_FRAMEBUFFER_SRGB_EXT);
  glDepthMask(GL_TRUE);
  DepthZeroToOne(false);
  glBindVertexArray(0);
}

void SpaceScene::DrawPanel(int width, int height)
{
  PanelPictures(m_panelProgram, m_vao, m_shown->picture, m_shown->used, m_shown->scene, width, height);
}
