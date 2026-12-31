#pragma once
// The shaders of StereoScene. Lighting, fog and the texture formats are those of New3D (R3DShaderQuads.h and
// R3DShaderCommon.h), with the uniforms of a mesh in a buffer.

#define SCENE_BLOCKS R"glsl(
layout(std140, binding = 0) uniform Eyes {
  vec4 rows[6];        // three per eye: from the game's camera to the eye
  vec4 position[2];    // the eye from the game's camera, in the game's units
  vec4 frustum[2];
  vec4 detail;         // x: size of the headset's pixels against the arcade's, y: near plane, zw: tangents of the arcade screen
};
struct View { vec4 sun, light, fogColour, fog, screen; };   // see PackScene()
layout(std140, binding = 1) uniform Views { View views[8]; };
struct Draw { vec4 row0, row1, row2, factors; uint flags, texture, size, format; };
#define FLAG(bit) ((flags & (1u << bit)) != 0u)
)glsl"

static const char s_sceneVertex[] = SCENE_BLOCKS R"glsl(
layout(std430, binding = 0) readonly buffer Rom { uint rom[]; };
layout(std430, binding = 1) readonly buffer Dynamic { uint dynamicQuads[]; };
layout(std430, binding = 2) readonly buffer List { uvec2 list[]; };
layout(std430, binding = 3) readonly buffer Draws { Draw draws[]; };

invariant gl_Position;  // the depth pass and the colours after it must agree
out vec3 viewVertex;    // from the game's camera, for light and fog
out vec3 viewNormal;
#ifdef QUAD
// See WholeQuad() in the fragment shader
out vec4 corners01, corners23;
out float share;
flat out vec4 extraUVShade;
flat out vec3 extraNormal;
#endif
out vec3 texCoordShade;
out float eyeDepth;     // for the mip level, see below
flat out vec4 faceColour;
flat out uvec4 material;   // flags, texture, size, format
flat out vec2 factors;     // fog, specular
flat out float lodBase;

uint word(uint q, uint i)
{
  uint at = (q & 0x7fffffffu) * 42u + i;
  return (q & 0x80000000u) != 0u ? dynamicQuads[at] : rom[at];
}
vec3 vector(uint q, uint i) { return uintBitsToFloat(uvec3(word(q, i), word(q, i + 1u), word(q, i + 2u))); }

