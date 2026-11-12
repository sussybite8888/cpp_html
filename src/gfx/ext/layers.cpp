// Owner: gfx-effects-layers. Offscreen layers (beginLayer/endLayer).
//
// A layer is a stacking-context-like group: everything drawn between beginLayer and endLayer goes to an offscreen
// surface that is then composited as one image (CSS Compositing and Blending 1 section 3 "Isolated groups", CSS Color 4
// group opacity, Filter Effects 1 `filter` / `backdrop-filter`, CSS Masking 1 `clip-path` and `mask`, CSS Transforms 2).
//
// The composite pipeline at endLayer, in the order CSS applies the properties:
//   1. filter chain on the layer pixels (Filter Effects 1 section 6: filter is applied before clip, mask and opacity)
//   2. clip-path coverage, then mask (alpha or luminance) multiply the alpha (CSS Masking 1 sections 5 and 6)
//   3. backdrop-filter: the destination under the layer is read, filtered with mirrored blur edges and drawn back source-over
//      with the same shape coverage as its alpha (Filter Effects 2 `backdrop-filter`)
//   4. the layer transform: integer translations are copied, anything else (rotation, scale, skew, mirror for
//      -webkit-box-reflect, 3D with perspective) is an inverse-mapped bilinear warp of the layer plane
//   5. blend mode and opacity against the backdrop, through the target's clip
//
// Blend modes (Compositing 1 section 5) are composited as an ordinary source-over draw of the layer with its colours
// replaced by Cs' = (1 - ab) Cs + ab B(Cb, Cs), which equals the spec formula and lets cpp_canvas' anti-aliased clip
// apply natively. Porter-Duff operators and plus-lighter cannot be written that way; they read the backdrop, composite on
// the CPU and replace the pixels (restricted to the clip bounds rectangle).
//
// Reflections (-webkit-box-reflect) are two layers drawn by the painter: one with the identity transform and one with a
// mirroring `transform` (plus a gradient `mask`); the warp handles the negative determinant.
// Layers with isolate == false that do nothing (no opacity, blend, filter, mask, clip or transform) are pass-through:
// they create no surface, so blend-mode descendants still see the real backdrop (a non-isolated group).
#include <algorithm>
#include <cmath>

#include "gfx/canvas_ext.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {
namespace effects_detail {
// Defined in blend.cpp.
bool isSourceOverEquivalent(BlendMode m);
bool isBlendFunctionMode(BlendMode m);
void adjustSourceColors(Bitmap& src, const Bitmap& backdrop, BlendMode mode);
void compositeInPlace(Bitmap& dst, const Bitmap& src, BlendMode mode, float opacity);
// Defined in effects.cpp.
void applyFilterChain(Bitmap& bitmap, const FilterChain& chain, const Rect& referenceBox, float dsf);
int filterOutset(const FilterChain& chain);
std::vector<float> pathCoverage(const Path& devicePath, FillRule rule, const IntRect& region);
void blitBitmapDevice(::Canvas& target, const Bitmap& bitmap, int x, int y, float alpha);
}  // namespace effects_detail

using namespace effects_detail;

