// Selector matching (docs/design/style.md §6). Declared by w0-style with a naive right-to-left matcher; owned by
// style-selectors-invalidation (full Selectors 4/5, CSS Scoping, :has() caching and flags).
#pragma once

#include <cstdint>
#include <unordered_map>
#include <utility>

#include "css/selectors/selector.h"
#include "dom/element.h"

namespace web::dom {
class TreeScope;
}

namespace web::style {

// nth-index cache per parent and :has() result cache keyed by (element, argument); lives for one recalc pass or one
// query call.
struct SelectorCaches {
  std::unordered_map<const dom::Element*, int> nthIndex;
  std::unordered_map<const void*, bool> hasResults;  // key: hash of (element, argument list)
  void clear() {
    nthIndex.clear();
    hasResults.clear();
  }
};

// Written while matching for style (never for queries) and stored in the internal field group.
struct ElementStyleFlags {
  bool affectedByHover = false, affectedByActive = false, affectedByFocus = false, affectedByFocusWithin = false,
       affectedByFocusVisible = false, affectedByDrag = false, affectedByHas = false;
  bool childrenAffectedByFirstChild = false, childrenAffectedByLastChild = false, childrenAffectedByNth = false,
       affectedByEmpty = false, childrenAffectedByDirectAdjacent = false, childrenAffectedByIndirectAdjacent = false;
};

struct MatchContext {
  const dom::Element* scope = nullptr;         // :scope (querySelector root, @scope root)
  const dom::Element* scopeLimit = nullptr;
  const dom::TreeScope* sheetScope = nullptr;  // scope of the matched sheet (shadow DOM rules)
  css::PseudoElement pseudoElement{};
  bool forPseudoElement = false;
  bool forQuery = false;                       // querySelector/matches/closest: no flags, no visited
  SelectorCaches* caches = nullptr;
  ElementStyleFlags* flags = nullptr;
};

class SelectorChecker {
 public:
  static bool match(const css::ComplexSelectorView&, const dom::Element&, MatchContext&);
  static bool matchList(const css::SelectorList&, const dom::Element&, MatchContext&);
};

}  // namespace web::style
