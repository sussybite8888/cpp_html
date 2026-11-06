// Item collection (docs/design/layout.md §10). The white-space phase I of CSS Text 3 §4.1.1 runs here, over the whole
// inline formatting context and across inline boxes, as Blink's InlineItemsBuilder does; phase II (spaces at line ends)
// is the line breaker's. Measured against Chrome 156 (tests/probes/layout-inline-breaking):
//   * CSS Text 3 §4.1.3 lets a UA remove a segment break between East Asian characters. Chrome 156 does not, in any
//     language: "日\n本" keeps a space (the deliberate deviation from the plan's "incl. CJK rules"). Only U+200B on
//     either side removes it.
//   * text-transform changes the length per code point, -webkit-text-security per grapheme cluster: each such change is
//     a Variable unit of the offset mapping, and only there do DOM and text-content offsets differ.
//   * U+000D counts as a collapsible space; with preserved white space U+000C and U+000D are ignored control items.
//   * Inline boxes are never culled here: every open tag asks for a box fragment, since geometry queries read them.
#include "layout/inline/items/inline_items_builder.h"

#include <algorithm>

#include "base/utf.h"
#include "dom/document.h"
#include "dom/element.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"
#include "style/computed_style.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

namespace web::layout {

namespace {

using Type = InlineItem::Type;
using style::ComputedStyle;

constexpr char16_t kObjectReplacement = 0xFFFC, kZeroWidthSpace = 0x200B, kZeroWidthNonJoiner = 0x200C,
                   kNoBreakSpace = 0xA0, kLRE = 0x202A, kRLE = 0x202B, kPDF = 0x202C, kLRO = 0x202D, kRLO = 0x202E,
                   kLRI = 0x2066, kRLI = 0x2067, kFSI = 0x2068, kPDI = 0x2069;

// Characters that get an item of their own with preserved white space, so the line breaker can handle them (Blink's
// IsControlItemCharacter): U+000A, U+0009, the ignored U+000C and U+000D, and ZWNJ, which starts a new text item so it
// stops kerning across it.
bool isControlItemCharacter(char16_t c) {
  return c == '\n' || c == '\t' || c == '\f' || c == '\r' || c == kZeroWidthNonJoiner;
}

bool preservesWhiteSpaces(const ComputedStyle& s) {
  using C = style::EWhiteSpaceCollapse;
  return s.whiteSpaceCollapse() == C::Preserve || s.whiteSpaceCollapse() == C::BreakSpaces;
}
bool preservesBreaks(const ComputedStyle& s) {
  return s.whiteSpaceCollapse() == style::EWhiteSpaceCollapse::PreserveBreaks;
}

bool moveToEndOfCollapsibleSpaces(StringView s, uint32_t& i) {
  bool hasNewline = s[i] == '\n';
  for (++i; i < s.size() && isCollapsibleSpace(s[i]); ++i) hasNewline |= s[i] == '\n';
  return hasNewline;
}

// Blink's IsInlineBoxStartEmpty: an edge with border or padding, or with a margin outside the line-height calculation
// quirk (Quirks Mode §3.3), makes the line it is on not empty (CSS 2.1 §9.4.2). Percentages only need to be non-zero.
bool isBoxEdgeEmpty(const LayoutBoxModelObject& o, bool start) {
  const WritingDirectionMode wd = o.style().writingDirection();
  const BoxStrut border = o.borderWidths().toLogical(wd);
  const BoxStrut padding = o.paddingFor(LayoutUnit(100)).toLogical(wd);
  const BoxStrut margin = o.marginsFor(LayoutUnit(100)).toLogical(wd);
  if ((start ? border.inlineStart : border.inlineEnd) != LayoutUnit()) return false;
  if ((start ? padding.inlineStart : padding.inlineEnd) != LayoutUnit()) return false;
  if ((start ? margin.inlineStart : margin.inlineEnd) == LayoutUnit()) return true;
  return o.node() && (o.node()->document().inQuirksMode() || o.node()->document().inLimitedQuirksMode());
}

// MathML Core §3.2.1 italic mappings of `text-transform: math-auto` for a single character (Blink's ItalicMathVariant).
uint32_t italicMathVariant(uint32_t c) {
  if (c >= 'A' && c <= 'Z') return 0x1D434 + (c - 'A');
  if (c == 'h') return 0x210E;
  if (c >= 'a' && c <= 'z') return 0x1D44E + (c - 'a');
  if (c == 0x131) return 0x1D6A4;
  if (c == 0x237) return 0x1D6A5;
  if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) return 0x1D6E2 + (c - 0x391);
  if (c >= 0x3B1 && c <= 0x3C9) return 0x1D6FC + (c - 0x3B1);
  switch (c) {
    case 0x3F4: return 0x1D6F3;
    case 0x2207: return 0x1D6FB;
    case 0x2202: return 0x1D715;
    case 0x3F5: return 0x1D716;
    case 0x3D1: return 0x1D717;
    case 0x3F0: return 0x1D718;
    case 0x3D5: return 0x1D719;
    case 0x3F1: return 0x1D71A;
    case 0x3D6: return 0x1D71B;
    default: return 0;
  }
}

// The character before a text for `capitalize` (Blink's LayoutText::PreviousCharacter): the last character of the text
// before it in tree order, looking through inline boxes and empty text; anything else counts as a space.
uint32_t previousCharacterForCapitalize(const LayoutObject& text) {
  for (const LayoutObject* o = &text;;) {
    if (o->previousSibling()) {
      o = o->previousSibling();
      while (o->lastChild()) o = o->lastChild();
    } else {
      o = o->parent();
    }
    if (!o) return ' ';
    if (o->isInline()) continue;
    if (!o->isText()) return ' ';
    StringView prev = static_cast<const LayoutText*>(o)->text().view();
    if (prev.empty()) continue;
    size_t i = prev.size();
    return decodeUtf16Backward(prev, i);
  }
}

// CSS Text 3 §2.1.1 as Blink's Capitalize: the first character of every word segment (UAX #29, Chrome's word break
// iterator) takes its simple title case, so the length never changes; NBSP separates words like a space.
String capitalize(StringView s, uint32_t previous) {
  std::u16string withPrevious;
  appendUtf16(withPrevious, previous == kNoBreakSpace ? ' ' : previous);
  const size_t prefix = withPrevious.size();
  withPrevious.append(s);
  std::replace(withPrevious.begin(), withPrevious.end(), kNoBreakSpace, u' ');
  std::u16string out(s);
  for (size_t b : unicode::wordBoundaries(withPrevious)) {
    if (b < prefix || b >= withPrevious.size()) continue;
    const size_t at = b - prefix;
    if (s[at] == kNoBreakSpace) continue;
    size_t next = at;
    const uint32_t cp = decodeUtf16(s, next);
    const uint32_t title = unicode::toTitleSimple(cp);
    if (title == cp) continue;
    std::u16string mapped;
    appendUtf16(mapped, title);
    if (mapped.size() == next - at) out.replace(at, mapped.size(), mapped);
  }
  return String(StringView(out));
}

}  // namespace

