#include "StereoScene.h"
#include "StereoShaders.h"
#include <EGL/egl.h>
#include <algorithm>
#include <chrono>
#include <cmath>

using New3D::FVertex;

static constexpr int QuadWords = 42;  // per vertex position, normal, texture coordinates, shade; then face normal, colour, NP, flags
static constexpr uint32_t DynamicQuad = 0x80000000u;

static double Now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

StereoScene::StereoScene(const Util::Config::Node &config, const std::string &game, Layers2D *layers) : CNew3D(config, game), m_layers(layers)
{
  m_cullNothing = true;
}

Result StereoScene::Init(unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned)
{
  while (glGetError()) {}   // New3D's own shaders are for desktop GL and not used

  // Viewports in the game's own pixels: Draw() does the rest
  m_xOffs = m_yOffs = 0;
  m_xRes = m_totalXRes = 496; m_yRes = m_totalYRes = 384;
  m_xRatio = m_yRatio = 1;

  glGenTextures(1, &m_sheets);
  glBindTexture(GL_TEXTURE_2D_ARRAY, m_sheets);
  glTexStorage3D(GL_TEXTURE_2D_ARRAY, 11, GL_R16UI, 2048, 1024, 2);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);

  glGenBuffers(1, &m_rom);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_rom);
  const GLsizeiptr romSize = (GLsizeiptr) MAX_ROM_VERTS / 4 * QuadWords * 4;
  if (auto storage = (PFNGLBUFFERSTORAGEEXTPROC) eglGetProcAddress("glBufferStorageEXT"))
  {
    // Mapped for good, see RenderFrame()
    const GLbitfield how = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT_EXT | GL_MAP_COHERENT_BIT_EXT;
    storage(GL_SHADER_STORAGE_BUFFER, romSize, nullptr, how);
    m_romMemory = (uint8_t *) glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, romSize, how);
  }
  if (!m_romMemory)
  {
    glDeleteBuffers(1, &m_rom); glGenBuffers(1, &m_rom);      // the storage can't be changed any more
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_rom);
    glBufferData(GL_SHADER_STORAGE_BUFFER, romSize, nullptr, GL_DYNAMIC_DRAW);
  }
  printf("model buffer %s\n", m_romMemory ? "mapped" : "not mapped");
  for (Slot &s : m_slots)
  {
    glGenBuffers(1, &s.draws); glGenBuffers(1, &s.dynamic); glGenBuffers(1, &s.views);
    glGenTextures(2, s.picture);
    for (GLuint t : s.picture)
    {
      glBindTexture(GL_TEXTURE_2D, t);
      glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 496, 384);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
  }
  return glGetError() == GL_NO_ERROR ? Result::OKAY : Result::FAIL;
}

void StereoScene::UploadTextures(unsigned level, unsigned x, unsigned y, unsigned width, unsigned height)
{
  static constexpr int mipX[] = {0, 1024, 1536, 1792, 1920, 1984, 2016, 2032, 2040, 2044, 2046, 2047};
  static constexpr int mipY[] = {0, 512, 768, 896, 960, 992, 1008, 1016, 1020, 1022, 1023};
  glBindTexture(GL_TEXTURE_2D_ARRAY, m_sheets);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 2048);
  auto upload = [&](int l, int px, int py, int page, int w, int h) {
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, l, px - mipX[l], py - mipY[l], page, w, h, 1, GL_RED_INTEGER, GL_UNSIGNED_SHORT,
      m_textureRAM + ((size_t) (page * 1024 + py) * 2048) + px);
  };
  if (width == 2048 && height == 2048)
    for (int l = 0; l < 11; l++)
      for (int page = 0; page < 2; page++) upload(l, mipX[l], mipY[l], page, std::max(2048 >> l, 1), std::max(1024 >> l, 1));
  else if (level < 11)
    upload(level, x, y % 1024, y / 1024, width, height);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  if (level < 11) m_textures.Changed(level, x, y, width, height);
}

// ---------------------------------------------------------------------------------------------------------------------
// Emulation thread: the scene into buffers

