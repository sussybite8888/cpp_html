// ExtCanvas skeleton: solid paints, clipping, transforms and pixel access are
// real so the engine can paint boxes today. Gradients/images use a simple
// per-pixel path; blur, blend modes, filters, projective warps and layer
// compositing are the gfx-canvas-ext package (see WORKPLAN.md).
#include "gfx/canvas_ext.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "base/assert.h"
#include "canvas.h"

namespace web::gfx {

namespace {
::Color toCanvasColor(const Color& c) { return ::Color{c.r8(), c.g8(), c.b8(), c.a8()}; }

struct State {
  AffineTransform transform;
  float alpha = 1;
  IntRect clipBounds;
};
}  // namespace

struct ExtCanvas::Impl {
  std::vector<State> stack;
  State state;
  std::vector<std::unique_ptr<::Canvas>> scratch;
  struct Layer {
    LayerOptions options;
    std::unique_ptr<::Canvas> surface;
    ::Canvas* previousTarget;
    State savedState;
    std::vector<State> savedStack;
  };
  std::vector<Layer> layers;
};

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

static void applyTransform(::Canvas& c, const AffineTransform& t) {
  c.setTransform(static_cast<float>(t.a), static_cast<float>(t.b), static_cast<float>(t.c), static_cast<float>(t.d),
                 static_cast<float>(t.e), static_cast<float>(t.f));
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

void ExtCanvas::fillPath(const Path& p, const Paint& paint, FillRule rule) {
  if (p.isEmpty()) return;
  const char* ruleName = rule == FillRule::EvenOdd ? "evenodd" : "nonzero";
  if (paint.kind == Paint::Kind::Solid) {
    if (paint.color.isTransparent()) return;
    target_->setFillStyle(toCanvasColor(paint.color));
    ::Path2D path = p.toPath2D();
    target_->fill(path, ruleName);
    return;
  }
  // Non-solid paint: coverage mask from a scratch canvas, paint evaluated per
  // pixel, composited with drawCanvas (clip + alpha applied by cpp_canvas).
  Rect deviceBounds = impl_->state.transform.mapRect(p.bounds());
  IntRect bounds = enclosingIntRect(deviceBounds).intersection(impl_->state.clipBounds);
  if (bounds.isEmpty()) return;
  ::Canvas& mask = scratchCanvas(bounds.width, bounds.height);
  mask.reset();
  mask.clear(::Color{0, 0, 0, 0});
  AffineTransform local = AffineTransform::translation(-bounds.x, -bounds.y) * impl_->state.transform;
  applyTransform(mask, local);
  mask.setFillStyle(::Color{255, 255, 255, 255});
  ::Path2D path = p.toPath2D();
  mask.fill(path, ruleName);
  std::vector<uint8_t> coverage = mask.getImageData(0, 0, bounds.width, bounds.height);
  std::vector<uint8_t> out(coverage.size());
  for (int y = 0; y < bounds.height; ++y) {
    for (int x = 0; x < bounds.width; ++x) {
      size_t i = (static_cast<size_t>(y) * bounds.width + x) * 4;
      uint8_t cov = coverage[i + 3];
      if (!cov) continue;
      Color c;
      Point device(bounds.x + x + 0.5f, bounds.y + y + 0.5f);
      if (paint.kind == Paint::Kind::Gradient && paint.gradient) {
        c = paint.gradient->colorAtDevicePoint(device);
      } else if (paint.kind == Paint::Kind::Image && paint.image && !paint.image->isEmpty()) {
        auto inv = paint.imageTransform.inverse();
        Point ip = inv ? inv->map(device) : device;
        int ix = static_cast<int>(std::floor(ip.x)), iy = static_cast<int>(std::floor(ip.y));
        int w = paint.image->width(), h = paint.image->height();
        if (paint.repeatX) ix = ((ix % w) + w) % w;
        if (paint.repeatY) iy = ((iy % h) + h) % h;
        if (ix < 0 || iy < 0 || ix >= w || iy >= h) continue;
        c = paint.image->pixel(ix, iy);
      } else {
        c = paint.color;
      }
      out[i] = c.r8();
      out[i + 1] = c.g8();
      out[i + 2] = c.b8();
      out[i + 3] = static_cast<uint8_t>(c.a8() * cov / 255);
    }
  }
  ::Canvas& surface = scratchCanvas(bounds.width, bounds.height);
  surface.reset();
  surface.clear(::Color{0, 0, 0, 0});
  surface.putImageData(out, bounds.width, bounds.height, 0, 0);
  target_->save();
  target_->resetTransform();
  target_->drawCanvas(surface, static_cast<float>(bounds.x), static_cast<float>(bounds.y));
  target_->restore();
}

void ExtCanvas::strokePath(const Path& p, const Paint& paint, const StrokeStyle& style) {
  if (p.isEmpty() || style.width <= 0) return;
  target_->setLineWidth(style.width);
  target_->setLineCap(style.cap == LineCap::Round ? "round" : style.cap == LineCap::Square ? "square" : "butt");
  target_->setLineJoin(style.join == LineJoin::Round ? "round" : style.join == LineJoin::Bevel ? "bevel" : "miter");
  target_->setMiterLimit(style.miterLimit);
  target_->setLineDash(style.dash);
  target_->setLineDashOffset(style.dashOffset);
  Color c = paint.kind == Paint::Kind::Solid ? paint.color : (paint.gradient ? paint.gradient->colorAt(0.5f) : paint.color);
  target_->setStrokeStyle(toCanvasColor(c));
  ::Path2D path = p.toPath2D();
  target_->stroke(path);
  target_->setLineDash({});
}

void ExtCanvas::strokeRect(const Rect& r, Color c, float width) {
  Path p;
  p.addRect(r);
  StrokeStyle s;
  s.width = width;
  strokePath(p, Paint::solid(c), s);
}

void ExtCanvas::drawBitmap(const Bitmap& bitmap, const Rect& dest, const Rect& src, bool smooth, float opacity, BlendMode) {
  if (bitmap.isEmpty() || dest.isEmpty() || src.isEmpty()) return;
  // Resample the source rect into device space then composite.
  Rect deviceDest = impl_->state.transform.mapRect(dest);
  IntRect bounds = enclosingIntRect(deviceDest).intersection(impl_->state.clipBounds);
  if (bounds.isEmpty()) return;
  RefPtr<Bitmap> crop = bitmap.cropped(enclosingIntRect(src));
  RefPtr<Bitmap> scaled = crop->scaled(std::max(1, static_cast<int>(std::lround(deviceDest.width))),
                                       std::max(1, static_cast<int>(std::lround(deviceDest.height))), smooth);
  ::Canvas& surface = scratchCanvas(scaled->width(), scaled->height());
  surface.reset();
  surface.clear(::Color{0, 0, 0, 0});
  surface.putImageData(scaled->bytes(), scaled->width(), scaled->height(), 0, 0);
  target_->save();
  target_->resetTransform();
  target_->setGlobalAlpha(impl_->state.alpha * opacity);
  target_->drawCanvas(surface, std::round(deviceDest.x), std::round(deviceDest.y));
  target_->restore();
}

void ExtCanvas::drawBitmapProjective(const Bitmap& bitmap, const Transform& transform, float opacity, bool smooth) {
  // Projective warp is implemented by the gfx-canvas-ext package; fall back to
  // the affine part so content remains visible.
  Rect src(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height()));
  save();
  concatTransform(transform.toAffine());
  drawBitmap(bitmap, src, src, smooth, opacity);
  restore();
}

void ExtCanvas::drawGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint) {
  Path batch;
  for (const GlyphDraw& g : glyphs)
    if (g.outline) batch.addPath(*g.outline, AffineTransform::translation(g.position.x, g.position.y));
  fillPath(batch, paint, FillRule::NonZero);
}

