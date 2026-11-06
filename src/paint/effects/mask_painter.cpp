// Masks as display lists (CSS Masking 1 §6, §7; Blink's CSSMaskPainter): each mask layer is drawn like a background layer in
// the masked box's geometry, then rendered at raster time at the layer's device resolution.
#include <algorithm>
#include <cmath>

#include "css/values/css_value.h"
#include "css/values/image_value.h"
#include "dom/document.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/box/background_painter.h"
#include "paint/box/border_image.h"
#include "paint/box/box_geometry.h"
#include "paint/effects/effects.h"
#include "paint/foreign_paint.h"
#include "paint/property_trees.h"
#include "style/computed_style.h"
#include "style/types/backgrounds.h"
#include "style/types/image.h"
#include "style/types/shapes.h"

namespace web::paint {

namespace {

constexpr float kNoClipOutset = 1.0e6f;

style::FillRepeat fillRepeat(style::MaskRepeat r) {
  switch (r) {
    case style::MaskRepeat::Repeat: return style::FillRepeat::Repeat;
    case style::MaskRepeat::NoRepeat: return style::FillRepeat::NoRepeat;
    case style::MaskRepeat::Space: return style::FillRepeat::Space;
    case style::MaskRepeat::Round: return style::FillRepeat::Round;
  }
  return style::FillRepeat::Repeat;
}

style::FillSize fillSize(const style::MaskSize& s) {
  style::FillSize out;
  switch (s.kind) {
    case style::MaskSize::Kind::Auto: break;
    case style::MaskSize::Kind::Cover: out.type = style::FillSize::Type::Cover; break;
    case style::MaskSize::Kind::Contain: out.type = style::FillSize::Type::Contain; break;
    case style::MaskSize::Kind::Lengths:
      out.width = s.width;
      out.height = s.height;
      break;
  }
  return out;
}

struct MaskBoxes {
  gfx::RoundedRect border, padding, content;
};

MaskBoxes boxesOf(const layout::LayoutObject& object, layout::PhysicalOffset offset) {
  MaskBoxes boxes;
  if (object.isBox()) {
    if (const layout::PhysicalBoxFragment* f = static_cast<const layout::LayoutBox&>(object).firstFragment()) {
      box::BoxGeometry g = box::computeBoxGeometry(*f, offset, object.style());
      boxes.border = g.outer;
      boxes.padding = g.paddingBox;
      boxes.content = g.contentBox;
      return boxes;
    }
  }
  boxes.border.rect = borderBoxFor(object, offset);
  boxes.padding = boxes.content = boxes.border;
  return boxes;
}

// §6.6 mask-origin, on a CSS box fill-box means the content box and stroke-box, view-box the border box.
gfx::Rect originBox(style::MaskOrigin origin, const MaskBoxes& b) {
  switch (origin) {
    case style::MaskOrigin::PaddingBox: return b.padding.rect;
    case style::MaskOrigin::ContentBox: case style::MaskOrigin::FillBox: return b.content.rect;
    default: return b.border.rect;
  }
}

// §6.5 mask-clip (no-clip: the whole layer).
gfx::RoundedRect clipBox(style::MaskClip clip, const MaskBoxes& b) {
  switch (clip) {
    case style::MaskClip::PaddingBox: return b.padding;
    case style::MaskClip::ContentBox: case style::MaskClip::FillBox: return b.content;
    case style::MaskClip::NoClip: {
      gfx::RoundedRect r;
      r.rect = b.border.rect.inflated(kNoClipOutset, kNoClipOutset);
      return r;
    }
    default: return b.border;
  }
}

gfx::ImageSampling samplingFor(const style::ComputedStyle& s) {
  style::ImageRenderingMode mode = style::imageRenderingMode(s);
  return mode == style::ImageRenderingMode::Pixelated || mode == style::ImageRenderingMode::CrispEdges ? gfx::ImageSampling::Nearest
                                                                                                       : gfx::ImageSampling::HighQuality;
}

// One mask layer drawn with the background positioning rules (§6.3-§6.7 refer to CSS Backgrounds 3 §2).
void drawMaskImage(DisplayListBuilder& b, const style::MaskLayer& layer, const style::ComputedStyle& s, const MaskBoxes& boxes,
                   double animationTime) {
  style::FillLayer fill;
  fill.image = layer.image;
  fill.positionX = layer.positionX;
  fill.positionY = layer.positionY;
  fill.size = fillSize(layer.size);
  fill.repeat = style::FillRepeatXY{fillRepeat(layer.repeat.x), fillRepeat(layer.repeat.y)};
  gfx::Rect area = originBox(layer.origin, boxes);
  box::TileGeometry t = box::computeTileGeometry(fill, layer.image->intrinsicSize(s.effectiveZoom()), area);
  if (t.empty) return;
  RefPtr<const gfx::Image> image = layer.image->imageForSize(t.tile.size(), s);
  if (!image) return;
  gfx::RoundedRect clip = clipBox(layer.clip, boxes);
  b.save();
  if (clip.isRounded()) b.clipRoundedRect(clip);
  else b.clipRect(clip.rect);
  if (!t.repeatX && !t.repeatY) {
    DrawImageItem item;
    item.image = std::move(image);
    item.dest = t.tile;
    item.sampling = samplingFor(s);
    item.animationTime = animationTime;
    b.drawImage(std::move(item));
  } else {
    gfx::Rect region = clip.rect;
    if (!t.repeatX) region = gfx::Rect::fromEdges(std::max(region.x, t.tile.x), region.y, std::min(region.right(), t.tile.right()), region.bottom());
    if (!t.repeatY) region = gfx::Rect::fromEdges(region.x, std::max(region.y, t.tile.y), region.right(), std::min(region.bottom(), t.tile.bottom()));
    if (!region.isEmpty()) {
      DrawImageTiledItem item;
      item.image = std::move(image);
      item.tile = t.tile;
      item.area = region;
      item.spacing = t.spacing;
      item.sampling = samplingFor(s);
      b.drawImageTiled(std::move(item));
    }
  }
  b.restore();
}

// §6.1: mask-image: url(#id) names a <mask> element of this document, not an image to fetch.
std::optional<AtomicString> localMaskReference(const style::StyleImage& image, const dom::Document& document) {
  RefPtr<const css::CSSValue> value = image.computedValue();
  if (!value || !value->is<css::CSSImageValue>()) return std::nullopt;
  const url::URL& target = value->to<css::CSSImageValue>().url().resolved();
  const std::optional<std::string>& fragment = target.fragment();
  if (!fragment || fragment->empty() || target.serialize(true) != document.url().serialize(true)) return std::nullopt;
  return AtomicString(String::fromUtf8(*fragment));
}

MaskCompositeOp compositeOp(style::MaskComposite c) {
  switch (c) {
    case style::MaskComposite::Add: return MaskCompositeOp::Add;
    case style::MaskComposite::Subtract: return MaskCompositeOp::Subtract;
    case style::MaskComposite::Intersect: return MaskCompositeOp::Intersect;
    case style::MaskComposite::Exclude: return MaskCompositeOp::Exclude;
  }
  return MaskCompositeOp::Add;
}

}  // namespace

std::vector<MaskLayerPaint> recordMaskLayers(const layout::LayoutObject& object, layout::PhysicalOffset offset, uint32_t transform,
                                             uint32_t plane, PaintContext& ctx) {
  std::vector<MaskLayerPaint> out;
  const style::ComputedStyle& s = object.style();
  const MaskBoxes boxes = boxesOf(object, offset);
  bool anyImage = false;
  for (const style::MaskImageList::Item& item : s.maskImage().images)
    anyImage = anyImage || item.image || (item.value && !item.value->isKeyword(css::Keyword::None));
  if (anyImage) {
    for (const style::MaskLayer& layer : style::maskLayersOf(s)) {
      MaskLayerPaint paint;
      paint.composite = compositeOp(layer.composite);
      // §6.2: mask-mode match-source means alpha for images (luminance only for an SVG <mask> reference).
      paint.luminance = layer.mode == style::MaskMode::Luminance;
      DisplayListBuilder builder(&ctx.trees(), {}, plane);
      builder.setState(PropertyTreeState{transform, 0, 0});
      std::optional<AtomicString> reference = layer.image ? localMaskReference(*layer.image, object.view().document()) : std::nullopt;
      if (reference) {
        // A reference to nothing counts as transparent black, as Chrome. A <mask> nothing can paint yet (no svg module) leaves
        // the content unmasked: hiding the element would be worse than showing it.
        ForeignPainter* svg = foreignPainterFor(svgNamespace());
        if (svg && svg->paintMaskFor(object, *reference, boxes.border.rect, builder)) {
          paint.list = builder.finish();
          paint.luminance = layer.mode != style::MaskMode::Alpha;
        } else if (object.view().document().getElementById(*reference)) {
          builder.fillRect(boxes.border.rect.inflated(kNoClipOutset, kNoClipOutset), gfx::Paint::solid(gfx::Color::black()));
          paint.list = builder.finish();
          paint.luminance = false;
        }
      } else if (layer.image && layer.image->isLoaded() && !layer.image->errorOccurred()) {
        // §6.1: an image that is not there, or not loaded, counts as transparent black.
        drawMaskImage(builder, layer, s, boxes, ctx.options().animationTime);
        paint.list = builder.finish();
      }
      out.push_back(std::move(paint));
    }
  }
  // §7 mask-border: a mask of its own, intersected with the mask layers.
  if (s.webkitMaskBoxImageSource()) {
    const layout::PhysicalBoxFragment* f = object.isBox() ? static_cast<const layout::LayoutBox&>(object).firstFragment() : nullptr;
    if (f) {
      box::BoxGeometry g = box::computeBoxGeometry(*f, offset, s);
      if (std::optional<box::MaskBorder> border = box::renderMaskBorder(s, g.borderBox, g.border, ctx.options().deviceScaleFactor)) {
        DisplayListBuilder builder(&ctx.trees(), {}, plane);
        builder.setState(PropertyTreeState{transform, 0, 0});
        DrawCanvasBitmapItem item;
        item.bitmap = border->bitmap;
        item.dest = border->rect;
        builder.drawCanvasBitmap(std::move(item));
        MaskLayerPaint paint;
        paint.list = builder.finish();
        paint.composite = MaskCompositeOp::Intersect;
        out.insert(out.begin(), std::move(paint));   // the top layer: it composites over the layers below it
      }
    }
  }
  return out;
}

namespace {

// The image and slices of a reflection mask, Chrome's computed form: <image> <slice>{1,4} fill / auto / 0 stretch.
void drawReflectionMask(DisplayListBuilder& builder, const style::BoxReflection& reflection, const layout::LayoutObject& object,
                        const gfx::Rect& box) {
  const css::CSSValue* mask = reflection.mask.get();
  if (!mask || !mask->is<css::CSSValueList>()) return;
  const css::CSSValueVector& parts = mask->to<css::CSSValueList>().items();
  if (parts.empty() || !parts[0]) return;
  const style::ComputedStyle& s = object.style();
  RefPtr<style::StyleImage> styleImage = style::createStyleImage(object.view().document(), *parts[0], s);
  if (!styleImage || !styleImage->isLoaded() || styleImage->errorOccurred()) return;
  RefPtr<const gfx::Image> image = styleImage->imageForSize(box.size(), s);
  if (!image) return;
  // Without slices (the default of 0) the image covers the box; the nine-slice form is rare, and the same computation as
  // mask-border: every slice stretches into its part of the box.
  std::vector<float> slices;
  if (parts.size() > 1 && parts[1] && parts[1]->is<css::CSSValueList>()) {
    for (const auto& group : parts[1]->to<css::CSSValueList>().items()) {
      if (!group || !group->is<css::CSSValueList>()) continue;
      for (const auto& v : group->to<css::CSSValueList>().items())
        if (v && v->is<css::CSSNumericValue>()) slices.push_back(static_cast<float>(v->to<css::CSSNumericValue>().value()));
      break;
    }
  }
  bool anySlice = false;
  for (float v : slices) anySlice = anySlice || v > 0;
  gfx::IntrinsicSize in = image->intrinsicSize();
  if (!anySlice || !in.width || !in.height) {
    DrawImageItem item;
    item.image = std::move(image);
    item.dest = box;
    builder.drawImage(std::move(item));
    return;
  }
  slices.resize(4, slices.empty() ? 0 : slices.back());
  box::NineSliceInput input;
  input.borderBox = box;
  input.slice = style::ImageSlice{style::Length::fixed(slices[0]), style::Length::fixed(slices[1]), style::Length::fixed(slices[2]),
                                  style::Length::fixed(slices[3]), true};
  input.width = style::ImageEdges::autos();
  input.outset = style::ImageEdges{};
  input.imageSize = gfx::Size(*in.width, *in.height);
  for (const box::SliceRegion& region : box::layoutNineSlice(input).regions) {
    for (const box::SliceDraw& draw : region.draws) {
      DrawImageItem item;
      item.image = image;
      item.dest = draw.dest;
      item.src = draw.src;
      builder.drawImage(std::move(item));
    }
  }
}

}  // namespace

std::optional<Reflection> reflectionFor(const layout::LayoutObject& object, layout::PhysicalOffset offset, uint32_t transform, uint32_t plane,
                                        PaintContext& ctx) {
  const style::BoxReflection& r = object.style().boxReflect();
  if (r.none || !object.isBox()) return std::nullopt;
  const layout::PhysicalBoxFragment* f = static_cast<const layout::LayoutBox&>(object).firstFragment();
  if (!f) return std::nullopt;
  gfx::Rect local = box::snappedRect(offset, f->size());
  Reflection out;
  switch (r.direction) {
    case style::BoxReflection::Direction::Above: out.direction = Reflection::Direction::Above; break;
    case style::BoxReflection::Direction::Below: out.direction = Reflection::Direction::Below; break;
    case style::BoxReflection::Direction::Left: out.direction = Reflection::Direction::Left; break;
    case style::BoxReflection::Direction::Right: out.direction = Reflection::Direction::Right; break;
  }
  const bool vertical = r.direction == style::BoxReflection::Direction::Above || r.direction == style::BoxReflection::Direction::Below;
  gfx::Transform toPlane = ctx.trees().transformToAncestor(transform, plane);
  out.offset = r.offset.isSpecified() ? r.offset.resolveFloat(vertical ? local.height : local.width) : 0;
  out.offset *= static_cast<float>(std::fabs(vertical ? toPlane.at(1, 1) : toPlane.at(0, 0)));   // the plane may be scaled from the box
  out.box = toPlane.mapRect(local);
  if (r.mask) {
    DisplayListBuilder builder(&ctx.trees(), {}, plane);
    builder.setState(PropertyTreeState{transform, 0, 0});
    drawReflectionMask(builder, r, object, local);
    out.maskList = builder.finish();
  }
  return out;
}

}  // namespace web::paint
