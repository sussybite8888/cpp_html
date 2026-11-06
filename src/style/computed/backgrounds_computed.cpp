// Custom computed-value serializers ("computed": "custom" fields) of the backgrounds property group (docs/design/style.md §5):
// the getComputedStyle forms Blink's ComputedStyleUtils produces for the background layers, border images, box-shadow,
// outline-offset, object-position and the corner shapes. Owned by props-backgrounds-borders.
#include <cmath>

#include "style/computed/computed_value.h"
#include "style/types/backgrounds.h"
#include "style/types/image.h"

namespace web::style {

namespace {

using css::CSSValue;
using css::Keyword;
using Items = css::CSSValueVector;

RefPtr<const CSSValue> kw(Keyword k) { return css::CSSKeywordValue::get(k); }

RefPtr<const CSSValue> commaList(Items items) {
  if (items.size() == 1) return items[0];
  return css::CSSValueList::create(css::CSSValueList::Separator::Comma, std::move(items));
}
RefPtr<const CSSValue> spaceList(Items items) {
  if (items.size() == 1) return items[0];
  return css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(items));
}

// Backgrounds 3 §2: one value per layer, item i % n of the property's list (n = max(images, 1)).
template <class T, class F>
RefPtr<const CSSValue> perLayer(const ComputedStyle& style, const std::vector<T>& list, const T& initial, F value) {
  Items out;
  const size_t layers = backgroundLayerCount(style);
  for (size_t i = 0; i < layers; ++i) out.push_back(value(list.empty() ? initial : list[i % list.size()]));
  return commaList(std::move(out));
}

RefPtr<const CSSValue> imageValue(const StyleImage* image, const ComputedStyle& style) {
  RefPtr<const CSSValue> v = computedImage(image);
  return resolveImageColors(*v, style);
}

RefPtr<const CSSValue> repeatValue(FillRepeat x, FillRepeat y) {
  static const Keyword names[] = {Keyword::Repeat, Keyword::NoRepeat, Keyword::Space, Keyword::Round};
  if (x == y) return kw(names[size_t(x)]);
  if (x == FillRepeat::Repeat && y == FillRepeat::NoRepeat) return kw(Keyword::RepeatX);
  if (x == FillRepeat::NoRepeat && y == FillRepeat::Repeat) return kw(Keyword::RepeatY);
  return css::CSSPairValue::create(kw(names[size_t(x)]), kw(names[size_t(y)]), false);
}

Keyword boxKeyword(FillBox b) {
  switch (b) {
    case FillBox::Padding: return Keyword::PaddingBox;
    case FillBox::Content: return Keyword::ContentBox;
    case FillBox::Text: return Keyword::Text;
    case FillBox::BorderArea: return Keyword::BorderArea;
    default: return Keyword::BorderBox;
  }
}

Keyword blendKeyword(gfx::BlendMode m) {
  using M = gfx::BlendMode;
  switch (m) {
    case M::Multiply: return Keyword::Multiply;
    case M::Screen: return Keyword::Screen;
    case M::Overlay: return Keyword::Overlay;
    case M::Darken: return Keyword::Darken;
    case M::Lighten: return Keyword::Lighten;
    case M::ColorDodge: return Keyword::ColorDodge;
    case M::ColorBurn: return Keyword::ColorBurn;
    case M::HardLight: return Keyword::HardLight;
    case M::SoftLight: return Keyword::SoftLight;
    case M::Difference: return Keyword::Difference;
    case M::Exclusion: return Keyword::Exclusion;
    case M::Hue: return Keyword::Hue;
    case M::Saturation: return Keyword::Saturation;
    case M::Color: return Keyword::Color;
    case M::Luminosity: return Keyword::Luminosity;
    default: return Keyword::Normal;
  }
}

// border-image-slice / -width / -outset side lists collapse like margins (Blink's normal form).
RefPtr<const CSSValue> sidesValue(Items four, bool fill) {
  Items v = std::move(four);
  if (v.size() == 4 && v[1]->equals(*v[3])) v.pop_back();
  if (v.size() == 3 && v[0]->equals(*v[2])) v.pop_back();
  if (v.size() == 2 && v[0]->equals(*v[1])) v.pop_back();
  if (fill) v.push_back(kw(Keyword::Fill));
  return spaceList(std::move(v));
}

RefPtr<const CSSValue> sliceValue(const ImageSlice& s, const ComputedValueContext&) {
  auto one = [](const Length& l) -> RefPtr<const CSSValue> {
    return l.isPercent() ? css::CSSNumericValue::create(l.value(), css::Unit::Percentage) : css::CSSNumericValue::create(l.value(), css::Unit::Number);
  };
  return sidesValue({one(s.top), one(s.right), one(s.bottom), one(s.left)}, s.fill);
}

RefPtr<const CSSValue> edgesValue(const ImageEdges& e, const ComputedValueContext& ctx) {
  auto one = [&](const ImageEdge& x) -> RefPtr<const CSSValue> {
    switch (x.type) {
      case ImageEdge::Type::Auto: return kw(Keyword::Auto);
      case ImageEdge::Type::Length: return computedLength(x.length, ctx);
      default: return css::CSSNumericValue::create(x.number, css::Unit::Number);
    }
  };
  return sidesValue({one(e.top), one(e.right), one(e.bottom), one(e.left)}, false);
}

RefPtr<const CSSValue> imageRepeatValue(ImageRepeatXY r) {
  static const Keyword names[] = {Keyword::Stretch, Keyword::Repeat, Keyword::Round, Keyword::Space};
  if (r.x == r.y) return kw(names[size_t(r.x)]);
  return css::CSSPairValue::create(kw(names[size_t(r.x)]), kw(names[size_t(r.y)]), false);
}

RefPtr<const CSSValue> cornerValue(float k) {
  // The infinity keywords by name: the generated enumerators carry numeric suffixes that shift with the keyword table.
  RefPtr<const CSSValue> arg = std::isinf(k) ? kw(css::keywordFromName(k > 0 ? "infinity" : "-infinity"))
                                              : RefPtr<const CSSValue>(css::CSSNumericValue::create(k, css::Unit::Number));
  return css::CSSFunctionValue::create(css::FunctionName::Superellipse, {arg});
}

}  // namespace

