// Custom appliers ("converter": "custom" fields) of the backgrounds property group (docs/design/style.md §2.1): the background
// layer lists, border-image / -webkit-mask-box-image, box-shadow, outline-offset, object-position and the corner shapes. Each
// defines the applyValue<Property> function the generator declares. Owned by props-backgrounds-borders.
#include <cmath>

#include "css/values/calc.h"
#include "css/values/image_value.h"
#include "style/builder/converters.h"
#include "style/style_engine.h"
#include "style/style_resolver.h"
#include "style/types/backgrounds.h"
#include "style/types/image.h"

namespace web::style::builder {

namespace {

using css::CSSValue;
using css::Keyword;
using Kind = css::CSSValue::Kind;

bool isInitialItem(const CSSValue& v) { return v.kind() == Kind::CSSWide; }  // an omitted component of a `background` layer

// The comma-separated items of a layered longhand (a bare value is one item).
template <class F>
void forEachItem(const CSSValue& v, F f) {
  if (v.kind() == Kind::List && v.to<css::CSSValueList>().separator() == css::CSSValueList::Separator::Comma) {
    for (const auto& item : v.to<css::CSSValueList>().items())
      if (item) f(*item);
  } else {
    f(v);
  }
}

template <class T, class F>
std::vector<T> convertItems(const CSSValue& v, const T& initial, F convert) {
  std::vector<T> out;
  forEachItem(v, [&](const CSSValue& item) { out.push_back(isInitialItem(item) ? initial : convert(item)); });
  return out;
}

FillBox boxOf(const CSSValue& v) {
  switch (keywordOf(v)) {
    case Keyword::PaddingBox: return FillBox::Padding;
    case Keyword::ContentBox: return FillBox::Content;
    case Keyword::Text: return FillBox::Text;
    case Keyword::BorderArea: return FillBox::BorderArea;
    default: return FillBox::Border;
  }
}

FillRepeat repeatOf(const CSSValue& v) {
  switch (keywordOf(v)) {
    case Keyword::NoRepeat: return FillRepeat::NoRepeat;
    case Keyword::Space: return FillRepeat::Space;
    case Keyword::Round: return FillRepeat::Round;
    default: return FillRepeat::Repeat;
  }
}

// Backgrounds 3 §3.6: `right 10px` is `calc(100% - 10px)`. Built as that calculation over the specified offset and converted
// like an authored one, so em units, zoom and the percentage-first term order match.
Length fromFarEdge(StyleResolverState& s, const CSSValue& offset) {
  RefPtr<const css::CalcNode> term;
  if (offset.kind() == Kind::Numeric) term = css::CalcNode::leaf(offset.to<css::CSSNumericValue>().value(), offset.to<css::CSSNumericValue>().unit());
  else if (offset.kind() == Kind::Calc) term = RefPtr<const css::CalcNode>(&offset.to<css::CSSCalcValue>().root());
  if (!term) { s.markComputedValueInvalid(); return Length::percent(100); }
  RefPtr<const css::CalcNode> sum = css::CalcNode::create(
      css::CalcOp::Sum, {css::CalcNode::leaf(100, css::Unit::Percentage), css::CalcNode::create(css::CalcOp::Negate, {term})});
  return convertLength(s, *css::CSSCalcValue::create(sum, css::ValueRange{}));
}

Length lengthOrAuto(StyleResolverState& s, const CSSValue& v) { return keywordOf(v) == Keyword::Auto ? Length::autoLength() : convertLength(s, v); }

}  // namespace

Length convertPositionComponent(StyleResolverState& s, const CSSValue& v) {
  switch (keywordOf(v)) {
    case Keyword::Left: case Keyword::Top: return Length::percent(0);
    case Keyword::Center: return Length::percent(50);
    case Keyword::Right: case Keyword::Bottom: return Length::percent(100);
    default: break;
  }
  if (v.kind() == Kind::Pair) {  // keyword + offset
    const auto& p = v.to<css::CSSPairValue>();
    Keyword edge = keywordOf(p.first());
    return edge == Keyword::Right || edge == Keyword::Bottom ? fromFarEdge(s, p.second()) : convertLength(s, p.second());
  }
  return convertLength(s, v);
}

// --- background layers (Backgrounds 3 §2) ------------------------------------------------------------------------------------

void applyValueBackgroundImage(StyleResolverState& s, const CSSValue& v) {
  ImageList list;
  forEachItem(v, [&](const CSSValue& item) {
    list.items.push_back(isInitialItem(item) || keywordOf(item) == Keyword::None ? nullptr : styleImageFor(s, item));
  });
  s.style().setBackgroundImage(std::move(list));
}

void applyValueBackgroundPositionX(StyleResolverState& s, const CSSValue& v) {
  s.style().setBackgroundPositionX(convertItems<Length>(v, Length::percent(0), [&](const CSSValue& i) { return convertPositionComponent(s, i); }));
}
void applyValueBackgroundPositionY(StyleResolverState& s, const CSSValue& v) {
  s.style().setBackgroundPositionY(convertItems<Length>(v, Length::percent(0), [&](const CSSValue& i) { return convertPositionComponent(s, i); }));
}

void applyValueBackgroundSize(StyleResolverState& s, const CSSValue& v) {
  s.style().setBackgroundSize(convertItems<FillSize>(v, FillSize(), [&](const CSSValue& item) {
    FillSize size;
    switch (keywordOf(item)) {
      case Keyword::Cover: size.type = FillSize::Type::Cover; return size;
      case Keyword::Contain: size.type = FillSize::Type::Contain; return size;
      case Keyword::Auto: return size;
      default: break;
    }
    if (item.kind() == Kind::Pair) {
      size.width = lengthOrAuto(s, item.to<css::CSSPairValue>().first());
      size.height = lengthOrAuto(s, item.to<css::CSSPairValue>().second());
    } else {
      size.width = lengthOrAuto(s, item);
    }
    return size;
  }));
}

void applyValueBackgroundRepeat(StyleResolverState& s, const CSSValue& v) {
  s.style().setBackgroundRepeat(convertItems<FillRepeatXY>(v, FillRepeatXY(), [&](const CSSValue& item) {
    switch (keywordOf(item)) {
      case Keyword::RepeatX: return FillRepeatXY{FillRepeat::Repeat, FillRepeat::NoRepeat};
      case Keyword::RepeatY: return FillRepeatXY{FillRepeat::NoRepeat, FillRepeat::Repeat};
      default: break;
    }
    if (item.kind() == Kind::Pair) return FillRepeatXY{repeatOf(item.to<css::CSSPairValue>().first()), repeatOf(item.to<css::CSSPairValue>().second())};
    FillRepeat r = repeatOf(item);
    return FillRepeatXY{r, r};
  }));
}

void applyValueBackgroundAttachment(StyleResolverState& s, const CSSValue& v) {
  s.style().setBackgroundAttachment(convertItems<FillAttachment>(v, FillAttachment::Scroll, [](const CSSValue& item) {
    switch (keywordOf(item)) {
      case Keyword::Fixed: return FillAttachment::Fixed;
      case Keyword::Local: return FillAttachment::Local;
      default: return FillAttachment::Scroll;
    }
  }));
}

void applyValueBackgroundOrigin(StyleResolverState& s, const CSSValue& v) {
  s.style().setBackgroundOrigin(convertItems<FillBox>(v, FillBox::Padding, [](const CSSValue& item) { return boxOf(item); }));
}
void applyValueBackgroundClip(StyleResolverState& s, const CSSValue& v) {
  s.style().setBackgroundClip(convertItems<FillBox>(v, FillBox::Border, [](const CSSValue& item) { return boxOf(item); }));
}

void applyValueBackgroundBlendMode(StyleResolverState& s, const CSSValue& v) {
  using M = gfx::BlendMode;
  static const std::pair<Keyword, M> kModes[] = {
      {Keyword::Multiply, M::Multiply}, {Keyword::Screen, M::Screen}, {Keyword::Overlay, M::Overlay}, {Keyword::Darken, M::Darken},
      {Keyword::Lighten, M::Lighten}, {Keyword::ColorDodge, M::ColorDodge}, {Keyword::ColorBurn, M::ColorBurn},
      {Keyword::HardLight, M::HardLight}, {Keyword::SoftLight, M::SoftLight}, {Keyword::Difference, M::Difference},
      {Keyword::Exclusion, M::Exclusion}, {Keyword::Hue, M::Hue}, {Keyword::Saturation, M::Saturation}, {Keyword::Color, M::Color},
      {Keyword::Luminosity, M::Luminosity}};
  s.style().setBackgroundBlendMode(convertItems<M>(v, M::Normal, [](const CSSValue& item) {
    for (const auto& [k, mode] : kModes)
      if (keywordOf(item) == k) return mode;
    return M::Normal;
  }));
}

// --- border widths (Backgrounds 3 §4.3) ----------------------------------------------------------------------------------------
// The used width is 0 for a style of none or hidden (StyleAdjuster); the specified width is kept in border<Side>WidthRaw so a
// child's `inherit` takes it, as Chrome does (the computed value of a border-less box still inherits as 3px).

#define WEB_BORDER_WIDTH_APPLIERS(Side)                                                                          \
  void applyValueBorder##Side##Width(StyleResolverState& s, const CSSValue& v) {                                  \
    float w = convertBorderWidth(s, v);                                                                           \
    if (s.takeComputedValueInvalid()) return applyInitialBorder##Side##Width(s);                                  \
    s.style().setBorder##Side##Width(w);                                                                          \
    s.style().setBorder##Side##WidthRaw(w);                                                                       \
  }                                                                                                               \
  void applyInitialBorder##Side##Width(StyleResolverState& s) {                                                   \
    s.style().setBorder##Side##Width(3);                                                                          \
    s.style().setBorder##Side##WidthRaw(3);                                                                       \
  }                                                                                                               \
  void applyInheritBorder##Side##Width(StyleResolverState& s) {                                                   \
    if (!s.parentStyle()) return applyInitialBorder##Side##Width(s);                                              \
    s.markExplicitInheritance();                                                                                  \
    s.style().setBorder##Side##Width(s.parentStyle()->border##Side##WidthRaw());                                  \
    s.style().setBorder##Side##WidthRaw(s.parentStyle()->border##Side##WidthRaw());                               \
  }

