// CSS 2.1 §10.8 line boxes and UAX #9 L2 reordering, following Blink's LogicalLineBuilder: first every item in logical
// order with the box stack open and closing around them, then bidi reordering, which leaves the boxes to be found
// again.
#include "layout/inline/lines/logical_line_builder.h"

#include <algorithm>
#include <string>

#include "dom/element.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/inline/items/text_shaping.h"
#include "layout/layout_object.h"
#include "unicode/bidi.h"

namespace web::layout {

namespace {

// CSS 2.1 §10.8.1: an inline-block's baseline is that of its last line box, unless it has none or its overflow is not
// visible (BlockNode leaves the baseline unset then); then its bottom margin edge. A flex or grid container or a table
// gives its first baseline (CSS Align 3 §9.1). An orthogonal box has no baseline in this writing mode.
FontHeight baselineMetrics(const LayoutBox& box, const PhysicalBoxFragment& f, LayoutUnit over, LayoutUnit under,
                           WritingMode mode, FontBaseline baselineType) {
  const LayoutUnit blockSize = toLogicalSize(f.size(), mode).blockSize;
  std::optional<LayoutUnit> baseline;
  if (box.style().writingMode() == mode) {
    baseline = box.formattingContextKind() == FormattingContextKind::Block ? f.lastBaseline() : f.firstBaseline();
  }
  if (baseline) {
    FontHeight h = isFlippedLines(mode) ? FontHeight{blockSize - *baseline, *baseline}
                                        : FontHeight{*baseline, blockSize - *baseline};
    h.ascent += over;
    h.descent += under;
    return h;
  }
  const LayoutUnit total = blockSize + over + under;
  if (baselineType == FontBaseline::Alphabetic) return {total, LayoutUnit()};
  return {total - total / 2, total / 2};
}

LayoutUnit lineLeftOf(const PhysicalBoxStrut& s, WritingMode mode) {
  if (gfx::isHorizontal(mode)) return s.left;
  return mode == WritingMode::SidewaysLr ? s.bottom : s.top;
}

}  // namespace

bool isOriginallyInlineLevel(const LayoutObject& object) {
  // ComputedStyle does not keep the display from before blockification (a change request of this package asks for
  // Blink's OriginalDisplay). An element's author seldom changes this for an out-of-flow box, so its usual display
  // stands in.
  if (object.style().isInlineLevel()) return true;
  const dom::Node* node = object.node();
  if (!node || !node->isElementNode()) return false;
  const AtomicString& name = static_cast<const dom::Element&>(*node).localName();
  static const std::unordered_set<std::string> kInlineElements = {
      "a",     "abbr",   "acronym", "b",        "bdi",    "bdo",   "big",   "br",     "button", "canvas", "cite",
      "code",  "data",   "del",     "dfn",      "em",     "embed", "font",  "i",      "iframe", "img",    "input",
      "ins",   "kbd",    "label",   "map",      "mark",   "meter", "nobr",  "object", "output", "picture", "progress",
      "q",     "rp",     "rt",      "ruby",     "s",      "samp",  "select", "small", "span",   "strike", "strong",
      "sub",   "sup",    "svg",     "textarea", "time",   "tt",    "u",     "var",    "video",  "wbr"};
  return kInlineElements.count(name.string().toUtf8()) != 0;
}

void LogicalLineBuilder::createLine(LineInfo& line, LogicalLineItems& out) {
  using Type = InlineItem::Type;
  out.clear();
  InlineLayoutStateStack& states = *p_.states;
  InlineBoxState* box = states.onBeginPlaceItems(*line.lineStyle, p_.baseline, p_.lineHeightQuirk, out);
  for (const InlineItemResult& r : line.results) {
    const InlineItem& item = *r.item;
    switch (item.type) {
      case Type::Text: placeText(item, r, out, box); break;
      case Type::Control: placeControl(item, r, out, box); break;
      case Type::OpenTag: box = handleOpenTag(item, r, out); break;
      case Type::CloseTag: box = handleCloseTag(item, out, box); break;
      case Type::AtomicInline:
      // Only ::first-letter has an initial letter in Chrome, not an inline-block ::before: this one is an atomic
      // inline.
      case Type::InitialLetterBox: box = placeAtomicInline(item, r, out); break;
      case Type::ListMarker:
        // The outside marker sits on the first line box (positioned by the block flow), and makes one in quirks mode
        // too.
        if (p_.lineHeightQuirk) states.lineBoxState().ensureTextMetrics(*line.lineStyle, p_.baseline);
        break;
      case Type::OutOfFlowPositioned: {
        LogicalLineItem o;
        o.kind = LogicalLineItem::Kind::OutOfFlow;
        o.item = &item;
        o.result = &r;
        o.bidiLevel = r.bidiLevel;
        // An inline-level box takes its direction from where it is, a block-level one from its block container.
        o.containerDirection = isOriginallyInlineLevel(*item.object) ? item.direction() : p_.containerDirection;
        out.add(std::move(o));
        break;
      }
      case Type::Floating: {
        LogicalLineItem o;
        o.kind = LogicalLineItem::Kind::Float;
        o.item = &item;
        o.result = &r;
        o.bidiLevel = r.bidiLevel;
        out.add(std::move(o));
        break;
      }
      case Type::BidiControl: {
        LogicalLineItem o;
        o.kind = LogicalLineItem::Kind::BidiControl;
        o.item = &item;
        o.bidiLevel = r.bidiLevel;
        out.add(std::move(o));
        break;
      }
      default: break;  // blocks in inlines are the caller's; ruby items take no room until layout-ruby
    }
  }
  states.onEndPlaceItems(out, p_.baseline, p_.mode);
  if (p_.isBidiEnabled) {
    states.prepareForReorder(out);
    bidiReorder(line.baseDirection, out);
    states.updateAfterReorder(out);
  }
}

InlineBoxState* LogicalLineBuilder::handleOpenTag(const InlineItem& item, const InlineItemResult& r,
                                                  LogicalLineItems& out) {
  const bool needsBox = item.shouldCreateBoxFragment && !(p_.culledInlines && p_.culledInlines->count(item.object));
  InlineBoxState* box = p_.states->onOpenTag(item, r, needsBox, p_.baseline, p_.mode, out);
  // In quirks mode a box with nothing around it adds no strut (HTML's line height calculation quirk).
  if (!p_.lineHeightQuirk || !item.isEmptyItem) box->computeTextMetrics(*box->style, p_.baseline);
  return box;
}

InlineBoxState* LogicalLineBuilder::handleCloseTag(const InlineItem& item, LogicalLineItems& out, InlineBoxState* box) {
  if (p_.lineHeightQuirk && !item.isEmptyItem) box->ensureTextMetrics(*box->style, p_.baseline);
  return p_.states->onCloseTag(out, box, p_.baseline, p_.mode);
}

void LogicalLineBuilder::placeText(const InlineItem& item, const InlineItemResult& r, LogicalLineItems& out,
                                   InlineBoxState* box) {
  const bool empty = r.endOffset == r.startOffset;
  // Sideways writing modes do not combine (as measured; the line breaker gave the text 1em).
  if (r.isTextCombine && p_.mode != WritingMode::SidewaysRl && p_.mode != WritingMode::SidewaysLr)
    return placeTextCombine(item, r, out, box);
  if (empty && !r.isHyphenated) return;
  if (p_.lineHeightQuirk) box->ensureTextMetrics(*box->style, p_.baseline);
  if (box->includeUsedFonts) box->accumulateUsedFonts(r.shape, p_.baseline);
  if (!empty) {
    LogicalLineItem t;
    t.kind = LogicalLineItem::Kind::Text;
    t.item = &item;
    t.result = &r;
    t.shape = r.shape;
    t.startOffset = r.startOffset;
    t.endOffset = r.endOffset;
    t.rect.offset.blockOffset = box->currentTextTop(p_.baseline);
    t.inlineSize = r.isTextCombine ? LayoutUnit::fromFloatCeil(r.shape.width) : r.inlineSize;
    t.rect.size = {t.inlineSize, box->textHeight};
    t.bidiLevel = r.bidiLevel;
    t.isHyphenated = r.isHyphenated;
    if (item.isSymbolMarker) {
      // The box of a symbol is the symbol alone; the room it takes on the line has margins on both sides, -1px at its
      // start and 1em at its end, or a disclosure triangle's margin at its end (see symbolMarkerAdvance()).
      const LayoutUnit width(symbolMarkerWidth(*item.style));
      const style::ListStyleType& type = item.style->listStyleType();
      const bool disclosure = type.kind == style::ListStyleType::Kind::CounterStyle &&
                              (type.name == "disclosure-open" || type.name == "disclosure-closed");
      const LayoutUnit start = disclosure || !item.style->computedFontSize() ? LayoutUnit() : LayoutUnit(-1);
      t.rect.size.inlineSize = width;
      t.rect.offset.inlineOffset = item.direction() == TextDirection::Ltr ? start : t.inlineSize - width - start;
    }
    out.add(std::move(t));
  }
  if (r.isHyphenated) {
    // The room of the hyphen. It has no fragment: Chrome's text boxes leave it out and the painter draws it.
    LogicalLineItem s;
    s.kind = LogicalLineItem::Kind::Spacer;
    s.item = &item;
    s.result = &r;
    s.inlineSize = r.hyphenInlineSize;
    s.bidiLevel = r.bidiLevel;
    out.add(std::move(s));
  }
}

void LogicalLineBuilder::placeControl(const InlineItem& item, const InlineItemResult& r, LogicalLineItems& out,
                                      InlineBoxState* box) {
  // A generated break opportunity has no fragment.
  if (item.isGeneratedBreak || r.endOffset == r.startOffset) return;
  if (p_.lineHeightQuirk && !box->hasMetrics()) box->ensureTextMetrics(*box->style, p_.baseline);
  LogicalLineItem t;
  t.kind = LogicalLineItem::Kind::Text;
  t.item = &item;
  t.result = &r;
  t.shape = r.shape;
  t.startOffset = r.startOffset;
  t.endOffset = r.endOffset;
  t.rect.offset.blockOffset = box->currentTextTop(p_.baseline);
  t.rect.size = {r.inlineSize, box->textHeight};
  t.inlineSize = r.inlineSize;
  t.bidiLevel = r.bidiLevel;
  out.add(std::move(t));
}

// CSS Writing Modes 4 §9.1.3: combined text takes 1em in the inline direction of the line and sits across it,
// horizontally in the middle of the line's central baseline.
void LogicalLineBuilder::placeTextCombine(const InlineItem& item, const InlineItemResult& r, LogicalLineItems& out,
                                          InlineBoxState* box) {
  if (p_.lineHeightQuirk) box->ensureTextMetrics(*box->style, p_.baseline);
  const bool empty = r.endOffset == r.startOffset;
  LogicalLineItem t;
  t.kind = empty ? LogicalLineItem::Kind::Spacer : LogicalLineItem::Kind::Text;
  t.item = &item;
  t.result = &r;
  t.shape = r.shape;
  t.startOffset = r.startOffset;
  t.endOffset = r.endOffset;
  // Across the line the text box has the width of the text, not squeezed: as Chrome's text boxes report it. A text
  // wider than the line's font box starts at the line-under side of that box and overflows on the other.
  const LayoutUnit natural = LayoutUnit::fromFloatCeil(r.shape.width);
  const LayoutUnit top = box->currentTextTop(p_.baseline);
  const LayoutUnit bottom = top + box->textHeight;
  const LayoutUnit slack = gfx::layoutMax(box->textHeight - natural, LayoutUnit());
  t.rect.offset.blockOffset = bottom - natural - slack / 2;
  t.rect.size = {r.inlineSize, natural};
  t.inlineSize = r.inlineSize;
  t.bidiLevel = r.bidiLevel;
  out.add(std::move(t));
}

InlineBoxState* LogicalLineBuilder::placeAtomicInline(const InlineItem& item, const InlineItemResult& r,
                                                      LogicalLineItems& out) {
  // Its `vertical-align` works as an inline box's, around the one child it has.
  InlineBoxState* box = p_.states->onOpenTag(item, r, false, p_.baseline, p_.mode, out);
  placeLayoutResult(item, r, out, box);
  return p_.states->onCloseTag(out, box, p_.baseline, p_.mode);
}

void LogicalLineBuilder::placeLayoutResult(const InlineItem& item, const InlineItemResult& r, LogicalLineItems& out,
                                           InlineBoxState* box) {
  if (!r.layoutResult) return;
  const auto& object = static_cast<const LayoutBox&>(*item.object);
  const PhysicalBoxFragment& f = r.layoutResult->fragment();
  const PhysicalBoxStrut margins = object.marginsFor(p_.percentBase);
  // Line-relative margins of the box (CSS Writing Modes 4 §6.3).
  LayoutUnit over, under;
  switch (p_.mode) {
    case WritingMode::HorizontalTb: over = margins.top, under = margins.bottom; break;
    case WritingMode::SidewaysLr: over = margins.left, under = margins.right; break;
    default: over = margins.right, under = margins.left; break;
  }
  const FontHeight metrics = baselineMetrics(object, f, over, under, p_.mode, p_.baseline);
  if (box) box->metrics.unite(metrics);
  LogicalLineItem b;
  b.kind = LogicalLineItem::Kind::Box;
  b.item = &item;
  b.result = &r;
  b.layoutResult = r.layoutResult;
  b.rect.offset = {lineLeftOf(margins, p_.mode), over - metrics.ascent};
  b.rect.size = toLogicalSize(f.size(), p_.mode);
  b.inlineSize = r.inlineSize;
  b.bidiLevel = r.bidiLevel;
  out.add(std::move(b));
}

// UAX #9 L2 over the items of the line. L1 is done: the items' levels come from adjusted levels and the line breaker
// splits trailing spaces off (Blink's BidiReorder).
void LogicalLineBuilder::bidiReorder(TextDirection base, LogicalLineItems& line) {
  if (line.empty()) return;
  constexpr uint8_t kOpaque = LogicalLineItem::kOpaqueBidiLevel;
  std::vector<uint8_t> levels;
  levels.reserve(line.size());
  bool hasOpaque = false;
  for (const LogicalLineItem& item : line) {
    const bool opaque = item.isOpaqueToBidiReordering();
    levels.push_back(opaque ? kOpaque : item.bidiLevel);
    hasOpaque = hasOpaque || opaque;
  }
  // Opaque items take the level of what follows them; at the end of the line the paragraph's.
  if (hasOpaque) {
    uint8_t last = base == TextDirection::Ltr ? 0 : 1;
    for (size_t i = levels.size(); i; --i) {
      if (levels[i - 1] == kOpaque) levels[i - 1] = last;
      else last = levels[i - 1];
    }
  }
  std::vector<unicode::VisualRun> runs = unicode::reorderLine(levels, 0, levels.size());
  LogicalLineItems::Items visual;
  visual.reserve(line.size());
  for (const unicode::VisualRun& run : runs) {
    if (run.level & 1) {
      for (size_t i = run.end; i > run.start; --i) visual.push_back(std::move(line[i - 1]));
    } else {
      for (size_t i = run.start; i < run.end; ++i) visual.push_back(std::move(line[i]));
    }
  }
  line.swap(visual);
}

}  // namespace web::layout
