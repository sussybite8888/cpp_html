// Owner: gfx-raster-core. Paint sources for fills and strokes: solid, gradient and image pattern evaluated per pixel
// through an exact-area coverage mask (docs/design/paint.md §6, capabilities §11.2), composited with the clip.
#include <algorithm>
#include <cmath>

#include "gfx/canvas_ext.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

namespace {
inline uint8_t mulDiv255(unsigned a, unsigned b) { return static_cast<uint8_t>((a * b + 127) / 255); }

// Device-space bounds beyond what cpp_canvas's int conversions handle (about 2^24 px keeps float precision useful).
bool isHostileBounds(const Rect& r) {
  constexpr float kLimit = 1e7f;
  return !(std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height)) || std::fabs(r.x) > kLimit ||
         std::fabs(r.y) > kLimit || std::fabs(r.right()) > kLimit || std::fabs(r.bottom()) > kLimit;
}

// Samples an image pattern at device pixel centres (Paint::Kind::Image): tile space = bitmap pixel space mapped to
// the device by `imageTransform`; repeat wraps per axis, otherwise the image is transparent outside its bounds.
// Smooth patterns are bilinear on premultiplied texels (Skia's low quality filter); integer translations copy.
class PatternSampler {
 public:
  explicit PatternSampler(const Paint& p) : img_(p.image.get()), repeatX_(p.repeatX), repeatY_(p.repeatY), smooth_(p.smooth) {
    auto inv = p.imageTransform.inverse();
    valid_ = img_ && !img_->isEmpty() && inv;
    if (!valid_) return;
    inv_ = *inv;
    integer_ = inv_.a == 1 && inv_.d == 1 && inv_.b == 0 && inv_.c == 0 && std::fabs(inv_.e - std::round(inv_.e)) < 1e-9 &&
               std::fabs(inv_.f - std::round(inv_.f)) < 1e-9;
  }

  void row(int x0, int y, int count, uint8_t* out) const {
    if (!valid_) {
      std::fill(out, out + static_cast<size_t>(count) * 4, uint8_t{0});
      return;
    }
    const int w = img_->width(), h = img_->height();
    for (int i = 0; i < count; ++i, out += 4) {
      double X = x0 + i + 0.5, Y = y + 0.5;
      double u = inv_.a * X + inv_.c * Y + inv_.e, v = inv_.b * X + inv_.d * Y + inv_.f;
      if (!std::isfinite(u) || !std::isfinite(v)) {
        out[0] = out[1] = out[2] = out[3] = 0;
        continue;
      }
      if (integer_ || !smooth_) {
        // A sample exactly on a texel boundary takes the earlier texel (Chrome's nearest tiles: 16 px at 2.5x, measured).
        const double bias = integer_ ? 0 : 1e-6;
        int ix = static_cast<int>(std::floor(std::clamp(u, -1e9, 1e9) - bias)), iy = static_cast<int>(std::floor(std::clamp(v, -1e9, 1e9) - bias));
        if (!wrap(ix, w, repeatX_) || !wrap(iy, h, repeatY_)) {
          out[0] = out[1] = out[2] = out[3] = 0;
          continue;
        }
        std::copy(img_->row(iy) + ix * 4, img_->row(iy) + ix * 4 + 4, out);
        continue;
      }
      u = std::clamp(u, -1e9, 1e9) - 0.5;
      v = std::clamp(v, -1e9, 1e9) - 0.5;
      double fu = std::floor(u), fv = std::floor(v);
      // Skia's low-quality sampler (what Chrome's image shaders use): bilinear weights are the top four fractional bits, the
      // products truncate, and the filter runs on premultiplied texels (measured against Chrome tiles: tiles.ref.png).
      const unsigned wx = static_cast<unsigned>((u - fu) * 16), wy = static_cast<unsigned>((v - fv) * 16);
      unsigned px4[2][2][4];
      bool any = false;
      for (int ty = 0; ty < 2; ++ty)
        for (int tx = 0; tx < 2; ++tx) {
          int ix = static_cast<int>(fu) + tx, iy = static_cast<int>(fv) + ty;
          unsigned* q = px4[ty][tx];
          if (!wrap(ix, w, repeatX_) || !wrap(iy, h, repeatY_)) {
            q[0] = q[1] = q[2] = q[3] = 0;
            continue;
          }
          const uint8_t* px = img_->row(iy) + ix * 4;
          q[3] = px[3];
          for (int c = 0; c < 3; ++c) q[c] = px[3] == 255 ? px[c] : (px[c] * px[3] + 127) / 255;
          any = true;
        }
      if (!any) {
        out[0] = out[1] = out[2] = out[3] = 0;
        continue;
      }
      unsigned r[4];
      for (int c = 0; c < 4; ++c) {
        unsigned top = px4[0][0][c] * (16 - wx) + px4[0][1][c] * wx, bot = px4[1][0][c] * (16 - wx) + px4[1][1][c] * wx;
        r[c] = (top * (16 - wy) + bot * wy) >> 8;
      }
      if (r[3] == 0) {
        out[0] = out[1] = out[2] = out[3] = 0;
      } else if (r[3] == 255) {
        for (int c = 0; c < 4; ++c) out[c] = static_cast<uint8_t>(r[c]);
      } else {
        for (int c = 0; c < 3; ++c) out[c] = static_cast<uint8_t>(std::min(255u, (r[c] * 255 + r[3] / 2) / r[3]));
        out[3] = static_cast<uint8_t>(r[3]);
      }
    }
  }

