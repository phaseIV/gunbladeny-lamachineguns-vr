#include "arcade.h"
#include "Setup.h"
#include "Snapshot.h"
#include "SpaceScene.h"
#include "StereoScene.h"
#include "Supermodel.h"
#include "GameLoader.h"
#include "Model2/Model2.h"
#include "Model3/Model3.h"
#include "Graphics/SuperAA.h"
#include "Inputs/Inputs.h"
#include "OSD/Audio.h"
#include "Sound/SCSP.h"
#include "OSD/Logger.h"
#include "BlockFile.h"
#include <atomic>
#include <condition_variable>
#include <sys/resource.h>
#include <sys/stat.h>
#include <thread>

static constexpr double FrameTime = 1000 / 57.524;

static struct
{
  std::string gamesXml, rom, saves;
  EGLDisplay display; EGLConfig config; EGLContext context;
  std::mutex mutex;
  std::condition_variable wake;
  bool paused = true, saved = true;
  arcade_input_t input = {};
  arcade_status_t status = {};
  double busy = 0; unsigned counted = 0;
  std::atomic<HeadsetScene *> scene{nullptr};
} s;

static double Now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static void Fail(const char *what)
{
  printf("arcade: %s\n", what);
  std::lock_guard<std::mutex> lock(s.mutex);
  s.status.failed = true;
  snprintf(s.status.error, sizeof s.status.error, "%s", what);
}

// ---------------------------------------------------------------------------------------------------------------------
// Sound: the game fills a ring once per frame, the sound card empties it

static AudioCallbackFPtr s_callback;
static void *s_callbackData;
static Game::AudioTypes s_audioType;
static float s_ring[8192 * 2];
static std::atomic<unsigned> s_written{0}, s_played{0};
static std::atomic<bool> s_filling{true};
// Gunblade clears the memory of the sound chip's echo with 0000 while it starts, which the chip reads as half the full
// volume: two loud thumps. Until the first real sound there is silence
static bool s_untilFirstSound;
static std::atomic<unsigned> s_made{0}, s_gaps{0}, s_least{~0u};
static constexpr unsigned Target = 44100 * 50 / 1000, Most = 44100 * 110 / 1000;

bool BeginFrameVideo() { return true; }
void EndFrameVideo() {}
void SetAudioCallback(AudioCallbackFPtr callback, void *data) { s_callback = callback; s_callbackData = data; }
void SetAudioEnabled(bool) {}
void SetAudioType(Game::AudioTypes type) { s_audioType = type; }
Result OpenAudio(const Util::Config::Node &) { return Result::OKAY; }
void CloseAudio() {}

bool OutputAudio(unsigned count, const float *fl, const float *fr, const float *rl, const float *rr, bool flip)
{
  if (s_audioType == Game::STEREO_RL || s_audioType == Game::QUAD_1_FRL_2_RRL || s_audioType == Game::QUAD_1_RRL_2_FRL) flip = !flip;
  const float volume = s_untilFirstSound && !SCSP_HasPlayed() ? 0 : 0.5f / 32768;
  unsigned at = s_written.load(std::memory_order_relaxed);
  if (at - s_played.load(std::memory_order_acquire) + count > 8192) return true;
  for (unsigned i = 0; i < count; i++, at++)
  {
    const float l = std::clamp((fl[i] + rl[i]) * volume, -1.0f, 1.0f), r = std::clamp((fr[i] + rr[i]) * volume, -1.0f, 1.0f);
    s_ring[at % 8192 * 2] = flip ? r : l;
    s_ring[at % 8192 * 2 + 1] = flip ? l : r;
  }
  s_written.store(at, std::memory_order_release);
  s_made++;
  return true;
}

void arcade_audio(float *out, int frames)
{
  unsigned at = s_played.load(std::memory_order_relaxed);
  unsigned queued = s_written.load(std::memory_order_acquire) - at;
  if (queued > Most) { at += queued - Target; queued = Target; }         // too far behind
  if (s_filling && queued >= Target) s_filling = false;
  if (!s_filling) { s_least = std::min<unsigned>(s_least, queued > (unsigned) frames ? queued - frames : 0); if (queued < (unsigned) frames) s_gaps++; }
  if (s_filling || queued < (unsigned) frames)
  {
    s_filling = true;
    memset(out, 0, frames * 8);
    s_played.store(at, std::memory_order_release);
    return;
  }
  for (int i = 0; i < frames; i++, at++) { out[i * 2] = s_ring[at % 8192 * 2]; out[i * 2 + 1] = s_ring[at % 8192 * 2 + 1]; }
  s_played.store(at, std::memory_order_release);
}

// How long the next frame should take. The headset's sound card has its own clock and frames can get lost, so the game
// goes up to half a percent faster or slower to keep the reserve of sound, and the sound itself stays as it is.
static double Pace()
{
  static double reserve = Target;
  reserve += ((double) (s_written - s_played) - reserve) * 0.02;
  return FrameTime * (1 + std::clamp((reserve - Target) / Target * 0.02, -0.005, 0.005));
}

