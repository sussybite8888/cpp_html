#include "paint/box/background_painter.h"

#include <algorithm>
#include <cmath>

#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/property_trees.h"

namespace web::paint::box {

namespace {

using style::FillBox;
using style::FillRepeat;

constexpr size_t kMaxTextClipGlyphs = 20000;   // background-clip: text over a huge document stays bounded
constexpr int kMaxTextClipDepth = 64;

std::optional<float> specifiedSize(const style::Length& l, float base) {
  if (!l.isSpecified()) return std::nullopt;
  float v = l.resolveFloat(base);
  if (!std::isfinite(v)) return std::nullopt;
  return std::max(0.0f, v);
}

bool allShapesRound(const gfx::RoundedRect& r) {
  for (float k : r.cornerShape)
    if (k != 1) return false;
  return true;
}

void clipRoundedOrPath(DisplayListBuilder& b, const gfx::RoundedRect& r) {
  if (!r.isRounded()) b.clipRect(r.rect);
  else if (allShapesRound(r)) b.clipRoundedRect(r);
  else b.clipPath(r.toPath(), gfx::FillRule::NonZero);
}

// The clip of one layer: rect, rounded rect, border ring or text.
struct LayerClip {
  gfx::RoundedRect shape;     // the box edge for border, padding and content
  std::optional<gfx::Path> path;
  gfx::FillRule rule = gfx::FillRule::NonZero;
  gfx::Rect bounds;
  bool empty() const { return bounds.isEmpty(); }
};

gfx::Rect pathBoundsOrEmpty(const gfx::Path& p) { return p.isEmpty() ? gfx::Rect() : p.bounds(); }

LayerClip layerClip(PaintContext& ctx, const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, const BoxGeometry& g,
                    FillBox box, const BackgroundOptions& options) {
  LayerClip c;
  if (options.paintingArea) {
    c.shape.rect = *options.paintingArea;
    c.bounds = c.shape.rect;
    return c;
  }
  switch (box) {
    case FillBox::Padding: c.shape = g.paddingBox; break;
    case FillBox::Content: c.shape = g.contentBox; break;
    case FillBox::Text:
      c.path = textClipPath(f, offset);
      c.bounds = pathBoundsOrEmpty(*c.path);
      return c;
    case FillBox::BorderArea: {
      // Backgrounds 4: the border area, the ring between the border edge and the padding edge.
      gfx::Path ring = g.outer.toPath();
      if (!g.paddingBox.rect.isEmpty()) ring.addPath(g.paddingBox.toPath());
      c.path = std::move(ring);
      c.rule = gfx::FillRule::EvenOdd;
      c.bounds = g.outer.rect;
      return c;
    }
    case FillBox::Border: default: c.shape = g.outer; break;
  }
  (void)ctx;
  c.bounds = c.shape.rect;
  return c;
}

void applyClip(DisplayListBuilder& b, const LayerClip& c) {
  if (c.path) b.clipPath(*c.path, c.rule);
  else clipRoundedOrPath(b, c.shape);
}

// The background positioning area of a layer (CSS Backgrounds 3 §2.6 background-origin, §2.10 attachment).
gfx::Rect positioningAreaFor(PaintContext& ctx, const layout::PhysicalBoxFragment& f, const BoxGeometry& g,
                             const style::ComputedStyle& s, const style::FillLayer& layer, const BackgroundOptions& options) {
  if (options.positioningArea) return *options.positioningArea;
  if (layer.attachment == style::FillAttachment::Fixed) {   // §2.10: the viewport
    if (ctx.compositing()) ctx.noteScrollDependentPaint();
    return viewportInLocalSpace(ctx);
  }
  if (layer.attachment == style::FillAttachment::Local) {
    // Local backgrounds scroll with the content of a scroll container: the origin box is the scrollable overflow area.
    const layout::LayoutObject* o = f.layoutObject();
    const layout::ScrollableArea* area = o && o->isBox() ? static_cast<const layout::LayoutBox*>(o)->scrollableArea() : nullptr;
    if (area) {
      gfx::Point so = area->scrollOffset();
      layout::PhysicalRect ov = area->scrollableOverflowRect();
      const gfx::Rect& pad = g.paddingBox.rect;
      gfx::Rect r(pad.x + ov.x().toFloat() - so.x, pad.y + ov.y().toFloat() - so.y, std::max(pad.width, ov.width().toFloat()),
                  std::max(pad.height, ov.height().toFloat()));
      if (layer.origin == FillBox::Content) r.inset(g.padding.left, g.padding.top, g.padding.right, g.padding.bottom);
      else if (layer.origin == FillBox::Border)
        r = gfx::Rect::fromEdges(r.x - g.border.left, r.y - g.border.top, r.right() + g.border.right, r.bottom() + g.border.bottom);
      return r;
    }
  }
  // Under box-decoration-break: slice the fragments are parts of one box, so the origin box is the unsliced one with its
  // full borders (CSS Break 3 §5.3.1).
  gfx::BoxEdges border = g.sliced ? gfx::BoxEdges(s.borderTopWidth(), s.borderRightWidth(), s.borderBottomWidth(), s.borderLeftWidth()) : g.border;
  gfx::Rect r = g.positioningBox;
  if (layer.origin == FillBox::Border) return r;
  r.inset(border.left, border.top, border.right, border.bottom);
  if (layer.origin == FillBox::Content) r.inset(g.padding.left, g.padding.top, g.padding.right, g.padding.bottom);
  if (r.width < 0) r.width = 0;
  if (r.height < 0) r.height = 0;
  return r;
}

// Draws the tiles of one layer inside the (already applied) clip.
void emitLayerImage(PaintContext& ctx, const style::FillLayer& layer, const style::ComputedStyle& s, const TileGeometry& t,
                    const gfx::Rect& area) {
  DisplayListBuilder& b = ctx.builder();
  gfx::Size tileSize = t.tile.size();
  RefPtr<const gfx::Image> image = layer.image->imageForSize(tileSize, s);
  if (!image) return;
  style::ImageRenderingMode mode = style::imageRenderingMode(s);
  gfx::ImageSampling sampling = (mode == style::ImageRenderingMode::Pixelated || mode == style::ImageRenderingMode::CrispEdges)
                                    ? gfx::ImageSampling::Nearest : gfx::ImageSampling::HighQuality;
  if (!t.repeatX && !t.repeatY) {
    if (!t.tile.intersects(area)) return;
    DrawImageItem item;
    item.image = image;
    item.dest = t.tile;
    item.sampling = sampling;
    item.animationTime = ctx.options().animationTime;
    b.drawImage(std::move(item));
    return;
  }
  // An axis that does not repeat only paints the single tile's extent on that axis.
  gfx::Rect region = area;
  if (!t.repeatX) region = gfx::Rect::fromEdges(std::max(region.x, t.tile.x), region.y, std::min(region.right(), t.tile.right()), region.bottom());
  if (!t.repeatY) region = gfx::Rect::fromEdges(region.x, std::max(region.y, t.tile.y), region.right(), std::min(region.bottom(), t.tile.bottom()));
  if (region.width <= 0 || region.height <= 0) return;
  DrawImageTiledItem item;
  item.image = image;
  item.tile = t.tile;
  item.area = region;
  item.spacing = t.spacing;
  item.sampling = sampling;
  b.drawImageTiled(std::move(item));
}

bool layerPaintsImage(const style::FillLayer& l) {
  return l.image && !l.image->errorOccurred() && l.image->isLoaded();
}

}  // namespace

TileGeometry computeTileGeometry(const style::FillLayer& l, const gfx::IntrinsicSize& in, const gfx::Rect& area) {
  TileGeometry out;
  float aw = area.width, ah = area.height;
  if (!(aw > 0) || !(ah > 0) || !std::isfinite(aw) || !std::isfinite(ah)) {
    out.empty = true;
    return out;
  }
  std::optional<float> iw = in.width, ih = in.height, ratio = in.aspectRatio;
  if (iw && !(*iw > 0)) iw.reset();
  if (ih && !(*ih > 0)) ih.reset();
  if (!ratio && iw && ih) ratio = *iw / *ih;
  if (ratio && !(*ratio > 0 && std::isfinite(*ratio))) ratio.reset();
  float w = aw, h = ah;
  // Largest (contain) or smallest (cover) size with the ratio that fits (covers) the positioning area.
  auto fit = [&](bool cover) {
    bool areaWider = aw / ah > *ratio;
    if (areaWider != cover) { h = ah; w = h * *ratio; } else { w = aw; h = w / *ratio; }
  };
  bool autoHeight = false, autoWidth = false;
  switch (l.size.type) {
    case style::FillSize::Type::Contain:
    case style::FillSize::Type::Cover:
      // CSS Images 3 §5.3: without a ratio the default object size (the positioning area) is used.
      if (ratio) fit(l.size.type == style::FillSize::Type::Cover);
      break;
    case style::FillSize::Type::Size: {
      std::optional<float> sw = specifiedSize(l.size.width, aw), sh = specifiedSize(l.size.height, ah);
      autoWidth = !sw;
      autoHeight = !sh;
      if (sw && sh) { w = *sw; h = *sh; }
      else if (sw) { w = *sw; h = ratio ? w / *ratio : (ih ? *ih : ah); }
      else if (sh) { h = *sh; w = ratio ? h * *ratio : (iw ? *iw : aw); }
      else if (iw && ih) { w = *iw; h = *ih; }
      else if (ratio) {
        if (iw) { w = *iw; h = w / *ratio; }
        else if (ih) { h = *ih; w = h * *ratio; }
        else fit(false);
      } else {
        w = iw ? *iw : aw;
        h = ih ? *ih : ah;
      }
      break;
    }
  }
  if (!std::isfinite(w) || !std::isfinite(h) || w <= 0 || h <= 0) {
    out.empty = true;
    return out;
  }
  // background-repeat: round (§3.5 + §3.6): the tile count is the nearest whole number and the tile stretches to fit;
  // an `auto` dimension of background-size then keeps the image's ratio.
  float originalW = w, originalH = h;
  bool roundX = l.repeat.x == FillRepeat::Round, roundY = l.repeat.y == FillRepeat::Round;
  if (roundX) w = aw / std::max(1.0f, std::round(aw / originalW));
  if (roundY) h = ah / std::max(1.0f, std::round(ah / originalH));
  if (roundX && !roundY && autoHeight) h = originalH * (w / originalW);
  if (roundY && !roundX && autoWidth) w = originalW * (h / originalH);
  if (w <= 0 || h <= 0) {
    out.empty = true;
    return out;
  }
  auto place = [&](FillRepeat mode, const style::Length& pos, float tile, float areaLen, float& origin, float& spacing, bool& repeat) {
    spacing = 0;
    repeat = mode != FillRepeat::NoRepeat;
    if (mode == FillRepeat::Space) {
      // §3.6: as many whole tiles as fit, spread so the first and last touch the edges; with fewer than two the
      // layer behaves as no-repeat on this axis.
      float n = std::floor(areaLen / tile);
      if (n >= 2) {
        spacing = (areaLen - n * tile) / (n - 1);
        origin = 0;
        return;
      }
      repeat = false;
    }
    float p = pos.isSpecified() ? pos.resolveFloat(areaLen - tile) : 0.0f;
    origin = std::isfinite(p) ? p : 0.0f;
  };
  float ox = 0, oy = 0, sx = 0, sy = 0;
  place(l.repeat.x, l.positionX, w, aw, ox, sx, out.repeatX);
  place(l.repeat.y, l.positionY, h, ah, oy, sy, out.repeatY);
  out.tile = gfx::Rect(area.x + ox, area.y + oy, w, h);
  out.spacing = gfx::Size(sx, sy);
  return out;
}

gfx::Rect canvasAreaInLocalSpace(const PaintContext& ctx) {
  if (!ctx.compositing()) return viewportInLocalSpace(ctx);
  std::optional<gfx::Transform> inverse = ctx.trees().transformToAncestor(ctx.state().transform, 0).inverse();
  return inverse ? inverse->mapRect(ctx.options().canvasRect) : ctx.options().canvasRect;
}

gfx::Rect viewportInLocalSpace(const PaintContext& ctx) {
  gfx::Rect viewport(0, 0, ctx.view().viewportSize().width.toFloat(), ctx.view().viewportSize().height.toFloat());
  std::optional<gfx::Transform> inverse = ctx.trees().transformToAncestor(ctx.state().transform, 0).inverse();
  return inverse ? inverse->mapRect(viewport) : viewport;
}

namespace {

void collectText(const layout::PhysicalFragment& frag, layout::PhysicalOffset offset, gfx::Path& path, size_t& glyphs, int depth) {
  if (depth > kMaxTextClipDepth || glyphs > kMaxTextClipGlyphs) return;
  if (frag.isText()) {
    const auto& t = static_cast<const layout::PhysicalTextFragment&>(frag);
    const layout::ShapeResultView& view = t.shape();
    if (view.isEmpty() || !view.result->font) return;
    const fonts::ShapeResult& result = *view.result;
    float baseline = std::round(offset.top.toFloat() + t.metrics().ascent.toFloat());
    float x = offset.left.toFloat();
    uint32_t end = std::min<uint32_t>(view.endGlyph, static_cast<uint32_t>(result.glyphs.size()));
    for (uint32_t i = view.startGlyph; i < end && glyphs <= kMaxTextClipGlyphs; ++i, ++glyphs) {
      const fonts::ShapedGlyph& g = result.glyphs[i];
      path.addPath(result.font->glyphPath(g.glyph), gfx::AffineTransform::translation(x + g.offset.x, baseline + g.offset.y));
      x += g.advance;
    }
    return;
  }
  const std::vector<layout::PhysicalFragmentLink>* children = nullptr;
  if (frag.isBox()) children = &static_cast<const layout::PhysicalBoxFragment&>(frag).children();
  else if (frag.isLineBox()) children = &static_cast<const layout::PhysicalLineBoxFragment&>(frag).children();
  if (!children) return;
  for (const layout::PhysicalFragmentLink& link : *children)
    if (link.fragment) collectText(*link.fragment, offset + link.offset, path, glyphs, depth + 1);
}

}  // namespace

gfx::Path textClipPath(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset) {
  gfx::Path path;
  size_t glyphs = 0;
  for (const layout::PhysicalFragmentLink& link : f.children())
    if (link.fragment) collectText(*link.fragment, offset + link.offset, path, glyphs, 0);
  return path;
}

void paintBackground(PaintContext& ctx, const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, const BoxGeometry& g,
                     const style::ComputedStyle& s, gfx::Color currentColor, const BackgroundOptions& options) {
  DisplayListBuilder& b = ctx.builder();
  std::vector<style::FillLayer> layers = style::backgroundLayers(s);
  const gfx::Rect& cull = ctx.cullRectInLocalSpace();
  bool needsGroup = false;
  for (const style::FillLayer& l : layers) needsGroup = needsGroup || (l.blend != gfx::BlendMode::Normal && layerPaintsImage(l));
  gfx::Color bg = options.paintColor ? s.backgroundColor().resolve(currentColor) : gfx::Color::transparent();

  // Compositing 1 §3.1: background-blend-mode blends a layer with the layers below it only, so the box's backgrounds
  // form an isolated group.
  if (needsGroup) {
    LayerParams group;
    group.isolate = true;
    b.beginLayer(group);
  }

  // Background color (§2.11): painted under all layers, clipped by the bottom layer's background-clip.
  if (!bg.isTransparent() && !layers.empty()) {
    LayerClip clip = layerClip(ctx, f, offset, g, layers.back().clip, options);
    if (!clip.empty() && clip.bounds.intersects(cull)) {
      if (clip.path) {
        b.fillPath(*clip.path, clip.rule, gfx::Paint::solid(bg));
      } else if (!clip.shape.isRounded()) {
        b.fillRect(clip.shape.rect, gfx::Paint::solid(bg));
      } else {
        gfx::RoundedRect shape = clip.shape;
        // Blink's background bleed avoidance: with an opaque border under a rounded box the color is pulled in by one
        // pixel so its anti-aliased edge cannot show through the border's own anti-aliased edge.
        bool opaqueBorder = true;
        bool anyBorder = false;
        for (float w : {g.border.top, g.border.right, g.border.bottom, g.border.left}) anyBorder = anyBorder || w > 0;
        for (const gfx::Color& c : {s.borderTopColor().resolve(currentColor), s.borderRightColor().resolve(currentColor),
                                    s.borderBottomColor().resolve(currentColor), s.borderLeftColor().resolve(currentColor)})
          opaqueBorder = opaqueBorder && c.isOpaque();
        if (layers.back().clip == FillBox::Border && anyBorder && opaqueBorder && !options.paintingArea) {
          shape = shape.inset(gfx::BoxEdges(1));
        }
        if (allShapesRound(shape)) b.fillRoundedRect(shape, gfx::Paint::solid(bg));
        else b.fillPath(shape.toPath(), gfx::FillRule::NonZero, gfx::Paint::solid(bg));
      }
    }
  }

  // Image layers, bottom (last) layer first.
  for (size_t i = layers.size(); i-- > 0;) {
    const style::FillLayer& layer = layers[i];
    if (!layerPaintsImage(layer)) continue;
    LayerClip clip = layerClip(ctx, f, offset, g, layer.clip, options);
    if (clip.empty() || !clip.bounds.intersects(cull)) continue;
    gfx::Rect positioning = positioningAreaFor(ctx, f, g, s, layer, options);
    TileGeometry tiles = computeTileGeometry(layer, layer.image->intrinsicSize(s.effectiveZoom()), positioning);
    if (tiles.empty) continue;
    // Chrome snaps a tile that does not repeat on an axis to the pixel grid (edges rounded).
    if (!tiles.repeatX) {
      float l = std::round(tiles.tile.x), r = std::round(tiles.tile.right());
      tiles.tile.x = l;
      tiles.tile.width = std::max(r - l, 1.0f);
    } else {
      tiles.tile.x = std::round(tiles.tile.x);
    }
    if (!tiles.repeatY) {
      float t = std::round(tiles.tile.y), bt = std::round(tiles.tile.bottom());
      tiles.tile.y = t;
      tiles.tile.height = std::max(bt - t, 1.0f);
    } else {
      tiles.tile.y = std::round(tiles.tile.y);
    }
    bool blended = layer.blend != gfx::BlendMode::Normal;
    if (blended) {
      LayerParams lp;
      lp.blend = layer.blend;
      b.beginLayer(lp);
    }
    b.save();
    applyClip(b, clip);
    emitLayerImage(ctx, layer, s, tiles, clip.bounds);
    b.restore();
    if (blended) b.endLayer();
  }
  if (needsGroup) b.endLayer();
}

}  // namespace web::paint::box