InlineItem& InlineItemsBuilder::addItem(Type type, uint32_t start, uint32_t end, LayoutObject* object) {
  InlineItem item;
  item.type = type;
  item.object = object;
  item.startOffset = start;
  item.endOffset = end;
  if (object) {
    item.style = &object->style();
    if (data_.styles.empty() || data_.styles.back().get() != item.style) data_.styles.push_back(object->styleRef());
  }
  data_.items.push_back(std::move(item));
  return data_.items.back();
}

InlineItem& InlineItemsBuilder::appendOpaque(Type type, char16_t c, LayoutObject* object) {
  text_.push_back(c);
  mapping_.appendUnmapped(1);
  const uint32_t end = static_cast<uint32_t>(text_.size());
  InlineItem& item = addItem(type, end - 1, end, object);
  item.endCollapseType = InlineItem::OpaqueToCollapsing;
  return item;
}

InlineItem& InlineItemsBuilder::appendOpaque(Type type, LayoutObject* object) {
  const uint32_t end = static_cast<uint32_t>(text_.size());
  InlineItem& item = addItem(type, end, end, object);
  item.endCollapseType = InlineItem::OpaqueToCollapsing;
  return item;
}

// The scan stops where the last one stopped: `<b></b> ` repeated leaves nothing but opaque items behind it. An item
// once seen as not opaque stays so.
InlineItem* InlineItemsBuilder::lastItemToCollapseWith() {
  const std::vector<InlineItem>& items = data_.items;
  for (size_t i = items.size(); i > collapseScanEnd_; --i) {
    if (items[i - 1].endCollapseType != InlineItem::OpaqueToCollapsing) {
      collapseItem_ = i;
      break;
    }
  }
  collapseScanEnd_ = items.size();
  return collapseItem_ ? &data_.items[collapseItem_ - 1] : nullptr;
}