// ---------------------------------------------------------------------------------------------------------------------

struct ArcadeLogger : CLogger
{
  void DebugLog(const char *, va_list) override {}
  void InfoLog(const char *fmt, va_list v) override { vprintf(fmt, v); printf("\n"); }
  void ErrorLog(const char *fmt, va_list v) override { printf("error: "); vprintf(fmt, v); printf("\n"); }
};

// The same file as Supermodel's own
static void Nvram(IEmulator *emu, bool save)
{
  const std::string file = s.saves + "/" + emu->GetGame().name + ".nv";
  CBlockFile f;
  int32_t version = 0;
  if (save)
  {
    if (f.Create(file + ".new", "Supermodel NVRAM State", "Supermodel Quest") != Result::OKAY) return;
    f.Write(&version, sizeof version);
    f.Write(emu->GetGame().name);
    emu->SaveNVRAM(&f);
    f.Close();
    rename((file + ".new").c_str(), file.c_str());
  }
  else if (f.Load(file) == Result::OKAY && f.FindBlock("Supermodel NVRAM State") == Result::OKAY)
  {
    f.Read(&version, sizeof version);
    if (version == 0) emu->LoadNVRAM(&f);
    f.Close();
  }
}

static void Set(CSwitchInput &i, bool on) { i.prevValue = i.value; i.value = on; }
static void Set(CAxisInput &i, int v) { i.prevValue = i.value; i.value = v; }

static void ApplyInput(CInputs &in, const GunRange &range, bool buttons)
{
  arcade_input_t p;
  { std::lock_guard<std::mutex> lock(s.mutex); p = s.input; }
  if (!buttons) for (int i = 0; i < 2; i++) p.start[i] = p.coin[i] = p.gun[i].fire = false;
  for (int i = 0; i < 2; i++)
  {
    Set(*in.start[i], p.start[i]);
    Set(*in.coin[i], p.coin[i]);
    Set(*in.analogTriggerLeft[i], p.gun[i].present && p.gun[i].fire);
    Set(*in.analogTriggerRight[i], p.gun[i].present && p.gun[i].fire);
    if (!p.gun[i].present) continue;    // stays where it pointed last
    Set(*in.analogGunX[i], range.X(i, p.gun[i].x));
    Set(*in.analogGunY[i], range.Y(p.gun[i].y));
  }
}

static void Run()
{
  setpriority(PRIO_PROCESS, 0, -4);
  const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE}, size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  EGLContext context = eglCreateContext(s.display, s.config, s.context, version);
  EGLSurface surface = eglCreatePbufferSurface(s.display, s.config, size);
  if (!eglMakeCurrent(s.display, surface, surface, context)) return Fail("no GL context for the game");

  SetLogger(std::make_shared<ArcadeLogger>());
  static Util::Config::Node config("Global");
  SetDefaults(config);
  static Game game;
  static ROMSet roms;
  GameLoader loader(s.gamesXml);
  if (loader.Load(&game, &roms, s.rom)) return Fail((s.rom.substr(s.rom.rfind('/') + 1) + " is incomplete, damaged or another version").c_str());
  auto *inputs = new CInputs(std::make_shared<NoInput>());
  IEmulator *emu;
  HeadsetScene *scene;
  CModel3 *model3 = nullptr;
  CModel2 *model2 = nullptr;
  SpaceScene *space = nullptr;
  if (game.platform == Game::PLATFORM_MODEL3)
  {
    emu = model3 = new CModel3(config, inputs, nullptr, nullptr);
    if (emu->Init(game, roms) != Result::OKAY) return Fail("the machine does not start");
    auto *layers = new Layers2D(config);
    auto *stereo = new StereoScene(config, game.name, layers);
    if (stereo->Init(0, 0, 496, 384, 496, 384, 0) != Result::OKAY) return Fail("no GL buffers");
    emu->AttachRenderers(layers, stereo, new SuperAA(1, CRTcolor::None));
    scene = stereo;
  }
  else if (game.platform == Game::PLATFORM_MODEL2)
  {
    emu = model2 = new CModel2(config, inputs, nullptr, nullptr);
    if (emu->Init(game, roms) != Result::OKAY) return Fail("the machine does not start");
    scene = space = new SpaceScene;
    s_untilFirstSound = true;
    if (!space->Init(*model2)) return Fail("no GL buffers");
  }
  else return Fail("only Model 2 and Model 3 games");
  Nvram(emu, false);
  if (model3) CalibrateGuns(*model3);
  emu->Reset();
  // The ROM test only once. The snapshot belongs to this build and this ROM file.
  const std::string snapshot = s.saves + "/" + game.name + ".start", trying = snapshot + ".try";
  const unsigned tested = model3 ? Snapshot::Frame(game.name) : 0;
  struct stat file = {};
  stat(s.rom.c_str(), &file);
  const std::string id = game.name + " " + std::to_string((long long) file.st_size) + " " + std::to_string((long long) file.st_mtime) + " " __DATE__ " " __TIME__;
  unsigned frame = 0;
  // It has its name back once the game runs well: if it doesn't, the next start is a normal one
  bool proven = true;
  if (tested && rename(snapshot.c_str(), trying.c_str()) == 0)
  {
    const double t = Now();
    if (Snapshot::Load(*model3, trying, id)) { frame = tested; proven = false; printf("arcade: ROM test skipped, %.0f ms\n", Now() - t); }
    else printf("arcade: the snapshot is of another version or other settings, normal start\n");
  }
  s.scene = scene;
  { std::lock_guard<std::mutex> lock(s.mutex); s.status.running = true; }
  printf("arcade: %s runs\n", game.title.c_str());

  const GunRange range(game.name);
  double next = Now();
  for (;;)
  {
    {
      std::unique_lock<std::mutex> lock(s.mutex);
      if (s.paused)
      {
        if (!s.saved) { s.saved = true; lock.unlock(); Nvram(emu, true); lock.lock(); }
        s.wake.wait(lock, [] { return !s.paused; });
        next = Now();
      }
    }
    // During the ROM test no buttons, which would end up in the snapshot, and no scene: the game has leftovers standing
    // beside its screen then
    const bool testing = frame < tested;
    ApplyInput(*inputs, range, !testing);
    scene->HideScene(testing);
    const double t = Now();
    emu->RunFrame();
    if (space) space->Capture(*model2);
    if (s_callback) s_callback(s_callbackData);
    const double done = Now(), took = done - t;
    next += Pace();
    frame++;
    if (testing && frame == tested)
    {
      printf("arcade: snapshot %s\n", Snapshot::Save(*model3, snapshot, id) ? "made" : "not made");
      Nvram(emu, true);       // the settings that belong to it
    }
    if (!proven && frame == tested + 120) { proven = true; rename(trying.c_str(), snapshot.c_str()); }
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      s.busy += took; s.counted++; s.status.frames++;
      s.status.slowest = std::max(s.status.slowest, (float) took);
      if (done > next) s.status.late++;
    }
    if (done > next + 4 * FrameTime) next = done;     // too slow: don't try to catch up
    else if (done < next) std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(next - done));
  }
}