WEB_BORDER_WIDTH_APPLIERS(Top)
WEB_BORDER_WIDTH_APPLIERS(Right)
WEB_BORDER_WIDTH_APPLIERS(Bottom)
WEB_BORDER_WIDTH_APPLIERS(Left)
#undef WEB_BORDER_WIDTH_APPLIERS

// --- border-image / -webkit-mask-box-image (Backgrounds 3 §6) ----------------------------------------------------------------

namespace {

// 1-4 side values to top, right, bottom, left (CSS Box 4 §3 value duplication).
template <class T>
std::array<T, 4> expandSides(const std::vector<T>& v) {
  if (v.empty()) return {};
  return {v[0], v.size() > 1 ? v[1] : v[0], v.size() > 2 ? v[2] : v[0], v.size() > 3 ? v[3] : v.size() > 1 ? v[1] : v[0]};
}

std::vector<const CSSValue*> spaceItems(const CSSValue& v) {
  std::vector<const CSSValue*> out;
  if (v.kind() == Kind::List && v.to<css::CSSValueList>().separator() == css::CSSValueList::Separator::Space) {
    for (const auto& i : v.to<css::CSSValueList>().items())
      if (i) out.push_back(i.get());
  } else {
    out.push_back(&v);
  }
  return out;
}

// The leaves of nested space lists (a shadow's lengths may arrive grouped).
void flatten(const CSSValue& v, std::vector<const CSSValue*>& out) {
  if (v.kind() == Kind::List && v.to<css::CSSValueList>().separator() == css::CSSValueList::Separator::Space) {
    for (const auto& i : v.to<css::CSSValueList>().items())
      if (i) flatten(*i, out);
  } else {
    out.push_back(&v);
  }
}
std::vector<const CSSValue*> flatItems(const CSSValue& v) {
  std::vector<const CSSValue*> out;
  flatten(v, out);
  return out;
}

// <number> as a multiple, any other as a length-percentage.
bool isNumberValue(const CSSValue& v) {
  if (v.kind() == Kind::Numeric) return v.to<css::CSSNumericValue>().unit() == css::Unit::Number || v.to<css::CSSNumericValue>().unit() == css::Unit::Integer;
  return v.kind() == Kind::Calc && v.to<css::CSSCalcValue>().type().isNumber();
}

float numberOf(StyleResolverState& s, const CSSValue& v) { return convertNumber(s, v); }

ImageSlice convertSlice(StyleResolverState& s, const CSSValue& v) {
  std::vector<Length> sides;
  ImageSlice slice;
  for (const CSSValue* item : spaceItems(v)) {
    if (keywordOf(*item) == Keyword::Fill) { slice.fill = true; continue; }
    // Blink keeps slice numbers whole (border-image-slice: 1.5 computes to 2).
    sides.push_back(isNumberValue(*item) ? Length::fixed(std::round(numberOf(s, *item))) : convertLength(s, *item));
  }
  auto four = expandSides(sides);
  slice.top = four[0]; slice.right = four[1]; slice.bottom = four[2]; slice.left = four[3];
  return slice;
}

ImageEdges convertEdges(StyleResolverState& s, const CSSValue& v) {
  std::vector<ImageEdge> sides;
  for (const CSSValue* item : spaceItems(v)) {
    ImageEdge e;
    if (keywordOf(*item) == Keyword::Auto) {
      e.type = ImageEdge::Type::Auto;
    } else if (isNumberValue(*item)) {
      e.number = numberOf(s, *item);
    } else {
      e.type = ImageEdge::Type::Length;
      e.length = convertLength(s, *item);
    }
    sides.push_back(e);
  }
  auto four = expandSides(sides);
  return {four[0], four[1], four[2], four[3]};
}

ImageRepeat imageRepeatOf(const CSSValue& v) {
  switch (keywordOf(v)) {
    case Keyword::Repeat: return ImageRepeat::Repeat;
    case Keyword::Round: return ImageRepeat::Round;
    case Keyword::Space: return ImageRepeat::Space;
    default: return ImageRepeat::Stretch;
  }
}

ImageRepeatXY convertImageRepeat(const CSSValue& v) {
  if (v.kind() == Kind::Pair) return {imageRepeatOf(v.to<css::CSSPairValue>().first()), imageRepeatOf(v.to<css::CSSPairValue>().second())};
  ImageRepeat r = imageRepeatOf(v);
  return {r, r};
}

}  // namespace

