// Owner: gfx-effects-layers. Software blend modes (blendPixel) and Porter-Duff compositing.
//
// Specification: W3C Compositing and Blending Level 1.
//   section 5   generalised compositing formula with a blend function B(Cb, Cs)
//   section 9   Porter-Duff operators (Fa, Fb)
//   section 10  separable blend functions
//   section 11  non-separable blend functions (Lum, ClipColor, SetLum, Sat, SetSat)
// plus-lighter is the CSS `mix-blend-mode: plus-lighter` operator of Compositing 2 (and canvas `lighter`):
// premultiplied sum clamped to the alpha, i.e. Fa = Fb = 1.
//
// Everything here works on straight-alpha floats because that is what gfx::Color and Bitmap hold. The helpers shared
// with layers.cpp live in `effects_detail` and are declared there (this package owns no common header).
#include <algorithm>
#include <cmath>

#include "gfx/canvas_ext.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {
namespace effects_detail {

struct Rgba {
  float r, g, b, a;
};

namespace {

constexpr float kEps = 1e-6f;

// --- separable blend functions (Compositing 1 section 10.1) --------------------------------------------------------

float hardLight(float cb, float cs) {
  if (cs <= 0.5f) return cb * (2 * cs);                  // Multiply(cb, 2cs)
  float s = 2 * cs - 1;                                  // Screen(cb, 2cs - 1)
  return cb + s - cb * s;
}

float softLight(float cb, float cs) {
  if (cs <= 0.5f) return cb - (1 - 2 * cs) * cb * (1 - cb);
  float d = cb <= 0.25f ? ((16 * cb - 12) * cb + 4) * cb : std::sqrt(cb);
  return cb + (2 * cs - 1) * (d - cb);
}

float separable(BlendMode mode, float cb, float cs) {
  switch (mode) {
    case BlendMode::Multiply: return cb * cs;
    case BlendMode::Screen: return cb + cs - cb * cs;
    case BlendMode::Overlay: return hardLight(cs, cb);  // HardLight with the layers swapped
    case BlendMode::Darken: return std::min(cb, cs);
    case BlendMode::Lighten: return std::max(cb, cs);
    case BlendMode::ColorDodge:
      if (cb <= 0) return 0;
      if (cs >= 1) return 1;
      return std::min(1.f, cb / (1 - cs));
    case BlendMode::ColorBurn:
      if (cb >= 1) return 1;
      if (cs <= 0) return 0;
      return 1 - std::min(1.f, (1 - cb) / cs);
    case BlendMode::HardLight: return hardLight(cb, cs);
    case BlendMode::SoftLight: return softLight(cb, cs);
    case BlendMode::Difference: return std::fabs(cb - cs);
    case BlendMode::Exclusion: return cb + cs - 2 * cb * cs;
    default: return cs;
  }
}

// --- non-separable blend functions (Compositing 1 section 11) ------------------------------------------------------

struct Vec3 {
  float c[3];
};

float lum(const Vec3& v) { return 0.3f * v.c[0] + 0.59f * v.c[1] + 0.11f * v.c[2]; }

Vec3 clipColor(Vec3 v) {
  float l = lum(v);
  float n = std::min({v.c[0], v.c[1], v.c[2]});
  float x = std::max({v.c[0], v.c[1], v.c[2]});
  if (n < 0) {
    float d = l - n;
    for (float& c : v.c) c = d > kEps ? l + (c - l) * l / d : l;
  }
  if (x > 1) {
    float d = x - l;
    for (float& c : v.c) c = d > kEps ? l + (c - l) * (1 - l) / d : l;
  }
  return v;
}

Vec3 setLum(Vec3 v, float l) {
  float d = l - lum(v);
  for (float& c : v.c) c += d;
  return clipColor(v);
}

float sat(const Vec3& v) { return std::max({v.c[0], v.c[1], v.c[2]}) - std::min({v.c[0], v.c[1], v.c[2]}); }

Vec3 setSat(Vec3 v, float s) {
  // Rescale the channels so that max - min == s, keeping the order; a grey input stays black.
  int imax = 0, imin = 0;
  for (int i = 1; i < 3; ++i) {
    if (v.c[i] > v.c[imax]) imax = i;
    if (v.c[i] < v.c[imin]) imin = i;
  }
  if (imax == imin) return Vec3{{0, 0, 0}};
  int imid = 3 - imax - imin;
  float cmax = v.c[imax], cmin = v.c[imin], cmid = v.c[imid];
  Vec3 out{{0, 0, 0}};
  if (cmax > cmin) {
    out.c[imid] = (cmid - cmin) * s / (cmax - cmin);
    out.c[imax] = s;
  }
  return out;
}

Vec3 nonSeparable(BlendMode mode, const Vec3& cb, const Vec3& cs) {
  switch (mode) {
    case BlendMode::Hue: return setLum(setSat(cs, sat(cb)), lum(cb));
    case BlendMode::Saturation: return setLum(setSat(cb, sat(cs)), lum(cb));
    case BlendMode::Color: return setLum(cs, lum(cb));
    default: return setLum(cb, lum(cs));  // Luminosity
  }
}

bool isNonSeparable(BlendMode m) {
  return m == BlendMode::Hue || m == BlendMode::Saturation || m == BlendMode::Color || m == BlendMode::Luminosity;
}

// B(Cb, Cs) for the blend-function modes; `out` receives the straight blended colour.
Vec3 blendFunction(BlendMode mode, const Vec3& cb, const Vec3& cs) {
  if (isNonSeparable(mode)) return nonSeparable(mode, cb, cs);
  Vec3 out;
  for (int i = 0; i < 3; ++i) out.c[i] = std::clamp(separable(mode, cb.c[i], cs.c[i]), 0.f, 1.f);
  return out;
}

float clamp01(float v) { return v != v ? 0.f : std::clamp(v, 0.f, 1.f); }

}  // namespace

// Normal and Multiply..Luminosity: the result equals source-over of the source with its colour replaced by
// Cs' = (1 - ab) Cs + ab B(Cb, Cs) (Compositing 1 section 5.1, "Cs' "); that lets callers composite the adjusted layer
// through the canvas' clip with an ordinary source-over draw.
bool isSourceOverEquivalent(BlendMode m) {
  switch (m) {
    case BlendMode::Normal:
    case BlendMode::SourceOver:
    case BlendMode::Multiply: case BlendMode::Screen: case BlendMode::Overlay: case BlendMode::Darken:
    case BlendMode::Lighten: case BlendMode::ColorDodge: case BlendMode::ColorBurn: case BlendMode::HardLight:
    case BlendMode::SoftLight: case BlendMode::Difference: case BlendMode::Exclusion: case BlendMode::Hue:
    case BlendMode::Saturation: case BlendMode::Color: case BlendMode::Luminosity:
      return true;
    default:
      return false;
  }
}

bool isBlendFunctionMode(BlendMode m) { return m != BlendMode::Normal && m != BlendMode::SourceOver && isSourceOverEquivalent(m); }

// Compositing 1 section 5.1: co = as Fa Cs' + ab Fb Cb, ao = as Fa + ab Fb (premultiplied), returned straight.
Rgba compositeStraight(const Rgba& src, const Rgba& dst, BlendMode mode) {
  float as = clamp01(src.a), ab = clamp01(dst.a);
  Vec3 cs{{clamp01(src.r), clamp01(src.g), clamp01(src.b)}};
  Vec3 cb{{clamp01(dst.r), clamp01(dst.g), clamp01(dst.b)}};
  float fa = 1, fb = 1 - as;
  bool clampSum = false;
  switch (mode) {
    case BlendMode::SourceIn: fa = ab; fb = 0; break;
    case BlendMode::SourceOut: fa = 1 - ab; fb = 0; break;
    case BlendMode::SourceAtop: fa = ab; fb = 1 - as; break;
    case BlendMode::DestinationOver: fa = 1 - ab; fb = 1; break;
    case BlendMode::DestinationIn: fa = 0; fb = as; break;
    case BlendMode::DestinationOut: fa = 0; fb = 1 - as; break;
    case BlendMode::DestinationAtop: fa = 1 - ab; fb = as; break;
    case BlendMode::Lighter:
    case BlendMode::PlusLighter: fa = 1; fb = 1; clampSum = true; break;
    case BlendMode::Copy: fa = 1; fb = 0; break;
    case BlendMode::Xor: fa = 1 - ab; fb = 1 - as; break;
    case BlendMode::Normal:
    case BlendMode::SourceOver: break;
    default:  // blend-function modes composite source-over with the adjusted source colour
      if (ab > 0 && as > 0) {
        Vec3 b = blendFunction(mode, cb, cs);
        for (int i = 0; i < 3; ++i) cs.c[i] = (1 - ab) * cs.c[i] + ab * b.c[i];
      }
      break;
  }
  float ao = as * fa + ab * fb;
  if (clampSum) ao = std::min(ao, 1.f);
  if (ao <= kEps) return Rgba{0, 0, 0, 0};
  Rgba out{0, 0, 0, ao};
  float* o[3] = {&out.r, &out.g, &out.b};
  for (int i = 0; i < 3; ++i) {
    float p = as * fa * cs.c[i] + ab * fb * cb.c[i];
    if (clampSum) p = std::min(p, ao);
    *o[i] = clamp01(p / ao);
  }
  return out;
}

// Replaces the colours of `src` by Cs' for `mode` against `backdrop` (same dimensions); alpha is untouched.
void adjustSourceColors(Bitmap& src, const Bitmap& backdrop, BlendMode mode) {
  if (!isBlendFunctionMode(mode)) return;
  int w = std::min(src.width(), backdrop.width()), h = std::min(src.height(), backdrop.height());
  for (int y = 0; y < h; ++y) {
    uint8_t* s = src.row(y);
    const uint8_t* b = backdrop.row(y);
    for (int x = 0; x < w; ++x, s += 4, b += 4) {
      if (s[3] == 0 || b[3] == 0) continue;
      float ab = b[3] / 255.f;
      Vec3 cs{{s[0] / 255.f, s[1] / 255.f, s[2] / 255.f}};
      Vec3 cb{{b[0] / 255.f, b[1] / 255.f, b[2] / 255.f}};
      Vec3 r = blendFunction(mode, cb, cs);
      for (int i = 0; i < 3; ++i) s[i] = static_cast<uint8_t>(std::clamp(((1 - ab) * cs.c[i] + ab * r.c[i]) * 255.f + 0.5f, 0.f, 255.f));
    }
  }
}

// dst = composite(src * opacity, dst, mode) over the overlap of the two bitmaps (origin to origin).
void compositeInPlace(Bitmap& dst, const Bitmap& src, BlendMode mode, float opacity) {
  int w = std::min(src.width(), dst.width()), h = std::min(src.height(), dst.height());
  for (int y = 0; y < h; ++y) {
    const uint8_t* s = src.row(y);
    uint8_t* d = dst.row(y);
    for (int x = 0; x < w; ++x, s += 4, d += 4) {
      Rgba sp{s[0] / 255.f, s[1] / 255.f, s[2] / 255.f, s[3] / 255.f * opacity};
      Rgba dp{d[0] / 255.f, d[1] / 255.f, d[2] / 255.f, d[3] / 255.f};
      Rgba r = compositeStraight(sp, dp, mode);
      d[0] = static_cast<uint8_t>(r.r * 255.f + 0.5f);
      d[1] = static_cast<uint8_t>(r.g * 255.f + 0.5f);
      d[2] = static_cast<uint8_t>(r.b * 255.f + 0.5f);
      d[3] = static_cast<uint8_t>(r.a * 255.f + 0.5f);
    }
  }
}

}  // namespace effects_detail

Color ExtCanvas::blendPixel(Color src, Color dst, BlendMode mode) {
  using effects_detail::Rgba;
  Rgba r = effects_detail::compositeStraight(Rgba{src.r, src.g, src.b, src.a}, Rgba{dst.r, dst.g, dst.b, dst.a}, mode);
  return Color(r.r, r.g, r.b, r.a);
}

}  // namespace web::gfx
