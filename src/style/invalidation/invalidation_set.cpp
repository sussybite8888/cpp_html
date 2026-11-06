// InvalidationSet: the features a change may reach (docs/design/style.md §7).
#include "style/invalidation/invalidation_set.h"

#include "dom/document.h"

namespace web::style {

namespace {

constexpr size_t kHashAbove = 8;

// Selectors 4 §6.6: class and id comparisons ignore ASCII case in quirks documents; both forms of a name are listed
// (rule_features.h), so those documents look up the lowercase form.
bool namesContain(const FeatureNames& names, const AtomicString& name, bool quirks) {
  return names.contains(name) || (quirks && names.contains(name.toLowerASCII()));
}

}  // namespace

void FeatureNames::add(const AtomicString& name) {
  if (contains(name)) return;
  names_.push_back(name);
  if (hashed_) {
    hashed_->insert(name);
  } else if (names_.size() > kHashAbove) {
    hashed_ = std::make_unique<std::unordered_set<AtomicString>>(names_.begin(), names_.end());
  }
}

bool FeatureNames::contains(const AtomicString& name) const {
  if (hashed_) return hashed_->count(name) > 0;
  for (const AtomicString& n : names_) {
    if (n == name) return true;
  }
  return false;
}

void FeatureNames::merge(const FeatureNames& other) {
  for (const AtomicString& n : other.names_) add(n);
}

void InvalidationSet::widenSiblingDistance(unsigned d) {
  if (!distanceSet_) siblingDistance_ = d;
  else siblingDistance_ = !d || !siblingDistance_ ? 0 : std::max(d, siblingDistance_);
  distanceSet_ = true;
}

void InvalidationSet::addId(const AtomicString& v) {
  ids_.add(v);
  ids_.add(v.toLowerASCII());
}
void InvalidationSet::addClass(const AtomicString& v) {
  classes_.add(v);
  classes_.add(v.toLowerASCII());
}
void InvalidationSet::addTagName(const AtomicString& v) { tags_.add(v.toLowerASCII()); }
void InvalidationSet::addAttribute(const AtomicString& v) { attributes_.add(v.toLowerASCII()); }

bool InvalidationSet::invalidatesElement(const dom::Element& e) const {
  if (matchesAll_ || wholeSubtree_) return true;
  const bool quirks = e.document().inQuirksMode();
  if (!ids_.empty() && e.hasID() && namesContain(ids_, e.idAttribute(), quirks)) return true;
  if (!classes_.empty() && e.hasAttributes()) {
    for (const AtomicString& c : e.classNames()) {
      if (namesContain(classes_, c, quirks)) return true;
    }
  }
  if (!tags_.empty() && tags_.contains(e.isHTMLElement() ? e.localName() : e.localName().toLowerASCII())) return true;
  if (!attributes_.empty()) {
    for (const dom::Attribute& a : e.attributes()) {
      if (attributes_.contains(e.isHTMLElement() ? a.name.localName() : a.name.localName().toLowerASCII())) return true;
    }
  }
  return false;
}

InvalidationSet& InvalidationSet::ensureDescendants() {
  if (!descendants_) descendants_ = create(Type::Descendants);
  return *descendants_;
}

InvalidationSet& InvalidationSet::ensureSiblings() {
  if (!siblings_) siblings_ = create(Type::Siblings);
  return *siblings_;
}

void InvalidationSet::merge(const InvalidationSet& other) {
  self_ |= other.self_;
  wholeSubtree_ |= other.wholeSubtree_;
  matchesAll_ |= other.matchesAll_;
  crossesShadow_ |= other.crossesShadow_;
  crossesSlots_ |= other.crossesSlots_;
  nthSiblings_ |= other.nthSiblings_;
  if (other.distanceSet_) widenSiblingDistance(other.siblingDistance_);
  ids_.merge(other.ids_);
  classes_.merge(other.classes_);
  tags_.merge(other.tags_);
  attributes_.merge(other.attributes_);
  if (other.descendants_) ensureDescendants().merge(*other.descendants_);
  if (other.siblings_) ensureSiblings().merge(*other.siblings_);
}

}  // namespace web::style
