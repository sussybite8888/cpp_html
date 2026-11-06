// CSS Pseudo 4 §2.4 ::first-letter over the box tree, following Blink's FirstLetterPseudoElement: the first text of the
// first formatted line splits into a first-letter box holding the letter (with its leading and trailing punctuation)
// and the remainder, a LayoutText that keeps the Text node and records its start offset (a LayoutTextFragment pair).
// A remainder can be empty: Blink's fragment can too, and an empty text generates nothing.
#include "dom/character_data.h"
#include "dom/document.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "style/rule_set.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

namespace web::layout {

namespace {

using unicode::GeneralCategory;

char32_t codePointAt(StringView s, size_t i) {
  const char16_t c = s[i];
  if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000)
    return 0x10000 + ((char32_t(c) - 0xD800) << 10) + (s[i + 1] - 0xDC00);
  return c;
}

// CSS Pseudo 4 §2.4: "punctuation (Ps, Pe, Pi, Pf, Po, and Pd in Blink) that precedes or follows the letter".
bool isPunctuationForFirstLetter(char32_t c) {
  switch (unicode::generalCategory(c)) {
    case GeneralCategory::Pd: case GeneralCategory::Ps: case GeneralCategory::Pe: case GeneralCategory::Pi:
    case GeneralCategory::Pf: case GeneralCategory::Po:
      return true;
    default:
      return false;
  }
}

// One text as Chrome reads it for ::first-letter, probed in tests/probes/layout-tree/behaviours-4.html. Leading spaces
// (a preserved line feed is not one), then punctuation; separator spaces are skipped between punctuation and what
// follows, in this text or a later one; a tab or line break there ends the search. Then one letter and the punctuation
// directly after it. `punctuationSeen`: an earlier text ended in punctuation.
struct TextScan {
  enum Kind : uint8_t { Spaces, Punctuation, Letter, Stop } kind;
  size_t length = 0;
};
TextScan scanText(StringView text, bool preserveBreaks, bool punctuationSeen) {
  const auto isSeparator = [](char16_t c) { return unicode::generalCategory(c) == GeneralCategory::Zs; };
  const auto isControlSpace = [](char16_t c) { return c == '\t' || c == '\n' || c == '\r' || c == '\f'; };
  size_t i = 0;
  const size_t n = text.size();
  bool punctuation = punctuationSeen;
  if (!punctuation) {
    while (i < n && (isSeparator(text[i]) || (isControlSpace(text[i]) && !(preserveBreaks && text[i] == '\n')))) ++i;
    if (i == n) return {TextScan::Spaces};
  }
  while (i < n) {
    if (isPunctuationForFirstLetter(codePointAt(text, i))) {
      i = unicode::nextGraphemeBoundary(text, i);
      punctuation = true;
    } else if (punctuation && isSeparator(text[i])) {
      ++i;
    } else {
      break;
    }
  }
  if (i == n) return {TextScan::Punctuation, n};
  if (isControlSpace(text[i])) return {TextScan::Stop};
  i = unicode::nextGraphemeBoundary(text, i);
  while (i < n && isPunctuationForFirstLetter(codePointAt(text, i))) i = unicode::nextGraphemeBoundary(text, i);
  return {TextScan::Letter, i};
}

// A text as the DOM has it: a split one is its first-letter box's text followed by its own.
String wholeText(const LayoutText& text) {
  const LayoutObject* letter = text.firstLetterPart();
  const LayoutObject* inner = letter ? letter->firstChild() : nullptr;
  if (!inner || !inner->isText()) return text.text();
  StringBuilder sb;
  sb.append(static_cast<const LayoutText*>(inner)->text().view());
  sb.append(text.text().view());
  return sb.toString();
}

bool preservesBreaks(const style::ComputedStyle& s) { return s.whiteSpaceCollapse() != style::EWhiteSpaceCollapse::Collapse; }

// §2.4: the first letter belongs to the first formatted line of a block container.
bool isFirstLetterContainer(const LayoutObject& o) {
  return o.isBox() && !o.isReplaced() && static_cast<const LayoutBox&>(o).isBlockContainer() && !o.isListMarker();
}

// Whether a sibling in front of a block leaves that block on the first line: floats, out-of-flow boxes, markers, and an
// anonymous block with nothing else in it (emptied by this update, so about to go).
bool staysOffFirstLine(const LayoutObject& o) {
  if (o.isFloating() || o.isOutOfFlowPositioned() || o.pseudoKey().id == dom::PseudoId::Marker) return true;
  if (!o.isAnonymousBox()) return false;
  for (const LayoutObject* c = o.firstChild(); c; c = c->nextSibling())
    if (!staysOffFirstLine(*c)) return false;
  return true;
}

// A block-in-inline wrapper an inline was just inserted into: normalization is about to take that inline out of it.
bool startsWithInline(const LayoutObject& wrapper) {
  for (const LayoutObject* c = wrapper.firstChild(); c; c = c->nextSibling())
    if (!staysOffFirstLine(*c)) return c->isInlineLevel();
  return false;
}

}  // namespace

