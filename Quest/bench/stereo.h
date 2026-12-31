#pragma once
// BENCH_STEREO=<frame,frame,...>: draws these frames as the headset would, without one on: times them and writes
// stereo-<frame>.ppm (left eye) and panel-<frame>.ppm. BENCH_HEAD=<yaw degrees> looks aside.
#include "../app/SpaceScene.h"
#include "../app/StereoScene.h"
#include <EGL/egl.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <cmath>

struct StereoTest
{
  // BENCH_SIZE=1680x1760: the size of an eye's picture in the headset
  int W = 2016, H = 2112;
  static constexpr int PW = 1488, PH = 1152;
  HeadsetScene *scene = nullptr;
  std::vector<unsigned> frames;
  std::function<const uint32_t *(unsigned)> reference;   // the emulator's own picture of the frame
  GLuint colour, depth, panel, fbo[3];

  static void Context()
  {
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(d, nullptr, nullptr);
    const EGLint a[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_NONE};
    EGLConfig c; EGLint n = 0;
    eglChooseConfig(d, a, &c, 1, &n);
    const EGLint v[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE}, p[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLContext x = eglCreateContext(d, c, EGL_NO_CONTEXT, v);
    EGLSurface s = eglCreatePbufferSurface(d, c, p);
    if (!eglMakeCurrent(d, s, s, x)) { fprintf(stderr, "no GL context: %x\n", eglGetError()); exit(1); }
    fprintf(stderr, "GL %s, %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
  }

  void Start()
  {
    for (const char *p = getenv("BENCH_STEREO"); p; p = strchr(p, ',') ? strchr(p, ',') + 1 : nullptr) frames.push_back(atoi(p));
    if (!scene->CreateDrawing()) { fflush(stdout); exit(1); }
    Targets();
  }

  void Targets()
  {
    if (const char *size = getenv("BENCH_SIZE")) sscanf(size, "%dx%d", &W, &H);
    auto multiview = (PFNGLFRAMEBUFFERTEXTUREMULTISAMPLEMULTIVIEWOVRPROC) eglGetProcAddress("glFramebufferTextureMultisampleMultiviewOVR");
    glGenFramebuffers(3, fbo);
    glGenTextures(1, &colour); glDisable(0x8DB9 /* GL_FRAMEBUFFER_SRGB_EXT, as the app */); glBindTexture(GL_TEXTURE_2D_ARRAY, colour); glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_SRGB8_ALPHA8, W, H, 2);
    glGenTextures(1, &depth); glBindTexture(GL_TEXTURE_2D_ARRAY, depth); glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH32F_STENCIL8, W, H, 2);
    glGenTextures(1, &panel); glBindTexture(GL_TEXTURE_2D, panel); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, PW, PH);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
    multiview(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, colour, 0, 4, 0, 2);
    multiview(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, depth, 0, 4, 0, 2);
    fprintf(stderr, "eye framebuffer %x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[1]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, panel, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[2]);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, colour, 0, 0);
    fprintf(stderr, "GL error %x\n", glGetError());
  }

  static void Save(const char *kind, unsigned frame, int w, int h)
  {
    std::vector<unsigned char> p(w * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, p.data());
    char name[64]; snprintf(name, sizeof name, "%s-%u.ppm", kind, frame);
    if (FILE *f = fopen(name, "wb")) { fprintf(f, "P6 %d %d 255\n", w, h); for (int y = h - 1; y >= 0; y--) for (int x = 0; x < w; x++) fwrite(&p[(y * w + x) * 4], 1, 3, f); fclose(f); }
  }

