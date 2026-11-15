// ExtCanvas core (owner: gfx-raster-core): state and clip stack, solid rect fills, pixel access, the scratch canvas
// pool and the compositing primitive every other draw ends in. Paint sources live in ext/paint_sources.cpp, images in
// ext/image_draw.cpp, glyphs in ext/glyphs.cpp.
#include "gfx/canvas_ext.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "base/assert.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

namespace {
// True when every alpha byte of `region` (bitmap pixel coordinates) is 255.
bool regionIsOpaque(const Bitmap& bmp, const IntRect& region) {
  for (int y = region.y; y < region.bottom(); ++y) {
    const uint8_t* p = bmp.row(y) + region.x * 4 + 3;
    for (int x = 0; x < region.width; ++x, p += 4)
      if (*p != 255) return false;
  }
  return true;
}

// A transparent virtual canvas on both backends: natively clear() replaces, in the browser it is a source-over fill,
// so the browser clears with clearRect (docs/cpp_canvas_capabilities.md §9).
void clearTransparent(::Canvas& c) {
#ifdef __EMSCRIPTEN__
  c.save();
  c.resetTransform();
  c.clearRect(0, 0, static_cast<float>(c.width()), static_cast<float>(c.height()));
  c.restore();
#else
  c.clear(::Color{0, 0, 0, 0});
#endif
}
}  // namespace

ExtCanvas::ExtCanvas(::Canvas& target) : impl_(std::make_unique<Impl>()), extra_(std::make_unique<Extra>()), target_(&target) {
  impl_->state.clipBounds = IntRect(0, 0, target.width(), target.height());
}

ExtCanvas::~ExtCanvas() = default;

int ExtCanvas::width() const { return target_->width(); }

int ExtCanvas::height() const { return target_->height(); }

void ExtCanvas::setExactCoverage(bool on) { extra_->exact = on; }
bool ExtCanvas::exactCoverage() const { return extra_->exact; }
void ExtCanvas::setTranslationInvariant(bool on) { extra_->invariant = on; }

void ExtCanvas::setTextContrast(float gamma) {
  extra_->textGamma = gamma > 0 ? gamma : 1;
  for (int i = 0; i < 256; ++i)
    extra_->contrast[i] = static_cast<uint8_t>(std::lround(255.0 * std::pow(i / 255.0, 1.0 / extra_->textGamma)));
}

void ExtCanvas::setTextEmbolden(float px) { extra_->embolden = std::isfinite(px) && px > 0 ? std::min(px, 2.f) : 0.f; }

// --- state ----------------------------------------------------------------------------------------------------

void ExtCanvas::save() {
  impl_->stack.push_back(impl_->state);
  extra_->clipStack.push_back(extra_->clipCount);
  target_->save();
}

void ExtCanvas::restore() {
  if (impl_->stack.empty()) return;
  if (!extra_->clipStack.empty()) {
    extra_->clipCount = extra_->clipStack.back();
    extra_->clipStack.pop_back();
  }
  impl_->state = impl_->stack.back();
  impl_->stack.pop_back();
  target_->restore();
}

void ExtCanvas::setTransform(const AffineTransform& t) {
  impl_->state.transform = t;
  applyTransform(*target_, t);
}

void ExtCanvas::concatTransform(const AffineTransform& t) { setTransform(impl_->state.transform * t); }

const AffineTransform& ExtCanvas::transform() const { return impl_->state.transform; }

void ExtCanvas::setGlobalAlpha(float a) {
  impl_->state.alpha = std::isfinite(a) ? std::clamp(a, 0.f, 1.f) : 0.f;
  target_->setGlobalAlpha(impl_->state.alpha);
}

float ExtCanvas::globalAlpha() const { return impl_->state.alpha; }

// --- clips ----------------------------------------------------------------------------------------------------
// Every clip is applied to the cpp_canvas target immediately (the layer code and drawCanvas rely on the target
// honouring all clips) and tracked as device bounds so draws outside are culled. A rectangle that provably contains
// the current clip is dropped: cpp_canvas allocates and scan-converts a mask per clip() (capabilities §4.5).

namespace {
// Device geometry beyond what cpp_canvas's float -> int conversions survive (its clip() takes the path bounds as int).
bool hostileDeviceRect(const Rect& r) {
  constexpr float kLimit = 1e7f;
  return !(std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height)) || std::fabs(r.x) > kLimit ||
         std::fabs(r.y) > kLimit || std::fabs(r.right()) > kLimit || std::fabs(r.bottom()) > kLimit;
}
}  // namespace