// CSS Text 3 §4.1.2 at the end of the block, before a forced break, or a segment break rule: the space goes, the item
// stays (its object still needs an item).
void InlineItemsBuilder::removeTrailingCollapsibleSpace(InlineItem& item) {
  // A forced break and a block in an inline only pretend to end with a space.
  if (item.type != Type::Text) return;
  DCHECK(item.length() && text_[item.endOffset - 1] == u' ');
  const uint32_t space = item.endOffset - 1;
  text_.erase(space, 1);
  mapping_.collapseTrailingSpace(space);
  item.endOffset = space;
  item.endCollapseType = InlineItem::Collapsed;
  if (!item.length()) item.isEmptyItem = true;
  for (InlineItem* i = &item + 1; i != data_.items.data() + data_.items.size(); ++i) {
    --i->startOffset;
    --i->endOffset;
  }
}

void InlineItemsBuilder::removeTrailingCollapsibleSpaceIfExists() {
  InlineItem* item = lastItemToCollapseWith();
  if (item && item->endCollapseType == InlineItem::Collapsible) removeTrailingCollapsibleSpace(*item);
}

void InlineItemsBuilder::restoreTrailingCollapsibleSpace(InlineItem& item) {
  const uint32_t at = item.endOffset;
  mapping_.restoreTrailingSpace(at);
  text_.insert(at, 1, u' ');
  ++item.endOffset;
  item.isEmptyItem = false;
  item.endCollapseType = InlineItem::Collapsible;
  for (InlineItem* i = &item + 1; i != data_.items.data() + data_.items.size(); ++i) {
    ++i->startOffset;
    ++i->endOffset;
  }
}

void InlineItemsBuilder::restoreTrailingCollapsibleSpaceIfRemoved() {
  InlineItem* item = lastItemToCollapseWith();
  if (item && item->endCollapseType == InlineItem::Collapsed) restoreTrailingCollapsibleSpace(*item);
}

// CSS Text 3 §4.1.3 segment break transformation, as Chrome 156 runs it: removed next to U+200B, otherwise a space.
bool InlineItemsBuilder::shouldRemoveNewline(uint32_t spaceIndex, StringView after, size_t afterIndex) const {
  if (spaceIndex && text_[spaceIndex - 1] == kZeroWidthSpace) return true;
  return afterIndex < after.size() && after[afterIndex] == kZeroWidthSpace;
}

void InlineItemsBuilder::mapSourceRange(Source& s, uint32_t from, uint32_t to, bool keep) {
  const auto plain = [&](uint32_t n) { keep ? mapping_.appendIdentity(n) : mapping_.appendCollapsed(n); };
  if (!s.variables) return plain(to - from);
  while (from < to) {
    while (s.nextVariable < s.variables->size() && (*s.variables)[s.nextVariable].contentEnd <= from) ++s.nextVariable;
    if (s.nextVariable == s.variables->size() ||
        (*s.variables)[s.nextVariable].contentStart >= to) return plain(to - from);
    const VariableUnit& v = (*s.variables)[s.nextVariable];
    if (from < v.contentStart) {
      plain(v.contentStart - from);
      from = v.contentStart;
    }
    const uint32_t end = std::min(to, v.contentEnd);
    const uint32_t domLength = from == v.contentStart ? v.domEnd - v.domStart : 0;
    if (keep) mapping_.appendVariable(domLength, end - from);
    else mapping_.appendCollapsed(domLength);
    from = end;
  }
}

void InlineItemsBuilder::appendSourceRange(Source& s, uint32_t from, uint32_t to) {
  text_.append(s.text.substr(from, to - from));
  mapSourceRange(s, from, to, true);
}

