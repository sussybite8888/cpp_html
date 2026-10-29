// Computed-value serializers of the box group (CSSOM §9, CSS Display 3 §2, Sizing 3/4, Position 3, Overflow 4,
// Viewport `zoom`), matching Chrome 156's getComputedStyle (tests/probes/props-box-display). Created by w0-style
// with the seed display field; owned by props-box-display. The layout-dependent resolved values (used width, height,
// margins, padding, insets of rendered boxes) come from the ResolvedValueProvider layout installs.
#include <cmath>
#include <vector>

#include "css/values/calc.h"
#include "dom/node_traversal.h"
#include "style/computed/computed_value.h"
#include "style/style_engine.h"
#include "style/types/box.h"

namespace web::style {

namespace {

using css::CSSKeywordValue;
using css::CSSNumericValue;
using css::CSSValueList;

RefPtr<const css::CSSValue> keywordValue(css::Keyword k) { return CSSKeywordValue::get(k); }

RefPtr<const css::CSSValue> spaceList(css::CSSValueVector items) {
  if (items.size() == 1) return items[0];
  return CSSValueList::create(CSSValueList::Separator::Space, std::move(items));
}

// --- display ---------------------------------------------------------------------------------------------------------

bool isMathMLElement(const ComputedValueContext& ctx) {
  static const AtomicString ns("http://www.w3.org/1998/Math/MathML");
  return ctx.element && ctx.element->namespaceURI() == ns;
}

}  // namespace

// Chrome serializes the computed display with the legacy single keyword (`block`, `inline-flex`, ...) and the
// two/three-keyword forms for the display types that have none (`block ruby`, `inline list-item`,
// `flow-root list-item`, `inline flow-root list-item`, `block math` on MathML elements). The StyleAdjuster maps
// EDisplay when it blockifies; the form follows the display it ended with (an inline list item blockified is a plain
// `list-item`).
RefPtr<const css::CSSValue> computedValueDisplay(const ComputedStyle& style, const ComputedValueContext& ctx) {
  using K = css::Keyword;
  const EDisplay d = style.display();
  auto list = [](std::initializer_list<K> ks) {
    css::CSSValueVector items;
    for (K k : ks) items.push_back(keywordValue(k));
    return spaceList(std::move(items));
  };
  switch (style.displayForm()) {
    case EDisplayForm::BlockRuby:
      if (d == EDisplay::Block) return list({K::Block, K::Ruby});
      break;
    case EDisplayForm::BlockMath:
      if (d == EDisplay::Block && isMathMLElement(ctx)) return list({K::Block, K::Math});
      break;
    case EDisplayForm::InlineListItem:
      if (d == EDisplay::Inline || d == EDisplay::InlineBlock) return list({K::Inline, K::ListItem});
      if (d == EDisplay::Block || d == EDisplay::ListItem) return keywordValue(K::ListItem);
      break;
    case EDisplayForm::FlowRootListItem:
      if (d == EDisplay::ListItem || d == EDisplay::Block || d == EDisplay::FlowRoot) return list({K::FlowRoot, K::ListItem});
      break;
    case EDisplayForm::InlineFlowRootListItem:
      if (d == EDisplay::InlineBlock) return list({K::Inline, K::FlowRoot, K::ListItem});
      if (d == EDisplay::Block || d == EDisplay::FlowRoot || d == EDisplay::ListItem) return list({K::FlowRoot, K::ListItem});
      break;
    case EDisplayForm::Canonical:
      break;
  }
  return computedKeyword(keywordFor(d));
}

namespace {

// --- lengths ---------------------------------------------------------------------------------------------------------

enum class Role { Size, Min, Max, Margin, Padding, Inset };

// CSSOM §9 / Blink MinWidthOrMinHeightAuto: the `auto` of min-width / min-height computes to `0px`, except for a
// rendered in-flow flex or grid item (CSS Flexbox 1 §4.5, Grid 1 §6.6), whose automatic minimum size layout derives.
bool isRenderedFlexOrGridItem(const ComputedStyle& style, const ComputedValueContext& ctx) {
  if (!ctx.element || style.display() == EDisplay::None || style.hasOutOfFlowPosition()) return false;
  auto flexOrGrid = [](const ComputedStyle& s) {
    return s.display() == EDisplay::Flex || s.display() == EDisplay::InlineFlex || s.display() == EDisplay::Grid ||
           s.display() == EDisplay::InlineGrid;
  };
  StyleEngine& engine = StyleEngine::from(ctx.element->document());
  // The engine resolves styles on demand for a const element (getComputedStyle holds it non-const).
  dom::Element* self = const_cast<dom::Element*>(ctx.element);
  dom::Element* parent = ctx.pseudo.isNone() ? dom::FlatTreeTraversal::parentElement(*self) : self;
  if (!parent) return false;
  std::shared_ptr<const ComputedStyle> parentStyle = engine.ensureComputedStyle(*parent);
  if (!parentStyle || !flexOrGrid(*parentStyle)) return false;
  // Rendered: no ancestor generates no box (a display:none subtree has no flex items).
  for (dom::Element* e = parent; e; e = dom::FlatTreeTraversal::parentElement(*e)) {
    std::shared_ptr<const ComputedStyle> es = e == parent ? parentStyle : engine.ensureComputedStyle(*e);
    if (!es || es->display() == EDisplay::None) return false;
  }
  return true;
}

// An anchor() / anchor-size() that survives to the computed value (CSS Anchor Positioning 1 §3-§4) is not a length
// Chrome can report: it serializes the function's fallback, else the property's `auto` / `none` / 0px.
RefPtr<const css::CSSValue> anchorFallback(const css::CalcNode& root, const ComputedValueContext& ctx) {
  if ((root.op() != css::CalcOp::Anchor && root.op() != css::CalcOp::AnchorSize) || root.children().size() != 1) return nullptr;
  const css::CalcNode& fb = *root.children()[0];
  if (fb.op() != css::CalcOp::Leaf) return nullptr;
  if (fb.unit() == css::Unit::Px) return computedPixels(static_cast<float>(clampLengthPx(fb.value())), ctx);
  if (fb.unit() == css::Unit::Percentage) return CSSNumericValue::create(fb.value(), css::Unit::Percentage);
  return nullptr;
}

RefPtr<const css::CSSValue> roleDefault(Role role, const ComputedStyle& style, const ComputedValueContext& ctx) {
  switch (role) {
    case Role::Size: case Role::Inset: return keywordValue(css::Keyword::Auto);
    case Role::Min: return isRenderedFlexOrGridItem(style, ctx) ? keywordValue(css::Keyword::Auto) : computedPixels(0, ctx);
    case Role::Max: return keywordValue(css::Keyword::None);
    case Role::Margin: case Role::Padding: return computedPixels(0, ctx);
  }
  return keywordValue(css::Keyword::Auto);
}

RefPtr<const css::CSSValue> boxLength(const Length& l, Role role, const ComputedStyle& style, const ComputedValueContext& ctx) {
  switch (l.type()) {
    case Length::Type::Fixed:
      return computedPixels(static_cast<float>(clampLengthPx(l.value())), ctx);
    case Length::Type::Auto:
      return role == Role::Min ? roleDefault(role, style, ctx) : keywordValue(css::Keyword::Auto);
    case Length::Type::Stretch:
      return keywordValue(css::Keyword::Stretch);  // Chrome 156 reports `stretch` for -webkit-fill-available too
    case Length::Type::Calculated: {
      const CalculationValue& c = l.calculation();
      if (c.hasAnchor() && c.hasExpression()) {
        if (RefPtr<const css::CSSValue> fb = anchorFallback(c.expression(), ctx)) return fb;
        return roleDefault(role, style, ctx);
      }
      return computedLength(l, ctx);
    }
    default:
      return computedLength(l, ctx);
  }
}

}  // namespace

#define BOX_LENGTH_SERIALIZER(Prop, Getter, Role_)                                                                  \
  RefPtr<const css::CSSValue> computedValue##Prop(const ComputedStyle& style, const ComputedValueContext& ctx) {    \
    return boxLength(style.Getter(), Role_, style, ctx);                                                            \
  }