// Clips everything away. cpp_canvas's clip() converts the bounds of the path's polygon to int and a degenerate polygon
// has none (undefined behaviour), so a one pixel square far outside the surface is used instead, in device space.
void ExtCanvas::clipNothing() {
  ++extra_->clipCount;
  Path off;
  off.addRect(Rect(-64, -64, 1, 1));
  ::Path2D path = off.toPath2D();
  target_->setTransform(1, 0, 0, 1, 0, 0);
  target_->clip(path, "nonzero");
  applyTransform(*target_, impl_->state.transform);
  impl_->state.clipBounds = IntRect();
}

void ExtCanvas::clipRect(const Rect& rIn) {
  Rect r = rIn;
  const AffineTransform& t = impl_->state.transform;
  if (std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height) && t.preservesAxisAlignment()) {
    Rect dev = t.mapRect(r);
    const IntRect& cb = impl_->state.clipBounds;
    if (dev.x <= cb.x && dev.y <= cb.y && dev.right() >= cb.right() && dev.bottom() >= cb.bottom()) return;  // redundant
    // Only the part inside the current clip matters; clamping to it (plus a margin that keeps the anti-aliased edge out
    // of view) keeps the mask small and the coordinates sane. A rect entirely outside clips everything.
    if (auto inv = t.inverse()) {
      Rect limit(cb.x - 4.f, cb.y - 4.f, cb.width + 8.f, cb.height + 8.f);
      Rect clamped = dev.intersection(limit);
      if (clamped.isEmpty()) {
        clipNothing();
        return;
      }
      if (!(clamped == dev)) r = inv->mapRect(clamped);
    }
  }
  if (r.isEmpty() || !(std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height))) {
    clipNothing();
    return;
  }
  Path p;
  p.addRect(r);
  clipPath(p);
}

void ExtCanvas::clipPath(const Path& p, FillRule rule) {
  Rect device = impl_->state.transform.mapRect(p.bounds());
  // Fail closed: an empty path, or geometry too large to hand to cpp_canvas, shows nothing through the clip.
  if (p.isEmpty() || device.isEmpty() || hostileDeviceRect(device)) {
    clipNothing();
    return;
  }
  ++extra_->clipCount;
  ::Path2D path = p.toPath2D();
  target_->clip(path, rule == FillRule::EvenOdd ? "evenodd" : "nonzero");
  impl_->state.clipBounds.intersect(enclosingIntRect(device));
}

void ExtCanvas::clipRoundedRect(const RoundedRect& r) {
  if (!r.isRounded()) {
    clipRect(r.rect);
    return;
  }
  clipPath(r.toPath());
}

void ExtCanvas::clipOutRoundedRect(const RoundedRect& r) {
  // Even-odd of (everything visible + the rounded rect) clips out the rounded rect. "Everything" is the current
  // clip bounds mapped back to user space, so cpp_canvas never builds a mask the size of 2e6 x 2e6 pixels.
  auto inv = impl_->state.transform.inverse();
  if (!inv) return;
  if (hostileDeviceRect(impl_->state.transform.mapRect(r.rect))) return;  // not representable: nothing is clipped out
  Rect cb = Rect(impl_->state.clipBounds.x - 1.f, impl_->state.clipBounds.y - 1.f, impl_->state.clipBounds.width + 2.f,
                 impl_->state.clipBounds.height + 2.f);
  Path p;
  p.moveTo(inv->map(Point(cb.x, cb.y)));
  p.lineTo(inv->map(Point(cb.right(), cb.y)));
  p.lineTo(inv->map(Point(cb.right(), cb.bottom())));
  p.lineTo(inv->map(Point(cb.x, cb.bottom())));
  p.close();
  p.addPath(r.toPath());
  ::Path2D path = p.toPath2D();
  ++extra_->clipCount;
  target_->clip(path, "evenodd");
}

IntRect ExtCanvas::clipBounds() const { return impl_->state.clipBounds; }

// --- scratch canvases ---------------------------------------------------------------------------------------

