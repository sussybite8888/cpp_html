// Custom computed-value serializers ("computed": "custom") of the effects property group (docs/design/style.md §5,
// CSSOM §9 "resolved value"): the typed fields of style/types/{transforms,filters,shapes,animations,scroll,ui}.h back
// to css::CSSValue in the forms Chrome's getComputedStyle reports. Owned by props-effects-animation.
#include "css/properties/property_registry.h"
#include "css/values/color_value.h"
#include "css/values/image_value.h"
#include "dom/node.h"
#include "style/computed/computed_value.h"
#include "style/types/animations.h"
#include "style/types/filters.h"
#include "style/types/scroll.h"
#include "style/types/shapes.h"
#include "style/types/transforms.h"
#include "style/types/ui.h"

namespace web::style {

namespace {

using css::CSSValueList;
using css::Keyword;
using Ref = RefPtr<const css::CSSValue>;
using Vec = css::CSSValueVector;

Ref kw(Keyword k) { return computedKeyword(k); }
Ref spaceList(Vec v) { return CSSValueList::create(CSSValueList::Separator::Space, std::move(v)); }
Ref commaList(Vec v) { return CSSValueList::create(CSSValueList::Separator::Comma, std::move(v)); }
Ref timeSeconds(double s) { return computedTime(s); }
Ref axisKeyword(Axis a) {
  switch (a) {
    case Axis::Block: return kw(Keyword::Block);
    case Axis::Inline: return kw(Keyword::Inline);
    case Axis::X: return kw(Keyword::X);
    case Axis::Y: return kw(Keyword::Y);
  }
  return kw(Keyword::Block);
}

Ref geometryBoxKeyword(int index) {
  static const Keyword k[] = {Keyword::BorderBox, Keyword::PaddingBox, Keyword::ContentBox, Keyword::FillBox, Keyword::StrokeBox, Keyword::ViewBox, Keyword::NoClip};
  return kw(k[index]);
}

// The list as a comma list; with `layers` the list is cut or repeated to that many entries (mask-* longhands report
// one entry per mask layer).
template <class T, class F>
Ref mapComma(const std::vector<T>& list, F f, size_t layers = 0) {
  Vec v;
  for (size_t i = 0; i < (layers ? layers : list.size()); ++i) v.push_back(f(list[i % list.size()]));
  return commaList(std::move(v));
}

// Item i of the list at index i of the longest list the property family repeats to is not needed: each longhand
// serializes its own list (CSSOM §9 / Chrome).
Ref rangeValue(const RangeOffset& r, bool isEnd, const ComputedValueContext& ctx) {
  if (r.normal) return kw(Keyword::Normal);
  if (r.name == RangeOffset::Name::None) return computedLength(r.offset, ctx);
  static const Keyword names[] = {Keyword::Normal, Keyword::Cover, Keyword::Contain, Keyword::Entry, Keyword::Exit, Keyword::EntryCrossing, Keyword::ExitCrossing};
  Ref name = kw(names[static_cast<int>(r.name)]);
  const bool isDefault = r.offset.isPercent() && r.offset.value() == (isEnd ? 100 : 0);
  return isDefault ? name : spaceList({name, computedLength(r.offset, ctx)});
}

Ref axisValueList(const std::vector<Axis>& axes) {
  return mapComma(axes, [](Axis a) { return axisKeyword(a); });
}

Ref timelineNames(const std::vector<AtomicString>& names) {
  if (names.empty()) return kw(Keyword::None);
  return mapComma(names, [](const AtomicString& n) -> Ref { return n.isNull() ? kw(Keyword::None) : css::CSSCustomIdentValue::create(n); });
}

Ref positionAxisList(const std::vector<Length>& l, const ComputedValueContext& ctx, size_t layers) {
  return mapComma(l, [&](const Length& len) { return computedLength(len, ctx); }, layers);
}

// Chrome reports the mask-* lists cut to the number of layers (mask-image's length).
size_t layers(const ComputedStyle& s) { return std::max<size_t>(1, s.maskImage().images.size()); }

}  // namespace

// --- transforms ---------------------------------------------------------------------------------------------------

RefPtr<const css::CSSValue> computedValueTransform(const ComputedStyle& style, const ComputedValueContext& ctx) {
  if (!ctx.forResolvedValue) return style.transform().toCSSValue(ctx);
  // CSSOM §9: the resolved value is the used matrix of a box; an element without a box (display:none) reports none,
  // as does a box without transform. Layout's ResolvedValueProvider supplies the exact reference box; without one
  // the box is taken as empty (percentages resolve to 0).
  if (style.transform().empty() || !ctx.element || !ctx.element->layoutObject()) return kw(Keyword::None);
  gfx::Transform m = style.transform().toMatrix(0, 0);
  return matrixCSSValue(m);
}

namespace {
Ref individualTransform(const std::optional<TransformOperation>& op, const ComputedValueContext& ctx, int which) {
  if (!op) return kw(Keyword::None);
  Vec items;
  if (which == 0) {   // translate: x [y [z]] with trailing zeros dropped
    items.push_back(computedLength(op->x, ctx));
    if (op->v[0] != 0) {
      items.push_back(computedLength(op->y, ctx));
      items.push_back(computedPixels(static_cast<float>(op->v[0]), ctx));
    } else if (!op->y.isZero()) {
      items.push_back(computedLength(op->y, ctx));
    }
  } else if (which == 1) {   // rotate: [axis] angle
    const double ax = op->v[0], ay = op->v[1], az = op->v[2];
    if (ax == 0 && ay == 0 && az == 1) {
    } else if (ax == 1 && ay == 0 && az == 0) {
      items.push_back(kw(Keyword::X));
    } else if (ax == 0 && ay == 1 && az == 0) {
      items.push_back(kw(Keyword::Y));
    } else {
      items = {computedNumber(static_cast<float>(ax)), computedNumber(static_cast<float>(ay)), computedNumber(static_cast<float>(az))};
    }
    items.push_back(computedAngle(op->v[3]));
  } else {   // scale: x [y [z]]
    items.push_back(computedNumber(static_cast<float>(op->v[0])));
    if (op->v[2] != 1) {
      items.push_back(computedNumber(static_cast<float>(op->v[1])));
      items.push_back(computedNumber(static_cast<float>(op->v[2])));
    } else if (op->v[1] != op->v[0]) {
      items.push_back(computedNumber(static_cast<float>(op->v[1])));
    }
  }
  return items.size() == 1 ? items[0] : spaceList(std::move(items));
}
}  // namespace

RefPtr<const css::CSSValue> computedValueTranslate(const ComputedStyle& s, const ComputedValueContext& c) { return individualTransform(s.translate(), c, 0); }
RefPtr<const css::CSSValue> computedValueRotate(const ComputedStyle& s, const ComputedValueContext& c) { return individualTransform(s.rotate(), c, 1); }
RefPtr<const css::CSSValue> computedValueScale(const ComputedStyle& s, const ComputedValueContext& c) { return individualTransform(s.scale(), c, 2); }

RefPtr<const css::CSSValue> computedValueTransformOrigin(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const TransformOrigin& o = style.transformOrigin();
  Vec items{computedLength(o.x, ctx), computedLength(o.y, ctx)};
  if (o.z != 0) items.push_back(computedPixels(o.z, ctx));
  return spaceList(std::move(items));
}

RefPtr<const css::CSSValue> computedValuePerspective(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return style.perspective() ? computedPixels(*style.perspective(), ctx) : kw(Keyword::None);
}

RefPtr<const css::CSSValue> computedValuePerspectiveOrigin(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const LengthPoint& p = style.perspectiveOrigin();
  return spaceList({computedLength(p.x, ctx), computedLength(p.y, ctx)});
}

// --- filters, clipping ----------------------------------------------------------------------------------------------

RefPtr<const css::CSSValue> computedValueFilter(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return style.filter().toCSSValue(ctx, style);
}
RefPtr<const css::CSSValue> computedValueBackdropFilter(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return style.backdropFilter().toCSSValue(ctx, style);
}

RefPtr<const css::CSSValue> computedValueOpacity(const ComputedStyle& style, const ComputedValueContext&) {
  return computedNumber(style.opacity());
}

// Chrome reports overlay as the element's top-layer state (auto while it is shown in the top layer), whatever the
// author wrote; the top layer is the document's (layout/browser), so a style alone reads none.
RefPtr<const css::CSSValue> computedValueOverlay(const ComputedStyle&, const ComputedValueContext&) { return kw(Keyword::None); }

RefPtr<const css::CSSValue> computedValueClip(const ComputedStyle& style, const ComputedValueContext& ctx) {
  if (!style.clip()) return kw(Keyword::Auto);
  const LengthBox& b = *style.clip();
  return css::CSSFunctionValue::create(css::FunctionName::Rect, {computedLength(b.top, ctx), computedLength(b.right, ctx), computedLength(b.bottom, ctx), computedLength(b.left, ctx)});
}

RefPtr<const css::CSSValue> computedValueClipPath(const ComputedStyle& s, const ComputedValueContext& c) { return s.clipPath().toCSSValue(c); }
RefPtr<const css::CSSValue> computedValueShapeOutside(const ComputedStyle& s, const ComputedValueContext& c) { return s.shapeOutside().toCSSValue(c); }
RefPtr<const css::CSSValue> computedValueOffsetPath(const ComputedStyle& s, const ComputedValueContext& c) { return s.offsetPath().toCSSValue(c); }

RefPtr<const css::CSSValue> computedValueOffsetRotate(const ComputedStyle& style, const ComputedValueContext&) {
  // Chrome resolves `reverse` to `auto 180deg` and always lists the angle after auto.
  const OffsetRotate& r = style.offsetRotate();
  const double angle = r.angle + (r.reverse ? 180 : 0);
  if (!r.autoRotate) return computedAngle(angle);
  return spaceList({kw(Keyword::Auto), computedAngle(angle)});
}

RefPtr<const css::CSSValue> computedValueOffsetPosition(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const OffsetPosition& p = style.offsetPosition();
  if (p.kind == OffsetPosition::Kind::Normal) return kw(Keyword::Normal);
  if (p.kind == OffsetPosition::Kind::Auto) return kw(Keyword::Auto);
  return spaceList({computedLength(p.position.x, ctx), computedLength(p.position.y, ctx)});
}

RefPtr<const css::CSSValue> computedValueOffsetAnchor(const ComputedStyle& style, const ComputedValueContext& ctx) {
  if (!style.offsetAnchor()) return kw(Keyword::Auto);
  return spaceList({computedLength(style.offsetAnchor()->x, ctx), computedLength(style.offsetAnchor()->y, ctx)});
}

// --- masks ------------------------------------------------------------------------------------------------------------

RefPtr<const css::CSSValue> computedValueMaskImage(const ComputedStyle& style, const ComputedValueContext&) {
  if (style.maskImage().images.empty()) return kw(Keyword::None);
  return mapComma(style.maskImage().images, [](const ImageList::Item& i) -> Ref {
    return i.image ? computedImage(i.image.get()) : i.value ? i.value : kw(Keyword::None);
  });
}
RefPtr<const css::CSSValue> computedValueMaskMode(const ComputedStyle& style, const ComputedValueContext&) {
  return mapComma(style.maskMode(), [](MaskMode m) { return kw(m == MaskMode::Alpha ? Keyword::Alpha : m == MaskMode::Luminance ? Keyword::Luminance : Keyword::MatchSource); }, layers(style));
}
RefPtr<const css::CSSValue> computedValueMaskComposite(const ComputedStyle& style, const ComputedValueContext&) {
  return mapComma(style.maskComposite(), [](MaskComposite c) {
    static const Keyword k[] = {Keyword::Add, Keyword::Subtract, Keyword::Intersect, Keyword::Exclude};
    return kw(k[static_cast<int>(c)]);
  }, layers(style));
}
RefPtr<const css::CSSValue> computedValueMaskClip(const ComputedStyle& style, const ComputedValueContext&) {
  return mapComma(style.maskClip(), [](MaskClip c) { return geometryBoxKeyword(static_cast<int>(c)); }, layers(style));
}
RefPtr<const css::CSSValue> computedValueMaskOrigin(const ComputedStyle& style, const ComputedValueContext&) {
  return mapComma(style.maskOrigin(), [](MaskOrigin c) { return geometryBoxKeyword(static_cast<int>(c)); }, layers(style));
}
RefPtr<const css::CSSValue> computedValueMaskRepeat(const ComputedStyle& style, const ComputedValueContext&) {
  auto word = [](MaskRepeat r) {
    static const Keyword k[] = {Keyword::Repeat, Keyword::NoRepeat, Keyword::Space, Keyword::Round};
    return kw(k[static_cast<int>(r)]);
  };
  return mapComma(style.maskRepeat(), [&](const MaskRepeatPair& p) -> Ref {
    if (p.x == p.y) return word(p.x);
    if (p.x == MaskRepeat::Repeat && p.y == MaskRepeat::NoRepeat) return kw(Keyword::RepeatX);
    if (p.x == MaskRepeat::NoRepeat && p.y == MaskRepeat::Repeat) return kw(Keyword::RepeatY);
    return spaceList({word(p.x), word(p.y)});
  }, layers(style));
}
RefPtr<const css::CSSValue> computedValueMaskSize(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return mapComma(style.maskSize(), [&](const MaskSize& m) -> Ref {
    switch (m.kind) {
      case MaskSize::Kind::Cover: return kw(Keyword::Cover);
      case MaskSize::Kind::Contain: return kw(Keyword::Contain);
      case MaskSize::Kind::Auto: return kw(Keyword::Auto);
      case MaskSize::Kind::Lengths:
        if (m.width.isAuto() && m.height.isAuto()) return kw(Keyword::Auto);
        return spaceList({computedLength(m.width, ctx), computedLength(m.height, ctx)});
    }
    return kw(Keyword::Auto);
  }, layers(style));
}
RefPtr<const css::CSSValue> computedValueWebkitMaskPositionX(const ComputedStyle& s, const ComputedValueContext& c) { return positionAxisList(s.maskPositionX(), c, layers(s)); }
RefPtr<const css::CSSValue> computedValueWebkitMaskPositionY(const ComputedStyle& s, const ComputedValueContext& c) { return positionAxisList(s.maskPositionY(), c, layers(s)); }
RefPtr<const css::CSSValue> computedValueMaskPosition(const ComputedStyle& style, const ComputedValueContext& ctx) {
  Vec items;
  const size_t n = layers(style);
  for (size_t i = 0; i < n; ++i) {
    items.push_back(spaceList({computedLength(style.maskPositionX()[i % style.maskPositionX().size()], ctx),
                               computedLength(style.maskPositionY()[i % style.maskPositionY().size()], ctx)}));
  }
  return commaList(std::move(items));
}

// --- will-change, view transitions, reflections ---------------------------------------------------------------------

RefPtr<const css::CSSValue> computedValueWillChange(const ComputedStyle& style, const ComputedValueContext&) {
  const WillChange& w = style.willChange();
  if (w.properties.empty()) return kw(Keyword::Auto);
  return mapComma(w.properties, [](const AtomicString& n) -> Ref {
    if (n == AtomicString("scroll-position")) return kw(Keyword::ScrollPosition);
    if (n == AtomicString("contents")) return kw(Keyword::Contents);
    return css::CSSCustomIdentValue::create(n);
  });
}

RefPtr<const css::CSSValue> computedValueViewTransitionName(const ComputedStyle& style, const ComputedValueContext&) {
  const ViewTransitionName& n = style.viewTransitionName();
  switch (n.kind) {
    case ViewTransitionName::Kind::None: return kw(Keyword::None);
    case ViewTransitionName::Kind::MatchElement: return css::CSSCustomIdentValue::create(AtomicString("match-element"));
    case ViewTransitionName::Kind::Ident: return css::CSSCustomIdentValue::create(n.name);
  }
  return kw(Keyword::None);
}

RefPtr<const css::CSSValue> computedValueViewTransitionClass(const ComputedStyle& style, const ComputedValueContext&) {
  if (style.viewTransitionClass().empty()) return kw(Keyword::None);
  Vec items;
  for (const auto& n : style.viewTransitionClass()) items.push_back(css::CSSCustomIdentValue::create(n));
  return items.size() == 1 ? items[0] : spaceList(std::move(items));
}

RefPtr<const css::CSSValue> computedValueWebkitBoxReflect(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const BoxReflection& r = style.boxReflect();
  if (r.none) return kw(Keyword::None);
  static const Keyword dir[] = {Keyword::Above, Keyword::Below, Keyword::Left, Keyword::Right};
  return spaceList({kw(dir[static_cast<int>(r.direction)]), computedLength(r.offset, ctx), r.mask ? r.mask : kw(Keyword::None)});
}

// --- transitions / animations -----------------------------------------------------------------------------------------

RefPtr<const css::CSSValue> computedValueTransitionProperty(const ComputedStyle& style, const ComputedValueContext&) {
  return mapComma(style.transitionProperty(), [](const TransitionProperty& p) -> Ref {
    switch (p.kind) {
      case TransitionProperty::Kind::All: return kw(Keyword::All);
      case TransitionProperty::Kind::None: return kw(Keyword::None);
      default: return css::CSSCustomIdentValue::create(p.name);
    }
  });
}
RefPtr<const css::CSSValue> computedValueTransitionDuration(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.transitionDuration(), [](double d) { return timeSeconds(d); });
}
RefPtr<const css::CSSValue> computedValueTransitionDelay(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.transitionDelay(), [](double d) { return timeSeconds(d); });
}
RefPtr<const css::CSSValue> computedValueTransitionTimingFunction(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.transitionTimingFunction().list, [](const RefPtr<const TimingFunction>& f) { return timingFunctionValue(*f); });
}
RefPtr<const css::CSSValue> computedValueTransitionBehavior(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.transitionBehavior(), [](TransitionBehavior b) { return kw(b == TransitionBehavior::Normal ? Keyword::Normal : Keyword::AllowDiscrete); });
}

