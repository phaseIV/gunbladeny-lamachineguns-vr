#pragma once
// The shaders of SpaceScene. The fragment shader is that of Model1Render.cpp's Model 2 pass (MAME's rasterizer: the
// same whole number arithmetic for textures and colours), with tables in textures and per pixel of the headset.

#define SPACE_EYES R"glsl(
layout(std140, binding = 0) uniform Eyes {
  vec4 rows[6];        // three per eye: from the game's camera to the eye
  vec4 position[2];    // the eye from the game's camera, in the game's units
  vec4 frustum[2];
  vec4 detail;         // x: added to the mip level, in 1/128; y: one more than the number of polygons; zw: tangents of the arcade screen
};
)glsl"

static const char s_spaceVertex[] = SPACE_EYES R"glsl(
layout(std430, binding = 0) readonly buffer Polygons { uint polygons[]; };   // see SpaceScene::Pack()
layout(std430, binding = 1) readonly buffer List { uint list[]; };

out vec2 fsUV;
out vec3 fsRoom;             // from the eye, in the game's units
out vec3 fsSeen;             // from the game's camera: arcade pixels times depth, depth
out vec4 corners01, corners23;   // see WholeQuad()
out float share;
flat out vec2 extraUV;
flat out uint bent;
flat out vec4 fsClip;
flat out uvec3 fsData;
flat out vec4 fsFlat;        // centre on the arcade screen, 1 if it has an own window, added to the mip level

uint q;
vec2 centre;
vec3 Seen(uint corner) { uint at = q + corner * 5u; return uintBitsToFloat(uvec3(polygons[at], polygons[at + 1u], polygons[at + 2u])); }
vec2 UV(uint corner) { uint at = q + corner * 5u + 3u; return uintBitsToFloat(uvec2(polygons[at], polygons[at + 1u])); }
// The camera's axis isn't always in the middle of the screen
vec3 Room(vec3 p) { return vec3((p.xy + vec2(centre.x - 248.0, 192.0 - centre.y) * p.z) * detail.z / 248.0, -p.z); }

void main()
{
  uint rank = list[gl_VertexID >> 2], v = uint(gl_VertexID & 3);
  q = rank * 28u;
  centre = uintBitsToFloat(uvec2(polygons[q + 20u], polygons[q + 21u]));
  uvec2 clip = uvec2(polygons[q + 22u], polygons[q + 23u]);
  uint flags = polygons[q + 27u];     // 1: one side, 2: the arcade's camera sees the back, 4: the texture isn't flat over the four corners
  fsClip = vec4(clip & 0xffffu, clip >> 16).xzyw;
  fsData = uvec3(polygons[q + 24u], polygons[q + 25u], polygons[q + 26u]);
  fsSeen = Seen(v);
  fsUV = UV(v);

  vec3 eye = position[VIEW].xyz;
  vec3 c0 = Room(Seen(0u)), c1 = Room(Seen(1u)), c2 = Room(Seen(2u)), c3 = Room(Seen(3u));
  // Which side this eye sees, and how much more or less from aside than the arcade's camera: that is in the mip level
  vec3 normal = cross(c2 - c0, c3 - c1);
  float before = dot(normal, c0), now = dot(normal, c0 - eye);
  if ((flags & 1u) != 0u && (before * now < 0.0) != ((flags & 2u) != 0u)) {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    return;
  }
  float aside = before == 0.0 || now == 0.0 ? 0.0 : clamp(-128.0 * log2(abs(now / before)), -1280.0, 1280.0);
  fsFlat = vec4(centre, (flags & 8u) != 0u ? 1.0 : 0.0, detail.x + aside);

  vec3 p = Room(fsSeen);
  fsRoom = p - eye;
  vec3 e = vec3(dot(rows[VIEW * 3].xyz, fsRoom), dot(rows[VIEW * 3 + 1].xyz, fsRoom), dot(rows[VIEW * 3 + 2].xyz, fsRoom));
  vec4 f = frustum[VIEW];
  // The place in the arcade's order instead of a distance: the first in front. The end is only for the near plane
  float depth = 1.0 - float(rank + 1u) / detail.y;
  gl_Position = vec4(e.x * f.x + e.z * f.z, e.y * f.y + e.z * f.w, depth * -e.z + 1e-5 * (1.0 - depth), -e.z);

  bent = 0u; extraUV = vec2(0.0); corners01 = corners23 = vec4(0.0); share = 0.0;
  if ((flags & 4u) != 0u) {
    bent = 1u;
    vec3 x = normalize(c2 - c0), y = normalize(cross(normal, x));
    mat3x2 flatten = transpose(mat2x3(x, y));
    corners01 = vec4(flatten * (c0 - p), flatten * (c1 - p));
    corners23 = vec4(flatten * (c2 - p), flatten * (c3 - p));
    share = v == 3u ? 1.0 : 0.0;
    // What the last corner has more than the plane through the others
    vec2 a = flatten * (c1 - c0), b = flatten * (c2 - c0), c = flatten * (c3 - c0);
    float area = a.x * b.y - a.y * b.x;
    if (area == 0.0) bent = 0u;
    else extraUV = UV(3u) - UV(0u) - (c.x * b.y - c.y * b.x) / area * (UV(1u) - UV(0u)) - (a.x * c.y - a.y * c.x) / area * (UV(2u) - UV(0u));
  }
}
)glsl";

