// Speed test without screen, sound output or controls: the real emulation of a game, as fast as it will go.
//   bench <Games.xml> <rom.zip> <frames> [recompiler 0/1] [threads 0/1]
// With BENCH_STATE=<file> it prints a checksum of the whole machine state every 100 frames. States hold memory
// addresses, which differ from run to run, so BENCH_FORK=<variable> compares within one run: it splits in two after
// loading, sets the variable in the second half only, and writes the checksums to <file>.0.txt and <file>.1.txt.
#include "Supermodel.h"
#include "GameLoader.h"
#include "Model3/Model3.h"
#include "Model2/Model2.h"
#include "Graphics/Render2D.h"
#include "Graphics/IRender3D.h"
#include "Graphics/SuperAA.h"
#include "Inputs/Inputs.h"
#include "Inputs/InputSystem.h"
#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "BlockFile.h"
#include "../app/SceneProbe.h"
#include "../app/Setup.h"
#include "../app/Snapshot.h"
#include "stereo.h"
#include <string>
#include <unistd.h>
#include <sys/wait.h>
#include <chrono>
#include <algorithm>
#include <vector>

// --- stand-ins
static bool s_draw;
bool BeginFrameVideo() { return s_draw; }
void EndFrameVideo() {}
static AudioCallbackFPtr s_callback; static void *s_callbackData;
void SetAudioCallback(AudioCallbackFPtr callback, void *data) { s_callback = callback; s_callbackData = data; }
void SetAudioEnabled(bool) {}
void SetAudioType(Game::AudioTypes) {}
Result OpenAudio(const Util::Config::Node &) { return Result::OKAY; }
bool OutputAudio(unsigned, const float *, const float *, const float *, const float *, bool) { return true; }  // one frame per wake-up
void CloseAudio() {}

struct NoRender3D : IRender3D
{
  void RenderFrame() override {}
  void BeginFrame() override {}
  void EndFrame() override {}
  void UploadTextures(unsigned, unsigned, unsigned, unsigned, unsigned) override {}
  void AttachMemory(const uint32_t *, const uint32_t *, const uint32_t *, const uint32_t *, const uint16_t *) override {}
  void SetStepping(Game::Stepping) override {}
  Result Init(unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned) override { return Result::OKAY; }
  void SetSunClamp(bool) override {}
  void SetBlockCulling(bool) override {}
  float GetLosValue(int) override { return 0; }
};

static void PrintState(IEmulator *emu, const char *file, unsigned frame)
{
  { CBlockFile state; if (state.Create(file, "bench", "") != Result::OKAY) return; emu->SaveState(&state); state.Close(); }
  unsigned long long hash = 1469598103934665603ull; size_t size = 0;
  if (FILE *f = fopen(file, "rb")) { static unsigned char b[1 << 16]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) { size += n; for (size_t i = 0; i < n; i++) hash = (hash ^ b[i]) * 1099511628211ull; } fclose(f); }
  printf("STATE %u %016llx %zu\n", frame, hash, size); fflush(stdout);
}

// BENCH_INPUT="<frame> <control> <value>;...": presses buttons and aims, each until it is set again. Controls: test,
// service, coin, start, fire (0 or 1) and x, y (0 to 255) of player 1; coin2, start2, fire2, x2, y2.
static void ScriptedInput(CInputs &in, unsigned frame)
{
  for (const char *p = getenv("BENCH_INPUT"); p && *p; p = strchr(p, ';') ? strchr(p, ';') + 1 : nullptr)
  {
    unsigned at; char name[16]; int value;
    if (sscanf(p, "%u %15s %d", &at, name, &value) != 3 || at != frame) continue;
    const std::string n = name;
    if (n == "test") in.test[0]->value = value;
    if (n == "service") in.service[0]->value = value;
    if (n == "coin") in.coin[0]->value = value;
    if (n == "start") in.start[0]->value = value;
    for (int i = 0; i < 2; i++)
    {
      const std::string player = i ? "2" : "";
      if (n == "fire" + player) in.analogTriggerLeft[i]->value = in.analogTriggerRight[i]->value = value;
      if (i && n == "coin2") in.coin[1]->value = value;
      if (i && n == "start2") in.start[1]->value = value;
      if (n == "x" + player) in.analogGunX[i]->value = value;
      if (n == "y" + player) in.analogGunY[i]->value = value;
    }
  }
}

