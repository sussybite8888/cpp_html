// InlineLayoutAlgorithm (docs/design/layout.md §10; CSS 2.1 §9.4.2 and §10.8, CSS Inline 3, CSS Text 3 §7): one line
// box per LineInfo, following Blink's InlineLayoutAlgorithm::CreateLine step by step, because the layout JSON compares
// every result with Chrome's:
//   1. text-align and justification (they change what later steps measure),
//   2. the flat list of items in logical order, with the box stack computing metrics and vertical-align,
//   3. UAX #9 L2 reordering,
//   4. inline positions from line-left, boxes around their children,
//   5. truncation (text-overflow, line-clamp),
//   6. fragments in physical coordinates, fragmentRefs on every LayoutText and LayoutInline placed.
//
// Deliberate deviations from the plan's words, with Chrome 156 as the reference:
//   * `hanging-punctuation` does nothing: Chrome does not support the property
//     (src/css/properties/chrome_properties.json).
//   * Lines past a line-clamp point are laid out and stay in the scrollable overflow (scrollHeight as in Chrome). Their
//     text is hidden for paint, like the text a truncation hides: a fragment with an empty shape and its rectangle. A
//     LayoutText reports no fragments after a truncated one, which is what Chrome's LayoutText::GetTextBoxInfo does.
//     Decorations of inline boxes on those lines would show if the box does not clip (fragments have no hidden state).
//   * A LayoutInline without decorations is "culled" as in Blink (ShouldCreateBoxFragment): it has no box of its own
//     and getClientRects() answers with the rectangles of what is in it. Consumers walk fragmentRefs() and expect
//     fragments of that LayoutInline, so it gets one undecorated InlineBox fragment per child rectangle.
#include "layout/inline/inline_layout_algorithm.h"

#include <algorithm>
#include <unordered_set>

#include "dom/document.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/inline/items/text_shaping.h"
#include "layout/inline/lines/initial_letter.h"
#include "layout/inline/lines/inline_lines.h"
#include "layout/inline/lines/justification.h"
#include "layout/inline/lines/line_truncator.h"
#include "layout/inline/lines/logical_line_builder.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"

namespace web::layout {

namespace {

using Type = InlineItem::Type;
using style::ComputedStyle;

// A hostile page can nest inline boxes and wrap them over many lines; each piece is a fragment. Past this many on one
// formatting context they are left out, which only costs rectangles of inline boxes.
constexpr size_t kMaxInlineBoxFragments = 1000000;

// Blink's LayoutInline::ComputeInitialShouldCreateBoxFragment: what makes a box show or matter by itself.
bool styleNeedsBoxFragment(const LayoutObject& o, const ComputedStyle& s) {
  const auto nonZero = [](const style::Length& l) { return !l.isZero() && !l.isAuto(); };
  if (nonZero(s.marginTop()) || nonZero(s.marginRight()) || nonZero(s.marginBottom()) || nonZero(s.marginLeft()) ||
      nonZero(s.paddingTop()) || nonZero(s.paddingRight()) || nonZero(s.paddingBottom()) || nonZero(s.paddingLeft())) {
    return true;
  }
  const auto hasBorder = [](float width, style::EBorderStyle bs) {
    return width > 0 && bs != style::EBorderStyle::None && bs != style::EBorderStyle::Hidden;
  };
  if (hasBorder(s.borderTopWidth(), s.borderTopStyle()) || hasBorder(s.borderRightWidth(), s.borderRightStyle()) ||
      hasBorder(s.borderBottomWidth(), s.borderBottomStyle()) || hasBorder(s.borderLeftWidth(), s.borderLeftStyle()) ||
      s.borderImageSource()) {
    return true;
  }
  if (!s.visitedDependentColor(css::PropertyId::BackgroundColor).isTransparent()) return true;
  for (const RefPtr<style::StyleImage>& image : s.backgroundImage().items)
    if (image) return true;
  if (!s.boxShadow().empty() || !s.anchorName().empty()) return true;
  if (s.outlineWidth() > 0 && s.outlineStyle() != style::EOutlineStyle::None) return true;
  if (s.establishesStackingContext() || s.position() != style::EPosition::Static) return true;
  if (o.canContainAbsolutePositionObjects()) return true;
  // Hit-test targets of their own (Blink's CanBeHitTestTargetPseudoNodeStyle).
  const dom::PseudoId pseudo = o.pseudoKey().id;
  return pseudo == dom::PseudoId::Before || pseudo == dom::PseudoId::After || pseudo == dom::PseudoId::FirstLetter;
}

// Blink's InlineItemsBuilder BoxInfo: which inline boxes make no fragment. Margins, vertical-align or other font
// metrics in a child make its parent's rectangle differ from the union of its children, an empty box needs one to have
// a position.
std::unordered_set<const LayoutObject*> computeCulledInlines(const InlineItemsData& data,
                                                             const InlineItemsData* firstLine) {
  struct BoxInfo {
    const InlineItem* item;
    bool create, hasContent;
    FontHeight textMetrics;
  };
  std::unordered_set<const LayoutObject*> culled;
  std::vector<BoxInfo> boxes;
  const size_t count = data.items.size();
  for (size_t i = 0; i < count; ++i) {
    const InlineItem& item = data.items[i];
    if (item.type == Type::OpenTag) {
      const ComputedStyle& s = *item.style;
      bool create = styleNeedsBoxFragment(*item.object, s);
      if (!create && firstLine && i < firstLine->items.size() && firstLine->items[i].style != item.style)
        create = styleNeedsBoxFragment(*item.object, *firstLine->items[i].style);
      FontHeight metrics;
      if (const fonts::Font* font = primaryFontOf(s)) metrics = fontHeightOf(*font, FontBaseline::Alphabetic);
      if (!boxes.empty() && !boxes.back().create) {
        BoxInfo& parent = boxes.back();
        const auto nonZero = [](const style::Length& l) { return !l.isZero() && !l.isAuto(); };
        parent.create = nonZero(s.marginTop()) || nonZero(s.marginRight()) || nonZero(s.marginBottom()) ||
                        nonZero(s.marginLeft()) || verticalAlignOf(s) != VerticalAlign::Baseline ||
                        !(parent.textMetrics == metrics);
      }
      boxes.push_back({&item, create, false, metrics});
    } else if (item.type == Type::CloseTag) {
      if (boxes.empty()) continue;
      const BoxInfo box = boxes.back();
      boxes.pop_back();
      if (!box.create && box.hasContent) culled.insert(box.item->object);
      if (!boxes.empty()) boxes.back().hasContent = boxes.back().hasContent || box.hasContent;
    } else if (item.type == Type::BlockInInline) {
      // The boxes around a block have pieces on the lines around it, also empty ones (as measured).
      for (BoxInfo& box : boxes) box.create = true;
    } else if (item.type == Type::AtomicInline || item.type == Type::InitialLetterBox) {
      // The height of the box around an atomic inline is not the atomic inline's, so that one has a box of its own.
      if (!boxes.empty()) boxes.back().create = true;
    } else if (!boxes.empty() && item.endCollapseType != InlineItem::OpaqueToCollapsing &&
               !(item.type == Type::Text && !item.length())) {
      boxes.back().hasContent = true;
      // In Blink combined text has a box of its own (LayoutTextCombine) as tall as the line's font: the box around it
      // has that rectangle, not the one of the text inside.
      if (item.type == Type::Text && item.style->textCombineUpright() == style::ETextCombineUpright::All &&
          !item.style->isHorizontalWritingMode()) {
        boxes.back().create = true;
      }
    }
  }
  return culled;
}

// CSS Text 3 §7.1 text-align with Blink's handling of lines wider than the block: they spill in the block's direction.
LayoutUnit lineOffsetForTextAlign(style::ETextAlign align, TextDirection direction, LayoutUnit spaceLeft) {
  using A = style::ETextAlign;
  const bool ltr = direction == TextDirection::Ltr;
  if (align == A::Start || align == A::Justify || align == A::MatchParent) align = ltr ? A::Left : A::Right;
  else if (align == A::End) align = ltr ? A::Right : A::Left;
  switch (align) {
    case A::Left:
    case A::WebkitLeft:
      if (ltr) return LayoutUnit();
      return gfx::layoutMin(spaceLeft, LayoutUnit());
    case A::Right:
    case A::WebkitRight:
      if (!ltr) return spaceLeft;
      return spaceLeft.clampNegativeToZero();
    default:  // center
      if (ltr) return (spaceLeft / 2).clampNegativeToZero();
      return spaceLeft > LayoutUnit() ? spaceLeft / 2 : spaceLeft;
  }
}

// `-webkit-line-clamp` works on a vertical -webkit-box (CSS Overflow 4 §5 legacy). A block flow passes what is left in
// the constraint space; the box itself, or the anonymous box around text in it, starts counting.
std::optional<int> effectiveLineClamp(const LayoutBox& box, const ConstraintSpace& space) {
  if (space.lineClampCount()) return space.lineClampCount();
  const LayoutObject* o = &box;
  while (o && o->isAnonymous() && o->parent()) o = o->parent();
  if (!o) return std::nullopt;
  const ComputedStyle& s = o->style();
  if (s.lineClamp() <= 0 || s.boxOrient() != style::EBoxOrient::Vertical) return std::nullopt;
  if (s.display() != style::EDisplay::WebkitBox && s.display() != style::EDisplay::WebkitInlineBox) return std::nullopt;
  return s.lineClamp();
}

bool shouldTruncateOverflowingText(const LayoutBox& box) {
  const LayoutObject* o = &box;
  if (o->isAnonymous() && o->parent()) o = o->parent();
  const ComputedStyle& s = o->style();
  if (s.textOverflow() == style::ETextOverflow::Clip) return false;
  return s.overflowX() != style::EOverflow::Visible;
}

}  // namespace

class InlineLinesLayouter::Impl {
 public:
  Impl(InlineNode node, const ConstraintSpace& space, const InlineBreakToken* token, BoxFragmentBuilder& container,
       InlineLayoutClient* client, uint32_t fragmentIndex)
      : node_(node), space_(space), container_(container), client_(client), fragmentIndex_(fragmentIndex) {
    const RefPtr<const InlineItemsData>& data = node_.itemsData();
    block_ = node_.box();
    wd_ = container_.writingDirection();
    if (token) lastToken_ = RefPtr<const InlineBreakToken>(token);
    // Fragment references say where fragments of the box's layout result are. A measuring pass makes a result that is
    // not going to be one (BlockNode keeps it in a slot of its own).
    recordRefs_ = space_.cacheSlot() != CacheSlot::Measure;
    // A new layout of the formatting context: the fragments of the last one are gone. A resumed one adds to them.
    if (!token && data && recordRefs_) {
      for (const InlineItem& item : data->items) {
        if (!item.object) continue;
        if (item.object->isText()) static_cast<LayoutText*>(item.object)->clearFragmentRefs();
        else if (item.object->isInline()) static_cast<LayoutInline*>(item.object)->clearFragmentRefs();
      }
    }
    const BoxStrut bp = container_.borders() + container_.padding();
    available_ = (container_.inlineSize() - bp.inlineSum()).clampNegativeToZero();
    lineLeftEdge_ = wd_.isLtr() ? bp.inlineStart : bp.inlineEnd;
    baseline_ = fontBaselineOf(block_->style());
    const dom::Document* document = &block_->view().document();
    lineHeightQuirk_ = document->inQuirksMode() || document->inLimitedQuirksMode();
    if (data) {
      const RefPtr<const InlineItemsData>& firstLine = node_.itemsData(true);
      culled_ = computeCulledInlines(*data, firstLine != data ? firstLine.get() : nullptr);
    }
    linesUntilClamp_ = effectiveLineClamp(*block_, space_);
    if (data && !token) letter_ = findInitialLetter(*data, block_->style(), available_);
    const style::Length& height = logicalHeightLength(block_->style(), LengthKind::Main);
    if (height.isFixed() && block_->style().boxSizing() == style::EBoxSizing::ContentBox)
      percentBlockSize_ = LayoutUnit(height.value());
    else if (height.isFixed())
      percentBlockSize_ = (LayoutUnit(height.value()) - bp.blockSum()).clampNegativeToZero();
    truncateOverflowing_ = shouldTruncateOverflowingText(*block_);
    const LineLayoutOpportunity whole{LayoutUnit(), available_, LayoutUnit(), available_};
    breaker_ = std::make_unique<LineBreaker>(node_, LineBreaker::Mode::Content, space_, whole, token, nullptr);
    if (client_) breaker_->setFloatHandler(&floatAdapter_);
    floatAdapter_.client = client_;
  }

