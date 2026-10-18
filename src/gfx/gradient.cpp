// Gradient evaluation: CSS Color 4 §12 interpolation in every ColorSpace and the geometry of CSS Images 3/4 and
// Canvas 2D gradients.
//
// The colour-space conversions are private to this file rather than taken from gfx/color_space.h: that header is
// owned by css-color (a skeleton that only knows sRGB and linear sRGB until it lands), and a gradient must be
// correct in oklab, lab, hsl, ... today. The matrices are the CSS Color 4 §10 / sample-code ones.
#include "gfx/gradient.h"

#include <algorithm>
#include <cmath>

namespace web::gfx {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr int kLutSteps = 256;

using Vec3 = float[3];

void mul3(const float m[9], const float* v, float* out) {
  out[0] = m[0] * v[0] + m[1] * v[1] + m[2] * v[2];
  out[1] = m[3] * v[0] + m[4] * v[1] + m[5] * v[2];
  out[2] = m[6] * v[0] + m[7] * v[1] + m[8] * v[2];
}
const float kLinSrgbToXyz[9] = {0.4123908f, 0.3575843f, 0.1804808f, 0.2126390f, 0.7151687f, 0.0721923f, 0.0193308f, 0.1191948f, 0.9505322f};
const float kXyzToLinSrgb[9] = {3.2409699f, -1.5373832f, -0.4986108f, -0.9692436f, 1.8759675f, 0.0415551f, 0.0556301f, -0.2039770f, 1.0569715f};
const float kLinP3ToXyz[9] = {0.4865709f, 0.2656677f, 0.1982173f, 0.2289746f, 0.6917385f, 0.0792869f, 0.0f, 0.0451134f, 1.0439444f};
const float kXyzToLinP3[9] = {2.4934969f, -0.9313836f, -0.4027108f, -0.8294890f, 1.7626641f, 0.0236247f, 0.0358458f, -0.0761724f, 0.9568845f};
const float kD65ToD50[9] = {1.0479298f, 0.0229468f, -0.0501922f, 0.0296278f, 0.9904345f, -0.0170738f, -0.0092431f, 0.0150551f, 0.7518743f};
const float kD50ToD65[9] = {0.9554735f, -0.0230985f, 0.0632593f, -0.0283697f, 1.0099955f, 0.0210414f, 0.0123140f, -0.0205077f, 1.3303659f};
constexpr float kD50White[3] = {0.9642957f, 1.0f, 0.8251046f};
constexpr float kLabEps = 216.0f / 24389.0f, kLabKappa = 24389.0f / 27.0f;

float degrees(float rad) {
  float d = rad * 180.0f / kPi;
  return d < 0 ? d + 360.0f : d;
}

// A colour in an interpolation space: three components (hue in degrees where the space has one), alpha, and whether
// the hue is powerless (CSS Color 4 §4.4).
struct SpaceColor {
  float c[3] = {0, 0, 0};
  float alpha = 1;
  bool hueMissing = false;
};

int hueIndex(ColorSpace s) {
  switch (s) {
    case ColorSpace::Hsl:
    case ColorSpace::Hwb: return 0;
    case ColorSpace::Lch:
    case ColorSpace::Oklch: return 2;
    default: return -1;
  }
}

SpaceColor toSpace(const Color& col, ColorSpace sp) {
  SpaceColor out;
  out.alpha = col.a;
  float rgb[3] = {col.r, col.g, col.b};
  float lin[3] = {Color::srgbToLinear(rgb[0]), Color::srgbToLinear(rgb[1]), Color::srgbToLinear(rgb[2])};
  switch (sp) {
    case ColorSpace::Srgb: std::copy(rgb, rgb + 3, out.c); break;
    case ColorSpace::SrgbLinear: std::copy(lin, lin + 3, out.c); break;
    case ColorSpace::XyzD65: mul3(kLinSrgbToXyz, lin, out.c); break;
    case ColorSpace::DisplayP3: {
      float xyz[3], p3[3];
      mul3(kLinSrgbToXyz, lin, xyz);
      mul3(kXyzToLinP3, xyz, p3);
      for (int i = 0; i < 3; ++i) out.c[i] = Color::linearToSrgb(p3[i]);
      break;
    }
    case ColorSpace::Oklab:
    case ColorSpace::Oklch: {
      float l = std::cbrt(0.4122214708f * lin[0] + 0.5363325363f * lin[1] + 0.0514459929f * lin[2]);
      float m = std::cbrt(0.2119034982f * lin[0] + 0.6806995451f * lin[1] + 0.1073969566f * lin[2]);
      float s = std::cbrt(0.0883024619f * lin[0] + 0.2817188376f * lin[1] + 0.6299787005f * lin[2]);
      out.c[0] = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
      out.c[1] = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
      out.c[2] = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
      if (sp == ColorSpace::Oklch) {
        float chroma = std::hypot(out.c[1], out.c[2]);
        out.hueMissing = chroma < 2e-5f;
        out.c[2] = out.hueMissing ? 0 : degrees(std::atan2(out.c[2], out.c[1]));
        out.c[1] = chroma;
      }
      break;
    }
    case ColorSpace::Lab:
    case ColorSpace::Lch: {
      float xyz[3], d50[3], f[3];
      mul3(kLinSrgbToXyz, lin, xyz);
      mul3(kD65ToD50, xyz, d50);
      for (int i = 0; i < 3; ++i) {
        float t = d50[i] / kD50White[i];
        f[i] = t > kLabEps ? std::cbrt(t) : (kLabKappa * t + 16) / 116;
      }
      out.c[0] = 116 * f[1] - 16;
      out.c[1] = 500 * (f[0] - f[1]);
      out.c[2] = 200 * (f[1] - f[2]);
      if (sp == ColorSpace::Lch) {
        float chroma = std::hypot(out.c[1], out.c[2]);
        out.hueMissing = chroma < 2e-3f;
        out.c[2] = out.hueMissing ? 0 : degrees(std::atan2(out.c[2], out.c[1]));
        out.c[1] = chroma;
      }
      break;
    }
    case ColorSpace::Hsl:
    case ColorSpace::Hwb: {
      float mx = std::max({rgb[0], rgb[1], rgb[2]}), mn = std::min({rgb[0], rgb[1], rgb[2]}), d = mx - mn;
      float h = 0;
      if (d > 0) {
        if (mx == rgb[0]) h = (rgb[1] - rgb[2]) / d + (rgb[1] < rgb[2] ? 6 : 0);
        else if (mx == rgb[1]) h = (rgb[2] - rgb[0]) / d + 2;
        else h = (rgb[0] - rgb[1]) / d + 4;
        h *= 60;
      }
      if (sp == ColorSpace::Hsl) {
        float l = (mx + mn) / 2;
        float s = (l == 0 || l == 1) ? 0 : (mx - l) / std::min(l, 1 - l);
        out.c[0] = h;
        out.c[1] = s;
        out.c[2] = l;
        out.hueMissing = std::fabs(s) < 1e-6f;
      } else {
        out.c[0] = h;
        out.c[1] = mn;
        out.c[2] = 1 - mx;
        out.hueMissing = mn + (1 - mx) >= 1 - 1e-6f;
      }
      break;
    }
  }
  return out;
}

Color fromSpace(const float* c, float alpha, ColorSpace sp) {
  float lin[3];
  float rgb[3];
  auto fromLinear = [&] {
    for (int i = 0; i < 3; ++i) rgb[i] = Color::linearToSrgb(lin[i]);
  };
  switch (sp) {
    case ColorSpace::Srgb: std::copy(c, c + 3, rgb); break;
    case ColorSpace::SrgbLinear:
      std::copy(c, c + 3, lin);
      fromLinear();
      break;
    case ColorSpace::XyzD65:
      mul3(kXyzToLinSrgb, c, lin);
      fromLinear();
      break;
    case ColorSpace::DisplayP3: {
      float p3[3] = {Color::srgbToLinear(c[0]), Color::srgbToLinear(c[1]), Color::srgbToLinear(c[2])}, xyz[3];
      mul3(kLinP3ToXyz, p3, xyz);
      mul3(kXyzToLinSrgb, xyz, lin);
      fromLinear();
      break;
    }
    case ColorSpace::Oklab:
    case ColorSpace::Oklch: {
      float L = c[0], a = c[1], b = c[2];
      if (sp == ColorSpace::Oklch) {
        float h = c[2] * kPi / 180;
        a = c[1] * std::cos(h);
        b = c[1] * std::sin(h);
      }
      float l = L + 0.3963377774f * a + 0.2158037573f * b;
      float m = L - 0.1055613458f * a - 0.0638541728f * b;
      float s = L - 0.0894841775f * a - 1.2914855480f * b;
      l = l * l * l;
      m = m * m * m;
      s = s * s * s;
      lin[0] = 4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
      lin[1] = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
      lin[2] = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
      fromLinear();
      break;
    }
    case ColorSpace::Lab:
    case ColorSpace::Lch: {
      float L = c[0], a = c[1], b = c[2];
      if (sp == ColorSpace::Lch) {
        float h = c[2] * kPi / 180;
        a = c[1] * std::cos(h);
        b = c[1] * std::sin(h);
      }
      float f[3], d50[3], xyz[3];
      f[1] = (L + 16) / 116;
      f[0] = a / 500 + f[1];
      f[2] = f[1] - b / 200;
      for (int i = 0; i < 3; ++i) {
        float cube = f[i] * f[i] * f[i];
        float v = (i == 1) ? (L > kLabKappa * kLabEps ? cube : L / kLabKappa) : (cube > kLabEps ? cube : (116 * f[i] - 16) / kLabKappa);
        d50[i] = v * kD50White[i];
      }
      mul3(kD50ToD65, d50, xyz);
      mul3(kXyzToLinSrgb, xyz, lin);
      fromLinear();
      break;
    }
    case ColorSpace::Hsl: {
      float h = std::fmod(std::fmod(c[0], 360.f) + 360.f, 360.f), s = c[1], l = c[2];
      float a = s * std::min(l, 1 - l);
      for (int i = 0; i < 3; ++i) {
        float n = i == 0 ? 0 : (i == 1 ? 8 : 4);  // CSS Color 4 §7.1 sample code: k = (n + H / 30) mod 12
        float k = std::fmod(n + h / 30, 12.f);
        rgb[i] = l - a * std::max(-1.f, std::min({k - 3, 9 - k, 1.f}));
      }
      break;
    }
    case ColorSpace::Hwb: {
      float w = c[1], bk = c[2];
      if (w + bk >= 1) {
        float g = w / (w + bk);
        rgb[0] = rgb[1] = rgb[2] = g;
      } else {
        float pure[3];
        float comps[3] = {c[0], 1, 0.5f};
        Color hue = fromSpace(comps, 1, ColorSpace::Hsl);
        pure[0] = hue.r;
        pure[1] = hue.g;
        pure[2] = hue.b;
        for (int i = 0; i < 3; ++i) rgb[i] = pure[i] * (1 - w - bk) + w;
      }
      break;
    }
  }
  return Color(rgb[0], rgb[1], rgb[2], alpha);
}

// CSS Color 4 §12.4 hue fix-up.
void fixHues(float& h1, float& h2, HueMethod m) {
  h1 = std::fmod(std::fmod(h1, 360.f) + 360.f, 360.f);
  h2 = std::fmod(std::fmod(h2, 360.f) + 360.f, 360.f);
  float d = h2 - h1;
  switch (m) {
    case HueMethod::Shorter:
      if (d > 180) h1 += 360;
      else if (d < -180) h2 += 360;
      break;
    case HueMethod::Longer:
      if (d > 0 && d < 180) h1 += 360;
      else if (d > -180 && d <= 0) h2 += 360;
      break;
    case HueMethod::Increasing:
      if (d < 0) h2 += 360;
      break;
    case HueMethod::Decreasing:
      if (d > 0) h1 += 360;
      break;
  }
}

// A pair of colours prepared once so that many t values can be mixed cheaply.
struct Pair {
  SpaceColor a, b;
  ColorSpace space;
  bool premultiplied;
  Pair(const Color& ca, const Color& cb, ColorSpace sp, HueMethod hue, bool premul) : a(toSpace(ca, sp)), b(toSpace(cb, sp)), space(sp), premultiplied(premul) {
    int hi = hueIndex(sp);
    if (hi >= 0) {
      if (a.hueMissing && !b.hueMissing) a.c[hi] = b.c[hi];
      else if (b.hueMissing && !a.hueMissing) b.c[hi] = a.c[hi];
      fixHues(a.c[hi], b.c[hi], hue);
    }
    if (premul)
      for (int i = 0; i < 3; ++i) {
        if (i == hi) continue;
        a.c[i] *= a.alpha;
        b.c[i] *= b.alpha;
      }
  }
  Color at(float t) const {
    float alpha = a.alpha + (b.alpha - a.alpha) * t;
    float c[3];
    int hi = hueIndex(space);
    for (int i = 0; i < 3; ++i) {
      c[i] = a.c[i] + (b.c[i] - a.c[i]) * t;
      if (premultiplied && i != hi) {
        if (alpha <= 0) return Color::transparent();
        c[i] /= alpha;
      }
    }
    return fromSpace(c, alpha, space);
  }
};
}  // namespace