// The element's ::first-letter style, from a stored style (hand-built) or its rules; null when no rule targets it.
std::shared_ptr<const style::ComputedStyle> LayoutTreeBuilder::firstLetterStyle(dom::Element& element) const {
  const dom::PseudoKey key(dom::PseudoId::FirstLetter);
  if (const auto& stored = element.pseudoElementStyle(key)) return stored;
  style::StyleEngine* engine = view_.styleEngine();
  const auto& s = element.computedStyle();
  if (!engine || !s) return nullptr;
  // Most documents have no ::first-letter rule at all; only their rule check runs per block.
  const auto pseudo = css::PseudoElement::FirstLetter;
  const style::RuleSet* doc = engine->authorRules(view_.document());
  const style::RuleSet* scope = engine->authorRules(element.treeScope());
  if ((!doc || !doc->pseudoElementRules(pseudo)) && (!scope || !scope->pseudoElementRules(pseudo)) &&
      !engine->userAgentRules().pseudoElementRules(pseudo))
    return nullptr;
  if (!engine->resolvePseudoStyle(element, key, *s)) return nullptr;
  return engine->ensureComputedStyle(element, key);  // inherits from ::first-line when one applies (§2.4)
}

// The text whose first letter is styled and the length of that letter, walking the box tree in order (Blink
// FirstLetterTextLayoutObject, with the block rule as Chrome behaves); null when there is none or an object ends the
// search first. An existing split counts as undone: the walk reads whole texts and steps over the first-letter box.
// Only the first in-flow block is looked into: no text in it means no letter, even with text in the next one. Children
// are not normalized yet when this runs, so an anonymous block may still be missing or about to go.
LayoutText* LayoutTreeBuilder::findFirstLetterText(LayoutObject& box, size_t& length) const {
  LayoutText* punctuationOnly = nullptr;
  size_t punctuationLength = 0;
  for (LayoutObject* o = box.firstChild(); o;) {
    bool enter = true;
    if (o->isText()) {
      auto* text = static_cast<LayoutText*>(o);
      if (!o->isPseudoElement()) {
        // <br> and <wbr> are text objects of an element.
        if (o->node() && o->node()->isElementNode()) return nullptr;
        if (text->style().webkitTextSecurity() != style::ETextSecurity::None) return nullptr;
        if (!text->contentItem()) {
          const String whole = wholeText(*text);
          const TextScan scan = scanText(whole.view(), preservesBreaks(text->style()), punctuationOnly);
          if (scan.kind == TextScan::Stop) return nullptr;
          if (scan.kind == TextScan::Letter) {
            length = punctuationOnly ? punctuationLength : scan.length;
            return punctuationOnly ? punctuationOnly : text;
          }
          if (scan.kind == TextScan::Punctuation && !punctuationOnly) {
            punctuationOnly = text;
            punctuationLength = scan.length;
          }
        }
      }
    } else if (o->isPseudoElement() && (o->pseudoKey().id == dom::PseudoId::FirstLetter || o->pseudoKey().id == dom::PseudoId::Marker)) {
      enter = false;
    } else if (o->isFloating() || o->isOutOfFlowPositioned()) {
      enter = false;
    } else if (o->isReplaced()) {
      return nullptr;
    } else if (o->isAnonymousBox() && staysOffFirstLine(*o)) {
      enter = false;
    } else if (o->isBox()) {
      if (o->isInlineLevel() || !isFirstLetterContainer(*o)) return nullptr;  // atomic inlines, tables, flex, grid
      if (o->parent()->isInline() && !(o->isAnonymousBox() && startsWithInline(*o)))
        return nullptr;  // a block inside an inline ends the line
      // In-flow content in front of a block is a line of its own, wrapped or (children not normalized yet) about to be.
      // An anonymous parent may be about to go, so what is in front of it counts as well.
      if (!o->isAnonymousBox()) {
        for (const LayoutObject* b = o; b != &box; b = b->parent()) {
          for (const LayoutObject* p = b->previousSibling(); p; p = p->previousSibling())
            if (!staysOffFirstLine(*p)) return nullptr;
          if (!b->parent()->isAnonymousBox()) break;
        }
      }
      // A block with its own ::first-letter rule supersedes the outer one (Blink: "a lower-level node").
      if (o->node() && o->node()->isElementNode() && !o->isPseudoElement() && firstLetterStyle(static_cast<dom::Element&>(*o->node())))
        return nullptr;
    }
    if (enter && o->firstChild()) {
      o = o->firstChild();
      continue;
    }
    for (;;) {
      // Leaving a block ends the search. An anonymous one may be gone at the end of this update: the check above stops
      // at the block that is the real reason for it.
      if (o->isBox() && !o->isAnonymousBox() && !o->isFloating() && !o->isOutOfFlowPositioned()) return nullptr;
      if (o->nextSibling()) {
        o = o->nextSibling();
        break;
      }
      o = o->parent();
      if (o == &box) return nullptr;
    }
  }
  return nullptr;
}