int ExtCanvas::acquireScratch(int w, int h) {
  w = std::max(1, w);
  h = std::max(1, h);
  auto& pool = extra_->pool;
  int pick = -1;
  bool fresh = false;
  for (size_t i = 0; i < pool.size(); ++i)
    if (!pool[i].busy && pool[i].canvas && pool[i].canvas->width() == w && pool[i].canvas->height() == h) {
      pick = static_cast<int>(i);
      break;
    }
  if (pick < 0) {
    constexpr size_t kPoolSize = 6;
    if (pool.size() < kPoolSize) {
      pool.emplace_back();
      pick = static_cast<int>(pool.size()) - 1;
    } else {
      for (size_t i = 0; i < pool.size(); ++i)
        if (!pool[i].busy && (pick < 0 || pool[i].lastUse < pool[pick].lastUse)) pick = static_cast<int>(i);
      if (pick < 0) {
        pool.emplace_back();
        pick = static_cast<int>(pool.size()) - 1;
      }
    }
    pool[pick].canvas = std::make_shared<::Canvas>(::Canvas::createVirtual(w, h));
    fresh = true;
  }
  Extra::Slot& slot = pool[pick];
  slot.busy = true;
  slot.lastUse = ++extra_->tick;
  slot.canvas->reset();
  if (!fresh) clearTransparent(*slot.canvas);
  return pick;
}

::Canvas& ExtCanvas::scratchAt(int slot) { return *extra_->pool[slot].canvas; }

void ExtCanvas::releaseScratch(int slot) {
  if (slot >= 0 && slot < static_cast<int>(extra_->pool.size())) extra_->pool[slot].busy = false;
}

::Canvas& ExtCanvas::scratchCanvas(int w, int h) {
  // Legacy accessor: the two most recent canvases stay valid (mask + paint pairs), older ones are recycled.
  int& hold = extra_->publicHold[extra_->publicNext];
  extra_->publicNext ^= 1;
  releaseScratch(hold);
  hold = acquireScratch(w, h);
  return scratchAt(hold);
}

// --- compositing primitive -----------------------------------------------------------------------------------

void ExtCanvas::compositeDevice(const Bitmap& bmp, IntPoint at, float opacity) {
  if (bmp.isEmpty()) return;
  IntRect r = IntRect(at.x, at.y, bmp.width(), bmp.height())
                  .intersection(impl_->state.clipBounds)
                  .intersection(IntRect(0, 0, width(), height()));
  float alpha = impl_->state.alpha * opacity;
  if (r.isEmpty() || !(alpha > 0)) return;
  // Fast path: opaque pixels at full alpha on a target without clips are a plain replace, which putImageData does
  // exactly (it source-over blends natively and replaces in the browser; identical for opaque pixels). It skips the
  // scratch canvas and the drawCanvas pass, which together cost more than the write itself (capabilities §8.1).
  if (alpha >= 1.f && extra_->clipCount == 0 && regionIsOpaque(bmp, IntRect(r.x - at.x, r.y - at.y, r.width, r.height))) {
    if (r.width == bmp.width() && r.height == bmp.height()) {
      target_->putImageData(bmp.bytes(), bmp.width(), bmp.height(), r.x, r.y);
    } else {
      RefPtr<Bitmap> part = bmp.cropped(IntRect(r.x - at.x, r.y - at.y, r.width, r.height));
      target_->putImageData(part->bytes(), part->width(), part->height(), r.x, r.y);
    }
    return;
  }
  int slot = acquireScratch(r.width, r.height);
  ::Canvas& s = scratchAt(slot);
  // putImageData clips to the canvas, so a negative offset crops the bitmap to the visible part.
  s.putImageData(bmp.bytes(), bmp.width(), bmp.height(), at.x - r.x, at.y - r.y);
  target_->save();
  target_->resetTransform();
  target_->setGlobalAlpha(std::min(alpha, 1.f));
  target_->drawCanvas(s, static_cast<float>(r.x), static_cast<float>(r.y));
  target_->restore();
  releaseScratch(slot);
}

// --- solid drawing -------------------------------------------------------------------------------------------

void ExtCanvas::clear(Color c) {
#ifdef __EMSCRIPTEN__
  // clear() is a source-over fill in the browser: replace explicitly.
  target_->save();
  target_->resetTransform();
  target_->setGlobalAlpha(1);
  target_->clearRect(0, 0, static_cast<float>(width()), static_cast<float>(height()));
  if (!c.isTransparent()) {
    target_->setFillStyle(toCanvasColor(c));
    target_->fillRect(0, 0, static_cast<float>(width()), static_cast<float>(height()));
  }
  target_->restore();
#else
  target_->clear(toCanvasColor(c));
#endif
}

