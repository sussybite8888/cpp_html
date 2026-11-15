// Display list interpreter (docs/design/paint.md §5): a stack machine over ExtCanvas. All drawing goes through ExtCanvas
// (ARCHITECTURE.md §10 raster backend rules); masks and small tiles render into virtual canvases wrapped in an ExtCanvas of
// their own. The device scale factor is the base transform; items outside the current clip (the damage rect among others) are
// skipped, and so are whole layers outside it.
#include "paint/raster.h"

#include <algorithm>
#include <cmath>
#include <type_traits>

#include "canvas.h"
#include "paint/property_trees.h"
#include "paint/text/text_painter.h"

namespace web::paint {

namespace {

// A stack of reflections replays its content 2^n times; inside this many they draw once.
constexpr int kMaxReflectionDepth = 2;
constexpr int kMaxFrameDepth = 32;
constexpr int64_t kMaxMaskPixels = 1 << 25;
constexpr int kMaxPlaneSide = 16384;

int64_t pixelsOf(const gfx::IntRect& r) { return r.isEmpty() ? 0 : static_cast<int64_t>(r.width) * r.height; }

// The device px held by the live effect surfaces and masks of one raster, shared with the rasters of its mask layers.
struct SurfaceBudget {
  int64_t limit = 0, live = 0, peak = 0;
  bool reserve(int64_t pixels) {
    if (pixels > limit - live) return false;
    live += pixels;
    peak = std::max(peak, live);
    return true;
  }
  void release(int64_t pixels) { live -= pixels; }
};

gfx::FilterChain scaledFilters(const gfx::FilterChain& chain, float scale, bool backdrop) {
  gfx::FilterChain out = chain;
  for (gfx::FilterOp& op : out) {
    if (op.kind == gfx::FilterOp::Kind::Blur) {
      op.amount *= scale;   // Filter Effects 1 §6: blur(L) has standard deviation L (CSS px)
      if (backdrop) op.edge = gfx::EdgeMode::Mirror;   // Chrome mirrors the backdrop edge
    } else if (op.kind == gfx::FilterOp::Kind::DropShadow) {
      op.amount *= scale;
      op.offset = gfx::Point(op.offset.x * scale, op.offset.y * scale);
    }
  }
  return out;
}

gfx::Path ringPath(const DrawBorderItem& b) {
  gfx::Path p;
  p.addRoundedRect(b.outer);
  p.addRoundedRect(b.inner);
  return p;
}

// CSS Backgrounds 3 §4: each side is painted in the trapezoid between the outer and inner corners. BoxPainter draws
// its own border geometry; this is the display list's utility item for pre-resolved rings.
void drawBorder(gfx::ExtCanvas& canvas, const DrawBorderItem& b) {
  const auto& e = b.edges;
  bool uniform = true;
  for (int i = 0; i < 4; ++i)
    if (!e[i].isPresent() || !(e[i].color == e[0].color)) uniform = false;
  gfx::Path ring = ringPath(b);
  if (uniform) {
    canvas.fillPath(ring, gfx::Paint::solid(e[0].color), gfx::FillRule::EvenOdd);
    return;
  }
  const gfx::Rect& o = b.outer.rect;
  const gfx::Rect& in = b.inner.rect;
  gfx::Point oc[4] = {{o.x, o.y}, {o.right(), o.y}, {o.right(), o.bottom()}, {o.x, o.bottom()}};
  gfx::Point ic[4] = {{in.x, in.y}, {in.right(), in.y}, {in.right(), in.bottom()}, {in.x, in.bottom()}};
  for (int side = 0; side < 4; ++side) {
    if (!e[side].isPresent() || e[side].color.isTransparent()) continue;
    int a = side, c = (side + 1) % 4;
    gfx::Path trapezoid;
    trapezoid.moveTo(oc[a]);
    trapezoid.lineTo(oc[c]);
    trapezoid.lineTo(ic[c]);
    trapezoid.lineTo(ic[a]);
    trapezoid.close();
    canvas.save();
    canvas.clipPath(trapezoid);
    canvas.fillPath(ring, gfx::Paint::solid(e[side].color), gfx::FillRule::EvenOdd);
    canvas.restore();
  }
}

gfx::Rect imageSourceRect(const gfx::Image& image, const gfx::Rect& fallback) {
  // `src` is in image pixel space. A bitmap decoded for a density d (srcset 2x, image-set()) has an intrinsic size of
  // its pixel size / d, so the whole bitmap is its pixel rect, not the intrinsic one.
  if (image.isBitmap()) {
    const gfx::Bitmap& b = static_cast<const gfx::BitmapImage&>(image).firstFrame();
    if (b.width() > 0 && b.height() > 0) return {0, 0, static_cast<float>(b.width()), static_cast<float>(b.height())};
  }
  gfx::IntrinsicSize s = image.intrinsicSize();
  if (s.width && s.height) return {0, 0, *s.width, *s.height};
  return {0, 0, fallback.width, fallback.height};
}

// The part of `area` (user space) that can reach the canvas: a huge tiled area over a small clip costs the clip.
gfx::Rect visiblePart(gfx::ExtCanvas& canvas, const gfx::Rect& area) {
  std::optional<gfx::AffineTransform> inverse = canvas.transform().inverse();
  if (!inverse) return {};
  gfx::IntRect clip = canvas.clipBounds();
  return area.intersection(inverse->mapRect(gfx::Rect(static_cast<float>(clip.x), static_cast<float>(clip.y),
                                                      static_cast<float>(clip.width), static_cast<float>(clip.height))));
}

// CSS Backgrounds 3 §3.9: tiles start at `tile` and repeat with `spacing` in both directions across `area`. A bitmap goes
// through ExtCanvas::drawBitmapTiled (pattern or replicated tile, any count); vector images draw per tile, and a tile too
// small to draw that way (a thin gradient stripe) is rendered once and replicated as a bitmap.
void drawTiled(gfx::ExtCanvas& canvas, const DrawImageTiledItem& t) {
  if (!(t.tile.width > 0) || !(t.tile.height > 0) || t.area.isEmpty()) return;
  float stepX = t.tile.width + t.spacing.width, stepY = t.tile.height + t.spacing.height;
  if (!std::isfinite(stepX) || !std::isfinite(stepY)) return;
  if (t.image->isBitmap()) {
    if (RefPtr<gfx::Bitmap> frame = t.image->frameAt(0)) {
      canvas.drawBitmapTiled(*frame, t.tile, t.area, t.spacing, t.sampling);
      return;
    }
  }
  gfx::Rect visible = visiblePart(canvas, t.area);
  if (visible.isEmpty()) return;
  constexpr double kMaxDirectTiles = 256;
  double count = (std::floor(visible.width / stepX) + 2) * (std::floor(visible.height / stepY) + 2);
  if (count > kMaxDirectTiles) {
    double sx = canvas.transform().xScale(), sy = canvas.transform().yScale();
    int w = static_cast<int>(std::ceil(t.tile.width * sx)), h = static_cast<int>(std::ceil(t.tile.height * sy));
    if (w < 1 || h < 1 || w > 4096 || h > 4096) return;
    ::Canvas surface = ::Canvas::createVirtual(w, h);
    gfx::ExtCanvas one(surface);
    one.clear(gfx::Color::transparent());
    t.image->drawSampled(one, gfx::Rect(0, 0, static_cast<float>(w), static_cast<float>(h)), imageSourceRect(*t.image, t.tile), t.sampling, 0);
    RefPtr<gfx::Bitmap> tile = one.readPixels(gfx::IntRect(0, 0, w, h));
    if (tile) canvas.drawBitmapTiled(*tile, t.tile, t.area, t.spacing, gfx::ImageSampling::Bilinear);
    return;
  }
  float startX = t.tile.x + std::floor((visible.x - t.tile.x) / stepX) * stepX;
  float startY = t.tile.y + std::floor((visible.y - t.tile.y) / stepY) * stepY;
  gfx::Rect src = imageSourceRect(*t.image, t.tile);
  canvas.save();
  canvas.clipRect(t.area);
  for (float y = startY; y < visible.bottom(); y += stepY)
    for (float x = startX; x < visible.right(); x += stepX)
      t.image->drawSampled(canvas, gfx::Rect(x, y, t.tile.width, t.tile.height), src, t.sampling, 0);
  canvas.restore();
}

// CSS Masking 1 §6.8, on the mask values (alpha) of the layer `a` and of what is below it, `b`.
uint8_t compositeMask(MaskCompositeOp op, uint8_t a, uint8_t b) {
  int x = a, y = b;
  switch (op) {
    case MaskCompositeOp::Add: return static_cast<uint8_t>(x + y - (x * y + 127) / 255);
    case MaskCompositeOp::Subtract: return static_cast<uint8_t>((x * (255 - y) + 127) / 255);
    case MaskCompositeOp::Intersect: return static_cast<uint8_t>((x * y + 127) / 255);
    case MaskCompositeOp::Exclude: return static_cast<uint8_t>((x * (255 - y) + y * (255 - x) + 127) / 255);
  }
  return a;
}

class Interpreter {
 public:
  Interpreter(gfx::ExtCanvas& canvas, float dsf, bool contrast, SurfaceBudget& budget)
      : canvas_(canvas), dsf_(dsf), contrast_(contrast), budget_(budget) {}