RefPtr<const css::CSSValue> computedValueAnimationName(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.animationName(), [](const AnimationList::Name& n) -> Ref {
    if (n.none) return kw(Keyword::None);
    if (n.isString) return css::CSSStringValue::create(n.name.string());
    return css::CSSCustomIdentValue::create(n.name);
  });
}
RefPtr<const css::CSSValue> computedValueAnimationDuration(const ComputedStyle& s, const ComputedValueContext&) {
  // `auto` computes to 0s unless the animation has a scroll / view timeline (Chrome).
  size_t i = 0;
  return mapComma(s.animationDuration(), [&](const std::optional<double>& d) -> Ref {
    const auto& tl = s.animationTimeline();
    const bool driven = tl[i++ % tl.size()].kind != TimelineRef::Kind::Auto;
    return d ? timeSeconds(*d) : driven ? kw(Keyword::Auto) : timeSeconds(0);
  });
}
RefPtr<const css::CSSValue> computedValueAnimationDelay(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.animationDelay(), [](double d) { return timeSeconds(d); });
}
RefPtr<const css::CSSValue> computedValueAnimationTimingFunction(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.animationTimingFunction().list, [](const RefPtr<const TimingFunction>& f) { return timingFunctionValue(*f); });
}
RefPtr<const css::CSSValue> computedValueAnimationIterationCount(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.animationIterationCount(), [](double n) -> Ref { return std::isinf(n) ? kw(Keyword::Infinite) : computedNumber(static_cast<float>(n)); });
}
RefPtr<const css::CSSValue> computedValueAnimationDirection(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.animationDirection(), [](PlaybackDirection d) {
    static const Keyword k[] = {Keyword::Normal, Keyword::Reverse, Keyword::Alternate, Keyword::AlternateReverse};
    return kw(k[static_cast<int>(d)]);
  });
}
RefPtr<const css::CSSValue> computedValueAnimationFillMode(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.animationFillMode(), [](FillMode m) {
    static const Keyword k[] = {Keyword::None, Keyword::Forwards, Keyword::Backwards, Keyword::Both, Keyword::None};
    return kw(k[static_cast<int>(m)]);
  });
}
RefPtr<const css::CSSValue> computedValueAnimationPlayState(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.animationPlayState(), [](AnimationPlayState p) { return kw(p == AnimationPlayState::Running ? Keyword::Running : Keyword::Paused); });
}
RefPtr<const css::CSSValue> computedValueAnimationComposition(const ComputedStyle& s, const ComputedValueContext&) {
  return mapComma(s.animationComposition(), [](CompositeOperation c) {
    static const Keyword k[] = {Keyword::Replace, Keyword::Add, Keyword::Accumulate, Keyword::Replace};
    return kw(k[static_cast<int>(c)]);
  });
}