// A text item with no characters keeps its LayoutText in the items (fragment refs, item ranges), and does not count.
void InlineItemsBuilder::appendEmptyTextItem(LayoutText& t) {
  const uint32_t offset = static_cast<uint32_t>(text_.size());
  InlineItem& item = addItem(Type::Text, offset, offset, &t);
  item.endCollapseType = InlineItem::OpaqueToCollapsing;
  item.isEmptyItem = true;
  item.isBlockLevel = true;
}

// CSS Text 3 §4.1.1 phase I for `white-space-collapse: collapse` (Blink's AppendCollapseWhitespace): the text
// alternates space runs and other runs. The first run interacts with the previous item: it may collapse into its
// trailing space or make a segment break rule remove that space; later runs only see this text.
void InlineItemsBuilder::appendCollapseWhitespace(Source& s, uint32_t start, uint32_t end, LayoutText& t) {
  const StringView text = s.text.substr(0, end);
  uint8_t endCollapse = InlineItem::NotCollapsible;
  bool spaceRunHasNewline = false;
  uint32_t i = start;
  uint32_t startOffset;
  if (isCollapsibleSpace(text[start])) {
    spaceRunHasNewline = moveToEndOfCollapsibleSpaces(text, i);
    bool insertSpace = false;
    if (InlineItem* item = lastItemToCollapseWith()) {
      if (item->endCollapseType == InlineItem::NotCollapsible) {
        insertSpace = true;  // the previous item ended in something else: this run makes the space
      } else if (item->endCollapseType == InlineItem::Collapsible) {
        // Collapses into the previous item's space, which may hold a segment break that only now sees what follows.
        if (item->isEndCollapsibleNewline) {
          if (shouldRemoveNewline(item->endOffset - 1, text, i)) {
            removeTrailingCollapsibleSpace(*item);
            spaceRunHasNewline = false;
          } else {
            spaceRunHasNewline = true;
          }
        } else if (spaceRunHasNewline && item->type != Type::Control) {
          item->isEndCollapsibleNewline = true;
        }
        // CSS Text 3 §5.1: the space that stays is in text that does not wrap, this one is in text that does: an
        // opportunity is lost unless one is put in (Blink's generated break opportunity).
        if (item->style && item->style->textWrapMode() != style::ETextWrapMode::Wrap &&
            t.style().textWrapMode() == style::ETextWrapMode::Wrap) {
          appendGeneratedBreakOpportunity(t);
        }
      }
    }  // else: at the start of the block, leading spaces go (phase II as Blink folds it into phase I)
    if (insertSpace && spaceRunHasNewline && shouldRemoveNewline(static_cast<uint32_t>(text_.size()), text, i))
      insertSpace = spaceRunHasNewline = false;
    startOffset = static_cast<uint32_t>(text_.size());
    if (insertSpace) {
      text_.push_back(u' ');
      mapSourceRange(s, start, start + 1, true);
      mapSourceRange(s, start + 1, i, false);
    } else {
      mapSourceRange(s, start, i, false);
    }
    if (i == end) endCollapse = InlineItem::Collapsible;
  } else {
    // What this text starts with decides a segment break the previous item ended with.
    InlineItem* item = lastItemToCollapseWith();
    if (item && item->endCollapseType == InlineItem::Collapsible && item->isEndCollapsibleNewline &&
        shouldRemoveNewline(item->endOffset - 1, text, start))
      removeTrailingCollapsibleSpace(*item);
    startOffset = static_cast<uint32_t>(text_.size());
  }
  while (i < end) {
    const uint32_t runStart = i;
    while (i < end && !isCollapsibleSpace(text[i])) ++i;
    appendSourceRange(s, runStart, i);
    if (i == end) {
      endCollapse = InlineItem::NotCollapsible;
      spaceRunHasNewline = false;
      break;
    }
    const uint32_t spaces = i;
    spaceRunHasNewline = moveToEndOfCollapsibleSpaces(text, i);
    if (spaceRunHasNewline && shouldRemoveNewline(static_cast<uint32_t>(text_.size()), text, i)) {
      // The segment break rule removed the run: the item ends in what came before it, which must stay (U+200B).
      mapSourceRange(s, spaces, i, false);
      spaceRunHasNewline = false;
      endCollapse = InlineItem::NotCollapsible;
    } else {
      text_.push_back(u' ');
      mapSourceRange(s, spaces, spaces + 1, true);
      mapSourceRange(s, spaces + 1, i, false);
      endCollapse = InlineItem::Collapsible;
    }
  }
  if (text_.size() == startOffset) return appendEmptyTextItem(t);
  InlineItem& item = addItem(Type::Text, startOffset, static_cast<uint32_t>(text_.size()), &t);
  item.endCollapseType = endCollapse;
  item.isEndCollapsibleNewline = endCollapse == InlineItem::Collapsible && spaceRunHasNewline;
}