void main()
{
  uvec2 item = list[gl_VertexID >> 2];
  uint q = item.x, v = uint(gl_VertexID & 3) * 9u;
  Draw d = draws[item.y];
  View view = views[d.flags >> 16];

  vec4 p = vec4(vector(q, v), 1.0);
  vec3 seen = vec3(dot(d.row0, p), dot(d.row1, p), dot(d.row2, p));
  mat3 turn = transpose(mat3(d.row0.xyz, d.row1.xyz, d.row2.xyz));

  // The eye where the arcade's camera would have to be to see the same. A viewport that isn't as wide as the
  // arcade screen in front of the seat is widened to fit, see PackScene().
  vec3 eye = position[VIEW].xyz;
  vec3 eyeSeen = vec3((eye.xy + eye.z * view.screen.zw) / view.screen.xy, eye.z);
  // From the first corner for the whole polygon, as New3D: the corners of a bent one don't agree
  vec4 corner = vec4(vector(q, 0u), 1.0);
  float facing = dot(vec3(dot(d.row0, corner), dot(d.row1, corner), dot(d.row2, corner)) - eyeSeen, turn * vector(q, 36u));
  if (facing > 0.0) {                 // seen from behind
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    return;
  }
  vec3 room = vec3(seen.xy * view.screen.xy - seen.z * view.screen.zw, seen.z) - eye;
  vec3 e = vec3(dot(rows[VIEW * 3].xyz, room), dot(rows[VIEW * 3 + 1].xyz, room), dot(rows[VIEW * 3 + 2].xyz, room));
  vec4 f = frustum[VIEW];
  // Reversed depth, no far plane. Where polygons share a plane, the one the game draws last is seen; they aren't
  // drawn in that order here, so later meshes are a hair closer.
  gl_Position = vec4(e.x * f.x + e.z * f.z, e.y * f.y + e.z * f.w, detail.y * (1.0 + float(d.format >> 16) * 3e-7), -e.z);

  viewVertex = seen;
  viewNormal = turn * vector(q, v + 3u) / d.factors.x;
  texCoordShade = vector(q, v + 6u);
  // The arcade takes the depth along its view. Turning the head must not change the textures, so outside
  // the arcade's view the distance takes over, without a step at the edge.
  vec3 from = seen - eyeSeen;
  eyeDepth = max(-from.z, length(from) * view.fog.w);

  uint flags = d.flags;
  faceColour = unpackUnorm4x8(word(q, 39u));
  if (FLAG(10)) faceColour.rgb *= 16.0;
  faceColour.a *= d.factors.y;
  lodBase = facing * -view.fog.z * uintBitsToFloat(word(q, 40u));
  material = uvec4(d.flags, d.texture, d.size, d.format);
  factors = d.factors.zw;
#ifdef QUAD
  extraUVShade = vec4(0.0); extraNormal = vec3(0.0); corners01 = corners23 = vec4(0.0); share = 0.0;
  uint bent = word(q, 41u) & (((flags & 1u) != 0u ? 1u : 0u) | (FLAG(6) ? (FLAG(8) ? 4u : 2u) : 0u));
  if (bent != 0u) {
    vec3 c0 = vector(q, 0u), c1 = vector(q, 9u), c2 = vector(q, 18u), c3 = vector(q, 27u);
    vec3 x = normalize(c2 - c0), y = normalize(cross(vector(q, 36u), x));
    mat3x2 flatten = transpose(mat2x3(x, y));
    corners01 = vec4(flatten * (c0 - p.xyz), flatten * (c1 - p.xyz));
    corners23 = vec4(flatten * (c2 - p.xyz), flatten * (c3 - p.xyz));
    share = v == 27u ? 1.0 : 0.0;
    // What the last corner has more than the plane through the others
    vec2 a = flatten * (c1 - c0), b = flatten * (c2 - c0), c = flatten * (c3 - c0);
    float area = a.x * b.y - a.y * b.x;
    float s = (c.x * b.y - c.y * b.x) / area, t = (a.x * c.y - a.y * c.x) / area;
    vec3 u0 = vector(q, 6u), n0 = vector(q, 3u);
    vec3 u = vector(q, 33u) - u0 - s * (vector(q, 15u) - u0) - t * (vector(q, 24u) - u0);
    vec3 n = vector(q, 30u) - n0 - s * (vector(q, 12u) - n0) - t * (vector(q, 21u) - n0);
    extraUVShade = vec4(u, 1.0);
    if ((bent & 2u) != 0u) extraNormal = turn * n / d.factors.x;
  }
#endif
}
)glsl";

static const char s_sceneFragment[] = SCENE_BLOCKS R"glsl(
layout(binding = 0) uniform usampler2DArray sheets;

in vec3 viewVertex;
in vec3 viewNormal;
in vec3 texCoordShade;
in float eyeDepth;
flat in vec4 faceColour;
flat in uvec4 material;
flat in vec2 factors;
flat in float lodBase;
out vec4 colour;

uint flags;

#ifdef QUAD
// The GPU interpolates over two triangles, the Real3D over the whole quad: here with mean value coordinates, as
// New3D's quad shader, but on the polygon itself instead of the screen, so that both eyes see the same. What the
// two differ is what the last corner has more than the plane through the other three, times the difference of its weight.
in vec4 corners01, corners23;   // the corners from here, in the polygon's plane
in float share;                 // the weight of the last corner to the GPU
flat in vec4 extraUVShade;
flat in vec3 extraNormal;