RefPtr<const css::CSSValue> computedValueAnimationTimeline(const ComputedStyle& s, const ComputedValueContext& ctx) {
  return mapComma(s.animationTimeline(), [&](const TimelineRef& t) -> Ref {
    switch (t.kind) {
      case TimelineRef::Kind::Auto: return kw(Keyword::Auto);
      case TimelineRef::Kind::None: return kw(Keyword::None);
      case TimelineRef::Kind::Named: return css::CSSCustomIdentValue::create(t.name);
      case TimelineRef::Kind::Scroll: {
        Vec items;
        if (t.scroller == TimelineRef::Scroller::Root) items.push_back(kw(Keyword::Root));
        else if (t.scroller == TimelineRef::Scroller::Self) items.push_back(kw(Keyword::Self));
        if (t.axis != Axis::Block) items.push_back(axisKeyword(t.axis));
        return css::CSSFunctionValue::create(css::FunctionName::Scroll, std::move(items), CSSValueList::Separator::Space);
      }
      case TimelineRef::Kind::View: {
        Vec items;
        if (t.axis != Axis::Block) items.push_back(axisKeyword(t.axis));
        if (!(t.insetStart.isAuto() && t.insetEnd.isAuto())) {
          items.push_back(computedLength(t.insetStart, ctx));
          if (!(t.insetEnd == t.insetStart)) items.push_back(computedLength(t.insetEnd, ctx));
        }
        return css::CSSFunctionValue::create(css::FunctionName::View, std::move(items), CSSValueList::Separator::Space);
      }
    }
    return kw(Keyword::Auto);
  });
}
RefPtr<const css::CSSValue> computedValueAnimationRangeStart(const ComputedStyle& s, const ComputedValueContext& ctx) {
  return mapComma(s.animationRangeStart(), [&](const RangeOffset& r) { return rangeValue(r, false, ctx); });
}
RefPtr<const css::CSSValue> computedValueAnimationRangeEnd(const ComputedStyle& s, const ComputedValueContext& ctx) {
  return mapComma(s.animationRangeEnd(), [&](const RangeOffset& r) { return rangeValue(r, true, ctx); });
}