// BENCH_NVRAM=<file>: loads the machine's settings from it, if it is there, and saves them at the end
static void Nvram(IEmulator *emu, bool save)
{
  const char *file = getenv("BENCH_NVRAM");
  CBlockFile f;
  if (!file) return;
  if (save && f.Create(file, "bench", "") == Result::OKAY) { emu->SaveNVRAM(&f); f.Close(); }
  if (!save && f.Load(file) == Result::OKAY) { emu->LoadNVRAM(&f); f.Close(); }
}

// BENCH_KEEP=<frame,frame,...>: writes the machine state after these frames to state-<frame>
static void KeepState(IEmulator *emu, unsigned frame)
{
  for (const char *p = getenv("BENCH_KEEP"); p; p = strchr(p, ',') ? strchr(p, ',') + 1 : nullptr)
  {
    CBlockFile f;
    if ((unsigned) atoi(p) == frame && f.Create("state-" + std::to_string(frame), "bench", "") == Result::OKAY) { emu->SaveState(&f); f.Close(); }
  }
}

static SceneProbe *s_probe;
static StereoTest s_stereo;

int main(int argc, char **argv)
{
  if (argc < 4) { fprintf(stderr, "bench <Games.xml> <rom.zip> <frames> [recompiler] [threads]\n"); return 2; }
  setenv("SUPERMODEL_BENCH", "1", 1);
  const unsigned frames = atoi(argv[3]);
  const bool recompiler = argc < 5 || atoi(argv[4]), threads = argc < 6 || atoi(argv[5]);
  SetLogger(std::make_shared<CConsoleErrorLogger>());

  Util::Config::Node config("Global");
  SetDefaults(config, recompiler, threads);
  if (getenv("BENCH_NATIVE")) config.Set("SoftwareRendering", true);

  Game game; ROMSet roms;
  GameLoader loader(argv[1]);
  if (loader.Load(&game, &roms, argv[2])) { fprintf(stderr, "cannot load %s\n", argv[2]); return 1; }
  CInputs inputs(std::make_shared<NoInput>());
  if (getenv("BENCH_STEREO")) StereoTest::Context();
  const bool model3 = game.platform == Game::PLATFORM_MODEL3;
  IEmulator *emu = model3 ? (IEmulator *) new CModel3(config, &inputs, nullptr, nullptr) : new CModel2(config, &inputs, nullptr, nullptr);
  if (emu->Init(game, roms) != Result::OKAY) { fprintf(stderr, "init failed\n"); return 1; }
  if (model3) {
    SceneProbe *probe = nullptr;
    if (const char *mode = getenv("BENCH_SCENE"))
    {
      s_probe = probe = new SceneProbe(config, game.name, atoi(mode) > 1);
      probe->Init(0, 0, 496, 384, 496, 384, 0);
      s_draw = true;
    }
    IRender2D *flat = probe ? (IRender2D *) new Layers2D(config) : new CRender2D(config);
    IRender3D *solid = probe ? (IRender3D *) probe : new NoRender3D;
    if (getenv("BENCH_STEREO"))
    {
      Layers2D *layers = new Layers2D(config);
      StereoScene *scene = new StereoScene(config, game.name, layers);
      flat = layers; solid = scene; s_stereo.scene = scene;
      if (solid->Init(0, 0, 496, 384, 496, 384, 0) != Result::OKAY) { fprintf(stderr, "renderer failed\n"); return 1; }
      s_stereo.Start();
      s_draw = true;
    }
    emu->AttachRenderers(flat, solid, new SuperAA(1, CRTcolor::None));
  }
  SpaceScene *space = nullptr;
  if (!model3 && getenv("BENCH_STEREO"))
  {
    s_stereo.scene = space = new SpaceScene;
    if (!space->Init(*(CModel2 *) emu)) { fprintf(stderr, "renderer failed\n"); return 1; }
    s_stereo.Start();
    // BENCH_REFERENCE=1: against MAME's rasterizer; also written to native-<frame>.ppm
    if (getenv("BENCH_REFERENCE")) s_stereo.reference = [emu](unsigned frame) {
      static std::vector<uint32_t> picture;
      const uint32_t *back = ((CModel2 *) emu)->Picture(0);
      picture.assign(back, back + 496 * 384);
      ((CModel2 *) emu)->Video3D().Render(picture.data(), 496, 384);
      const std::string name = "native-" + std::to_string(frame) + ".ppm";
      if (FILE *f = fopen(name.c_str(), "wb")) { fprintf(f, "P6 496 384 255\n"); for (uint32_t c : picture) { const unsigned char b[3] = {(unsigned char) (c >> 16), (unsigned char) (c >> 8), (unsigned char) c}; fwrite(b, 1, 3, f); } fclose(f); }
      return picture.data();
    };
  }
  Nvram(emu, false);
  if (model3) CalibrateGuns(*(CModel3 *) emu);
  emu->Reset();
  if (const char *variable = getenv("BENCH_FORK"))
  {
    const std::string file = getenv("BENCH_STATE");
    const std::string name = variable;
    pid_t child[2];
    for (int i = 0; i < 2; i++)
      if ((child[i] = fork()) == 0)
      {
        if (i) setenv(name.c_str(), "1", 1); else unsetenv(name.c_str());
        setenv("BENCH_STATE", (file + (i ? ".1" : ".0")).c_str(), 1);
        if (!freopen((file + (i ? ".1.txt" : ".0.txt")).c_str(), "w", stdout)) _Exit(3);
        break;
      }
      else if (i == 1)
      {
        int status, bad = 0;
        for (pid_t c : child) { waitpid(c, &status, 0); bad |= status; }
        _Exit(bad != 0);
      }
  }

  std::vector<double> ms;
  unsigned first = 0;
  auto now = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  // BENCH_SNAPSHOT=<file>: starts from it as the app does, or makes it if it isn't there
  const char *snapshot = getenv("BENCH_SNAPSHOT");
  const unsigned snapshotFrame = getenv("BENCH_SNAPSHOT_FRAME") ? atoi(getenv("BENCH_SNAPSHOT_FRAME")) : Snapshot::Frame(game.name);
  if (snapshot && model3)
  {
    const double t = now();
    if (Snapshot::Load(*(CModel3 *) emu, snapshot, "bench"))
    {
      first = snapshotFrame;
      fprintf(stderr, "SNAPSHOT loaded in %.0f ms\n", now() - t);
    }
  }
  const double start = now();
  for (unsigned f = first; f < frames; f++)
  {
    const double t = now();
    ScriptedInput(inputs, f + 1);
    emu->RunFrame();
    if (space) space->Capture(*(CModel2 *) emu);
    if (s_callback) s_callback(s_callbackData);
    ms.push_back(now() - t);
    if (snapshot && !first && f + 1 == snapshotFrame)
    {
      const double t = now();
      const bool made = Snapshot::Save(*(CModel3 *) emu, snapshot, "bench");
      fprintf(stderr, "SNAPSHOT %s in %.0f ms\n", made ? "made" : "failed", now() - t);
    }
    if (s_stereo.scene) s_stereo.Frame(f + 1);
    // BENCH_NATIVE=<first>,<step>: MAME's rasterizer without any of the headset renderer's changes, to untouched-<frame>.ppm
    if (const char *which = getenv("BENCH_NATIVE")) if (!model3)
    {
      unsigned from = 0, step = 1; sscanf(which, "%u,%u", &from, &step);
      if (f + 1 >= from && (f + 1 - from) % step == 0)
      {
        const uint32_t *back = ((CModel2 *) emu)->Picture(0);
        std::vector<uint32_t> picture(back, back + 496 * 384);
        ((CModel2 *) emu)->Video3D().Render(picture.data(), 496, 384);
        const std::string name = "untouched-" + std::to_string(f + 1) + ".ppm";
        if (FILE *o = fopen(name.c_str(), "wb")) { fprintf(o, "P6 496 384 255\n"); for (uint32_t c : picture) { const unsigned char b[3] = {(unsigned char) (c >> 16), (unsigned char) (c >> 8), (unsigned char) c}; fwrite(b, 1, 3, o); } fclose(o); }
      }
    }
    // BENCH_SPACE=<step>: the Model 2 polygons in space, every so many frames
    if (const char *step = getenv("BENCH_SPACE")) if (!model3)
    {
      static std::vector<Model2::SpacePolygon> polygons;
      auto &video = ((CModel2 *) emu)->Video3D();
      video.KeepOutside(true);
      static unsigned fresh; fresh += video.BuildSpace(polygons);
      if ((f + 1) % atoi(step) == 0)
      {
        float fx, fy, depth[3] = {}; video.Focus(fx, fy);
        unsigned outside = 0, textured = 0, checker = 0, quads = 0, windows = 0, behind = 0; std::vector<float> z; std::vector<std::string> views;
        for (auto &p : polygons)
        {
          outside += p.outside; textured += p.header01 >> 14 & 1; checker += p.header01 >> 15 & 1; quads += p.corners == 4; windows = std::max<unsigned>(windows, p.window);
          z.push_back(p.corner[0][2]); for (int i = 0; i < 4; i++) if (p.corner[i][2] <= 0) { behind++; break; }
          char v[80]; snprintf(v, sizeof v, "w%d %d,%d-%d,%d @%g,%g", p.window, p.clip[0], p.clip[1], p.clip[2], p.clip[3], p.centre[0], p.centre[1]);
          if (std::find(views.begin(), views.end(), v) == views.end()) views.push_back(v);
        }
        std::sort(z.begin(), z.end()); if (!z.empty()) for (int i = 0; i < 3; i++) depth[i] = z[z.size() * (i * 4 + 1) / 10];
        fprintf(stderr, "SPACE %u (%u new): %zu polygons, %u beside the screen, %u partly behind, %u textured, %u checkered, %u quads | focus %.1f %.1f | depth %.1f %.1f %.1f |", f + 1, fresh, polygons.size(), outside, behind, textured, checker, quads, fx, fy, depth[0], depth[1], depth[2]);
        for (size_t i = 0; i < std::min<size_t>(views.size(), 5); i++) fprintf(stderr, " %s;", views[i].c_str());
        fprintf(stderr, " %zu views\n", views.size()); fresh = 0;
        // BENCH_LIST=1: every polygon of the picture, in the arcade's order
        if (getenv("BENCH_LIST"))
        {
          const auto &memory = ((CModel2 *) emu)->VideoMemory();
          int rank = 0;
          for (auto &p : polygons)
          {
            rank++;
            if (p.outside) continue;
            printf("POLY %u %d %08x %08x luma %d lod %d single %d colour %04x corners %d", f + 1, rank, p.header01, p.header23, p.lumaLod & 255, (int) p.lumaLod >> 16, p.single, memory.paletteRAM[0x1000 + (p.header23 >> 22 & 0x3ff)], p.corners);
            for (int i = 0; i < p.corners; i++) printf(" %.1f,%.1f,%.1f,%.1f,%.1f", p.centre[0] + p.corner[i][0] / p.corner[i][2], p.centre[1] - p.corner[i][1] / p.corner[i][2], p.corner[i][2], p.uv[i][0], p.uv[i][1]);
            printf("\n");
          }
        }
        // BENCH_AT="<x> <y> ...": how far away what the arcade shows there is
        int x, y, used;
        for (const char *at = getenv("BENCH_AT"); at && sscanf(at, "%d %d%n", &x, &y, &used) == 2; at += used)
          for (auto &p : polygons)
          {
            if (p.outside) continue;
            int in = 0; float mean = 0;
            for (int i = 0; i < p.corners; i++)
            {
              const float *a = p.corner[i], *b = p.corner[(i + 1) % p.corners];
              const float ax = p.centre[0] + a[0] / a[2] - x, ay = p.centre[1] - a[1] / a[2] - y, bx = p.centre[0] + b[0] / b[2] - x, by = p.centre[1] - b[1] / b[2] - y;
              in += ax * by - ay * bx > 0 ? 1 : -1; mean += a[2] / p.corners;
            }
            if (std::abs(in) == p.corners) { fprintf(stderr, "AT %u %d,%d: %.1f\n", f + 1, x, y, mean); break; }
          }
      }
    }
    KeepState(emu, f + 1);
    if (const char *file = getenv("BENCH_STATE")) if ((f + 1) % 100 == 0) PrintState(emu, file, f + 1);
    if (ms.size() == 300)
    {
      std::sort(ms.begin(), ms.end()); double sum = 0; for (double m : ms) sum += m;
      fprintf(stderr, "FRAME to %5u  avg %6.2f ms  99%% %6.2f ms  worst %6.2f ms  -> %.0f%% speed\n", f + 1, sum / 300, ms[296], ms[299], 100 * (1000 / 57.524) / (sum / 300));
      ms.clear();
    }
  }
  fprintf(stderr, "TOTAL %s recompiler=%d threads=%d: %u frames in %.1f s\n", game.name.c_str(), recompiler, threads, frames, (now() - start) / 1000);
  Nvram(emu, true);
  if (s_probe) s_probe->PrintKinds();
  _Exit(0);
}