static const char s_spaceFragment[] = SPACE_EYES R"glsl(
layout(binding = 0) uniform usampler2D texRAM0;     // texture RAM: 2x2 texel blocks, a mip level per hardware level
layout(binding = 1) uniform usampler2D texRAM1;
layout(binding = 2) uniform usampler2D lumaRAM;     // the tables: 256 a row
layout(binding = 3) uniform usampler2D colorXlat;
layout(binding = 4) uniform usampler2D palRAM;
layout(binding = 5) uniform usampler2D gammaTable;

in vec2 fsUV;
in vec3 fsRoom;
in vec3 fsSeen;
in vec4 corners01, corners23;
in float share;
flat in vec2 extraUV;
flat in uint bent;
flat in vec4 fsClip;
flat in uvec3 fsData;
flat in vec4 fsFlat;
out vec4 fragColor;

const uvec4 log2Table[32] = uvec4[32](
  uvec4(0u, 2u, 5u, 8u), uvec4(11u, 14u, 16u, 19u), uvec4(22u, 25u, 27u, 30u), uvec4(33u, 35u, 38u, 40u),
  uvec4(43u, 46u, 48u, 51u), uvec4(53u, 56u, 58u, 61u), uvec4(63u, 65u, 68u, 70u), uvec4(73u, 75u, 77u, 80u),
  uvec4(82u, 84u, 87u, 89u), uvec4(91u, 93u, 96u, 98u), uvec4(100u, 102u, 104u, 106u), uvec4(109u, 111u, 113u, 115u),
  uvec4(117u, 119u, 121u, 123u), uvec4(125u, 127u, 129u, 132u), uvec4(134u, 136u, 138u, 140u), uvec4(141u, 143u, 145u, 147u),
  uvec4(149u, 151u, 153u, 155u), uvec4(157u, 159u, 161u, 162u), uvec4(164u, 166u, 168u, 170u), uvec4(172u, 173u, 175u, 177u),
  uvec4(179u, 181u, 182u, 184u), uvec4(186u, 188u, 189u, 191u), uvec4(193u, 194u, 196u, 198u), uvec4(200u, 201u, 203u, 205u),
  uvec4(206u, 208u, 209u, 211u), uvec4(213u, 214u, 216u, 218u), uvec4(219u, 221u, 222u, 224u), uvec4(225u, 227u, 229u, 230u),
  uvec4(232u, 233u, 235u, 236u), uvec4(238u, 239u, 241u, 242u), uvec4(244u, 245u, 247u, 248u), uvec4(250u, 251u, 253u, 254u));

uint table(usampler2D t, uint i) { return texelFetch(t, ivec2(i & 255u, i >> 8), 0).r; }

// voodoo_render.cpp's fast_log2 (as MAME's rasterizer)
int fastLog2(float value)
{
  if (value < 0.0)
    return 0;
  uint ival = floatBitsToUint(value) >> 16;
  int e = int(ival >> 7) - 127;
  return e * 256 + int(log2Table[(ival & 127u) >> 2][ival & 3u]);
}

uint LERP(uint x, uint y, uint a)
{
  return (x + (((y - x) * a) >> 8)) & 0x00ff00ffu;
}

// (a branch, not ?:, so that only one of the fetches is made)
uint sheetBlock(uint sheet, ivec2 p, int level)
{
  if (sheet == 0u)
    return texelFetch(texRAM0, p, level).r;
  return texelFetch(texRAM1, p, level).r;
}