  void run(const DisplayList& list, int depth) {
    // The EndLayer of every BeginLayer, for skipping or replaying a group.
    const auto& items = list.items();
    std::vector<uint32_t> ends(items.size(), static_cast<uint32_t>(items.size()));
    std::vector<uint32_t> open;
    for (uint32_t i = 0; i < items.size(); ++i) {
      DisplayItemType t = typeOf(items[i]);
      if (t == DisplayItemType::BeginLayer) open.push_back(i);
      else if (t == DisplayItemType::EndLayer && !open.empty()) {
        ends[open.back()] = i;
        open.pop_back();
      }
    }
    runRange(list, ends, 0, items.size(), depth);
  }

 private:
  // The canvas transform as the layer options want it: device space, without the origins of the enclosing surfaces (the
  // canvas subtracts those itself, ExtCanvas::beginLayer).
  gfx::AffineTransform deviceTransform() const {
    return gfx::AffineTransform::translation(-surfaceShift_.x, -surfaceShift_.y) * canvas_.transform();
  }

  void beginCanvasLayer(const gfx::LayerOptions& options) {
    gfx::AffineTransform before = canvas_.transform();
    canvas_.beginLayer(options);
    gfx::AffineTransform after = canvas_.transform();
    gfx::DoublePoint delta{after.e - before.e, after.f - before.f};
    shiftStack_.push_back(surfaceShift_);
    surfaceShift_.x += delta.x;
    surfaceShift_.y += delta.y;
  }
  void endCanvasLayer() {
    canvas_.endLayer();
    surfaceShift_ = shiftStack_.back();
    shiftStack_.pop_back();
  }