float Tangent(vec2 a, vec2 b, float ra, float rb)
{
  float area = a.x * b.y - a.y * b.x;
  return abs(area) < 1e-4 * ra * rb ? 1e9 : (ra * rb - dot(a, b)) / area;
}
void WholeQuad(inout vec3 normal, inout vec3 uvShade)
{
  vec4 r = vec4(length(corners01.xy), length(corners01.zw), length(corners23.xy), length(corners23.zw));
  vec4 t = vec4(Tangent(corners01.xy, corners01.zw, r.x, r.y), Tangent(corners01.zw, corners23.xy, r.y, r.z),
                Tangent(corners23.xy, corners23.zw, r.z, r.w), Tangent(corners23.zw, corners01.xy, r.w, r.x));
  if (any(greaterThan(t, vec4(1e8)))) return;    // on an edge the two are the same
  vec4 w = (t + t.wxyz) / r;
  float sum = w.x + w.y + w.z + w.w;
  if (abs(sum) < 1e-9) return;
  float more = w.w / sum - share;
  uvShade += extraUVShade.xyz * more;
  normal += extraNormal * more;
}
#endif

vec4 Extract(uint type, uint value)
{
  if (type == 0u) return vec4(vec3((uvec3(value) >> uvec3(10, 5, 0)) & 0x1Fu) / 31.0, 1.0 - float((value >> 15) & 1u));
  if (type == 7u) return vec4((uvec4(value) >> uvec4(12, 8, 4, 0)) & 0xFu) / 15.0;
  if (type < 5u) {
    uvec2 n = (uvec2(value) >> (type < 3u ? uvec2(0, 4) : uvec2(8, 12))) & 0xFu;
    return ((type & 1u) != 0u ? vec4(uvec4(n.xxxy)) : vec4(uvec4(n.yyyx))) / 15.0;
  }
  float v = type < 7u ? float((value >> (type == 5u ? 0 : 8)) & 0xFFu) / 255.0 : float((value >> ((type - 8u) * 4u)) & 0xFu) / 15.0;
  return vec4(vec3(v), v == 1.0 ? 0.0 : 1.0);
}

// The two texels beside u and the weight of the second
float Wrap(uint mode, int size, float u, out ivec2 at)
{
  float s = float(size);
  if (mode >= 2u) { float odd = floor(mod(u, 2.0)); u = fract(u); if (odd > 0.0) u = 1.0 - u; }
  else u = fract(u);
  u = u * s - 0.5;
  int i = int(floor(u));
  at = ivec2(i, i + 1);
  at = mode == 0u ? (at + size) % size : clamp(at, 0, size - 1);
  return fract(u);
}

vec4 Bilinear(int page, uint type, uvec2 modes, ivec2 size, ivec2 pos, vec2 uv, int level, bool contour)
{
  ivec2 x, y, wrap = ivec2(2047, 1023) >> level;
  float a = Wrap(modes.x, size.x, uv.x, x), b = Wrap(modes.y, size.y, uv.y, y);
  x = (x + pos.x) & wrap.x; y = (y + pos.y) & wrap.y;
  vec4 p = Extract(type, texelFetch(sheets, ivec3(x.x, y.x, page), level).r), q = Extract(type, texelFetch(sheets, ivec3(x.y, y.x, page), level).r);
  vec4 r = Extract(type, texelFetch(sheets, ivec3(x.x, y.y, page), level).r), s = Extract(type, texelFetch(sheets, ivec3(x.y, y.y, page), level).r);
  if (contour) {      // no colour of cut out texels at the edges
    if (p.a > q.a) q.rgb = p.rgb;
    if (p.a > r.a) r.rgb = p.rgb;
    if (q.a > p.a) p.rgb = q.rgb;
    if (q.a > s.a) s.rgb = q.rgb;
    if (r.a > p.a) p.rgb = r.rgb;
    if (r.a > s.a) s.rgb = r.rgb;
    if (s.a > r.a) r.rgb = s.rgb;
    if (s.a > q.a) q.rgb = s.rgb;
  }
  return mix(mix(p, q, a), mix(r, s, a), b);
}

#ifdef DECODED
layout(binding = 1) uniform mediump sampler2DArray decoded;

// Clamped and mirrored textures; the sampler does the repeated ones
float WrapDecoded(uint mode, float u)
{
  if (mode >= 2u) { float odd = floor(mod(u, 2.0)); u = fract(u); return odd > 0.0 ? 1.0 - u : u; }
  return mode == 1u ? fract(u) : u;
}

