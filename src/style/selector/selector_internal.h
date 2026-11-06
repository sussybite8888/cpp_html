// What selector_checker.cpp and has_cache.cpp share (not a public header): the pass caches and the matcher.
#pragma once

#include <unordered_map>
#include <vector>

#include "style/selector/selector_checker.h"
#include "gfx/writing_mode.h"
#include "style/selector/selector_filter.h"

namespace web::dom {
class ContainerNode;
class Document;
class Node;
}  // namespace web::dom

namespace web::style {

struct SelectorCaches::Data {
  // :nth-*(): the 1-based index of every counted child of one parent, built once a sibling walk gets long.
  struct NthKey {
    const dom::ContainerNode* parent;
    const void* first;   // null, the :nth-child(of S) list or the local name (:nth-of-type)
    const void* second;  // the namespace (:nth-of-type) or the :scope element (of S)
    bool operator==(const NthKey&) const = default;
  };
  struct NthEntry {
    std::unordered_map<const dom::Element*, uint32_t> forward;
    uint32_t count = 0;
  };
  // :is()/:where()/:not() results of lists that nest or have combinators: a nested rule's expansion shares its parent
  // list, so without them matching is exponential in the nesting depth.
  struct MemoKey {
    const void* list;
    const dom::Element* element;
    const dom::Element* scope;
    const dom::TreeScope* sheetScope;
    uint8_t bits;
    bool operator==(const MemoKey&) const = default;
  };
  // One complex selector of a :has() argument (style.md §7.1).
  struct HasArgument {
    bool analysed = false;
    bool simple = false;          // one compound: results of inner anchors follow from one walk
    bool leadingSibling = false;  // starts with + or ~
    bool subtree = false;         // the subject can be below the elements the first step reaches
    uint32_t adjacentLimit = 0;   // leading + steps (0: unbounded, a ~ is among them)
    uint32_t depthLimit = 0;      // child steps while only > is used (0: unbounded)
    bool readsState = false;      // kAffectedByPseudoInHas
    bool logical = false;         // kAffectedByLogicalCombinationsInHas
    std::unordered_map<const dom::Element*, bool> results;
    std::unordered_map<const dom::Element*, bool> anyBelow;  // the subject's compound exists below this element
  };
  template <class K>
  struct PointersHash {
    size_t operator()(const K& k) const;
  };
  std::unordered_map<NthKey, NthEntry, PointersHash<NthKey>> nth;
  std::unordered_map<MemoKey, bool, PointersHash<MemoKey>> memo;
  std::unordered_map<MemoKey, HasArgument, PointersHash<MemoKey>> has;  // key: the argument's rightmost, no element
  std::unordered_map<const dom::Element*, const void*> hasAnchors;  // the argument list last evaluated per anchor
  size_t hasBelowEntries = 0;  // total HasArgument::anyBelow entries, bounded for hostile pages
  // :dir() and :lang(): both inherit, so a deep tree would otherwise walk its ancestors once per element.
  std::unordered_map<const dom::Element*, gfx::TextDirection> directions;
  std::unordered_map<const dom::Element*, AtomicString> languages;
  std::unordered_map<const css::SelectorList*, bool> hostOrHasLists;  // whether the list holds :host* or :has()
  SelectorFilter filter;
};

template <>
inline size_t SelectorCaches::Data::PointersHash<SelectorCaches::Data::NthKey>::operator()(const NthKey& k) const {
  const std::hash<const void*> h;
  return (h(k.parent) * 31 + h(k.first)) * 31 + h(k.second);
}
template <>
inline size_t SelectorCaches::Data::PointersHash<SelectorCaches::Data::MemoKey>::operator()(const MemoKey& k) const {
  const std::hash<const void*> h;
  return (((h(k.list) * 31 + h(k.element)) * 31 + h(k.scope)) * 31 + h(k.sheetScope)) * 4 + k.bits;
}

namespace selector_internal {

// Where one simple selector is being matched.
struct Frame {
  bool inSubject = false;     // the compound is the subject of the outermost complex selector (through :is(), ...)
  bool top = false;           // the outermost complex selector itself
  bool hostAsNormal = false;  // inside :host() / :host-context(): the host is not featureless (CSS Scoping 1 §3.2.1)
  const dom::Element* anchor = nullptr;  // matching a relative selector: the :has() anchor
  const dom::Element* stopAt = nullptr;  // matching a relative selector: tree walks end below this element
  const dom::Node* anchorChildren = nullptr;  // the anchor, or its shadow root for `:host:has()`: whose children `>` means
};

class Matcher {
 public:
  Matcher(MatchContext&, const dom::Element& element);
  bool matchSelector(const css::ComplexSelectorView&, const dom::Element&);
  // has_cache.cpp: Selectors 4 §4.5.
  bool matchHas(const css::SimpleSelector&, const dom::Element& anchor, const Frame&, bool compoundHasHost);
  bool matchComplex(const css::SimpleSelector*, uint32_t length, const dom::Element&, const Frame&);
  bool matchCompound(const css::SimpleSelector*, uint32_t length, const dom::Element&, const Frame&);