  bool outsideClip(const gfx::Rect& bounds) const {
    gfx::IntRect clip = canvas_.clipBounds();
    gfx::Rect device = canvas_.transform().mapRect(bounds);
    return !device.intersects(gfx::Rect(static_cast<float>(clip.x), static_cast<float>(clip.y), static_cast<float>(clip.width),
                                        static_cast<float>(clip.height)));
  }

  // The current clip in the device space the layer options are written in.
  gfx::IntRect deviceClip() const {
    gfx::IntRect clip = canvas_.clipBounds();
    clip.x -= static_cast<int>(std::lround(surfaceShift_.x));
    clip.y -= static_cast<int>(std::lround(surfaceShift_.y));
    return clip;
  }

  // A plane whose bounds dwarf the canvas keeps only what its warp can show, and never exceeds the largest side a canvas
  // may have (gfx's coverage rasteriser only handles rows up to 32767; a page can make a plane far taller).
  void limitPlaneBounds(gfx::LayerOptions& o) const {
    if (!o.transform) return;
    gfx::IntRect clip = deviceClip();
    int64_t area = static_cast<int64_t>(o.bounds.width) * o.bounds.height;
    int64_t clipArea = static_cast<int64_t>(clip.width) * clip.height;
    if (area > std::max<int64_t>(clipArea * 4, 1 << 20) || o.bounds.width > kMaxPlaneSide || o.bounds.height > kMaxPlaneSide) {
      if (std::optional<gfx::Transform> inverse = o.transform->inverse()) {
        gfx::Rect mapped = inverse->mapRect(gfx::Rect(static_cast<float>(clip.x), static_cast<float>(clip.y), static_cast<float>(clip.width),
                                                      static_cast<float>(clip.height)));
        if (std::isfinite(mapped.x + mapped.y + mapped.width + mapped.height)) {
          gfx::IntRect visible = gfx::enclosingIntRect(mapped).inflated(2, 2).intersection(o.bounds);
          if (!visible.isEmpty()) o.bounds = visible;
        }
      }
    }
    o.bounds.width = std::min(o.bounds.width, kMaxPlaneSide);
    o.bounds.height = std::min(o.bounds.height, kMaxPlaneSide);
  }