void LayoutTreeBuilder::undoFirstLetter(LayoutObject& letterBox) {
  auto* inner = letterBox.firstChild() && letterBox.firstChild()->isText()
                    ? static_cast<LayoutText*>(letterBox.firstChild()) : nullptr;
  if (inner) {
    if (auto* remainder = static_cast<LayoutText*>(inner->firstLetterPart())) {
      StringBuilder sb;
      sb.append(inner->text().view());
      sb.append(remainder->text().view());
      remainder->setFirstLetterPart(nullptr);
      remainder->setTextStartOffset(remainder->textStartOffset() - static_cast<uint32_t>(inner->text().length()));
      remainder->setText(sb.toString(), true);
    }
  }
  if (LayoutObject* parent = letterBox.parent()) {
    markChildListChanged(*parent);
    parent->removeChild(letterBox);
  }
}

void LayoutTreeBuilder::updateFirstLetter(dom::Element& element, LayoutObject& box) {
  const dom::PseudoKey key(dom::PseudoId::FirstLetter);
  LayoutObject* existing = element.pseudoElementLayoutObject(key);
  std::shared_ptr<const style::ComputedStyle> s = isFirstLetterContainer(box) ? firstLetterStyle(element) : nullptr;
  if (!s || s->isDisplayNone()) {
    if (existing) undoFirstLetter(*existing);
    return;
  }
  size_t length = 0;
  LayoutText* text = findFirstLetterText(box, length);
  if (existing) {
    const LayoutObject* inner = existing->firstChild();
    const auto* letterText = inner && inner->isText() ? static_cast<const LayoutText*>(inner) : nullptr;
    if (text && letterText && letterText->firstLetterPart() == text && letterText->text().length() == length) {
      if (&existing->style() == s.get()) return;
      const style::StyleDifference diff = existing->style().diff(*s);
      if (!diff.reattach) {
        existing->setStyle(s, diff);
        if (LayoutObject* letterChild = existing->firstChild()) letterChild->setStyle(s, diff);
        return;
      }
    }
    undoFirstLetter(*existing);
  }
  if (!text) return;
  const String full = text->text();
  LayoutObject* parent = text->parent();
  // A floated (or out-of-flow, which Blink treats alike) first letter is a block; otherwise an inline box.
  std::unique_ptr<LayoutObject> owned;
  if (s->display() == style::EDisplay::Inline) owned = std::make_unique<LayoutInline>(&element, s, key);
  else owned = std::make_unique<LayoutBox>(&element, s, key);
  auto inner = std::make_unique<LayoutText>(text->node(), s, full.substring(0, length), key);
  inner->setFirstLetterPart(text);
  text->setFirstLetterPart(owned.get());
  text->setTextStartOffset(text->textStartOffset() + static_cast<uint32_t>(length));
  text->setText(full.substring(length), true);
  owned->insertChild(std::move(inner), nullptr);
  parent->insertChild(std::move(owned), text);
  markChildListChanged(*parent);
}

}  // namespace web::layout