BOX_LENGTH_SERIALIZER(Width, width, Role::Size)
BOX_LENGTH_SERIALIZER(Height, height, Role::Size)
BOX_LENGTH_SERIALIZER(MinWidth, minWidth, Role::Min)
BOX_LENGTH_SERIALIZER(MinHeight, minHeight, Role::Min)
BOX_LENGTH_SERIALIZER(MaxWidth, maxWidth, Role::Max)
BOX_LENGTH_SERIALIZER(MaxHeight, maxHeight, Role::Max)
BOX_LENGTH_SERIALIZER(MarginTop, marginTop, Role::Margin)
BOX_LENGTH_SERIALIZER(MarginRight, marginRight, Role::Margin)
BOX_LENGTH_SERIALIZER(MarginBottom, marginBottom, Role::Margin)
BOX_LENGTH_SERIALIZER(MarginLeft, marginLeft, Role::Margin)
BOX_LENGTH_SERIALIZER(PaddingTop, paddingTop, Role::Padding)
BOX_LENGTH_SERIALIZER(PaddingRight, paddingRight, Role::Padding)
BOX_LENGTH_SERIALIZER(PaddingBottom, paddingBottom, Role::Padding)
BOX_LENGTH_SERIALIZER(PaddingLeft, paddingLeft, Role::Padding)
BOX_LENGTH_SERIALIZER(Top, top, Role::Inset)
BOX_LENGTH_SERIALIZER(Right, right, Role::Inset)
BOX_LENGTH_SERIALIZER(Bottom, bottom, Role::Inset)
BOX_LENGTH_SERIALIZER(Left, left, Role::Inset)
#undef BOX_LENGTH_SERIALIZER