// --- scroll -----------------------------------------------------------------------------------------------------------

RefPtr<const css::CSSValue> computedValueScrollSnapType(const ComputedStyle& style, const ComputedValueContext&) {
  const ScrollSnapType& t = style.scrollSnapType();
  static const Keyword k[] = {Keyword::None, Keyword::X, Keyword::Y, Keyword::Block, Keyword::Inline, Keyword::Both};
  if (t.axis == ScrollSnapType::Axis::None) return kw(Keyword::None);
  return t.mandatory ? spaceList({kw(k[static_cast<int>(t.axis)]), kw(Keyword::Mandatory)}) : kw(k[static_cast<int>(t.axis)]);
}
RefPtr<const css::CSSValue> computedValueScrollSnapAlign(const ComputedStyle& style, const ComputedValueContext&) {
  const ScrollSnapAlign& a = style.scrollSnapAlign();
  static const Keyword k[] = {Keyword::None, Keyword::Start, Keyword::End, Keyword::Center};
  Ref b = kw(k[static_cast<int>(a.block)]);
  return a.block == a.inlineAxis ? b : spaceList({b, kw(k[static_cast<int>(a.inlineAxis)])});
}
RefPtr<const css::CSSValue> computedValueScrollbarGutter(const ComputedStyle& style, const ComputedValueContext&) {
  const ScrollbarGutter& g = style.scrollbarGutter();
  if (!g.stable) return kw(Keyword::Auto);
  return g.bothEdges ? spaceList({kw(Keyword::Stable), kw(Keyword::BothEdges)}) : kw(Keyword::Stable);
}
RefPtr<const css::CSSValue> computedValueScrollMarkerGroup(const ComputedStyle& style, const ComputedValueContext&) {
  const ScrollMarkerGroup& g = style.scrollMarkerGroup();
  if (g.none) return kw(Keyword::None);
  return spaceList({kw(g.after ? Keyword::After : Keyword::Before), kw(g.tabs ? Keyword::Tabs : Keyword::Links)});
}
RefPtr<const css::CSSValue> computedValueScrollTimelineName(const ComputedStyle& s, const ComputedValueContext&) { return timelineNames(s.scrollTimelineName()); }
RefPtr<const css::CSSValue> computedValueScrollTimelineAxis(const ComputedStyle& s, const ComputedValueContext&) { return axisValueList(s.scrollTimelineAxis()); }
RefPtr<const css::CSSValue> computedValueViewTimelineName(const ComputedStyle& s, const ComputedValueContext&) { return timelineNames(s.viewTimelineName()); }
RefPtr<const css::CSSValue> computedValueViewTimelineAxis(const ComputedStyle& s, const ComputedValueContext&) { return axisValueList(s.viewTimelineAxis()); }
RefPtr<const css::CSSValue> computedValueViewTimelineInset(const ComputedStyle& s, const ComputedValueContext& ctx) {
  return mapComma(s.viewTimelineInset(), [&](const TimelineInset& i) -> Ref {
    if (i.start == i.end) return computedLength(i.start, ctx);
    return spaceList({computedLength(i.start, ctx), computedLength(i.end, ctx)});
  });
}
RefPtr<const css::CSSValue> computedValueTimelineScope(const ComputedStyle& style, const ComputedValueContext&) {
  const TimelineScope& t = style.timelineScope();
  switch (t.kind) {
    case TimelineScope::Kind::None: return kw(Keyword::None);
    case TimelineScope::Kind::All: return kw(Keyword::All);
    case TimelineScope::Kind::Names: return mapComma(t.names, [](const AtomicString& n) -> Ref { return css::CSSCustomIdentValue::create(n); });
  }
  return kw(Keyword::None);
}

