// The screen to choose a game, on the panel where the arcade's picture comes later
#include "arcade.h"
#include "HeadsetScene.h"
#include "StereoShaders.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "Pkgs/imgui/imstb_truetype.h"

static const arcade_game_t s_known[] = {
  {"gunblade", "GUNBLADE NY", 8, 1.25f},
  {"lamachin", "L.A. MACHINEGUNS", 1, 12},
};

int arcade_games(const char *folder, const arcade_game_t *found[], int most)
{
  int n = 0;
  for (auto &g : s_known) if (n < most && access((std::string(folder) + "/" + g.name + ".zip").c_str(), R_OK) == 0) found[n++] = &g;
  return n;
}

namespace
{
  constexpr int W = 992, H = 768;
  struct Colour { float r, g, b; };

  struct Menu : HeadsetScene
  {
    std::vector<uint8_t> picture = std::vector<uint8_t>(W * H * 4), font;
    stbtt_fontinfo info;
    GLuint program = 0, vao = 0, texture = 0;

    bool CreateDrawing(const char *) override { return true; }
    bool Latest() override { return true; }
    bool HasScene() const override { return false; }
    void Draw(const Eye *, const StereoSettings &, int, int) override {}
    void DrawPanel(int width, int height) override
    {
      glBindTexture(GL_TEXTURE_2D, texture);
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, picture.data());
      const GLuint pictures[2] = {texture, 0};
      const bool used[2] = {true, false};
      PanelPictures(program, vao, pictures, used, false, width, height);
    }
    void Screen(float &, float &) const override {}

    bool Start()
    {
      static const char *files[] = {"/system/fonts/Roboto-Bold.ttf", "/system/fonts/Roboto-Regular.ttf", "/system/fonts/RobotoStatic-Regular.ttf", "/system/fonts/DroidSans-Bold.ttf", "/system/fonts/DroidSans.ttf"};
      for (const char *name : files) if (FILE *f = font.empty() ? fopen(name, "rb") : nullptr)
      {
        fseek(f, 0, SEEK_END); font.resize(ftell(f)); rewind(f);
        if (fread(font.data(), 1, font.size(), f) != font.size() || !stbtt_InitFont(&info, font.data(), 0)) font.clear();
        fclose(f);
      }
      if (font.empty()) printf("menu: no font\n");
      program = Program(s_panelVertex, s_panelFragment, "", false);
      glGenVertexArrays(1, &vao);
      glGenTextures(1, &texture);
      glBindTexture(GL_TEXTURE_2D, texture);
      glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      return program != 0;
    }

    void Dot(int x, int y, Colour c, float a)
    {
      if (x < 0 || y < 0 || x >= W || y >= H) return;
      uint8_t *p = &picture[(y * W + x) * 4];
      const float v[3] = {c.r, c.g, c.b};
      for (int i = 0; i < 3; i++) p[i] = (uint8_t) std::lround(p[i] + (v[i] * 255 - p[i]) * a);
    }
    void Box(int x0, int y0, int x1, int y1, Colour c) { for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) Dot(x, y, c, 1); }
    // align: 0 starts at x, 0.5 is centred on it, 1 ends there; baseline at y
    void Text(const char *text, int x, int y, float size, Colour c, float align = 0.5f)
    {
      if (font.empty()) return;
      const float scale = stbtt_ScaleForPixelHeight(&info, size);
      float at = 0;
      for (int pass = 0; pass < 2; pass++)
      {
        if (pass) at = x - at * align;
        for (const char *t = text; *t; t++)
        {
          int advance, side;
          stbtt_GetCodepointHMetrics(&info, *t, &advance, &side);
          if (pass)
          {
            int w, h, dx, dy;
            const float whole = std::floor(at);
            if (unsigned char *b = stbtt_GetCodepointBitmapSubpixel(&info, scale, scale, at - whole, 0, *t, &w, &h, &dx, &dy))
            {
              for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (b[j * w + i]) Dot((int) whole + dx + i, y + dy + j, c, b[j * w + i] / 255.0f);
              stbtt_FreeBitmap(b, nullptr);
            }
          }
          at += (advance + (t[1] ? stbtt_GetCodepointKernAdvance(&info, *t, t[1]) : 0)) * scale;
        }
      }
    }
  } s_menu;

  void Card(int i, int games, int &top, int &bottom)
  {
    const int height = 150, step = 190, first = H / 2 - 10 - (games * step - (step - height)) / 2;
    top = first + i * step; bottom = top + height;
  }

  struct Line { int x, y; float size; Colour c; const char *text; };
  constexpr Colour White = {1, 1, 1}, Grey = {0.55f, 0.6f, 0.68f}, Yellow = {1, 0.78f, 0.1f};   // yellow: names to use exactly
  void Page(const char *title, std::initializer_list<Line> lines)
  {
    for (int i = 0; i < W * H; i++) { uint8_t *p = &s_menu.picture[i * 4]; p[0] = p[1] = p[2] = 0; p[3] = 255; }
    for (int i = 0; i < 2; i++) s_menu.Text(title, 150 + i * 2, 170, 68, White, 0);   // twice: bolder
    for (auto &l : lines) s_menu.Text(l.text, l.x, l.y, l.size, l.c, 0);
  }

  void NoGames(const char *folder)
  {
    Page("No games detected", {
      {150, 280, 38, Yellow, "1"}, {205, 280, 38, White, "Copy these files from your computer"},
      {205, 336, 38, Yellow, "gunblade.zip"}, {440, 336, 33, Grey, "Gunblade NY"},
      {205, 384, 38, Yellow, "lamachin.zip"}, {440, 384, 33, Grey, "L.A. Machineguns"},
      {205, 430, 31, Grey, "One can play without the other"},
      {150, 520, 38, Yellow, "2"}, {205, 520, 38, White, "to this folder on the headset"},
      {205, 576, 38, Yellow, folder},
      {150, 666, 38, Yellow, "3"}, {205, 666, 38, White, "Close the app and start it again"}});
  }

  void DoesNotStart(const char *title, const char *why, const char *folder)
  {
    Page(title, {
      {150, 250, 38, White, "This game does not start:"},
      {150, 306, 36, Yellow, why},
      {150, 420, 38, White, "What is wrong exactly is in log.txt in this folder"},
      {150, 476, 38, Yellow, folder},
      {150, 590, 38, White, "Close the app and start it again to choose"}});
  }
}

