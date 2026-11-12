// InlineNode: collects the items of an inline formatting context, resolves their bidi levels and shapes them (Blink's
// InlineNode::PrepareLayout); the result stays on the box while the objects and styles it was made from stay the same.
//
// Deliberate deviation from the plan's words "item segmentation by script, orientation and emoji": Chrome splits inline
// items only at bidi level changes, tags and control characters. The DOMSnapshot text boxes of "日本語 with latin" and
// "😀 日本語" in tests/pages/text are one box for all of it, so items here do not split at script, orientation or emoji
// runs either: those runs only split shaping inside the item, as Blink's InlineItemSegments do.
#include <algorithm>

#include "base/utf.h"
#include "dom/document.h"
#include "layout/counters/counter_style.h"
#include "layout/inline/inline_node.h"
#include "layout/inline/items/inline_items_builder.h"
#include "layout/inline/items/text_shaping.h"
#include "layout/inline/line_breaker.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "style/computed_style.h"
#include "style/rule_set.h"
#include "style/style_engine.h"
#include "style/style_resolver.h"
#include "unicode/bidi.h"
#include "unicode/properties.h"

namespace web::layout {

namespace {

using style::ComputedStyle;
using Type = InlineItem::Type;

// What the items of a box were made from, and the items. Cached on the box as its algorithm data.
struct InlineNodeCache final : LayoutAlgorithmData {
  const LayoutObject* first = nullptr;
  const LayoutObject* end = nullptr;
  std::vector<std::pair<const LayoutObject*, const ComputedStyle*>> objects;  // only compared, never read through
  const ComputedStyle* blockStyle = nullptr;
  RefPtr<const InlineItemsData> data, firstLine;
  bool firstLineComputed = false;
};

// Calls fn(object, entering) over the objects of the formatting context in tree order, iteratively because markup can
// nest deeper than the stack: inline boxes twice (entering and leaving), everything else once, not looking inside
// atomic inlines, floats, out-of-flow boxes or blocks in inlines.
template <typename Fn>
void walkInlineObjects(LayoutObject* first, LayoutObject* end, Fn&& fn) {
  LayoutObject* o = first;
  const LayoutObject* const top = first ? first->parent() : nullptr;
  while (o && o != end) {
    const bool isBox = o->isInline();
    fn(*o, true);
    if (isBox && o->firstChild()) {
      o = o->firstChild();
      continue;
    }
    if (isBox) fn(*o, false);
    for (;;) {
      if (o->nextSibling()) {
        o = o->nextSibling();
        break;
      }
      o = o->parent();
      if (!o || o == top) return;
      fn(*o, false);
    }
    if (o->parent() == top && o == end) return;
  }
}

bool isSymbolMarkerText(const LayoutObject& text) {
  const LayoutObject* parent = text.parent();
  if (!parent || !parent->isInline() || !parent->isPseudoElement() || parent->pseudoKey().id != dom::PseudoId::Marker)
    return false;
  const ComputedStyle& s = parent->style();
  return s.contentData().isNormal() && !s.listStyleImage() && isSymbolListStyle(s.listStyleType());
}

void collectItems(InlineItemsData& d, LayoutBox& block, LayoutObject* first, LayoutObject* end) {
  InlineItemsBuilder builder(d);
  builder.enterBlock(block.style());
  walkInlineObjects(first, end, [&](LayoutObject& o, bool entering) {
    if (o.isInline()) {
      if (entering) builder.enterInline(static_cast<LayoutInline&>(o));
      else builder.exitInline(o);
      return;
    }
    if (o.isText()) {
      auto& text = static_cast<LayoutText&>(o);
      const size_t before = d.items.size();
      builder.appendText(text);
      if (isSymbolMarkerText(o)) {
        for (size_t i = before; i < d.items.size(); ++i)
          if (d.items[i].type == Type::Text) d.items[i].isSymbolMarker = true;
      }
      return;
    }
    if (o.isListMarker()) return builder.appendListMarker(o);
    if (o.isFloating()) return builder.appendFloating(o);
    if (o.isOutOfFlowPositioned()) return builder.appendOutOfFlowPositioned(o);
    if (o.isBlockInInline()) return builder.appendBlockInInline(o);
    if (!o.isBox()) return;
    if (o.style().initialLetter().size > 0 && o.isPseudoElement()) return builder.appendInitialLetterBox(o);
    builder.appendAtomicInline(o);
  });
  builder.exitBlock();
  builder.finish();
}

// UAX #9 §5.2 as ICU's adjustWSLevels finishes it, which is what Chrome's items see: explicit formatting characters and
// BN take the level of what follows them, and L1 at the paragraph level: separators and the whitespace before them or
// at the end of a paragraph take the paragraph level.
void adjustLevelsLikeIcu(StringView text, std::vector<uint8_t>& levels, size_t start, size_t end,
                         uint8_t paragraphLevel) {
  using C = unicode::BidiClass;
  const auto classAt = [&](size_t i) {
    const char16_t c = text[i];
    if (c >= 0xDC00 && c < 0xE000 && i > start && text[i - 1] >= 0xD800 && text[i - 1] < 0xDC00) {
      return unicode::bidiClass(0x10000 + ((static_cast<uint32_t>(text[i - 1]) - 0xD800) << 10) + (c - 0xDC00));
    }
    return unicode::bidiClass(c);
  };
  const auto isBnOrExplicit = [](C c) {
    return c == C::BN || c == C::LRE || c == C::RLE || c == C::LRO || c == C::RLO || c == C::PDF;
  };
  const auto isSpaceLike = [&](C c) {
    return c == C::WS || c == C::B || c == C::S || isBnOrExplicit(c) || c == C::LRI || c == C::RLI || c == C::FSI ||
        c == C::PDI;
  };
  size_t i = end;
  while (i > start) {
    while (i > start && isSpaceLike(classAt(i - 1))) levels[--i] = paragraphLevel;
    while (i > start) {
      --i;
      const C c = classAt(i);
      if (isBnOrExplicit(c)) {
        levels[i] = levels[i + 1];
      } else if (c == C::B || c == C::S) {
        levels[i] = paragraphLevel;
        break;
      }
    }
  }
}

// Blink's InlineItem::SetBidiLevel: each item gets one level; an item with two is split, tags take the level of the run
// that goes on, a close tag the level of what it closes.
void assignLevels(InlineItemsData& d, const std::vector<uint8_t>& levels) {
  std::vector<InlineItem> items;
  items.reserve(d.items.size());
  size_t index = 0;
  const size_t count = d.items.size();
  const uint32_t length = static_cast<uint32_t>(levels.size());
  for (uint32_t start = 0; start < length;) {
    const uint8_t level = levels[start];
    uint32_t end = start + 1;
    while (end < length && levels[end] == level) ++end;
    while (index < count && d.items[index].endOffset < end) {
      d.items[index].bidiLevel = level;
      items.push_back(std::move(d.items[index++]));
    }
    if (index < count) {
      InlineItem& item = d.items[index];
      item.bidiLevel = level;
      if (item.endOffset == end) {
        items.push_back(std::move(item));
        ++index;
        while (index < count && d.items[index].type == Type::CloseTag) {
          d.items[index].bidiLevel = level;
          items.push_back(std::move(d.items[index++]));
        }
      } else {
        InlineItem head = item;
        head.endOffset = end;
        item.startOffset = end;
        items.push_back(std::move(head));
      }
    }
    start = end;
  }
  for (; index < count; ++index) items.push_back(std::move(d.items[index]));
  d.items = std::move(items);
}

void segmentBidi(InlineItemsData& d, const ComputedStyle& blockStyle) {
  const StringView text = d.textContent.view();
  const gfx::TextDirection direction = blockStyle.direction();
  d.baseDirection = direction;
  const bool plaintext = d.hasUnicodeBidiPlainText;
  bool mayNeedBidi = direction == gfx::TextDirection::Rtl || plaintext;
  if (!mayNeedBidi) {
    using C = unicode::BidiClass;
    for (size_t i = 0; i < text.size() && !mayNeedBidi;) {
      if (text[i] < 0x590) {  // nothing below Hebrew is strong R or explicit
        ++i;
        continue;
      }
      size_t at = i;
      const C c = unicode::bidiClass(decodeUtf16(text, at));
      mayNeedBidi = c == C::R || c == C::AL || c == C::AN || c == C::RLE || c == C::RLO || c == C::RLI || c == C::FSI ||
                    c == C::LRE || c == C::LRO || c == C::LRI;
      i = at;
    }
  }
  if (!mayNeedBidi || text.empty()) {
    if (direction == gfx::TextDirection::Rtl) {
      for (InlineItem& item : d.items) item.bidiLevel = 1;
      d.isBidiEnabled = true;
    }
    return;
  }
  const unicode::Direction forced = direction == gfx::TextDirection::Rtl ? unicode::Direction::Rtl
      : unicode::Direction::Ltr;
  unicode::BidiParagraph paragraph = unicode::resolveLevels(text, plaintext ? nullptr : &forced);
  // Paragraphs end at bidi class B (UAX #9 P1); with `plaintext` each has its own level.
  for (size_t start = 0; start < text.size();) {
    size_t end = start;
    while (end < text.size() && unicode::bidiClass(text[end]) != unicode::BidiClass::B) ++end;
    if (end < text.size()) ++end;
    uint8_t level = direction == gfx::TextDirection::Rtl ? 1 : 0;
    if (plaintext) {
      bool found = false;
      const unicode::Direction detected = unicode::detectBaseDirection(text.substr(start, end - start), &found);
      if (found) level = detected == unicode::Direction::Rtl ? 1 : 0;
    }
    if (start == 0) d.baseDirection = level ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr;
    adjustLevelsLikeIcu(text, paragraph.levels, start, end, level);
    start = end;
  }
  assignLevels(d, paragraph.levels);
  d.isBidiEnabled = direction == gfx::TextDirection::Rtl || plaintext ||
                    std::any_of(d.items.begin(), d.items.end(), [](const InlineItem& i) { return i.bidiLevel != 0; });
}

void setItemRanges(InlineItemsData& d) {
  LayoutText* current = nullptr;
  uint32_t first = 0;
  const uint32_t count = static_cast<uint32_t>(d.items.size());
  for (uint32_t i = 0; i <= count; ++i) {
    LayoutObject* object = i < count ? d.items[i].object : nullptr;
    LayoutText* text = object && object->isText() ? static_cast<LayoutText*>(object) : nullptr;
    if (text == current) continue;
    if (current) current->setItemRange(first, i - first);
    current = text;
    first = i;
  }
}

RefPtr<const InlineItemsData> buildItems(LayoutBox& block, LayoutObject* first, LayoutObject* end) {
  auto data = adoptRef(new InlineItemsData());
  data->blockStyle = block.styleRef();
  data->language = languageOf(block);
  collectItems(*data, block, first, end);
  segmentBidi(*data, block.style());
  // Where the first formatted line can start at the earliest (a marker alone does not make it, see LineBreaker).
  const auto firstContent = std::find_if(data->items.begin(), data->items.end(), [](const InlineItem& i) {
    return !i.isEmptyItem && i.type != Type::ListMarker;
  });
  data->firstContentItem = static_cast<uint32_t>(firstContent - data->items.begin());
  fonts::FontList& fonts = block.style().fontList();
  if (!fonts.fonts().empty()) computeScriptSegments(*data, fonts);
  shapeItems(*data);
  setItemRanges(*data);
  return RefPtr<const InlineItemsData>(std::move(data));
}

// --- ::first-line (CSS Pseudo 4 §2.3) -------------------------------------------------------------------------------

// Whether any sheet has ::first-line rules; most documents have none.
bool usesFirstLineRules(style::StyleEngine& engine, const dom::Element& element) {
  const auto pseudo = css::PseudoElement::FirstLine;
  const style::RuleSet* doc = engine.authorRules(element.document());
  const style::RuleSet* scope = engine.authorRules(element.treeScope());
  return (doc && doc->pseudoElementRules(pseudo)) || (scope && scope->pseudoElementRules(pseudo)) ||
         engine.userAgentRules().pseudoElementRules(pseudo);
}

// The element a block's first line belongs to: the block, or for an anonymous wrapper that starts its parent's flow,
// the parent's.
dom::Element* firstLineElement(const LayoutBox& block) {
  const LayoutObject* o = &block;
  while (o && o->isAnonymous()) {
    for (const LayoutObject* before = o->previousSibling(); before; before = before->previousSibling()) {
      if (!before->isFloating() && !before->isOutOfFlowPositioned()) return nullptr;
    }
    o = o->parent();
  }
  if (!o || !o->node() || !o->node()->isElementNode() || o->isPseudoElement()) return nullptr;
  return static_cast<dom::Element*>(o->node());
}

bool sameFontAndSpacing(const ComputedStyle& a, const ComputedStyle& b) {
  return &a.fontList() == &b.fontList() && usedLetterSpacing(a) == usedLetterSpacing(b) &&
         usedWordSpacing(a) == usedWordSpacing(b);
}

// The first-line variant shares offsets with the base items, so a different text-transform can only change characters
// one for one (Blink forces the same: its ShapeTextForFirstLineIfNeeded keeps the length).
void applyFirstLineTransform(std::u16string& text, const InlineItem& item, const ComputedStyle& s) {
  if (s.textTransform() == style::ETextTransform::None) return;
  for (uint32_t i = item.startOffset; i < item.endOffset; ++i) {
    size_t at = i;
    const uint32_t cp = decodeUtf16(text, at);
    uint32_t mapped = cp;
    if (s.textTransform() == style::ETextTransform::Uppercase) mapped = unicode::toUpperSimple(cp);
    else if (s.textTransform() == style::ETextTransform::Lowercase) mapped = unicode::toLowerSimple(cp);
    if (mapped != cp && (mapped < 0x10000) == (cp < 0x10000)) {
      std::u16string out;
      appendUtf16(out, mapped);
      text.replace(i, out.size(), out);
    }
    i = static_cast<uint32_t>(at) - 1;
  }
}

RefPtr<const InlineItemsData> buildFirstLineItems(LayoutBox& block, const InlineItemsData& base) {
  style::StyleEngine* engine = block.view().styleEngine();
  dom::Element* element = firstLineElement(block);
  if (!engine || !element || !usesFirstLineRules(*engine, *element)) return nullptr;
  std::shared_ptr<const ComputedStyle> blockFirstLine =
      engine->ensureComputedStyle(*element, dom::PseudoKey(dom::PseudoId::FirstLine));
  if (!blockFirstLine) return nullptr;
  // ::first-line rules elsewhere in the document give this element a style equal in everything lines depend on (shaping,
  // and the inherited properties the text paints with).
  const ComputedStyle& plain = block.style();
  if (sameFontAndSpacing(plain, *blockFirstLine) && plain.textTransform() == blockFirstLine->textTransform() &&
      plain.lineHeight() == blockFirstLine->lineHeight() && plain.inheritedEqual(*blockFirstLine)) {   // colour, among the rest, paints
    return nullptr;
  }
  // Inline boxes on the first line inherit from the first-line style of their parent (CSS Pseudo 4 §2.3.1).
  std::vector<std::pair<const LayoutObject*, std::shared_ptr<const ComputedStyle>>> stack;
  auto data = adoptRef(new InlineItemsData());
  data->textContent = base.textContent;
  data->scriptSegments = base.scriptSegments;
  data->baseDirection = base.baseDirection;
  data->isBidiEnabled = base.isBidiEnabled;
  data->hasUnicodeBidiPlainText = base.hasUnicodeBidiPlainText;
  data->isEmptyInline = base.isEmptyInline;
  data->isBlockLevel = base.isBlockLevel;
  data->firstContentItem = base.firstContentItem;
  data->hasFloats = base.hasFloats;
  data->hasForcedBreak = base.hasForcedBreak;
  data->hasBlockInInline = base.hasBlockInInline;
  data->hasClonedDecorations = base.hasClonedDecorations;
  data->language = base.language;
  data->blockStyle = blockFirstLine;
  data->styles.push_back(blockFirstLine);
  data->items = base.items;
  data->offsetMapping = std::make_unique<OffsetMapping>(*base.offsetMapping);
  const auto currentStyle = [&]() -> const std::shared_ptr<const ComputedStyle>& {
    return stack.empty() ? blockFirstLine : stack.back().second;
  };
  std::u16string text(base.textContent.view());
  bool transformed = false, reshape = false;
  for (InlineItem& item : data->items) {
    if (item.type == Type::OpenTag) {
      std::shared_ptr<const ComputedStyle> s = item.object->styleRef();
      if (item.object->node() && item.object->node()->isElementNode() && !item.object->isPseudoElement()) {
        style::StyleRecalcContext context;
        if (auto resolved = engine->resolver().resolveStyle(static_cast<dom::Element&>(*item.object->node()), context,
                                                            currentStyle().get(), currentStyle().get()))
          s = std::move(resolved);
      }
      stack.push_back({item.object, s});
      data->styles.push_back(s);
      if (!sameFontAndSpacing(*item.style, *s)) reshape = true;
      item.style = s.get();
    } else if (item.type == Type::CloseTag) {
      if (!stack.empty() && stack.back().first == item.object) {
        item.style = stack.back().second.get();
        stack.pop_back();
      }
    } else if (item.type == Type::Text || item.type == Type::Control) {
      const ComputedStyle& s = *currentStyle();
      if (item.style && !sameFontAndSpacing(*item.style, s)) reshape = true;
      if (item.style && item.style->textTransform() != s.textTransform() && item.type == Type::Text) {
        applyFirstLineTransform(text, item, s);
        transformed = true;
      }
      item.style = &s;
    }
  }
  if (transformed) data->textContent = String(StringView(text));
  if (reshape || transformed) {
    for (InlineItem& item : data->items) {
      item.shapeResult = nullptr;
      item.fontRuns = nullptr;
      item.positions = nullptr;
    }
    shapeItems(*data);
  }
  return RefPtr<const InlineItemsData>(std::move(data));
}

}  // namespace

LayoutObject* InlineNode::firstObject() const { return first_ ? first_ : (box_ ? box_->firstChild() : nullptr); }

void InlineNode::prepareLayoutIfNeeded() {
  if (!box_) return;
  auto* cache = dynamic_cast<InlineNodeCache*>(box_->algorithmData());
  LayoutObject* first = firstObject();
  // Valid while the same objects with the same styles are there and no text or inline box asked for layout since.
  if (cache && cache->first == first_ && cache->end == end_ && cache->blockStyle == &box_->style() && cache->data) {
    bool valid = true;
    size_t index = 0;
    walkInlineObjects(first, end_, [&](LayoutObject& o, bool entering) {
      if (!entering || !valid) return;
      valid = index < cache->objects.size() && cache->objects[index].first == &o &&
          cache->objects[index].second == &o.style() &&
              !((o.isText() || o.isInline()) && o.needsLayout());
      ++index;
    });
    if (valid && index == cache->objects.size()) {
      data_ = cache->data;
      firstLineData_ = cache->firstLine;
      return;
    }
  }
  data_ = buildItems(*box_, first, end_);
  firstLineData_ = nullptr;
  // A box whose algorithm data is someone else's just does not cache.
  if (!cache && box_->algorithmData()) return;
  if (!cache) {
    auto owned = std::make_unique<InlineNodeCache>();
    cache = owned.get();
    box_->setAlgorithmData(std::move(owned));
  }
  cache->first = first_;
  cache->end = end_;
  cache->blockStyle = &box_->style();
  cache->data = data_;
  cache->firstLine = nullptr;
  cache->firstLineComputed = false;
  cache->objects.clear();
  walkInlineObjects(first, end_, [&](LayoutObject& o, bool entering) {
    if (!entering) return;
    cache->objects.emplace_back(&o, &o.style());
    if (o.isText() || o.isInline()) o.clearNeedsLayout();
  });
}

// Validating walks every object of the formatting context, so it happens once per node, not once per line: the line
// breaker asks for each line it starts. prepareLayoutIfNeeded() validates again where the tree may have changed.
const RefPtr<const InlineItemsData>& InlineNode::itemsData(bool firstLine) {
  if (!data_) prepareLayoutIfNeeded();
  if (!firstLine || !box_ || !data_) return data_;
  auto* cache = dynamic_cast<InlineNodeCache*>(box_->algorithmData());
  if (cache && cache->data == data_ && cache->firstLineComputed) {
    firstLineData_ = cache->firstLine;
  } else if (!firstLineData_) {
    firstLineData_ = buildFirstLineItems(*box_, *data_);
    if (cache && cache->data == data_) {
      cache->firstLine = firstLineData_;
      cache->firstLineComputed = true;
    }
  }
  return firstLineData_ ? firstLineData_ : data_;
}

// CSS Sizing 3 §4 for an inline formatting context: min-content breaks at every opportunity, max-content only where
// forced. Floats: CSS 2.1 §10.3.5 preferred widths, as Blink's ComputeContentSize: in max-content they sit beside the
// line they are on; `clear` starts a new row of them.
MinMaxSizesResult InlineNode::computeMinMaxSizes(WritingMode mode, const ConstraintSpace& space, MinMaxSizesType) {
  prepareLayoutIfNeeded();
  MinMaxSizes sizes;
  bool dependsOnBlockConstraints = false;
  const auto measure = [&](LineBreaker::Mode breakerMode) {
    const LayoutUnit width = breakerMode == LineBreaker::Mode::MaxContent ? LayoutUnit::max() : LayoutUnit();
    LineLayoutOpportunity opportunity{LayoutUnit(), width, LayoutUnit(), width};
    ExclusionSpace exclusions;
    LineBreaker breaker(*this, breakerMode, space, opportunity, nullptr, &exclusions);
    LayoutUnit result;
    LayoutUnit floatsLeft, floatsRight, floatsBefore;
    while (!breaker.isFinished()) {
      LineInfo line;
      breaker.nextLine(&line);
      LayoutUnit floats;
      for (const InlineItemResult& r : line.results) {
        if (r.item->type != Type::Floating) continue;
        auto* box = static_cast<LayoutBox*>(r.item->object);
        const MinMaxSizesResult child = BlockNode(box).computeMinMaxSizes(mode, MinMaxSizesType::Content, space);
        dependsOnBlockConstraints = dependsOnBlockConstraints || child.dependsOnBlockConstraints;
        const WritingDirectionMode wd(mode, box_->style().direction());
        const LayoutUnit margins = box->marginsFor(LayoutUnit()).toLogical(wd).inlineSum();
        if (breakerMode == LineBreaker::Mode::MinContent) {
          result = gfx::layoutMax(result, child.sizes.minSize + margins);
          continue;
        }
        const style::EClear clear = box->style().clear();
        if (clear != style::EClear::None) {
          floatsBefore = gfx::layoutMax(floatsBefore, floatsLeft + floatsRight);
          floatsLeft = floatsRight = LayoutUnit();
        }
        const style::EFloat side = box->style().floating();
        const bool leftSide = side == style::EFloat::Left || (side == style::EFloat::InlineStart && wd.isLtr()) ||
                              (side == style::EFloat::InlineEnd && !wd.isLtr());
        (leftSide ? floatsLeft : floatsRight) += child.sizes.maxSize + margins;
      }
      floats = floatsLeft + floatsRight;
      // What hangs at the end of a line takes no room in min-content (CSS Text 3 §4.1.3); max-content has no such end.
      result =
          gfx::layoutMax(result,
                         (breakerMode == LineBreaker::Mode::MinContent ? line.width - line.hangWidth : line.width) +
                             floats);
      result = gfx::layoutMax(result, floatsBefore);
      if (line.hasForcedBreak) {
        // A forced break ends the row of floats beside this line.
        floatsLeft = floatsRight = LayoutUnit();
      }
    }
    return result;
  };
  sizes.minSize = measure(LineBreaker::Mode::MinContent);
  sizes.maxSize = measure(LineBreaker::Mode::MaxContent);
  // A negative text-indent, or a hyphen at the end of the text, can make min larger than max: max follows, as measured.
  sizes.maxSize = gfx::layoutMax(sizes.minSize, sizes.maxSize);
  return {sizes, dependsOnBlockConstraints};
}

}  // namespace web::layout