// `white-space-collapse: preserve | break-spaces`: nothing collapses; control characters get items of their own.
void InlineItemsBuilder::appendPreserveWhitespace(Source& s, LayoutText& t) {
  const StringView text = s.text;
  const uint32_t n = static_cast<uint32_t>(text.size());
  for (uint32_t start = 0; start < n;) {
    const char16_t c = text[start];
    if (c == '\n') {
      appendForcedBreak(t);
      ++start;
      continue;
    }
    if (c == '\t') {
      uint32_t end = start + 1;
      while (end < n && text[end] == '\t') ++end;
      const uint32_t from = static_cast<uint32_t>(text_.size());
      appendSourceRange(s, start, end);
      InlineItem& item = addItem(Type::Control, from, from + (end - start), &t);
      item.endCollapseType = InlineItem::NotCollapsible;
      start = end;
      continue;
    }
    if (c == '\f' || c == '\r') {
      const uint32_t from = static_cast<uint32_t>(text_.size());
      appendSourceRange(s, start, start + 1);
      addItem(Type::Control, from, from + 1, &t).isEmptyItem = true;
      ++start;
      continue;
    }
    uint32_t end = start + 1;
    while (end < n && !isControlItemCharacter(text[end])) ++end;
    const uint32_t from = static_cast<uint32_t>(text_.size());
    appendSourceRange(s, start, end);
    addItem(Type::Text, from, from + (end - start), &t);
    start = end;
  }
}

// `white-space-collapse: preserve-breaks`: line feeds are forced breaks, the rest collapses.
void InlineItemsBuilder::appendPreserveNewline(Source& s, LayoutText& t) {
  const StringView text = s.text;
  const uint32_t n = static_cast<uint32_t>(text.size());
  for (uint32_t start = 0; start < n;) {
    if (text[start] == '\n') {
      appendForcedBreakCollapseWhitespace(t);
      ++start;
      continue;
    }
    uint32_t end = start + 1;
    while (end < n && text[end] != '\n') ++end;
    appendCollapseWhitespace(s, start, end, t);
    start = end;
  }
}

// CSS Writing Modes 4 §2.4.5: a forced paragraph break inside bidi controls closes them and opens them again after.
void InlineItemsBuilder::appendForcedBreak(LayoutObject& o) {
  for (auto it = bidiContext_.rbegin(); it != bidiContext_.rend(); ++it) appendOpaque(Type::BidiControl, it->exit, &o);
  const uint32_t from = static_cast<uint32_t>(text_.size());
  text_.push_back(u'\n');
  mapping_.appendIdentity(1);
  InlineItem& item = addItem(Type::Control, from, from + 1, &o);
  item.isForcedBreak = true;
  // Following collapsible spaces are leading spaces of the next line: they collapse into this "space".
  item.endCollapseType = InlineItem::Collapsible;
  data_.hasForcedBreak = true;
  for (const BidiContext& b : bidiContext_) appendOpaque(Type::BidiControl, b.enter, &o);
}

void InlineItemsBuilder::appendForcedBreakCollapseWhitespace(LayoutObject& o) {
  removeTrailingCollapsibleSpaceIfExists();  // CSS Text 3 §4.1.2: spaces before a forced break go
  appendForcedBreak(o);
}

// <wbr>: an opportunity whatever the white-space (HTML §15.3.3). It makes a line box as measured.
void InlineItemsBuilder::appendBreakOpportunity(LayoutObject& o) {
  InlineItem& item = appendOpaque(Type::Control, kZeroWidthSpace, &o);
  item.isGeneratedBreak = true;
  item.isEmptyItem = false;
}

void InlineItemsBuilder::appendGeneratedBreakOpportunity(LayoutObject& o) {
  InlineItem& item = appendOpaque(Type::Control, kZeroWidthSpace, &o);
  item.isGeneratedBreak = true;
  item.isEmptyItem = true;
}