// A texel of mip level 'level' (0 for microtextures) at x, y of the texture
// at baseX, baseY (the level's position in the logical 2048x1024 sheet)
uint getTexel(uint baseX, uint baseY, int x, int y, uint sheet, int level)
{
  int x2 = int(baseX) + x;
  int y2 = int(baseY) + y;
  uint texel = 0u;
  // the level's image: the bottom right (2048 >> level) x (1024 >> level)
  int lx = 2048 - (2048 >> level);
  int ly = 1024 - (1024 >> level);
  if (level <= 9 && x2 >= lx && x2 < 2048 && y2 >= ly && y2 < 1024)
    texel = sheetBlock(sheet, ivec2((x2 - lx) >> 1, (y2 - ly) >> 1), level);
  else
  {
    // past the sheet's edges: the RAM address as MAME (the sheet is stored
    // folded, 1024x2048) in level 0 (the first half of the RAM, as uploaded)
    if (x2 >= 1024)
    {
      x2 -= 1024;
      y2 ^= 1024;
    }
    int offset = (y2 / 2) * 512 + (x2 / 2);
    if (offset >= 0 && offset < 512 * 1024)
    {
      int bx = offset & 511, by = offset >> 9;
      texel = sheetBlock(sheet, by < 512 ? ivec2(bx, by) : ivec2(bx + 512, by - 512), 0);
    }
  }
  if ((y & 1) == 0)
    texel >>= 8;
  if ((x & 1) == 0)
    texel >>= 4;
  return texel & 0x0fu;
}

// fetch_bilinear_texel
uint fetchTexel(bool translucent, uint th0, uint th2, int miplevel, int u, int v)
{
  uint mirrX = (th0 >> 8) & 1u;
  uint mirrY = (th0 >> 9) & 1u;
  uint wrapX = (th0 >> 6) & 1u & ~mirrX;
  uint wrapY = (th0 >> 7) & 1u & ~mirrY;
  uint texSwap = (th2 >> 12) & 1u;        // texsheet[0] is texture RAM 1 if set
  uint texW, texH, texX, texY, sheet;

  if (miplevel == -1)
  {
    // microtexture
    uint minlod = (th0 >> 10) & 3u;
    texW = 128u;
    texH = 128u;
    texX = ((th2 >> 13) & 1u) * 128u;
    texY = ((th2 >> 14) & 3u) * 128u;
    sheet = texSwap ^ 1u;
    u <<= (1 << minlod);
    v <<= (1 << minlod);
  }
  else
  {
    texW = (32u << (th0 & 7u)) >> uint(miplevel);
    texH = (32u << ((th0 >> 3) & 7u)) >> uint(miplevel);
    texX = ((32u * (th2 & 0x3fu) - 2048u) >> uint(miplevel)) & 2047u;
    texY = ((32u * ((th2 >> 6) & 0x1fu) - 1024u) >> uint(miplevel)) & 1023u;
    sheet = texSwap ^ uint(miplevel & 1);
    u >>= miplevel;
    v >>= miplevel;
  }

  if (mirrX != 0u && (uint(u) & (texW << 8)) != 0u)
    u = ~u;
  if (mirrY != 0u && (uint(v) & (texH << 8)) != 0u)
    v = ~v;

  // subtract 1/2 texel
  u -= 0x80;
  v -= 0x80;

  uint ufrac = uint(u) & 0xffu;
  uint vfrac = uint(v) & 0xffu;

  uint u0 = uint(u >> 8) & (texW - 1u);
  uint u1 = (u0 + 1u) & (texW - 1u);
  uint v0 = uint(v >> 8) & (texH - 1u);
  uint v1 = (v0 + 1u) & (texH - 1u);

  // clamp the texture coordinates if smooth wrapping is not enabled
  if (wrapX == 0u && u1 == 0u)
  {
    if (ufrac >= 0x80u) { u0 = u1; u1++; ufrac = 0u; }
    else                { u1 = u0; u0--; ufrac = 0x100u; }
  }
  if (wrapY == 0u && v1 == 0u)
  {
    if (vfrac >= 0x80u) { v0 = 0u; v1++; vfrac = 0u; }
    else                { v1 = v0; v0--; vfrac = 0x100u; }
  }

  uint tex00 = getTexel(texX, texY, int(u0), int(v0), sheet, max(miplevel, 0)) << 4;
  uint tex01 = getTexel(texX, texY, int(u1), int(v0), sheet, max(miplevel, 0)) << 4;
  uint tex10 = getTexel(texX, texY, int(u0), int(v1), sheet, max(miplevel, 0)) << 4;
  uint tex11 = getTexel(texX, texY, int(u1), int(v1), sheet, max(miplevel, 0)) << 4;

  if (translucent)
  {
    // pack the alpha components into the upper 16 bits
    if (tex00 != 0xf0u) tex00 |= 0x00800000u;
    if (tex01 != 0xf0u) tex01 |= 0x00800000u;
    if (tex10 != 0xf0u) tex10 |= 0x00800000u;
    if (tex11 != 0xf0u) tex11 |= 0x00800000u;

    // if a texel is transparent, it takes the luma value of the neighboring texel
    if (tex00 == 0x000000f0u) tex00 = tex01 & 0xffu;
    if (tex01 == 0x000000f0u) tex01 = tex00 & 0xffu;
    if (tex10 == 0x000000f0u) tex10 = tex11 & 0xffu;
    if (tex11 == 0x000000f0u) tex11 = tex10 & 0xffu;
  }

  uint tex0x = LERP(tex00, tex01, ufrac);
  uint tex1x = LERP(tex10, tex11, ufrac);

  if (translucent)
  {
    if (tex0x == 0x000000f0u) tex0x = tex1x & 0xffu;
    if (tex1x == 0x000000f0u) tex1x = tex0x & 0xffu;
  }

  return LERP(tex0x, tex1x, vfrac);
}