 private:
  bool matchSimple(const css::SimpleSelector&, const dom::Element&, const Frame&, const css::SimpleSelector* compound,
                   uint32_t compoundLength);
  bool matchPseudoClass(const css::SimpleSelector&, const dom::Element&, const Frame&,
                        const css::SimpleSelector* compound, uint32_t compoundLength);
  bool matchPseudoElement(const css::SimpleSelector&, const dom::Element&, const Frame&);
  bool matchArgument(const css::SelectorList&, const dom::Element&, const Frame&);
  bool matchPart(const css::SimpleSelector&, const dom::Element&);
  bool hoverOrActiveQuirk(const css::SimpleSelector* compound, uint32_t length, const dom::Element&, const Frame&) const;
  const dom::Element* parentForWalk(const dom::Element&, const Frame&) const;
  const dom::Element* crossShadowPseudo(const css::SimpleSelector&, const dom::Element&) const;
  int nthIndex(const css::SimpleSelector&, const dom::Element&, bool fromEnd, bool ofType);
  bool nthIndexIsOne(const css::SimpleSelector&, const dom::Element&, bool fromEnd);
  gfx::TextDirection inheritedDirection(const dom::Element&);
  const AtomicString& inheritedLanguage(const dom::Element&);
  bool allowedOnSheetHost(const css::SimpleSelector&);
  void noteParent(const dom::Element&, uint32_t flag);
  void note(const dom::Element&, uint32_t flag);
  SelectorCaches::Data& data();

  // has_cache.cpp
  bool hasArgumentMatches(const css::ComplexSelectorView&, SelectorCaches::Data::HasArgument&, const dom::Element& anchor,
                          const dom::Node& children);
  bool anySubjectBelow(const css::ComplexSelectorView&, SelectorCaches::Data::HasArgument&, const dom::Element& anchor,
                       const dom::Node& children, uint32_t flags);
  bool anySubjectFollowing(const css::ComplexSelectorView&, SelectorCaches::Data::HasArgument&,
                           const dom::Element& anchor, uint32_t flags);
  bool walkGeneral(const css::ComplexSelectorView&, const SelectorCaches::Data::HasArgument&, const dom::Element& anchor,
                   const dom::Node& children, uint32_t flags);
  bool walkSubtree(const css::ComplexSelectorView&, const dom::Node& root, uint32_t depthLimit, uint32_t flags, const Frame&);

  MatchContext& ctx_;
  SelectorCaches local_;              // a query without caches of its own
  SelectorCaches* caches_;
  const dom::Element* sheetHost_ = nullptr;
  bool quirks_ = false, htmlDocument_ = false;
  bool recording_ = false;            // matching for style: write the flags
  bool filterEnabled_ = false;        // the ancestor filter pays off over many elements, not for one matches() call
};

// Selectors 4 §4.5 and style.md §7.1: fills one argument's analysis.
void analyseHasArgument(const css::ComplexSelectorView&, SelectorCaches::Data::HasArgument&);

}  // namespace selector_internal

}  // namespace web::style