  void Frame(unsigned frame)
  {
    // BENCH_SWEEP=<step>: the time of a picture every so many frames
    const char *sweep = getenv("BENCH_SWEEP");
    const bool swept = sweep && frame % atoi(sweep) == 0;
    // BENCH_TRANSLUCENT=<step>: how many translucent polygons, and of those in layer 1, every so many frames
    if (const char *step = getenv("BENCH_TRANSLUCENT")) if (frame % atoi(step) == 0 && scene->Latest())
      fprintf(stderr, "TRANS %u %u %u of %u\n", frame, scene->stats.translucent, scene->stats.layer1, scene->stats.quads);
    if ((!swept && std::find(frames.begin(), frames.end(), frame) == frames.end()) || !scene->Latest()) return;
    const char *head = getenv("BENCH_HEAD"), *units = getenv("BENCH_UNITS");
    const float half = (head ? atof(head) : 0) * M_PI / 360;
    Eye eyes[2];
    for (int e = 0; e < 2; e++)
    {
      const float x = e ? 0.032f : -0.032f;
      eyes[e] = {{0, std::sin(half), 0, std::cos(half)}, {x * std::cos(2 * half), 0, -x * std::sin(2 * half)}, e ? -0.84f : -1.38f, e ? 1.38f : 0.84f, 0.97f, -1.43f};
    }
    StereoSettings set;
    if (units) set.unitsPerMetre = atof(units);
    auto now = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    double cpu = 0, gpu = 0;
    auto time = [&](int w, int h, int runs) {
      double t0 = 0;
      const int warm = runs / 4;
      for (int i = 0; i < runs; i++)
      {
        if (i == warm) { glFinish(); t0 = now(); cpu = 0; }
        const double t = now();
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
        scene->Draw(eyes, set, w, h);
        const GLenum gone = GL_DEPTH_STENCIL_ATTACHMENT; glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &gone);
        glFlush();
        cpu += now() - t;
      }
      glFinish();
      cpu /= runs - warm;
      return (now() - t0) / (runs - warm);
    };
    // The arcade's own view, against the emulator's picture (0xAARRGGBB, without what is in front of the 3D)
    if (reference)
    {
      float x, y; scene->Screen(x, y);
      const Eye seat = {{0, 0, 0, 1}, {0, 0, 0}, -x, x, y, -y}, both[2] = {seat, seat};
      StereoSettings same = set; same.textureDetail = 0;
      glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
      scene->Draw(both, same, 496, 384);
      glBindFramebuffer(GL_FRAMEBUFFER, fbo[2]);
      Save("arcade", frame, 496, 384);
      std::vector<unsigned char> p(496 * 384 * 4);
      glReadPixels(0, 0, 496, 384, GL_RGBA, GL_UNSIGNED_BYTE, p.data());
      const uint32_t *r = reference(frame);
      unsigned within[4] = {}; double sum = 0;
      for (int i = 0; i < 496 * 384; i++)
      {
        const unsigned char *a = &p[((383 - i / 496) * 496 + i % 496) * 4];
        const int d = std::max({std::abs(a[0] - int(r[i] >> 16 & 255)), std::abs(a[1] - int(r[i] >> 8 & 255)), std::abs(a[2] - int(r[i] & 255))});
        sum += d; within[0] += d == 0; within[1] += d <= 8; within[2] += d <= 32; within[3] += d <= 96;
      }
      const double all = 496 * 384 / 100.0;
      fprintf(stderr, "SAME %u: %.1f%% equal, %.1f%% within 8, %.1f%% within 32, %.1f%% within 96, average %.2f of 255\n", frame, within[0] / all, within[1] / all, within[2] / all, within[3] / all, sum / all / 100);
    }
    if (swept)
    {
      const double ms = time(W, H, 12);
      fprintf(stderr, "SWEEP %u %.2f ms, %u of %u quads, %u translucent\n", frame, ms, scene->drawnQuads, scene->stats.quads, scene->stats.translucent);
      return;
    }
    // BENCH_PARTS=1: the time without each kind of batch, and at a quarter of the pixels
    if (getenv("BENCH_PARTS"))
    {
      static const struct { const char *name; unsigned without; int divide; } parts[] = {
        {"all", 0, 1}, {"quarter size", 0, 2}, {"no opaque", 1u << 0, 1}, {"no contour", 1u << 1, 1},
        {"no transl. depth", 1u << 3, 1}, {"no translucent", 1u << 2 | 1u << 3, 1}, {"nothing", ~0u, 1}, {"all again", 0, 1}};
      for (auto &p : parts) { scene->leaveOut = p.without; fprintf(stderr, "PART %u %-16s %6.2f ms\n", frame, p.name, time(W / p.divide, H / p.divide, 40)); }
      scene->leaveOut = 0;
    }
    // BENCH_VARIANTS=<define,define,...>: the time with each of them in the shaders
    if (const char *list = getenv("BENCH_VARIANTS"))
    {
      std::string all = list;
      fprintf(stderr, "VARIANT %-16s %6.2f ms\n", "quarter size", time(W / 2, H / 2, 40));
      while (!all.empty())
      {
        const size_t comma = all.find(',');
        const std::string one = all.substr(0, comma);
        all = comma == std::string::npos ? "" : all.substr(comma + 1);
        scene->CreateDrawing(("#define " + one + "\n").c_str());
        fprintf(stderr, "VARIANT %-16s %6.2f ms\n", one.c_str(), time(W, H, 40));
      }
      scene->CreateDrawing();
    }
    // BENCH_PICTURES=<define,define,...>: a picture with each of them in the shaders
    if (const char *list = getenv("BENCH_PICTURES"))
    {
      std::string all = list;
      while (!all.empty())
      {
        const size_t comma = all.find(',');
        const std::string one = all.substr(0, comma);
        all = comma == std::string::npos ? "" : all.substr(comma + 1);
        std::string define = one; if (define.find('=') != std::string::npos) define[define.find('=')] = ' ';
        scene->CreateDrawing(("#define " + define + "\n").c_str());
        time(W, H, 1);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[2]); Save(one.c_str(), frame, W, H);
      }
      scene->CreateDrawing();
    }
    gpu = time(W, H, 40);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[2]); Save("stereo", frame, W, H);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[1]); scene->DrawPanel(PW, PH); Save("panel", frame, PW, PH);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    const auto &s = scene->stats;
    fprintf(stderr, "BENT none %u uv %u normal %u uv+normal %u shade %u uv+shade %u\n", s.bentBy[0], s.bentBy[1], s.bentBy[2], s.bentBy[3], s.bentBy[4], s.bentBy[5]);
    fprintf(stderr, "STEREO %5u  %5.2f ms per picture (both eyes), CPU %.2f ms | %u of %u quads, %u translucent, %u bent, %u raw, %u meshes, %u batches, %u waiting, %zu MB | read %.2f pack %.2f 2D %.2f ms | depth 10/50/90%% %.0f %.0f %.0f | GL error %x\n",
      frame, gpu, cpu, scene->drawnQuads, s.quads, s.translucent, s.bent, s.raw, s.draws, s.batches, s.waiting, s.textures >> 20, s.build, s.pack, s.upload, s.depth[0], s.depth[1], s.depth[2], glGetError());
  }
};