// Which attributes the GPU would not interpolate the same over two triangles. If the polygon uses them, the fragment
// shader interpolates over the whole quad, as New3D does.
static uint8_t Bent(const FVertex *v)
{
  float a[3], b[3], c[3];
  for (int i = 0; i < 3; i++) { a[i] = v[1].base.pos[i] - v[0].base.pos[i]; b[i] = v[2].base.pos[i] - v[0].base.pos[i]; c[i] = v[3].base.pos[i] - v[0].base.pos[i]; }
  auto dot = [](const float *p, const float *q) { return p[0] * q[0] + p[1] * q[1] + p[2] * q[2]; };
  const float aa = dot(a, a), ab = dot(a, b), bb = dot(b, b), ac = dot(a, c), bc = dot(b, c), det = aa * bb - ab * ab;
  if (det <= aa * bb * 1e-7f) return 0;
  const float s = (bb * ac - ab * bc) / det, t = (aa * bc - ab * ac) / det;
  auto off = [&](float p0, float p1, float p2, float p3) { return std::fabs(p0 + s * (p1 - p0) + t * (p2 - p0) - p3); };
  uint8_t bent = 0;
  for (int i = 0; i < 2; i++) if (off(v[0].base.texcoords[i], v[1].base.texcoords[i], v[2].base.texcoords[i], v[3].base.texcoords[i]) > 0.004f) bent |= 1;
  for (int i = 0; i < 3; i++) if (off(v[0].base.normal[i], v[1].base.normal[i], v[2].base.normal[i], v[3].base.normal[i]) > 0.03f) bent |= 2;
  if (off(v[0].base.fixedShade, v[1].base.fixedShade, v[2].base.fixedShade, v[3].base.fixedShade) > 0.02f) bent |= 4;
  return bent;
}

// The corner that points inwards, or -1. The quad is split along the diagonal through it.
static int InwardCorner(const FVertex *v)
{
  float n[4][3], sum[3] = {0, 0, 0};
  for (int i = 0; i < 4; i++)
  {
    const float *p = v[(i + 3) % 4].base.pos, *q = v[i].base.pos, *r = v[(i + 1) % 4].base.pos;
    const float d[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]}, e[3] = {r[0] - q[0], r[1] - q[1], r[2] - q[2]};
    n[i][0] = d[1] * e[2] - d[2] * e[1]; n[i][1] = d[2] * e[0] - d[0] * e[2]; n[i][2] = d[0] * e[1] - d[1] * e[0];
    for (int k = 0; k < 3; k++) sum[k] += n[i][k];
  }
  int found = -1;
  for (int i = 0; i < 4; i++) if (n[i][0] * sum[0] + n[i][1] * sum[1] + n[i][2] * sum[2] < 0) { if (found >= 0) return -1; found = i; }
  return found;
}

void StereoScene::PackQuads(const std::vector<FVertex> &from, size_t first, std::vector<uint32_t> &to, std::vector<uint8_t> &bent) const
{
  const size_t count = from.size() / 4 - first;
  bent.resize(first + count);
  to.resize(count * QuadWords);
  uint32_t *out = to.data();
  for (size_t q = 0; q < count; q++, out += QuadWords)
  {
    const FVertex *v = &from[(first + q) * 4];
    const bool triangle = FVertex::Equal(v[2], v[3]);
    const int inward = triangle ? -1 : InwardCorner(v), turn = inward == 1 || inward == 3 ? 1 : 0;
    for (int i = 0; i < 4; i++)
    {
      const New3D::Vertex &b = v[(i + turn) % 4].base;
      const float w[9] = {b.pos[0], b.pos[1], b.pos[2], b.normal[0], b.normal[1], b.normal[2], b.texcoords[0], b.texcoords[1], b.fixedShade};
      memcpy(out + i * 9, w, sizeof w);
    }
    memcpy(out + 36, v[0].faceNormal, 12);
    memcpy(out + 39, v[0].faceColour, 4);
    memcpy(out + 40, &v[0].textureNP, 4);
    bent[first + q] = triangle ? 0 : Bent(v);
    out[41] = bent[first + q];
  }
}