bool arcade_start(const char *gamesXml, const char *rom, const char *saves, EGLDisplay display, EGLConfig config, EGLContext context)
{
  s.gamesXml = gamesXml; s.rom = rom; s.saves = saves;
  s.display = display; s.config = config; s.context = context;
  std::thread(Run).detach();
  return true;
}

void arcade_pause(bool paused)
{
  std::lock_guard<std::mutex> lock(s.mutex);
  if (paused && !s.paused) s.saved = false;
  s.paused = paused;
  s.wake.notify_all();
}

void arcade_input(const arcade_input_t *input) { std::lock_guard<std::mutex> lock(s.mutex); s.input = *input; }

void arcade_status(arcade_status_t *out)
{
  std::lock_guard<std::mutex> lock(s.mutex);
  s.status.emulate = s.counted ? (float) (s.busy / s.counted) : 0;
  *out = s.status;
  out->sound_frames = s_made; out->sound_gaps = s_gaps.exchange(0);
  const unsigned least = s_least.exchange(~0u);
  out->sound_reserve = least == ~0u ? 0 : least / 44.1f;
  s.busy = 0; s.counted = 0; s.status.slowest = 0; s.status.late = 0;
  if (HeadsetScene *scene = s.scene)
  {
    const auto &v = scene->stats;
    out->quads = v.quads; out->batches = v.batches; out->waiting = v.waiting;
    out->scene = (float) (v.build + v.pack + v.upload);
    memcpy(out->depth, v.depth, sizeof out->depth);
  }
}

int arcade_latest(void)
{
  static bool created, bad;
  HeadsetScene *scene = s.scene;
  if (!scene || bad) return 0;
  if (!created)
  {
    created = true;
    if (!scene->CreateDrawing()) { bad = true; Fail("the shaders don't compile"); return 0; }
  }
  return !scene->Latest() ? 0 : scene->HasScene() ? 2 : 1;
}

void arcade_draw(const arcade_eye_t eyes[2], const arcade_view_t *view, int width, int height)
{
  static_assert(sizeof(arcade_eye_t) == sizeof(Eye));
  StereoSettings set;
  set.unitsPerMetre = view->units_per_metre;
  memcpy(set.seat, view->seat, sizeof set.seat);
  set.yaw = view->yaw;
  s.scene.load()->Draw((const Eye *) eyes, set, width, height);
}

void arcade_draw_panel(int width, int height) { s.scene.load()->DrawPanel(width, height); }
void arcade_screen(float *x, float *y)
{
  *x = StereoScene::ScreenTanX; *y = StereoScene::ScreenTanY;
  if (HeadsetScene *scene = s.scene) scene->Screen(*x, *y);
}