#define WEB_IMAGE_BORDER_APPLIERS(Prefix, setPrefix)                                                                   \
  void applyValue##Prefix##Source(StyleResolverState& s, const CSSValue& v) {                                         \
    s.style().set##setPrefix##Source(keywordOf(v) == Keyword::None ? nullptr : styleImageFor(s, v));                   \
  }                                                                                                                    \
  void applyValue##Prefix##Slice(StyleResolverState& s, const CSSValue& v) { s.style().set##setPrefix##Slice(convertSlice(s, v)); } \
  void applyValue##Prefix##Width(StyleResolverState& s, const CSSValue& v) { s.style().set##setPrefix##Width(convertEdges(s, v)); } \
  void applyValue##Prefix##Outset(StyleResolverState& s, const CSSValue& v) {                                         \
    ImageEdges e = convertEdges(s, v);                                                                                 \
    s.style().set##setPrefix##Outset(e);                                                                               \
  }                                                                                                                    \
  void applyValue##Prefix##Repeat(StyleResolverState& s, const CSSValue& v) { s.style().set##setPrefix##Repeat(convertImageRepeat(v)); }

WEB_IMAGE_BORDER_APPLIERS(BorderImage, BorderImage)
WEB_IMAGE_BORDER_APPLIERS(WebkitMaskBoxImage, WebkitMaskBoxImage)
#undef WEB_IMAGE_BORDER_APPLIERS