  // A group only needs what can reach the current clip, grown by what its filters spread. A huge masked box then renders its
  // masks for the visible part alone. (A plane or a reflection can bring any part of the group into view.)
  void limitGroupBounds(gfx::LayerOptions& o, const LayerParams& p) const {
    if (p.transform3d || p.reflection || o.bounds.isEmpty()) return;
    int outset = static_cast<int>(std::ceil(filterChainOutset(o.filters))) + 2;
    gfx::IntRect visible = o.bounds.intersection(deviceClip().inflated(outset, outset));
    if (!visible.isEmpty()) o.bounds = visible;
  }

  // Renders the mask layers (bottom one first) into one alpha mask covering `bounds` in device px (LayerOptions::mask).
  RefPtr<gfx::Bitmap> renderMask(const std::vector<MaskLayerPaint>& layers, const gfx::IntRect& bounds, const gfx::AffineTransform& base,
                                 int depth) {
    int64_t area = static_cast<int64_t>(bounds.width) * bounds.height;
    if (bounds.isEmpty() || area > kMaxMaskPixels) return nullptr;
    auto mask = makeRef<gfx::Bitmap>(bounds.width, bounds.height);
    uint8_t* out = mask->data();
    for (int64_t i = 0; i < area; ++i) out[i * 4] = out[i * 4 + 1] = out[i * 4 + 2] = 255;
    bool first = true;
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
      RefPtr<gfx::Bitmap> pixels;
      if (layer->list) {
        ::Canvas surface = ::Canvas::createVirtual(bounds.width, bounds.height);
        gfx::ExtCanvas ext(surface);
        ext.clear(gfx::Color::transparent());
        ext.setTransform(gfx::AffineTransform::translation(-bounds.x, -bounds.y) * base);
        Interpreter(ext, dsf_, contrast_, budget_).run(*layer->list, depth + 1);
        pixels = ext.readPixels(gfx::IntRect(0, 0, bounds.width, bounds.height));
      }
      for (int64_t i = 0; i < area; ++i) {
        uint8_t value = 0;
        if (pixels) {
          const uint8_t* p = pixels->data() + i * 4;
          value = layer->luminance
                      ? static_cast<uint8_t>((0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) * (p[3] / 255.f) + 0.5f)
                      : p[3];
        }
        out[i * 4 + 3] = first ? value : compositeMask(layer->composite, value, out[i * 4 + 3]);
      }
      first = false;
    }
    return mask;
  }

  // Multiplies a raster mask into `o` (LayerParams::mask placed at maskRect; nothing shows outside it).
  void applyRasterMask(const LayerParams& p, gfx::LayerOptions& o, const gfx::AffineTransform& base) {
    if (!p.mask || p.mask->isEmpty() || o.bounds.isEmpty()) return;
    int64_t area = static_cast<int64_t>(o.bounds.width) * o.bounds.height;
    if (area > kMaxMaskPixels) return;
    gfx::Rect rect = base.mapRect(p.maskRect);
    if (!(rect.width > 0) || !(rect.height > 0)) return;
    auto scaled = makeRef<gfx::Bitmap>(o.bounds.width, o.bounds.height);
    for (int y = 0; y < o.bounds.height; ++y) {
      uint8_t* row = scaled->row(y);
      for (int x = 0; x < o.bounds.width; ++x) {
        float u = (o.bounds.x + x + 0.5f - rect.x) / rect.width * static_cast<float>(p.mask->width());
        float v = (o.bounds.y + y + 0.5f - rect.y) / rect.height * static_cast<float>(p.mask->height());
        if (u < 0 || v < 0 || u >= p.mask->width() || v >= p.mask->height()) continue;
        const uint8_t* s = p.mask->row(static_cast<int>(v)) + static_cast<int>(u) * 4;
        std::copy(s, s + 4, row + x * 4);
      }
    }
    if (o.mask) {   // both apply
      uint8_t* a = o.mask->data();
      const uint8_t* b = scaled->data();
      for (int64_t i = 0; i < area; ++i) {
        const uint8_t* q = b + i * 4;
        int value = p.luminanceMask ? static_cast<int>((0.2126f * q[0] + 0.7152f * q[1] + 0.0722f * q[2]) * (q[3] / 255.f) + 0.5f) : q[3];
        a[i * 4 + 3] = static_cast<uint8_t>((a[i * 4 + 3] * value + 127) / 255);
      }
    } else {
      o.mask = std::move(scaled);
      o.maskIsLuminance = p.luminanceMask;
    }
  }