uint xlat(uint i) { return table(colorXlat, i) & 0xffu; }
uint gammaOf(uint i) { return table(gammaTable, i); }
uint palette(uint i) { return table(palRAM, i); }
uint lumaOf(uint i) { return table(lumaRAM, i); }

#ifdef BLENDED
layout(location = 0) uniform float seeThrough;
#endif

vec4 shade(uint color, uint luma)
{
  // 6 bits of luma and 5 bits per colour component index the colour tables
  uint r = gammaOf(xlat(0x0000u + (((color >>  0) & 0x1fu) << 8) + luma));
  uint g = gammaOf(xlat(0x2000u + (((color >>  5) & 0x1fu) << 8) + luma));
  uint b = gammaOf(xlat(0x4000u + (((color >> 10) & 0x1fu) << 8) + luma));
#ifdef BLENDED
  // As light: see SpaceScene::Draw()
  vec3 c = vec3(float(r), float(g), float(b)) / 255.0;
  // Gunblade's flash over a player's half when they are hit: flat pale polygons right in front of the eyes, which nothing
  // else uses. A quarter of the light looks about half see-through; the arcade's half looks nearly white
  bool hit = (fsData.x & 0xffffu) == 0x80c0u && fsData.y == 0x2d000000u;
  return vec4(mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045))), hit ? 0.25 : seeThrough);
#else
  return vec4(vec3(float(r), float(g), float(b)) / 255.0, 1.0);
#endif
}

// The GPU interpolates over two triangles, the Model 2 over the whole quad: see StereoShaders.h
float Tangent(vec2 a, vec2 b, float ra, float rb)
{
  float area = a.x * b.y - a.y * b.x;
  return abs(area) < 1e-4 * ra * rb ? 1e9 : (ra * rb - dot(a, b)) / area;
}
vec2 WholeQuad(vec2 uv)
{
  vec4 r = vec4(length(corners01.xy), length(corners01.zw), length(corners23.xy), length(corners23.zw));
  vec4 t = vec4(Tangent(corners01.xy, corners01.zw, r.x, r.y), Tangent(corners01.zw, corners23.xy, r.y, r.z),
                Tangent(corners23.xy, corners23.zw, r.z, r.w), Tangent(corners23.zw, corners01.xy, r.w, r.x));
  if (any(greaterThan(t, vec4(1e8)))) return uv;    // on an edge the two are the same
  vec4 w = (t + t.wxyz) / r;
  float sum = w.x + w.y + w.z + w.w;
  return abs(sum) < 1e-9 ? uv : uv + extraUV * (w.w / sum - share);
}