// --- integers, overflow, zoom ----------------------------------------------------------------------------------------

RefPtr<const css::CSSValue> computedValueZIndex(const ComputedStyle& style, const ComputedValueContext&) {
  if (!style.zIndex()) return keywordValue(css::Keyword::Auto);
  return CSSIntegerValue::create(*style.zIndex());
}

RefPtr<const css::CSSValue> computedValueReadingOrder(const ComputedStyle& style, const ComputedValueContext&) {
  // Chrome prints reading-order's computed value like any <number> (six significant digits) although it is an integer.
  return CSSNumericValue::create(style.readingOrder(), css::Unit::Integer);
}

RefPtr<const css::CSSValue> computedValueOverflowX(const ComputedStyle& style, const ComputedValueContext&) {
  return computedKeyword(keywordFor(style.overflowX()));
}

RefPtr<const css::CSSValue> computedValueOverflowY(const ComputedStyle& style, const ComputedValueContext&) {
  return computedKeyword(keywordFor(style.overflowY()));
}

// Chrome reports the specified zoom number (percentages as numbers; `normal`, 0 and unusable values as 1). The
// cascade (StyleResolverState::applyZoom) reads the multiplier applied on top of the parent's effective zoom, which
// differs for `zoom: inherit`.
RefPtr<const css::CSSValue> computedValueZoom(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return CSSNumericValue::create(ctx.forResolvedValue ? style.zoom() : style.zoomFactor(), css::Unit::Number);
}

// --- writing modes -----------------------------------------------------------------------------------------------------------

RefPtr<const css::CSSValue> computedValueWritingMode(const ComputedStyle& style, const ComputedValueContext&) {
  return computedKeyword(keywordFor(style.writingMode()));
}

RefPtr<const css::CSSValue> computedValueUnicodeBidi(const ComputedStyle& style, const ComputedValueContext&) {
  return computedKeyword(keywordFor(style.unicodeBidi()));
}

RefPtr<const css::CSSValue> computedValueTextOrientation(const ComputedStyle& style, const ComputedValueContext&) {
  return computedKeyword(keywordFor(style.textOrientation()));
}

// --- margin-trim, overflow-clip-margin, contain-intrinsic-* -----------------------------------------------------------------

RefPtr<const css::CSSValue> computedValueMarginTrim(const ComputedStyle& style, const ComputedValueContext&) {
  const uint8_t bits = style.marginTrim();
  if (!bits) return keywordValue(css::Keyword::None);
  auto axis = [&](uint8_t startBit, uint8_t endBit, css::Keyword both, css::Keyword start, css::Keyword end,
                  css::CSSValueVector& out) {
    if ((bits & startBit) && (bits & endBit)) out.push_back(keywordValue(both));
    else if (bits & startBit) out.push_back(keywordValue(start));
    else if (bits & endBit) out.push_back(keywordValue(end));
  };
  css::CSSValueVector items;
  axis(MarginTrim::kBlockStart, MarginTrim::kBlockEnd, css::Keyword::Block, css::Keyword::BlockStart,
       css::Keyword::BlockEnd, items);
  axis(MarginTrim::kInlineStart, MarginTrim::kInlineEnd, css::Keyword::Inline, css::Keyword::InlineStart,
       css::Keyword::InlineEnd, items);
  return spaceList(std::move(items));
}

// The visual box is omitted when it is the default padding-box; the length when it is 0 next to another box.
RefPtr<const css::CSSValue> computedValueOverflowClipMargin(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const OverflowClipMargin& m = style.overflowClipMargin();
  css::CSSValueVector items;
  if (m.box == EVisualBox::ContentBox) items.push_back(keywordValue(css::Keyword::ContentBox));
  else if (m.box == EVisualBox::BorderBox) items.push_back(keywordValue(css::Keyword::BorderBox));
  if (m.length != 0 || m.box == EVisualBox::PaddingBox) items.push_back(computedPixels(m.length, ctx));
  return spaceList(std::move(items));
}

namespace {

// CSS Sizing 4 §5.2 (Chrome): `content-visibility: auto` makes the remembered-size `auto` implicit.
RefPtr<const css::CSSValue> containIntrinsic(const ComputedStyle& style, const ContainIntrinsicSize& size,
                                             const ComputedValueContext& ctx) {
  css::CSSValueVector items;
  if (size.hasAuto || style.contentVisibility() == EContentVisibility::Auto) items.push_back(keywordValue(css::Keyword::Auto));
  items.push_back(size.length.isFixed() ? computedPixels(size.length.value(), ctx) : keywordValue(css::Keyword::None));
  return spaceList(std::move(items));
}

}  // namespace

RefPtr<const css::CSSValue> computedValueContainIntrinsicWidth(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return containIntrinsic(style, style.containIntrinsicWidth(), ctx);
}

RefPtr<const css::CSSValue> computedValueContainIntrinsicHeight(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return containIntrinsic(style, style.containIntrinsicHeight(), ctx);
}

}  // namespace web::style