vec4 Texture(vec2 uv)
{
  ivec2 size = ivec2(material.z & 0xffffu, material.z >> 16);
  float lod = log2(eyeDepth * eyeDepth / max(lodBase, 1e-20)) + log2(detail.x);
  float top = floor(log2(float(min(size.x, size.y)))) - 1.0;
  uv = vec2(WrapDecoded((material.w >> 4) & 3u, uv.x), WrapDecoded((material.w >> 6) & 3u, uv.y));
  vec4 c = textureLod(decoded, vec3(uv, float(material.y)), clamp(lod, 0.0, max(top, 0.0)));
  bool contour = FLAG(4);
  if (FLAG(2)) c.rgb = 1.0 - c.rgb;
#ifndef OPAQUE
  if (contour && !FLAG(5)) {
    if (c.a < 32.0 / 255.0) discard;
    c.a = 1.0;
  }
#endif
  if (!FLAG(3) && !contour) c.a = 1.0;
  return c;
}
#else
vec4 Texture(vec2 uv)
{
  uint format = material.w;
  ivec2 pos = ivec2(material.y & 0xffffu, material.y >> 16), size = ivec2(material.z & 0xffffu, material.z >> 16);
  uint type = format & 15u;
  uvec2 modes = uvec2(format >> 4, format >> 6) & 3u;
  int page = int(flags >> 11) & 1;
  bool contour = FLAG(4);

  float arcadeLod = log2(eyeDepth * eyeDepth / max(lodBase, 1e-20));
  float top = floor(log2(float(min(size.x, size.y)))) - 1.0;
  float level = clamp(arcadeLod + log2(detail.x), 0.0, max(top, 0.0));
  int l = int(level);
  float next = fract(level);
  vec4 c = Bilinear(page, type, modes, max(size >> l, 1), pos >> l, uv, l, contour);
#ifdef TEST_ONEMIP
  next = 0.0;
#endif
  if (next > 0.0)
    c = mix(c, Bilinear(page, type, modes, max(size >> (l + 1), 1), pos >> (l + 1), uv, l + 1, contour), next);
  else if (FLAG(1) && arcadeLod < 0.0) {     // detail texture close by
    uint id = (format >> 8) & 7u;
    float minimum = float((format >> 12) & 3u);
    vec2 scale = vec2(size) / 128.0 * vec4(2.0, 4.0, 16.0, 256.0)[int(minimum)];
    ivec2 at = ivec2((id & 2u) != 0u ? 128 : 0, int(id & 1u) * 128 + int(id >> 2) * 256);
    c = mix(c, Bilinear(page ^ 1, type, uvec2(0), ivec2(128), at, uv * scale, 0, contour), min(-arcadeLod * exp2(-minimum) * 0.5, 0.5));
  }
  if (FLAG(2)) c.rgb = 1.0 - c.rgb;
#ifndef OPAQUE
  if (contour && !FLAG(5)) {
    if (c.a < 32.0 / 255.0) discard;
    c.a = 1.0;
  }
#endif
  if (!FLAG(3) && !contour) c.a = 1.0;
  return c;
}
#endif

