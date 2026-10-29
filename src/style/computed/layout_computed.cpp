// Computed-value serializers of the layout group (CSSOM §9, docs/design/style.md §5): lists, counters, content, quotes,
// box alignment, grid, anchors and containers. Created by w0-style with the seed list-style-type field; owned by
// props-layout. They return the value Chrome's getComputedStyle prints for the typed field.
#include "style/computed/computed_value.h"
#include "style/types/anchor.h"
#include "style/types/content.h"
#include "style/types/counters.h"
#include "style/types/flex.h"
#include "style/types/grid.h"

namespace web::style {

namespace {

using css::CSSValue;
using css::Keyword;
using ValuePtr = RefPtr<const CSSValue>;

ValuePtr kw(Keyword k) { return css::CSSKeywordValue::get(k); }
ValuePtr spaceList(css::CSSValueVector v) {
  if (v.size() == 1) return v[0];
  return css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(v));
}
ValuePtr commaList(css::CSSValueVector v) {
  if (v.size() == 1) return v[0];
  return css::CSSValueList::create(css::CSSValueList::Separator::Comma, std::move(v));
}
ValuePtr keywordsValue(const std::vector<Keyword>& ks) {
  css::CSSValueVector v;
  for (Keyword k : ks) v.push_back(kw(k));
  return spaceList(std::move(v));
}
ValuePtr identsValue(const std::vector<AtomicString>& names, Keyword emptyKeyword, bool comma) {
  if (names.empty()) return kw(emptyKeyword);
  css::CSSValueVector v;
  for (const auto& n : names) v.push_back(css::CSSCustomIdentValue::create(n));
  return comma ? commaList(std::move(v)) : spaceList(std::move(v));
}

ValuePtr counterValue(const CounterDirectives& d) {
  if (d.items.empty()) return kw(Keyword::None);
  css::CSSValueVector v;
  for (const auto& c : d.items) {
    v.push_back(css::CSSCustomIdentValue::create(c.name));
    v.push_back(css::CSSNumericValue::create(c.value, css::Unit::Integer));
  }
  return spaceList(std::move(v));
}

// --- Grid ----------------------------------------------------------------------------------------------------------

ValuePtr breadthValue(const GridTrackBreadth& b, const ComputedValueContext& ctx) {
  switch (b.kind) {
    case GridTrackBreadth::Kind::Auto: return kw(Keyword::Auto);
    case GridTrackBreadth::Kind::MinContent: return kw(Keyword::MinContent);
    case GridTrackBreadth::Kind::MaxContent: return kw(Keyword::MaxContent);
    case GridTrackBreadth::Kind::Flex: return css::CSSNumericValue::create(b.flex, css::Unit::Fr);
    case GridTrackBreadth::Kind::Length: return computedLength(b.length, ctx);
  }
  return kw(Keyword::Auto);
}

ValuePtr trackSizeValue(const GridTrackSize& t, const ComputedValueContext& ctx) {
  if (t.kind == GridTrackSize::Kind::FitContent)
    return css::CSSFunctionValue::create(css::FunctionName::FitContent, {computedLength(t.fitContentLimit, ctx)});
  if (t.kind == GridTrackSize::Kind::Breadth) return breadthValue(t.max.isFlex() ? t.max : t.min, ctx);
  return css::CSSFunctionValue::create(css::FunctionName::Minmax, {breadthValue(t.min, ctx), breadthValue(t.max, ctx)});
}

css::CSSValueVector entryValues(const std::vector<GridTrackEntry>& entries, const ComputedValueContext& ctx) {
  css::CSSValueVector out;
  for (const GridTrackEntry& e : entries) {
    switch (e.kind) {
      case GridTrackEntry::Kind::Track: out.push_back(trackSizeValue(e.size, ctx)); break;
      case GridTrackEntry::Kind::Names: out.push_back(css::CSSGridLineNamesValue::create(e.names)); break;
      case GridTrackEntry::Kind::Repeat: {
        if (!e.repeat) break;
        auto mode = e.repeat->mode == GridRepeat::Mode::AutoFill   ? css::CSSGridRepeatValue::Mode::AutoFill
                    : e.repeat->mode == GridRepeat::Mode::AutoFit ? css::CSSGridRepeatValue::Mode::AutoFit
                                                                  : css::CSSGridRepeatValue::Mode::Count;
        out.push_back(css::CSSGridRepeatValue::create(
            mode, e.repeat->count,
            css::CSSValueList::create(css::CSSValueList::Separator::Space, entryValues(e.repeat->entries, ctx))));
        break;
      }
    }
  }
  return out;
}

ValuePtr trackListValue(const GridTrackList& l, const ComputedValueContext& ctx) {
  if (l.isNone()) return kw(Keyword::None);
  css::CSSValueVector v;
  if (l.subgrid) v.push_back(kw(Keyword::Subgrid));
  for (auto& e : entryValues(l.entries, ctx)) v.push_back(e);
  return spaceList(std::move(v));
}

ValuePtr positionValue(const GridPosition& p) {
  using T = GridPosition::Type;
  switch (p.type) {
    case T::Auto: return kw(Keyword::Auto);
    case T::NamedGridArea: return css::CSSCustomIdentValue::create(p.name);
    case T::Explicit: {
      css::CSSValueVector v{css::CSSNumericValue::create(p.integer, css::Unit::Integer)};
      if (!p.name.isNull()) v.push_back(css::CSSCustomIdentValue::create(p.name));
      return spaceList(std::move(v));
    }
    case T::Span: {
      css::CSSValueVector v{kw(Keyword::Span)};
      if (p.integer != 1 || p.name.isNull()) v.push_back(css::CSSNumericValue::create(p.integer, css::Unit::Integer));
      if (!p.name.isNull()) v.push_back(css::CSSCustomIdentValue::create(p.name));
      return spaceList(std::move(v));
    }
  }
  return kw(Keyword::Auto);
}

}  // namespace