void ExtCanvas::strokeGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint, const StrokeStyle& style) {
  Path batch;
  for (const GlyphDraw& g : glyphs)
    if (g.outline) batch.addPath(*g.outline, AffineTransform::translation(g.position.x, g.position.y));
  strokePath(batch, paint, style);
}

void ExtCanvas::drawBoxShadow(const RoundedRect& box, const Shadow& shadow) {
  // Unblurred approximation until the canvas-ext package lands: offset,
  // spread, inset handled; blur ignored.
  RoundedRect r = box;
  r.rect.move(shadow.offset.x, shadow.offset.y);
  r.rect.inflate(shadow.spread, shadow.spread);
  save();
  if (shadow.inset) {
    clipRoundedRect(box);
    Path p;
    p.addRect(Rect(-1e6f, -1e6f, 2e6f, 2e6f));
    p.addRoundedRect(r);
    fillPath(p, Paint::solid(shadow.color), FillRule::EvenOdd);
  } else {
    clipOutRoundedRect(box);
    fillRoundedRect(r, Paint::solid(shadow.color));
  }
  restore();
}

void ExtCanvas::drawPathShadow(const Path& p, const Shadow& shadow, FillRule rule) {
  fillPath(p.transformed(AffineTransform::translation(shadow.offset.x, shadow.offset.y)), Paint::solid(shadow.color), rule);
}