// CSS Text 3 §2.1 and the (non-standard) -webkit-text-security, which masks one grapheme cluster with one character.
String languageOf(const LayoutObject& object) {
  const String& locale = object.style().fontDescription().locale;
  if (!locale.isEmpty()) return locale;
  for (const LayoutObject* o = &object; o; o = o->parent()) {
    if (const dom::Node* node = o->node()) {
      const dom::Element* element = node->isElementNode() ? static_cast<const dom::Element*>(node)
          : node->parentElement();
      return element ? element->computeInheritedLanguage().string() : String();
    }
  }
  return String();
}

void InlineItemsBuilder::applyTextTransformAndSecurity(const LayoutText& t, String& text,
                                                       std::vector<VariableUnit>& variables) const {
  const ComputedStyle& s = t.style();
  const StringView original = text.view();
  // Each code point on its own, so a length change is a unit; a language rule that only works in context (final sigma,
  // Lithuanian dots) keeps the length of its parts, or the whole text becomes one unit.
  const auto perCodePoint = [&](auto&& mapOne, const String& whole) {
    bool ascii = std::all_of(original.begin(), original.end(), [](char16_t c) { return c < 0x80; });
    if (ascii) return;
    uint32_t content = 0;
    std::vector<VariableUnit> units;
    for (size_t i = 0; i < original.size();) {
      const size_t at = i;
      const uint32_t cp = decodeUtf16(original, i);
      std::u16string one;
      appendUtf16(one, cp);
      const uint32_t length = static_cast<uint32_t>(mapOne(String(StringView(one))).length());
      if (length != i - at)
        units.push_back({content, content + length, static_cast<uint32_t>(at), static_cast<uint32_t>(i)});
      content += length;
    }
    if (content == whole.length()) variables = std::move(units);
    else variables = {{0, static_cast<uint32_t>(whole.length()), 0, static_cast<uint32_t>(original.size())}};
  };
  String transformed = text;
  switch (s.textTransform()) {
    case style::ETextTransform::None: break;
    case style::ETextTransform::Capitalize:
      transformed = capitalize(original, previousCharacterForCapitalize(t));
      break;
    case style::ETextTransform::Uppercase: {
      const String lang = languageOf(t);
      transformed = unicode::toUpper(text, lang.view());
      perCodePoint([&](const String& o) { return unicode::toUpper(o, lang.view()); }, transformed);
      break;
    }
    case style::ETextTransform::Lowercase: {
      const String lang = languageOf(t);
      transformed = unicode::toLower(text, lang.view());
      perCodePoint([&](const String& o) { return unicode::toLower(o, lang.view()); }, transformed);
      break;
    }
    case style::ETextTransform::MathAuto: {
      size_t i = 0;
      const uint32_t cp = original.empty() ? 0 : decodeUtf16(original, i);
      if (i == original.size() && i) {
        if (const uint32_t italic = italicMathVariant(cp)) {
          std::u16string out;
          appendUtf16(out, italic);
          transformed = String(StringView(out));
          if (out.size() != i) variables = {{0, static_cast<uint32_t>(out.size()), 0, static_cast<uint32_t>(i)}};
        }
      }
      break;
    }
  }
  text = std::move(transformed);
  char16_t mask = 0;
  switch (s.webkitTextSecurity()) {
    case style::ETextSecurity::None: return;
    case style::ETextSecurity::Disc: mask = 0x2022; break;
    case style::ETextSecurity::Circle: mask = 0x25E6; break;
    case style::ETextSecurity::Square: mask = 0x25A0; break;
  }
  // Masking the transformed text: its grapheme clusters map onto the DOM through the transform's units.
  const std::vector<size_t> boundaries = unicode::graphemeBoundaries(text.view());
  std::vector<VariableUnit> masked;
  std::u16string out;
  out.reserve(boundaries.size());
  size_t unit = 0;
  uint32_t delta = 0;  // DOM offset minus content offset after the units passed so far
  const auto domOf = [&](uint32_t content) -> uint32_t {
    for (; unit < variables.size() && content >= variables[unit].contentEnd; ++unit)
      delta = variables[unit].domEnd - variables[unit].contentEnd;
    if (unit < variables.size() && content > variables[unit].contentStart) return variables[unit].domEnd;
    return content + delta;
  };
  for (size_t b = 0; b + 1 < boundaries.size(); ++b) {
    const uint32_t at = static_cast<uint32_t>(out.size());
    out.push_back(mask);
    const uint32_t domFrom = domOf(static_cast<uint32_t>(boundaries[b]));
    const uint32_t domTo = domOf(static_cast<uint32_t>(boundaries[b + 1]));
    // Several clusters out of one DOM character ("SS" of ß) have the masks one unit: no clusters of no DOM text.
    if (domFrom == domTo && !masked.empty()) masked.back().contentEnd = at + 1;
    else masked.push_back({at, at + 1, domFrom, domTo});
  }
  // Only what changed the length is a unit; the rest maps one to one.
  const auto sameLength = [](const VariableUnit& v) { return v.contentEnd - v.contentStart == v.domEnd - v.domStart; };
  masked.erase(std::remove_if(masked.begin(), masked.end(), sameLength), masked.end());
  variables = std::move(masked);
  text = String(StringView(out));
}