void main()
{
#ifndef PLAIN
  // Where the arcade shows this. The whole screen has no edges here
  if (fsFlat.z > 0.0) {
    vec2 at = fsFlat.xy + vec2(fsSeen.x, -fsSeen.y) / fsSeen.z;
    if (fsSeen.z <= 0.0 || (fsClip.x > 0.0 && at.x < fsClip.x) || (fsClip.y > 0.0 && at.y < fsClip.y) ||
        (fsClip.z < 495.0 && at.x > fsClip.z + 1.0) || (fsClip.w < 383.0 && at.y > fsClip.w + 1.0)) discard;
  }
#endif

  uint th0 = fsData.x & 0xffffu;
  uint th1 = fsData.x >> 16;
  uint th2 = fsData.y & 0xffffu;
  uint th3 = fsData.y >> 16;
  uint lumaValue = fsData.z & 0xffu;
  int  texlod = int(fsData.z) >> 16;
  uint renderer = (th0 >> 13) & 3u;       // bit 1 = textured, bit 0 = translucent
#ifdef PLAIN
  const bool translucent = false;
#else
  bool translucent = (renderer & 1u) != 0u;
#endif

  uint colorbase = (th3 >> 6) & 0x3ffu;
  if ((renderer & 2u) == 0u)
  {
    uint color = palette(colorbase + 0x1000u) & 0xffffu;
    fragColor = shade(color, lumaValue >> 2);
    return;
  }

  uint lumabase = (th1 & 0xffu) << 7;
  uint texW = 32u << (th0 & 7u), texH = 32u << ((th0 >> 3) & 7u);
  int maxLevel = findMSB(min(texW, texH)) - 1;   // down to 2x2
  bool utex = ((th0 >> 12) & 1u) != 0u;
  int utexminlod = int((th0 >> 10) & 3u);

  // The arcade takes the depth for the mip level. Beside its screen the distance, without a step at the edge
  float edge = 1.0 / sqrt(1.0 + dot(detail.zw, detail.zw));
  int arcade = -texlod + fastLog2(max(-fsRoom.z, length(fsRoom) * edge)) + int(floor(fsFlat.w - detail.x));
  int mml = arcade + int(detail.x);
  int level = clamp(mml >> 7, 0, maxLevel);
  vec2 uv = bent != 0u ? WholeQuad(fsUV) : fsUV;
  int u = int(uv.x * 256.0);
  int v = int(uv.y * 256.0);

  // The second level (or the microtexture) is only read when it is blended
  // in: LERP(t, x, 0) = t
  uint t = fetchTexel(translucent, th0, th2, level, u, v);
  if (mml > 0 && level < maxLevel)
  {
    uint w = uint((mml & 127) << 1);
    if (w != 0u)
      t = LERP(t, fetchTexel(translucent, th0, th2, level + 1, u, v), w);
  }
  else if (utex && arcade < 0)
  {
    uint w = uint(min(-arcade >> utexminlod, 127));
    if (w != 0u)
      t = LERP(t, fetchTexel(translucent, th0, th2, -1, u, v), w);
  }

#ifndef PLAIN
  if (translucent)
  {
    // if alpha is less than 50%, discard
    if (t < 0x00400000u)
      discard;
    t &= 0xffu;
  }
#endif

  uint luma = (lumaOf(lumabase + (t >> 1)) * lumaValue / 256u) & 0xffu;
  luma = min(luma, 0x3fu);
  uint color = palette(colorbase + 0x1000u) & 0x7fffu;
  fragColor = shade(color, luma);
}
)glsl";

// The game's background picture where the arcade screen is, but infinitely far away; its edge goes on beside it
static const char s_spaceBackdropVertex[] = SPACE_EYES R"glsl(
out vec3 ray;
void main()
{
  vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0;
  vec4 f = frustum[VIEW];
  vec3 e = vec3((p.x + f.z) / f.x, (p.y + f.w) / f.y, -1.0);
  ray = rows[VIEW * 3].xyz * e.x + rows[VIEW * 3 + 1].xyz * e.y + rows[VIEW * 3 + 2].xyz * e.z;
  gl_Position = vec4(p, 0.0, 1.0);
}
)glsl";
static const char s_spaceBackdropFragment[] = SPACE_EYES R"glsl(
layout(binding = 0) uniform sampler2D picture;
in vec3 ray;
out vec4 colour;
void main()
{
  vec2 at = ray.xy / max(-ray.z, 1e-4 * length(ray)) / detail.zw * 0.5;
  colour = vec4(textureLod(picture, clamp(vec2(at.x, -at.y) + 0.5, 0.5 / vec2(496.0, 384.0), 1.0 - 0.5 / vec2(496.0, 384.0)), 0.0).rgb, 1.0);
}
)glsl";