void ExtCanvas::fillDeviceRect(const Rect& dev, const Paint& paint) {
  IntRect vis = enclosingIntRect(dev).intersection(impl_->state.clipBounds).intersection(IntRect(0, 0, width(), height()));
  if (vis.isEmpty() || dev.isEmpty()) return;
  auto near = [](float v) { return std::fabs(v - std::round(v)) < 1e-3f; };
  const bool aligned = near(dev.x) && near(dev.y) && near(dev.right()) && near(dev.bottom());
  const bool solid = paint.kind == Paint::Kind::Solid;
  const int64_t area = static_cast<int64_t>(vis.width) * vis.height;
  if (solid && (aligned || !extra_->exact || area > kExactSolidMaxArea)) {
    // Pixel-aligned (or too large for the exact path): cpp_canvas's own rect fill is exact here and fastest.
    target_->save();
    target_->resetTransform();
    target_->setFillStyle(toCanvasColor(paint.color));
    target_->fillRect(aligned ? std::round(dev.x) : dev.x, aligned ? std::round(dev.y) : dev.y,
                      aligned ? std::round(dev.right()) - std::round(dev.x) : dev.width,
                      aligned ? std::round(dev.bottom()) - std::round(dev.y) : dev.height);
    target_->restore();
    return;
  }
  CoverageMask m;
  m.rect = vis;
  if (aligned) {
    m.full = true;
  } else {
    // Exact coverage of an axis-aligned rectangle is separable: the product of the covered fractions of the pixel
    // column and row.
    std::vector<float> cx(vis.width), cy(vis.height);
    for (int x = 0; x < vis.width; ++x)
      cx[x] = std::clamp(std::min<float>(vis.x + x + 1, dev.right()) - std::max<float>(vis.x + x, dev.x), 0.f, 1.f);
    for (int y = 0; y < vis.height; ++y)
      cy[y] = std::clamp(std::min<float>(vis.y + y + 1, dev.bottom()) - std::max<float>(vis.y + y, dev.y), 0.f, 1.f);
    m.alpha.resize(static_cast<size_t>(area));
    for (int y = 0; y < vis.height; ++y)
      for (int x = 0; x < vis.width; ++x) m.alpha[static_cast<size_t>(y) * vis.width + x] = static_cast<uint8_t>(cx[x] * cy[y] * 255.f + 0.5f);
  }
  fillCoverage(m, paint);
}

void ExtCanvas::fillRect(const Rect& r, const Paint& paint) {
  if (!std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.width) || !std::isfinite(r.height) || r.isEmpty()) return;
  if (paint.kind == Paint::Kind::Solid && paint.color.isTransparent()) return;
  const AffineTransform& t = impl_->state.transform;
  if (t.b == 0 && t.c == 0) {
    fillDeviceRect(t.mapRect(r), paint);
    return;
  }
  Path p;
  p.addRect(r);
  fillPath(p, paint);
}