const StereoScene::Bounds &StereoScene::MeshBounds(const New3D::Mesh &mesh)
{
  static Bounds own;
  const bool dynamic = mesh.vboOffset >= MAX_ROM_VERTS;
  const size_t quad = mesh.vboOffset / 4;
  if (!dynamic && quad >= m_bounds.size()) m_bounds.resize(m_polyBufferRom.size() / 4, {{0, 0, 0}, -1});
  Bounds &b = dynamic ? own : m_bounds[quad];
  if (!dynamic && b.radius >= 0) return b;
  const FVertex *v = dynamic ? &m_polyBufferRam[mesh.vboOffset - MAX_ROM_VERTS] : &m_polyBufferRom[mesh.vboOffset];
  float low[3] = {1e30f, 1e30f, 1e30f}, high[3] = {-1e30f, -1e30f, -1e30f}, square = 0;
  for (int i = 0; i < mesh.vertexCount; i++) for (int k = 0; k < 3; k++) { low[k] = std::min(low[k], v[i].base.pos[k]); high[k] = std::max(high[k], v[i].base.pos[k]); }
  for (int k = 0; k < 3; k++) { b.centre[k] = (low[k] + high[k]) / 2; square += (high[k] - low[k]) * (high[k] - low[k]) / 4; }
  b.radius = std::sqrt(square);
  return b;
}

