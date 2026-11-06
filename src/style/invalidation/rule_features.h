// RuleFeatureSet (docs/design/style.md §7, §7.1): invalidation sets per id, class, attribute and pseudo-class, the sets
// for structural changes, plus the :has() features. Declared by w0-style; owned by style-selectors-invalidation.
//
// Classes and ids are keyed by their ASCII-lowercase form in every document: a quirks document compares them ignoring
// ASCII case (Selectors 4 §6.6), and in any other document spellings that differ in case share a set, which can only
// over-invalidate. The lookups lowercase their argument.
#pragma once

#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/atomic_string.h"
#include "css/selectors/pseudo.h"
#include "dom/element.h"
#include "style/invalidation/invalidation_set.h"

namespace web::css {
struct ComplexSelectorView;
class SelectorList;
}

namespace web::style {

// The invalidation key of a pseudo-class: a dom::PseudoState value, kTargetWithinKey, or -1 when no state can change
// it from outside the tree structure (:root, :first-child, ...).
constexpr int kTargetWithinKey = static_cast<int>(dom::PseudoState::Count);
int invalidationKeyFor(css::PseudoClass);

// Ids, classes, attribute names, tag names and pseudo-classes appearing inside :has() arguments (§7.1).
struct HasInvalidationFeatures {
  FeatureNames ids, classes, attributes, tags;
  std::vector<dom::PseudoState> pseudoStates;
  bool empty() const { return ids.empty() && classes.empty() && attributes.empty() && tags.empty() && pseudoStates.empty(); }
  void merge(const HasInvalidationFeatures&);
  bool hasId(const AtomicString& v) const { return ids.contains(v); }
  bool hasClass(const AtomicString& v) const { return classes.contains(v); }
  bool hasAttribute(const AtomicString& lowerName) const { return attributes.contains(lowerName); }
  bool hasTag(const AtomicString& lowerName) const { return tags.contains(lowerName); }
  bool hasPseudoState(dom::PseudoState) const;
  // True when `element` carries any listed id, class, attribute name or tag.
  bool touches(const dom::Element&) const;
};

class RuleFeatureSet {
 public:
  RuleFeatureSet();
  void addSelector(const css::ComplexSelectorView&);  // called by RuleSet for each indexed selector
  // <scope-start> and <scope-end> of an @scope (CSS Cascade 6 §2.1): a feature there moves roots and limits, so it
  // restyles the whole subtree below the element.
  void addScopeSelectors(const css::SelectorList&);
  const InvalidationSet* idInvalidation(const AtomicString&) const;
  const InvalidationSet* classInvalidation(const AtomicString&) const;
  const InvalidationSet* attributeInvalidation(const AtomicString&) const;
  const InvalidationSet* pseudoInvalidation(dom::PseudoState) const;
  const InvalidationSet* pseudoInvalidationForKey(int key) const;
  // :target-within, kept apart from :target (dom reports one state, for the target itself).
  const InvalidationSet* targetWithinInvalidation() const { return pseudoInvalidationForKey(kTargetWithinKey); }
  // What an anchor of a :has() outside the subject position still has to invalidate (§7.1).
  const InvalidationSet* hasInvalidation() const { return hasSet_.get(); }
  // Sibling relations whose left compound has no id, class or attribute: any sibling can be that compound.
  const InvalidationSet* universalSiblingInvalidation() const { return universalSiblings_.get(); }
  // The union of every sibling set, for structural changes among too many siblings to look at.
  const InvalidationSet* allSiblingsInvalidation() const { return allSiblings_.get(); }
  // A Siblings set: the children a structural change can restyle (:nth-*, :first-child, :empty, ...), by features.
  const InvalidationSet* structuralInvalidation() const { return structural_.get(); }
  unsigned maxDirectAdjacent() const { return maxDirectAdjacent_; }  // the longest run of + in a sibling relation

  const HasInvalidationFeatures& hasFeatures() const { return has_; }
  // Features in compounds of a :has() argument that can match above the anchor (:has(:is(.x .y)): .x).
  const HasInvalidationFeatures& hasOutsideFeatures() const { return hasOutside_; }
  // Such a compound can stand left of the anchor or of an ancestor of it (:has(:is(.x + * .y)), :has(+ .y:is(.x ~ *))).
  bool hasOutsideSiblingRelations() const { return hasOutsideSiblings_; }
  // A :has() argument matches any element (:has(*), :has(> :not(.x)), :has(:first-child)): every insertion counts.
  bool hasMatchesAnyElement() const { return hasAnyElement_; }
  // A :has() argument depends on sibling positions or child lists, whatever the changed element is.
  bool hasDependsOnStructure() const { return hasStructure_; }
  // Some selector nests beyond what is read, or the sheet cost more to read than it is worth (rule_features.cpp): any
  // change restyles the document.
  bool invalidatesEverything() const { return everything_; }
  bool usesDir() const { return usesDir_; }
  bool usesFirstLineRules() const { return firstLine_; }
  void merge(const RuleFeatureSet&);
  void clear();
  // Grows with every selector added anywhere, so merged copies can tell they are out of date.
  static uint64_t epoch();

 private:
  friend class FeatureExtractor;
  std::unordered_map<AtomicString, RefPtr<InvalidationSet>> ids_, classes_, attributes_;
  std::unordered_map<int, RefPtr<InvalidationSet>> pseudos_;
  RefPtr<InvalidationSet> hasSet_, universalSiblings_, allSiblings_, structural_;
  HasInvalidationFeatures has_, hasOutside_;
  unsigned maxDirectAdjacent_ = 0;
  bool hasAnyElement_ = false, hasStructure_ = false, hasOutsideSiblings_ = false, usesDir_ = false, firstLine_ = false, everything_ = false;
  int64_t readCredit_;  // what reading further selectors may still cost
};

}  // namespace web::style
