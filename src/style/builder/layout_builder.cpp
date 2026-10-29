// Custom appliers of the layout group (docs/design/style.md §5): lists and counters (CSS Lists 3), content and quotes
// (CSS Content 3), box alignment (CSS Box Alignment 3), grid (CSS Grid 2), anchor positioning (CSS Anchor
// Positioning 1), containers (CSS Conditional 5), border-spacing and page. Created by w0-style with the seed
// list-style-type field; owned by props-layout. Values reaching an applier already passed the parsers of
// css/properties/layout_parsers.cpp, so unexpected shapes can only come from UA code and fall back to the initial value.
#include <cmath>

#include "style/builder/converters.h"
#include "style/style_resolver.h"
#include "style/types/anchor.h"
#include "style/types/content.h"
#include "style/types/counters.h"
#include "style/types/flex.h"
#include "style/types/grid.h"
#include "style/types/image.h"

namespace web::style::builder {

namespace {

using css::CSSValue;
using css::Keyword;

// The items of a value that may be a single item or a list.
std::vector<const CSSValue*> itemsOf(const CSSValue& v) {
  std::vector<const CSSValue*> out;
  if (v.is<css::CSSValueList>()) {
    for (const auto& i : v.to<css::CSSValueList>().items())
      if (i) out.push_back(i.get());
  } else {
    out.push_back(&v);
  }
  return out;
}

void collectStrings(const CSSValue& v, std::vector<String>& out, int depth = 0) {
  if (depth > 4) return;
  if (v.is<css::CSSStringValue>()) out.push_back(v.to<css::CSSStringValue>().value());
  else if (v.is<css::CSSValueList>())
    for (const auto& i : v.to<css::CSSValueList>().items())
      if (i) collectStrings(*i, out, depth + 1);
  if (v.is<css::CSSPairValue>()) {
    collectStrings(v.to<css::CSSPairValue>().first(), out, depth + 1);
    collectStrings(v.to<css::CSSPairValue>().second(), out, depth + 1);
  }
}

std::vector<AtomicString> identList(const CSSValue& v) {
  std::vector<AtomicString> out;
  if (v.isKeyword(Keyword::None)) return out;
  for (const CSSValue* i : itemsOf(v))
    if (i->is<css::CSSCustomIdentValue>()) out.push_back(i->to<css::CSSCustomIdentValue>().value());
  return out;
}

}  // namespace

// list-style-type: <counter-style> | <string> | none (Lists 3 §3.1).
void applyValueListStyleType(StyleResolverState& s, const css::CSSValue& v) {
  s.style().setListStyleType(listStyleTypeFromValue(v));
}

// list-style-image: <image> | none. The computed <image> is a StyleImage when the image factory is installed; the
// generic computed value (URLs resolved) is kept alongside for getComputedStyle.
void applyValueListStyleImage(StyleResolverState& s, const css::CSSValue& v) {
  if (keywordOf(v) == css::Keyword::None) {
    s.style().setListStyleImage(nullptr);
    s.style().setListStyleImageValue(StyleValueRef());
    return;
  }
  s.style().setListStyleImage(styleImageFor(s, v));
  s.style().setListStyleImageValue(StyleValueRef(computeGenericValue(s, v)));
}

// flex-basis: content | <'width'> (Flexbox 1 §7.2.3).
void applyValueFlexBasis(StyleResolverState& s, const css::CSSValue& v) {
  Length l = convertLengthSizing(s, v);
  if (s.takeComputedValueInvalid()) l = Length::autoLength();
  s.style().setFlexBasis(std::move(l));
}

// --- Counters (Lists 3 §4.3) ---------------------------------------------------------------------------------------

namespace {
CounterDirectives counterDirectives(StyleResolverState& s, const CSSValue& v) {
  CounterDirectives out;
  if (v.isKeyword(Keyword::None)) return out;
  std::vector<const CSSValue*> items = itemsOf(v);
  for (size_t i = 0; i + 1 < items.size(); i += 2) {
    if (!items[i]->is<css::CSSCustomIdentValue>()) continue;
    out.items.push_back({items[i]->to<css::CSSCustomIdentValue>().value(), convertInteger(s, *items[i + 1])});
  }
  return out;
}
}  // namespace

void applyValueCounterReset(StyleResolverState& s, const CSSValue& v) { s.style().setCounterReset(counterDirectives(s, v)); }
void applyValueCounterIncrement(StyleResolverState& s, const CSSValue& v) { s.style().setCounterIncrement(counterDirectives(s, v)); }
void applyValueCounterSet(StyleResolverState& s, const CSSValue& v) { s.style().setCounterSet(counterDirectives(s, v)); }

// --- content, quotes (Content 3 §2-§3) -------------------------------------------------------------------------------

namespace {

// Appends `item`, concatenating adjacent strings and dropping empty ones (Chrome's computed content).
void appendContentItem(std::vector<ContentItem>& list, ContentItem item) {
  if (item.kind == ContentItem::Kind::Text) {
    if (item.text.isEmpty()) return;
    if (!list.empty() && list.back().kind == ContentItem::Kind::Text) {
      list.back().text = list.back().text + item.text;
      return;
    }
  }
  list.push_back(std::move(item));
}

void convertContentList(StyleResolverState& s, const CSSValue& v, std::vector<ContentItem>& list, bool mergeText = true) {
  using K = ContentItem::Kind;
  for (const CSSValue* item : itemsOf(v)) {
    ContentItem it;
    if (item->is<css::CSSStringValue>()) {
      it.kind = K::Text;
      it.text = item->to<css::CSSStringValue>().value();
    } else if (item->is<css::CSSFunctionValue>() &&
               (item->to<css::CSSFunctionValue>().name() == css::FunctionName::Counter ||
                item->to<css::CSSFunctionValue>().name() == css::FunctionName::Counters)) {
      const auto& f = item->to<css::CSSFunctionValue>();
      it.kind = f.name() == css::FunctionName::Counters ? K::Counters : K::Counter;
      const auto& args = f.items();
      size_t next = 1;
      if (!args.empty() && args[0]->is<css::CSSCustomIdentValue>()) it.counterName = args[0]->to<css::CSSCustomIdentValue>().value();
      if (it.kind == K::Counters && args.size() > 1 && args[1]->is<css::CSSStringValue>()) {
        it.text = args[1]->to<css::CSSStringValue>().value();
        next = 2;
      }
      if (args.size() > next) {
        it.counterStyle = listStyleTypeFromValue(*args[next]);
        it.hasCounterStyle = true;
      } else {
        it.counterStyle = ListStyleType::counterStyle("decimal");
      }
    } else if (item->is<css::CSSKeywordValue>()) {
      switch (item->to<css::CSSKeywordValue>().keyword()) {
        case Keyword::OpenQuote: it.kind = K::OpenQuote; break;
        case Keyword::CloseQuote: it.kind = K::CloseQuote; break;
        case Keyword::NoOpenQuote: it.kind = K::NoOpenQuote; break;
        case Keyword::NoCloseQuote: it.kind = K::NoCloseQuote; break;
        default: continue;
      }
    } else {
      it.kind = K::Image;
      it.image = styleImageFor(s, *item);
      it.imageValue = computeGenericValue(s, *item);
    }
    if (mergeText) appendContentItem(list, std::move(it));
    else list.push_back(std::move(it));
  }
}

}  // namespace

void applyValueContent(StyleResolverState& s, const CSSValue& v) {
  ContentData data;
  if (v.isKeyword(Keyword::Normal)) {
    data.mode = ContentData::Mode::Normal;
  } else if (v.isKeyword(Keyword::None)) {
    data.mode = ContentData::Mode::None;
  } else {
    data.mode = ContentData::Mode::Items;
    const CSSValue* main = &v;
    if (v.is<css::CSSValueList>() && v.to<css::CSSValueList>().separator() == css::CSSValueList::Separator::Slash &&
        v.to<css::CSSValueList>().size() == 2) {
      main = v.to<css::CSSValueList>().items()[0].get();
      convertContentList(s, *v.to<css::CSSValueList>().items()[1], data.altItems, false);
      data.hasAlt = true;
      if (data.altItems.empty()) {   // an empty alt text is kept (`/ ""`)
        ContentItem empty;
        data.altItems.push_back(empty);
      }
    }
    convertContentList(s, *main, data.items);
    if (data.items.empty()) data.items.push_back(ContentItem{});   // all strings were empty: Chrome keeps `""`
  }
  s.style().setContent(StyleValueRef(contentValue(data)));
  s.style().setContentData(std::move(data));
}

void applyValueQuotes(StyleResolverState& s, const CSSValue& v) {
  QuotesData q;
  if (v.isKeyword(Keyword::None)) {
    q.mode = QuotesData::Mode::None;
  } else if (!v.isKeyword(Keyword::Auto)) {
    q.mode = QuotesData::Mode::Pairs;
    std::vector<String> strings;
    collectStrings(v, strings);
    for (size_t i = 0; i + 1 < strings.size(); i += 2) q.pairs.emplace_back(strings[i], strings[i + 1]);
  }
  s.style().setQuotes(std::move(q));
}

// --- Tables, page, -webkit-box ---------------------------------------------------------------------------------------

void applyValueBorderSpacing(StyleResolverState& s, const CSSValue& v) {
  if (v.is<css::CSSPairValue>()) {
    const auto& p = v.to<css::CSSPairValue>();
    Length h = convertLength(s, p.first()), vt = convertLength(s, p.second());
    s.style().setBorderSpacing(LengthSize{h, vt});
  } else {
    Length l = convertLength(s, v);
    s.style().setBorderSpacing(LengthSize{l, l});
  }
}

void applyValuePage(StyleResolverState& s, const CSSValue& v) {
  s.style().setPage(v.is<css::CSSCustomIdentValue>() ? v.to<css::CSSCustomIdentValue>().value() : AtomicString());
}

// -webkit-box-orient: horizontal | vertical | inline-axis | block-axis (the last two are aliases).
void applyValueWebkitBoxOrient(StyleResolverState& s, const CSSValue& v) {
  Keyword k = keywordOf(v);
  s.style().setBoxOrient(k == Keyword::Vertical || k == Keyword::BlockAxis ? EBoxOrient::Vertical : EBoxOrient::Horizontal);
}

// --- Box alignment (Align 3 §4-§6) ---------------------------------------------------------------------------------

namespace {
SelfAlignment selfAlignment(const CSSValue& v, SelfAlignment fallback) {
  return selfAlignmentFromKeywords(alignmentKeywords(v)).value_or(fallback);
}
ContentAlignment contentAlignment(const CSSValue& v) {
  return contentAlignmentFromKeywords(alignmentKeywords(v)).value_or(ContentAlignment());
}
}  // namespace

void applyValueAlignContent(StyleResolverState& s, const CSSValue& v) { s.style().setAlignContent(contentAlignment(v)); }
void applyValueJustifyContent(StyleResolverState& s, const CSSValue& v) { s.style().setJustifyContent(contentAlignment(v)); }
void applyValueAlignItems(StyleResolverState& s, const CSSValue& v) {
  s.style().setAlignItems(selfAlignment(v, SelfAlignment::of(ItemPosition::Normal)));
}
void applyValueJustifyItems(StyleResolverState& s, const CSSValue& v) {
  s.style().setJustifyItems(selfAlignment(v, SelfAlignment::of(ItemPosition::Legacy)));
}
void applyValueAlignSelf(StyleResolverState& s, const CSSValue& v) {
  s.style().setAlignSelf(selfAlignment(v, SelfAlignment::of(ItemPosition::Auto)));
}
void applyValueJustifySelf(StyleResolverState& s, const CSSValue& v) {
  s.style().setJustifySelf(selfAlignment(v, SelfAlignment::of(ItemPosition::Auto)));
}

// --- Grid (Grid 2 §7-§8) -------------------------------------------------------------------------------------------

namespace {

GridTrackBreadth trackBreadth(StyleResolverState& s, const CSSValue& v) {
  if (v.is<css::CSSNumericValue>() && v.to<css::CSSNumericValue>().unit() == css::Unit::Fr)
    return GridTrackBreadth::fromFlex(static_cast<float>(v.to<css::CSSNumericValue>().value()));
  switch (keywordOf(v)) {
    case Keyword::Auto: return GridTrackBreadth::keyword(GridTrackBreadth::Kind::Auto);
    case Keyword::MinContent: return GridTrackBreadth::keyword(GridTrackBreadth::Kind::MinContent);
    case Keyword::MaxContent: return GridTrackBreadth::keyword(GridTrackBreadth::Kind::MaxContent);
    default: return GridTrackBreadth::fromLength(convertLength(s, v));
  }
}

GridTrackSize trackSize(StyleResolverState& s, const CSSValue& v) {
  if (v.is<css::CSSFunctionValue>()) {
    const auto& f = v.to<css::CSSFunctionValue>();
    if (f.name() == css::FunctionName::Minmax && f.items().size() == 2)
      return GridTrackSize::minmax(trackBreadth(s, *f.items()[0]), trackBreadth(s, *f.items()[1]));
    if (f.name() == css::FunctionName::FitContent && f.items().size() == 1)
      return GridTrackSize::fitContent(convertLength(s, *f.items()[0]));
  }
  return GridTrackSize::breadth(trackBreadth(s, v));
}

std::vector<GridTrackEntry> trackEntries(StyleResolverState& s, const std::vector<const CSSValue*>& items, int depth) {
  std::vector<GridTrackEntry> out;
  for (const CSSValue* item : items) {
    GridTrackEntry e;
    if (item->isKeyword(Keyword::Subgrid)) continue;
    if (item->is<css::CSSGridLineNamesValue>()) {
      e.kind = GridTrackEntry::Kind::Names;
      e.names = item->to<css::CSSGridLineNamesValue>().names();
    } else if (item->is<css::CSSGridRepeatValue>() && depth < 2) {
      const auto& r = item->to<css::CSSGridRepeatValue>();
      auto repeat = std::make_shared<GridRepeat>();
      repeat->mode = r.mode() == css::CSSGridRepeatValue::Mode::AutoFill   ? GridRepeat::Mode::AutoFill
                     : r.mode() == css::CSSGridRepeatValue::Mode::AutoFit ? GridRepeat::Mode::AutoFit
                                                                          : GridRepeat::Mode::Count;
      repeat->count = std::clamp(r.count(), 1, kGridMaxTracks);
      repeat->entries = trackEntries(s, itemsOf(r.tracks()), depth + 1);
      e.kind = GridTrackEntry::Kind::Repeat;
      e.repeat = std::move(repeat);
    } else {
      e.kind = GridTrackEntry::Kind::Track;
      e.size = trackSize(s, *item);
    }
    out.push_back(std::move(e));
  }
  return out;
}

GridTrackList trackList(StyleResolverState& s, const CSSValue& v) {
  GridTrackList list;
  if (v.isKeyword(Keyword::None)) return list;
  std::vector<const CSSValue*> items = itemsOf(v);
  list.subgrid = !items.empty() && items[0]->isKeyword(Keyword::Subgrid);
  list.entries = trackEntries(s, items, 0);
  return list;
}

GridTrackSizes autoTracks(StyleResolverState& s, const CSSValue& v) {
  GridTrackSizes out;
  for (const CSSValue* i : itemsOf(v)) out.push_back(trackSize(s, *i));
  if (out.empty()) out.push_back(GridTrackSize());
  return out;
}

GridPosition gridPosition(StyleResolverState& s, const CSSValue& v) {
  auto clampLine = [](int n) { return std::clamp(n, -kGridMaxPosition, kGridMaxPosition); };
  if (v.isKeyword(Keyword::Auto)) return GridPosition();
  if (v.is<css::CSSCustomIdentValue>()) return GridPosition::area(v.to<css::CSSCustomIdentValue>().value());
  std::vector<const CSSValue*> items = itemsOf(v);
  bool span = false;
  int n = 0;
  bool haveInt = false;
  AtomicString name;
  for (const CSSValue* i : items) {
    if (i->isKeyword(Keyword::Span)) span = true;
    else if (i->is<css::CSSCustomIdentValue>()) name = i->to<css::CSSCustomIdentValue>().value();
    else {
      n = convertInteger(s, *i);
      haveInt = true;
    }
  }
  if (span) return GridPosition::span(haveInt ? clampLine(std::max(n, 1)) : 1, name);
  if (!haveInt) return GridPosition::area(name);
  return GridPosition::line(clampLine(n), name);
}

}  // namespace

void applyValueGridTemplateColumns(StyleResolverState& s, const CSSValue& v) { s.style().setGridTemplateColumns(trackList(s, v)); }
void applyValueGridTemplateRows(StyleResolverState& s, const CSSValue& v) { s.style().setGridTemplateRows(trackList(s, v)); }
void applyValueGridAutoColumns(StyleResolverState& s, const CSSValue& v) { s.style().setGridAutoColumns(autoTracks(s, v)); }
void applyValueGridAutoRows(StyleResolverState& s, const CSSValue& v) { s.style().setGridAutoRows(autoTracks(s, v)); }

void applyValueGridAutoFlow(StyleResolverState& s, const CSSValue& v) {
  bool column = false, dense = false;
  for (const CSSValue* i : itemsOf(v)) {
    column |= i->isKeyword(Keyword::Column);
    dense |= i->isKeyword(Keyword::Dense);
  }
  s.style().setGridAutoFlow(column ? (dense ? GridAutoFlow::ColumnDense : GridAutoFlow::Column)
                                   : (dense ? GridAutoFlow::RowDense : GridAutoFlow::Row));
}

void applyValueGridTemplateAreas(StyleResolverState& s, const CSSValue& v) {
  GridTemplateAreas a;
  if (v.is<css::CSSGridTemplateAreasValue>()) a.value = RefPtr<const css::CSSGridTemplateAreasValue>(&v.to<css::CSSGridTemplateAreasValue>());
  s.style().setGridTemplateAreas(std::move(a));
}

void applyValueGridRowStart(StyleResolverState& s, const CSSValue& v) { s.style().setGridRowStart(gridPosition(s, v)); }
void applyValueGridRowEnd(StyleResolverState& s, const CSSValue& v) { s.style().setGridRowEnd(gridPosition(s, v)); }
void applyValueGridColumnStart(StyleResolverState& s, const CSSValue& v) { s.style().setGridColumnStart(gridPosition(s, v)); }
void applyValueGridColumnEnd(StyleResolverState& s, const CSSValue& v) { s.style().setGridColumnEnd(gridPosition(s, v)); }

// --- Anchor positioning, containers ----------------------------------------------------------------------------------

void applyValueAnchorName(StyleResolverState& s, const CSSValue& v) { s.style().setAnchorName(identList(v)); }

void applyValueAnchorScope(StyleResolverState& s, const CSSValue& v) {
  AnchorScope a;
  if (v.isKeyword(Keyword::All)) {
    a.mode = AnchorScope::Mode::All;
  } else if (!v.isKeyword(Keyword::None)) {
    a.mode = AnchorScope::Mode::Names;
    a.names = identList(v);
  }
  s.style().setAnchorScope(std::move(a));
}

void applyValuePositionAnchor(StyleResolverState& s, const CSSValue& v) {
  PositionAnchor a;
  if (v.is<css::CSSCustomIdentValue>()) {
    a.kind = PositionAnchor::Kind::Named;
    a.name = v.to<css::CSSCustomIdentValue>().value();
  } else if (v.isKeyword(Keyword::Auto)) {
    a.kind = PositionAnchor::Kind::Auto;
  } else if (v.isKeyword(Keyword::None)) {
    a.kind = PositionAnchor::Kind::None;
  }
  s.style().setPositionAnchor(std::move(a));
}

namespace {
std::vector<Keyword> keywordsOf(const CSSValue& v) {
  std::vector<Keyword> out;
  for (const CSSValue* i : itemsOf(v))
    if (i->is<css::CSSKeywordValue>()) out.push_back(i->to<css::CSSKeywordValue>().keyword());
  return out;
}
bool isTacticKeyword(Keyword k) {
  return k == Keyword::FlipBlock || k == Keyword::FlipInline || k == Keyword::FlipStart || k == Keyword::FlipX ||
         k == Keyword::FlipY;
}
}  // namespace

void applyValuePositionArea(StyleResolverState& s, const CSSValue& v) {
  s.style().setPositionArea(PositionArea::fromKeywords(keywordsOf(v)));
}

void applyValuePositionTryFallbacks(StyleResolverState& s, const CSSValue& v) {
  std::vector<PositionTryFallback> out;
  if (!v.isKeyword(Keyword::None)) {
    std::vector<const CSSValue*> entries;
    if (v.is<css::CSSValueList>() && v.to<css::CSSValueList>().separator() == css::CSSValueList::Separator::Comma) {
      for (const auto& i : v.to<css::CSSValueList>().items()) entries.push_back(i.get());
    } else {
      entries.push_back(&v);
    }
    for (const CSSValue* entry : entries) {
      PositionTryFallback f;
      std::vector<const CSSValue*> parts = itemsOf(*entry);
      bool tacticsOrRule = false;
      for (size_t idx = 0; idx < parts.size(); ++idx) {
        if (parts[idx]->is<css::CSSCustomIdentValue>()) {
          f.ruleName = parts[idx]->to<css::CSSCustomIdentValue>().value();
          tacticsOrRule = true;
        } else if (parts[idx]->is<css::CSSKeywordValue>() && isTacticKeyword(parts[idx]->to<css::CSSKeywordValue>().keyword())) {
          f.tactics.push_back(parts[idx]->to<css::CSSKeywordValue>().keyword());
          tacticsOrRule = true;
        }
      }
      if (!tacticsOrRule) f.area = PositionArea::fromKeywords(keywordsOf(*entry));
      out.push_back(std::move(f));
    }
  }
  s.style().setPositionTryFallbacks(std::move(out));
}

void applyValuePositionTryOrder(StyleResolverState& s, const CSSValue& v) {
  PositionTryOrder o = PositionTryOrder::Normal;
  switch (keywordOf(v)) {
    case Keyword::MostWidth: o = PositionTryOrder::MostWidth; break;
    case Keyword::MostHeight: o = PositionTryOrder::MostHeight; break;
    case Keyword::MostBlockSize: o = PositionTryOrder::MostBlockSize; break;
    case Keyword::MostInlineSize: o = PositionTryOrder::MostInlineSize; break;
    default: break;
  }
  s.style().setPositionTryOrder(o);
}

void applyValuePositionVisibility(StyleResolverState& s, const CSSValue& v) {
  uint8_t flags = 0;
  for (Keyword k : keywordsOf(v)) {
    if (k == Keyword::AnchorsVisible) flags |= kPositionVisibilityAnchorsVisible;
    if (k == Keyword::NoOverflow) flags |= kPositionVisibilityNoOverflow;
  }
  s.style().setPositionVisibility(flags);
}

void applyValueContainerType(StyleResolverState& s, const CSSValue& v) {
  uint8_t flags = 0;
  for (Keyword k : keywordsOf(v)) {
    if (k == Keyword::Size) flags |= kContainerTypeSize;
    if (k == Keyword::InlineSize) flags |= kContainerTypeInlineSize;
    if (k == Keyword::ScrollState) flags |= kContainerTypeScrollState;
  }
  s.style().setContainerType(flags);
}

void applyValueContainerName(StyleResolverState& s, const CSSValue& v) { s.style().setContainerName(identList(v)); }

}  // namespace web::style::builder