void InlineItemsBuilder::appendText(LayoutText& t) {
  const dom::Node* node = t.node();
  mapping_.setSource(&t, node, t.textStartOffset());
  if (t.isLineBreak()) {
    appendForcedBreakCollapseWhitespace(t);
    return;
  }
  if (node && node->isElementNode()) {  // <wbr>: a text object of the element holding U+200B
    appendBreakOpportunity(t);
    return;
  }
  String text = t.text();
  std::vector<VariableUnit> variables;
  applyTextTransformAndSecurity(t, text, variables);
  if (text.isEmpty()) return appendEmptyTextItem(t);
  Source source{text.view(), variables.empty() ? nullptr : &variables};
  const ComputedStyle& s = t.style();
  if (preservesWhiteSpaces(s)) {
    restoreTrailingCollapsibleSpaceIfRemoved();
    appendPreserveWhitespace(source, t);
  } else if (preservesBreaks(s)) {
    appendPreserveNewline(source, t);
  } else {
    // Combined upright text is a little formatting context of its own (Blink's LayoutTextCombine): its spaces at the
    // start and the end go, as measured.
    uint32_t start = 0, end = static_cast<uint32_t>(text.length());
    if (s.textCombineUpright() == style::ETextCombineUpright::All && !gfx::isHorizontal(s.writingMode())) {
      const StringView v = text.view();
      while (start < end && isCollapsibleSpace(v[start])) ++start;
      while (end > start && isCollapsibleSpace(v[end - 1])) --end;
      if (start == end) {
        mapSourceRange(source, 0, end, false);
        appendEmptyTextItem(t);
        data_.items.back().isEmptyTextCombine = true;  // the box stays, as measured
        data_.items.back().isBlockLevel = false;
        return;
      }
      if (start) mapSourceRange(source, 0, start, false);
    }
    appendCollapseWhitespace(source, start, end, t);
    if (end < text.length()) mapSourceRange(source, end, static_cast<uint32_t>(text.length()), false);
  }
}

void InlineItemsBuilder::enterBidi(LayoutObject* o, char16_t enter, char16_t exit) {
  appendOpaque(Type::BidiControl, enter, o);
  bidiContext_.push_back({o, enter, exit});
}

void InlineItemsBuilder::exitBidi(LayoutObject* o) {
  while (!bidiContext_.empty() && bidiContext_.back().object == o) {
    const char16_t exit = bidiContext_.back().exit;
    bidiContext_.pop_back();
    appendOpaque(Type::BidiControl, exit, o);
  }
}

// CSS Writing Modes 4 §2.2 "Bidi control codes injection table" for the block: embed and isolate are redundant there,
// direction is the paragraph level, override wraps the content.
void InlineItemsBuilder::enterBlock(const ComputedStyle& s) {
  switch (s.unicodeBidi()) {
    case style::EUnicodeBidi::BidiOverride:
    case style::EUnicodeBidi::IsolateOverride:
      enterBidi(nullptr, s.direction() == gfx::TextDirection::Rtl ? kRLO : kLRO, kPDF);
      break;
    case style::EUnicodeBidi::Plaintext: data_.hasUnicodeBidiPlainText = true; break;
    default: break;
  }
}

