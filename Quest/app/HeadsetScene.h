#pragma once
// What the app and the speed test need of a renderer: StereoScene for the Model 3, SpaceScene for the Model 2.
#include <cstddef>
#include <cstdint>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>

struct Eye { float quat[4], pos[3], tanL, tanR, tanU, tanD; };  // pose in metres, x right, y up, z back

struct StereoSettings
{
  float seeThrough = 0.5f;            // Model 2: how much of a pixel its checkerboard polygons cover; the arcade's is half
  float unitsPerMetre = 1;            // size of the game's world
  float seat[3] = {0, 0, 0}, yaw = 0; // where the game's camera is in the room
  float textureDetail = 1;            // 0: mip levels as on the arcade screen, 1: as the headset's pixels allow
};

class HeadsetScene
{
public:
  virtual ~HeadsetScene() = default;
  // Only the flat picture from the next frame on (emulation thread)
  void HideScene(bool hide) { m_hidden = hide; }

  // Headset thread. CreateDrawing() once; then per picture Latest(), Draw() into the bound multiview framebuffer
  // and DrawPanel() into a normal one for what the game shows in 2D (transparent if there is a 3D scene).
  virtual bool CreateDrawing(const char *extra = "") = 0;   // extra: defines for the shaders, to measure variants
  virtual bool Latest() = 0;          // takes the newest frame of the game; false if there is none yet
  virtual bool HasScene() const = 0;
  virtual void Draw(const Eye eyes[2], const StereoSettings &settings, int width, int height) = 0;
  virtual void DrawPanel(int width, int height) = 0;
  // The arcade screen as seen from the seat: tangents of half its width and height
  virtual void Screen(float &tanX, float &tanY) const = 0;
  unsigned leaveOut = 0;              // for measuring: a bit per kind of batch that isn't drawn
  unsigned drawnQuads = 0;            // in the last Draw()
  struct Stats { unsigned bentBy[8]; unsigned frame, quads, translucent, layer1, draws, bent, batches, raw, waiting; size_t textures; double build, pack, upload; float depth[3]; } stats = {};  // of the shown frame

protected:
  // From the game's camera (metres after the scale; x right, y up, z back) to each eye's clip space
  struct EyeBlock { float rows[2][12]; float position[2][4]; float frustum[2][4]; float detail[4]; };
  EyeBlock Eyes(const Eye eyes[2], const StereoSettings &settings, int width) const;
  // How much finer the headset's pixels are than the arcade's
  float Finer(const Eye eyes[2], int width) const;
  static GLuint Program(const char *vertex, const char *fragment, const char *defines, bool multiview);
  static GLuint QuadIndices(int quads);
  static bool FindClipControl();
  static void DepthZeroToOne(bool on);
  static void PanelPictures(GLuint program, GLuint vao, const GLuint pictures[2], const bool used[2], bool scene, int width, int height);
  bool m_hidden = false;
};