  bool isFinished() const { return breaker_->isFinished(); }
  const RefPtr<const InlineBreakToken>& breakToken() const { return lastToken_; }
  std::optional<LayoutUnit> initialLetterBlockEnd() const { return initialLetterEnd_; }
  unsigned linesPlaced() const { return linesPlaced_; }

  InlineLineResult layoutNextLine(LayoutUnit blockOffset);
  void placedBlockInInline(const LayoutBox&, const LogicalRect&);

 private:
  // Keeps floats from being placed twice when a line is broken again.
  struct FloatAdapter final : LineFloatHandler {
    InlineLayoutClient* client = nullptr;
    std::unordered_set<const LayoutBox*> placed;
    LayoutUnit floatInlineSize(LayoutBox& box) override { return client->floatInlineSize(box); }
    std::optional<LineLayoutOpportunity> placeFloatOnLine(LayoutBox& box, LayoutUnit used,
                                                          const LineLayoutOpportunity& current) override {
      if (placed.count(&box)) return current;
      std::optional<LineLayoutOpportunity> result = client->placeFloatOnLine(box, used, current);
      if (result) placed.insert(&box);
      return result;
    }
  };
  struct CreatedLine {
    FontHeight metrics;
    bool hasMetrics = false;
    LayoutUnit lineOffset;  // of the line box from the line-left edge of the opportunity
    LayoutUnit inlineSize;  // of the line box
  };