void StereoScene::PackScene(Slot &slot)
{
  slot.runs.clear();
  m_draws.clear();
  m_list.clear();
  slot.batches.clear();
  slot.stats = {};
  std::vector<View> views;
  std::vector<float> depths;
  bool first = true;
  unsigned bent = 0, raw = 0;

  for (int priority = 0; priority < 4; priority++)
  {
    bool clear = !first;
    for (auto &node : m_nodes)
    {
      const auto &vp = node.viewport;
      if (vp.priority != priority || node.models.empty() || vp.vpWidth <= 0 || vp.vpHeight <= 0 || views.size() == 8) continue;
      const int view = (int) views.size();
      View u;
      memcpy(u.sun, vp.lightingParams, 16);
      u.light[0] = vp.lightingParams[4]; u.light[1] = vp.sunClamp; u.light[2] = vp.intensityClamp; u.light[3] = vp.step15Luminous;
      memcpy(u.fogColour, vp.fogColour, 12); u.fogColour[3] = vp.fogAmbient;
      u.fog[0] = vp.fogStart; u.fog[1] = vp.fogDensity; u.fog[2] = vp.cota;
      // The corner of the arcade's view: further out, fog and mip levels go by the distance
      const float x = std::max(std::fabs(vp.angle_left), std::fabs(vp.angle_right)), y = std::max(std::fabs(vp.angle_top), std::fabs(vp.angle_bottom));
      u.fog[3] = 1 / std::sqrt(1 + x * x + y * y);
      // From the viewport's tangents to those of the arcade screen in front of the seat: tan * [0, 1] + [2, 3]
      const float px = 2 * ScreenTanX / 496, py = 2 * ScreenTanY / 384;
      u.screen[0] = vp.vpWidth * px / (vp.angle_right - vp.angle_left);
      u.screen[1] = vp.vpHeight * py / (vp.angle_top - vp.angle_bottom);
      u.screen[2] = (vp.vpX - 248) * px - vp.angle_left * u.screen[0];
      u.screen[3] = (192 - vp.vpY) * py - vp.angle_top * u.screen[1];
      views.push_back(u);

      m_layer1.clear();
      for (auto &l : m_solid) { l.second.list.clear(); l.second.runs.clear(); }
      m_sort.clear();
      bool bentTranslucent = false;
      // From near to far, so that the GPU can skip what is hidden
      m_order.clear();
      int meshes = 0;                 // counted in the game's order, see the vertex shader
      m_firstMesh.clear();
      for (auto &model : node.models)
      {
        const float *m = model.modelMat;
        m_firstMesh.push_back(meshes);
        meshes += (int) model.meshes->size();
        const auto first = std::find_if(model.meshes->begin(), model.meshes->end(), [](const auto &mesh) { return mesh.vertexCount > 0; });
        if (first == model.meshes->end()) continue;
        const int at = first->vboOffset;
        const float *p = (at >= MAX_ROM_VERTS ? m_polyBufferRam[at - MAX_ROM_VERTS] : m_polyBufferRom[at]).base.pos;
        float z = 0;
        for (int r = 0; r < 3; r++) { const float e = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r]; z += e * e; }
        m_order.push_back({z, (int) (&model - node.models.data())});
      }
      std::sort(m_order.begin(), m_order.end());
      for (auto &next : m_order)
      {
        auto &model = node.models[next.second];
        const float *m = model.modelMat;
        for (auto &mesh : *model.meshes)
        {
          const int quads = mesh.vertexCount / 4;
          if (!quads) continue;
          const uint32_t draw = (uint32_t) m_draws.size();
          Draw_ d;
          for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) d.matrix[r * 4 + c] = m[c * 4 + r];
          d.scale = model.scale; d.alpha = model.alpha; d.fog = mesh.fogIntensity; d.specular = mesh.specularValue;
          d.flags = mesh.textured | mesh.microTexture << 1 | mesh.inverted << 2 | mesh.textureAlpha << 3 | mesh.alphaTest << 4 | mesh.transEdge << 5 |
            mesh.lighting << 6 | mesh.specular << 7 | mesh.fixedShading << 8 | mesh.smoothShading << 9 | mesh.translatorMap << 10 |
            ((mesh.page ^ model.page) & 1) << 11 | ((int) mesh.shininess & 3) << 12 | view << 16;
          d.texture = ((mesh.x + model.textureOffsetX) & 0xffff) | (uint32_t) (mesh.y + model.textureOffsetY) << 16;
          d.size = mesh.width | mesh.height << 16;
          d.format = mesh.format | mesh.wrapModeU << 4 | mesh.wrapModeV << 6 | mesh.microTextureID << 8 | (int) mesh.microTextureMinLOD << 12 | std::min(m_firstMesh[next.second] + (int) (&mesh - model.meshes->data()), 0xffff) << 16;
          m_draws.push_back(d);
          uint32_t translucentDraw = draw;

          const bool dynamic = mesh.vboOffset >= MAX_ROM_VERTS;
          const uint32_t base = (dynamic ? mesh.vboOffset - MAX_ROM_VERTS : mesh.vboOffset) / 4;
          const FVertex *v = (dynamic ? m_polyBufferRam.data() : m_polyBufferRom.data()) + (size_t) base * 4;
          bool colour = false;
          for (int q = 0; q < quads && !colour; q++) colour = v[q * 4].faceColour[3] < 255;
          const bool translucent = colour || mesh.textureAlpha || model.alpha < 0.999f || (mesh.alphaTest && mesh.transEdge) || (mesh.specular && mesh.specularValue > 0 && mesh.polyAlpha && colour);
          const bool faded = model.alpha < 0.999f;    // nothing of it is opaque
          // Same program, texture array and wrapping: one draw call
          const uint8_t uses = (mesh.textured ? 1 : 0) | (mesh.lighting ? (mesh.fixedShading ? 4 : 2) : 0);
          const int kind = mesh.alphaTest || translucent ? Contour : Opaque;
          TextureCache::Place place;
          if (mesh.textured && !mesh.microTexture)
          {
            place = m_textures.Find((mesh.page ^ model.page) & 1, mesh.x + model.textureOffsetX, mesh.y + model.textureOffsetY, mesh.width, mesh.height, mesh.format, mesh.alphaTest);
            m_draws.back().texture = place.array < 0 ? d.texture : place.layer;
          }
          if (mesh.textured && place.array < 0) raw += quads;
          const int wrap = (mesh.wrapModeU != 0) | (mesh.wrapModeV != 0) << 1;
          const int key = kind << 24 | (place.array + 1) << 2 | wrap;
          const bool layer1 = translucent && mesh.transLSelect;
          if (layer1 && place.array >= 0)
          {
            // These are drawn in order of distance, so from the sheets
            translucentDraw = (uint32_t) m_draws.size();
            m_draws.push_back(d);
          }
          Solid *lists[3] = {nullptr, nullptr, nullptr};   // flat, bent, translucent
          size_t starts[3] = {0, 0, 0};
          const Bounds &own = MeshBounds(mesh);
          Run run = {};
          float grow = 0;
          for (int k = 0; k < 3; k++) grow = std::max(grow, m[k * 4] * m[k * 4] + m[k * 4 + 1] * m[k * 4 + 1] + m[k * 4 + 2] * m[k * 4 + 2]);
          for (int r = 0; r < 3; r++) run.bounds.centre[r] = m[r] * own.centre[0] + m[4 + r] * own.centre[1] + m[8 + r] * own.centre[2] + m[12 + r];
          run.bounds.radius = own.radius * std::sqrt(grow);
          for (int q = 0; q < quads; q++)
          {
            const uint32_t id = (base + q) | (dynamic ? DynamicQuad : 0);
            const bool isBent = (dynamic ? m_bentRam : m_bentRom)[base + q] & uses;
            bent += isBent;
            slot.stats.bentBy[(dynamic ? m_bentRam : m_bentRom)[base + q] & uses & 7]++;
            if (!faded) 
            {
              auto *&list = lists[isBent];
              if (!list) { list = &m_solid[key | isBent << 23]; starts[isBent] = list->list.size(); }
              list->list.push_back(id); list->list.push_back(draw);
            }
            if (layer1)
            {
              bentTranslucent |= isBent;
              const float *p = v[q * 4].base.pos, *o = v[q * 4 + 2].base.pos;
              float z = 0;
              const float mid[3] = {(p[0] + o[0]) / 2, (p[1] + o[1]) / 2, (p[2] + o[2]) / 2};
              for (int r = 0; r < 3; r++) { const float e = m[r] * mid[0] + m[4 + r] * mid[1] + m[8 + r] * mid[2] + m[12 + r]; z += e * e; }
              m_sort.push_back({z, (uint64_t) id << 32 | translucentDraw});
            }
          }
          if (translucent && !layer1)
          {
            // The last one first: at the same depth that is the one the game shows
            slot.stats.translucent += quads;
            Solid *&list = lists[2];
            bool anyBent = false;
            for (int q = 0; q < quads && !anyBent; q++) anyBent = (dynamic ? m_bentRam : m_bentRom)[base + q] & uses;
            list = &m_solid[Translucent << 24 | anyBent << 23 | (key & 0x7fffff)];
            starts[2] = list->list.size();
            for (int q = quads - 1; q >= 0; q--) { list->list.push_back((base + q) | (dynamic ? DynamicQuad : 0)); list->list.push_back(draw); }
          }
          for (int k = 0; k < 3; k++)
          {
            if (!lists[k]) continue;
            run.first = (int) starts[k] / 2; run.count = (int) (lists[k]->list.size() - starts[k]) / 2;
            lists[k]->runs.push_back(run);
          }
          if (depths.size() < 4096) depths.push_back(-m[14]);
        }
      }

      std::sort(m_sort.begin(), m_sort.end());
      for (auto &s : m_sort) { m_layer1.push_back((uint32_t) (s.second >> 32)); m_layer1.push_back((uint32_t) s.second); }
      auto add = [&](std::vector<uint32_t> &list, const std::vector<Run> *runs, Kind kind, bool quads, int array, int wrap, int layer) {
        if (list.empty()) return;
        if (m_list.size() + list.size() > (size_t) MaxQuads * 2) return;
        slot.batches.push_back({kind, quads, array < 0 ? 0 : m_textures.Texture(array), wrap, layer, (int) m_list.size() / 2, (int) list.size() / 2, (int) slot.runs.size(), runs ? (int) runs->size() : 0, view, clear});
        if (runs) for (Run r : *runs) { r.first += (int) m_list.size() / 2; slot.runs.push_back(r); }
        clear = first = false;
        m_list.insert(m_list.end(), list.begin(), list.end());
      };
      // Per transparency layer only the nearest polygon of a pixel is seen. For layer 0, with the explosions, a depth pass
      // of its own finds it, after which the order doesn't matter. Layer 1, always small, goes before that and doesn't
      // write depth: from near to far, the first to draw a pixel keeps it.
      auto group = [&](Kind from, Kind as) {
        for (auto &[key, list] : m_solid) if (key >> 24 == from) add(list.list, &list.runs, as, key >> 23 & 1, (key >> 2 & 0xffff) - 1, key & 3, 0);
      };
      group(Opaque, Opaque);
      group(Contour, Contour);
      add(m_layer1, nullptr, Translucent, bentTranslucent, -1, 0, 1);
      group(Translucent, TranslucentDepth);
      group(Translucent, Translucent);
      slot.stats.translucent += (unsigned) m_sort.size(); slot.stats.layer1 += (unsigned) m_sort.size();
    }
  }
  slot.stats.quads = (unsigned) m_list.size() / 2;
  slot.stats.bent = bent; slot.stats.raw = raw; slot.stats.batches = (unsigned) slot.batches.size();
  slot.stats.waiting = m_textures.waiting; slot.stats.textures = m_textures.Bytes();
  slot.stats.draws = (unsigned) m_draws.size();
  if (!depths.empty())
  {
    std::sort(depths.begin(), depths.end());
    for (int i = 0; i < 3; i++) slot.stats.depth[i] = depths[depths.size() * (i * 4 + 1) / 10];
  }

  glBindBuffer(GL_SHADER_STORAGE_BUFFER, slot.draws);
  glBufferData(GL_SHADER_STORAGE_BUFFER, std::max<size_t>(m_draws.size(), 1) * sizeof(Draw_), m_draws.empty() ? nullptr : m_draws.data(), GL_STREAM_DRAW);
  slot.list = m_list;
  slot.viewData = views;
  views.resize(8);
  glBindBuffer(GL_UNIFORM_BUFFER, slot.views);
  glBufferData(GL_UNIFORM_BUFFER, 8 * sizeof(View), views.data(), GL_STREAM_DRAW);
  slot.scene = !slot.batches.empty() && !m_hidden;
}