// --- box-shadow (Backgrounds 3 §7.1) --------------------------------------------------------------------------------------------

void applyValueBoxShadow(StyleResolverState& s, const CSSValue& v) {
  ShadowList list;
  if (keywordOf(v) != Keyword::None) {
    forEachItem(v, [&](const CSSValue& shadow) {
      ShadowData d;
      float lengths[4] = {0, 0, 0, 0};
      int n = 0;
      for (const CSSValue* item : flatItems(shadow)) {
        if (keywordOf(*item) == Keyword::Inset) {
          d.inset = true;
        } else if (item->kind() == Kind::Color || keywordOf(*item) == Keyword::Currentcolor) {
          d.color = convertColor(s, *item);
        } else if (n < 4) {
          auto px = lengthToPx(s, *item);
          if (!px) s.markComputedValueInvalid();
          lengths[n++] = static_cast<float>(px.value_or(0));
        }
      }
      d.x = lengths[0]; d.y = lengths[1]; d.blur = std::max(0.f, lengths[2]); d.spread = lengths[3];
      list.push_back(d);
    });
  }
  s.style().setBoxShadow(std::move(list));
}

// --- outline-offset (CSS UI 4 §3.3), object-position (Images 3 §5.4), corner-*-shape (CSS Borders 4 §5.2) -------------------------