void main()
{
#ifdef TEST_FLAT
  colour = faceColour;
  return;
#endif
  flags = material.x;
  View view = views[flags >> 16];
  vec3 normal = viewNormal, uvShade = texCoordShade;
#if defined(QUAD) && !defined(TEST_NOBENT)
  if (extraUVShade.w > 0.0) WholeQuad(normal, uvShade);
#endif

  vec4 c = faceColour;
  if (view.light.w > 0.0 && !FLAG(6)) c.rgb *= FLAG(8) ? 1.0 + uvShade.z + view.light.x : 1.5;
  float polygonAlpha = c.a;
#ifndef TEST_NOTEXTURE
  if (FLAG(0)) c *= Texture(uvShade.xy);
#endif

#ifdef CONTOUR
  if (c.a < 0.999 && polygonAlpha >= 1.0 && !FLAG(7)) discard;    // left to the translucent batch
#endif
#ifndef OPAQUE
  if (c.a < 1.0 / 32.0) discard;
#endif

#ifdef DEPTH_ONLY
  if (!(FLAG(6) && FLAG(7) && polygonAlpha < 1.0)) {    // else a highlight changes the alpha
    if (c.a >= 0.999) discard;
    colour = c;
    return;
  }
#endif

#ifndef TEST_NOLIGHT
  if (FLAG(6)) {
    float sun = clamp(FLAG(8) ? uvShade.z : dot(view.sun.xyz, normal), -1.0, 1.0);
    if (view.light.y > 0.0 || c.a < 0.999) sun = max(sun, 0.0);
    float light = sun * view.sun.w + view.light.x;
    if (view.light.z > 0.0) light = min(light, 1.0);
    c.rgb *= light;
    if (FLAG(7)) {
      float shine;
      if (FLAG(9)) {
        int s = int(flags >> 12) & 3;
        shine = pow(max(sun, 0.0), vec4(8.0, 16.0, 32.0, 64.0)[s]) * vec4(1.6, 1.6, 2.4, 3.2)[s];
      }
      else shine = max(0.0, reflect(-view.sun.xyz, normal).z);
      shine *= factors.y * view.sun.w;
      if (polygonAlpha < 1.0) c.a = max(c.a, shine);
      c.rgb += shine;
    }
  }
#endif
#ifdef CONTOUR
  if (c.a < 0.999) discard;
#endif
#ifdef TRANSLUCENT
  if (c.a >= 0.999) discard;
#endif
  c.rgb = min(c.rgb, vec3(1.0));
  float depth = max(-viewVertex.z, length(viewVertex) * view.fog.w);
  float fog = factors.x * clamp(view.fog.x + depth * view.fog.y, 0.0, 1.0);
  colour = vec4(mix(c.rgb, view.fogColour.rgb * view.fogColour.a, fog), c.a);
#ifdef TEST_SHOW    // what the shader has for a pixel, instead of its colour
  float kind = 0.2;
#ifdef CONTOUR
  kind = 0.4;
#endif
#ifdef TRANSLUCENT
  kind = 0.6;
#endif
  float bentHere = 0.0;
#ifdef QUAD
  bentHere = extraUVShade.w;
#endif
  vec3 show[5] = vec3[5](vec3(kind, bentHere, float(material.w & 15u) / 15.0), vec3(float(FLAG(6)), float(FLAG(7)), float(FLAG(10))),
    vec3(fract(uvShade.xy), clamp(log2(eyeDepth * eyeDepth / max(lodBase, 1e-20)) / 16.0 + 0.5, 0.0, 1.0)), faceColour.rgb, vec3(float(material.z & 0xffffu) / 1024.0, factors.x, faceColour.a));
  colour = vec4(show[TEST_SHOW], 1.0);
#endif
}
)glsl";

// The game's background picture where the arcade screen is, but infinitely far away; its fog all around
static const char s_backdropVertex[] = SCENE_BLOCKS R"glsl(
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
static const char s_backdropFragment[] = SCENE_BLOCKS R"glsl(
layout(binding = 0) uniform sampler2D picture;
uniform vec4 fog;
uniform bool used;
in vec3 ray;
out vec4 colour;
void main()
{
  vec3 c = vec3(0.0);
  if (used && ray.z < 0.0) {
    vec2 at = ray.xy / -ray.z / detail.zw * 0.5;
    if (all(lessThan(abs(at), vec2(0.5)))) { vec4 t = textureLod(picture, vec2(at.x, -at.y) + 0.5, 0.0); c = t.rgb * t.a; }
  }
  colour = vec4(mix(c, fog.rgb, fog.a), 1.0);
}
)glsl";

static const char s_panelVertex[] = R"glsl(
out vec2 uv;
void main()
{
  vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0;
  uv = vec2(p.x, 1.0 - p.y);
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";
// Whole pixels with soft edges
static const char s_panelFragment[] = R"glsl(
layout(binding = 0) uniform sampler2D picture;
in vec2 uv;
out vec4 colour;
void main()
{
  vec2 size = vec2(textureSize(picture, 0)), p = uv * size, w = fwidth(p), e = floor(p + 0.5);
  colour = textureLod(picture, (e + clamp((p - e) / w, -0.5, 0.5)) / size, 0.0);
}
)glsl";