 private:
  static bool wrap(int& i, int n, bool repeat) {
    if (repeat) {
      i %= n;
      if (i < 0) i += n;
      return true;
    }
    return i >= 0 && i < n;
  }
  const Bitmap* img_;
  bool repeatX_, repeatY_, smooth_, valid_ = false, integer_ = false;
  AffineTransform inv_;
};

// Skia gives up on a dash effect with a million segments; a stroke that would produce this many dashes (tiny dashes
// over a long path) is drawn solid instead, so hostile dash arrays cannot exhaust memory or time.
constexpr double kMaxDashSegments = 100000;
bool dashTooDense(const Path& p, const std::vector<float>& dash) {
  double period = 0;
  size_t n = 0;
  for (float d : dash)
    if (std::isfinite(d) && d > 0) {
      period += d;
      ++n;
    }
  if (n == 0) return false;
  if (dash.size() % 2) period *= 2, n *= 2;
  double length = 0;
  for (const auto& poly : p.flatten(0.1f))
    for (size_t i = 0; i + 1 < poly.size(); ++i) {
      length += std::hypot(static_cast<double>(poly[i + 1].x) - poly[i].x, static_cast<double>(poly[i + 1].y) - poly[i].y);
      if (!(length / period * static_cast<double>(n) <= kMaxDashSegments)) return true;  // also catches NaN
    }
  return false;
}
}  // namespace

void ExtCanvas::fillCoverage(const CoverageMask& mask, const Paint& paint) {
  if (mask.isEmpty()) return;
  IntRect r = mask.rect.intersection(impl_->state.clipBounds).intersection(IntRect(0, 0, width(), height()));
  if (r.isEmpty()) return;
  // The pixel buffer is pooled (every pixel below is written, so stale contents never show).
  Bitmap out(r.width, r.height, std::move(extra_->pixelPool));
  const size_t rowBytes = static_cast<size_t>(r.width) * 4;
  uint8_t* dst = out.data();
  auto coverageRow = [&](int y) -> const uint8_t* {
    return mask.full ? nullptr : &mask.alpha[static_cast<size_t>(y - mask.rect.y) * mask.rect.width + (r.x - mask.rect.x)];
  };
  switch (paint.kind) {
    case Paint::Kind::Solid: {
      const uint8_t cr = paint.color.r8(), cg = paint.color.g8(), cb = paint.color.b8(), ca = paint.color.a8();
      for (int y = r.y; y < r.bottom(); ++y) {
        const uint8_t* cov = coverageRow(y);
        uint8_t* o = dst + static_cast<size_t>(y - r.y) * rowBytes;
        for (int x = 0; x < r.width; ++x, o += 4) {
          unsigned c = cov ? cov[x] : 255u;
          if (!c) {
            o[0] = o[1] = o[2] = o[3] = 0;
            continue;
          }
          o[0] = cr;
          o[1] = cg;
          o[2] = cb;
          o[3] = c == 255 ? ca : mulDiv255(c, ca);
        }
      }
      break;
    }
    case Paint::Kind::Gradient: {
      if (!paint.gradient) return;
      GradientShader shader(*paint.gradient);
      if (shader.isTransparent()) return;
      for (int y = r.y; y < r.bottom(); ++y) {
        const uint8_t* cov = coverageRow(y);
        uint8_t* o = dst + static_cast<size_t>(y - r.y) * rowBytes;
        shader.shadeRow(r.x, y, r.width, o);
        if (cov)
          for (int x = 0; x < r.width; ++x)
            if (cov[x] != 255) o[x * 4 + 3] = mulDiv255(o[x * 4 + 3], cov[x]);
      }
      break;
    }
    case Paint::Kind::Image: {
      PatternSampler sampler(paint);
      for (int y = r.y; y < r.bottom(); ++y) {
        const uint8_t* cov = coverageRow(y);
        uint8_t* o = dst + static_cast<size_t>(y - r.y) * rowBytes;
        sampler.row(r.x, y, r.width, o);
        if (cov)
          for (int x = 0; x < r.width; ++x)
            if (cov[x] != 255) o[x * 4 + 3] = mulDiv255(o[x * 4 + 3], cov[x]);
      }
      break;
    }
  }
  compositeDevice(out, IntPoint(r.x, r.y));
  if (out.bytes().capacity() <= (size_t{64} << 20)) extra_->pixelPool = std::move(out.bytes());
}