void applyValueOutlineOffset(StyleResolverState& s, const CSSValue& v) {
  auto px = lengthToPx(s, v);
  if (!px) { s.markComputedValueInvalid(); return; }
  // Blink stores the offset in whole device pixels: truncated toward zero, a non-zero magnitude below one pixel becomes one.
  const double dsf = std::max(1e-3, s.engine().mediaEnvironment().devicePixelRatio);
  const double magnitude = std::fabs(*px) * dsf;
  const double snapped = magnitude > 0 && magnitude < 1 ? 1 : std::floor(magnitude);
  s.style().setOutlineOffset(static_cast<float>(std::copysign(snapped / dsf, *px)));
}

void applyValueObjectPosition(StyleResolverState& s, const CSSValue& v) {
  if (v.kind() != Kind::Pair) { s.markComputedValueInvalid(); return; }
  const auto& p = v.to<css::CSSPairValue>();
  s.style().setObjectPosition({convertPositionComponent(s, p.first()), convertPositionComponent(s, p.second())});
}

namespace {

float cornerShape(StyleResolverState& s, const CSSValue& v) {
  switch (keywordOf(v)) {
    case Keyword::Round: return kCornerRound;
    case Keyword::Square: return INFINITY;
    case Keyword::Bevel: return kCornerBevel;
    case Keyword::Scoop: return kCornerScoop;
    case Keyword::Notch: return -INFINITY;
    case Keyword::Squircle: return kCornerSquircle;
    default: break;
  }
  if (v.kind() == Kind::Function && v.to<css::CSSFunctionValue>().name() == css::FunctionName::Superellipse && v.to<css::CSSFunctionValue>().items().size() == 1) {
    const CSSValue& arg = *v.to<css::CSSFunctionValue>().items()[0];
    if (arg.kind() == Kind::Keyword) return arg.isKeyword(Keyword::Infinity) ? -INFINITY : INFINITY;  // `-infinity` / `infinity`
    if (arg.kind() == Kind::Numeric) return static_cast<float>(arg.to<css::CSSNumericValue>().value());
    if (arg.kind() == Kind::Calc) {
      double r = css::evaluateContextFree(arg.to<css::CSSCalcValue>().root()).value_or(NAN);
      if (!std::isnan(r)) return static_cast<float>(r);
    }
  }
  s.markComputedValueInvalid();
  return kCornerRound;
}

}  // namespace

void applyValueCornerTopLeftShape(StyleResolverState& s, const CSSValue& v) { s.style().setCornerTopLeftShape(cornerShape(s, v)); }
void applyValueCornerTopRightShape(StyleResolverState& s, const CSSValue& v) { s.style().setCornerTopRightShape(cornerShape(s, v)); }
void applyValueCornerBottomRightShape(StyleResolverState& s, const CSSValue& v) { s.style().setCornerBottomRightShape(cornerShape(s, v)); }
void applyValueCornerBottomLeftShape(StyleResolverState& s, const CSSValue& v) { s.style().setCornerBottomLeftShape(cornerShape(s, v)); }

}  // namespace web::style::builder