Color interpolateColors(const Color& a, const Color& b, float t, ColorSpace space, HueMethod hue, bool premultiplied) {
  return Pair(a, b, space, hue, premultiplied).at(t);
}

bool Gradient::isSolid() const {
  if (stops.empty()) return true;
  for (const ColorStop& s : stops)
    if (s.color != stops.front().color) return false;
  return true;
}

Color Gradient::colorAt(float t) const {
  if (stops.empty()) return Color::transparent();
  if (repeating) {
    float first = stops.front().offset, last = stops.back().offset, span = last - first;
    if (span > 0) t = first + std::fmod(std::fmod(t - first, span) + span, span);
  }
  if (t <= stops.front().offset) return stops.front().color;
  if (t >= stops.back().offset) return stops.back().color;
  for (size_t i = 1; i < stops.size(); ++i) {
    if (t < stops[i].offset) {
      float span = stops[i].offset - stops[i - 1].offset;
      float local = span > 0 ? (t - stops[i - 1].offset) / span : 1;
      return interpolateColors(stops[i - 1].color, stops[i].color, local, space, hue, premultiplied);
    }
  }
  return stops.back().color;
}

Color Gradient::colorAtDevicePoint(Point p) const { return GradientShader(*this).colorAt(p); }

GradientShader::GradientShader(const Gradient& g)
    : kind_(g.kind), start_(g.start), focal_(g.focal), radii_(g.radii), focalRadius_(g.focalRadius), startAngle_(g.startAngle), repeating_(g.repeating) {
  auto inv = g.transform.inverse();
  if (!inv || g.stops.empty()) {
    transparent_ = true;
    return;
  }
  inverse_ = *inv;
  std::vector<ColorStop> stops = g.stops;
  std::stable_sort(stops.begin(), stops.end(), [](const ColorStop& a, const ColorStop& b) { return a.offset < b.offset; });
  auto store = [](const Color& c, float* out) {
    out[0] = c.r;
    out[1] = c.g;
    out[2] = c.b;
    out[3] = c.a;
  };
  if (stops.size() > kMaxStops) {
    // Hostile stop counts: keep an even subsample (both ends included) so the tables stay a few MB.
    std::vector<ColorStop> kept;
    kept.reserve(kMaxStops);
    for (size_t i = 0; i < kMaxStops; ++i) kept.push_back(stops[i * (stops.size() - 1) / (kMaxStops - 1)]);
    stops = std::move(kept);
  }
  store(stops.front().color, firstColor_);
  store(stops.back().color, lastColor_);
  tFirst_ = stops.front().offset;
  tLast_ = stops.back().offset;
  for (size_t i = 0; i + 1 < stops.size(); ++i) {
    if (!(stops[i + 1].offset > stops[i].offset)) continue;  // a hard stop: no interpolation range
    Segment seg{stops[i].offset, stops[i + 1].offset, lut_.size(), static_cast<float>(kLutSteps) / (stops[i + 1].offset - stops[i].offset)};
    Pair pair(stops[i].color, stops[i + 1].color, g.space, g.hue, g.premultiplied);
    for (int j = 0; j <= kLutSteps; ++j) {
      Color c = stops[i].color == stops[i + 1].color ? stops[i].color : pair.at(static_cast<float>(j) / kLutSteps);
      float rgba[4];
      store(c, rgba);
      lut_.insert(lut_.end(), rgba, rgba + 4);
    }
    segments_.push_back(seg);
  }
  twoPoint_ = kind_ == Gradient::Kind::Radial && g.twoCircle;
  if (kind_ == Gradient::Kind::Linear) degenerate_ = start_ == g.end;
  else if (kind_ == Gradient::Kind::Radial && !twoPoint_) degenerate_ = !(radii_.width > 0 && radii_.height > 0);
  if (kind_ == Gradient::Kind::Linear) {
    // Reuse radii_ to carry the gradient vector.
    radii_ = Size(g.end.x - g.start.x, g.end.y - g.start.y);
  }
}

