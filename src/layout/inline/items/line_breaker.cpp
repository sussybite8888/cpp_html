// LineBreaker (docs/design/layout.md §10): fills LineInfo per line, following Blink's LineBreaker state by state
// because the fragment offsets of the layout JSON expose its decisions (trailing spaces, which item a break falls in).
//   CSS Text 3 §4.1.2  phase II: collapsible spaces at the line start and end go, preserved ones hang.
//   CSS Text 3 §5      soft wrap opportunities (BreakOpportunities), §5.2 word-break, line-break, §5.5 overflow-wrap.
//   CSS Text 3 §5.3    soft hyphens and hyphenate-character.
//   CSS 2.1 §9.5.1     floats on the line, through LineFloatHandler.
#include "layout/inline/line_breaker.h"

#include <algorithm>

#include "base/utf.h"
#include "layout/inline/items/break_opportunities.h"
#include "layout/inline/items/text_shaping.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/length_utils.h"
#include "unicode/bidi.h"
#include "unicode/properties.h"

namespace web::layout {

namespace {

using Type = InlineItem::Type;
using style::ComputedStyle;

constexpr char16_t kSoftHyphen = 0xAD;

// ShapingLineBreaker's options.
enum ShapeLineOption : unsigned {
  kDontReshapeStart = 1,         // not at the start of the line: the item's start needs no reshaping
  kDontReshapeEndIfAtSpace = 2,  // kerning between the last character and trailing spaces does not show
  kNoResultIfOverflow = 4,       // the line will be broken again (overflow-wrap): no need for a result
};

LayoutUnit snappedWidth(float width) { return LayoutUnit::fromFloatCeil(width); }
LayoutUnit resultWidth(const InlineItemResult& r) {
  return r.inlineSize + (r.isHyphenated ? r.hyphenInlineSize : LayoutUnit());
}

bool isTrailableItemType(Type t) {
  return t != Type::AtomicInline && t != Type::OutOfFlowPositioned && t != Type::InitialLetterBox &&
         t != Type::ListMarker && t != Type::BlockInInline;
}

bool preservesWhiteSpaces(const ComputedStyle& s) {
  using C = style::EWhiteSpaceCollapse;
  return s.whiteSpaceCollapse() == C::Preserve || s.whiteSpaceCollapse() == C::BreakSpaces;
}
bool collapsesWhiteSpaces(const ComputedStyle& s) { return !preservesWhiteSpaces(s); }

// Blink's Character::ExpansionOpportunityCount with text-justify auto: every space, and both sides of an ideograph.
bool isCjkForJustification(uint32_t c) {
  if (c < 0x2E80) return false;
  using S = unicode::Script;
  const S s = unicode::script(c);
  if (s == S::Han || s == S::Hiragana || s == S::Katakana || s == S::Bopomofo) return true;
  return (c >= 0x3000 && c <= 0x303F) || (c >= 0xFF00 && c <= 0xFFEF);
}

// What `chws` applies to in the fonts that have it: the CJK punctuation block and the fullwidth forms' punctuation.
bool isFullwidthPunctuation(char16_t c) {
  if (c >= 0x3001 && c <= 0x303F) return true;
  if (c < 0xFF00 || c > 0xFF65) return false;
  return !unicode::isLetter(c) && !unicode::isNumber(c);
}

unsigned countExpansionOpportunities(StringView text, gfx::TextDirection dir, style::ETextJustify justify,
                                     bool& afterExpansion) {
  unsigned count = 0;
  const bool cjk = justify == style::ETextJustify::Auto || justify == style::ETextJustify::InterCharacter;
  const auto visit = [&](uint32_t c) {
    if (c == ' ' || c == '\t' || c == '\n' || c == 0xA0) {
      ++count;
      afterExpansion = true;
    } else if (cjk && isCjkForJustification(c)) {
      if (!afterExpansion) ++count;
      ++count;
      afterExpansion = true;
    } else {
      afterExpansion = false;
    }
  };
  if (dir == gfx::TextDirection::Ltr) {
    for (size_t i = 0; i < text.size();) visit(decodeUtf16(text, i));
  } else {
    for (size_t i = text.size(); i;) visit(decodeUtf16Backward(text, i));
  }
  return count;
}

}  // namespace

LineBreaker::LineBreaker(InlineNode node, Mode mode, const ConstraintSpace& space,
                         const LineLayoutOpportunity& opportunity,
                         const InlineBreakToken* token, ExclusionSpace*)
    : node_(node), mode_(mode), space_(space), opportunity_(opportunity) {
  data_ = node_.itemsData(false);
  if (token) {
    itemIndex_ = token->itemIndex();
    textOffset_ = token->textOffset();
    previousLineHadForcedBreak_ = token->isForcedBreak();
    // CSS 2.1 §9.4.2, §16.1: empty lines (floats at the start, say) before this one do not make it not the first.
    if (data_) {
      const std::vector<InlineItem>& items = data_->items;
      const uint32_t first = data_->firstContentItem;
      isFirstFormattedLine_ = itemIndex_ < first ||
          (itemIndex_ == first && (first >= items.size() || textOffset_ <= items[first].startOffset));
    }
  }
  // CSS Text 3 §7.1: the first formatted line of an element. An anonymous box after a sibling does not start one (as
  // measured, as Blink's CanContainFirstFormattedLine).
  if (const LayoutBox* box = node_.box(); box && box->isAnonymous() && box->previousSibling())
    isFirstFormattedLine_ = false;
  data_ = node_.itemsData(isFirstFormattedLine_);
}

LineBreaker::~LineBreaker() = default;

bool LineBreaker::isFinished() const { return !data_ || itemIndex_ >= data_->items.size(); }

LayoutUnit LineBreaker::availableWidth() const {
  const LayoutUnit width = overrideAvailableWidth_ ? *overrideAvailableWidth_ : opportunity_.availableInlineSize();
  // Below LayoutUnit::max() so that the position can pass it.
  return gfx::layoutMin(width, LayoutUnit::nearlyMax());
}

LayoutUnit LineBreaker::lineAvailableWidth() const {
  return gfx::layoutMin(opportunity_.availableInlineSize(), LayoutUnit::nearlyMax());
}

void LineBreaker::moveToNextOf(const InlineItem& item) {
  textOffset_ = item.endOffset;
  ++itemIndex_;
}

void LineBreaker::moveToNextOf(const InlineItemResult& r) {
  textOffset_ = r.endOffset;
  if (r.endOffset == r.item->endOffset) itemIndex_ = r.itemIndex + 1;
  else itemIndex_ = r.itemIndex;
}

InlineItemResult& LineBreaker::addItem(const InlineItem& item, uint32_t endOffset, LineInfo& line) {
  line.results.emplace_back();
  InlineItemResult& r = line.results.back();
  r.item = &item;
  r.itemIndex = itemIndex_;
  r.startOffset = textOffset_;
  r.endOffset = endOffset;
  r.bidiLevel = item.type == Type::ListMarker ? 0 : item.bidiLevel;  // Blink's BidiLevelForReorder
  return r;
}

bool LineBreaker::canBreakAfterLast(const LineInfo& line) const {
  return !line.results.empty() && line.results.back().canBreakAfter;
}

bool LineBreaker::isBreakable(uint32_t offset) const { return breaks_ && breaks_->isBreakable(offset); }

void LineBreaker::computeCanBreakAfter(InlineItemResult& r) const {
  if (!autoWrap_) {
    r.canBreakAfter = false;
    return;
  }
  r.canBreakAfter = isBreakable(r.endOffset);
  // An out-of-flow box is no place to break at (Chrome keeps the word and the box together): text up to one that is not followed
  // by a space moves to the next line with it, as it does with a close tag that follows (csswg-drafts#8972).
  if (r.canBreakAfter && r.item->type == Type::Text && r.endOffset == r.item->endOffset && r.endOffset > 0 &&
      r.itemIndex + 1 < data_->items.size() && data_->items[r.itemIndex + 1].type == Type::OutOfFlowPositioned &&
      !isBreakableSpace(text()[r.endOffset - 1])) {
    r.canBreakAfter = false;
    return;
  }
  // As measured, what comes before an atomic inline breaks before it whatever it is: `(`, `"` and U+00A0 too, though
  // not before U+FFFC in text (UAX #14 LB20 comes after LB14 and LB19 there).
  const StringView t = text();
  if (r.canBreakAfter || r.endOffset != r.item->endOffset || r.endOffset >= t.size() || t[r.endOffset] != 0xFFFC) return;
  for (size_t i = r.itemIndex + 1; i < data_->items.size(); ++i) {
    const Type type = data_->items[i].type;
    if (type == Type::OpenTag || type == Type::CloseTag) continue;
    r.canBreakAfter = type == Type::AtomicInline;
    return;
  }
}

// After text that did not wrap, in what does: an opportunity after a space is controlled by the box of the space (CSS
// Text 3 §5.1), which does not wrap.
void LineBreaker::computeCanBreakAfterNoWrap(InlineItemResult& r) const {
  if (!r.endOffset || !isBreakableSpace(text()[r.endOffset - 1])) computeCanBreakAfter(r);
}

// CSS Text 3 §5.2 word-break, §5.5 overflow-wrap, §5.2 line-break and §4.1.2 break-spaces: what the text of this style
// breaks at, and whether anywhere is allowed when nothing else fits.
void LineBreaker::setCurrentStyle(const ComputedStyle& s) {
  if (&s == currentStyle_) return;
  currentStyle_ = &s;
  autoWrap_ = s.textWrapMode() == style::ETextWrapMode::Wrap;
  if (!autoWrap_) return;
  LineBreakType type = LineBreakType::Normal;
  switch (s.wordBreak()) {
    case style::EWordBreak::Normal:
    case style::EWordBreak::AutoPhrase:  // no phrase segmenter: behaves as normal, as the plan says
      breakAnywhereIfOverflow_ = false;
      break;
    case style::EWordBreak::BreakAll:
      type = LineBreakType::BreakAll;
      breakAnywhereIfOverflow_ = false;
      break;
    case style::EWordBreak::BreakWord: breakAnywhereIfOverflow_ = true; break;
    case style::EWordBreak::KeepAll:
      type = LineBreakType::KeepAll;
      breakAnywhereIfOverflow_ = false;
      break;
  }
  if (!breakAnywhereIfOverflow_) {
    // `anywhere` counts for min-content as well, `break-word` only for layout (CSS Text 3 §5.5).
    breakAnywhereIfOverflow_ = s.overflowWrap() == style::EOverflowWrap::Anywhere ||
                               (s.overflowWrap() == style::EOverflowWrap::BreakWord && mode_ == Mode::Content);
  }
  if (s.lineBreak() == style::ELineBreak::Anywhere) {
    type = LineBreakType::BreakCharacter;
    breakAnywhereIfOverflow_ = false;
  }
  if (overrideBreakAnywhere_ && breakAnywhereIfOverflow_) type = LineBreakType::BreakCharacter;
  softHyphenEnabled_ = s.hyphens() != style::EHyphens::None;
  breakSpaces_ = s.whiteSpaceCollapse() == style::EWhiteSpaceCollapse::BreakSpaces;
  breaks_ = breakOpportunitiesFor(*data_, type, s.lineBreak(), breakSpaces_, s);
}

void LineBreaker::computeBaseDirection() {
  if (!data_->hasUnicodeBidiPlainText) {
    baseDirection_ = node_.style().direction();
    return;
  }
  // UAX #9 P2-P3 per paragraph, a paragraph ends at a forced break (CSS Writing Modes 4 §2.4.3). Found once per
  // paragraph, whatever the number of its lines.
  const StringView t = text();
  size_t start = std::min<size_t>(textOffset_, t.size()), end = start;
  if (end < paragraphEnd_ && paragraphEnd_ <= t.size()) return;
  while (start && t[start - 1] != '\n') --start;
  while (end < t.size() && t[end] != '\n') ++end;
  paragraphEnd_ = end;
  baseDirection_ = node_.style().direction();
  bool foundStrong = false;
  const unicode::Direction d = unicode::detectBaseDirection(t.substr(start, end - start), &foundStrong);
  if (foundStrong) baseDirection_ = d == unicode::Direction::Rtl ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr;
}

void LineBreaker::prepareNextLine(LineInfo& line) {
  line = LineInfo();
  data_ = node_.itemsData(isFirstFormattedLine_);
  state_ = State::Continue;
  trailingWhitespace_ = Whitespace::Leading;
  trailingCollapsibleSpace_.reset();
  hyphenIndex_.reset();
  overrideAvailableWidth_.reset();
  overrideBreakAnywhere_ = false;
  isAfterForcedBreak_ = false;
  forceNonEmptyIfLastLine_ = false;
  hasPendingFloat_ = false;
  lastRewind_.reset();
  currentStyle_ = nullptr;
  breaks_ = nullptr;

  line.isFirstLine = isFirstFormattedLine_;
  line.lineStyle = data_->blockStyle ? data_->blockStyle.get() : &node_.style();
  line.startOffset = textOffset_;
  const ComputedStyle& lineStyle = *line.lineStyle;

  computeBaseDirection();
  line.baseDirection = baseDirection_;

  // CSS Text 3 §7.1 text-indent: the first formatted line, also after forced breaks with `each-line`, the inverse with
  // `hanging`. Percentages of the containing block, 0 for intrinsic sizes (CSS Sizing 3 §5.2.1).
  const style::TextIndent& indent = lineStyle.textIndent();
  bool useIndent = isFirstFormattedLine_ || (previousLineHadForcedBreak_ && indent.eachLine);
  if (indent.hanging) useIndent = !useIndent;
  if (useIndent) {
    const LayoutUnit base = mode_ == Mode::Content ? opportunity_.availableFloatInlineSize() : LayoutUnit();
    line.textIndent = resolveLengthOrZero(indent.length, base);
  }
  // Inline boxes that started on an earlier line: their style at the line start, for atomic inlines before any text.
  if (!isFinished()) {
    const InlineItem& item = currentItem();
    const LayoutObject* parent = item.object && item.type != Type::OpenTag ? item.object->parent() : nullptr;
    setCurrentStyle(parent && !parent->isView() ? parent->style() : lineStyle);
  } else {
    setCurrentStyle(lineStyle);
  }
  // Tab stops measure from the start of the indented line (Blink: "This lets tab positions to align regardless of
  // 'text-indent'": the position starts at the indent).
  if (data_->hasClonedDecorations) recalcClonedBoxDecorations();
  position_ = line.textIndent + clonedBoxDecorationsInitialSize_;
  applyTextWrap(line);
  line.availableWidth = lineAvailableWidth();

  // Blink's LineInfo::ComputeNeedsAccurateEndPosition: where the end of the line decides where everything goes.
  switch (lineStyle.textAlign()) {
    case style::ETextAlign::End:
      line.needsAccurateEndPosition = baseDirection_ == gfx::TextDirection::Ltr;
      break;
    case style::ETextAlign::Start:
    case style::ETextAlign::MatchParent:
      line.needsAccurateEndPosition = baseDirection_ == gfx::TextDirection::Rtl;
      break;
    case style::ETextAlign::Left:
    case style::ETextAlign::WebkitLeft: break;
    default: line.needsAccurateEndPosition = true; break;
  }
}

void LineBreaker::nextLine(LineInfo* out) {
  LineInfo& line = *out;
  const uint32_t startItem = itemIndex_, startOffset = textOffset_;
  prepareNextLine(line);
  breakLine(line);
  // Every line must consume something, or a caller looping until isFinished() never ends. Rewinding over everything
  // should never come to this; if it does the current item goes on this line regardless.
  if (itemIndex_ == startItem && textOffset_ == startOffset && !isFinished()) moveToNextOf(data_->items[itemIndex_]);
  finishLine(line);
}

void LineBreaker::breakLine(LineInfo& line) {
  const std::vector<InlineItem>& items = data_->items;
  // In min-content the line overflows at the first opportunity: no need to look for what fits. A negative text-indent
  // does leave room in the first line (as measured).
  if (mode_ == Mode::MinContent && position_ >= LayoutUnit()) state_ = State::Overflow;
  while (state_ != State::Done) {
    // Also at the end of the items, because the last item may have caused the overflow. Text that does not wrap counts
    // as well: there can be an opportunity before it, or a <wbr>.
    if (state_ == State::Continue && position_ > availableWidthToFit()) handleOverflow(line);
    // Min-content starts as overflowing, but breaking anywhere still applies to what is on the line.
    else if (state_ == State::Overflow && mode_ == Mode::MinContent && breakAnywhereIfOverflow_ &&
             !overrideBreakAnywhere_ && position_ > availableWidthToFit())
      handleOverflow(line);
    // Overflowing already: the first opportunity after the last item ends the line.
    if (state_ == State::Overflow && canBreakAfterLast(line)) state_ = State::Trailing;
    if (itemIndex_ >= items.size()) {
      line.isLastLine = true;
      return;
    }
    if (state_ == State::Done) return;
    const InlineItem& item = items[itemIndex_];
    switch (item.type) {
      case Type::Text:
        if (item.length()) handleText(item, line);
        else handleEmptyText(item, line);
        continue;
      case Type::OpenTag: handleOpenTag(item, line); continue;
      case Type::CloseTag: handleCloseTag(item, line); continue;
      case Type::Control: handleControlItem(item, line); continue;
      case Type::Floating: handleFloat(item, line); continue;
      case Type::BidiControl: handleBidiControlItem(item, line); continue;
      case Type::BlockInInline: handleBlockInInline(item, line); continue;
      default: break;
    }
    // Items from here on are not trailable: break at the earliest opportunity if the line is done. Boxes that start
    // right before the item stay with it (finishLine takes them off), and a box with nothing in it does not hide the
    // opportunity before it (as measured: `a <span></span><img>` breaks before the image).
    if (state_ == State::Trailing) {
      const std::vector<InlineItemResult>& results = line.results;
      size_t last = results.size();
      while (last) {
        if (results[last - 1].item->type == Type::OpenTag) {
          --last;
        } else if (results[last - 1].item->type == Type::CloseTag && last >= 2 &&
                   results[last - 2].item->object == results[last - 1].item->object) {
          last -= 2;
        } else {
          break;
        }
      }
      if (last && results[last - 1].canBreakAfter) return;
    }
    if (item.type == Type::AtomicInline || item.type == Type::InitialLetterBox) {
      handleAtomicInline(item, line);
    } else if (item.type == Type::OutOfFlowPositioned) {
      handleOutOfFlowPositioned(item, line);
    } else if (item.type == Type::ListMarker) {
      addItem(item, line);
      forceNonEmptyIfLastLine_ = true;  // the marker needs a line box to sit on when nothing else makes one
      moveToNextOf(item);
    } else {
      // Ruby items belong to layout-ruby, which is not there yet: they take no room and do not stop the line.
      addItem(item, line);
      moveToNextOf(item);
    }
  }
}

// --- Text ------------------------------------------------------------------------------------------------------------

void LineBreaker::handleEmptyText(const InlineItem& item, LineInfo& line) {
  InlineItemResult& r = addItem(item, line);
  if (item.isEmptyTextCombine) {
    r.isTextCombine = line.hasTextCombine = r.shouldCreateLineBox = true;
    r.inlineSize = LayoutUnit(item.style->computedFontSize());
    position_ += r.inlineSize;
    trailingWhitespace_ = Whitespace::Unknown;
  }
  moveToNextOf(item);
}

// CSS Text 3 §4.1.2: preserved spaces at the start of the text or after a forced break keep their width. They are a
// result of their own, as measured in Chrome (a text box ends after them), and an opportunity follows them. Blink's
// InsertBreakOpportunityAfterLeadingPreservedSpaces.
bool LineBreaker::handleLeadingPreservedSpaces(const InlineItem& item, LineInfo& line) {
  const StringView t = text();
  if (t[textOffset_] != ' ' || (textOffset_ && t[textOffset_ - 1] != '\n')) return false;
  uint32_t end = textOffset_ + 1;
  while (end < item.endOffset && isBreakableSpace(t[end])) ++end;
  const float width = item.positions->position(end) - item.positions->position(textOffset_);
  // With break-spaces, spaces that do not fit wrap like any text.
  if (breakSpaces_ && snappedWidth(width) > remainingAvailableWidth()) return false;
  InlineItemResult& r = addItem(item, end, line);
  r.shouldCreateLineBox = true;
  r.shape = lineView(item, r.startOffset, end, kDontReshapeEndIfAtSpace);
  r.inlineSize = snappedWidth(r.shape.width).clampNegativeToZero();
  computeCanBreakAfter(r);
  position_ += r.inlineSize;
  trailingWhitespace_ = Whitespace::Unknown;
  moveToNextOf(r);
  return true;
}

void LineBreaker::handleText(const InlineItem& item, LineInfo& line) {
  setCurrentStyle(*item.style);
  // When the line is done, only trailing spaces still belong to it. U+3000 at the start of an item only when an
  // opportunity comes after its run, as measured.
  if (state_ == State::Trailing) {
    const StringView t = text();
    if (autoWrap_ && isBreakableSpace(t[textOffset_])) return handleTrailingSpaces(item, line);
    if (autoWrap_ && t[textOffset_] == 0x3000) {
      uint32_t end = textOffset_;
      while (end < t.size() && isHangingSpace(t[end])) ++end;
      if (textOffset_ > item.startOffset || isBreakable(end)) return handleTrailingSpaces(item, line);
    }
    state_ = State::Done;
    return;
  }
  // The text before may have ended in a soft hyphen because the line could have ended there. It goes on.
  if (hyphenIndex_) position_ -= removeHyphen(line);
  // CSS Text 3 §4.1.2: a collapsible space at the start of a line goes. Most are handled as trailing spaces of the line
  // before; this is the case of the text after a forced break, a wbr or the first line.
  if (trailingWhitespace_ == Whitespace::Leading) {
    if (collapsesWhiteSpaces(*item.style)) {
      if (text()[textOffset_] == ' ') {
        ++textOffset_;  // collapsible spaces are single after phase I
        if (textOffset_ == item.endOffset) return handleEmptyText(item, line);
      }
    } else if (autoWrap_ && handleLeadingPreservedSpaces(item, line)) {
      return;
    }
  }

  InlineItemResult& r = addItem(item, line);
  r.shouldCreateLineBox = true;
  const ComputedStyle& style = *item.style;
  r.isTextCombine = style.textCombineUpright() == style::ETextCombineUpright::All &&
      !gfx::isHorizontal(style.writingMode());
  if (r.isTextCombine) line.hasTextCombine = true;
  if (autoWrap_ && !r.isTextCombine) {
    const bool nothingFits = mode_ == Mode::MinContent && state_ == State::Overflow;
    if (nothingFits && !breakSpaces_ && isBreakableSpace(text()[textOffset_]) && line.results.size() > 1) {
      // Nothing fits in min-content: these spaces are the end of what is on the line, and hang.
      line.results.pop_back();
      state_ = State::Trailing;
      return handleTrailingSpaces(item, line);
    }
    // The widest of the words only says the width of this line when nothing comes before the first of them.
    if (nothingFits && position_ == LayoutUnit() && handleTextForFastMinContent(r, item, line)) {
      position_ += r.inlineSize;
      state_ = State::Trailing;
      moveToNextOf(r);
      return;
    }
    const LayoutUnit available = remainingAvailableWidth();
    const size_t index = line.results.size() - 1;
    const BreakResult result = breakText(r, item, available, available, line);
    position_ += resultWidth(r);
    moveToNextOf(r);
    if (result == BreakResult::Success) {
      if (line.results[index].endOffset < item.endOffset) {
        // A break point inside the item, with text after it: the line ends after the trailing spaces.
        state_ = State::Trailing;
        return handleTrailingSpaces(item, line, line.results[index].endOffset == line.results[index].startOffset);
      }
      // A break at the end of the item, but items that prohibit breaking before them may follow.
      return;
    }
    // kNoResultIfOverflow: the result only says that it does not fit, so the line is broken again (Blink's HandleText).
    const InlineItemResult& broken = line.results[index];
    if (state_ == State::Overflow && (broken.shape.result || broken.endOffset == broken.startOffset)) {
      // Already overflowing with no earlier opportunity: this text was cut at its first one.
      if (broken.canBreakAfter) {
        state_ = State::Trailing;
        if (broken.endOffset < item.endOffset) {
          return handleTrailingSpaces(item, line, broken.endOffset == broken.startOffset);
        }
      }
      return;
    }
    return handleOverflow(line);
  }
  // Until the end of the item without wrapping; a <wbr> earlier on this line can make that less than the whole item.
  r.shape = lineView(item, r.startOffset, item.endOffset, kDontReshapeStart);
  r.inlineSize = snappedWidth(r.shape.width).clampNegativeToZero();
  if (r.isTextCombine) r.inlineSize = LayoutUnit(style.computedFontSize());
  trailingWhitespace_ = Whitespace::Unknown;
  position_ += r.inlineSize;
  moveToNextOf(item);
}

// Min-content: the widest of the words of this item, without making results or views per word (Blink's
// HandleTextForFastMinContent). A word's trailing spaces hang.
bool LineBreaker::handleTextForFastMinContent(InlineItemResult& r, const InlineItem& item, LineInfo&) {
  const TextPositions& p = *item.positions;
  const StringView t = text();
  std::shared_ptr<const BreakOpportunities> breaks = breaks_;
  if (breakAnywhereIfOverflow_ && !overrideBreakAnywhere_) {
    // `overflow-wrap: anywhere` and `word-break: break-word`: every character boundary counts.
    breaks =
        breakOpportunitiesFor(*data_, LineBreakType::BreakCharacter, currentStyle_->lineBreak(), false, *currentStyle_);
  }
  uint32_t start = r.startOffset, lastEnd = 0;
  LayoutUnit width;
  while (start < item.endOffset) {
    uint32_t end = breaks->next(start + 1);
    // As measured, an opportunity or a forced break at the end of the item takes the last word along, with what closes
    // after it. When there is only one word that is left to the normal path.
    if (!lastEnd && end >= item.endOffset) break;
    if (end > item.endOffset && (item.endOffset >= t.size() || t[item.endOffset] != '\n')) break;
    end = std::min(end, item.endOffset);
    uint32_t wordEnd = end;
    if (!breakSpaces_)
      while (wordEnd > start + 1 && isBreakableSpace(t[wordEnd - 1])) --wordEnd;
    // A soft hyphen adds the hyphen when it breaks: leave this to the slower path.
    if (t[wordEnd - 1] == kSoftHyphen) return false;
    const float x0 = p.position(start), x1 = p.position(wordEnd);
    width = gfx::layoutMax(width, snappedWidth(x1 - x0));
    lastEnd = end;
    start = end;
  }
  if (!lastEnd) return false;  // one word: the normal path handles its end, which may join the next item
  r.inlineSize = width;
  r.endOffset = lastEnd;
  r.canBreakAfter = true;
  trailingWhitespace_ = Whitespace::Unknown;
  return true;
}

// The caller's line ends after this text's spaces: collapsible ones are dropped, preserved ones hang in a result of
// their own with the paragraph's level (CSS Text 3 §4.1.2, UAX #9 L1).
void LineBreaker::handleTrailingSpaces(const InlineItem& item, LineInfo& line, bool startsTheRun) {
  const StringView t = text();
  uint32_t offset = textOffset_;
  const uint32_t end = item.endOffset;
  setCurrentStyle(*item.style);
  if (!autoWrap_ || offset >= end) {
    state_ = offset >= end ? state_ : State::Done;
    return;
  }
  const bool collapses = collapsesWhiteSpaces(*item.style);
  // As measured, U+3000 hangs in collapsible text too. A collapsible space around it stays on the line in some cases,
  // as collapsible spaces never do elsewhere: when the run of spaces starts at the start of the item, one before it is
  // a result of its own and one after it goes; when the run comes after other text, one after it is in its result.
  const bool keepSpaceBeforeIdeographic = collapses && startsTheRun && t[offset] == ' ' && offset + 1 < end &&
                                          t[offset + 1] == 0x3000;
  if (collapses && t[offset] != 0x3000 && !keepSpaceBeforeIdeographic) {
    if (t[offset] != ' ') {
      state_ = State::Done;
      return;
    }
    if (!line.results.empty() && line.results.back().item == &item && !line.results.back().hasOnlyTrailingSpaces) {
      line.results.back().trailingSpaceWidth =
          snappedWidth(item.positions->position(offset + 1) - item.positions->position(offset));
    }
    ++offset;
    trailingWhitespace_ = Whitespace::Collapsed;
    textOffset_ = offset;
    if (offset == end) {
      itemIndex_ = static_cast<uint32_t>(&item - data_->items.data()) + 1;
      return;  // spaces may go on in the next item
    }
    state_ = State::Done;
    return;
  }
  if (breakSpaces_) {
    state_ = State::Done;
    return;
  }
  uint32_t spaceEnd = offset;
  if (keepSpaceBeforeIdeographic) {
    spaceEnd = offset + 1;
  } else {
    const auto hangs = [&](char16_t c) { return collapses && startsTheRun ? c == 0x3000 : isHangingSpace(c); };
    while (spaceEnd < end && hangs(t[spaceEnd])) ++spaceEnd;
  }
  if (spaceEnd == offset) {
    state_ = State::Done;
    return;
  }
  InlineItemResult& r = addItem(item, spaceEnd, line);
  r.shouldCreateLineBox = true;
  r.hasOnlyTrailingSpaces = true;
  r.hasHangingTrailingSpace = true;
  r.shape = lineView(item, offset, spaceEnd, kDontReshapeStart | kDontReshapeEndIfAtSpace);
  r.inlineSize = snappedWidth(r.shape.width);
  r.trailingSpaceWidth = r.inlineSize;
  r.bidiLevel = baseDirection_ == gfx::TextDirection::Rtl ? 1 : 0;
  r.canBreakAfter = spaceEnd < end ? true : autoWrap_ && isBreakable(spaceEnd);
  position_ += r.inlineSize;
  trailingWhitespace_ = Whitespace::Preserved;
  moveToNextOf(r);
  if (spaceEnd < end && !(collapses && isHangingSpace(t[spaceEnd]))) state_ = State::Done;
}

// The view of [start, end) of a text item: a sub-range of its shape result, or, when an edge cuts what the shaper made
// depend on the other side (HarfBuzz's unsafe-to-break), a new result with that edge shaped again. CSS Text 3 §4 asks
// for shaping to work on the line's own text; this is ShapingLineBreaker's reshaping.
ShapeResultView LineBreaker::lineView(const InlineItem& item, uint32_t start, uint32_t end, unsigned options) const {
  const TextPositions& p = *item.positions;
  ShapedText whole{item.shapeResult, item.fontRuns};
  // CSS Text 4 §4.2: fullwidth punctuation next to each other lose half their width without the shaper saying that the
  // two depend on each other. An opening bracket that starts a line has its whole width (as measured): shaped on its
  // own.
  const StringView t = text();
  const bool startCuts = start > item.startOffset && start < t.size() && !(options & kDontReshapeStart) &&
                         isFullwidthPunctuation(t[start - 1]) && isFullwidthPunctuation(t[start]) &&
                         item.style->textSpacingTrim() != style::ETextSpacingTrim::SpaceAll;
  const bool reshapeStart = start > item.startOffset && (!p.isSafeToBreak(start) || startCuts) &&
      !(options & kDontReshapeStart);
  const bool reshapeEnd = end < item.endOffset && !p.isSafeToBreak(end) &&
                          !((options & kDontReshapeEndIfAtSpace) && isBreakableSpace(t[end]));
  const auto [from, to] = glyphRangeFor(*item.shapeResult, start, end);
  if (!reshapeStart && !reshapeEnd) {
    if (start == item.startOffset && end == item.endOffset) return viewOf(whole, from, to);
    ShapeResultView view;
    view.startGlyph = from;
    view.endGlyph = to;
    view.result = item.shapeResult;
    view.fontRuns = item.fontRuns;
    view.width = p.position(end) - p.position(start);
    view.startOffsetX = item.direction() == gfx::TextDirection::Rtl ? p.width() - p.position(end) : p.position(start);
    if (!item.fontRuns) return view;
    // Several fonts: this line gets a result of its own, so that its usedFonts() are what is on this line.
    auto own = std::make_shared<fonts::ShapeResult>();
    own->direction = item.direction();
    own->textStart = start;
    own->textEnd = end;
    own->glyphs.assign(item.shapeResult->glyphs.begin() + from, item.shapeResult->glyphs.begin() + to);
    own->width = view.width;
    auto runs = std::make_shared<GlyphFontRuns>();
    view.forEachFontRun([&](const fonts::Font* font, uint32_t a, uint32_t) {
      RefPtr<fonts::Font> f(const_cast<fonts::Font*>(font));
      if (!own->font) own->font = f;
      else if (f != own->font && std::find(own->extraFonts.begin(), own->extraFonts.end(), f) == own->extraFonts.end())
        own->extraFonts.push_back(f);
      runs->push_back({a - from, std::move(f)});
    });
    if (!own->font) own->font = item.shapeResult->font;
    ShapeResultView out;
    out.result = std::move(own);
    out.endGlyph = to - from;
    out.width = view.width;
    if (runs->size() > 1) out.fontRuns = std::move(runs);
    return out;
  }
  // Reshape from the edge to the nearest safe point.
  const uint32_t firstSafe = reshapeStart ? std::min(std::max(p.nextSafe(start), start + (startCuts ? 1 : 0)), end)
      : start;
  const uint32_t lastSafe = reshapeEnd ? std::max(p.previousSafe(end), firstSafe) : end;
  const ComputedStyle& style = *item.style;
  const gfx::TextDirection dir = item.direction();
  auto own = std::make_shared<fonts::ShapeResult>();
  own->direction = dir;
  own->textStart = start;
  own->textEnd = end;
  auto runs = std::make_shared<GlyphFontRuns>();
  const auto appendShaped = [&](const std::shared_ptr<const fonts::ShapeResult>& source,
                                const std::shared_ptr<const GlyphFontRuns>& sourceRuns, uint32_t a, uint32_t b) {
    ShapeResultView v;
    v.result = source;
    v.fontRuns = sourceRuns;
    v.startGlyph = a;
    v.endGlyph = b;
    const uint32_t base = static_cast<uint32_t>(own->glyphs.size());
    v.forEachFontRun([&](const fonts::Font* font, uint32_t x, uint32_t) {
      RefPtr<fonts::Font> f(const_cast<fonts::Font*>(font));
      if (!own->font) own->font = f;
      else if (f != own->font && std::find(own->extraFonts.begin(), own->extraFonts.end(), f) == own->extraFonts.end())
        own->extraFonts.push_back(f);
      if (runs->empty() || runs->back().font != f) runs->push_back({base + (x - a), std::move(f)});
    });
    own->glyphs.insert(own->glyphs.end(), source->glyphs.begin() + a, source->glyphs.begin() + b);
    for (uint32_t i = a; i < b; ++i) own->width += source->glyphs[i].advance;
  };
  const auto appendRange = [&](uint32_t a, uint32_t b, bool safe) {
    if (a >= b) return;
    if (safe) {
      const auto [x, y] = glyphRangeFor(*item.shapeResult, a, b);
      appendShaped(item.shapeResult, item.fontRuns, x, y);
    } else {
      const ShapedText shaped = shapeTextRange(*data_, style, dir, a, b, startCuts && a == start);
      appendShaped(shaped.result, shaped.fontRuns, 0, static_cast<uint32_t>(shaped.result->glyphs.size()));
    }
  };
  if (dir == gfx::TextDirection::Ltr) {
    appendRange(start, firstSafe, false);
    appendRange(firstSafe, lastSafe, true);
    appendRange(lastSafe, end, false);
  } else {
    appendRange(lastSafe, end, false);
    appendRange(firstSafe, lastSafe, true);
    appendRange(start, firstSafe, false);
  }
  if (!own->font) own->font = item.shapeResult->font;
  ShapeResultView out;
  out.result = std::move(own);
  out.endGlyph = static_cast<uint32_t>(out.result->glyphs.size());
  out.width = out.result->width;
  if (runs->size() > 1) out.fontRuns = std::move(runs);
  return out;
}

ShapeResultView LineBreaker::shapeToEnd(const InlineItem& item, uint32_t start, unsigned options) const {
  return lineView(item, start, item.endOffset, options);
}

// Blink's ShapingLineBreaker::ShapeLine: the last opportunity that fits `available`, or the first one after if none
// does. Spaces after an opportunity's word hang: an opportunity after spaces fits when its word does, and the result
// stops at the end of the word, leaving the spaces to handleTrailingSpaces. False: kNoResultIfOverflow and it
// overflows.
bool LineBreaker::shapeLine(const InlineItem& item, uint32_t start, LayoutUnit available, unsigned options,
                            LineBreakResultData& out) {
  const TextPositions& p = *item.positions;
  const StringView t = text();
  const uint32_t itemEnd = item.endOffset;
  out = LineBreakResultData();
  // Positions snap to the layout unit the way line widths do: the start floors, widths ceil.
  const float startPosition = p.position(start);
  const float distance = (LayoutUnit::fromFloatFloor(startPosition) + available).toFloat() - startPosition;
  const uint32_t candidate = p.offsetForDistance(start, distance);
  // CSS Text 3 §5.3 asks for a hyphen only where a line breaks. Chrome also shows one at the end of the text and before
  // spaces that hang, whatever `hyphens` says, and takes it off when more of the line follows (max-content lays out no
  // lines: it has none).
  const auto endsInSoftHyphen = [&](uint32_t end, bool beforeHangingSpaces = false) {
    if (end <= start || t[end - 1] != kSoftHyphen || mode_ == Mode::MaxContent) return false;
    return end == t.size() || beforeHangingSpaces || softHyphenEnabled_;
  };
  if (candidate >= itemEnd) {
    out.breakOffset = itemEnd;
    out.isHyphenated = endsInSoftHyphen(itemEnd);
    out.shape = shapeToEnd(item, start, options);
    return true;
  }
  const auto isUsable = [&](uint32_t o) { return softHyphenEnabled_ || o >= t.size() || t[o - 1] != kSoftHyphen; };
  const auto previousOpportunity = [&](uint32_t offset) {
    for (uint32_t o = offset;;) {
      o = breaks_->previous(o, start);
      if (o <= start || isUsable(o)) return o;
      --o;
    }
  };
  const auto nextOpportunity = [&](uint32_t offset) {
    for (uint32_t o = offset;;) {
      o = breaks_->next(o);
      if (o >= itemEnd || isUsable(o)) return o;
      ++o;
    }
  };
  // The end of the text before spaces the opportunity comes after. When the text starts with those spaces, what is
  // before this item ends the line and the spaces hang behind it. As measured they then are a result of their own when
  // not all fit, and are cut after the first space when they do (Blink's non-hangable run end looks back over the
  // item's start).
  const auto wordEnd = [&](uint32_t o) {
    if (breakSpaces_ || !o || !isHangingSpace(t[o - 1])) return o;
    uint32_t e = o;
    while (e > start && isHangingSpace(t[e - 1])) --e;
    if (e != start || candidate < o) return e;
    return o < itemEnd && t[o] == 0x3000 ? o : start + 1;  // as measured: U+3000 is a result of its own after them
  };
  const uint32_t next = nextOpportunity(std::max(candidate, start + 1));
  uint32_t opportunity;
  bool isOverflow = false;
  // Spaces at the end of the item hang whatever the next opportunity is (as measured with U+3000 before U+200B).
  if (wordEnd(std::min(next, itemEnd)) <= candidate) {
    opportunity = std::min(next, itemEnd);
  } else {
    opportunity = previousOpportunity(candidate);
    if (opportunity <= start) {
      if (options & kNoResultIfOverflow) return false;
      isOverflow = true;
      if (next >= itemEnd) {
        out.breakOffset = itemEnd;
        out.isOverflow = true;
        out.isHyphenated = endsInSoftHyphen(itemEnd);
        out.shape = shapeToEnd(item, start, options);
        return true;
      }
      opportunity = next;
    }
  }
  // Reshaping can make the line wider: then the previous opportunity is tried, until one fits or none is left.
  for (;;) {
    const uint32_t end = wordEnd(opportunity);
    if (end == start) {
      out.breakOffset = start;
      return true;
    }
    ShapeResultView view = lineView(item, start, end, options);
    if (isOverflow || snappedWidth(view.width) <= available) {
      out.breakOffset = end;
      out.isOverflow = isOverflow;
      out.isHyphenated = endsInSoftHyphen(end, end != opportunity);
      out.shape = std::move(view);
      return true;
    }
    const uint32_t previous = previousOpportunity(opportunity - 1);
    if (previous <= start) {
      if (options & kNoResultIfOverflow) return false;
      isOverflow = true;
      continue;
    }
    opportunity = previous;
  }
}

void LineBreaker::shapeHyphen(InlineItemResult& r, const InlineItem& item) const {
  const ComputedStyle& s = *item.style;
  std::u16string text;
  if (!s.hyphenateCharacter().isNull()) {
    text.assign(s.hyphenateCharacter().view());
  } else {
    // CSS Text 3 §5.3 `auto`: U+2010 when the font has it, as Blink's ComputedStyle::HyphenString.
    const bool hasHyphen = !s.fontList().fonts().empty() && s.fontList().primaryFont().data().hasGlyphFor(0x2010);
    text.push_back(hasHyphen ? u'‐' : u'-');
  }
  const ShapedText shaped = shapeGeneratedText(s, baseDirection_, text);
  r.hyphenShape = shaped.result;
  r.hyphenInlineSize = snappedWidth(shaped.result->width);
}

// Takes [r.startOffset, ...) up to where it fits `available`. `availableWithHyphens` is for the fit test of what fits
// with a hyphen; they differ only when a retried line reserves room for the hyphen.
LineBreaker::BreakResult LineBreaker::breakText(InlineItemResult& r, const InlineItem& item, LayoutUnit available,
                                                LayoutUnit availableWithHyphens, LineInfo& line) {
  unsigned options = 0;
  if (r.startOffset != line.startOffset) options |= kDontReshapeStart;
  if (!line.needsAccurateEndPosition) options |= kDontReshapeEndIfAtSpace;
  if (breakAnywhereIfOverflow_ && !overrideBreakAnywhere_) options |= kNoResultIfOverflow;
  LineBreakResultData result;
  r.isHyphenated = false;
  r.hyphenShape = nullptr;
  r.hyphenInlineSize = LayoutUnit();
  LayoutUnit width;
  // Room for a hyphen that does not fit is taken from `available` until a break before it fits with its hyphen; the
  // bound is for what hostile sizes could make of that.
  constexpr int kMaxHyphenAttempts = 64;
  for (int attempt = 0;; ++attempt) {
    if (!shapeLine(item, r.startOffset, available.clampNegativeToZero(), options, result)) {
      // This line will be rewound and broken again: long enough to overflow is enough.
      r.inlineSize = availableWithHyphens + LayoutUnit(1);
      r.endOffset = item.endOffset;
      r.shape = ShapeResultView();
      return BreakResult::Overflow;
    }
    r.inlineSize = snappedWidth(result.shape.width).clampNegativeToZero();
    width = r.inlineSize;
    if (!result.isHyphenated) break;
    shapeHyphen(r, item);
    if (attempt < kMaxHyphenAttempts && !result.isOverflow && r.inlineSize <= available) {
      const LayoutUnit spaceForHyphen = availableWithHyphens - r.inlineSize;
      if (spaceForHyphen >= LayoutUnit() && r.hyphenInlineSize > spaceForHyphen) {
        // The hyphen does not fit: try again leaving room for it.
        available -= r.hyphenInlineSize - spaceForHyphen;
        r.hyphenShape = nullptr;
        r.hyphenInlineSize = LayoutUnit();
        continue;
      }
    }
    r.isHyphenated = true;
    width += r.hyphenInlineSize;
    hyphenIndex_ = line.results.size() - 1;
    break;
  }
  r.shape = std::move(result.shape);
  r.endOffset = result.breakOffset;
  // Whether a break comes after this result: inside the item an opportunity was found; at its end the text decides.
  if (result.breakOffset < item.endOffset) r.canBreakAfter = true;
  else computeCanBreakAfter(r);
  trailingWhitespace_ = Whitespace::Unknown;
  r.mayBreakInside = !result.isOverflow;
  return width <= availableWithHyphens ? BreakResult::Success : BreakResult::Overflow;
}

// --- Other items -----------------------------------------------------------------------------------------------------

void LineBreaker::handleForcedBreak(const InlineItem& item, LineInfo& line) {
  // CSS Text 3 §5.1: a forced break, even when the line overflowed before it.
  InlineItemResult& r = addItem(item, line);
  r.shouldCreateLineBox = true;
  r.hasOnlyTrailingSpaces = true;
  r.canBreakAfter = true;
  r.isForcedBreak = true;
  r.bidiLevel = baseDirection_ == gfx::TextDirection::Rtl ? 1 : 0;
  line.hasForcedBreak = true;
  moveToNextOf(item);
  // The close tags and empty texts after it stay on this line, so that the next line does not start with them.
  const std::vector<InlineItem>& items = data_->items;
  while (itemIndex_ < items.size()) {
    const InlineItem& next = items[itemIndex_];
    if (next.type == Type::CloseTag) handleCloseTag(next, line);
    else if (next.type == Type::Text && !next.length()) handleEmptyText(next, line);
    else break;
  }
  if (hyphenIndex_) position_ -= removeHyphen(line);
  isAfterForcedBreak_ = true;
  line.isLastLine = true;
  state_ = State::Done;
}

void LineBreaker::handleControlItem(const InlineItem& item, LineInfo& line) {
  if (item.isForcedBreak) return handleForcedBreak(item, line);
  const char16_t c = text()[item.startOffset];
  if (c == '\t') {
    if (state_ == State::Trailing && canBreakAfterLast(line) && (!autoWrap_ || breakSpaces_)) {
      state_ = State::Done;
      return;
    }
    if (item.style) setCurrentStyle(*item.style);
    // A hyphen of the text before stays for now: the tab stop is measured with it, and what follows the tab moves back
    // when the text after takes it off (as measured).
    InlineItemResult& r = addItem(item, line);
    r.shouldCreateLineBox = true;
    r.hasOnlyTrailingSpaces = true;
    const uint32_t start = textOffset_;
    ShapedText tabs =
        shapeTabs(*item.style, *line.lineStyle, item.direction(), start, item.endOffset - start, position_.toFloat());
    r.inlineSize = snappedWidth(tabs.result->width);
    if (breakSpaces_ && item.endOffset - start > 1 && position_ + r.inlineSize > availableWidthToFit()) {
      // `break-spaces`: tabs wrap like text: those that fit are a result, or the first when none does (as measured).
      const std::vector<fonts::ShapedGlyph>& glyphs = tabs.result->glyphs;
      const uint32_t count = static_cast<uint32_t>(glyphs.size());
      const bool rtl = item.direction() == gfx::TextDirection::Rtl;
      float width = 0;
      uint32_t fit = 0;
      for (; fit < count; ++fit) {
        width += glyphs[rtl ? count - 1 - fit : fit].advance;
        if (position_ + snappedWidth(width) > availableWidthToFit()) break;
      }
      fit = std::max(fit, 1u);
      r.endOffset = start + fit;
      tabs = shapeTabs(*item.style, *line.lineStyle, item.direction(), start, fit, position_.toFloat());
      r.inlineSize = snappedWidth(tabs.result->width);
    }
    r.shape = viewOf(tabs, 0, static_cast<uint32_t>(tabs.result->glyphs.size()));
    position_ += r.inlineSize;
    computeCanBreakAfter(r);
    if (r.endOffset < item.endOffset) r.canBreakAfter = true;
    trailingWhitespace_ = Whitespace::Unknown;
    moveToNextOf(r);
    // CSS Text 3 §4.1.3: what does not fit of a preserved tab hangs, unless `break-spaces` makes it wrap like text.
    if (autoWrap_ && !breakSpaces_ && state_ == State::Continue && position_ > availableWidthToFit()) {
      r.canBreakAfter = true;
      state_ = State::Trailing;
    }
    return;
  }
  if (c == 0x200B) {
    // A <wbr>: an opportunity whatever white-space says (HTML §15.3.3). It has a result for a rewind to find it; it is
    // gone at the end of the line, because no fragment comes of it (Chrome: a <wbr> has no client rects). Its line box
    // stays (Chrome: `<wbr>aaaa` in a block of width 0 has two lines). One made up by the builder has nothing of the
    // sort, and an opportunity only after something on the line. In text that does not wrap, a <wbr> after the one that
    // ended the line starts the next line (as measured: two in a row make a line of their own).
    if (!item.isEmptyItem && !autoWrap_ && state_ == State::Trailing) {
      size_t last = line.results.size();
      while (last && line.results[last - 1].item->type == Type::OpenTag) --last;
      if (last && line.results[last - 1].canBreakAfter) {
        state_ = State::Done;
        return;
      }
    }
    InlineItemResult& r = addItem(item, line);
    r.shouldCreateLineBox = !item.isEmptyItem;
    r.canBreakAfter = !item.isEmptyItem;
    for (size_t i = 0; i + 1 < line.results.size() && !r.canBreakAfter; ++i) {
      r.canBreakAfter = line.results[i].shouldCreateLineBox;
    }
    trailingWhitespace_ = Whitespace::Unknown;
    moveToNextOf(item);
    return;
  }
  // U+000C and U+000D with preserved white space: ignored (CSS Text 3 §4.1, csswg-drafts#855). No result: nothing
  // shows.
  moveToNextOf(item);
}

void LineBreaker::handleBidiControlItem(const InlineItem& item, LineInfo& line) {
  // Bidi controls work like tags: an "enter" like an open tag, a "pop" like a close tag.
  const char16_t c = text()[item.startOffset];
  const bool isPop = c == 0x2069 || c == 0x202C;
  if (isPop) {
    if (!line.results.empty()) {
      const size_t lastIndex = line.results.size() - 1;
      addItem(item, line);
      InlineItemResult& r = line.results.back();
      InlineItemResult& last = line.results[lastIndex];
      // Keep a break after the last result, which may have been set for its spaces.
      if (last.canBreakAfter) {
        r.canBreakAfter = true;
        last.canBreakAfter = false;
      } else {
        computeCanBreakAfter(r);
      }
    } else {
      addItem(item, line);
    }
  } else {
    if (state_ == State::Trailing && canBreakAfterLast(line)) {
      moveToNextOf(item);
      state_ = State::Done;
      return;
    }
    addItem(item, line);
  }
  moveToNextOf(item);
}

// CSS Inline 3 §3: an atomic inline is measured by its margin box.
void LineBreaker::handleAtomicInline(const InlineItem& item, LineInfo& line) {
  auto* box = static_cast<LayoutBox*>(item.object);
  if (hyphenIndex_) position_ -= removeHyphen(line);
  const LayoutUnit remaining = remainingAvailableWidth();
  bool ignoreOverflowIfNegativeMargin = false;
  if (state_ == State::Continue && remaining < LayoutUnit()) {
    const uint32_t before = itemIndex_;
    handleOverflow(line);
    if (!line.hasOverflow || before != itemIndex_) return;
    // Negative margins can put the position back on the line.
    ignoreOverflowIfNegativeMargin = true;
  }
  const WritingDirectionMode wd = space_.writingDirection();
  const LayoutUnit percentBase = mode_ == Mode::Content ? opportunity_.availableFloatInlineSize() : LayoutUnit();
  const BoxStrut margins = box->marginsFor(percentBase).toLogical(wd);
  if (ignoreOverflowIfNegativeMargin && margins.inlineSum() >= remaining) {
    state_ = State::Done;
    return;
  }
  InlineItemResult& r = addItem(item, line);
  r.marginInlineStart = margins.inlineStart;
  r.marginInlineEnd = margins.inlineEnd;
  if (mode_ == Mode::Content) {
    // The space InlineLayoutAlgorithm lays atomic inlines out with, so that its layout hits the box's cache.
    const LayoutUnit available = opportunity_.availableFloatInlineSize();
    ConstraintSpaceBuilder b(space_, WritingDirectionMode(box->style().writingDirection()), true);
    // The block percentage base is the container's own (height:100% on an inline-block, inline-flex or inline image).
    const LayoutUnit percentBlock = node_.box() ? percentageBlockSizeOfChildren(space_, BlockNode(node_.box())) : kIndefiniteSize;
    b.setAvailableSize({available, kIndefiniteSize});
    b.setPercentageResolutionSize({available, percentBlock});
    b.setBaselineAlgorithmType(BaselineAlgorithmType::InlineBlock);
    const ConstraintSpace childSpace = b.toConstraintSpace();
    r.layoutResult = BlockNode(box).layout(childSpace);
    r.inlineSize = toLogicalSize(r.layoutResult->fragment().size(), wd.mode).inlineSize + margins.inlineSum();
  } else {
    const MinMaxSizesResult sizes = BlockNode(box).computeMinMaxSizes(wd.mode, MinMaxSizesType::Content, space_);
    r.inlineSize = (mode_ == Mode::MinContent ? sizes.sizes.minSize : sizes.sizes.maxSize) + margins.inlineSum();
  }
  r.shouldCreateLineBox = true;
  position_ += r.inlineSize;
  // As measured: an opportunity after it whatever follows, even a space that does not wrap, unlike after U+FFFC in text.
  r.canBreakAfter = autoWrap_;
  trailingWhitespace_ = Whitespace::None;
  moveToNextOf(item);
}

// A block inside an inline splits the line: it sits on a line of its own, laid out by the caller.
void LineBreaker::handleBlockInInline(const InlineItem& item, LineInfo& line) {
  bool hasContent = false;
  for (const InlineItemResult& r : line.results) hasContent = hasContent || r.shouldCreateLineBox;
  if (hasContent) {
    state_ = State::Done;
    return;
  }
  auto* box = static_cast<LayoutBox*>(item.object);
  InlineItemResult& r = addItem(item, line);
  r.shouldCreateLineBox = true;
  r.canBreakAfter = true;
  if (mode_ == Mode::Content) {
    line.isBlockInInline = true;
  } else {
    const WritingDirectionMode wd = space_.writingDirection();
    const MinMaxSizesResult sizes = BlockNode(box).computeMinMaxSizes(wd.mode, MinMaxSizesType::Content, space_);
    const BoxStrut margins = box->marginsFor(LayoutUnit()).toLogical(wd);
    r.inlineSize = (mode_ == Mode::MinContent ? sizes.sizes.minSize : sizes.sizes.maxSize) + margins.inlineSum();
    position_ += r.inlineSize;
  }
  trailingWhitespace_ = Whitespace::None;
  moveToNextOf(item);
  state_ = State::Done;
}

// CSS 2.1 §9.5.1 rule 5 and 6: a float goes next to the line when it fits and no earlier float of the line waits.
// Blink's HandleFloat with the placement behind LineFloatHandler; min- and max-content take floats in
// computeMinMaxSizes.
void LineBreaker::handleFloat(const InlineItem& item, LineInfo& line) {
  auto* box = static_cast<LayoutBox*>(item.object);
  addItem(item, line).canBreakAfter = autoWrap_;
  moveToNextOf(item);
  if (mode_ != Mode::Content) return;
  if (!floatHandler_ || hasPendingFloat_) {
    hasPendingFloat_ = true;
    return;
  }
  const LayoutUnit size = floatHandler_->floatInlineSize(*box);
  if (position_ + size > opportunity_.availableInlineSize() + LayoutUnit::epsilon() && !line.results.empty() &&
      position_ > LayoutUnit()) {
    hasPendingFloat_ = true;
    return;
  }
  if (const auto narrower = floatHandler_->placeFloatOnLine(*box, position_, opportunity_)) {
    opportunity_ = *narrower;
    line.availableWidth = lineAvailableWidth();
  } else {
    hasPendingFloat_ = true;
  }
}

void LineBreaker::handleOutOfFlowPositioned(const InlineItem& item, LineInfo& line) {
  const bool leading = line.results.empty();
  InlineItemResult& r = addItem(item, line);
  // A break after an out-of-flow box is not well-defined (csswg-drafts#8972). Blink's choice: U+FFFC's own rule, except
  // when it leads the line.
  if (!leading) computeCanBreakAfter(r);
  moveToNextOf(item);
}

bool LineBreaker::computeOpenTagResult(const InlineItem& item, InlineItemResult& r) const {
  const auto& box = static_cast<const LayoutBoxModelObject&>(*item.object);
  const WritingDirectionMode wd = item.style->writingDirection();
  const LayoutUnit base = mode_ == Mode::Content ? opportunity_.availableFloatInlineSize() : LayoutUnit();
  r.hasEdge = true;
  r.borders = box.borderWidths().toLogical(wd);
  r.padding = box.paddingFor(base).toLogical(wd);
  const BoxStrut margins = box.marginsFor(base).toLogical(wd);
  r.marginInlineStart = margins.inlineStart;
  r.marginInlineEnd = margins.inlineEnd;
  r.inlineSize = margins.inlineStart + r.borders.inlineStart + r.padding.inlineStart;
  return r.inlineSize != LayoutUnit();
}

void LineBreaker::handleOpenTag(const InlineItem& item, LineInfo& line) {
  InlineItemResult& r = addItem(item, line);
  r.shouldCreateLineBox = !item.isEmptyItem;
  if (computeOpenTagResult(item, r)) {
    const bool wasOverflowing = position_ > availableWidthToFit();
    position_ += r.inlineSize;
    // A negative margin can bring the position back.
    if (state_ == State::Trailing && wasOverflowing && position_ <= availableWidthToFit()) state_ = State::Continue;
  }
  setCurrentStyle(*item.style);
  moveToNextOf(item);
}

void LineBreaker::handleCloseTag(const InlineItem& item, LineInfo& line) {
  const size_t index = line.results.size();
  InlineItemResult& added = addItem(item, line);
  const auto& box = static_cast<const LayoutBoxModelObject&>(*item.object);
  const WritingDirectionMode wd = item.style->writingDirection();
  const LayoutUnit base = mode_ == Mode::Content ? opportunity_.availableFloatInlineSize() : LayoutUnit();
  added.hasEdge = true;
  added.borders = box.borderWidths().toLogical(wd);
  added.padding = box.paddingFor(base).toLogical(wd);
  const BoxStrut margins = box.marginsFor(base).toLogical(wd);
  added.marginInlineStart = margins.inlineStart;
  added.marginInlineEnd = margins.inlineEnd;
  added.inlineSize = added.padding.inlineEnd + added.borders.inlineEnd + margins.inlineEnd;
  added.shouldCreateLineBox = !item.isEmptyItem;
  position_ += added.inlineSize;
  const bool wasAutoWrap = autoWrap_;
  const LayoutObject* parent = item.object->parent();
  if (parent && !parent->isView()) setCurrentStyle(parent->style());
  moveToNextOf(item);
  // The close tag sticks to what comes before it: a break after that text moves to after the tag.
  if (index >= 1) {
    InlineItemResult& last = line.results[index - 1];
    InlineItemResult& r = line.results[index];
    const bool lastCanBreak = last.canBreakAfter;
    last.canBreakAfter = false;
    if (lastCanBreak) {
      r.canBreakAfter = true;
    } else if (wasAutoWrap && !autoWrap_) {
      // The end of wrapping text, then what does not wrap: a space there is an opportunity, as measured.
      const StringView t = text();
      r.canBreakAfter = r.endOffset < t.size() && isBreakableSpace(t[r.endOffset]);
    } else if (!wasAutoWrap && autoWrap_) {
      computeCanBreakAfterNoWrap(r);
    } else if (autoWrap_ && breakSpaces_) {
      computeCanBreakAfter(r);  // a space of the parent's follows, which breaks after any space (as measured)
    }
    return;
  }
  computeCanBreakAfter(line.results[index]);
}

// --- Overflow and rewinding ------------------------------------------------------------------------------------------

// The last item does not fit. Finds the latest break opportunity that fits, going back over the items and into text
// that can break; else lets the line overflow (CSS Text 3 §5: until the first opportunity).
void LineBreaker::handleOverflow(LineInfo& line) {
  const LayoutUnit available = availableWidthToFit();
  std::vector<InlineItemResult>& results = line.results;
  const std::optional<size_t> hyphenBefore = hyphenIndex_;
  if (hyphenIndex_) position_ -= removeHyphen(line);
  LayoutUnit widthToRewind = position_ - available;
  size_t breakBefore = 0;
  bool hasBreakAnywhereIfOverflow = breakAnywhereIfOverflow_;
  const StringView t = text();
  for (size_t i = results.size(); i;) {
    InlineItemResult& r = results[--i];
    if (r.item->style && r.item->style->textWrapMode() == style::ETextWrapMode::Wrap &&
        (r.item->style->overflowWrap() != style::EOverflowWrap::Normal ||
         r.item->style->wordBreak() == style::EWordBreak::BreakWord))
      hasBreakAnywhereIfOverflow = true;
    // Try to break after this item.
    if (i + 1 < results.size() && r.canBreakAfter) {
      const bool softHyphen = softHyphenEnabled_ && r.endOffset > r.startOffset && t[r.endOffset - 1] == kSoftHyphen &&
                              r.item->type == Type::Text;
      LayoutUnit need = widthToRewind;
      if (softHyphen) {
        InlineItemResult probe;
        shapeHyphen(probe, *r.item);
        need += probe.hyphenInlineSize;
      }
      if (need <= LayoutUnit()) {
        position_ = available + widthToRewind;
        rewind(i + 1, line);
        state_ = State::Trailing;
        if (softHyphen) position_ += addHyphen(line, i);
        return;
      }
      breakBefore = i + 1;
    }
    widthToRewind -= r.inlineSize;
    if (widthToRewind > LayoutUnit()) continue;
    const InlineItem& item = *r.item;
    if (item.type == Type::Text) {
      if (r.endOffset == r.startOffset) continue;  // empty text is trailable
      // Part of this text may fit.
      if (widthToRewind < LayoutUnit() && r.mayBreakInside) {
        // Less than its width, because the break must be inside the text: it fits, but what follows it does not.
        const LayoutUnit itemAvailable = gfx::layoutMin(-widthToRewind, r.inlineSize - LayoutUnit(1));
        const size_t hyphenSave = hyphenIndex_.value_or(results.size());
        InlineItemResult saved = r;
        hyphenIndex_.reset();
        const ComputedStyle* const styleBefore = currentStyle_;
        setCurrentStyle(*item.style);
        const BreakResult broke = breakText(r, item, itemAvailable, itemAvailable, line);
        if (broke == BreakResult::Success && r.canBreakAfter) {
          if (r.isHyphenated) hyphenIndex_ = i;
          if (i + 1 == results.size()) {
            position_ = available + widthToRewind + resultWidth(r);
            moveToNextOf(r);
            state_ = State::Trailing;
            if (r.endOffset < item.endOffset) handleTrailingSpaces(item, line);
            return;
          }
          state_ = State::Trailing;
          rewind(i + 1, line);
          return;
        }
        r = std::move(saved);
        setCurrentStyle(*styleBefore);
        hyphenIndex_ = hyphenSave < results.size() ? std::optional<size_t>(hyphenSave) : std::nullopt;
      }
    }
    // Nothing of this item fits: go on looking for an opportunity before it.
    if (widthToRewind < LayoutUnit()) continue;
    // Exactly fits without this item: a break before it would have been found at i - 1, keep going.
  }

  // No opportunity that fits. overflow-wrap: break the line anywhere, on the whole line again.
  if (!overrideBreakAnywhere_ && hasBreakAnywhereIfOverflow) {
    overrideBreakAnywhere_ = true;
    currentStyle_ = nullptr;
    breaks_ = nullptr;
    if (!results.empty()) {
      rewind(0, line);
    } else {
      setCurrentStyle(*line.lineStyle);
    }
    lastRewind_.reset();
    return;
  }

  // Let this line overflow.
  line.hasOverflow = true;
  if (hyphenBefore && *hyphenBefore < results.size()) position_ += addHyphen(line, *hyphenBefore);
  // If there was an opportunity, the overflow stops there.
  if (breakBefore) return rewindOverflow(breakBefore, line);
  if (canBreakAfterLast(line)) {
    state_ = State::Trailing;
    return;
  }
  // No opportunity at all: the first one after here ends the line.
  state_ = State::Overflow;
}

// Back to `newEnd` results (Blink's Rewind): positions are recomputed, the state stays the caller's.
void LineBreaker::rewind(size_t newEnd, LineInfo& line) {
  std::vector<InlineItemResult>& results = line.results;
  if (newEnd >= results.size()) return;
  // The same rewind twice means no progress is possible: stop the line here instead of looping.
  if (lastRewind_ && lastRewind_->first == itemIndex_ && lastRewind_->second == newEnd) {
    state_ = State::Done;
    return;
  }
  lastRewind_ = std::pair<uint32_t, size_t>(itemIndex_, newEnd);
  // Floats are added back anyway while processing trailing items: try not to rewind them.
  while (results.size() > newEnd && results.back().item->type == Type::Floating) results.pop_back();
  if (results.size() == newEnd) {
    if (newEnd) moveToNextOf(results.back());
    trailingWhitespace_ = Whitespace::Unknown;
  } else {
    if (newEnd) {
      moveToNextOf(results[newEnd - 1]);
      // A space followed by empty text must not stop at the empty text.
    } else {
      itemIndex_ = results[0].itemIndex;
      textOffset_ = results[0].startOffset;
    }
    results.resize(newEnd);
    trailingWhitespace_ = newEnd ? Whitespace::Unknown : Whitespace::Leading;
  }
  line.isLastLine = false;
  line.hasForcedBreak = false;
  if (hyphenIndex_ && *hyphenIndex_ >= newEnd) hyphenIndex_.reset();
  // The style at this point: the last tag kept, else what the line started with.
  const ComputedStyle* style = nullptr;
  for (size_t i = results.size(); i && !style;) {
    const InlineItemResult& r = results[--i];
    if (r.item->type == Type::OpenTag) style = r.item->style;
    else if (r.item->type == Type::CloseTag) {
      const LayoutObject* parent = r.item->object->parent();
      if (parent && !parent->isView()) style = &parent->style();
    }
  }
  if (!style) {
    const LayoutObject* parent = itemIndex_ < data_->items.size() && data_->items[itemIndex_].object
                                     ? data_->items[itemIndex_].object->parent() : nullptr;
    style = parent && !parent->isView() ? &parent->style() : line.lineStyle;
  }
  setCurrentStyle(*style);
  LayoutUnit width = line.textIndent + clonedBoxDecorationsInitialSize_;
  for (const InlineItemResult& r : results) width += resultWidth(r);
  position_ = width;
}

// Rewinds to `newEnd` on overflow; trailable items that follow it stay on the line.
void LineBreaker::rewindOverflow(size_t newEnd, LineInfo& line) {
  std::vector<InlineItemResult>& results = line.results;
  unsigned openTags = 0;
  const StringView t = text();
  for (size_t index = newEnd; index < results.size(); ++index) {
    InlineItemResult& r = results[index];
    const InlineItem& item = *r.item;
    if (item.type == Type::Text) {
      if (r.endOffset == r.startOffset) continue;
      if (r.shape.result || (breakAnywhereIfOverflow_ && !overrideBreakAnywhere_)) {
        const ComputedStyle& s = *item.style;
        if (s.textWrapMode() == style::ETextWrapMode::Wrap &&
            s.whiteSpaceCollapse() != style::EWhiteSpaceCollapse::BreakSpaces && isBreakableSpace(t[r.startOffset])) {
          // Only spaces: trailable. Spaces then more: the line breaks after the spaces.
          uint32_t end = r.startOffset + 1;
          while (end < r.endOffset && isBreakableSpace(t[end])) ++end;
          if (r.shape.result && end == r.endOffset) continue;
          state_ = State::Trailing;
          itemIndex_ = r.itemIndex;
          textOffset_ = r.startOffset;
          results.resize(index);
          position_ = line.textIndent + clonedBoxDecorationsInitialSize_;
          for (const InlineItemResult& kept : results) position_ += resultWidth(kept);
          return handleTrailingSpaces(item, line);
        }
      }
    } else if (item.type == Type::Control) {
      if (!item.isForcedBreak) continue;
      // A forced break is trailable: it stays.
      continue;
    } else if (item.type == Type::OpenTag) {
      // <span>text is not trailable, <span> text or <span></span>text is: where the nesting was 0 counts.
      if (!openTags) newEnd = index;
      ++openTags;
      continue;
    } else if (item.type == Type::CloseTag) {
      if (openTags) --openTags;
      continue;
    } else if (isTrailableItemType(item.type)) {
      continue;
    }
    // A non-trailable item: rewind to before it, or to before the open tag.
    if (openTags) index = newEnd;
    state_ = State::Done;
    rewind(index, line);
    return;
  }
  if (openTags) {
    state_ = State::Done;
    rewind(newEnd, line);
    return;
  }
  // All trailable: done without rewinding.
  trailingWhitespace_ = Whitespace::Unknown;
  if (canBreakAfterLast(line)) {
    state_ = State::Done;
    return;
  }
  state_ = State::Trailing;
}

// --- The end of the line ---------------------------------------------------------------------------------------------

// CSS Text 3 §4.1.2: finds a collapsible space at the end of the line.
void LineBreaker::computeTrailingCollapsibleSpace(LineInfo& line) {
  trailingCollapsibleSpace_.reset();
  if (trailingWhitespace_ != Whitespace::Unknown && trailingWhitespace_ != Whitespace::Collapsible) return;
  trailingWhitespace_ = Whitespace::None;
  const StringView t = text();
  for (size_t i = line.results.size(); i;) {
    InlineItemResult& r = line.results[--i];
    const InlineItem& item = *r.item;
    if (item.endCollapseType == InlineItem::OpaqueToCollapsing) continue;
    if (item.type != Type::Text) {
      if (item.type == Type::Control && item.isForcedBreak) continue;  // spaces before a forced break, see phase I
      return;
    }
    if (r.isTextCombine) return;
    if (r.endOffset == r.startOffset) continue;
    if (!collapsesWhiteSpaces(*item.style) || t[r.endOffset - 1] != ' ' || !r.shape.result) return;
    trailingWhitespace_ = Whitespace::Collapsible;
    TrailingCollapsibleSpace space;
    space.resultIndex = i;
    if (r.endOffset - 1 > r.startOffset) {
      space.hasShape = true;
      unsigned options = kDontReshapeStart;
      if (!line.needsAccurateEndPosition) options |= kDontReshapeEndIfAtSpace;
      space.shape = lineView(item, r.startOffset, r.endOffset - 1, options);
      space.inlineSize = snappedWidth(space.shape.width);
    }
    trailingCollapsibleSpace_ = std::move(space);
    return;
  }
}

void LineBreaker::removeTrailingCollapsibleSpace(LineInfo& line) {
  computeTrailingCollapsibleSpace(line);
  if (!trailingCollapsibleSpace_) return;
  InlineItemResult& r = line.results[trailingCollapsibleSpace_->resultIndex];
  position_ -= r.inlineSize;
  const LayoutUnit before = r.inlineSize;
  --r.endOffset;
  if (trailingCollapsibleSpace_->hasShape) {
    r.shape = std::move(trailingCollapsibleSpace_->shape);
    r.inlineSize = trailingCollapsibleSpace_->inlineSize;
    position_ += r.inlineSize;
  } else {
    r.shape = ShapeResultView();
    r.inlineSize = LayoutUnit();
  }
  r.trailingSpaceWidth = before - r.inlineSize;
  trailingWhitespace_ = Whitespace::Collapsed;
  trailingCollapsibleSpace_.reset();
}

// UAX #9 L1 for preserved spaces at the end of a line whose text is at another level than the paragraph: they are
// split off to take the paragraph's level (Blink's SplitTrailingBidiPreservedSpace).
void LineBreaker::splitTrailingBidiPreservedSpace(LineInfo& line) {
  if (!data_->isBidiEnabled || mode_ != Mode::Content) return;
  const uint8_t paragraphLevel = baseDirection_ == gfx::TextDirection::Rtl ? 1 : 0;
  const StringView t = text();
  for (size_t i = line.results.size(); i;) {
    InlineItemResult& r = line.results[--i];
    const InlineItem& item = *r.item;
    if (item.endCollapseType == InlineItem::OpaqueToCollapsing) continue;
    if (item.type != Type::Text || r.endOffset == r.startOffset || r.hasOnlyTrailingSpaces || !r.shape.result) return;
    if (item.bidiLevel == paragraphLevel || !preservesWhiteSpaces(*item.style) ||
        item.style->whiteSpaceCollapse() == style::EWhiteSpaceCollapse::BreakSpaces) {
      return;
    }
    uint32_t end = r.endOffset;
    while (end > r.startOffset && t[end - 1] == ' ') --end;
    if (end == r.endOffset) return;
    if (end == r.startOffset) {
      r.bidiLevel = paragraphLevel;
      r.hasOnlyTrailingSpaces = true;
      r.hasHangingTrailingSpace = true;
      r.trailingSpaceWidth = r.inlineSize;
      return;
    }
    InlineItemResult spaces = r;
    spaces.startOffset = end;
    spaces.bidiLevel = paragraphLevel;
    spaces.hasOnlyTrailingSpaces = true;
    spaces.hasHangingTrailingSpace = true;
    spaces.shape = lineView(item, end, r.endOffset, kDontReshapeStart | kDontReshapeEndIfAtSpace);
    spaces.inlineSize = snappedWidth(spaces.shape.width);
    spaces.trailingSpaceWidth = spaces.inlineSize;
    spaces.isHyphenated = false;
    r.shape = lineView(item, r.startOffset, end, kDontReshapeEndIfAtSpace);
    r.inlineSize = snappedWidth(r.shape.width);
    r.endOffset = end;
    r.canBreakAfter = false;
    line.results.insert(line.results.begin() + static_cast<long>(i) + 1, std::move(spaces));
    return;
  }
}

LayoutUnit LineBreaker::addHyphen(LineInfo& line, size_t index) {
  InlineItemResult& r = line.results[index];
  shapeHyphen(r, *r.item);
  r.isHyphenated = true;
  hyphenIndex_ = index;
  return r.hyphenInlineSize;
}

LayoutUnit LineBreaker::removeHyphen(LineInfo& line) {
  if (!hyphenIndex_ || *hyphenIndex_ >= line.results.size()) {
    hyphenIndex_.reset();
    return LayoutUnit();
  }
  InlineItemResult& r = line.results[*hyphenIndex_];
  const LayoutUnit width = r.isHyphenated ? r.hyphenInlineSize : LayoutUnit();
  r.isHyphenated = false;
  r.hyphenShape = nullptr;
  r.hyphenInlineSize = LayoutUnit();
  hyphenIndex_.reset();
  return width;
}

// CSS Break 3 §5.4: inline boxes open across a break with `box-decoration-break: clone` start every line with their
// start edges. As measured in Chrome 156 the end edges do not count when fitting a line: they overflow it.
void LineBreaker::recalcClonedBoxDecorations() {
  clonedBoxDecorationsInitialSize_ = LayoutUnit();
  const std::vector<InlineItem>& items = data_->items;
  for (const uint32_t end = std::min<uint32_t>(itemIndex_, static_cast<uint32_t>(items.size())); openTagsUpTo_ < end;
       ++openTagsUpTo_) {
    const InlineItem& item = items[openTagsUpTo_];
    if (item.type == Type::OpenTag) openTags_.push_back(openTagsUpTo_);
    else if (item.type == Type::CloseTag && !openTags_.empty()) openTags_.pop_back();
  }
  for (const uint32_t index : openTags_) {
    const InlineItem& item = items[index];
    if (item.style->boxDecorationBreak() != style::EBoxDecorationBreak::Clone) continue;
    InlineItemResult edges;
    computeOpenTagResult(item, edges);
    clonedBoxDecorationsInitialSize_ += edges.inlineSize;
  }
}

void LineBreaker::finishLine(LineInfo& line) {
  std::vector<InlineItemResult>& results = line.results;
  // A generated break is there only for a rewind to find it: no fragment comes of it. The line box of a <wbr> stays.
  bool hasWbr = false;
  for (const InlineItemResult& r : results) hasWbr = hasWbr || (r.item->isGeneratedBreak && r.shouldCreateLineBox);
  const auto isGenerated = [](const InlineItemResult& r) { return r.item->isGeneratedBreak; };
  const bool endsAtGeneratedBreak = !results.empty() && isGenerated(results.back());
  results.erase(std::remove_if(results.begin(), results.end(), isGenerated), results.end());
  // Open tags at the end of a line that breaks start the next line instead: a box does not begin where it has nothing.
  // Unless a <wbr> in that box ended the line: the line after it starts behind the tag and the <wbr>.
  if (!isFinished() && !line.hasForcedBreak && !endsAtGeneratedBreak && !results.empty() &&
      results.back().item->type == Type::OpenTag) {
    size_t keep = results.size();
    while (keep && results[keep - 1].item->type == Type::OpenTag) --keep;
    bool hasOther = false;
    for (size_t i = 0; i < keep; ++i) hasOther = hasOther || results[i].shouldCreateLineBox || results[i].canBreakAfter;
    if (hasOther) {
      const State state = state_;
      const uint32_t item = results[keep].itemIndex, offset = results[keep].startOffset;
      lastRewind_.reset();
      rewind(keep, line);
      itemIndex_ = item;
      textOffset_ = offset;  // not after the result before: its collapsed space is gone already
      state_ = state;
    }
  }
  removeTrailingCollapsibleSpace(line);
  splitTrailingBidiPreservedSpace(line);

  bool shouldCreateLineBox = hasWbr || (forceNonEmptyIfLastLine_ && line.isLastLine);
  for (const InlineItemResult& r : results) shouldCreateLineBox = shouldCreateLineBox || r.shouldCreateLineBox;
  if (mode_ != Mode::Content) shouldCreateLineBox = true;
  line.isEmptyLine = !shouldCreateLineBox;
  // CSS 2.1 §9.4.2, §16.1: an empty line (a float that left no room for the indent, say) is no first formatted line.
  // Intrinsic sizes count every line (as measured: the indent is on the line of a leading float there).
  if (!line.isEmptyLine) isFirstFormattedLine_ = false;
  line.hasTrailingSpaces = trailingWhitespace_ == Whitespace::Preserved;
  if (isFinished()) line.isLastLine = true;
  line.width = position_;
  line.availableWidth = lineAvailableWidth();
  line.endOffset = std::min<uint32_t>(textOffset_, static_cast<uint32_t>(data_->textContent.length()));

  // text-align of this line (CSS Text 3 §7.2): text-align-last on the last line and before a forced break.
  const ComputedStyle& lineStyle = *line.lineStyle;
  line.textAlign = lineStyle.textAlign();
  if (line.isLastLine) {
    using L = style::ETextAlignLast;
    using A = style::ETextAlign;
    switch (lineStyle.textAlignLast()) {
      case L::Start: line.textAlign = A::Start; break;
      case L::End: line.textAlign = A::End; break;
      case L::Left: line.textAlign = A::Left; break;
      case L::Right: line.textAlign = A::Right; break;
      case L::Center: line.textAlign = A::Center; break;
      case L::Justify: line.textAlign = A::Justify; break;
      case L::MatchParent: line.textAlign = A::MatchParent; break;
      case L::Auto:
        if (line.textAlign == A::Justify) line.textAlign = A::Start;
        break;
    }
  }

  // Preserved spaces and tabs at the end hang (CSS Text 3 §4.1.3), also those at the end of a text result that got the
  // whole item. Expansion opportunities for text-align: justify.
  const StringView t = text();
  LayoutUnit hang;
  for (size_t i = results.size(); i;) {
    const InlineItemResult& r = results[--i];
    if (r.item->endCollapseType == InlineItem::OpaqueToCollapsing) continue;
    if (r.hasOnlyTrailingSpaces) {
      hang += r.inlineSize;
      continue;
    }
    if (r.item->type != Type::Text || !r.shape.result || !preservesWhiteSpaces(*r.item->style) ||
        r.item->style->whiteSpaceCollapse() == style::EWhiteSpaceCollapse::BreakSpaces ||
        r.item->style->textWrapMode() != style::ETextWrapMode::Wrap) {
      break;
    }
    uint32_t end = r.endOffset;
    while (end > r.startOffset && isBreakableSpace(t[end - 1])) --end;
    hang += snappedWidth(r.item->positions->position(r.endOffset) - r.item->positions->position(end));
    if (end > r.startOffset) break;
  }
  line.hangWidth = hang;
  bool afterExpansion = true;
  unsigned expansion = 0;
  for (InlineItemResult& r : results) {
    if (r.item->type != Type::Text || r.endOffset == r.startOffset || r.hasOnlyTrailingSpaces) continue;
    r.expansionOpportunityCount = countExpansionOpportunities(t.substr(r.startOffset, r.endOffset - r.startOffset),
                                                              r.item->direction(), lineStyle.textJustify(),
                                                                  afterExpansion);
    expansion += r.expansionOpportunityCount;
  }
  line.expansionOpportunityCount = expansion;

  if (mode_ == Mode::Content && !isFinished()) {
    line.breakToken = InlineBreakToken::create(itemIndex_, textOffset_, isAfterForcedBreak_);
  }
  previousLineHadForcedBreak_ = isAfterForcedBreak_;
}

}  // namespace web::layout
