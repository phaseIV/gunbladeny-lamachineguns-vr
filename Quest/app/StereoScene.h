#pragma once
// Draws the Real3D's scene for a headset.
//
// The emulation thread calls RenderFrame() for every frame of the game: New3D reads the scene as always, and it is
// packed into buffers. The headset's thread draws the latest one for both eyes at once, at its own rate and from
// wherever the head is. The threads have a GL context each, which share their objects.
//
// Against New3D's own drawing: one batch per kind of polygon instead of a draw call per mesh; no geometry shader
// (OVR_multiview doesn't allow them); MSAA instead of the Real3D's edge filter; and translucency is blended where the
// Real3D uses a checkerboard, with the same rule that per transparency layer only the nearest polygon is seen.
#include "Graphics/New3D/New3D.h"
#include "HeadsetScene.h"
#include "Layers2D.h"
#include "TextureCache.h"
#include <map>
#include <mutex>

class StereoScene : public New3D::CNew3D, public HeadsetScene
{
public:
  StereoScene(const Util::Config::Node &config, const std::string &game, Layers2D *layers);

  // Emulation thread
  Result Init(unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned) override;
  void UploadTextures(unsigned level, unsigned x, unsigned y, unsigned width, unsigned height) override;
  void RenderFrame() override;
  void EndFrame() override;

  // Headset thread
  bool CreateDrawing(const char *extra = "") override;
  bool Latest() override;
  bool HasScene() const override { return m_shown && m_shown->scene; }
  void Draw(const Eye eyes[2], const StereoSettings &settings, int width, int height) override;
  void DrawPanel(int width, int height) override;
  static constexpr float ScreenTanX = 0.745f, ScreenTanY = ScreenTanX * 384 / 496;
  void Screen(float &tanX, float &tanY) const override { tanX = ScreenTanX; tanY = ScreenTanY; }

private:
  static constexpr int MaxQuads = 120000;   // in one frame
  enum Kind { Opaque, Contour, Translucent, TranslucentDepth, Kinds };
  struct Draw_ { float matrix[12]; float scale, alpha, fog, specular; uint32_t flags, texture, size, format; };
  struct View { float sun[4], light[4], fogColour[4], fog[4], screen[4]; };
  struct Batch { Kind kind; bool quads; GLuint decoded; int wrap, layer, first, count, firstRun, runs, view; bool clear; };
  struct Bounds { float centre[3], radius; };
  struct Run { int first, count; Bounds bounds; };        // one mesh in a batch, from the game's camera
  struct Slot
  {
    std::vector<uint32_t> list;
    std::vector<Run> runs;
    std::vector<View> viewData;
    GLuint draws = 0, dynamic = 0, views = 0, picture[2] = {0, 0};
    std::vector<Batch> batches;
    bool scene = false, used[2] = {false, false};
    float backdrop[4] = {0, 0, 0, 0};
    GLsync ready = nullptr;
    Stats stats;
  };

  void PackQuads(const std::vector<New3D::FVertex> &from, size_t first, std::vector<uint32_t> &to, std::vector<uint8_t> &bent) const;
  void PackScene(Slot &slot);
  const Bounds &MeshBounds(const New3D::Mesh &mesh);

  Layers2D *m_layers;
  GLuint m_sheets = 0, m_rom = 0;
  uint8_t *m_romMemory = nullptr;     // the ROM models' buffer, if it can stay mapped
  size_t m_romQuads = 0;              // quads of the ROM models that are on the GPU
  std::vector<uint32_t> m_packed;
  std::vector<uint8_t> m_bentRom, m_bentRam;   // what the GPU doesn't interpolate right over two triangles: 1 texture, 2 normal, 4 shade
  std::vector<Draw_> m_draws;
  std::vector<uint32_t> m_list, m_layer1;
  struct Solid { std::vector<uint32_t> list; std::vector<Run> runs; };
  std::map<int, Solid> m_solid;           // all but transparency layer 1, per program and texture array
  std::vector<Bounds> m_bounds;       // of the ROM models' meshes, by their first quad; radius < 0: not known yet
  TextureCache m_textures;
  std::vector<std::pair<float, uint64_t>> m_sort;    // of transparency layer 1
  std::vector<std::pair<float, int>> m_order;
  std::vector<int> m_firstMesh;

  Slot m_slots[4];
  int m_writing = 0;
  std::mutex m_slotMutex;
  Slot *m_latest = nullptr, *m_shown = nullptr, *m_shownBefore = nullptr;

  GLuint m_programs[Kinds][2][2] = {}, m_samplers[4] = {}, m_backdropProgram = 0, m_panelProgram = 0, m_vao = 0, m_indices = 0, m_eyes = 0, m_seenList = 0;
  std::vector<uint32_t> m_seen;
};