// list-style-type (Lists 3 §3.1).
ValuePtr computedValueListStyleType(const ComputedStyle& style, const ComputedValueContext&) {
  return listStyleTypeValue(style.listStyleType());
}

ValuePtr computedValueListStyleImage(const ComputedStyle& style, const ComputedValueContext&) {
  if (style.listStyleImage()) return computedImage(style.listStyleImage().get());
  return computedStoredValue(style.listStyleImageValue());
}

// Chrome prints `stretch` for the stretch keyword in flex-basis.
ValuePtr computedValueFlexBasis(const ComputedStyle& style, const ComputedValueContext& ctx) {
  if (style.flexBasis().type() == Length::Type::Stretch) return kw(Keyword::Stretch);
  return computedLength(style.flexBasis(), ctx);
}

ValuePtr computedValueContent(const ComputedStyle& style, const ComputedValueContext&) {
  return computedStoredValue(style.content());
}

ValuePtr computedValueCounterReset(const ComputedStyle& style, const ComputedValueContext&) { return counterValue(style.counterReset()); }
ValuePtr computedValueCounterIncrement(const ComputedStyle& style, const ComputedValueContext&) { return counterValue(style.counterIncrement()); }
ValuePtr computedValueCounterSet(const ComputedStyle& style, const ComputedValueContext&) { return counterValue(style.counterSet()); }

ValuePtr computedValueQuotes(const ComputedStyle& style, const ComputedValueContext&) {
  const QuotesData& q = style.quotes();
  if (q.mode == QuotesData::Mode::Auto) return kw(Keyword::Auto);
  if (q.mode == QuotesData::Mode::None || q.pairs.empty()) return kw(Keyword::None);
  css::CSSValueVector v;
  for (const auto& p : q.pairs) {
    v.push_back(css::CSSStringValue::create(p.first));
    v.push_back(css::CSSStringValue::create(p.second));
  }
  return spaceList(std::move(v));
}

