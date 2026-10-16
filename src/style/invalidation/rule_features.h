// RuleFeatureSet (docs/design/style.md §7, §7.1): invalidation sets per id, class, attribute and pseudo-class, plus
// the :has() features. Declared by w0-style; owned by style-selectors-invalidation. The wave-0 stub engine
// invalidates whole subtrees and leaves this set empty.
#pragma once

#include <unordered_map>
#include <vector>

#include "base/atomic_string.h"
#include "dom/element.h"
#include "style/invalidation/invalidation_set.h"

namespace web::css {
struct ComplexSelectorView;
}

namespace web::style {

// Ids, classes, attribute names, tag names and pseudo-classes appearing inside :has() arguments (§7.1).
struct HasInvalidationFeatures {
  std::vector<AtomicString> ids, classes, attributes, tags;
  std::vector<dom::PseudoState> pseudoStates;
  bool empty() const { return ids.empty() && classes.empty() && attributes.empty() && tags.empty() && pseudoStates.empty(); }
};

class RuleFeatureSet {
 public:
  void addSelector(const css::ComplexSelectorView&);  // called by RuleSet for each indexed selector
  const InvalidationSet* idInvalidation(const AtomicString&) const;
  const InvalidationSet* classInvalidation(const AtomicString&) const;
  const InvalidationSet* attributeInvalidation(const AtomicString&) const;
  const InvalidationSet* pseudoInvalidation(dom::PseudoState) const;
  const HasInvalidationFeatures& hasFeatures() const { return has_; }
  bool usesFirstLineRules() const { return firstLine_; }
  void clear();

 private:
  std::unordered_map<AtomicString, RefPtr<InvalidationSet>> ids_, classes_, attributes_;
  std::unordered_map<uint16_t, RefPtr<InvalidationSet>> pseudos_;
  HasInvalidationFeatures has_;
  bool firstLine_ = false;
};

}  // namespace web::style