void ExtCanvas::fillPath(const Path& p, const Paint& paint, FillRule rule) {
  if (p.isEmpty() || impl_->state.alpha <= 0) return;
  const bool solid = paint.kind == Paint::Kind::Solid;
  if (solid && paint.color.isTransparent()) return;
  const AffineTransform& t = impl_->state.transform;
  if (t.b == 0 && t.c == 0)
    if (auto rect = p.asRect()) {
      fillDeviceRect(t.mapRect(*rect), paint);
      return;
    }
  IntRect vis = enclosingIntRect(t.mapRect(p.bounds()))
                    .intersection(impl_->state.clipBounds)
                    .intersection(IntRect(0, 0, width(), height()));
  if (vis.isEmpty()) return;
  const int64_t area = static_cast<int64_t>(vis.width) * vis.height;
  // cpp_canvas converts device coordinates to int without range checks, so geometry far outside any real surface only
  // ever goes through the exact rasteriser (which clips to `vis`), or is dropped when that is off.
  const bool hostile = isHostileBounds(t.mapRect(p.bounds()));
  if (extra_->exact && (!solid || area <= kExactSolidMaxArea || hostile)) {
    fillCoverage(rasterizePath(p, t, rule, vis), paint);
    return;
  }
  if (hostile) return;
  const char* ruleName = rule == FillRule::EvenOdd ? "evenodd" : "nonzero";
  if (solid) {
    // Large solid fill: cpp_canvas's scan converter is the fastest correct choice (5 vertical sub-scanlines).
    target_->setFillStyle(toCanvasColor(paint.color));
    ::Path2D path = p.toPath2D();
    target_->fill(path, ruleName);
    return;
  }
  // Non-solid paint with exact coverage disabled: coverage from a white fill in a scratch canvas.
  int slot = acquireScratch(vis.width, vis.height);
  ::Canvas& mask = scratchAt(slot);
  applyTransform(mask, AffineTransform::translation(-vis.x, -vis.y) * t);
  mask.setFillStyle(::Color{255, 255, 255, 255});
  ::Path2D path = p.toPath2D();
  mask.fill(path, ruleName);
  std::vector<uint8_t> px = mask.getImageData(0, 0, vis.width, vis.height);
  releaseScratch(slot);
  CoverageMask m;
  m.rect = vis;
  m.alpha.resize(static_cast<size_t>(area));
  for (size_t i = 0; i < m.alpha.size(); ++i) m.alpha[i] = px[i * 4 + 3];
  fillCoverage(m, paint);
}

void ExtCanvas::strokePath(const Path& p, const Paint& paint, const StrokeStyle& style) {
  if (p.isEmpty() || !(style.width > 0) || !std::isfinite(style.width) || impl_->state.alpha <= 0) return;
  const bool solid = paint.kind == Paint::Kind::Solid;
  if (solid && paint.color.isTransparent()) return;
  // Stroke geometry beyond the limit of cpp_canvas's int conversions is not drawn (a stroke is never expanded by us).
  if (isHostileBounds(impl_->state.transform.mapRect(p.strokeBounds(style)))) return;
  const bool solidLine = dashTooDense(p, style.dash);
  auto apply = [&](::Canvas& c) {
    c.setLineWidth(style.width);
    c.setLineCap(style.cap == LineCap::Round ? "round" : style.cap == LineCap::Square ? "square" : "butt");
    c.setLineJoin(style.join == LineJoin::Round ? "round" : style.join == LineJoin::Bevel ? "bevel" : "miter");
    c.setMiterLimit(std::max(1.f, style.miterLimit));
    std::vector<float> dash;
    for (float d : style.dash) dash.push_back(std::isfinite(d) && d > 0 ? d : 0.f);
    bool anyPositive = std::any_of(dash.begin(), dash.end(), [](float d) { return d > 0; });
    c.setLineDash(anyPositive && !solidLine ? dash : std::vector<float>{});
    c.setLineDashOffset(std::isfinite(style.dashOffset) ? style.dashOffset : 0.f);
  };
  if (solid) {
    apply(*target_);
    target_->setStrokeStyle(toCanvasColor(paint.color));
    ::Path2D path = p.toPath2D();
    target_->stroke(path);
    target_->setLineDash({});
    return;
  }
  const AffineTransform& t = impl_->state.transform;
  IntRect vis = enclosingIntRect(t.mapRect(p.strokeBounds(style)))
                    .intersection(impl_->state.clipBounds)
                    .intersection(IntRect(0, 0, width(), height()));
  if (vis.isEmpty()) return;
  int slot = acquireScratch(vis.width, vis.height);
  ::Canvas& mask = scratchAt(slot);
  applyTransform(mask, AffineTransform::translation(-vis.x, -vis.y) * t);
  apply(mask);
  mask.setStrokeStyle(::Color{255, 255, 255, 255});
  ::Path2D path = p.toPath2D();
  mask.stroke(path);
  std::vector<uint8_t> px = mask.getImageData(0, 0, vis.width, vis.height);
  releaseScratch(slot);
  CoverageMask m;
  m.rect = vis;
  m.alpha.resize(static_cast<size_t>(vis.width) * vis.height);
  for (size_t i = 0; i < m.alpha.size(); ++i) m.alpha[i] = px[i * 4 + 3];
  fillCoverage(m, paint);
}

}  // namespace web::gfx
