// Selector matching (docs/design/style.md §6, §7.1): every selector of css.md §4 right to left over the DOM tree with
// the rules of CSS Scoping 1, per-pass caches and the flags invalidation relies on. Declared by w0-style; owned by
// style-selectors-invalidation.
#pragma once

#include <cstdint>
#include <memory>
#include <utility>

#include "css/selectors/selector.h"
#include "dom/element.h"

namespace web::dom {
class TreeScope;
}

namespace web::style {

// The bits of dom::Element::styleAffectedFlags() (style owns their meaning; present without a computed style).
enum ElementAffectedFlag : uint32_t {
  // style.md §7.1, the anchors of :has() and the elements its argument traversal visited.
  kAffectedBySubjectHas = 1u << 0,      // anchor of a :has() in subject position (.a:has(.b))
  kAffectedByNonSubjectHas = 1u << 1,   // anchor of a :has() elsewhere (.a:has(.b) .c)
  kAncestorsOrAncestorSiblingsAffectedByHas = 1u << 2,  // an ancestor (or its previous sibling) may be an anchor
  kSiblingsAffectedByHas = 1u << 3,     // a previous sibling may be an anchor
  kAffectedByPseudoInHas = 1u << 4,     // visited by, or anchor of, a :has() whose argument reads element state
  kAffectedByLogicalCombinationsInHas = 1u << 5,  // anchor of a :has() that can look above it (:has(:is(.x .y)))
  kAffectedByMultipleHas = 1u << 6,     // anchor of more than one :has() argument
  // Structural dependencies of the children, written on their parent while they match (Blink's restyle flags). A
  // child of a shadow root writes them on the host. Sticky: they only ever make invalidation wider.
  kChildrenAffectedByFirstChild = 1u << 7,
  kChildrenAffectedByLastChild = 1u << 8,
  kChildrenAffectedByForwardPositional = 1u << 9,   // :nth-child, :nth-of-type, :first-of-type, :only-of-type
  kChildrenAffectedByBackwardPositional = 1u << 10,  // :nth-last-child, :nth-last-of-type, :last-of-type
  kChildrenAffectedByDirectAdjacent = 1u << 11,     // + between two children
  kChildrenAffectedByIndirectAdjacent = 1u << 12,   // ~ between two children
  kAffectedByEmpty = 1u << 13,                      // :empty was asked of this element
  // StyleInvalidator's walk.
  kHasPendingInvalidation = 1u << 14,
  kChildHasPendingInvalidation = 1u << 15,
  // A subject compound asked this element about a user action (pseudo-element rules too, which ElementStyleFlags does
  // not see): only then does the state change restyle the element itself (Blink's AffectedByHover and friends).
  kSelfAffectedByHover = 1u << 16,
  kSelfAffectedByActive = 1u << 17,
  kSelfAffectedByFocus = 1u << 18,
  kSelfAffectedByFocusVisible = 1u << 19,
  kSelfAffectedByFocusWithin = 1u << 20,
};

// The per-pass caches (§6, §7.1): sibling indexes for :nth-*, :has() results, :is() memos and the ancestor filter. One
// instance lives for one query call; style matching keeps one for the whole recalc pass (SelectorChecker::beginPass).
struct SelectorCaches {
  SelectorCaches();
  ~SelectorCaches();
  SelectorCaches(const SelectorCaches&) = delete;
  SelectorCaches& operator=(const SelectorCaches&) = delete;
  void clear();
  struct Data;
  std::unique_ptr<Data> data;  // created on first use: most matches need none of it
};

// Written while matching for style (never for queries) and stored in the internal field group. Describes the element
// being styled; what its siblings and ancestors depend on is in ElementAffectedFlag.
struct ElementStyleFlags {
  bool affectedByHover = false, affectedByActive = false, affectedByFocus = false, affectedByFocusWithin = false,
       affectedByFocusVisible = false, affectedByDrag = false, affectedByHas = false;
  bool childrenAffectedByFirstChild = false, childrenAffectedByLastChild = false, childrenAffectedByNth = false,
       affectedByEmpty = false, childrenAffectedByDirectAdjacent = false, childrenAffectedByIndirectAdjacent = false;
};

struct MatchContext {
  const dom::Element* scope = nullptr;         // :scope (querySelector root, @scope root)
  const dom::Element* scopeLimit = nullptr;    // ancestor walks stop at this element
  const dom::TreeScope* sheetScope = nullptr;  // scope of the matched sheet (shadow DOM rules)
  css::PseudoElement pseudoElement{};
  bool forPseudoElement = false;
  bool forQuery = false;                       // querySelector/matches/closest: no flags, no visited
  SelectorCaches* caches = nullptr;            // queries; style matching uses the pass caches
  ElementStyleFlags* flags = nullptr;
};

class SelectorChecker {
 public:
  static bool match(const css::ComplexSelectorView&, const dom::Element&, MatchContext&);
  static bool matchList(const css::SelectorList&, const dom::Element&, MatchContext&);
  // Ends the current pass: the next style match starts with empty caches. The invalidation handler calls this before
  // each recalc and on every notification that can change a match; the document's tree version catches the rest.
  static void beginPass();
};

// HTML §6.6.3 / Selectors 4 §9.4 :focus-visible. browser::FocusController::shouldMatchFocusVisible decides through
// this hook (style does not depend on browser); without one a focused element matches, which is what Chrome does
// when no pointer interaction preceded the focus.
// The ancestor filter of the current style matching pass of `document` (the one SelectorChecker consults), for the
// resolver's fast rejection of rules before matching (style.md §6). Valid until the pass ends.
class SelectorFilter;
SelectorFilter& selectorFilterForPass(const dom::Document&);

using FocusVisiblePredicate = bool (*)(const dom::Element&);
void setFocusVisiblePredicate(FocusVisiblePredicate);

}  // namespace web::style