// --- UI ---------------------------------------------------------------------------------------------------------------

// Blink ComputedStyleUtils::TouchActionFlagsToCSSValue: auto / none / manipulation, else the pan keywords then
// pinch-zoom.
RefPtr<const css::CSSValue> computedValueTouchAction(const ComputedStyle& style, const ComputedValueContext&) {
  const uint8_t bits = style.touchAction();
  if (bits == kTouchAuto) return kw(Keyword::Auto);
  if (bits == kTouchNone) return kw(Keyword::None);
  if (bits == kTouchManipulation) return kw(Keyword::Manipulation);
  Vec items;
  if ((bits & kTouchPanX) == kTouchPanX) items.push_back(kw(Keyword::PanX));
  else if (bits & kTouchPanLeft) items.push_back(kw(Keyword::PanLeft));
  else if (bits & kTouchPanRight) items.push_back(kw(Keyword::PanRight));
  if ((bits & kTouchPanY) == kTouchPanY) items.push_back(kw(Keyword::PanY));
  else if (bits & kTouchPanUp) items.push_back(kw(Keyword::PanUp));
  else if (bits & kTouchPanDown) items.push_back(kw(Keyword::PanDown));
  if (bits & kTouchPinchZoom) items.push_back(kw(Keyword::PinchZoom));
  return items.size() == 1 ? items[0] : spaceList(std::move(items));
}

