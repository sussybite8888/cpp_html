// StyleInvalidator (docs/design/style.md §7): turns scheduled invalidation sets into setNeedsStyleRecalc before
// recalc. Declared by w0-style; owned by style-selectors-invalidation.
#pragma once

#include <vector>

#include "base/ref_counted.h"
#include "style/invalidation/invalidation_set.h"

namespace web::dom {
class Document;
class Element;
}

namespace web::style {

class StyleInvalidator {
 public:
  void schedule(dom::Element&, const InvalidationSet&);
  bool hasPendingInvalidations() const { return !pending_.empty(); }
  void invalidate(dom::Document&);  // runs every scheduled set, then clears them

 private:
  struct Pending {
    dom::Element* element;
    RefPtr<const InvalidationSet> set;
  };
  std::vector<Pending> pending_;
};

}  // namespace web::style