void InlineItemsBuilder::exitBlock() {
  exitBidi(nullptr);
  // CSS Text 3 §4.1.3 keeps a trailing segment break for phase II, which removes it; nothing is gained by adding it.
  removeTrailingCollapsibleSpaceIfExists();
}

void InlineItemsBuilder::enterInline(LayoutInline& o) {
  const ComputedStyle& s = o.style();
  const bool rtl = s.direction() == gfx::TextDirection::Rtl;
  switch (s.unicodeBidi()) {
    case style::EUnicodeBidi::Normal: break;
    case style::EUnicodeBidi::Embed: enterBidi(&o, rtl ? kRLE : kLRE, kPDF); break;
    case style::EUnicodeBidi::BidiOverride: enterBidi(&o, rtl ? kRLO : kLRO, kPDF); break;
    case style::EUnicodeBidi::Isolate: enterBidi(&o, rtl ? kRLI : kLRI, kPDI); break;
    case style::EUnicodeBidi::Plaintext: enterBidi(&o, kFSI, kPDI); break;
    case style::EUnicodeBidi::IsolateOverride:
      enterBidi(&o, kFSI, kPDI);
      enterBidi(&o, rtl ? kRLO : kLRO, kPDF);
      break;
  }
  InlineItem& open = appendOpaque(Type::OpenTag, &o);
  open.shouldCreateBoxFragment = true;
  open.isEmptyItem = isBoxEdgeEmpty(o, true);
  if (s.boxDecorationBreak() == style::EBoxDecorationBreak::Clone) data_.hasClonedDecorations = true;
}

void InlineItemsBuilder::exitInline(LayoutObject& o) {
  InlineItem& close = appendOpaque(Type::CloseTag, &o);
  close.isEmptyItem = isBoxEdgeEmpty(static_cast<const LayoutBoxModelObject&>(o), false);
  exitBidi(&o);
}

void InlineItemsBuilder::appendAtomicInline(LayoutObject& o) {
  restoreTrailingCollapsibleSpaceIfRemoved();
  text_.push_back(kObjectReplacement);
  mapping_.appendUnmapped(1);
  const uint32_t end = static_cast<uint32_t>(text_.size());
  addItem(Type::AtomicInline, end - 1, end, &o);
}

void InlineItemsBuilder::appendInitialLetterBox(LayoutObject& o) {
  appendOpaque(Type::InitialLetterBox, kNoBreakSpace, &o);
}

void InlineItemsBuilder::appendFloating(LayoutObject& o) {
  InlineItem& item = appendOpaque(Type::Floating, kObjectReplacement, &o);
  item.isEmptyItem = true;
  item.isBlockLevel = true;
  data_.hasFloats = true;
}

void InlineItemsBuilder::appendOutOfFlowPositioned(LayoutObject& o) {
  InlineItem& item = appendOpaque(Type::OutOfFlowPositioned, kObjectReplacement, &o);
  item.isEmptyItem = true;
  item.isBlockLevel = true;
}

void InlineItemsBuilder::appendListMarker(LayoutObject& o) {
  appendOpaque(Type::ListMarker, &o);
}

// A block in an inline: a forced break on both sides as far as white space goes.
void InlineItemsBuilder::appendBlockInInline(LayoutObject& o) {
  removeTrailingCollapsibleSpaceIfExists();
  InlineItem& item = appendOpaque(Type::BlockInInline, kObjectReplacement, &o);
  item.endCollapseType = InlineItem::Collapsible;
  data_.hasBlockInInline = true;
}

void InlineItemsBuilder::finish() {
  data_.textContent = String(StringView(text_));
  data_.offsetMapping = mapping_.finish(data_.textContent);
  data_.isEmptyInline = true;
  data_.isBlockLevel = true;
  for (InlineItem& item : data_.items) {
    if (item.type == Type::Text && !item.length()) item.isEmptyItem = !item.isEmptyTextCombine;
    if (item.type == Type::BidiControl) item.isEmptyItem = true;
    if (!item.isEmptyItem) data_.isEmptyInline = false;
    if (!item.isBlockLevel && !item.isEmptyItem) data_.isBlockLevel = false;
  }
}

}  // namespace web::layout
