// The app without a headset: the game runs at its own speed in its thread, while this one draws both eyes 72 times a
// second, as Quest/app/platform.c does.   live <Games.xml> <rom.zip> <seconds>
// LIVE_PLAY=<second>: from then on it inserts coins, starts and shoots, to measure the game itself
#include "../app/arcade.h"
#include "stereo.h"
#include <atomic>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>

int main(int argc, char **argv)
{
  if (argc < 4) return 2;
  setvbuf(stdout, nullptr, _IOLBF, 0);
  StereoTest t;
  StereoTest::Context();
  t.Targets();
  // LIVE_MENU=1 (0: as without games, 2: with a broken one): the time of the screen to choose a game, and a picture of it in menu-0.ppm
  if (getenv("LIVE_MENU"))
  {
    const arcade_game_t *games[8];
    const int n = atoi(getenv("LIVE_MENU")) ? arcade_games("..", games, 8) : 0;
    const bool broken = atoi(getenv("LIVE_MENU")) == 2;
    const arcade_gun_t hands[2] = {{true, 0.2f, 0.05f, false}, {true, -0.8f, 0.7f, false}};
    double since = 0;
    for (int i = 0; i < 60; i++)
    {
      if (i == 10) since = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
      glBindFramebuffer(GL_FRAMEBUFFER, t.fbo[1]);
      menu_draw(games, n, broken ? 0 : -1, broken ? "gunblade.zip is incomplete, damaged or another version" : nullptr, "Android/data/segamachineguns.vr/files", hands, getenv("LIVE_LIGHT") ? (float) atof(getenv("LIVE_LIGHT")) : 1, t.PW, t.PH);
      if (i == 59) glFinish();
    }
    fprintf(stderr, "MENU %d games, %.2f ms, GL %x\n", n, (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count() - since) / 50, glGetError());
    StereoTest::Save("menu", 0, t.PW, t.PH);
    return 0;
  }
  EGLDisplay d = eglGetCurrentDisplay();
  EGLint id = 0, n = 0;
  EGLConfig c;
  eglQueryContext(d, eglGetCurrentContext(), EGL_CONFIG_ID, &id);
  const EGLint want[] = {EGL_CONFIG_ID, id, EGL_NONE};
  eglChooseConfig(d, want, &c, 1, &n);
  arcade_start(argv[1], argv[2], ".", d, c, eglGetCurrentContext());
  arcade_pause(false);
  auto now = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  const double start = now(), step = 1000 / 72.0;
  double next = start, report = start, cpu = 0, busy = 0, worst = 0;
  unsigned drawn = 0, late = 0, before = 0, soundBefore = 0;
  // The sound card: takes 4 ms at a time, as in the headset
  static std::atomic<unsigned> silent{0}, blocks{0};
  std::thread([now] {
    setpriority(PRIO_PROCESS, 0, -16);
    static float sound[192 * 2];
    for (double next = now();;)
    {
      arcade_audio(sound, 176); blocks++;
      bool any = false; for (int i = 0; i < 176 * 2; i++) any |= sound[i] != 0;
      silent += !any;
      next += 176 / 44.1;
      const double wait = next - now();
      if (wait > 0) usleep((useconds_t) (wait * 1000));
    }
  }).detach();
  while (now() - start < atof(argv[3]) * 1000)
  {
    const double t0 = now();
    arcade_input_t in = {};
    const double s = (t0 - start) / 1000;
    in.gun[0] = {true, (float) std::sin(s), (float) std::cos(s * 0.7), std::fmod(s, 2) < 1};
    if (const char *play = getenv("LIVE_PLAY")) if (s > atof(play)) { const double r = std::fmod(s, 3); in.coin[0] = r < 0.15; in.start[0] = r > 1 && r < 1.15; in.gun[0].fire = r > 0.3; }
    arcade_input(&in);
    const int kind = arcade_latest();
    if (kind)
    {
      const float half = (float) std::sin(s * 0.5) * 0.6f / 2;   // looks around
      arcade_eye_t eyes[2];
      for (int e = 0; e < 2; e++) eyes[e] = {{0, std::sin(half), 0, std::cos(half)}, {e ? 0.032f : -0.032f, 0, 0}, e ? -0.84f : -1.38f, e ? 1.38f : 0.84f, 0.97f, -1.43f};
      const arcade_view_t view = {1, {0, 0, 0}, 0};
      if (kind == 2) { glBindFramebuffer(GL_FRAMEBUFFER, t.fbo[0]); arcade_draw(eyes, &view, t.W, t.H); const GLenum gone = GL_DEPTH_STENCIL_ATTACHMENT; glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &gone); }
      glBindFramebuffer(GL_FRAMEBUFFER, t.fbo[1]); arcade_draw_panel(t.PW, t.PH);
      glFlush();
      cpu += now() - t0;
      // Not glFinish(): that keeps the game's thread out of the driver until the GPU is done, which the app never does
      GLsync done = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
      glFlush();
      while (glClientWaitSync(done, 0, 0) == GL_TIMEOUT_EXPIRED) usleep(200);
      glDeleteSync(done);
      const double took = now() - t0;
      busy += took; worst = std::max(worst, took); drawn++;
      if (took > step) late++;
    }
    next += step;
    if (now() < next) usleep((useconds_t) ((next - now()) * 1000)); else next = now();
    if (now() - report > 5000)
    {
      arcade_status_t a; arcade_status(&a);
      fprintf(stderr, "LIVE %3.0f s  game %.1f fps, %.1f ms (worst %.1f), %u late | pictures %.1f fps, %.1f ms with GPU (worst %.1f), CPU %.2f, %u over budget | %u quads, %u batches, scene %.2f ms, %u waiting | sound %u%% of blocks, %d frames missed, %u gaps, least reserve %.0f ms | GL %x %s\n",
        (now() - start) / 1000, (a.frames - before) * 1000 / (now() - report), a.emulate, a.slowest, a.late, drawn * 1000 / (now() - report), busy / std::max(drawn, 1u), worst, cpu / std::max(drawn, 1u), late, a.quads, a.batches, a.scene, a.waiting, 100 - silent * 100 / std::max(blocks.load(), 1u), (int) (a.frames - before) - (int) (a.sound_frames - soundBefore), a.sound_gaps, a.sound_reserve, glGetError(), a.error);
      if (a.failed) return 1;
      before = a.frames; soundBefore = a.sound_frames; report = now(); cpu = busy = worst = 0; drawn = late = silent = blocks = 0;
    }
  }
  _Exit(0);
}