ValuePtr computedValueBorderSpacing(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const LengthSize& s = style.borderSpacing();
  return css::CSSPairValue::create(computedLength(s.width, ctx), computedLength(s.height, ctx), true);
}

ValuePtr computedValuePage(const ComputedStyle& style, const ComputedValueContext&) {
  return style.page().isNull() ? kw(Keyword::Auto) : ValuePtr(css::CSSCustomIdentValue::create(style.page()));
}

ValuePtr computedValueWebkitBoxOrient(const ComputedStyle& style, const ComputedValueContext&) {
  return kw(style.boxOrient() == EBoxOrient::Vertical ? Keyword::Vertical : Keyword::Horizontal);
}

ValuePtr computedValueAlignContent(const ComputedStyle& s, const ComputedValueContext&) { return keywordsValue(contentAlignmentKeywords(s.alignContent())); }
ValuePtr computedValueJustifyContent(const ComputedStyle& s, const ComputedValueContext&) { return keywordsValue(contentAlignmentKeywords(s.justifyContent())); }
ValuePtr computedValueAlignItems(const ComputedStyle& s, const ComputedValueContext&) { return keywordsValue(selfAlignmentKeywords(s.alignItems())); }
ValuePtr computedValueJustifyItems(const ComputedStyle& s, const ComputedValueContext&) { return keywordsValue(selfAlignmentKeywords(s.justifyItems())); }
ValuePtr computedValueAlignSelf(const ComputedStyle& s, const ComputedValueContext&) { return keywordsValue(selfAlignmentKeywords(s.alignSelf())); }
ValuePtr computedValueJustifySelf(const ComputedStyle& s, const ComputedValueContext&) { return keywordsValue(selfAlignmentKeywords(s.justifySelf())); }

ValuePtr computedValueGridTemplateColumns(const ComputedStyle& s, const ComputedValueContext& c) { return trackListValue(s.gridTemplateColumns(), c); }
ValuePtr computedValueGridTemplateRows(const ComputedStyle& s, const ComputedValueContext& c) { return trackListValue(s.gridTemplateRows(), c); }

namespace {
ValuePtr autoTracksValue(const GridTrackSizes& sizes, const ComputedValueContext& ctx) {
  css::CSSValueVector v;
  for (const GridTrackSize& t : sizes) v.push_back(trackSizeValue(t, ctx));
  return spaceList(std::move(v));
}
}  // namespace

ValuePtr computedValueGridAutoColumns(const ComputedStyle& s, const ComputedValueContext& c) { return autoTracksValue(s.gridAutoColumns(), c); }
ValuePtr computedValueGridAutoRows(const ComputedStyle& s, const ComputedValueContext& c) { return autoTracksValue(s.gridAutoRows(), c); }

// grid-auto-flow: Chrome omits the default `row` next to `dense`.
ValuePtr computedValueGridAutoFlow(const ComputedStyle& style, const ComputedValueContext&) {
  switch (style.gridAutoFlow()) {
    case GridAutoFlow::Row: return kw(Keyword::Row);
    case GridAutoFlow::Column: return kw(Keyword::Column);
    case GridAutoFlow::RowDense: return kw(Keyword::Dense);
    case GridAutoFlow::ColumnDense: return spaceList({kw(Keyword::Column), kw(Keyword::Dense)});
  }
  return kw(Keyword::Row);
}

ValuePtr computedValueGridTemplateAreas(const ComputedStyle& style, const ComputedValueContext&) {
  const GridTemplateAreas& a = style.gridTemplateAreas();
  return a.value ? ValuePtr(a.value) : kw(Keyword::None);
}

ValuePtr computedValueGridRowStart(const ComputedStyle& s, const ComputedValueContext&) { return positionValue(s.gridRowStart()); }
ValuePtr computedValueGridRowEnd(const ComputedStyle& s, const ComputedValueContext&) { return positionValue(s.gridRowEnd()); }
ValuePtr computedValueGridColumnStart(const ComputedStyle& s, const ComputedValueContext&) { return positionValue(s.gridColumnStart()); }
ValuePtr computedValueGridColumnEnd(const ComputedStyle& s, const ComputedValueContext&) { return positionValue(s.gridColumnEnd()); }

