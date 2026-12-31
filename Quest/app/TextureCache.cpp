#include "TextureCache.h"
#include <algorithm>
#include <chrono>

static constexpr int s_mipX[] = {0, 1024, 1536, 1792, 1920, 1984, 2016, 2032, 2040, 2044, 2046, 2047};
static constexpr int s_mipY[] = {0, 512, 768, 896, 960, 992, 1008, 1016, 1020, 1022, 1023};

// As New3D's shader: levels down to 2 texels, or the smallest side
static int Levels(int width, int height)
{
  int l = 0;
  for (int s = std::min(width, height); s > 1; s >>= 1) l++;
  return std::max(l, 1);
}

// ExtractColour() of R3DShaderCommon.h
static inline uint32_t Colour(int format, unsigned v)
{
  auto rgba = [](unsigned r, unsigned g, unsigned b, unsigned a) { return r | g << 8 | b << 16 | a << 24; };
  auto five = [](unsigned c) { return (c * 255 + 15) / 31; };
  auto grey = [&](unsigned c, unsigned a) { return rgba(c, c, c, a); };
  switch (format)
  {
  case 0: return rgba(five(v >> 10 & 31), five(v >> 5 & 31), five(v & 31), v >> 15 ? 0 : 255);
  case 1: return grey((v & 15) * 17, (v >> 4 & 15) * 17);
  case 2: return grey((v >> 4 & 15) * 17, (v & 15) * 17);
  case 3: return grey((v >> 8 & 15) * 17, (v >> 12 & 15) * 17);
  case 4: return grey((v >> 12 & 15) * 17, (v >> 8 & 15) * 17);
  case 5: return grey(v & 255, (v & 255) == 255 ? 0 : 255);
  case 6: return grey(v >> 8 & 255, (v >> 8 & 255) == 255 ? 0 : 255);
  case 7: return rgba((v >> 12 & 15) * 17, (v >> 8 & 15) * 17, (v >> 4 & 15) * 17, (v & 15) * 17);
  default: { const unsigned n = v >> ((format - 8) * 4) & 15; return grey(n * 17, n == 15 ? 0 : 255); }
  }
}

void TextureCache::Decode(const Entry &e)
{
  const Array &a = m_arrays[e.place.array];
  glBindTexture(GL_TEXTURE_2D_ARRAY, a.texture);
  for (int l = 0; l < Levels(e.width, e.height); l++)
  {
    const int w = std::max(e.width >> l, 1), h = std::max(e.height >> l, 1);
    m_pixels.resize(w * h);
    for (int y = 0; y < h; y++)
    {
      const uint16_t *row = m_sheets + (size_t) (e.page * 1024 + s_mipY[l] + (((e.y >> l) + y) & (1023 >> l))) * 2048 + s_mipX[l];
      uint32_t *out = &m_pixels[y * w];
      for (int x = 0; x < w; x++) out[x] = Colour(e.format, row[((e.x >> l) + x) & (2047 >> l)]);
    }
    if (e.contour)
    {
      // Cut out texels take the colour of a neighbour that isn't, or their own would show along the edge
      for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
          uint32_t &p = m_pixels[y * w + x];
          if (p >> 24) continue;
          unsigned r = 0, g = 0, b = 0, n = 0;
          for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
            {
              const uint32_t q = m_pixels[((y + dy + h) % h) * w + (x + dx + w) % w];
              if (q >> 24) { r += q & 255; g += q >> 8 & 255; b += q >> 16 & 255; n++; }
            }
          if (n) p = r / n | g / n << 8 | b / n << 16;
        }
    }
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, l, 0, 0, e.place.layer, w, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, m_pixels.data());
  }
}

TextureCache::Place TextureCache::Find(int page, int x, int y, int width, int height, int format, bool contour)
{
  // Sizes are powers of two from 32 to 1024
  const uint64_t key = (uint64_t) page | (uint64_t) (x & 2047) << 1 | (uint64_t) (y & 1023) << 12 | (uint64_t) width << 22 | (uint64_t) height << 34 | (uint64_t) format << 46 | (uint64_t) contour << 50;
  Entry &e = m_entries[key];
  if (!e.dirty) return e.place;
  if (m_budget <= 0) { waiting++; return {}; }
  const auto start = std::chrono::steady_clock::now();
  if (e.place.array < 0)
  {
    e.page = page; e.x = x; e.y = y; e.width = width; e.height = height; e.format = format; e.contour = contour;
    size_t i = 0;
    while (i < m_arrays.size() && (m_arrays[i].width != width || m_arrays[i].height != height || m_arrays[i].used == m_arrays[i].layers)) i++;
    if (i == m_arrays.size())
    {
      Array a = {0, width, height, std::clamp(4 * 1024 * 1024 / (width * height * 4), 4, 256), 0};
      glGenTextures(1, &a.texture);
      glBindTexture(GL_TEXTURE_2D_ARRAY, a.texture);
      glTexStorage3D(GL_TEXTURE_2D_ARRAY, Levels(width, height), GL_RGBA8, width, height, a.layers);
      m_bytes += (size_t) width * height * a.layers * 16 / 3;
      m_arrays.push_back(a);
    }
    e.place = {(int) i, m_arrays[i].used++};
  }
  Decode(e);
  e.dirty = false;
  m_budget -= std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  return e.place;
}

void TextureCache::Changed(int level, int x, int y, int width, int height)
{
  const bool all = width == 2048 && height == 2048;
  const int page = y / 1024;
  const int left = x - s_mipX[level], top = y % 1024 - s_mipY[level];
  for (auto &[key, e] : m_entries)
  {
    if (e.dirty) continue;
    const int w = std::max(e.width >> level, 1), h = std::max(e.height >> level, 1), ex = e.x >> level, ey = e.y >> level;
    // A texture over the edge of the sheet goes on at the other side: count it as changed
    const bool wraps = ex + w > (2048 >> level) || ey + h > (1024 >> level);
    if (all || (e.page == page && (wraps || (ex < left + width && left < ex + w && ey < top + height && top < ey + h)))) e.dirty = true;
  }
}
