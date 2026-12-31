#pragma once
// Counts what a game asks of the 3D renderer (bench with BENCH_SCENE=1, or 2 to include what is outside its view)
#include "Graphics/New3D/New3D.h"
#include <chrono>
#include <map>
#include <set>
#include <string>

struct SceneProbe : New3D::CNew3D
{
  struct Counts { int viewports = 0, models = 0, meshes = 0, quads = 0, translucent = 0, layered = 0, overlay = 0, dynamic = 0; double ms = 0; };
  Counts sum, worst; int frames = 0, total = 0, los = 0, spot = 0, scroll = 0, off = 0;
  unsigned long long uploaded = 0; int uploads = 0;
  std::map<std::string, int> kinds;

  SceneProbe(const Util::Config::Node &c, const std::string &n, bool all) : CNew3D(c, n) { m_cullNothing = all; }
  Result Init(unsigned, unsigned, unsigned xRes, unsigned yRes, unsigned, unsigned, unsigned) override
  { m_xRes = m_totalXRes = xRes; m_yRes = m_totalYRes = yRes; m_xRatio = m_yRatio = 1; return Result::OKAY; }
  void UploadTextures(unsigned, unsigned, unsigned, unsigned w, unsigned h) override { uploads++; uploaded += w * h * 2; }

  void RenderFrame() override
  {
    const auto t = std::chrono::steady_clock::now();
    const bool on = BuildScene();
    Counts c; c.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
    total++;
    if (!on) { off++; }
    c.dynamic = (int) m_polyBufferRam.size() / 4;
    for (auto &n : m_nodes)
    {
      const auto &v = n.viewport;
      if (n.models.empty()) continue;
      c.viewports++;
      int q0 = c.quads;
      for (auto &m : n.models)
      {
        if (m.meshes->empty()) continue;
        c.models++;
        for (auto &s : *m.meshes)
        {
          const int q = s.vertexCount / 4;
          c.meshes++; c.quads += q;
          if (s.polyAlpha || s.textureAlpha || m.alpha < 1) c.translucent += q;
          if (s.layered) c.layered += q;
          if (s.highPriority) c.overlay += q;
        }
      }
      if (v.losPosX || v.losPosY) los++;
      if (v.spotColor[0] + v.spotColor[1] + v.spotColor[2] > 0) spot++;
      if (v.scrollFog > 0) scroll++;
      char b[200]; snprintf(b, sizeof b, "pri %d  at %.0f,%.0f size %.0fx%.0f  tan l %.3f r %.3f t %.3f b %.3f", v.priority, v.vpX, v.vpY, v.vpWidth, v.vpHeight, v.angle_left, v.angle_right, v.angle_top, v.angle_bottom);
      if (c.quads > q0) kinds[b]++;
    }
#define EACH(f) sum.f += c.f; if (c.f > worst.f) worst.f = c.f;
    EACH(viewports) EACH(models) EACH(meshes) EACH(quads) EACH(translucent) EACH(layered) EACH(overlay) EACH(dynamic) EACH(ms)
#undef EACH
    if (++frames == 300)
    {
#define F(f) sum.f / 300, worst.f
      fprintf(stderr, "SCENE to %5d avg/max: views %d/%d models %d/%d meshes %d/%d quads %d/%d translucent %d/%d layered %d/%d overlay %d/%d dynamic %d/%d  build %.2f/%.2f ms  rom quads %zu | los %d spot %d scrollfog %d off %d uploads %d (%llu KB)\n",
        total, F(viewports), F(models), F(meshes), F(quads), F(translucent), F(layered), F(overlay), F(dynamic), F(ms), m_polyBufferRom.size() / 4, los, spot, scroll, off, uploads, uploaded / 1024);
#undef F
      sum = worst = {}; frames = los = spot = scroll = off = uploads = 0; uploaded = 0;
    }
  }
  void PrintKinds() { for (auto &k : kinds) fprintf(stderr, "VIEW %6d x %s\n", k.second, k.first.c_str()); }
};
