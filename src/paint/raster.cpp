// Display list interpreter (docs/design/paint.md §5): a stack machine over ExtCanvas. Every cpp_canvas access goes
// through ExtCanvas (ARCHITECTURE.md §10 raster backend rules).
#include "paint/raster.h"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace web::paint {

namespace {

gfx::FilterChain scaledFilters(const gfx::FilterChain& chain, float scale, bool backdrop) {
  gfx::FilterChain out = chain;
  for (gfx::FilterOp& op : out) {
    if (op.kind == gfx::FilterOp::Kind::Blur) {
      op.amount *= scale;   // Filter Effects 1 §9: blur(L) has standard deviation L (CSS px)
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

// CSS Backgrounds 3 §4: each side is painted in the trapezoid between the outer and inner corners (diagonal joins
// where adjacent colors differ). Wave 0 paints every present style as solid; paint-box-decorations implements the
// dash/dot geometry, double, groove/ridge/inset/outset and radius-aware joins.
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
  gfx::IntrinsicSize s = image.intrinsicSize();
  if (s.width && s.height) return {0, 0, *s.width, *s.height};
  return {0, 0, fallback.width, fallback.height};
}

// CSS Backgrounds 3 §3.9: tiles start at `tile` and repeat with `spacing` in both directions across `area`.
void drawTiled(gfx::ExtCanvas& canvas, const DrawImageTiledItem& t) {
  if (t.tile.width <= 0 || t.tile.height <= 0 || t.area.isEmpty()) return;
  float stepX = t.tile.width + t.spacing.width, stepY = t.tile.height + t.spacing.height;
  float startX = t.tile.x - std::ceil((t.tile.x - t.area.x) / stepX) * stepX;
  float startY = t.tile.y - std::ceil((t.tile.y - t.area.y) / stepY) * stepY;
  constexpr int kMaxTiles = 1 << 16;   // untrusted sizes never stall raster
  if ((t.area.width / stepX + 2) * (t.area.height / stepY + 2) > kMaxTiles) return;
  gfx::Rect src = imageSourceRect(*t.image, t.tile);
  canvas.save();
  canvas.clipRect(t.area);
  for (float y = startY; y < t.area.bottom(); y += stepY)
    for (float x = startX; x < t.area.right(); x += stepX)
      t.image->drawSampled(canvas, gfx::Rect(x, y, t.tile.width, t.tile.height), src, t.sampling, 0);
  canvas.restore();
}

class Interpreter {
 public:
  explicit Interpreter(gfx::ExtCanvas& canvas) : canvas_(canvas) {}

  void run(const DisplayList& list, int depth) {
    int saves = 0, layers = 0;
    for (const DisplayItem& item : list.items()) {
      std::visit([&](const auto& i) {
        using T = std::decay_t<decltype(i)>;
        if constexpr (std::is_same_v<T, SaveItem>) {
          canvas_.save();
          ++saves;
        } else if constexpr (std::is_same_v<T, RestoreItem>) {
          if (saves > 0) { canvas_.restore(); --saves; }
        } else if constexpr (std::is_same_v<T, TransformItem>) {
          canvas_.concatTransform(i.transform);
        } else if constexpr (std::is_same_v<T, ClipRectItem>) {
          canvas_.clipRect(i.rect);
        } else if constexpr (std::is_same_v<T, ClipRoundedRectItem>) {
          canvas_.clipRoundedRect(i.rect);
        } else if constexpr (std::is_same_v<T, ClipPathItem>) {
          canvas_.clipPath(i.path, i.rule);
        } else if constexpr (std::is_same_v<T, ClipOutRoundedRectItem>) {
          canvas_.clipOutRoundedRect(i.rect);
        } else if constexpr (std::is_same_v<T, BeginLayerItem>) {
          canvas_.beginLayer(toLayerOptions(i.params, canvas_.transform()));
          ++layers;
        } else if constexpr (std::is_same_v<T, EndLayerItem>) {
          if (layers > 0) { canvas_.endLayer(); --layers; }
        } else if constexpr (std::is_same_v<T, FillRectItem>) {
          canvas_.fillRect(i.rect, i.paint);
        } else if constexpr (std::is_same_v<T, FillRoundedRectItem>) {
          canvas_.fillRoundedRect(i.rect, i.paint);
        } else if constexpr (std::is_same_v<T, FillPathItem>) {
          canvas_.fillPath(i.path, i.paint, i.rule);
        } else if constexpr (std::is_same_v<T, StrokePathItem>) {
          canvas_.strokePath(i.path, i.paint, i.stroke);
        } else if constexpr (std::is_same_v<T, DrawBorderItem>) {
          drawBorder(canvas_, i);
        } else if constexpr (std::is_same_v<T, DrawImageItem>) {
          drawImage(i);
        } else if constexpr (std::is_same_v<T, DrawImageTiledItem>) {
          drawTiled(canvas_, i);
        } else if constexpr (std::is_same_v<T, DrawGlyphsItem>) {
          if (i.invisible) return;
          if (i.stroke) canvas_.strokeGlyphs(i.glyphs, i.paint, *i.stroke);
          else canvas_.drawGlyphs(i.glyphs, i.paint);
        } else if constexpr (std::is_same_v<T, DrawBoxShadowItem>) {
          canvas_.save();
          if (!i.clipOut.rect.isEmpty()) canvas_.clipOutRoundedRect(i.clipOut);
          gfx::Shadow s = i.shadow;
          s.inset = i.inset;
          canvas_.drawBoxShadow(i.box, s);
          canvas_.restore();
        } else if constexpr (std::is_same_v<T, DrawPathShadowItem>) {
          canvas_.drawPathShadow(i.path, i.shadow);
        } else if constexpr (std::is_same_v<T, DrawChildFrameItem>) {
          if (depth > 32 || !i.list) return;   // a frame tree deeper than this is not painted
          canvas_.save();
          if (!i.clip.isEmpty()) canvas_.clipRect(i.clip);
          canvas_.concatTransform(gfx::AffineTransform::translation(i.offset.x, i.offset.y));
          run(*i.list, depth + 1);
          canvas_.restore();
        } else if constexpr (std::is_same_v<T, DrawCanvasBitmapItem>) {
          gfx::Rect src(0, 0, static_cast<float>(i.bitmap->width()), static_cast<float>(i.bitmap->height()));
          canvas_.drawBitmap(*i.bitmap, i.dest, src, i.sampling);
        } else if constexpr (std::is_same_v<T, DrawCaretItem>) {
          canvas_.fillRect(i.rect, i.color);
        } else if constexpr (std::is_same_v<T, DrawFocusRingItem>) {
          gfx::StrokeStyle stroke;
          stroke.width = i.width;
          for (const gfx::RoundedRect& ring : i.rings) canvas_.strokePath(ring.toPath(), gfx::Paint::solid(i.color), stroke);
        }
      }, item);
    }
    while (layers-- > 0) canvas_.endLayer();
    while (saves-- > 0) canvas_.restore();
  }

 private:
  void drawImage(const DrawImageItem& i) {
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
  if (p.clipPath) o.clipPath = p.clipPath->transformed(cssToDevice);
  if (p.mask) {
    o.mask = p.mask->clone();
    o.maskIsLuminance = p.luminanceMask;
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
  canvas.save();
  gfx::IntRect area = options.damage.isEmpty() ? gfx::IntRect(0, 0, canvas.width(), canvas.height()) : options.damage;
  gfx::Rect areaF(static_cast<float>(area.x), static_cast<float>(area.y), static_cast<float>(area.width),
                  static_cast<float>(area.height));
  if (!options.damage.isEmpty()) canvas.clipRect(areaF);
  if (!options.baseBackground.isTransparent()) canvas.fillRect(areaF, options.baseBackground);
  canvas.concatTransform(gfx::AffineTransform::scaling(dsf, dsf));
  Interpreter(canvas).run(list, 0);
  canvas.restore();
}

}  // namespace web::paint
