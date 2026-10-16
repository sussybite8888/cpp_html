// InvalidationSet (docs/design/style.md §7): which elements a feature change may restyle. Declared by w0-style;
// owned by style-selectors-invalidation.
#pragma once

#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"

namespace web::dom {
class Element;
}

namespace web::style {

class InvalidationSet final : public RefCounted<InvalidationSet> {
 public:
  enum class Type : uint8_t { Descendants, Siblings };
  static RefPtr<InvalidationSet> create(Type type) { return makeRef<InvalidationSet>(type); }
  explicit InvalidationSet(Type type) : type_(type) {}
  Type type() const { return type_; }
  bool invalidatesSelf() const { return self_; }
  bool wholeSubtreeInvalid() const { return wholeSubtree_; }
  unsigned siblingDistance() const { return siblingDistance_; }  // Siblings: max distance (0 = unbounded)
  void setInvalidatesSelf() { self_ = true; }
  void setWholeSubtreeInvalid() { wholeSubtree_ = true; }
  void setSiblingDistance(unsigned d) { siblingDistance_ = d; }
  void addId(const AtomicString& v) { ids_.push_back(v); }
  void addClass(const AtomicString& v) { classes_.push_back(v); }
  void addTagName(const AtomicString& v) { tags_.push_back(v); }
  void addAttribute(const AtomicString& v) { attributes_.push_back(v); }
  // Whether `element` (a descendant or sibling of the changed element) carries one of the recorded features.
  bool invalidatesElement(const dom::Element&) const;

 private:
  Type type_;
  bool self_ = false, wholeSubtree_ = false;
  unsigned siblingDistance_ = 0;
  std::vector<AtomicString> ids_, classes_, tags_, attributes_;
};

}  // namespace web::style