int menu_at(int games, float x, float y)
{
  const int px = (int) ((x + 1) / 2 * W), py = (int) ((1 - y) / 2 * H);
  for (int i = 0; i < games; i++)
  {
    int top, bottom;
    Card(i, games, top, bottom);
    if (px >= 130 && px < W - 130 && py >= top && py < bottom) return i;
  }
  return -1;
}

void menu_draw(const arcade_game_t *const games[], int count, int chosen, const char *message, const char *folder, const arcade_gun_t hands[2], float light, int width, int height)
{
  static const bool good = s_menu.Start();
  if (!good) return;
  for (int i = 0; i < W * H; i++) { uint8_t *p = &s_menu.picture[i * 4]; p[0] = 6; p[1] = 8; p[2] = 14; p[3] = 255; }
  if (!folder) folder = "";
  if (!count || (chosen >= 0 && message))
  {
    if (count) DoesNotStart(games[chosen]->title, message, folder); else NoGames(folder);
    s_menu.DrawPanel(width, height);
    return;
  }
  s_menu.Text("SELECT A GAME", W / 2, 120, 60, {1, 1, 1});
  for (int i = 0; i < count; i++)
  {
    int top, bottom;
    Card(i, count, top, bottom);
    bool lit = i == chosen;
    for (int h = 0; h < 2; h++) lit |= chosen < 0 && hands[h].present && menu_at(count, hands[h].x, hands[h].y) == i;
    s_menu.Box(130, top, W - 130, bottom, lit ? Colour{1, 0.78f, 0.1f} : Colour{0.35f, 0.4f, 0.5f});
    s_menu.Box(136, top + 6, W - 136, bottom - 6, lit ? Colour{0.2f, 0.15f, 0.03f} : Colour{0.06f, 0.08f, 0.13f});
    s_menu.Text(games[i]->title, W / 2, (top + bottom) / 2 + 22, 64, {1, 1, 1});
  }
  s_menu.Text(chosen >= 0 ? "LOADING" : "POINT AND PULL THE TRIGGER", W / 2, H - 140, 34, {0.7f, 0.75f, 0.85f});
  s_menu.Text("conversion by phaseIV", W - 130, H - 36, 23, Grey, 1);
  for (int h = 0; h < 2 && chosen < 0; h++)
    if (hands[h].present)
    {
      const float x = (hands[h].x + 1) / 2 * W, y = (1 - hands[h].y) / 2 * H;
      const Colour c = h ? Colour{0.2f, 0.9f, 1} : Colour{1, 0.9f, 0.1f};
      for (int j = -26; j <= 26; j++) for (int i = -26; i <= 26; i++)
      {
        const float r = std::hypot((float) i, (float) j);
        const float ring = std::clamp(3 - std::fabs(r - 20), 0.0f, 1.0f), dot = std::clamp(4 - r, 0.0f, 1.0f);
        if (ring + dot > 0) s_menu.Dot((int) x + i, (int) y + j, c, std::max(ring, dot));
      }
    }
  if (light < 1)
  {
    const int part = (int) (std::max(light, 0.0f) * 256);
    for (int i = 0; i < W * H; i++) for (int j = 0; j < 3; j++) s_menu.picture[i * 4 + j] = (uint8_t) (s_menu.picture[i * 4 + j] * part >> 8);
  }
  s_menu.DrawPanel(width, height);
}