RefPtr<const css::CSSValue> computedValueCursor(const ComputedStyle& style, const ComputedValueContext&) {
  const CursorList& c = style.cursor();
  Vec items;
  for (const CursorImage& img : c.images) {
    if (img.hotspot) {
      items.push_back(spaceList({img.image, computedNumber(img.hotspot->first), computedNumber(img.hotspot->second)}));
    } else {
      items.push_back(img.image);
    }
  }
  items.push_back(kw(c.keyword));
  return commaList(std::move(items));
}

RefPtr<const css::CSSValue> computedValueCaretColor(const ComputedStyle& style, const ComputedValueContext&) {
  return style.caretColor().isAuto ? kw(Keyword::Auto) : computedColor(style.caretColor().color, style);
}
RefPtr<const css::CSSValue> computedValueAccentColor(const ComputedStyle& style, const ComputedValueContext&) {
  return style.accentColor().isAuto ? kw(Keyword::Auto) : computedColor(style.accentColor().color, style);
}
RefPtr<const css::CSSValue> computedValueScrollbarColor(const ComputedStyle& style, const ComputedValueContext&) {
  const ScrollbarColor& c = style.scrollbarColor();
  if (c.isAuto) return kw(Keyword::Auto);
  return spaceList({computedColor(c.thumb, style), computedColor(c.track, style)});
}