namespace {

constexpr int64_t kMaxLayerPixels = 1 << 26;

int64_t areaOf(const IntRect& r) { return r.isEmpty() ? 0 : static_cast<int64_t>(r.width) * r.height; }

float sanitizeOpacity(float o) { return std::isfinite(o) ? std::clamp(o, 0.f, 1.f) : 1.f; }

// --- placement --------------------------------------------------------------------------------------------------------

struct Placement {
  enum class Kind { Identity, Translate, General } kind = Kind::Identity;
  int dx = 0, dy = 0;
  Transform full;  // device -> device, used when kind == General
};

Placement classify(const LayerOptions& o) {
  Placement p;
  if (!o.transform || o.transform->isIdentity()) return p;
  p.full = *o.transform;
  if (o.transform->isAffine()) {
    AffineTransform a = o.transform->toAffine();
    if (a.a == 1 && a.b == 0 && a.c == 0 && a.d == 1 && std::fabs(a.e) < 1e7 && std::fabs(a.f) < 1e7 &&
        std::fabs(a.e - std::round(a.e)) < 1e-3 && std::fabs(a.f - std::round(a.f)) < 1e-3) {
      p.kind = Placement::Kind::Translate;
      p.dx = static_cast<int>(std::lround(a.e));
      p.dy = static_cast<int>(std::lround(a.f));
      return p;
    }
  }
  p.kind = Placement::Kind::General;
  return p;
}

IntRect requestedBounds(const LayerOptions& o, int w, int h) { return o.bounds.isEmpty() ? IntRect(0, 0, w, h) : o.bounds; }

// The pixels the layer surface actually needs: its requested bounds limited to what can reach the clip (grown by the
// filter outset), and to a sane size. begin and end call this with identical inputs, so both agree on the surface origin.
IntRect surfaceBounds(const LayerOptions& o, int canvasW, int canvasH, const IntRect& clip) {
  IntRect r = requestedBounds(o, canvasW, canvasH);
  Placement p = classify(o);
  const int outset = filterOutset(o.filters);
  if (p.kind != Placement::Kind::General) {
    IntRect reach = IntRect(clip.x - p.dx, clip.y - p.dy, clip.width, clip.height).inflated(outset, outset);
    r = r.intersection(reach);
  }
  if (areaOf(r) > kMaxLayerPixels) {
    r = r.intersection(IntRect(0, 0, canvasW, canvasH).inflated(outset, outset));
    if (areaOf(r) > kMaxLayerPixels) r = IntRect();
  }
  return r;
}

bool isPassThrough(const LayerOptions& o) {
  return !o.isolate && sanitizeOpacity(o.opacity) >= 1 && (o.blend == BlendMode::Normal || o.blend == BlendMode::SourceOver) &&
         o.filters.empty() && o.backdropFilters.empty() && !o.clipPath && !o.mask && (!o.transform || o.transform->isIdentity());
}

// --- bitmap helpers ---------------------------------------------------------------------------------------------------

struct Placed {
  RefPtr<Bitmap> bitmap;
  IntPoint origin;
  IntRect rect() const { return bitmap ? IntRect(origin.x, origin.y, bitmap->width(), bitmap->height()) : IntRect(); }
};

bool invert3x3(const double m[9], double out[9]) {
  double c00 = m[4] * m[8] - m[5] * m[7], c01 = m[5] * m[6] - m[3] * m[8], c02 = m[3] * m[7] - m[4] * m[6];
  double det = m[0] * c00 + m[1] * c01 + m[2] * c02;
  if (!std::isfinite(det) || std::fabs(det) < 1e-18) return false;
  double id = 1 / det;
  out[0] = c00 * id;
  out[1] = (m[2] * m[7] - m[1] * m[8]) * id;
  out[2] = (m[1] * m[5] - m[2] * m[4]) * id;
  out[3] = c01 * id;
  out[4] = (m[0] * m[8] - m[2] * m[6]) * id;
  out[5] = (m[2] * m[3] - m[0] * m[5]) * id;
  out[6] = c02 * id;
  out[7] = (m[1] * m[6] - m[0] * m[7]) * id;
  out[8] = (m[0] * m[4] - m[1] * m[3]) * id;
  return true;
}

// Box-reduces a bitmap by an integer factor (premultiplied average), used before warping with a large reduction.
RefPtr<Bitmap> boxReduce(const Bitmap& src, int k) {
  int w = std::max(1, (src.width() + k - 1) / k), h = std::max(1, (src.height() + k - 1) / k);
  auto out = makeRef<Bitmap>(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      double sum[4] = {0, 0, 0, 0};
      int n = 0;
      for (int yy = y * k; yy < std::min(src.height(), (y + 1) * k); ++yy)
        for (int xx = x * k; xx < std::min(src.width(), (x + 1) * k); ++xx, ++n) {
          const uint8_t* p = src.row(yy) + xx * 4;
          double a = p[3] / 255.0;
          sum[0] += p[0] * a;
          sum[1] += p[1] * a;
          sum[2] += p[2] * a;
          sum[3] += a;
        }
      if (!n || sum[3] <= 0) continue;
      uint8_t* d = out->row(y) + x * 4;
      for (int c = 0; c < 3; ++c) d[c] = static_cast<uint8_t>(std::clamp(sum[c] / sum[3] + 0.5, 0.0, 255.0));
      d[3] = static_cast<uint8_t>(std::clamp(sum[3] / n * 255.0 + 0.5, 0.0, 255.0));
    }
  return out;
}

// Inverse-mapped bilinear warp of `src` by `m` (source pixel space -> device) into the device rectangle `dest`. The
// source plane z = 0 is mapped through the 3x3 homography [m00 m01 m03; m10 m11 m13; m30 m31 m33]; samples whose
// perspective w is not positive are behind the eye and stay transparent. Out-of-source taps are transparent, which
// gives the warped edge its one pixel anti-aliasing ramp.
RefPtr<Bitmap> warpBitmap(const Bitmap& src, const Transform& m, const IntRect& dest) {
  auto out = makeRef<Bitmap>(std::max(0, dest.width), std::max(0, dest.height));
  if (src.isEmpty() || dest.isEmpty()) return out;
  double h[9] = {m.at(0, 0), m.at(0, 1), m.at(0, 3), m.at(1, 0), m.at(1, 1), m.at(1, 3), m.at(3, 0), m.at(3, 1), m.at(3, 3)};
  double inv[9];
  if (!invert3x3(h, inv)) return out;
  // Reduction factor at the centre of the destination: |d src / d dest| along each axis.
  double cx = dest.x + dest.width / 2.0, cy = dest.y + dest.height / 2.0;
  auto srcAt = [&](double X, double Y, double& u, double& v) {
    double t = inv[6] * X + inv[7] * Y + inv[8];
    if (std::fabs(t) < 1e-12) return false;
    u = (inv[0] * X + inv[1] * Y + inv[2]) / t;
    v = (inv[3] * X + inv[4] * Y + inv[5]) / t;
    return std::isfinite(u) && std::isfinite(v);
  };
  double u0, v0, u1, v1, u2, v2;
  int k = 1;
  if (srcAt(cx, cy, u0, v0) && srcAt(cx + 1, cy, u1, v1) && srcAt(cx, cy + 1, u2, v2)) {
    double sx = std::hypot(u1 - u0, v1 - v0), sy = std::hypot(u2 - u0, v2 - v0);
    k = std::clamp(static_cast<int>(std::floor(std::min(sx, sy))), 1, 16);
  }
  RefPtr<Bitmap> reduced;
  const Bitmap* s = &src;
  if (k > 1) {
    reduced = boxReduce(src, k);
    s = reduced.get();
  }
  const int sw = s->width(), sh = s->height();
  auto tap = [&](int x, int y, float& r, float& g, float& b, float& a, float wgt) {
    if (x < 0 || y < 0 || x >= sw || y >= sh) return;
    const uint8_t* p = s->row(y) + x * 4;
    float pa = p[3] / 255.f * wgt;
    r += p[0] * pa;
    g += p[1] * pa;
    b += p[2] * pa;
    a += pa;
  };
  for (int y = 0; y < dest.height; ++y) {
    uint8_t* d = out->row(y);
    for (int x = 0; x < dest.width; ++x, d += 4) {
      double X = dest.x + x + 0.5, Y = dest.y + y + 0.5, u, v;
      if (!srcAt(X, Y, u, v)) continue;
      // Forward w of the sample must be positive (in front of the eye).
      if (h[6] * u + h[7] * v + h[8] <= 1e-9) continue;
      double fu = u / k - 0.5, fv = v / k - 0.5;
      if (fu < -1 || fv < -1 || fu > sw || fv > sh) continue;
      int ix = static_cast<int>(std::floor(fu)), iy = static_cast<int>(std::floor(fv));
      float tx = static_cast<float>(fu - ix), ty = static_cast<float>(fv - iy);
      float r = 0, g = 0, b = 0, a = 0;
      tap(ix, iy, r, g, b, a, (1 - tx) * (1 - ty));
      tap(ix + 1, iy, r, g, b, a, tx * (1 - ty));
      tap(ix, iy + 1, r, g, b, a, (1 - tx) * ty);
      tap(ix + 1, iy + 1, r, g, b, a, tx * ty);
      if (a <= 0) continue;
      d[0] = static_cast<uint8_t>(std::clamp(r / a + 0.5f, 0.f, 255.f));
      d[1] = static_cast<uint8_t>(std::clamp(g / a + 0.5f, 0.f, 255.f));
      d[2] = static_cast<uint8_t>(std::clamp(b / a + 0.5f, 0.f, 255.f));
      d[3] = static_cast<uint8_t>(std::clamp(a * 255.f + 0.5f, 0.f, 255.f));
    }
  }
  return out;
}

// Puts a layer-space bitmap (whose pixel (0,0) is device pixel `origin` before the transform) on the device, limited to
// `limit`. Identity and integer translations copy the visible part; other transforms warp.
Placed place(const RefPtr<Bitmap>& bitmap, IntPoint origin, const Placement& p, const IntRect& limit) {
  Placed out;
  if (!bitmap || bitmap->isEmpty()) return out;
  if (p.kind != Placement::Kind::General) {
    IntRect dst = IntRect(origin.x + p.dx, origin.y + p.dy, bitmap->width(), bitmap->height()).intersection(limit);
    if (dst.isEmpty()) return out;
    out.bitmap = bitmap->cropped(IntRect(dst.x - origin.x - p.dx, dst.y - origin.y - p.dy, dst.width, dst.height));
    out.origin = IntPoint(dst.x, dst.y);
    return out;
  }
  Rect mapped = p.full.mapRect(Rect(static_cast<float>(origin.x), static_cast<float>(origin.y), static_cast<float>(bitmap->width()),
                                    static_cast<float>(bitmap->height())));
  if (!std::isfinite(mapped.x) || !std::isfinite(mapped.width) || !std::isfinite(mapped.y) || !std::isfinite(mapped.height)) return out;
  IntRect dst = enclosingIntRect(mapped).intersection(limit);
  if (dst.isEmpty() || areaOf(dst) > kMaxLayerPixels) return out;
  Transform toDevice = p.full * Transform::translation(origin.x, origin.y);  // bitmap pixel -> device
  out.bitmap = warpBitmap(*bitmap, toDevice, dst);
  out.origin = IntPoint(dst.x, dst.y);
  return out;
}

// Alpha multiplier over `region` (layer space): clip-path coverage times mask value. Returns false when neither exists.
bool shapePlane(const LayerOptions& o, const IntRect& region, const IntRect& requested, std::vector<float>& plane) {
  if (!o.clipPath && !(o.mask && !o.mask->isEmpty())) return false;
  plane.assign(static_cast<size_t>(areaOf(region)), 1.f);
  if (o.clipPath) {
    std::vector<float> cov = pathCoverage(*o.clipPath, o.clipRule, region);
    for (size_t i = 0; i < plane.size() && i < cov.size(); ++i) plane[i] = cov[i];
  }
  if (o.mask && !o.mask->isEmpty()) {
    const Bitmap& m = *o.mask;
    for (int y = 0; y < region.height; ++y)
      for (int x = 0; x < region.width; ++x) {
        int mx = region.x + x - requested.x, my = region.y + y - requested.y;
        float v = 0;  // outside the mask image the content is hidden (CSS Masking 1 section 6.4)
        if (mx >= 0 && my >= 0 && mx < m.width() && my < m.height()) {
          const uint8_t* p = m.row(my) + mx * 4;
          float a = p[3] / 255.f;
          v = o.maskIsLuminance ? (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.f * a : a;
        }
        plane[static_cast<size_t>(y) * region.width + x] *= v;
      }
  }
  return true;
}

void multiplyAlpha(Bitmap& b, const std::vector<float>& plane) {
  size_t n = std::min(plane.size(), static_cast<size_t>(b.width()) * b.height());
  uint8_t* p = b.data();
  for (size_t i = 0; i < n; ++i) p[i * 4 + 3] = static_cast<uint8_t>(p[i * 4 + 3] * std::clamp(plane[i], 0.f, 1.f) + 0.5f);
}

RefPtr<Bitmap> planeBitmap(const std::vector<float>& plane, int w, int h) {
  auto out = makeRef<Bitmap>(w, h);
  uint8_t* p = out->data();
  for (size_t i = 0; i < plane.size() && i < static_cast<size_t>(w) * h; ++i) {
    p[i * 4] = p[i * 4 + 1] = p[i * 4 + 2] = 255;
    p[i * 4 + 3] = static_cast<uint8_t>(std::clamp(plane[i], 0.f, 1.f) * 255.f + 0.5f);
  }
  return out;
}

// Device position of the current target's pixel (0, 0): the sum of the surface origins of the enclosing layers. Layer
// options (bounds, clip path, transform) are in device space, and the target a layer is composited onto is the enclosing
// layer's surface, so beginLayer converts the options to target space with this origin and endLayer works in target space.
template <class Layers>
IntPoint targetOrigin(const Layers& layers) {
  IntPoint origin;
  for (const auto& l : layers) {
    if (!l.surface) continue;  // pass-through groups draw straight onto their parent
    IntRect b = surfaceBounds(l.options, l.previousTarget->width(), l.previousTarget->height(), l.savedState.clipBounds);
    origin.x += b.x;
    origin.y += b.y;
  }
  return origin;
}

LayerOptions toTargetSpace(const LayerOptions& options, IntPoint origin) {
  LayerOptions o = options;
  if (origin.x == 0 && origin.y == 0) return o;
  const AffineTransform shift = AffineTransform::translation(-origin.x, -origin.y);
  o.bounds = IntRect(o.bounds.x - origin.x, o.bounds.y - origin.y, o.bounds.width, o.bounds.height);
  if (o.clipPath) o.clipPath = o.clipPath->transformed(shift);
  if (o.transform && !o.transform->isIdentity()) o.transform = Transform::translation(-origin.x, -origin.y) * *o.transform * Transform::translation(origin.x, origin.y);
  return o;
}

}  // namespace

void ExtCanvas::beginLayer(const LayerOptions& deviceOptions) {
  Impl::Layer layer;
  const LayerOptions options = toTargetSpace(deviceOptions, targetOrigin(impl_->layers));
  layer.options = options;
  layer.previousTarget = target_;
  layer.savedState = impl_->state;
  layer.savedStack = std::move(impl_->stack);
  impl_->stack.clear();
  if (isPassThrough(options)) {
    target_->save();  // paired with the restore in endLayer; the state stack is private to the layer
    impl_->layers.push_back(std::move(layer));
    return;
  }
  IntRect bounds = surfaceBounds(options, width(), height(), layer.savedState.clipBounds);
  int w = std::max(1, bounds.width), h = std::max(1, bounds.height);
  layer.surface = std::make_unique<::Canvas>(::Canvas::createVirtual(w, h));
  layer.surface->clear(::Color{0, 0, 0, 0});
  target_ = layer.surface.get();
  impl_->state.clipBounds = IntRect(0, 0, w, h);
  impl_->state.alpha = 1;
  // Content drawn in device space shifts by the layer origin.
  impl_->state.transform = AffineTransform::translation(-bounds.x, -bounds.y) * layer.savedState.transform;
  applyTransform(*target_, impl_->state.transform);
  impl_->layers.push_back(std::move(layer));
}

void ExtCanvas::endLayer() {
  if (impl_->layers.empty()) return;
  while (!impl_->stack.empty()) restore();  // unbalanced save() calls inside the layer
  Impl::Layer layer = std::move(impl_->layers.back());
  impl_->layers.pop_back();
  target_ = layer.previousTarget;
  impl_->state = layer.savedState;
  impl_->stack = std::move(layer.savedStack);
  if (!layer.surface) {  // pass-through group
    target_->restore();
    return;
  }

  const LayerOptions& o = layer.options;
  const int canvasW = width(), canvasH = height();
  const IntRect canvasRect(0, 0, canvasW, canvasH);
  const IntRect clip = impl_->state.clipBounds.intersection(canvasRect);
  const IntRect bounds = surfaceBounds(o, canvasW, canvasH, impl_->state.clipBounds);
  const IntRect requested = requestedBounds(o, canvasW, canvasH);
  const Placement placement = classify(o);
  const float alpha = impl_->state.alpha * sanitizeOpacity(o.opacity);

  // Step 3 first: the backdrop filter reads and rewrites the destination under the layer, before the layer is composited.
  if (!o.backdropFilters.empty() && !clip.isEmpty() && areaOf(requested) <= kMaxLayerPixels) {
    Placed shape;
    IntRect region;
    if (placement.kind != Placement::Kind::General) {
      region = IntRect(requested.x + placement.dx, requested.y + placement.dy, requested.width, requested.height).intersection(canvasRect);
    } else {
      Rect mapped = placement.full.mapRect(Rect(static_cast<float>(requested.x), static_cast<float>(requested.y),
                                                static_cast<float>(requested.width), static_cast<float>(requested.height)));
      region = std::isfinite(mapped.x + mapped.y + mapped.width + mapped.height) ? enclosingIntRect(mapped).intersection(canvasRect) : IntRect();
    }
    if (!region.isEmpty() && areaOf(region) <= kMaxLayerPixels) {
      // Shape coverage (element bounds, clip-path, mask) in layer space, then placed on the device.
      std::vector<float> plane;
      IntRect layerRegion = placement.kind != Placement::Kind::General
                                ? IntRect(region.x - placement.dx, region.y - placement.dy, region.width, region.height)
                                : requested;
      if (!shapePlane(o, layerRegion, requested, plane)) plane.assign(static_cast<size_t>(areaOf(layerRegion)), 1.f);
      for (int y = 0; y < layerRegion.height; ++y)  // the element's box limits the shape
        for (int x = 0; x < layerRegion.width; ++x)
          if (!requested.contains(IntPoint(layerRegion.x + x, layerRegion.y + y))) plane[static_cast<size_t>(y) * layerRegion.width + x] = 0;
      shape = place(planeBitmap(plane, layerRegion.width, layerRegion.height), IntPoint(layerRegion.x, layerRegion.y), placement, region);
      RefPtr<Bitmap> original = readPixels(region);
      RefPtr<Bitmap> filtered = original->clone();
      FilterChain chain = o.backdropFilters;
      for (FilterOp& op : chain)
        if (op.kind == FilterOp::Kind::Blur) op.edge = EdgeMode::Mirror;  // Filter Effects 2: backdrop edges mirror
      applyFilterChain(*filtered, chain, Rect(0, 0, static_cast<float>(region.width), static_cast<float>(region.height)), 1.f);
      IntRect write = region.intersection(clip);
      if (shape.bitmap && !write.isEmpty()) {
        auto result = makeRef<Bitmap>(write.width, write.height);
        const IntRect sr = shape.rect();
        for (int y = 0; y < write.height; ++y)
          for (int x = 0; x < write.width; ++x) {
            int dxp = write.x + x, dyp = write.y + y;
            const uint8_t* orig = original->row(dyp - region.y) + (dxp - region.x) * 4;
            const uint8_t* filt = filtered->row(dyp - region.y) + (dxp - region.x) * 4;
            uint8_t* d = result->row(y) + x * 4;
            float c = sr.contains(IntPoint(dxp, dyp)) ? shape.bitmap->row(dyp - sr.y)[(dxp - sr.x) * 4 + 3] / 255.f : 0.f;
            // The filtered backdrop goes over the original, source-over, with the shape's coverage as its alpha (Filter Effects 2:
            // the backdrop root image is replaced by the filtered image, clipped to the border box, over the page below).
            float oa = orig[3] / 255.f, fa = filt[3] / 255.f * c;
            float ra = fa + oa * (1.f - fa);
            if (ra <= 0) continue;
            for (int ch = 0; ch < 3; ++ch) {
              float op = orig[ch] / 255.f * oa, fp = filt[ch] / 255.f * (filt[3] / 255.f) * c;
              d[ch] = static_cast<uint8_t>(std::clamp((fp + op * (1.f - fa)) / ra * 255.f + 0.5f, 0.f, 255.f));
            }
            d[3] = static_cast<uint8_t>(std::clamp(ra * 255.f + 0.5f, 0.f, 255.f));
          }
        writePixels(*result, IntPoint(write.x, write.y));
      }
    }
  }

  if (bounds.isEmpty() || clip.isEmpty()) return;
  const bool sourceOver = o.blend == BlendMode::Normal || o.blend == BlendMode::SourceOver;
  const bool trivial = sourceOver && o.filters.empty() && !o.clipPath && !(o.mask && !o.mask->isEmpty());

  // Fast path: nothing but opacity and a translation; let cpp_canvas composite the surface through its clip.
  if (trivial && placement.kind != Placement::Kind::General) {
    target_->save();
    target_->resetTransform();
    target_->setGlobalAlpha(alpha);
    target_->drawCanvas(*layer.surface, static_cast<float>(bounds.x + placement.dx), static_cast<float>(bounds.y + placement.dy));
    target_->restore();
    return;
  }

  // Steps 1 and 2: filters, then clip-path and mask on the layer pixels.
  auto content = makeRef<Bitmap>(layer.surface->width(), layer.surface->height(),
                                 layer.surface->getImageData(0, 0, layer.surface->width(), layer.surface->height()));
  if (!o.filters.empty())
    applyFilterChain(*content, o.filters,
                     Rect(static_cast<float>(requested.x - bounds.x), static_cast<float>(requested.y - bounds.y),
                          static_cast<float>(requested.width), static_cast<float>(requested.height)),
                     1.f);
  std::vector<float> plane;
  if (shapePlane(o, bounds, requested, plane)) multiplyAlpha(*content, plane);

  // Step 4: transform.
  Placed placed = place(content, IntPoint(bounds.x, bounds.y), placement, clip);
  if (!placed.bitmap) return;
  const IntRect region = placed.rect();

  // Step 5: blend and opacity.
  if (isSourceOverEquivalent(o.blend)) {
    if (isBlendFunctionMode(o.blend)) adjustSourceColors(*placed.bitmap, *readPixels(region), o.blend);
    blitBitmapDevice(*target_, *placed.bitmap, region.x, region.y, alpha);
  } else {
    RefPtr<Bitmap> backdrop = readPixels(region);
    compositeInPlace(*backdrop, *placed.bitmap, o.blend, alpha);
    writePixels(*backdrop, IntPoint(region.x, region.y));
  }
}

int ExtCanvas::layerDepth() const { return static_cast<int>(impl_->layers.size()); }

}  // namespace web::gfx