double GradientShader::parameter(double x, double y, bool& valid) const {
  valid = true;
  double qx = inverse_.a * x + inverse_.c * y + inverse_.e, qy = inverse_.b * x + inverse_.d * y + inverse_.f;
  switch (kind_) {
    case Gradient::Kind::Linear: {
      double dx = radii_.width, dy = radii_.height;
      return (((qx - start_.x) * dx + (qy - start_.y) * dy) / (dx * dx + dy * dy));
    }
    case Gradient::Kind::Radial: {
      if (!twoPoint_) {
        double ux = (qx - start_.x) / radii_.width, uy = (qy - start_.y) / radii_.height;
        return (std::sqrt(ux * ux + uy * uy));
      }
      // Canvas 2D two-circle gradient: the largest s with r(s) >= 0 such that the point lies on circle(s), where
      // circle(0) = (focal, focalRadius) and circle(1) = (start, radii.width).
      double r0 = focalRadius_, r1 = radii_.width;
      double cdx = start_.x - focal_.x, cdy = start_.y - focal_.y, dr = r1 - r0;
      double px = qx - focal_.x, py = qy - focal_.y;
      double a = cdx * cdx + cdy * cdy - dr * dr;
      double b = px * cdx + py * cdy + r0 * dr;
      double c = px * px + py * py - r0 * r0;
      double s;
      if (std::fabs(a) < 1e-12) {
        if (std::fabs(b) < 1e-12) {
          valid = false;
          return 0;
        }
        s = c / (2 * b);
        if (r0 + s * dr < 0) valid = false;
      } else {
        double disc = b * b - a * c;
        if (disc < 0) {
          valid = false;
          return 0;
        }
        double sq = std::sqrt(disc);
        double s1 = (b + sq) / a, s2 = (b - sq) / a;
        if (s1 < s2) std::swap(s1, s2);
        if (r0 + s1 * dr >= 0) s = s1;
        else if (r0 + s2 * dr >= 0) s = s2;
        else {
          valid = false;
          return 0;
        }
      }
      return (s);
    }
    case Gradient::Kind::Conic: {
      // CSS Images 4 §3.5: angles run clockwise from the top; `from` rotates the start.
      double angle = std::atan2(qy - start_.y, qx - start_.x) + kPi / 2 - startAngle_;
      constexpr double kTau = 2 * 3.14159265358979323846;
      angle = std::fmod(std::fmod(angle, kTau) + kTau, kTau);
      return (angle / kTau);
    }
  }
  return 0;
}