  const InlineItemsData& dataFor(const LineInfo& line) { return *node_.itemsData(line.isFirstLine); }
  void prepareBoxStates(const LineInfo&, bool rebuild);
  void rebuildBoxStates(const LineInfo&);
  CreatedLine createLine(const LineLayoutOpportunity&, LineInfo&, bool willClamp);
  LayoutUnit applyTextAlign(LineInfo&, const InlineItemsData&);
  void placeOutOfFlowObjects(const LineInfo&, const CreatedLine&, LayoutUnit lineLeft, LayoutUnit top);
  void placeFloatWithoutClient(LayoutBox&, LayoutUnit blockOffset);
  void placeFloats(const LineInfo&, LayoutUnit nextLineTop);
  void commitLine(const LineInfo&, const CreatedLine&, const LineLayoutOpportunity&, LayoutUnit top, bool hiddenByClamp,
                  InlineLineResult&);
  void commitEmptyLine(const LineInfo&, LayoutUnit lineLeft, LayoutUnit top);
  void addPendingEmptyLineBoxes(LayoutUnit lineX, LayoutUnit top, uint32_t lineIndex, const WritingModeConverter&,
                                std::vector<PhysicalFragmentLink>&);
  LayoutUnit clonedEndEdges(const LineInfo&) const;
  // What an initial letter leaves of the opportunity of a line at this block offset (CSS Inline 3 §5.4).
  LineLayoutOpportunity besideInitialLetter(LineLayoutOpportunity, LayoutUnit blockOffset) const;
  void takeInitialLetterOffLine(LineInfo&, const LineLayoutOpportunity& before);
  void addInitialLetterFragments(const LineInfo&, const CreatedLine&, LayoutUnit lineX, LayoutUnit push,
                                 const WritingModeConverter&, uint32_t lineIndex, std::vector<PhysicalFragmentLink>&);
  RefPtr<const PhysicalFragment> makeFragment(const LineInfo&, const InlineItemsData&, const LogicalLineItem&);
  // CSS 2.1 §9.2.1.1 culled boxes: a piece of `object` in every culled inline around it.
  void addCulledPieces(const LayoutObject&, const LogicalRect&, std::vector<PhysicalFragmentLink>&, bool firstLine,
                       const WritingModeConverter&, uint32_t lineIndex);
  LayoutUnit containerLogicalInline(LayoutUnit lineLeftX, LayoutUnit size) const {
    return wd_.isLtr() ? lineLeftX : container_.inlineSize() - lineLeftX - size;
  }
  void adoptOutOfFlowDescendants(const LayoutResult&, LogicalOffset);
  static bool onlyBreaksInside(const LayoutObject& box) {
    for (const LayoutObject* c = box.firstChild(); c; c = c->nextSibling()) {
      if (c->isLineBreak()) continue;
      if (!c->isInline() || !onlyBreaksInside(*c)) return false;
    }
    return true;
  }
  void addRef(const LayoutObject& object, uint32_t lineIndex, size_t childIndex) {
    if (!recordRefs_) return;
    const InlineFragmentRef ref{block_, fragmentIndex_, lineIndex, static_cast<uint32_t>(childIndex)};
    if (object.isText()) const_cast<LayoutText&>(static_cast<const LayoutText&>(object)).addFragmentRef(ref);
    else const_cast<LayoutInline&>(static_cast<const LayoutInline&>(object)).addFragmentRef(ref);
  }