void ExtCanvas::blur(Bitmap&, float) {}
void ExtCanvas::applyFilters(Bitmap&, const FilterChain&) {}

Color ExtCanvas::blendPixel(Color src, Color dst, BlendMode mode) {
  if (mode == BlendMode::Normal || mode == BlendMode::SourceOver) return src.blendedOnto(dst);
  return src.blendedOnto(dst);  // other modes: gfx-canvas-ext package
}

void ExtCanvas::beginLayer(const LayerOptions& options) {
  Impl::Layer layer;
  layer.options = options;
  IntRect bounds = options.bounds.isEmpty() ? IntRect(0, 0, width(), height()) : options.bounds;
  layer.surface = std::make_unique<::Canvas>(::Canvas::createVirtual(std::max(1, bounds.width), std::max(1, bounds.height)));
  layer.surface->clear(::Color{0, 0, 0, 0});
  layer.previousTarget = target_;
  layer.savedState = impl_->state;
  layer.savedStack = std::move(impl_->stack);
  impl_->stack.clear();
  target_ = layer.surface.get();
  impl_->state.clipBounds = IntRect(0, 0, bounds.width, bounds.height);
  impl_->state.alpha = 1;
  // Content drawn in device space shifts by the layer origin.
  impl_->state.transform = AffineTransform::translation(-bounds.x, -bounds.y) * layer.savedState.transform;
  applyTransform(*target_, impl_->state.transform);
  impl_->layers.push_back(std::move(layer));
}

void ExtCanvas::endLayer() {
  if (impl_->layers.empty()) return;
  Impl::Layer layer = std::move(impl_->layers.back());
  impl_->layers.pop_back();
  target_ = layer.previousTarget;
  impl_->state = layer.savedState;
  impl_->stack = std::move(layer.savedStack);
  IntRect bounds = layer.options.bounds.isEmpty() ? IntRect(0, 0, width(), height()) : layer.options.bounds;
  target_->save();
  target_->resetTransform();
  target_->setGlobalAlpha(impl_->state.alpha * layer.options.opacity);
  if (layer.options.transform && !layer.options.transform->isIdentity()) {
    AffineTransform t = layer.options.transform->toAffine();
    applyTransform(*target_, t);
  }
  target_->drawCanvas(*layer.surface, static_cast<float>(bounds.x), static_cast<float>(bounds.y));
  target_->restore();
  applyTransform(*target_, impl_->state.transform);
}

int ExtCanvas::layerDepth() const { return static_cast<int>(impl_->layers.size()); }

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