RefPtr<const css::CSSValue> computedValueColorScheme(const ComputedStyle& style, const ComputedValueContext&) {
  const ColorSchemeList& c = style.colorScheme();
  if (c.schemes.empty() && !c.only) return kw(Keyword::Normal);
  Vec items;
  for (const auto& n : c.schemes) {
    Keyword k = css::keywordFromName(n.string().toUtf8());
    items.push_back(n == AtomicString("light") || n == AtomicString("dark") ? kw(k) : Ref(css::CSSCustomIdentValue::create(n)));
  }
  if (c.only) items.push_back(kw(Keyword::Only));
  return items.size() == 1 ? items[0] : spaceList(std::move(items));
}

RefPtr<const css::CSSValue> computedValueDynamicRangeLimit(const ComputedStyle& style, const ComputedValueContext&) {
  const DynamicRangeLimit& d = style.dynamicRangeLimit();
  if (d.noLimit == 1) return kw(Keyword::NoLimit);
  if (d.standard == 1) return kw(Keyword::Standard);
  if (d.constrained == 1) return kw(Keyword::Constrained);
  Vec items;
  auto part = [&](Keyword k, float v) {
    if (v > 0) items.push_back(spaceList({kw(k), css::CSSNumericValue::create(v * 100, css::Unit::Percentage)}));
  };
  part(Keyword::Standard, d.standard);
  part(Keyword::Constrained, d.constrained);
  part(Keyword::NoLimit, d.noLimit);
  return css::CSSFunctionValue::createNamed(String("dynamic-range-limit-mix"), std::move(items));
}

}  // namespace web::style
