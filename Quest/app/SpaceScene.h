#pragma once
// Draws the Model 2's 3D for a headset, for Gunblade NY.
//
// The emulation thread calls Capture() after every frame of the game: the polygons in space (CVideo::BuildSpace()) and
// the memory their textures and colours come from go into buffers. The headset's thread draws the latest one for both
// eyes at once. The threads have a GL context each, which share their objects. See StereoScene.h for the Model 3.
//
// The Model 2 has no depth buffer: it sorts whole polygons and draws them from front to back, skipping pixels that are
// taken. Here a polygon's place in that order is its depth, so what covers what is as on the arcade. Its checkerboard
// polygons are blended for half, only the nearest one of a pixel, as the checkerboards cover each other.
#include "HeadsetScene.h"
#include "Model2/Model2.h"
#include <mutex>
#include <vector>

class SpaceScene : public HeadsetScene
{
public:
  // Emulation thread
  bool Init(CModel2 &machine);
  void Capture(CModel2 &machine);

  // Headset thread
  bool CreateDrawing(const char *extra = "") override;
  bool Latest() override;
  bool HasScene() const override { return m_shown && m_shown->scene; }
  void Draw(const Eye eyes[2], const StereoSettings &settings, int width, int height) override;
  void DrawPanel(int width, int height) override;
  // The game's focal length is 600 pixels in play. When it zooms, the world does and the screen stays the same
  void Screen(float &tanX, float &tanY) const override { tanX = 248 / 600.0f; tanY = 192 / 600.0f; }

private:
  static constexpr int PolygonWords = 28, MaxPolygons = 32768;
  enum { Luma, Xlat, Palette, Gamma, Tables };
  enum Kind { Plain, Contour, Blended, Kinds };   // contour: with cut out texels or an own window
  struct Slot
  {
    GLuint polygons = 0, list = 0, picture[2] = {}, tables[Tables] = {};
    int count[Kinds] = {}, total = 0;
    bool scene = false, used[2] = {};
    GLsync ready = nullptr;
    Stats stats = {};
  };
  void Pack(Slot &slot);
  void UploadSheet(int sheet, const uint32_t *ram);

  std::vector<Model2::SpacePolygon> m_polygons;
  std::vector<uint32_t> m_packed, m_list[Kinds], m_all;
  GLuint m_sheets[2] = {};
  unsigned m_frame = 0;

  Slot m_slots[4];
  int m_writing = 0;
  std::mutex m_slotMutex;
  Slot *m_latest = nullptr, *m_shown = nullptr, *m_shownBefore = nullptr;

  GLuint m_programs[Kinds] = {}, m_backdropProgram = 0, m_panelProgram = 0, m_vao = 0, m_indices = 0, m_eyes = 0;
};