void GradientShader::lookup(float t, float* out) const {
  if (repeating_) {
    float span = tLast_ - tFirst_;
    if (span > 0) {
      t = tFirst_ + std::fmod(t - tFirst_, span);
      if (t < tFirst_) t += span;
    }
  }
  if (t <= tFirst_) {
    std::copy(firstColor_, firstColor_ + 4, out);
    return;
  }
  if (t >= tLast_ || segments_.empty()) {
    std::copy(lastColor_, lastColor_ + 4, out);
    return;
  }
  // Last segment whose start is <= t; a gap between segments (a hard stop) belongs to the later colour.
  size_t lo = 0, hi = segments_.size();
  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    if (segments_[mid].t0 <= t) lo = mid;
    else hi = mid;
  }
  const Segment& s = segments_[lo];
  if (t >= s.t1) {  // in the zero-width gap after this segment
    if (lo + 1 < segments_.size()) {
      const float* p = &lut_[segments_[lo + 1].lut];
      std::copy(p, p + 4, out);
    } else {
      std::copy(lastColor_, lastColor_ + 4, out);
    }
    return;
  }
  float u = (t - s.t0) * s.scale;
  int j = std::min(static_cast<int>(u), kLutSteps - 1);
  float f = u - j;
  const float* p = &lut_[s.lut + static_cast<size_t>(j) * 4];
  for (int i = 0; i < 4; ++i) out[i] = p[i] + (p[i + 4] - p[i]) * f;
}

