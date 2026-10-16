// Wave-0 line box construction (docs/design/layout.md §10, §15): one line box per LineInfo with the strut and
// line-height of CSS 2.1 §10.8, baseline alignment only, start/end/left/right/center text-align, inline box
// fragments per line, atomic inlines, and fragmentRefs on every LayoutText and LayoutInline placed.
// Created by w0-layout; replaced by layout-inline-lines.
#include <vector>

#include "layout/fragment/line_box_fragment_builder.h"
#include "layout/inline/inline_layout_algorithm.h"
#include "layout/inline/line_breaker.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"

namespace web::layout {

namespace {

struct Placed {
  RefPtr<const PhysicalFragment> fragment;
  LogicalOffset offset;  // relative to the line box
  LayoutObject* object = nullptr;  // LayoutText / LayoutInline to record a fragment ref for
};

struct OpenBox {
  LayoutInline* object;
  size_t placedIndex;  // where its InlineBox fragment goes (before its children, for paint order)
  LayoutUnit start;    // inline offset of its border-box start
  InlineItemResult open;
};

// Text-only items have the primary font metrics of their style; the box itself contributes the strut.
FontHeight fontHeightOf(const style::ComputedStyle& s) {
  fonts::FontList& fonts = s.fontList();
  if (fonts.fonts().empty()) return {};
  const fonts::ScaledMetrics& m = fonts.primaryFont().metrics();
  return {LayoutUnit(m.ascent), LayoutUnit(m.descent)};
}

}  // namespace

// CSS 2.1 §10.8.1: the used line-height of a style (normal = the primary font's line spacing).
LayoutUnit computedLineHeight(const style::ComputedStyle& s) {
  const style::Length& lh = s.lineHeight();
  if (lh.isFixed()) return LayoutUnit(lh.value());
  if (lh.isPercent()) return LayoutUnit(lh.value() * s.computedFontSize() / 100);
  fonts::FontList& fonts = s.fontList();
  if (fonts.fonts().empty()) return LayoutUnit(s.computedFontSize() * 1.2f);
  return LayoutUnit(fonts.primaryFont().metrics().lineSpacing);
}

// CSS 2.1 §10.8.1 half-leading, with Blink's flooring of the ascent side (NGLineHeightMetrics::AddLeading).
FontHeight inlineBoxHeight(const style::ComputedStyle& s) {
  FontHeight f = fontHeightOf(s);
  LayoutUnit lh = computedLineHeight(s);
  LayoutUnit halfLeading = (lh - f.lineHeight()) / 2;
  f.ascent += LayoutUnit(halfLeading.floor());
  f.descent = lh - f.ascent;
  return f;
}

InlineLayoutAlgorithm::InlineLayoutAlgorithm(InlineNode node, const ConstraintSpace& space,
                                             const InlineBreakToken* token, BoxFragmentBuilder& container)
    : node_(node), space_(space), breakToken_(token), container_(container) {}

RefPtr<const LayoutResult> InlineLayoutAlgorithm::layout() {
  const RefPtr<const InlineItemsData>& data = node_.itemsData();
  for (const InlineItem& item : data->items) {
    if (item.object && item.object->isText()) static_cast<LayoutText*>(item.object)->clearFragmentRefs();
    if (item.object && item.object->isInline()) static_cast<LayoutInline*>(item.object)->clearFragmentRefs();
  }
  const LayoutBox* block = node_.box();
  const style::ComputedStyle& blockStyle = block->style();
  const BoxStrut bp = container_.borders() + container_.padding();
  const LayoutUnit available = (container_.inlineSize() - bp.inlineSum()).clampNegativeToZero();
  const WritingDirectionMode wd = container_.writingDirection();
  LineLayoutOpportunity opportunity{LayoutUnit(), available, LayoutUnit(), available};
  LineBreaker breaker(node_, LineBreaker::Mode::Content, space_, opportunity, breakToken_, nullptr);
  blockEnd_ = blockOffset_;
  const FontHeight strut = inlineBoxHeight(blockStyle);
  std::vector<OpenBox> carried;  // inline boxes still open at the end of the previous line

  while (!breaker.isFinished()) {
    LineInfo line;
    breaker.nextLine(&line);
    if (line.isEmptyLine) {
      // Floats and out-of-flow items on an empty line still need placing.
      for (const InlineItemResult& r : line.results)
        if (r.item && r.item->type == InlineItem::Type::OutOfFlowPositioned)
          container_.addOutOfFlowChildCandidate(BlockNode(static_cast<LayoutBox*>(r.item->object)),
                                                {bp.inlineStart, blockEnd_});
      continue;
    }
    FontHeight metrics = strut;
    std::vector<Placed> placed;
    std::vector<OpenBox> open;
    LayoutUnit x;
    // CSS 2.1 §10.8: every text item contributes its inline box height, atomic inlines their margin box around
    // their baseline. Positions are computed relative to a baseline at 0 and shifted once the line is known.
    struct Pending { size_t index; LayoutUnit top; };
    std::vector<Pending> pending;
    // CSS Break 3 §5.4 box-decoration-break: slice: an inline box continuing from the previous line has no start
    // edges, one continuing on the next line no end edges.
    for (OpenBox o : carried) {
      o.placedIndex = placed.size();
      o.start = x;
      o.open.borders.inlineStart = o.open.padding.inlineStart = LayoutUnit();
      metrics.unite(inlineBoxHeight(o.object->style()));
      placed.push_back({});
      open.push_back(o);
    }
    carried.clear();
    auto closeBox = [&](OpenBox o, LayoutUnit endX, bool endEdge) {
      FontHeight font = fontHeightOf(o.object->style());
      BoxStrut b = o.open.borders, p = o.open.padding;
      if (!endEdge) b.inlineEnd = p.inlineEnd = LayoutUnit();
      PhysicalBoxFragment::Init init;
      init.object = o.object;
      init.boxType = PhysicalBoxFragment::BoxType::InlineBox;
      init.size = toPhysicalSize({endX - o.start, font.lineHeight() + b.blockSum() + p.blockSum()}, wd.mode);
      init.borders = b.toPhysical(wd);
      init.padding = p.toPhysical(wd);
      init.scrollableOverflow = init.inkOverflow = {{}, init.size};
      init.isFirstLineStyle = line.isFirstLine;
      pending.push_back({o.placedIndex, -font.ascent - b.blockStart - p.blockStart});
      placed[o.placedIndex] = {PhysicalBoxFragment::create(std::move(init)), {o.start, LayoutUnit()}, o.object};
    };
    for (InlineItemResult& r : line.results) {
      const InlineItem* item = r.item;
      if (!item) continue;
      switch (item->type) {
        case InlineItem::Type::Text: case InlineItem::Type::Control: {
          if (r.endOffset <= r.startOffset && item->type == InlineItem::Type::Text) break;
          const style::ComputedStyle& s = *item->style;
          metrics.unite(inlineBoxHeight(s));
          FontHeight font = fontHeightOf(s);
          PhysicalTextFragment::Init init;
          init.text = static_cast<const LayoutText*>(item->object);
          init.itemsData = data;
          init.startOffset = r.startOffset;
          init.endOffset = r.endOffset;
          init.shape = r.shape;
          init.metrics = font;
          init.isFirstLine = line.isFirstLine;
          init.textType = item->type == InlineItem::Type::Control ? PhysicalTextFragment::TextType::FlowControl
                          : item->object->node() ? PhysicalTextFragment::TextType::Normal
                                                 : PhysicalTextFragment::TextType::Generated;
          init.size = toPhysicalSize({r.inlineSize, font.lineHeight()}, wd.mode);
          pending.push_back({placed.size(), -font.ascent});
          placed.push_back({PhysicalTextFragment::create(std::move(init)), {x, LayoutUnit()}, item->object});
          x += r.inlineSize;
          break;
        }
        case InlineItem::Type::OpenTag:
          metrics.unite(inlineBoxHeight(*item->style));
          open.push_back({static_cast<LayoutInline*>(item->object), placed.size(), x + r.marginInlineStart, r});
          placed.push_back({});  // slot for the InlineBox fragment: before its children, for paint order
          x += r.inlineSize;
          break;
        case InlineItem::Type::CloseTag:
          x += r.inlineSize;
          if (!open.empty() && open.back().object == item->object) {
            closeBox(open.back(), x - r.marginInlineEnd, true);
            open.pop_back();
          }
          break;
        case InlineItem::Type::AtomicInline: {
          auto* box = static_cast<LayoutBox*>(item->object);
          ConstraintSpaceBuilder b(space_, WritingDirectionMode(box->style().writingDirection()), true);
          b.setAvailableSize({available, kIndefiniteSize});
          b.setPercentageResolutionSize({available, kIndefiniteSize});
          b.setBaselineAlgorithmType(BaselineAlgorithmType::InlineBlock);
          ConstraintSpace childSpace = b.toConstraintSpace();
          RefPtr<const LayoutResult> result = BlockNode(box).layout(childSpace);
          const PhysicalBoxFragment& f = result->fragment();
          BoxStrut margins = box->marginsFor(available).toLogical(wd);
          LogicalSize size = toLogicalSize(f.size(), wd.mode);
          // CSS 2.1 §10.8.1: an inline-block's baseline is its last line box's, else its bottom margin edge.
          LayoutUnit above = margins.blockStart + (f.lastBaseline() ? *f.lastBaseline() : size.blockSize);
          LayoutUnit below = size.blockSize + margins.blockSum() - above;
          metrics.unite({above, below});
          pending.push_back({placed.size(), margins.blockStart - above});
          placed.push_back({result->fragmentRef(), {x + margins.inlineStart, LayoutUnit()}, nullptr});
          x += size.inlineSize + margins.inlineSum();
          break;
        }
        case InlineItem::Type::OutOfFlowPositioned:
          container_.addOutOfFlowChildCandidate(BlockNode(static_cast<LayoutBox*>(item->object)),
                                                {bp.inlineStart + x, blockEnd_});
          break;
        default: break;
      }
    }
    for (size_t i = open.size(); i-- > 0;) closeBox(open[i], x, false);
    carried = std::move(open);
    // CSS Text 3 §6.1 text-align (start/end resolve against the line's base direction).
    const LayoutUnit shift = inlineOffsetForTextAlign(*line.lineStyle, (available - x).clampNegativeToZero());
    for (const Pending& p : pending) placed[p.index].offset.blockOffset = metrics.ascent + p.top;
    LineBoxFragmentBuilder lineBuilder(block, wd);
    lineBuilder.setInlineSize(available);
    lineBuilder.setMetrics(metrics);
    lineBuilder.setIsFirstLine(line.isFirstLine);
    const uint32_t lineIndex = static_cast<uint32_t>(container_.childCount());
    for (Placed& p : placed) {
      if (!p.fragment) continue;
      LogicalOffset off{p.offset.inlineOffset + shift, p.offset.blockOffset};
      uint32_t childIndex = lineBuilder.addChild(p.fragment, off);
      InlineFragmentRef ref{block, 0, lineIndex, childIndex};
      if (p.object && p.object->isText()) static_cast<LayoutText*>(p.object)->addFragmentRef(ref);
      else if (p.object && p.object->isInline()) static_cast<LayoutInline*>(p.object)->addFragmentRef(ref);
    }
    if (!firstBaseline_) firstBaseline_ = blockEnd_ + metrics.ascent;
    lastBaseline_ = blockEnd_ + metrics.ascent;
    container_.addChild(lineBuilder.toLineBoxFragment(), {bp.inlineStart, blockEnd_});
    blockEnd_ += metrics.lineHeight();
  }
  return nullptr;
}

}  // namespace web::layout