  // Filter Effects 2 §3: the backdrop image shows through the element's opacity. A backdrop layer has no content for
  // LayerOptions::opacity to act on; a uniform mask weighs the filtered backdrop instead.
  void applyBackdropOpacity(const LayerParams& p, gfx::LayerOptions& o) {
    if (p.backdropFilters.empty() || p.opacity >= 1 || o.mask || o.bounds.isEmpty()) return;
    if (static_cast<int64_t>(o.bounds.width) * o.bounds.height > kMaxMaskPixels) return;
    auto uniform = makeRef<gfx::Bitmap>(o.bounds.width, o.bounds.height);
    uint8_t alpha = static_cast<uint8_t>(std::clamp(p.opacity, 0.f, 1.f) * 255.f + 0.5f);
    uint8_t* d = uniform->data();
    for (size_t i = 0, n = static_cast<size_t>(o.bounds.width) * o.bounds.height; i < n; ++i) {
      d[i * 4] = d[i * 4 + 1] = d[i * 4 + 2] = 255;
      d[i * 4 + 3] = alpha;
    }
    o.mask = std::move(uniform);
  }

  // The surface gfx allocates for a layer (ExtCanvas::beginLayer): nothing for a layer that does nothing, otherwise its bounds
  // limited to what can reach the clip, unless a transform can bring any part of them into view.
  int64_t surfacePixels(const gfx::LayerOptions& o, const gfx::IntRect& bounds, bool hasMask) const {
    const bool warped = o.transform && !o.transform->isIdentity();
    const bool normal = o.blend == gfx::BlendMode::Normal || o.blend == gfx::BlendMode::SourceOver;
    if (!o.isolate && o.opacity >= 1 && normal && o.filters.empty() && o.backdropFilters.empty() && !o.clipPath && !hasMask && !warped) return 0;
    if (bounds.isEmpty()) return static_cast<int64_t>(canvas_.width()) * canvas_.height();
    if (warped) return pixelsOf(bounds);
    const int outset = static_cast<int>(std::ceil(filterChainOutset(o.filters))) + 2;
    return pixelsOf(bounds.intersection(deviceClip().inflated(outset, outset)));
  }

  // A clip item that needs a coverage mask holds 1 byte per px of the clip's device bounds until its save is restored
  // (ExtCanvas::clipPath), and only the last mask of a save lives on: a save's charge is the largest of its clips. False: the
  // budget has no room, and the clip is skipped (the same hostile pages as runWithoutSurface, which has to keep going).
  bool clipFits(const gfx::Rect& bounds, bool isRect) {
    gfx::IntRect clip = canvas_.clipBounds();
    gfx::Rect device = canvas_.transform().mapRect(bounds);
    if (isRect && canvas_.transform().preservesAxisAlignment() && device.x <= clip.x && device.y <= clip.y && device.right() >= clip.right() && device.bottom() >= clip.bottom())
      return true;   // redundant, ExtCanvas::clipRect drops it
    const int64_t cost = pixelsOf(gfx::enclosingIntRect(device).intersection(clip)) / 4 + 1;
    int64_t& held = saveFrames_.back();
    if (cost <= held) return true;
    if (!budget_.reserve(cost - held)) return false;
    held = cost;
    return true;
  }
  void saveFrame() {
    canvas_.save();
    saveFrames_.push_back(0);
  }
  void restoreFrame() {
    canvas_.restore();
    budget_.release(saveFrames_.back());
    saveFrames_.pop_back();
  }

  // A group past the surface budget draws straight onto the surface below it. Deviation, for pages that nest more full-screen
  // groups than any design needs (a nest of them would otherwise take memory without limit): its blend, filters, masks and
  // reflection are gone, its opacity falls on each item instead of the whole group, a plane keeps the 2D part of its matrix,
  // and a clip path still clips when the budget has room for its coverage mask.
  void runWithoutSurface(const DisplayList& list, const std::vector<uint32_t>& ends, size_t index, size_t end, int depth, const LayerParams& p) {
    saveFrame();
    if (p.transform3d) canvas_.concatTransform(p.transform3d->toAffine());
    if (p.opacity < 1) canvas_.setGlobalAlpha(canvas_.globalAlpha() * std::clamp(p.opacity, 0.f, 1.f));
    if (p.clipPath && clipFits(p.clipPath->bounds(), false)) canvas_.clipPath(*p.clipPath, p.clipRule);
    runRange(list, ends, index + 1, end, depth);
    restoreFrame();
  }

