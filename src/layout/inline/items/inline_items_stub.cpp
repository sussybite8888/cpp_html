// Wave-0 inline items (docs/design/layout.md §10, §15): item collection with CSS Text 3 §4.1.1 white-space
// collapsing, an offset mapping, font fallback through fonts::itemize and one ShapeResult per item, and a line
// breaker that only breaks at forced breaks. Created by w0-layout; replaced by layout-inline-items.
#include <algorithm>

#include "dom/character_data.h"
#include "layout/inline/inline_node.h"
#include "layout/inline/line_breaker.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/length_utils.h"

namespace web::layout {

namespace {

bool isCollapsibleSpace(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

bool collapsesSpaces(const style::ComputedStyle& s) {
  using C = style::EWhiteSpaceCollapse;
  return s.whiteSpaceCollapse() == C::Collapse || s.whiteSpaceCollapse() == C::PreserveBreaks;
}
bool preservesBreaks(const style::ComputedStyle& s) {
  return s.whiteSpaceCollapse() != style::EWhiteSpaceCollapse::Collapse;
}
bool isLineBreakElement(const LayoutObject& o) {
  const dom::Node* n = o.node();
  return o.isText() && n && n->isElementNode() &&
         static_cast<const dom::Element*>(n)->localName() == AtomicString("br");
}

class ItemsBuilder {
 public:
  explicit ItemsBuilder(InlineItemsData& d) : data_(d) {}

  void appendObject(LayoutObject& o) {
    if (o.isText()) return appendText(static_cast<LayoutText&>(o));
    if (o.isFloating() || o.isOutOfFlowPositioned()) {
      push(o.isFloating() ? InlineItem::Type::Floating : InlineItem::Type::OutOfFlowPositioned, o, 0);
      return;
    }
    if (o.isInline()) {
      push(InlineItem::Type::OpenTag, o, 0).shouldCreateBoxFragment = true;
      for (LayoutObject* c = o.firstChild(); c; c = c->nextSibling()) appendObject(*c);
      push(InlineItem::Type::CloseTag, o, 0);
      return;
    }
    if (o.isBox()) {  // atomic inline: U+FFFC in the text content (Blink's InlineItemsBuilder)
      text_.append(char16_t(0xFFFC));
      push(InlineItem::Type::AtomicInline, o, 1);
      lastWasSpace_ = false;
    }
  }

  void finish() {
    data_.textContent = text_.toString();
    shapeItems();
  }

 private:
  InlineItem& push(InlineItem::Type type, LayoutObject& o, uint32_t length) {
    InlineItem item;
    item.type = type;
    item.object = &o;
    item.style = &o.style();
    item.endOffset = static_cast<uint32_t>(text_.length());
    item.startOffset = item.endOffset - length;
    item.isEmptyItem = length == 0;
    data_.items.push_back(std::move(item));
    return data_.items.back();
  }

  // CSS Text 3 §4.1.1: collapsible spaces following another collapsible space (or at the start of the line) are
  // removed; segment breaks become spaces unless preserved, in which case they are forced breaks.
  void appendText(LayoutText& t) {
    OffsetMapping::Unit unit;
    unit.object = &t;
    unit.node = t.textNode();
    const uint32_t firstItem = static_cast<uint32_t>(data_.items.size());
    if (isLineBreakElement(t)) {
      unit.contentOffsets = {uint32_t(text_.length()), uint32_t(text_.length() + 1)};
      text_.append(char16_t('\n'));
      push(InlineItem::Type::Control, t, 1);
      lastWasSpace_ = true;
    } else {
      const style::ComputedStyle& s = t.style();
      const bool collapse = collapsesSpaces(s), keepBreaks = preservesBreaks(s);
      StringView v = t.text().view();
      uint32_t runStart = static_cast<uint32_t>(text_.length());
      unit.contentOffsets.reserve(v.size() + 1);
      for (char16_t c : v) {
        unit.contentOffsets.push_back(static_cast<uint32_t>(text_.length()));
        if (c == '\n' && keepBreaks) {
          if (text_.length() > runStart) push(InlineItem::Type::Text, t, uint32_t(text_.length()) - runStart);
          text_.append(c);
          push(InlineItem::Type::Control, t, 1);
          runStart = static_cast<uint32_t>(text_.length());
          lastWasSpace_ = true;
          continue;
        }
        if (collapse && isCollapsibleSpace(c)) {
          if (lastWasSpace_) continue;
          text_.append(char16_t(' '));
          lastWasSpace_ = true;
          continue;
        }
        text_.append(c);
        lastWasSpace_ = false;
      }
      unit.contentOffsets.push_back(static_cast<uint32_t>(text_.length()));
      if (text_.length() > runStart) push(InlineItem::Type::Text, t, uint32_t(text_.length()) - runStart);
    }
    t.setItemRange(firstItem, static_cast<uint32_t>(data_.items.size()) - firstItem);
    data_.offsetMapping->appendUnit(std::move(unit));
  }

  // One ShapeResult per text item; font fallback runs (fonts::itemize) are concatenated into it (layout.md §10:
  // fallback does not split items).
  void shapeItems() {
    StringView text = data_.textContent.view();
    for (InlineItem& item : data_.items) {
      if (item.type != InlineItem::Type::Text || !item.style) continue;
      fonts::FontList& fonts = item.style->fontList();
      if (fonts.fonts().empty()) continue;
      const gfx::TextDirection dir = item.style->direction();
      StringView piece = text.substr(item.startOffset, item.length());
      std::vector<uint8_t> levels(piece.size(), dir == gfx::TextDirection::Rtl ? 1 : 0);
      auto shaped = std::make_shared<fonts::ShapeResult>();
      shaped->textStart = item.startOffset;
      shaped->textEnd = item.endOffset;
      shaped->direction = dir;
      for (const fonts::Run& run : fonts::itemize(piece, levels, fonts, {})) {
        const fonts::Font& font = run.font ? *run.font : fonts.primaryFont();
        fonts::ShapeOptions options = fonts::shapeOptionsFor(item.style->fontDescription(), run.script, dir,
                                                             fonts::GlyphOrientation::Horizontal);
        fonts::ShapeResult r = fonts::shape(font, text, item.startOffset + run.start, item.startOffset + run.end,
                                            options);
        if (!shaped->font) shaped->font = r.font;
        else if (r.font && r.font != shaped->font) shaped->extraFonts.push_back(r.font);
        shaped->glyphs.insert(shaped->glyphs.end(), r.glyphs.begin(), r.glyphs.end());
        shaped->width += r.width;
        item.script = run.script;
      }
      item.shapeResult = std::move(shaped);
    }
  }

  InlineItemsData& data_;
  StringBuilder text_;
  bool lastWasSpace_ = true;  // collapsible spaces at the start of the block are removed
};

}  // namespace

LayoutObject* InlineNode::firstObject() const { return first_ ? first_ : (box_ ? box_->firstChild() : nullptr); }

void InlineNode::prepareLayoutIfNeeded() {
  if (data_) return;
  auto data = adoptRef(new InlineItemsData());
  data->offsetMapping = std::make_unique<OffsetMapping>();
  ItemsBuilder builder(*data);
  for (LayoutObject* o = firstObject(); o && o != end_; o = o->nextSibling()) builder.appendObject(*o);
  builder.finish();
  data_ = std::move(data);
}

const RefPtr<const InlineItemsData>& InlineNode::itemsData(bool) {
  prepareLayoutIfNeeded();  // ::first-line styles are not applied in wave 0, so both variants are the same
  return data_;
}

// Max-content: the widest line (lines end only at forced breaks); min-content equals it in wave 0 (no soft wrap,
// inline box edges not counted).
MinMaxSizesResult InlineNode::computeMinMaxSizes(WritingMode, const ConstraintSpace& space, MinMaxSizesType) {
  prepareLayoutIfNeeded();
  LayoutUnit line, widest;
  for (const InlineItem& item : data_->items) {
    switch (item.type) {
      case InlineItem::Type::Text:
        if (item.shapeResult) line += LayoutUnit::fromFloatCeil(item.shapeResult->width);
        break;
      case InlineItem::Type::Control:
        widest = gfx::layoutMax(widest, line);
        line = LayoutUnit();
        break;
      case InlineItem::Type::AtomicInline: {
        auto* box = static_cast<LayoutBox*>(item.object);
        MinMaxSizesResult r = BlockNode(box).computeMinMaxSizes(space.writingDirection().mode,
                                                                MinMaxSizesType::Content, space);
        PhysicalBoxStrut m = box->marginsFor(LayoutUnit());
        line += r.sizes.maxSize + m.left + m.right;
        break;
      }
      default: break;
    }
  }
  widest = gfx::layoutMax(widest, line);
  return {{widest, widest}, false};
}

// --- OffsetMapping -------------------------------------------------------------------------------------------

const OffsetMapping::Unit* OffsetMapping::unitFor(const LayoutObject& o) const {
  for (const Unit& u : units_)
    if (u.object == &o) return &u;
  return nullptr;
}

std::optional<uint32_t> OffsetMapping::textContentOffset(const dom::Node& node, uint32_t domOffset) const {
  for (const Unit& u : units_) {
    if (u.node != &node || u.contentOffsets.empty()) continue;
    uint32_t i = domOffset < u.domStart ? 0 : domOffset - u.domStart;
    return u.contentOffsets[std::min<size_t>(i, u.contentOffsets.size() - 1)];
  }
  return std::nullopt;
}

OffsetMapping::DomPosition OffsetMapping::domPosition(uint32_t contentOffset, bool preferAfter) const {
  for (const Unit& u : units_) {
    if (u.contentOffsets.empty() || contentOffset < u.contentOffsets.front() || contentOffset > u.contentOffsets.back())
      continue;
    if (contentOffset == u.contentOffsets.back() && preferAfter && &u != &units_.back()) continue;
    return {u.node, domOffsetFor(*u.object, contentOffset, preferAfter)};
  }
  return {nullptr, 0};
}

std::pair<uint32_t, uint32_t> OffsetMapping::textContentRange(const LayoutObject& o) const {
  const Unit* u = unitFor(o);
  return u && !u->contentOffsets.empty() ? std::pair(u->contentOffsets.front(), u->contentOffsets.back())
                                         : std::pair(0u, 0u);
}

uint32_t OffsetMapping::domOffsetFor(const LayoutObject& o, uint32_t contentOffset, bool preferAfter) const {
  const Unit* u = unitFor(o);
  if (!u || u->contentOffsets.empty()) return 0;
  const auto& c = u->contentOffsets;
  // First DOM offset mapping to the content offset (collapsed spaces map several DOM offsets to one).
  auto it = preferAfter ? std::upper_bound(c.begin(), c.end(), contentOffset) - 1
                        : std::lower_bound(c.begin(), c.end(), contentOffset);
  if (it < c.begin()) it = c.begin();
  if (it == c.end()) it = c.end() - 1;
  return u->domStart + static_cast<uint32_t>(it - c.begin());
}

// --- LineBreaker (wave 0: lines end only at forced breaks) ------------------------------------------------------

LineBreaker::LineBreaker(InlineNode node, Mode mode, const ConstraintSpace& space,
                         const LineLayoutOpportunity& opportunity, const InlineBreakToken* token,
                         ExclusionSpace* exclusions)
    : node_(node), mode_(mode), space_(space), opportunity_(opportunity), exclusionSpace_(exclusions) {
  data_ = node_.itemsData();
  if (token) {
    itemIndex_ = token->itemIndex();
    textOffset_ = token->textOffset();
    isFirstLine_ = false;
  }
}

bool LineBreaker::isFinished() const { return !data_ || itemIndex_ >= data_->items.size(); }

void LineBreaker::nextLine(LineInfo* line) {
  *line = LineInfo();
  line->isFirstLine = isFirstLine_;
  line->availableWidth = opportunity_.availableInlineSize();
  line->lineStyle = &node_.style();
  line->baseDirection = node_.style().direction();
  line->textAlign = node_.style().textAlign();
  line->startOffset = textOffset_;
  isFirstLine_ = false;
  const auto& items = data_->items;
  for (; itemIndex_ < items.size(); ++itemIndex_) {
    const InlineItem& item = items[itemIndex_];
    InlineItemResult r;
    r.item = &item;
    r.itemIndex = itemIndex_;
    r.startOffset = item.startOffset;
    r.endOffset = item.endOffset;
    if (item.type == InlineItem::Type::Text) {
      if (item.shapeResult) {
        r.shape = {item.shapeResult, 0, static_cast<uint32_t>(item.shapeResult->glyphs.size()),
                   item.shapeResult->width, 0};
        r.inlineSize = LayoutUnit::fromFloatRound(item.shapeResult->width);
      }
    } else if (item.type == InlineItem::Type::Control) {
      r.isForcedBreak = true;
      line->hasForcedBreak = true;
      line->results.push_back(std::move(r));
      ++itemIndex_;
      break;
    } else if (item.type == InlineItem::Type::OpenTag || item.type == InlineItem::Type::CloseTag) {
      auto* inl = static_cast<LayoutInline*>(item.object);
      LayoutUnit base = space_.percentageResolutionSize().inlineSize;
      const WritingDirectionMode wd(WritingMode::HorizontalTb, line->baseDirection);
      BoxStrut b = inl->borderWidths().toLogical(wd), p = inl->paddingFor(base).toLogical(wd),
               m = inl->marginsFor(base).toLogical(wd);
      r.borders = b;
      r.padding = p;
      r.marginInlineStart = m.inlineStart;
      r.marginInlineEnd = m.inlineEnd;
      r.inlineSize = item.type == InlineItem::Type::OpenTag ? m.inlineStart + b.inlineStart + p.inlineStart
                                                            : p.inlineEnd + b.inlineEnd + m.inlineEnd;
      r.hasEdge = true;
    }  // atomic inlines are laid out by InlineLayoutAlgorithm, which knows the line's constraint space
    line->results.push_back(std::move(r));
  }
  // CSS Text 3 §4.1.2: a collapsible space at the end of the line is removed.
  for (auto it = line->results.rbegin(); it != line->results.rend(); ++it) {
    if (!it->item || it->item->type != InlineItem::Type::Text) {
      if (it->item && (it->item->type == InlineItem::Type::CloseTag || it->isForcedBreak)) continue;
      break;
    }
    StringView t = data_->textContent.view();
    if (it->endOffset > it->startOffset && t[it->endOffset - 1] == ' ' && collapsesSpaces(*it->item->style)) {
      it->endOffset -= 1;
      if (it->shape.result) {
        const fonts::ShapeResult& shape = *it->shape.result;
        float w = shape.positionForOffset(it->endOffset) - shape.positionForOffset(it->startOffset);
        it->trailingSpaceWidth = it->inlineSize - LayoutUnit::fromFloatRound(w);
        it->inlineSize = LayoutUnit::fromFloatRound(w);
        it->shape.width = w;
        while (it->shape.endGlyph > it->shape.startGlyph &&
               it->shape.result->glyphs[it->shape.endGlyph - 1].cluster >= it->endOffset)
          --it->shape.endGlyph;
      }
    }
    break;
  }
  bool hasContent = false;
  for (const InlineItemResult& r : line->results) {
    line->width += r.inlineSize;
    if (!r.item) continue;
    hasContent |= r.item->type == InlineItem::Type::AtomicInline || r.inlineSize != LayoutUnit() ||
                  (r.item->type == InlineItem::Type::Text && r.endOffset > r.startOffset);
  }
  line->endOffset = itemIndex_ < items.size() ? items[itemIndex_].startOffset : uint32_t(data_->textContent.length());
  line->isLastLine = isFinished();
  line->isEmptyLine = !hasContent && !line->hasForcedBreak;
  textOffset_ = line->endOffset;
  if (!isFinished()) line->breakToken = InlineBreakToken::create(itemIndex_, textOffset_, line->hasForcedBreak);
  (void)mode_;
  (void)exclusionSpace_;
}

}  // namespace web::layout
