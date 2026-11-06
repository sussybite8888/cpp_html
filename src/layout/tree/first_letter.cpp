// CSS Pseudo 4 §2.4 ::first-letter over the box tree, following Blink's FirstLetterPseudoElement: the first text of the
// first formatted line splits into a first-letter box holding the letter (with its leading and trailing punctuation)
// and the remainder, a LayoutText that keeps the Text node and records its start offset (a LayoutTextFragment pair).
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

bool isSpaceForFirstLetter(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == 0xA0; }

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

// Blink FirstLetterPseudoElement::FirstLetterLength; 0 when the text holds no letter before a space or its end.
size_t firstLetterLength(StringView text) {
  size_t i = 0;
  const size_t n = text.size();
  while (i < n && isSpaceForFirstLetter(text[i])) ++i;
  while (i < n && isPunctuationForFirstLetter(codePointAt(text, i))) i = unicode::nextGraphemeBoundary(text, i);
  if (i >= n || isSpaceForFirstLetter(text[i]) || text[i] == '\r' || text[i] == '\f') return 0;
  i = unicode::nextGraphemeBoundary(text, i);
  while (i < n && isPunctuationForFirstLetter(codePointAt(text, i))) i = unicode::nextGraphemeBoundary(text, i);
  return i;
}

// §2.4: the first letter belongs to the first formatted line of a block container.
bool isFirstLetterContainer(const LayoutObject& o) {
  return o.isBox() && !o.isReplaced() && static_cast<const LayoutBox&>(o).isBlockContainer() && !o.isListMarker();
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

// The text whose first letter is styled, walking the box tree in order (Blink FirstLetterTextLayoutObject); null when
// there is none or it is reached first by an object that ends the search. `existing`, the current first-letter box:
// reaching it first means the split is still right.
LayoutText* LayoutTreeBuilder::findFirstLetterText(LayoutObject& box, const LayoutObject* existing, bool& reachedExisting) const {
  for (LayoutObject* o = box.firstChild(); o;) {
    bool skipChildren = false;
    if (o == existing) {
      reachedExisting = true;
      return nullptr;
    }
    if (o->isText()) {
      auto* text = static_cast<LayoutText*>(o);
      if (o->isPseudoElement()) {
        skipChildren = true;
      } else if (o->isLineBreak() || text->style().webkitTextSecurity() != style::ETextSecurity::None) {
        return nullptr;
      } else if (!text->contentItem() && firstLetterLength(text->text().view())) {
        return text;
      }
    } else if (o->isPseudoElement() && (o->pseudoKey().id == dom::PseudoId::FirstLetter || o->pseudoKey().id == dom::PseudoId::Marker)) {
      skipChildren = true;
    } else if (o->isFloating() || o->isOutOfFlowPositioned()) {
      skipChildren = true;
    } else if (o->isReplaced()) {
      return nullptr;
    } else if (o->isBox()) {
      if (o->isInlineLevel() || !isFirstLetterContainer(*o)) return nullptr;  // atomic inlines, tables, flex, grid
      // A block with its own ::first-letter rule supersedes the outer one (Blink: "a lower-level node").
      if (o->node() && o->node()->isElementNode() && !o->isPseudoElement() && firstLetterStyle(static_cast<dom::Element&>(*o->node())))
        return nullptr;
    }
    LayoutObject* next = skipChildren ? nullptr : o->firstChild();
    o = next ? next : o->nextInPreOrderAfterChildren(&box);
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
  bool stillRight = false;
  LayoutText* text = findFirstLetterText(box, existing, stillRight);
  if (stillRight) {
    if (&existing->style() != s.get()) {
      const style::StyleDifference diff = existing->style().diff(*s);
      if (diff.reattach) {
        undoFirstLetter(*existing);
        text = findFirstLetterText(box, nullptr, stillRight);
      } else {
        existing->setStyle(s, diff);
        if (LayoutObject* inner = existing->firstChild()) inner->setStyle(s, diff);
        return;
      }
    } else {
      return;
    }
  } else if (existing) {
    undoFirstLetter(*existing);
    text = findFirstLetterText(box, nullptr, stillRight);
  }
  if (!text) return;
  const String full = text->text();
  const size_t length = firstLetterLength(full.view());
  if (!length) return;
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