void StereoScene::RenderFrame()
{
  Slot *slot;
  {
    // Not the newest one, and not one the headset may still be drawing
    std::lock_guard<std::mutex> lock(m_slotMutex);
    do slot = &m_slots[m_writing = (m_writing + 1) % 4]; while (slot == m_latest || slot == m_shown || slot == m_shownBefore);
  }
  const double t0 = Now();
  m_textures.Attach(m_textureRAM);
  m_textures.waiting = 0;
  m_textures.BeginFrame(3);
  const bool on = BuildScene();
  if (m_polyBufferRom.size() >= MAX_ROM_VERTS)
  {
    // The cache of ROM models is full: start it again
    m_polyBufferRom.clear();
    m_romMap.clear();
    m_romQuads = 0;
    m_bounds.clear();
    BuildScene();
  }
  const double t1 = Now();
  if (m_polyBufferRom.size() / 4 > m_romQuads)
  {
    PackQuads(m_polyBufferRom, m_romQuads, m_packed, m_bentRom);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_rom);
    // Behind what is in use, so nothing to wait for. Not with glBufferSubData() if possible: the driver then waits for
    // the GPU, up to 15 ms for a few KB. Even an unsynchronized glMapBufferRange() per upload does.
    const size_t at = m_romQuads * QuadWords * 4, size = m_packed.size() * 4;
    if (m_romMemory) memcpy(m_romMemory + at, m_packed.data(), size);
    else glBufferSubData(GL_SHADER_STORAGE_BUFFER, (GLintptr) at, (GLsizeiptr) size, m_packed.data());
    m_romQuads = m_polyBufferRom.size() / 4;
  }
  PackQuads(m_polyBufferRam, 0, m_packed, m_bentRam);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, slot->dynamic);
  glBufferData(GL_SHADER_STORAGE_BUFFER, std::max<size_t>(m_packed.size(), 1) * 4, m_packed.empty() ? nullptr : m_packed.data(), GL_STREAM_DRAW);
  PackScene(*slot);

  // The game's fog over its background picture (New3D::DrawScrollFog and DrawAmbientFog); black without a scene
  float *fog = slot->backdrop;
  fog[0] = fog[1] = fog[2] = fog[3] = 0;
  if (!on) fog[0] = fog[1] = fog[2] = fog[3] = 1;    // culling blocked: the arcade shows white
  float best = 0, ambient = 1;
  int bestPriority = 4;
  for (auto &n : m_nodes)
  {
    const auto &v = n.viewport;
    if (v.scrollFog > 0 && (v.priority < bestPriority || (v.priority == bestPriority && v.scrollFog > best)))
    {
      best = v.scrollFog; bestPriority = v.priority;
      for (int i = 0; i < 3; i++) fog[i] = v.fogColour[i] * v.fogAmbient;
      fog[3] = v.scrollFog;
    }
    if (v.fogDensity > 0 || v.fogStart > 0) ambient = std::min(ambient, v.fogAmbient);
  }
  if (on && best == 0) fog[3] = 1 - ambient;
  const double t2 = Now();

  for (int i = 0; i < 2; i++)
  {
    const uint32_t *p = m_layers ? m_layers->Picture(i) : nullptr;
    slot->used[i] = false;
    if (!p) continue;
    for (int y = 0; y < 384 && !slot->used[i]; y++) for (int x = 0; x < 496; x++) if (p[y * 512 + x] >> 24) { slot->used[i] = true; break; }
    if (!slot->used[i]) continue;
    glBindTexture(GL_TEXTURE_2D, slot->picture[i]);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 512);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 496, 384, GL_RGBA, GL_UNSIGNED_BYTE, p);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  }
  slot->stats.build = t1 - t0; slot->stats.pack = t2 - t1; slot->stats.upload = Now() - t2;
}

