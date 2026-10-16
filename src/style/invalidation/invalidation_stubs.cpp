// Wave-0 stubs for invalidation/ (docs/design/style.md §7): no features are extracted and every scheduled set
// restyles its element's subtree (the conservative superset of any set). Owned by style-selectors-invalidation.
#include "dom/document.h"
#include "style/invalidation/rule_features.h"
#include "style/invalidation/style_invalidator.h"

namespace web::style {

bool InvalidationSet::invalidatesElement(const dom::Element&) const { return true; }

void RuleFeatureSet::addSelector(const css::ComplexSelectorView&) {}

static const InvalidationSet* lookup(const std::unordered_map<AtomicString, RefPtr<InvalidationSet>>& map,
                                     const AtomicString& key) {
  auto it = map.find(key);
  return it == map.end() ? nullptr : it->second.get();
}
const InvalidationSet* RuleFeatureSet::idInvalidation(const AtomicString& v) const { return lookup(ids_, v); }
const InvalidationSet* RuleFeatureSet::classInvalidation(const AtomicString& v) const { return lookup(classes_, v); }
const InvalidationSet* RuleFeatureSet::attributeInvalidation(const AtomicString& v) const {
  return lookup(attributes_, v);
}
const InvalidationSet* RuleFeatureSet::pseudoInvalidation(dom::PseudoState s) const {
  auto it = pseudos_.find(static_cast<uint16_t>(s));
  return it == pseudos_.end() ? nullptr : it->second.get();
}

void RuleFeatureSet::clear() { *this = RuleFeatureSet(); }

void StyleInvalidator::schedule(dom::Element& element, const InvalidationSet& set) {
  pending_.push_back({&element, RefPtr<const InvalidationSet>(&set)});
}

void StyleInvalidator::invalidate(dom::Document&) {
  for (auto& p : pending_) p.element->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
  pending_.clear();
}

}  // namespace web::style