  // One effect group: the canvas layer, its masks, and with a reflection the mirrored copy under the normal one. Returns
  // the index of the group's EndLayer.
  size_t runLayer(const DisplayList& list, const std::vector<uint32_t>& ends, size_t index, int depth) {
    const LayerParams& p = std::get<BeginLayerItem>(list.items()[index]).params;
    const size_t end = ends[index];
    if (p.transform3d && !p.transform3d->isInvertible()) return end;   // a singular plane has no area on screen
    // A group at opacity 0 leaves every pixel as it was: its content composites at alpha 0, and a backdrop filter shows through
    // the element's opacity (Filter Effects 2 §3, applyBackdropOpacity). Its content and filters are not worth running (a page
    // can keep a full-screen backdrop blur at opacity 0 until it is needed).
    if (!(p.opacity > 0)) return end;
    if (!p.bounds.isEmpty() && p.backdropFilters.empty()) {
      gfx::Rect reach = p.bounds;
      if (p.reflection) reach = reach.unionRect(p.reflection->mirror().mapRect(reach));
      if (p.transform3d) reach = p.transform3d->mapRect(reach);
      if (outsideClip(reach)) return end;
    }
    const gfx::AffineTransform base = deviceTransform();
    gfx::LayerOptions o = toLayerOptions(p, base);
    limitPlaneBounds(o);
    limitGroupBounds(o, p);
    const bool reflect = p.reflection && reflectionDepth_ < kMaxReflectionDepth;
    gfx::LayerOptions copy;
    gfx::IntRect merged = o.bounds;   // the group's surface with the mirrored copy in it
    if (reflect) {
      gfx::Transform toDevice = gfx::Transform::fromAffine(base);
      std::optional<gfx::Transform> fromDevice = toDevice.inverse();
      gfx::Transform mirror = toDevice * gfx::Transform::fromAffine(p.reflection->mirror()) * fromDevice.value_or(gfx::Transform());
      // What the mirror brings into view of the group (it is its own inverse); nothing more is worth a surface.
      gfx::IntRect clip = deviceClip();
      gfx::Rect seen = mirror.mapRect(gfx::Rect(static_cast<float>(clip.x), static_cast<float>(clip.y), static_cast<float>(clip.width), static_cast<float>(clip.height)));
      copy.bounds = o.bounds.intersection(gfx::enclosingIntRect(seen).inflated(2, 2));
      if (copy.bounds.isEmpty()) copy.bounds = gfx::IntRect(o.bounds.x, o.bounds.y, 1, 1);
      copy.transform = mirror;
      copy.isolate = true;
      merged = o.bounds.unionRect(gfx::enclosingIntRect(mirror.mapRect(gfx::Rect(static_cast<float>(o.bounds.x), static_cast<float>(o.bounds.y),
                                                                                 static_cast<float>(o.bounds.width), static_cast<float>(o.bounds.height)))));
    }
    // All of it stays alive while the group's contents run, so nested groups add up.
    const bool groupMask = !p.maskLayers.empty() || (p.mask && !p.mask->isEmpty()) || (!p.backdropFilters.empty() && p.opacity < 1);
    int64_t cost = surfacePixels(o, reflect ? merged : o.bounds, groupMask);
    if (groupMask && pixelsOf(o.bounds) <= kMaxMaskPixels) cost += pixelsOf(o.bounds);
    if (reflect) cost += pixelsOf(copy.bounds) * (p.reflection->maskList ? 2 : 1);
    if (!budget_.reserve(cost)) {
      runWithoutSurface(list, ends, index, end, depth, p);
      return end;
    }
    if (!p.maskLayers.empty()) {
      o.mask = renderMask(p.maskLayers, o.bounds, base, depth);
      o.maskIsLuminance = false;
    }
    applyRasterMask(p, o, base);
    applyBackdropOpacity(p, o);
    if (reflect) {
      if (p.reflection->maskList) {
        std::vector<MaskLayerPaint> layers(1);
        layers[0].list = p.reflection->maskList;
        copy.mask = renderMask(layers, copy.bounds, base, depth);
      }
      // The group's own mask covers the bounds it was rendered for, so a masked group keeps them: Blink too masks the merged
      // result, and what the mask does not cover is gone.
      if (!o.mask) o.bounds = merged;
    }
    beginCanvasLayer(o);
    if (reflect) {
      ++reflectionDepth_;
      beginCanvasLayer(copy);
      runRange(list, ends, index + 1, end, depth);
      endCanvasLayer();
    }
    runRange(list, ends, index + 1, end, depth);
    if (reflect) --reflectionDepth_;
    endCanvasLayer();
    budget_.release(cost);
    return end;
  }