void StereoScene::EndFrame()
{
  Slot *slot = &m_slots[m_writing];
  static unsigned frame;
  slot->stats.frame = ++frame;
  if (slot->ready) glDeleteSync(slot->ready);
  slot->ready = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  glFlush();
  std::lock_guard<std::mutex> lock(m_slotMutex);
  m_latest = slot;
}

// ---------------------------------------------------------------------------------------------------------------------
// Headset thread

bool StereoScene::CreateDrawing(const char *extra)
{
  if (!FindClipControl()) return false;
  static const char *defines[Kinds] = {"#define OPAQUE\n", "#define CONTOUR\n", "#define TRANSLUCENT\n", "#define TRANSLUCENT\n#define DEPTH_ONLY\n"};
  for (int k = 0; k < Kinds; k++)
    for (int i = 0; i < 4; i++)
      if (!(m_programs[k][i & 1][i >> 1] = Program(s_sceneVertex, s_sceneFragment, (std::string(defines[k]) + (i & 1 ? "#define QUAD\n" : "") + (i & 2 ? "#define DECODED\n" : "") + extra).c_str(), true))) return false;
  glGenSamplers(4, m_samplers);
  for (int i = 0; i < 4; i++)
  {
    glSamplerParameteri(m_samplers[i], GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glSamplerParameteri(m_samplers[i], GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(m_samplers[i], GL_TEXTURE_WRAP_S, i & 1 ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glSamplerParameteri(m_samplers[i], GL_TEXTURE_WRAP_T, i & 2 ? GL_CLAMP_TO_EDGE : GL_REPEAT);
  }
  m_backdropProgram = Program(s_backdropVertex, s_backdropFragment, "", true);
  m_panelProgram = Program(s_panelVertex, s_panelFragment, "", false);
  if (!m_vao)
  {
    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_seenList);
    glBindVertexArray(m_vao);
    m_indices = QuadIndices(MaxQuads);
    glBindVertexArray(0);
  }
  glGenBuffers(1, &m_eyes);
  return m_backdropProgram && m_panelProgram;
}

bool StereoScene::Latest()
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

void StereoScene::Draw(const Eye eyes[2], const StereoSettings &set, int width, int height)
{
  EyeBlock u = Eyes(eyes, set, width);
  const float scale = 1 / set.unitsPerMetre;
  u.detail[0] = 1 / std::pow(std::max(Finer(eyes, width), 1.0f), set.textureDetail);
  u.detail[1] = 0.05f;                  // near plane, metres
  u.detail[2] = ScreenTanX; u.detail[3] = ScreenTanY;
  glBindBuffer(GL_UNIFORM_BUFFER, m_eyes);
  glBufferData(GL_UNIFORM_BUFFER, sizeof u, &u, GL_STREAM_DRAW);

  const Slot &s = *m_shown;
  glViewport(0, 0, width, height);
  glDisable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glDisable(GL_STENCIL_TEST); glDisable(GL_DEPTH_TEST);
  glColorMask(1, 1, 1, 1); glDepthMask(GL_TRUE); glStencilMask(0xff);
  DepthZeroToOne(true);
  glClearColor(0, 0, 0, 1); glClearDepthf(0); glClearStencil(0);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  glBindVertexArray(m_vao);
  glBindBufferBase(GL_UNIFORM_BUFFER, 0, m_eyes);
  glBindBufferBase(GL_UNIFORM_BUFFER, 1, s.views);

  if (s.scene)
  {
    // The background picture as far away as can be, under the game's fog
    glUseProgram(m_backdropProgram);
    glUniform4fv(glGetUniformLocation(m_backdropProgram, "fog"), 1, s.backdrop);
    glUniform1i(glGetUniformLocation(m_backdropProgram, "used"), s.used[0]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.picture[0]);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glBindTexture(GL_TEXTURE_2D_ARRAY, m_sheets);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_rom);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, s.dynamic);
    // Leave out the meshes that neither eye can see
    m_seen.clear();
    std::vector<std::pair<int, int>> parts(s.batches.size());
    for (size_t i = 0; i < s.batches.size(); i++)
    {
      const Batch &b = s.batches[i];
      const float *screen = s.viewData[b.view].screen;
      const float widest = std::max(std::max(screen[0], screen[1]), 1.0f) + std::fabs(screen[2]) + std::fabs(screen[3]);
      const int start = (int) m_seen.size() / 2;
      for (int k = 0; k < b.runs; k++)
      {
        const Run &r = s.runs[b.firstRun + k];
        const float *c = r.bounds.centre, room[3] = {c[0] * screen[0] - c[2] * screen[2], c[1] * screen[1] - c[2] * screen[3], c[2]}, radius = r.bounds.radius * widest;
        bool seen = false;
        for (int e = 0; e < 2 && !seen; e++)
        {
          float p[3];
          for (int j = 0; j < 3; j++) p[j] = (u.rows[e][j * 4] * (room[0] - u.position[e][0]) + u.rows[e][j * 4 + 1] * (room[1] - u.position[e][1]) + u.rows[e][j * 4 + 2] * (room[2] - u.position[e][2])) / scale;
          const Eye &eye = eyes[e];
          auto inside = [&](float across, float tangent, float side) { return side * (across + tangent * p[2]) >= -radius * std::sqrt(1 + tangent * tangent); };
          seen = p[2] < radius && inside(p[0], eye.tanL, 1) && inside(p[0], eye.tanR, -1) && inside(p[1], eye.tanD, 1) && inside(p[1], eye.tanU, -1);
        }
        if (seen) m_seen.insert(m_seen.end(), s.list.begin() + r.first * 2, s.list.begin() + (r.first + r.count) * 2);
      }
      if (!b.runs) m_seen.insert(m_seen.end(), s.list.begin() + b.first * 2, s.list.begin() + (b.first + b.count) * 2);
      parts[i] = {start, (int) m_seen.size() / 2 - start};
    }
    drawnQuads = (unsigned) m_seen.size() / 2;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_seenList);
    glBufferData(GL_SHADER_STORAGE_BUFFER, std::max<size_t>(m_seen.size(), 2) * 4, m_seen.empty() ? nullptr : m_seen.data(), GL_STREAM_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_seenList);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, s.draws);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GEQUAL);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    for (size_t i = 0; i < s.batches.size(); i++)
    {
      const Batch &b = s.batches[i];
      if (b.clear) { glDepthMask(GL_TRUE); glStencilMask(0xff); glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT); }
      if (!parts[i].second || leaveOut >> b.kind & 1) continue;
      const bool translucent = b.kind == Translucent, depthOnly = b.kind == TranslucentDepth;
      (translucent ? glEnable : glDisable)(GL_BLEND);
      (translucent ? glEnable : glDisable)(GL_STENCIL_TEST);
      glColorMask(!depthOnly, !depthOnly, !depthOnly, !depthOnly);
      glDepthMask(!translucent);
      glDepthFunc(translucent && b.layer == 0 ? GL_EQUAL : GL_GEQUAL);
      if (translucent)
      {
        const GLuint bit = 1 << b.layer;
        glStencilMask(bit);
        glStencilFunc(GL_EQUAL, 0, bit);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
      }
      glUseProgram(m_programs[b.kind][b.quads][b.decoded != 0]);
      if (b.decoded)
      {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D_ARRAY, b.decoded);
        glBindSampler(1, m_samplers[b.wrap]);
      }
      glDrawElements(GL_TRIANGLES, parts[i].second * 6, GL_UNSIGNED_INT, (void *) ((size_t) parts[i].first * 24));
    }
  }
  glBindSampler(1, 0);
  glActiveTexture(GL_TEXTURE0);
  glDisable(GL_BLEND); glDisable(GL_STENCIL_TEST); glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE); glStencilMask(0xff); glColorMask(1, 1, 1, 1);
  DepthZeroToOne(false);
  glBindVertexArray(0);
}

void StereoScene::DrawPanel(int width, int height)
{
  PanelPictures(m_panelProgram, m_vao, m_shown->picture, m_shown->used, m_shown->scene, width, height);
}
