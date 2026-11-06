// StyleInvalidator (docs/design/style.md §7): turns scheduled invalidation sets into setNeedsStyleRecalc before recalc,
// in one tree walk however many sets are pending (Blink's StyleInvalidator). Declared by w0-style; owned by
// style-selectors-invalidation.
#pragma once

#include <unordered_map>
#include <vector>

#include "base/ref_counted.h"
#include "style/invalidation/invalidation_set.h"

namespace web::dom {
class ContainerNode;
class Document;
class Element;
class Node;
}

namespace web::style {

class StyleEngine;

class StyleInvalidator {
 public:
  StyleInvalidator();
  ~StyleInvalidator();
  // Applies `set` around the element: what it says about the element takes effect now, the rest at invalidate().
  // `includeSelf` false: the caller knows the element's own style did not read the feature.
  void schedule(dom::Element&, const InvalidationSet&, bool includeSelf = true);
  // After a structural change: `set` (a Siblings set) filters the children of `parent` from `first` to `last` (null:
  // that end of the list), at most `distance` of them (0: all). Scheduling one set twice under a parent widens it to
  // all the children, so a burst of mutations stays linear.
  void scheduleChildren(dom::ContainerNode& parent, const InvalidationSet& set, dom::Element* first, dom::Element* last, unsigned distance = 0);
  // A subtree moved: what is pending inside it must be reachable from its new ancestors.
  void nodeInserted(dom::Element&);
  bool hasPendingInvalidations() const { return !pending_.empty(); }
  void invalidate(dom::Document&);  // runs every scheduled set, then clears them
  void clear();

 private:
  struct Range {
    RefPtr<const InvalidationSet> set;
    RefPtr<dom::Element> first, last;
    unsigned distance = 0;
    bool whole = false;
  };
  struct Pending {
    RefPtr<dom::Node> node;  // keeps the key alive until the walk
    std::vector<RefPtr<const InvalidationSet>> descendants, siblings;
    std::vector<Range> ranges;
  };
  Pending& pendingFor(dom::Node&);
  std::unordered_map<const dom::Node*, Pending> pending_;
};

// Installs the RuleFeatureSet-based SelectorInvalidationHandler (style_engine.h). Idempotent.
void installStyleInvalidation();

}  // namespace web::style