  void runRange(const DisplayList& list, const std::vector<uint32_t>& ends, size_t begin, size_t end, int depth) {
    const auto& items = list.items();
    saveFrames_.push_back(0);   // for clips outside any save of this range
    const size_t base = saveFrames_.size();
    for (size_t index = begin; index < end && index < items.size(); ++index) {
      if (typeOf(items[index]) == DisplayItemType::BeginLayer) {
        index = runLayer(list, ends, index, depth);
        continue;
      }
      std::visit([&](const auto& i) {
        using T = std::decay_t<decltype(i)>;
        if constexpr (std::is_same_v<T, SaveItem>) {
          saveFrame();
        } else if constexpr (std::is_same_v<T, RestoreItem>) {
          if (saveFrames_.size() > base) restoreFrame();
        } else if constexpr (std::is_same_v<T, TransformItem>) {
          canvas_.concatTransform(i.transform);
        } else if constexpr (std::is_same_v<T, ClipRectItem>) {
          if (clipFits(i.rect, true)) canvas_.clipRect(i.rect);
        } else if constexpr (std::is_same_v<T, ClipRoundedRectItem>) {
          if (clipFits(i.rect.rect, !i.rect.isRounded())) canvas_.clipRoundedRect(i.rect);
        } else if constexpr (std::is_same_v<T, ClipPathItem>) {
          if (clipFits(i.path.bounds(), false)) canvas_.clipPath(i.path, i.rule);
        } else if constexpr (std::is_same_v<T, ClipOutRoundedRectItem>) {
          if (clipFits(infiniteRect(), false)) canvas_.clipOutRoundedRect(i.rect);
        } else if constexpr (std::is_same_v<T, BeginLayerItem> || std::is_same_v<T, EndLayerItem>) {
          // Handled by runLayer; a stray EndLayer is ignored.
        } else {
          std::optional<gfx::Rect> bounds = drawItemBounds(items[index]);
          if (bounds && outsideClip(*bounds)) return;
          draw(i, depth);
        }
      }, items[index]);
    }
    while (saveFrames_.size() > base) restoreFrame();
    budget_.release(saveFrames_.back());
    saveFrames_.pop_back();
  }

  void draw(const FillRectItem& i, int) { canvas_.fillRect(i.rect, i.paint); }
  void draw(const FillRoundedRectItem& i, int) { canvas_.fillRoundedRect(i.rect, i.paint); }
  void draw(const FillPathItem& i, int) { canvas_.fillPath(i.path, i.paint, i.rule); }
  void draw(const StrokePathItem& i, int) { canvas_.strokePath(i.path, i.paint, i.stroke); }
  void draw(const DrawBorderItem& i, int) { drawBorder(canvas_, i); }
  void draw(const DrawImageTiledItem& i, int) { drawTiled(canvas_, i); }
  void draw(const DrawGlyphsItem& i, int) { rasterizeGlyphs(canvas_, i, dsf_, contrast_); }
  void draw(const DrawPathShadowItem& i, int) { canvas_.drawPathShadow(i.path, i.shadow); }
  void draw(const DrawCaretItem& i, int) { canvas_.fillRect(i.rect, i.color); }
  void draw(const DrawCanvasBitmapItem& i, int) {
    gfx::Rect src(0, 0, static_cast<float>(i.bitmap->width()), static_cast<float>(i.bitmap->height()));
    canvas_.drawBitmap(*i.bitmap, i.dest, src, i.sampling);
  }
  void draw(const DrawBoxShadowItem& i, int) {
    canvas_.save();
    if (!i.clipOut.rect.isEmpty()) canvas_.clipOutRoundedRect(i.clipOut);
    gfx::Shadow s = i.shadow;
    s.inset = i.inset;
    canvas_.drawBoxShadow(i.box, s);
    canvas_.restore();
  }
  void draw(const DrawChildFrameItem& i, int depth) {
    if (depth > kMaxFrameDepth || !i.list) return;   // a frame tree deeper than this is not painted
    canvas_.save();
    if (!i.clip.isEmpty()) canvas_.clipRect(i.clip);
    canvas_.concatTransform(gfx::AffineTransform::translation(i.offset.x, i.offset.y));
    run(*i.list, depth + 1);
    canvas_.restore();
  }
  void draw(const DrawFocusRingItem& i, int) {
    gfx::StrokeStyle stroke;
    stroke.width = i.width;
    for (const gfx::RoundedRect& ring : i.rings) canvas_.strokePath(ring.toPath(), gfx::Paint::solid(i.color), stroke);
  }
  void draw(const DrawImageItem& i, int) {
    if (i.opacity <= 0) return;
    gfx::Rect src = i.src.isEmpty() ? imageSourceRect(*i.image, i.dest) : i.src;
    if (i.opacity >= 1) {
      i.image->drawSampled(canvas_, i.dest, src, i.sampling, i.animationTime);
      return;
    }
    canvas_.save();
    canvas_.setGlobalAlpha(canvas_.globalAlpha() * i.opacity);
    i.image->drawSampled(canvas_, i.dest, src, i.sampling, i.animationTime);
    canvas_.restore();
  }