size_t backgroundLayerCount(const ComputedStyle& style) { return std::max<size_t>(1, style.backgroundImage().items.size()); }

std::vector<FillLayer> backgroundLayers(const ComputedStyle& style) {
  std::vector<FillLayer> out(backgroundLayerCount(style));
  auto pick = [](const auto& list, size_t i, const auto& initial) { return list.empty() ? initial : list[i % list.size()]; };
  for (size_t i = 0; i < out.size(); ++i) {
    FillLayer& l = out[i];
    if (i < style.backgroundImage().items.size()) l.image = style.backgroundImage().items[i];
    l.positionX = pick(style.backgroundPositionX(), i, l.positionX);
    l.positionY = pick(style.backgroundPositionY(), i, l.positionY);
    l.size = pick(style.backgroundSize(), i, l.size);
    l.repeat = pick(style.backgroundRepeat(), i, l.repeat);
    l.attachment = pick(style.backgroundAttachment(), i, l.attachment);
    l.origin = pick(style.backgroundOrigin(), i, l.origin);
    l.clip = pick(style.backgroundClip(), i, l.clip);
    l.blend = pick(style.backgroundBlendMode(), i, l.blend);
  }
  return out;
}

ImageRenderingMode imageRenderingMode(const ComputedStyle& style) {
  const CSSValue* v = style.genericValue(css::PropertyId::ImageRendering);
  if (!v) return ImageRenderingMode::Auto;
  if (v->isKeyword(Keyword::CrispEdges)) return ImageRenderingMode::CrispEdges;
  if (v->isKeyword(Keyword::Pixelated)) return ImageRenderingMode::Pixelated;
  if (v->kind() == CSSValue::Kind::CustomIdent) return ImageRenderingMode::OptimizeContrast;  // -webkit-optimize-contrast
  return ImageRenderingMode::Auto;
}

bool imageOrientationFromImage(const ComputedStyle& style) {
  const CSSValue* v = style.genericValue(css::PropertyId::ImageOrientation);
  return !v || !v->isKeyword(Keyword::None);
}

RefPtr<const CSSValue> computedValueBackgroundImage(const ComputedStyle& style, const ComputedValueContext&) {
  Items out;
  for (const auto& image : style.backgroundImage().items) out.push_back(imageValue(image.get(), style));
  if (out.empty()) out.push_back(kw(Keyword::None));
  return commaList(std::move(out));
}

RefPtr<const CSSValue> computedValueBackgroundPositionX(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return perLayer(style, style.backgroundPositionX(), Length::percent(0), [&](const Length& l) { return computedLength(l, ctx); });
}
RefPtr<const CSSValue> computedValueBackgroundPositionY(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return perLayer(style, style.backgroundPositionY(), Length::percent(0), [&](const Length& l) { return computedLength(l, ctx); });
}

RefPtr<const CSSValue> computedValueBackgroundSize(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return perLayer(style, style.backgroundSize(), FillSize(), [&](const FillSize& s) -> RefPtr<const CSSValue> {
    if (s.type == FillSize::Type::Cover) return kw(Keyword::Cover);
    if (s.type == FillSize::Type::Contain) return kw(Keyword::Contain);
    if (s.width.isAuto() && s.height.isAuto()) return kw(Keyword::Auto);
    return css::CSSPairValue::create(computedLength(s.width, ctx), computedLength(s.height, ctx), false);
  });
}