void ExtCanvas::fillRoundedRect(const RoundedRect& r, const Paint& paint) {
  if (!r.isRounded()) {
    fillRect(r.rect, paint);
    return;
  }
  // A large solid rounded rectangle would exceed the exact-coverage size limit and fall back to cpp_canvas's five
  // sub-scanline anti-aliasing on its curves. Almost all of its area is the fully covered interior, so that is filled
  // with an exact pixel-aligned rect and only the thin ring around it (at most one corner radius wide) is rasterised
  // with exact coverage. The pieces cover disjoint pixels, so a translucent colour is never blended twice.
  const AffineTransform& t = impl_->state.transform;
  if (paint.kind == Paint::Kind::Solid && extra_->exact && t.b == 0 && t.c == 0 && t.a > 0 && t.d > 0 && std::isfinite(t.a) && std::isfinite(t.d) &&
      std::isfinite(r.rect.x) && std::isfinite(r.rect.y) && std::isfinite(r.rect.width) && std::isfinite(r.rect.height)) {
    // The shape in device space relative to its own whole-pixel origin, computed in double: a whole-pixel translation then
    // changes only the origin, so the shape rasterizes to the same coverage wherever it lands (a compositor tile and a full
    // repaint put it at different device positions; float coordinates of different magnitudes round differently).
    RoundedRect dev = r;
    dev.constrainRadii();
    const double ax = t.a * static_cast<double>(dev.rect.x) + t.e, ay = t.d * static_cast<double>(dev.rect.y) + t.f;
    const int ox = static_cast<int>(std::floor(ax)), oy = static_cast<int>(std::floor(ay));
    dev.rect = Rect(static_cast<float>(ax - ox), static_cast<float>(ay - oy), static_cast<float>(t.a * dev.rect.width), static_cast<float>(t.d * dev.rect.height));
    for (Size* s : {&dev.topLeft, &dev.topRight, &dev.bottomRight, &dev.bottomLeft}) {
      s->width = static_cast<float>(s->width * t.a);
      s->height = static_cast<float>(s->height * t.d);
    }
    IntRect full = enclosingIntRect(dev.rect).moved(IntPoint(ox, oy));
    IntRect visible = full.intersection(impl_->state.clipBounds).intersection(IntRect(0, 0, width(), height()));
    if (visible.isEmpty()) return;
    if (static_cast<int64_t>(visible.width) * visible.height > kExactSolidMaxArea) {
      const float left = std::max(dev.topLeft.width, dev.bottomLeft.width), right = std::max(dev.topRight.width, dev.bottomRight.width);
      const float top = std::max(dev.topLeft.height, dev.topRight.height), bottom = std::max(dev.bottomLeft.height, dev.bottomRight.height);
      const int x0 = ox + static_cast<int>(std::ceil(dev.rect.x + left)), x1 = ox + static_cast<int>(std::floor(dev.rect.right() - right));
      const int y0 = oy + static_cast<int>(std::ceil(dev.rect.y + top)), y1 = oy + static_cast<int>(std::floor(dev.rect.bottom() - bottom));
      if (x1 > x0 && y1 > y0) {
        fillDeviceRect(Rect(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1 - x0), static_cast<float>(y1 - y0)), paint);
        const std::vector<std::vector<Point>> polygons = dev.toPath().flatten(0.1f);   // relative to (ox, oy)
        const IntRect bands[4] = {IntRect::fromEdges(full.x, full.y, full.right(), y0), IntRect::fromEdges(full.x, y1, full.right(), full.bottom()),
                                  IntRect::fromEdges(full.x, y0, x0, y1), IntRect::fromEdges(x1, y0, full.right(), y1)};
        for (const IntRect& band : bands) {
          IntRect area = band.intersection(visible);
          if (area.isEmpty()) continue;
          CoverageMask mask = rasterizeCoverage(polygons, FillRule::NonZero, area.moved(IntPoint(-ox, -oy)));
          mask.rect.move(ox, oy);
          fillCoverage(mask, paint);
        }
        return;
      }
    }
  }
  fillPath(r.toPath(), paint);
}

void ExtCanvas::strokeRect(const Rect& r, Color c, float width) {
  Path p;
  p.addRect(r);
  StrokeStyle s;
  s.width = width;
  strokePath(p, Paint::solid(c), s);
}

// --- pixels -------------------------------------------------------------------------------------------------

RefPtr<Bitmap> ExtCanvas::readPixels(const IntRect& r) const {
  IntRect c = r.intersection(IntRect(0, 0, width(), height()));
  if (c.isEmpty()) return makeRef<Bitmap>(0, 0);
  std::vector<uint8_t> px = target_->getImageData(c.x, c.y, c.width, c.height);
  return makeRef<Bitmap>(c.width, c.height, std::move(px));
}

void ExtCanvas::writePixels(const Bitmap& bitmap, IntPoint at) {
  if (bitmap.isEmpty()) return;
  target_->save();
  target_->resetTransform();
  target_->clearRect(static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(bitmap.width()),
                     static_cast<float>(bitmap.height()));
  int slot = acquireScratch(bitmap.width(), bitmap.height());
  ::Canvas& surface = scratchAt(slot);
  surface.putImageData(bitmap.bytes(), bitmap.width(), bitmap.height(), 0, 0);
  target_->setGlobalAlpha(1);
  target_->drawCanvas(surface, static_cast<float>(at.x), static_cast<float>(at.y));
  target_->restore();
  releaseScratch(slot);
}

}  // namespace web::gfx
