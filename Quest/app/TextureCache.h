#pragma once
// The game's textures decoded to RGBA8, so that the GPU can filter them. The texture sheets hold 16 bit words, and
// only the polygons that use them tell where a texture is and in which of the formats: so each combination that is
// drawn gets a copy here, with the game's own mip levels. Textures of one size share an array.
#include <GL/glew.h>
#include <cstdint>
#include <unordered_map>
#include <vector>

class TextureCache
{
public:
  struct Place { int array = -1, layer = 0; };  // array -1: not decoded yet

  void Attach(const uint16_t *sheets) { m_sheets = sheets; }
  void BeginFrame(double budget) { m_budget = budget; }   // milliseconds for decoding in this frame
  Place Find(int page, int x, int y, int width, int height, int format, bool contour);
  void Changed(int level, int x, int y, int width, int height);  // in the sheets' memory (2048 x 2048)
  GLuint Texture(int array) const { return m_arrays[array].texture; }
  size_t Bytes() const { return m_bytes; }
  size_t Count() const { return m_entries.size(); }
  unsigned waiting = 0;                                   // textures that had no time left in this frame

private:
  struct Array { GLuint texture; int width, height, layers, used; };
  struct Entry { Place place; bool dirty = true; int page, x, y, width, height, format; bool contour; };
  void Decode(const Entry &e);

  const uint16_t *m_sheets = nullptr;
  std::vector<Array> m_arrays;
  std::unordered_map<uint64_t, Entry> m_entries;
  std::vector<uint32_t> m_pixels;
  double m_budget = 0;
  size_t m_bytes = 0;
};