ValuePtr computedValueAnchorName(const ComputedStyle& s, const ComputedValueContext&) {
  return identsValue(s.anchorName(), Keyword::None, true);
}

ValuePtr computedValueAnchorScope(const ComputedStyle& style, const ComputedValueContext&) {
  const AnchorScope& a = style.anchorScope();
  if (a.mode == AnchorScope::Mode::All) return kw(Keyword::All);
  return identsValue(a.mode == AnchorScope::Mode::Names ? a.names : std::vector<AtomicString>{}, Keyword::None, true);
}

ValuePtr computedValuePositionAnchor(const ComputedStyle& style, const ComputedValueContext&) {
  const PositionAnchor& a = style.positionAnchor();
  switch (a.kind) {
    case PositionAnchor::Kind::Normal: return kw(Keyword::Normal);
    case PositionAnchor::Kind::Auto: return kw(Keyword::Auto);
    case PositionAnchor::Kind::None: return kw(Keyword::None);
    case PositionAnchor::Kind::Named: return css::CSSCustomIdentValue::create(a.name);
  }
  return kw(Keyword::Normal);
}

ValuePtr computedValuePositionArea(const ComputedStyle& style, const ComputedValueContext&) {
  return keywordsValue(style.positionArea().keywords(true));
}

ValuePtr computedValuePositionTryFallbacks(const ComputedStyle& style, const ComputedValueContext&) {
  const auto& list = style.positionTryFallbacks();
  if (list.empty()) return kw(Keyword::None);
  css::CSSValueVector items;
  for (const PositionTryFallback& f : list) {
    if (!f.area.isNone()) {
      items.push_back(keywordsValue(f.area.keywords(true)));
      continue;
    }
    css::CSSValueVector parts;
    if (!f.ruleName.isNull()) parts.push_back(css::CSSCustomIdentValue::create(f.ruleName));
    for (Keyword k : f.tactics) parts.push_back(kw(k));
    items.push_back(spaceList(std::move(parts)));
  }
  return commaList(std::move(items));
}

ValuePtr computedValuePositionTryOrder(const ComputedStyle& style, const ComputedValueContext&) {
  switch (style.positionTryOrder()) {
    case PositionTryOrder::MostWidth: return kw(Keyword::MostWidth);
    case PositionTryOrder::MostHeight: return kw(Keyword::MostHeight);
    case PositionTryOrder::MostBlockSize: return kw(Keyword::MostBlockSize);
    case PositionTryOrder::MostInlineSize: return kw(Keyword::MostInlineSize);
    case PositionTryOrder::Normal: break;
  }
  return kw(Keyword::Normal);
}

ValuePtr computedValuePositionVisibility(const ComputedStyle& style, const ComputedValueContext&) {
  uint8_t f = style.positionVisibility();
  std::vector<Keyword> ks;
  if (f & kPositionVisibilityAnchorsVisible) ks.push_back(Keyword::AnchorsVisible);
  if (f & kPositionVisibilityNoOverflow) ks.push_back(Keyword::NoOverflow);
  return ks.empty() ? kw(Keyword::Always) : keywordsValue(ks);
}

ValuePtr computedValueContainerType(const ComputedStyle& style, const ComputedValueContext&) {
  uint8_t f = style.containerType();
  std::vector<Keyword> ks;
  if (f & kContainerTypeSize) ks.push_back(Keyword::Size);
  if (f & kContainerTypeInlineSize) ks.push_back(Keyword::InlineSize);
  if (f & kContainerTypeScrollState) ks.push_back(Keyword::ScrollState);
  return ks.empty() ? kw(Keyword::Normal) : keywordsValue(ks);
}

ValuePtr computedValueContainerName(const ComputedStyle& s, const ComputedValueContext&) {
  return identsValue(s.containerName(), Keyword::None, false);
}

}  // namespace web::style
