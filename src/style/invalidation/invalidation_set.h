// InvalidationSet (docs/design/style.md §7): which elements a feature change may restyle. Declared by w0-style; owned
// by style-selectors-invalidation.
//
// A Descendants set says what to do around the element whose feature changed: restyle it (invalidatesSelf), restyle its
// subtree (wholeSubtreeInvalid), restyle the descendants carrying a listed feature, and walk its following siblings
// (siblings()). A Siblings set filters those siblings by its features up to a distance: a match is restyled when the
// set invalidatesSelf, and descendants() applies below it.
#pragma once

#include <memory>
#include <unordered_set>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"

namespace web::dom {
class Element;
}

namespace web::style {

// A small set of names: a vector until it gets long enough for hashing to win.
class FeatureNames {
 public:
  void add(const AtomicString&);
  bool contains(const AtomicString& name) const;
  bool empty() const { return names_.empty(); }
  const std::vector<AtomicString>& names() const { return names_; }
  void merge(const FeatureNames&);

 private:
  std::vector<AtomicString> names_;
  std::unique_ptr<std::unordered_set<AtomicString>> hashed_;
};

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
  void setSiblingDistance(unsigned d) { siblingDistance_ = d; distanceSet_ = true; }
  // Keeps the larger reach of the distance recorded so far and `d`.
  void widenSiblingDistance(unsigned d);
  void addId(const AtomicString& v);
  void addClass(const AtomicString& v);
  void addTagName(const AtomicString& v);
  void addAttribute(const AtomicString& v);
  // Whether `element` (a descendant or sibling of the changed element) carries one of the recorded features.
  bool invalidatesElement(const dom::Element&) const;
  bool hasFeatures() const { return matchesAll_ || !ids_.empty() || !classes_.empty() || !tags_.empty() || !attributes_.empty(); }

  // Every element passes the filter (a universal target of a Siblings set, which restyles only that sibling).
  void setMatchesAll() { matchesAll_ = true; }
  // CSS Scoping 1: the targets are also in shadow trees below (::part(), UA shadow pseudo-elements, :host .x) ...
  bool crossesShadowBoundary() const { return crossesShadow_; }
  void setCrossesShadowBoundary() { crossesShadow_ = true; }
  // ... or are the nodes assigned to slots below (::slotted()).
  bool crossesSlots() const { return crossesSlots_; }
  void setCrossesSlots() { crossesSlots_ = true; }
  // :nth-child(An+B of S): a feature of S also moves the index of the changed element's siblings.
  bool invalidatesNthSiblings() const { return nthSiblings_; }
  void setInvalidatesNthSiblings() { nthSiblings_ = true; }

  const InvalidationSet* descendants() const { return descendants_.get(); }
  InvalidationSet& ensureDescendants();
  const InvalidationSet* siblings() const { return siblings_.get(); }
  InvalidationSet& ensureSiblings();
  void merge(const InvalidationSet&);

 private:
  Type type_;
  bool self_ = false, wholeSubtree_ = false, matchesAll_ = false, crossesShadow_ = false, crossesSlots_ = false,
       nthSiblings_ = false, distanceSet_ = false;
  unsigned siblingDistance_ = 0;
  FeatureNames ids_, classes_, tags_, attributes_;
  RefPtr<InvalidationSet> descendants_, siblings_;
};

}  // namespace web::style
