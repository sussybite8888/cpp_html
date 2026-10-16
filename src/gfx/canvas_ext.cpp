// ExtCanvas core (owner: gfx-raster-core): state and clip stack, solid fills, pixel access
// and scratch surfaces. The other ExtCanvas members live in ext/*.cpp (split by
// w0-lower-modules, moved verbatim; see the owner comment at the top of each file).
#include "gfx/canvas_ext.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "base/assert.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

ExtCanvas::ExtCanvas(::Canvas& target) : impl_(std::make_unique<Impl>()), target_(&target) {
  impl_->state.clipBounds = IntRect(0, 0, target.width(), target.height());
}

ExtCanvas::~ExtCanvas() = default;

int ExtCanvas::width() const { return target_->width(); }

int ExtCanvas::height() const { return target_->height(); }

void ExtCanvas::save() {
  impl_->stack.push_back(impl_->state);
  target_->save();
}

void ExtCanvas::restore() {
  if (impl_->stack.empty()) return;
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

void ExtCanvas::clipRect(const Rect& r) {
  Path p;
  p.addRect(r);
  clipPath(p);
}

void ExtCanvas::clipPath(const Path& p, FillRule rule) {
  ::Path2D path = p.toPath2D();
  target_->clip(path, rule == FillRule::EvenOdd ? "evenodd" : "nonzero");
  Rect device = impl_->state.transform.mapRect(p.bounds());
  impl_->state.clipBounds.intersect(enclosingIntRect(device));
}

void ExtCanvas::clipRoundedRect(const RoundedRect& r) {
  Path p;
  p.addRoundedRect(r);
  clipPath(p);
}

void ExtCanvas::clipOutRoundedRect(const RoundedRect& r) {
  // Even-odd of (huge rect + rounded rect) clips everything inside the rounded rect.
  Path p;
  p.addRect(Rect(-1e6f, -1e6f, 2e6f, 2e6f));
  p.addRoundedRect(r);
  ::Path2D path = p.toPath2D();
  target_->clip(path, "evenodd");
}

IntRect ExtCanvas::clipBounds() const { return impl_->state.clipBounds; }

void ExtCanvas::setGlobalAlpha(float a) {
  impl_->state.alpha = std::clamp(a, 0.f, 1.f);
  target_->setGlobalAlpha(impl_->state.alpha);
}

float ExtCanvas::globalAlpha() const { return impl_->state.alpha; }

void ExtCanvas::clear(Color c) { target_->clear(toCanvasColor(c)); }

void ExtCanvas::fillRect(const Rect& r, const Paint& paint) {
  if (paint.kind == Paint::Kind::Solid) {
    if (paint.color.isTransparent()) return;
    target_->setFillStyle(toCanvasColor(paint.color));
    target_->fillRect(r.x, r.y, r.width, r.height);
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
  Path p;
  p.addRoundedRect(r);
  fillPath(p, paint);
}

void ExtCanvas::strokeRect(const Rect& r, Color c, float width) {
  Path p;
  p.addRect(r);
  StrokeStyle s;
  s.width = width;
  strokePath(p, Paint::solid(c), s);
}

RefPtr<Bitmap> ExtCanvas::readPixels(const IntRect& r) const {
  IntRect c = r.intersection(IntRect(0, 0, width(), height()));
  if (c.isEmpty()) return makeRef<Bitmap>(0, 0);
  std::vector<uint8_t> px = target_->getImageData(c.x, c.y, c.width, c.height);
  return makeRef<Bitmap>(c.width, c.height, std::move(px));
}

void ExtCanvas::writePixels(const Bitmap& bitmap, IntPoint at) {
  target_->save();
  target_->resetTransform();
  target_->clearRect(static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(bitmap.width()),
                     static_cast<float>(bitmap.height()));
  ::Canvas& surface = scratchCanvas(bitmap.width(), bitmap.height());
  surface.reset();
  surface.clear(::Color{0, 0, 0, 0});
  surface.putImageData(bitmap.bytes(), bitmap.width(), bitmap.height(), 0, 0);
  target_->setGlobalAlpha(1);
  target_->drawCanvas(surface, static_cast<float>(at.x), static_cast<float>(at.y));
  target_->restore();
}

::Canvas& ExtCanvas::scratchCanvas(int w, int h) {
  w = std::max(1, w);
  h = std::max(1, h);
  // Two rotating scratch surfaces (mask + paint). Reallocate when too small.
  static thread_local int next = 0;
  if (impl_->scratch.size() < 2) impl_->scratch.resize(2);
  auto& slot = impl_->scratch[next++ % 2];
  if (!slot || slot->width() != w || slot->height() != h) slot = std::make_unique<::Canvas>(::Canvas::createVirtual(w, h));
  return *slot;
}

}  // namespace web::gfx