namespace {
inline uint8_t q8(float v) {
  float s = v * 255.0f + 0.5f;
  return s <= 0 ? 0 : (s >= 255 ? 255 : static_cast<uint8_t>(s));
}
}  // namespace

void GradientShader::shadeRow(int x, int y, int count, uint8_t* rgba) const {
  if (transparent_) {
    std::fill(rgba, rgba + static_cast<size_t>(count) * 4, uint8_t{0});
    return;
  }
  // The parameter of a linear gradient is affine in device space, so a row needs one evaluation plus a step.
  const bool affine = kind_ == Gradient::Kind::Linear && !degenerate_;
  double t0 = 0, dt = 0;
  const Segment* seg = nullptr;
  float segLo = 1.f, segHi = 0.f;
  if (affine) {
    bool valid;
    t0 = parameter(x + 0.5, y + 0.5, valid);
    dt = parameter(x + 1.5, y + 0.5, valid) - t0;
  }
  for (int i = 0; i < count; ++i) {
    float c[4];
    uint8_t* o = rgba + static_cast<size_t>(i) * 4;
    if (degenerate_) {
      std::copy(lastColor_, lastColor_ + 4, c);
    } else if (affine) {
      float t = static_cast<float>(t0 + dt * i);
      if (!std::isfinite(t)) t = 0.f;
      if (repeating_) {
        float span = tLast_ - tFirst_;
        if (span > 0) {
          t = tFirst_ + std::fmod(t - tFirst_, span);
          if (t < tFirst_) t += span;
        }
      }
      if (t >= segLo && t < segHi) {  // still inside the segment of the previous pixel
        float u = (t - segLo) * seg->scale;
        int j = std::min(static_cast<int>(u), kLutSteps - 1);
        float f = u - j;
        const float* p = &lut_[seg->lut + static_cast<size_t>(j) * 4];
        for (int k = 0; k < 4; ++k) c[k] = p[k] + (p[k + 4] - p[k]) * f;
      } else {
        lookup(t, c);
        seg = nullptr;
        for (const Segment& s : segments_)
          if (t >= s.t0 && t < s.t1) {
            seg = &s;
            break;
          }
        segLo = seg ? seg->t0 : 1.f;
        segHi = seg ? seg->t1 : 0.f;
      }
    } else {
      bool valid;
      float t = static_cast<float>(parameter(x + i + 0.5, y + 0.5, valid));
      if (!valid) {
        o[0] = o[1] = o[2] = o[3] = 0;
        continue;
      }
      lookup(std::isfinite(t) ? t : 0.f, c);
    }
    o[0] = q8(c[0]);
    o[1] = q8(c[1]);
    o[2] = q8(c[2]);
    o[3] = q8(c[3]);
  }
}

Color GradientShader::colorAt(Point p) const {
  if (transparent_) return Color::transparent();
  float c[4];
  if (degenerate_) {
    std::copy(lastColor_, lastColor_ + 4, c);
  } else {
    bool valid;
    float t = static_cast<float>(parameter(p.x, p.y, valid));
    if (!valid) return Color::transparent();
    lookup(std::isfinite(t) ? t : 0.f, c);
  }
  return Color(c[0], c[1], c[2], c[3]);
}

}  // namespace web::gfx