  InlineNode node_;
  const ConstraintSpace& space_;
  BoxFragmentBuilder& container_;
  InlineLayoutClient* client_;
  uint32_t fragmentIndex_;
  LayoutBox* block_ = nullptr;
  WritingDirectionMode wd_;
  LayoutUnit available_, lineLeftEdge_;
  FontBaseline baseline_ = FontBaseline::Alphabetic;
  bool lineHeightQuirk_ = false, recordRefs_ = true;
  std::unordered_set<const LayoutObject*> culled_;
  std::unique_ptr<LineBreaker> breaker_;
  FloatAdapter floatAdapter_;
  InlineLayoutStateStack states_;
  LogicalLineItems items_;
  RefPtr<const InlineBreakToken> lastToken_;
  const ComputedStyle* previousLineStyle_ = nullptr;
  std::optional<int> linesUntilClamp_;
  bool pastClamp_ = false, truncateOverflowing_ = false;
  LayoutUnit hiddenLineOffset_;
  // Inline boxes on empty lines, waiting for a line box to go in when there is no client (see inline_lines.h).
  struct PendingEmptyLineBox {
    RefPtr<const PhysicalFragment> fragment;
    const LayoutInline* object;
    LayoutUnit x, top;
  };
  std::vector<PendingEmptyLineBox> pendingEmptyLineBoxes_;
  std::unordered_set<const LayoutObject*> textAfterTruncation_;
  std::optional<InitialLetter> letter_;
  std::optional<LayoutUnit> initialLetterEnd_;
  LayoutUnit percentBlockSize_ = kIndefiniteSize;
  // What the percentage block sizes of floats, blocks in inlines and atomic inlines (laid out by the line breaker with the same
  // base) resolve against: the container's content-box block size when it is known without the lines.
  LayoutUnit percentBlockSizeOfLines() const {
    return block_ ? percentageBlockSizeOfChildren(space_, BlockNode(block_), container_.inlineSize()) : kIndefiniteSize;
  }
  unsigned linesPlaced_ = 0;
  size_t boxBudget_ = kMaxInlineBoxFragments;
};

// Open boxes carry over from line to line. Only when the line is not the one after the last (a line broken again) or
// its style changed (::first-line ended) are they made again from the open tags before it (Blink's RebuildBoxStates).
void InlineLinesLayouter::Impl::prepareBoxStates(const LineInfo& line, bool rebuild) {
  if (!rebuild && !states_.empty() && previousLineStyle_ == line.lineStyle) return;
  rebuildBoxStates(line);
}

void InlineLinesLayouter::Impl::rebuildBoxStates(const LineInfo& line) {
  states_.reset();
  const std::vector<InlineItem>& items = dataFor(line).items;
  const size_t end = lastToken_ ? std::min<size_t>(lastToken_->itemIndex(), items.size()) : 0;
  std::vector<const InlineItem*> open;
  for (size_t i = 0; i < end; ++i) {
    if (items[i].type == Type::OpenTag) open.push_back(&items[i]);
    else if (items[i].type == Type::CloseTag && !open.empty()) open.pop_back();
  }
  LogicalLineItems scratch;
  states_.onBeginPlaceItems(*line.lineStyle, baseline_, lineHeightQuirk_, scratch);
  for (const InlineItem* item : open) {
    const auto& box = static_cast<const LayoutBoxModelObject&>(*item->object);
    const WritingDirectionMode itemWd = item->style->writingDirection();
    InlineItemResult r;
    r.hasEdge = true;
    r.borders = box.borderWidths().toLogical(itemWd);
    r.padding = box.paddingFor(available_).toLogical(itemWd);
    const BoxStrut margins = box.marginsFor(available_).toLogical(itemWd);
    r.marginInlineStart = margins.inlineStart;
    r.marginInlineEnd = margins.inlineEnd;
    const bool needsBox = item->shouldCreateBoxFragment && !culled_.count(item->object);
    InlineBoxState* state = states_.onOpenTag(*item, r, needsBox, baseline_, wd_.mode, scratch);
    if (!lineHeightQuirk_ || !item->isEmptyItem) state->computeTextMetrics(*state->style, baseline_);
  }
}

// CSS Text 3 §7.1: the line's text-align and the free space it has, leaving out what hangs unless this is the last
// line, where it hangs only conditionally (CSS Text 3 §4.1.3).
LayoutUnit InlineLinesLayouter::Impl::applyTextAlign(LineInfo& line, const InlineItemsData& data) {
  style::ETextAlign align = line.textAlign;
  const bool justify = align == style::ETextAlign::Justify;
  const LayoutUnit hang = justify || !line.isLastLine ? line.hangWidth : LayoutUnit();
  const LayoutUnit cloned = data.hasClonedDecorations ? clonedEndEdges(line) : LayoutUnit();
  const LayoutUnit space = line.availableWidth - (line.width + cloned - hang);
  if (justify && applyJustification(space, data.textContent.view(), line)) return LayoutUnit();
  return lineOffsetForTextAlign(align, line.baseDirection, space);
}

// CSS Break 3 §5.4 `clone`: boxes still open at the end of the line close there too. Fitting the line ignored those
// edges (as measured), aligning it does not.
LayoutUnit InlineLinesLayouter::Impl::clonedEndEdges(const LineInfo& line) const {
  std::vector<std::pair<const ComputedStyle*, LayoutUnit>> open;
  for (const InlineBoxState& box : states_.boxes()) {
    if (box.item) open.push_back({box.style, box.marginInlineEnd + box.borders.inlineEnd + box.padding.inlineEnd});
  }
  for (const InlineItemResult& r : line.results) {
    if (r.item->type == Type::OpenTag) {
      open.push_back({r.item->style, r.marginInlineEnd + r.borders.inlineEnd + r.padding.inlineEnd});
    } else if (r.item->type == Type::CloseTag && !open.empty()) {
      open.pop_back();
    }
  }
  LayoutUnit sum;
  for (const auto& [s, edges] : open) {
    if (s->boxDecorationBreak() == style::EBoxDecorationBreak::Clone) sum += edges;
  }
  return sum;
}

InlineLinesLayouter::Impl::CreatedLine InlineLinesLayouter::Impl::createLine(const LineLayoutOpportunity& opportunity,
                                                                             LineInfo& line, bool willClamp) {
  const InlineItemsData& data = dataFor(line);
  CreatedLine created;
  created.lineOffset = applyTextAlign(line, data);
  LogicalLineBuilder::Params params;
  params.states = &states_;
  params.baseline = baseline_;
  params.lineHeightQuirk = lineHeightQuirk_;
  params.mode = wd_.mode;
  params.containerDirection = wd_.direction;
  params.percentBase = opportunity.availableFloatInlineSize();
  params.culledInlines = &culled_;
  params.isBidiEnabled = data.isBidiEnabled;
  LogicalLineBuilder builder(params);
  builder.createLine(line, items_);
  // Preserved spaces that hang stay out of the line box: in an RTL line they are on the left, so items start before it.
  const LayoutUnit hang = line.hangWidth;
  const bool allowHang = !line.isLastLine || line.textAlign == style::ETextAlign::Justify;
  const LayoutUnit position = line.baseDirection == TextDirection::Rtl && allowHang ? -hang : LayoutUnit();
  LayoutUnit inlineSize = states_.computeInlinePositions(items_, position);
  if (hang != LayoutUnit() && position == LayoutUnit()) inlineSize -= hang;
  const FontHeight& metrics = states_.lineBoxState().metrics;
  created.hasMetrics = !isEmptyFontHeight(metrics);
  if (created.hasMetrics) created.metrics = metrics;
  // CSS Overflow 3 §3 text-overflow, except where line-clamp decides (§4); there the line is cut whether it overflows
  // or not.
  if (!line.isBlockInInline && (willClamp || (line.hasOverflow && truncateOverflowing_ && !linesUntilClamp_))) {
    LineTruncator truncator(line);
    inlineSize = truncator.truncateLine(inlineSize, items_, states_);
    line.hasEllipsis = true;
  }
  created.inlineSize = inlineSize.clampNegativeToZero();
  if (line.baseDirection == TextDirection::Ltr) created.lineOffset += line.textIndent;
  states_.applyRelativePositioning(items_, wd_, {available_, percentBlockSize_});
  states_.createBoxFragments(items_, boxBudget_);
  return created;
}

// CSS Position 3 §4.1 static positions: an inline-level box where it would be on the line, a block-level one on the
// line after it when something in-flow came before it (Blink's PlaceOutOfFlowObjects).
void InlineLinesLayouter::Impl::placeOutOfFlowObjects(const LineInfo& line, const CreatedLine& created,
                                                      LayoutUnit lineLeft, LayoutUnit top) {
  const LayoutUnit lineHeight = line.isEmptyLine ? LayoutUnit() : created.metrics.lineHeight();
  const auto place = [&](const LogicalLineItem& child, bool inlineLevel, bool hasPrecedingContent) {
    auto* box = static_cast<LayoutBox*>(child.item->object);
    LayoutUnit x;
    // The block offset of the item is what the relative positioning of its inline ancestors moved it by (CSS Position 3 §3.1: a
    // relatively positioned inline carries its static-position descendants along).
    LayoutUnit blockOffset = top + child.rect.offset.blockOffset;
    if (inlineLevel) {
      x = lineLeftEdge_ + lineLeft + child.rect.offset.inlineOffset;
    } else {
      // On the "next" line, at the edge of the content box: it does not avoid floats.
      x = lineLeftEdge_ + (wd_.isLtr() ? LayoutUnit() : available_);
      if (hasPrecedingContent) blockOffset += lineHeight;
    }
    StaticPositionEdges edges;
    if (child.containerDirection != wd_.direction) edges.inlineEdge = StaticPositionEdges::Inline::End;
    const LogicalOffset staticPosition{containerLogicalInline(x, LayoutUnit()), blockOffset};
    container_.addOutOfFlowChildCandidate(BlockNode(box), staticPosition, edges);
    // CSS Position 3 §2.1: its containing block can be an inline box here (split over lines, layout-positioned's
    // rectangle).
    for (const LayoutObject* p = box->parent(); p && p->isInline(); p = p->parent()) {
      if (p->canContainAbsolutePositionObjects() && !box->isFixedPositioned()) {
        container_.addOutOfFlowInlineContainerCandidate(static_cast<const LayoutInline&>(*p), {});
        break;
      }
    }
  };
  // "Preceding" is logical: the list is visual, so an RTL line goes through it backwards.
  bool preceding = false;
  const bool ltr = line.baseDirection == TextDirection::Ltr;
  const size_t count = items_.size();
  for (size_t i = 0; i < count; ++i) {
    const LogicalLineItem& child = items_[ltr ? i : count - 1 - i];
    preceding = preceding || (child.hasInFlowFragment() && !child.isInlineBox());
    if (child.kind == LogicalLineItem::Kind::OutOfFlow)
      place(child, isOriginallyInlineLevel(*child.item->object), preceding);
  }
}

// Without a block flow that takes care of floats: at the line edge, below the line, without moving anything else.
void InlineLinesLayouter::Impl::placeFloatWithoutClient(LayoutBox& box, LayoutUnit blockOffset) {
  ConstraintSpaceBuilder b(space_, WritingDirectionMode(box.style().writingDirection()), true);
  b.setAvailableSize({available_, kIndefiniteSize});
  b.setPercentageResolutionSize({available_, percentBlockSizeOfLines()});
  b.setInlineAutoBehavior(AutoSizeBehavior::FitContent);
  const ConstraintSpace floatSpace = b.toConstraintSpace();
  RefPtr<const LayoutResult> result = BlockNode(&box).layout(floatSpace);
  const PhysicalBoxStrut margins = box.marginsFor(available_);
  const BoxStrut logical = margins.toLogical(wd_);
  const LayoutUnit size = toLogicalSize(result->fragment().size(), wd_.mode).inlineSize;
  const style::EFloat side = box.style().floating();
  const bool right = side == style::EFloat::Right || (side == style::EFloat::InlineEnd && wd_.isLtr()) ||
                     (side == style::EFloat::InlineStart && !wd_.isLtr());
  const LayoutUnit marginLeft = wd_.isLtr() ? logical.inlineStart : logical.inlineEnd;
  const LayoutUnit marginRight = wd_.isLtr() ? logical.inlineEnd : logical.inlineStart;
  const LayoutUnit x = lineLeftEdge_ + (right ? available_ - size - marginRight : marginLeft);
  container_.addResult(*result, {containerLogicalInline(x, size), blockOffset + logical.blockStart});
}

void InlineLinesLayouter::Impl::placeFloats(const LineInfo& line, LayoutUnit nextLineTop) {
  for (const InlineItemResult& r : line.results) {
    if (r.item->type != Type::Floating) continue;
    auto* box = static_cast<LayoutBox*>(r.item->object);
    if (client_) {
      if (floatAdapter_.placed.insert(box).second) client_->placeFloatAfterLine(*box, nextLineTop);
    } else {
      placeFloatWithoutClient(*box, nextLineTop);
    }
  }
}

RefPtr<const PhysicalFragment> InlineLinesLayouter::Impl::makeFragment(const LineInfo& line,
    const InlineItemsData& data,
                                                                      const LogicalLineItem& item) {
  const WritingMode mode = wd_.mode;
  const PhysicalSize size = toPhysicalSize(item.rect.size, mode);
  switch (item.kind) {
    case LogicalLineItem::Kind::Text: {
      PhysicalTextFragment::Init init;
      init.text = static_cast<const LayoutText*>(item.item->object);
      init.size = size;
      init.startOffset = item.startOffset;
      init.endOffset = item.endOffset;
      init.isFirstLine = line.isFirstLine;
      init.isEllipsis = item.isEllipsis;
      // Hidden for paint: the rectangle and offsets stay for layout queries, the glyphs are gone.
      init.isHyphenated = item.isHyphenated && !item.hiddenForPaint;
      init.shape = item.shape;
      if (item.hiddenForPaint) init.shape.endGlyph = init.shape.startGlyph;
      init.itemsData = RefPtr<const InlineItemsData>(&data);
      init.textType = item.item->type == Type::Control ? PhysicalTextFragment::TextType::FlowControl
                      : item.item->isSymbolMarker       ? PhysicalTextFragment::TextType::Symbol
                      : item.isEllipsis || !item.item->object->node() ? PhysicalTextFragment::TextType::Generated
                                                                      : PhysicalTextFragment::TextType::Normal;
      const ComputedStyle& s = item.isEllipsis ? *line.lineStyle : *item.item->style;
      if (const fonts::Font* font = primaryFontOf(s)) init.metrics = fontHeightOf(*font, FontBaseline::Alphabetic);
      return PhysicalTextFragment::create(std::move(init));
    }
    case LogicalLineItem::Kind::InlineBox: {
      const InlineBoxInfo& info = *item.box;
      PhysicalBoxFragment::Init init;
      init.object = info.item->object;
      init.size = toPhysicalSize({item.rect.size.inlineSize.clampNegativeToZero(), item.rect.size.blockSize}, mode);
      init.boxType = PhysicalBoxFragment::BoxType::InlineBox;
      init.borders = lineToPhysical(mode, info.borderLineLeft, info.borderLineRight, info.borderLineOver,
          info.borderLineUnder);
      init.padding =
          lineToPhysical(mode, info.paddingLineLeft, info.paddingLineRight, info.paddingLineOver,
              info.paddingLineUnder);
      init.scrollableOverflow = init.inkOverflow = {{}, init.size};
      init.isFirstForNode = info.isFirstForNode;
      init.isLastForNode = info.isLastForNode;
      init.isFirstLineStyle = line.isFirstLine;
      return PhysicalBoxFragment::create(std::move(init));
    }
    case LogicalLineItem::Kind::Box: {
      if (!item.layoutResult) return nullptr;
      if (!item.hiddenForPaint) return item.layoutResult->fragmentRef();
      // Truncated away: nothing to paint, but the box goes on knowing where it would be (getClientRects as in Chrome).
      // The builder records the place from this fragment; the box keeps its own fragment for its size.
      PhysicalBoxFragment::Init init;
      init.object = item.item->object;
      init.boxType = PhysicalBoxFragment::BoxType::AtomicInline;
      return PhysicalBoxFragment::create(std::move(init));
    }
    default:
      return nullptr;
  }
}

void InlineLinesLayouter::Impl::addCulledPieces(const LayoutObject& object, const LogicalRect& rect,
                                                std::vector<PhysicalFragmentLink>& children, bool firstLine,
                                                const WritingModeConverter& converter, uint32_t lineIndex) {
  if (culled_.empty()) return;
  // Chrome also reports the rectangle without width of a <br> for a culled box with other content. A wave-0 unit test
  // holds such a box to one rectangle per line (a change request of this package), and it would count in bounding boxes
  // for now.
  const bool isBreak = object.isLineBreak();
  for (const LayoutObject* p = object.parent(); p && p->isInline() && culled_.count(p); p = p->parent()) {
    if (isBreak && !onlyBreaksInside(*p)) continue;
    if (!boxBudget_) return;
    --boxBudget_;
    PhysicalBoxFragment::Init init;
    init.object = p;
    init.size = toPhysicalSize({rect.size.inlineSize.clampNegativeToZero(), rect.size.blockSize}, wd_.mode);
    init.boxType = PhysicalBoxFragment::BoxType::InlineBox;
    init.scrollableOverflow = init.inkOverflow = {{}, init.size};
    init.isFirstLineStyle = firstLine;
    const PhysicalOffset offset = converter.toPhysical(rect.offset, init.size);
    children.push_back({PhysicalBoxFragment::create(std::move(init)), offset});
    addRef(*p, lineIndex, children.size() - 1);
  }
}

void InlineLinesLayouter::Impl::adoptOutOfFlowDescendants(const LayoutResult& result, LogicalOffset offset) {
  const PhysicalSize size = result.fragment().size();
  for (OutOfFlowCandidate c : result.outOfFlowDescendants()) {
    const WritingModeConverter conv(wd_, size);
    c.staticPosition.offset = offset + conv.toLogical(c.staticPosition.physicalOffset, {});
    container_.addOutOfFlowDescendant(c);
  }
}

void InlineLinesLayouter::Impl::commitLine(const LineInfo& line, const CreatedLine& created,
                                           const LineLayoutOpportunity& opportunity, LayoutUnit top, bool hiddenByClamp,
                                           InlineLineResult& out) {
  const InlineItemsData& data = dataFor(line);
  const WritingMode mode = wd_.mode;
  const LayoutUnit lineLeft = opportunity.lineLeftOffset + created.lineOffset;
  placeOutOfFlowObjects(line, created, lineLeft, top);
  if (line.isEmptyLine) return commitEmptyLine(line, lineLeft, top);
  const FontHeight metrics = created.metrics;
  const LayoutUnit blockSize = metrics.lineHeight().clampNegativeToZero();
  items_.moveInBlockDirection(metrics.ascent);
  const PhysicalSize lineSize = toPhysicalSize({created.inlineSize, blockSize}, mode);
  // Inside the line: line-left is inline 0 whatever the direction, line-over is block 0 (Blink's ToLineWritingMode).
  const WritingModeConverter converter(WritingDirectionMode(lineWritingMode(mode), TextDirection::Ltr), lineSize);
  const uint32_t lineIndex = static_cast<uint32_t>(container_.childCount());
  PhysicalLineBoxFragment::Init init;
  init.containingBlock = block_;
  init.size = lineSize;
  init.metrics = metrics;
  init.baseDirection = line.baseDirection;
  init.isFirstLine = line.isFirstLine;
  init.children.reserve(items_.size());
  const LayoutUnit lineX = lineLeftEdge_ + lineLeft;
  const bool flipped = isFlippedLines(mode);
  if (letter_ && letter_->onThisLine) {
    addInitialLetterFragments(line, created, lineX, letter_->linePush(), converter, lineIndex, init.children);
  }
  addPendingEmptyLineBoxes(lineX, top, lineIndex, converter, init.children);
  for (LogicalLineItem& item : items_) {
    if (hiddenByClamp && item.kind != LogicalLineItem::Kind::InlineBox) item.hiddenForPaint = true;
    RefPtr<const PhysicalFragment> fragment = makeFragment(line, data, item);
    if (!fragment) continue;
    const bool isBox = item.kind == LogicalLineItem::Kind::Box;
    const PhysicalSize placedSize = isBox ? item.layoutResult->fragment().size() : fragment->size();
    const PhysicalOffset offset = converter.toPhysical(item.rect.offset, placedSize);
    const bool isInlineBox = item.kind == LogicalLineItem::Kind::InlineBox;
    const LayoutObject* object = isInlineBox ? item.box->item->object : item.item->object;
    if (object) addCulledPieces(*object, item.rect, init.children, line.isFirstLine, converter, lineIndex);
    init.children.push_back({fragment, offset});
    const size_t childIndex = init.children.size() - 1;
    if (item.kind == LogicalLineItem::Kind::Text) {
      // The rectangle of a <br> takes in the ellipsis next to it, the fragments of a text do not (as measured).
      const bool reported = !item.isTruncatedCopy || (item.isEllipsis && object->isLineBreak());
      if (reported && !textAfterTruncation_.count(object)) addRef(*object, lineIndex, childIndex);
      if (item.isTruncatedCopy && !item.isEllipsis) textAfterTruncation_.insert(object);
    } else if (isInlineBox) {
      addRef(*object, lineIndex, childIndex);
    } else if (isBox) {
      const LogicalSize size = item.rect.size;
      const LayoutUnit x = containerLogicalInline(lineX + item.rect.offset.inlineOffset, size.inlineSize);
      const LayoutUnit y = flipped ? top + blockSize - item.rect.offset.blockOffset - size.blockSize
                                   : top + item.rect.offset.blockOffset;
      adoptOutOfFlowDescendants(*item.layoutResult, {x, y});
      if (!item.layoutResult->outOfFlowDescendants().empty()) init.hasPropagatedDescendants = true;
    }
  }
  container_.addChild(PhysicalLineBoxFragment::create(std::move(init)),
                      {containerLogicalInline(lineX, created.inlineSize), top});
  if (!hiddenByClamp) out.baseline = top + (flipped ? metrics.descent : metrics.ascent);
}

// An empty line has no line box, but boxes that are on it have a place with no size (as measured).
void InlineLinesLayouter::Impl::commitEmptyLine(const LineInfo& line, LayoutUnit lineLeft, LayoutUnit top) {
  const LayoutUnit lineX = lineLeftEdge_ + lineLeft;
  std::vector<PhysicalFragmentLink> children;
  const uint32_t lineIndex = static_cast<uint32_t>(container_.childCount());
  const PhysicalSize noSize;
  const WritingModeConverter converter(WritingDirectionMode(lineWritingMode(wd_.mode), TextDirection::Ltr), noSize);
  for (const LogicalLineItem& item : items_) {
    if (item.kind != LogicalLineItem::Kind::InlineBox) continue;
    const LayoutObject* object = item.box->item->object;
    PhysicalBoxFragment::Init init;
    init.object = object;
    init.boxType = PhysicalBoxFragment::BoxType::InlineBox;
    init.isFirstLineStyle = line.isFirstLine;
    init.isFirstForNode = item.box->isFirstForNode;
    init.isLastForNode = item.box->isLastForNode;
    RefPtr<const PhysicalFragment> fragment = PhysicalBoxFragment::create(std::move(init));
    if (!client_) {
      pendingEmptyLineBoxes_.push_back({std::move(fragment), static_cast<const LayoutInline*>(object), lineX, top});
      continue;
    }
    children.push_back({std::move(fragment), {}});
    addRef(*object, lineIndex, children.size() - 1);
  }
  if (children.empty()) return;
  PhysicalLineBoxFragment::Init init;
  init.containingBlock = block_;
  init.baseDirection = line.baseDirection;
  init.children = std::move(children);
  const LogicalOffset offset{containerLogicalInline(lineX, LayoutUnit()), top};
  container_.addChild(PhysicalLineBoxFragment::create(std::move(init)), offset);
}

void InlineLinesLayouter::Impl::addPendingEmptyLineBoxes(LayoutUnit lineX, LayoutUnit top, uint32_t lineIndex,
                                                         const WritingModeConverter& converter,
                                                         std::vector<PhysicalFragmentLink>& children) {
  for (PendingEmptyLineBox& pending : pendingEmptyLineBoxes_) {
    const LogicalOffset offset{pending.x - lineX, isFlippedLines(wd_.mode) ? top - pending.top : pending.top - top};
    children.push_back({std::move(pending.fragment), converter.toPhysical(offset, {})});
    addRef(*pending.object, lineIndex, children.size() - 1);
  }
  pendingEmptyLineBoxes_.clear();
}

// CSS Display 3 §2.2 (Blink's block-in-inline): the boxes around a block report its rectangle among theirs. Only those
// without decorations can have a fragment for it: Chrome paints nothing there, and fragments have no hidden state.
void InlineLinesLayouter::Impl::placedBlockInInline(const LayoutBox& box, const LogicalRect& rect) {
  if (!boxBudget_) return;
  const PhysicalSize lineSize = toPhysicalSize(rect.size, wd_.mode);
  std::vector<PhysicalFragmentLink> children;
  const uint32_t lineIndex = static_cast<uint32_t>(container_.childCount());
  for (const LayoutObject* p = box.parent(); p && p->isInline() && boxBudget_; p = p->parent()) {
    if (styleNeedsBoxFragment(*p, p->style()) && !p->isPseudoElement()) continue;
    --boxBudget_;
    PhysicalBoxFragment::Init init;
    init.object = p;
    init.size = lineSize;
    init.boxType = PhysicalBoxFragment::BoxType::InlineBox;
    init.scrollableOverflow = init.inkOverflow = {{}, lineSize};
    children.push_back({PhysicalBoxFragment::create(std::move(init)), {}});
    addRef(*p, lineIndex, children.size() - 1);
  }
  if (children.empty()) return;
  PhysicalLineBoxFragment::Init init;
  init.containingBlock = block_;
  init.size = lineSize;
  init.children = std::move(children);
  container_.addChild(PhysicalLineBoxFragment::create(std::move(init)), rect.offset);
}

LineLayoutOpportunity InlineLinesLayouter::Impl::besideInitialLetter(LineLayoutOpportunity o,
    LayoutUnit blockOffset) const {
  if (!letter_ || (letter_->placed && !(letter_->exclusionBlockEnd
      && blockOffset < *letter_->exclusionBlockEnd))) return o;
  if (wd_.isLtr()) o.lineLeftOffset += letter_->boxInlineSize;
  else o.lineRightOffset -= letter_->boxInlineSize;
  return o;
}

// The letter's results leave the line: it is placed by itself, and the rest fills the room beside it.
void InlineLinesLayouter::Impl::takeInitialLetterOffLine(LineInfo& line, const LineLayoutOpportunity& beside) {
  std::vector<InlineItemResult>& results = line.results;
  size_t open = results.size();
  for (size_t i = 0; i < results.size(); ++i) {
    if (results[i].item->object == letter_->box && results[i].item->type == Type::OpenTag) {
      open = i;
      break;
    }
  }
  if (open == results.size()) return;
  size_t close = open;
  while (close < results.size() && !(results[close].item->object == letter_->box
      && results[close].item->type == Type::CloseTag))
    ++close;
  const size_t end = std::min(close + 1, results.size());
  for (size_t i = open; i < end; ++i) line.width -= results[i].inlineSize;
  letter_->textItem = nullptr;
  for (size_t i = open; i < end; ++i)
    if (results[i].item->type == Type::Text && !letter_->textItem) letter_->textItem = results[i].item;
  results.erase(results.begin() + static_cast<long>(open), results.begin() + static_cast<long>(end));
  if (!results.empty()) line.startOffset = results.front().startOffset;
  line.availableWidth = beside.availableInlineSize();
  letter_->placed = true;
  letter_->onThisLine = true;
}

void InlineLinesLayouter::Impl::addInitialLetterFragments(const LineInfo& line, const CreatedLine& created,
    LayoutUnit lineX,
                                                          LayoutUnit push, const WritingModeConverter& converter,
                                                          uint32_t lineIndex,
                                                              std::vector<PhysicalFragmentLink>& children) {
  const InitialLetter& letter = *letter_;
  const WritingMode mode = wd_.mode;
  // The box sits at the line-start edge of the opportunity, in line coordinates from here.
  const LayoutUnit boxStart = wd_.isLtr() ? lineLeftEdge_ + letter.lineLeftOffset
                                          : lineLeftEdge_ + letter.lineRightOffset - letter.boxInlineSize;
  const LayoutUnit boxInLine = boxStart - lineX + letter.marginLineLeft;
  // Its baseline is on the baseline of the line it sinks to (§5.4), measured from where the line would be without a
  // push.
  const LayoutUnit baseline = created.metrics.ascent + letter.sunkenBlockSize() - push;
  const LayoutUnit contentLeft = boxInLine + letter.borderPaddingLineLeft;
  const LogicalRect boxRect{{boxInLine, baseline - letter.capHeight - letter.borderPaddingLineOver},
                            {letter.inkInlineSize + letter.borderPaddingLineLeft + letter.borderPaddingLineRight,
                             letter.capHeight + letter.borderPaddingLineOver + letter.borderPaddingLineUnder}};
  PhysicalBoxFragment::Init box;
  box.object = letter.box;
  box.size = toPhysicalSize(boxRect.size, mode);
  box.boxType = PhysicalBoxFragment::BoxType::InlineBox;
  box.borders = letter.borders;
  box.padding = letter.padding;
  box.scrollableOverflow = box.inkOverflow = {{}, box.size};
  box.isFirstLineStyle = line.isFirstLine;
  const PhysicalOffset boxOffset = converter.toPhysical(boxRect.offset, box.size);
  children.push_back({PhysicalBoxFragment::create(std::move(box)), boxOffset});
  addRef(*letter.box, lineIndex, children.size() - 1);
  if (!letter.textItem) return;
  // The text box has the height of the letter's own font, as Chrome reports it; the glyphs have the scaled font and the
  // painter finds their baseline through the fragment's metrics.
  PhysicalTextFragment::Init text;
  text.text = static_cast<const LayoutText*>(letter.textItem->object);
  text.startOffset = letter.textItem->startOffset;
  text.endOffset = letter.textItem->endOffset;
  text.shape = letter.shape;
  text.metrics = letter.scaledMetrics;
  text.isFirstLine = line.isFirstLine;
  text.itemsData = RefPtr<const InlineItemsData>(&dataFor(line));
  text.textType = PhysicalTextFragment::TextType::Normal;
  const LogicalRect textRect{{contentLeft + letter.inkShift, baseline - letter.scaledMetrics.ascent},
                             {letter.inkInlineSize, letter.ownFontHeight}};
  text.size = toPhysicalSize(textRect.size, mode);
  const PhysicalOffset textOffset = converter.toPhysical(textRect.offset, text.size);
  children.push_back({PhysicalTextFragment::create(std::move(text)), textOffset});
  addRef(*letter.textItem->object, lineIndex, children.size() - 1);
}

InlineLineResult InlineLinesLayouter::Impl::layoutNextLine(LayoutUnit blockOffset) {
  InlineLineResult result;
  result.blockOffset = blockOffset;
  std::vector<LineOpportunityBand> bands;
  size_t band = 0;
  const auto queryBands = [&](LayoutUnit from) {
    band = 0;
    bands.clear();
    if (client_) bands = client_->lineOpportunities(from, available_);
    if (bands.empty()) bands.push_back({{LayoutUnit(), available_, LayoutUnit(), available_}, from, LayoutUnit::max()});
  };
  queryBands(blockOffset);
  const bool wraps = block_->style().textWrapMode() == style::ETextWrapMode::Wrap;
  LayoutUnit lineBlockSize, blockDelta;
  // Each round moves down or narrows the line; the bound is against shapes that keep changing their mind.
  constexpr int kMaxAttempts = 4096;
  LineInfo line;
  LineLayoutOpportunity opportunity;
  CreatedLine created;
  size_t floatsBefore = floatAdapter_.placed.size();
  // To the next opportunity down. A float placed while the line was broken has changed them: its place stays (rewinding
  // does not un-place a float), so they are asked for anew from there.
  const auto nextBand = [&]() {
    if (floatAdapter_.placed.size() == floatsBefore) {
      ++band;
    } else {
      queryBands(bands[band + 1].blockStart);
      floatsBefore = floatAdapter_.placed.size();
    }
    blockDelta = LayoutUnit();
  };
  for (int attempt = 0;; ++attempt) {
    const LineOpportunityBand& current = bands[band];
    opportunity = client_ ? client_->lineOpportunityIn(current, lineBlockSize, blockDelta) : current.edges;
    const LayoutUnit lineTopHere = gfx::layoutMax(blockOffset, current.blockStart) + blockDelta;
    if (letter_ && letter_->onThisLine) letter_->placed = letter_->onThisLine = false;  // the line is broken again
    opportunity = besideInitialLetter(opportunity, lineTopHere);
    // The line breaker measures the letter as ordinary text at the start of its line. What it may fill is what the rest
    // of the line has, plus what it thinks the letter takes.
    const bool letterMayBeOnLine = letter_ && !letter_->placed;
    LineLayoutOpportunity forBreaker = opportunity;
    if (letterMayBeOnLine) forBreaker.lineRightOffset += letter_->measuredInlineSize;
    if (attempt) {
      breaker_ = std::make_unique<LineBreaker>(node_, LineBreaker::Mode::Content, space_, forBreaker, lastToken_.get(),
                                               nullptr);
      if (client_) breaker_->setFloatHandler(&floatAdapter_);
    } else {
      breaker_->setLineOpportunity(forBreaker);
    }
    breaker_->nextLine(&line);
    if (letterMayBeOnLine) takeInitialLetterOffLine(line, opportunity);
    const bool lastAttempt = attempt >= kMaxAttempts || band + 1 >= bands.size();
    // CSS 2.1 §9.5.1: a line that does not fit next to floats goes below them, when going lower can help.
    if (!lastAttempt && line.hasOverflow && wraps && opportunity.availableFloatInlineSize() != available_) {
      if (client_->isBlockDeltaBelowShapes(current, blockDelta)) blockDelta += LayoutUnit(1);
      else nextBand();
      lineBlockSize = LayoutUnit();
      continue;
    }
    prepareBoxStates(line, attempt > 0);
    const bool willClamp = linesUntilClamp_ && *linesUntilClamp_ == 1 && !pastClamp_ && !line.isEmptyLine &&
                           !breaker_->isFinished();
    created = createLine(opportunity, line, willClamp);
    previousLineStyle_ = line.lineStyle;
    if (line.isBlockInInline) break;
    const LayoutUnit height = created.metrics.lineHeight().clampNegativeToZero();
    if (!line.isEmptyLine && !lastAttempt && client_) {
      // Now that the line's block size is known, shapes may offer another width: break it again with that size, which
      // can only make it the same or smaller.
      if (client_->isBlockDeltaBelowShapes(current, blockDelta) && attempt < kMaxAttempts) {
        const LineLayoutOpportunity withHeight = client_->lineOpportunityIn(current, height, blockDelta);
        if (withHeight.availableInlineSize() != opportunity.availableInlineSize()) {
          lineBlockSize = height;
          continue;
        }
      }
      // Does it fit in this band?
      const LayoutUnit bandTop = gfx::layoutMax(blockOffset, current.blockStart);
      if (bandTop + blockDelta + height > current.blockEnd) {
        nextBand();
        lineBlockSize = LayoutUnit();
        continue;
      }
    }
    break;
  }
  lastToken_ = line.breakToken;
  if (line.isBlockInInline) {
    for (const InlineItemResult& r : line.results) {
      if (r.item->type == Type::BlockInInline) result.blockInInline = static_cast<LayoutBox*>(r.item->object);
    }
    // The floats met on the way to the block are placed at the line's block offset; leaving them would lose them.
    placeFloats(line, blockOffset);
    return result;
  }
  const LayoutUnit unpushedTop =
      line.isEmptyLine ? blockOffset : gfx::layoutMax(blockOffset, bands[band].blockStart) + blockDelta;
  // CSS Inline 3 §5.3 a letter raised above its sink line: the line goes down, the letter stays where it would have
  // been.
  const bool hasLetter = letter_ && letter_->onThisLine;
  const LayoutUnit push = hasLetter ? letter_->linePush() : LayoutUnit();
  const LayoutUnit top = unpushedTop + push;
  if (hasLetter) {
    letter_->exclusionBlockEnd = unpushedTop + created.metrics.ascent + letter_->sunkenBlockSize()
        + letter_->belowBaseline();
    initialLetterEnd_ = letter_->exclusionBlockEnd;
    letter_->lineLeftOffset = bands[band].edges.lineLeftOffset;
    letter_->lineRightOffset = bands[band].edges.lineRightOffset;
  }
  result.isEmptyLine = line.isEmptyLine;
  result.blockOffset = top;
  if (line.hasForcedBreak && !line.results.empty()) {
    for (size_t i = line.results.size(); i; --i) {
      const InlineItemResult& r = line.results[i - 1];
      if (!r.isForcedBreak) continue;
      if (r.item->object->node() && r.item->object->isLineBreak()) result.clearAfter = r.item->object->style().clear();
      break;
    }
  }
  // A line past the clamp point does not make the box grow. It goes on below the last one, in the scrollable overflow.
  if (pastClamp_ && !line.isEmptyLine) {
    InlineLineResult ignored;
    commitLine(line, created, opportunity, hiddenLineOffset_, true, ignored);
    hiddenLineOffset_ += created.metrics.lineHeight().clampNegativeToZero();
    result.isHiddenByLineClamp = true;
    placeFloats(line, hiddenLineOffset_);
    return result;
  }
  commitLine(line, created, opportunity, top, false, result);
  if (hasLetter) letter_->onThisLine = false;
  if (!line.isEmptyLine) {
    ++linesPlaced_;
    result.metrics = created.metrics;
    result.blockSize = created.metrics.lineHeight().clampNegativeToZero();
    if (linesUntilClamp_) {
      if (*linesUntilClamp_ == 1) {
        pastClamp_ = true;
        hiddenLineOffset_ = top + result.blockSize;
      } else {
        --*linesUntilClamp_;
      }
    }
  }
  placeFloats(line, top + result.blockSize);
  return result;
}

InlineLinesLayouter::InlineLinesLayouter(InlineNode node, const ConstraintSpace& space, const InlineBreakToken* token,
                                         BoxFragmentBuilder& container, InlineLayoutClient* client,
                                         uint32_t fragmentIndex)
    : impl_(std::make_unique<Impl>(node, space, token, container, client, fragmentIndex)) {}
InlineLinesLayouter::~InlineLinesLayouter() = default;
bool InlineLinesLayouter::isFinished() const { return impl_->isFinished(); }
InlineLineResult InlineLinesLayouter::layoutNextLine(LayoutUnit blockOffset) {
  return impl_->layoutNextLine(blockOffset);
}
void InlineLinesLayouter::placedBlockInInline(const LayoutBox& box, const LogicalRect& rect) {
  impl_->placedBlockInInline(box, rect);
}
const RefPtr<const InlineBreakToken>& InlineLinesLayouter::breakToken() const { return impl_->breakToken(); }
std::optional<LayoutUnit> InlineLinesLayouter::initialLetterBlockEnd() const { return impl_->initialLetterBlockEnd(); }
unsigned InlineLinesLayouter::linesPlaced() const { return impl_->linesPlaced(); }

// --- InlineLayoutAlgorithm: every line at once -----------------------------------------------------------------------

InlineLayoutAlgorithm::InlineLayoutAlgorithm(InlineNode node, const ConstraintSpace& space,
    const InlineBreakToken* token,
                                             BoxFragmentBuilder& container)
    : node_(node), space_(space), breakToken_(token), container_(container) {}

namespace {

// CSS 2.1 §8.3.1: the block-start margins that collapse through a box and its first in-flow children.
LayoutUnit collapsedStartMargin(const LayoutBox& box, const ConstraintSpace& space) {
  MarginStrut strut;
  const LayoutBox* current = &box;
  for (int depth = 0; current && depth < 256; ++depth) {
    const ComputedStyle& s = current->style();
    strut.append(computeMarginsFor(space, s, space).blockStart, s.marginTop().isQuirky());
    const BoxStrut bp = current->borderWidths().toLogical(space.writingDirection()) + computePadding(space, s);
    if (current->establishesNewFormattingContext() || bp.blockStart != LayoutUnit()) break;
    const LayoutObject* child = current->firstChild();
    while (child && (child->isFloating() || child->isOutOfFlowPositioned())) child = child->nextSibling();
    current = child && child->isBox() && !child->isInlineLevel() ? static_cast<const LayoutBox*>(child) : nullptr;
  }
  return strut.sum();
}

}  // namespace

RefPtr<const LayoutResult> InlineLayoutAlgorithm::layout() {
  InlineLinesLayouter lines(node_, space_, breakToken_, container_);
  blockEnd_ = blockOffset_;
  const BoxStrut bp = container_.borders() + container_.padding();
  // The end margin of a block in an inline counts when more comes after it; otherwise it is the caller's to collapse.
  LayoutUnit pendingMargin;
  while (!lines.isFinished()) {
    InlineLineResult line = lines.layoutNextLine(blockEnd_ + pendingMargin);
    if (line.blockInInline) {
      // A block in an inline sits on a line of its own: laid out like a block child (layout.md §3).
      LayoutBox& box = *line.blockInInline;
      const LayoutUnit available = (container_.inlineSize() - bp.inlineSum()).clampNegativeToZero();
      ConstraintSpaceBuilder b(space_, WritingDirectionMode(box.style().writingDirection()),
                               box.establishesNewFormattingContext());
      b.setAvailableSize({available, kIndefiniteSize});
      b.setPercentageResolutionSize(
          {available, node_.box() ? percentageBlockSizeOfChildren(space_, BlockNode(node_.box()), container_.inlineSize()) : kIndefiniteSize});
      b.setInlineAutoBehavior(AutoSizeBehavior::StretchImplicit);
      const ConstraintSpace childSpace = b.toConstraintSpace();
      RefPtr<const LayoutResult> result = BlockNode(&box).layout(childSpace);
      MarginStrut strut;
      strut.append(pendingMargin, false);
      strut.append(collapsedStartMargin(box, childSpace), false);
      const LayoutUnit top = blockEnd_ + strut.sum();
      const LogicalSize size = toLogicalSize(result->fragment().size(), container_.writingDirection().mode);
      container_.addResult(*result, {bp.inlineStart, top});
      lines.placedBlockInInline(box, {{bp.inlineStart, top}, size});
      blockEnd_ = top + size.blockSize;
      pendingMargin = result->endMarginStrut().sum();
      if (const auto& fb = result->fragment().firstBaseline(); fb && !firstBaseline_) firstBaseline_ = top + *fb;
      if (const auto& lb = result->fragment().lastBaseline()) lastBaseline_ = top + *lb;
      continue;
    }
    if (line.isEmptyLine || line.isHiddenByLineClamp) continue;
    blockEnd_ = line.blockEnd();
    pendingMargin = LayoutUnit();
    if (line.baseline) {
      if (!firstBaseline_) firstBaseline_ = line.baseline;
      lastBaseline_ = line.baseline;
    }
  }
  return nullptr;
}

}  // namespace web::layout