RefPtr<const CSSValue> computedValueBackgroundRepeat(const ComputedStyle& style, const ComputedValueContext&) {
  return perLayer(style, style.backgroundRepeat(), FillRepeatXY(), [](const FillRepeatXY& r) { return repeatValue(r.x, r.y); });
}
RefPtr<const CSSValue> computedValueBackgroundAttachment(const ComputedStyle& style, const ComputedValueContext&) {
  return perLayer(style, style.backgroundAttachment(), FillAttachment::Scroll, [](FillAttachment a) {
    return kw(a == FillAttachment::Fixed ? Keyword::Fixed : a == FillAttachment::Local ? Keyword::Local : Keyword::Scroll);
  });
}
RefPtr<const CSSValue> computedValueBackgroundOrigin(const ComputedStyle& style, const ComputedValueContext&) {
  return perLayer(style, style.backgroundOrigin(), FillBox::Padding, [](FillBox b) { return kw(boxKeyword(b)); });
}
RefPtr<const CSSValue> computedValueBackgroundClip(const ComputedStyle& style, const ComputedValueContext&) {
  return perLayer(style, style.backgroundClip(), FillBox::Border, [](FillBox b) { return kw(boxKeyword(b)); });
}
RefPtr<const CSSValue> computedValueBackgroundBlendMode(const ComputedStyle& style, const ComputedValueContext&) {
  return perLayer(style, style.backgroundBlendMode(), gfx::BlendMode::Normal, [](gfx::BlendMode m) { return kw(blendKeyword(m)); });
}

#define WEB_IMAGE_BORDER_COMPUTED(Prefix, acc)                                                                                         \
  RefPtr<const CSSValue> computedValue##Prefix##Source(const ComputedStyle& style, const ComputedValueContext&) {                      \
    return imageValue(style.acc##Source().get(), style);                                                                              \
  }                                                                                                                                    \
  RefPtr<const CSSValue> computedValue##Prefix##Slice(const ComputedStyle& style, const ComputedValueContext& ctx) {                   \
    return sliceValue(style.acc##Slice(), ctx);                                                                                        \
  }                                                                                                                                    \
  RefPtr<const CSSValue> computedValue##Prefix##Width(const ComputedStyle& style, const ComputedValueContext& ctx) {                   \
    return edgesValue(style.acc##Width(), ctx);                                                                                        \
  }                                                                                                                                    \
  RefPtr<const CSSValue> computedValue##Prefix##Outset(const ComputedStyle& style, const ComputedValueContext& ctx) {                  \
    return edgesValue(style.acc##Outset(), ctx);                                                                                       \
  }                                                                                                                                    \
  RefPtr<const CSSValue> computedValue##Prefix##Repeat(const ComputedStyle& style, const ComputedValueContext&) {                      \
    return imageRepeatValue(style.acc##Repeat());                                                                                      \
  }

WEB_IMAGE_BORDER_COMPUTED(BorderImage, borderImage)
WEB_IMAGE_BORDER_COMPUTED(WebkitMaskBoxImage, webkitMaskBoxImage)
#undef WEB_IMAGE_BORDER_COMPUTED

// Backgrounds 3 §7.1 / Blink: color, offsets, blur and spread (always written), then `inset`.
RefPtr<const CSSValue> computedValueBoxShadow(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const ShadowList& shadows = style.boxShadow();
  if (shadows.empty()) return kw(Keyword::None);
  Items out;
  for (const ShadowData& s : shadows) {
    Items parts = {computedColor(s.color, style), computedPixels(s.x, ctx), computedPixels(s.y, ctx), computedPixels(s.blur, ctx),
                   computedPixels(s.spread, ctx)};
    if (s.inset) parts.push_back(kw(Keyword::Inset));
    out.push_back(css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(parts)));
  }
  return commaList(std::move(out));
}

RefPtr<const CSSValue> computedValueBorderTopWidth(const ComputedStyle& s, const ComputedValueContext& ctx) { return computedPixels(s.borderTopWidth(), ctx); }
RefPtr<const CSSValue> computedValueBorderRightWidth(const ComputedStyle& s, const ComputedValueContext& ctx) { return computedPixels(s.borderRightWidth(), ctx); }
RefPtr<const CSSValue> computedValueBorderBottomWidth(const ComputedStyle& s, const ComputedValueContext& ctx) { return computedPixels(s.borderBottomWidth(), ctx); }
RefPtr<const CSSValue> computedValueBorderLeftWidth(const ComputedStyle& s, const ComputedValueContext& ctx) { return computedPixels(s.borderLeftWidth(), ctx); }

RefPtr<const CSSValue> computedValueOutlineOffset(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return computedPixels(style.outlineOffset(), ctx);
}

RefPtr<const CSSValue> computedValueObjectPosition(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return css::CSSPairValue::create(computedLength(style.objectPosition().x, ctx), computedLength(style.objectPosition().y, ctx), false);
}

RefPtr<const CSSValue> computedValueCornerTopLeftShape(const ComputedStyle& s, const ComputedValueContext&) { return cornerValue(s.cornerTopLeftShape()); }
RefPtr<const CSSValue> computedValueCornerTopRightShape(const ComputedStyle& s, const ComputedValueContext&) { return cornerValue(s.cornerTopRightShape()); }
RefPtr<const CSSValue> computedValueCornerBottomRightShape(const ComputedStyle& s, const ComputedValueContext&) { return cornerValue(s.cornerBottomRightShape()); }
RefPtr<const CSSValue> computedValueCornerBottomLeftShape(const ComputedStyle& s, const ComputedValueContext&) { return cornerValue(s.cornerBottomLeftShape()); }

}  // namespace web::style