  gfx::ExtCanvas& canvas_;
  float dsf_;
  bool contrast_;
  SurfaceBudget& budget_;
  gfx::DoublePoint surfaceShift_{0, 0};
  std::vector<gfx::DoublePoint> shiftStack_;
  std::vector<int64_t> saveFrames_;   // the device px each open save holds in clip masks (clipFits)
  int reflectionDepth_ = 0;
};

}  // namespace

gfx::LayerOptions toLayerOptions(const LayerParams& p, const gfx::AffineTransform& cssToDevice) {
  gfx::LayerOptions o;
  float scale = static_cast<float>((cssToDevice.xScale() + cssToDevice.yScale()) / 2);
  o.opacity = std::clamp(p.opacity, 0.0f, 1.0f);
  o.blend = p.blend == gfx::BlendMode::SourceOver ? gfx::BlendMode::Normal : p.blend;
  o.isolate = p.isolate;
  o.filters = scaledFilters(p.filters, scale, false);
  o.backdropFilters = scaledFilters(p.backdropFilters, scale, true);
  if (p.clipPath) {
    o.clipPath = p.clipPath->transformed(cssToDevice);
    o.clipRule = p.clipRule;
  }
  if (p.transform3d) {
    // The layer content is rendered in device space; conjugate the CSS-space matrix into device space.
    gfx::Transform toDevice = gfx::Transform::fromAffine(cssToDevice);
    std::optional<gfx::Transform> fromDevice = toDevice.inverse();
    if (fromDevice) o.transform = toDevice * *p.transform3d * *fromDevice;
  }
  if (!p.bounds.isEmpty()) o.bounds = gfx::enclosingIntRect(cssToDevice.mapRect(p.bounds));
  if (!p.bounds.isEmpty() && o.bounds.isEmpty()) o.bounds = gfx::IntRect(0, 0, 1, 1);
  return o;
}

void rasterize(const DisplayList& list, gfx::ExtCanvas& canvas, const RasterOptions& options) {
  float dsf = options.deviceScaleFactor > 0 && std::isfinite(options.deviceScaleFactor) ? options.deviceScaleFactor : 1;
  canvas.setExactCoverage(options.exactCoverage);
  canvas.setTranslationInvariant(options.translationInvariant);
  canvas.save();
  gfx::IntRect area = options.damage.isEmpty() ? gfx::IntRect(0, 0, canvas.width(), canvas.height()) : options.damage;
  gfx::Rect areaF(static_cast<float>(area.x), static_cast<float>(area.y), static_cast<float>(area.width),
                  static_cast<float>(area.height));
  if (!options.damage.isEmpty()) canvas.clipRect(areaF);
  if (!options.baseBackground.isTransparent()) canvas.fillRect(areaF, options.baseBackground);
  if (options.origin.x || options.origin.y) canvas.concatTransform(gfx::AffineTransform::translation(-options.origin.x, -options.origin.y));
  canvas.concatTransform(gfx::AffineTransform::scaling(dsf, dsf));
  SurfaceBudget budget;
  budget.limit = options.surfaceBudget > 0 ? options.surfaceBudget : surfacePixelBudget(canvas.width(), canvas.height());
  Interpreter(canvas, dsf, options.textContrastBoost, budget).run(list, 0);
  if (options.peakSurfacePixels) *options.peakSurfacePixels = budget.peak;
  canvas.restore();
}

int64_t surfacePixelBudget(int canvasWidth, int canvasHeight) {
  return std::max<int64_t>(16 * static_cast<int64_t>(std::max(canvasWidth, 0)) * std::max(canvasHeight, 0), int64_t{64} << 20);
}

}  // namespace web::paint
