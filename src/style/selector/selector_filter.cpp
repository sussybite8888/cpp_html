// SelectorFilter (docs/design/style.md §6): Blink's ancestor bloom filter. Two probes into a table of 8-bit saturating
// counters; a saturated counter is never decremented, which only makes the filter less exact, never wrong.
#include "style/selector/selector_filter.h"

#include <cstring>

#include "css/selectors/selector.h"
#include "dom/document.h"
#include "style/rule_set.h"

namespace web::style {

namespace {

constexpr uint32_t kIdSalt = 13, kClassSalt = 17, kTagSalt = 19, kAttributeSalt = 23;

uint32_t salted(uint32_t hash, uint32_t salt) { return hash * salt; }

// The hash a simple selector needs among the ancestors; 0 when it names no such feature.
uint32_t hashOf(const css::SimpleSelector& s, bool quirksMode) {
  using M = css::SelectorMatch;
  switch (s.match) {
    case M::Tag: return salted(s.lowerName.hash(), kTagSalt);
    case M::Id: return quirksMode ? 0 : salted(s.value.hash(), kIdSalt);  // Selectors 4 §6.6: quirks ignore ASCII case
    case M::Class: return quirksMode ? 0 : salted(s.value.hash(), kClassSalt);
    case M::AttributeExists: case M::AttributeEquals: case M::AttributeIncludes: case M::AttributeDashMatch:
    case M::AttributePrefix: case M::AttributeSuffix: case M::AttributeSubstring:
      return salted(s.lowerName.hash(), kAttributeSalt);
    default: return 0;
  }
}

// Visits the simple selectors that must match an ancestor of the subject: compounds reached through a descendant or
// child combinator (a compound reached through a sibling combinator is a sibling of something, and only the next tree
// step leads back to ancestors). A shadow crossing leaves the tree the filter describes, so the walk ends there. The
// subject compound itself is skipped: it is matched before the filter is asked.
template <class F>
void forEachAncestorSimple(const css::ComplexSelectorView& v, F&& visit) {
  using C = css::Combinator;
  bool ancestor = false, inCompound = true;
  for (uint32_t i = 0; i < v.length; ++i) {
    const css::SimpleSelector& s = v.rightmost[i];
    if (!inCompound && ancestor && !visit(s)) return;
    if (i + 1 == v.length || s.isLastInComplex) return;
    switch (s.relation) {
      case C::SubSelector: break;
      case C::Descendant: case C::Child:
        ancestor = true;
        inCompound = false;
        break;
      case C::NextSibling: case C::SubsequentSibling:
        ancestor = false;
        inCompound = false;
        break;
      default: return;
    }
  }
}

}  // namespace

SelectorFilter::SelectorFilter() { std::memset(counts_, 0, sizeof counts_); }

void SelectorFilter::clear() {
  std::memset(counts_, 0, sizeof counts_);
  stack_.clear();
  hashes_.clear();
  positions_.clear();
}

void SelectorFilter::add(uint32_t hash) {
  hashes_.push_back(hash);
  for (uint32_t i : {hash & kMask, (hash >> kBits) & kMask}) {
    if (counts_[i] != 0xFF) ++counts_[i];
  }
}

void SelectorFilter::remove(uint32_t hash) {
  for (uint32_t i : {hash & kMask, (hash >> kBits) & kMask}) {
    if (counts_[i] != 0xFF) --counts_[i];
  }
}

void SelectorFilter::pushParent(const dom::Element& e) {
  positions_[&e] = static_cast<uint32_t>(stack_.size());
  stack_.push_back({&e, static_cast<uint32_t>(hashes_.size())});
  const bool htmlRules = e.isHTMLElement() && e.document().isHTMLDocument();
  add(salted((htmlRules ? e.localName() : e.localName().toLowerASCII()).hash(), kTagSalt));
  if (!e.document().inQuirksMode()) {
    if (e.hasID()) add(salted(e.idAttribute().hash(), kIdSalt));
    if (e.hasAttributes()) {
      for (const AtomicString& c : e.classNames()) add(salted(c.hash(), kClassSalt));
    }
  }
  for (const dom::Attribute& a : e.attributes()) {
    const AtomicString& local = a.name.localName();
    add(salted((htmlRules ? local : local.toLowerASCII()).hash(), kAttributeSalt));
  }
}

void SelectorFilter::popTop() {
  const Frame top = stack_.back();
  for (size_t i = top.firstHash; i < hashes_.size(); ++i) remove(hashes_[i]);
  hashes_.resize(top.firstHash);
  positions_.erase(top.element);
  stack_.pop_back();
}

void SelectorFilter::popParent(const dom::Element& e) {
  if (!stack_.empty() && stack_.back().element == &e) popTop();
}

void SelectorFilter::alignToParent(const dom::Element* parent) {
  if (!parent) {
    while (!stack_.empty()) popTop();
    return;
  }
  if (!stack_.empty() && stack_.back().element == parent) return;
  std::vector<const dom::Element*> missing;
  size_t keep = 0;
  for (const dom::Element* a = parent; a; a = a->parentElement()) {
    if (auto it = positions_.find(a); it != positions_.end()) {
      keep = it->second + 1;
      break;
    }
    missing.push_back(a);
  }
  while (stack_.size() > keep) popTop();
  for (auto it = missing.rbegin(); it != missing.rend(); ++it) pushParent(**it);
}

bool SelectorFilter::fastReject(const RuleData& rule) const {
  for (uint32_t h : rule.descendantHashes) {
    if (!h) return false;
    if (!mayContain(h)) return true;
  }
  return false;
}

bool SelectorFilter::rejects(const css::ComplexSelectorView& selector, bool quirksMode) const {
  bool rejected = false;
  forEachAncestorSimple(selector, [&](const css::SimpleSelector& s) {
    const uint32_t h = hashOf(s, quirksMode);
    if (h && !mayContain(h)) rejected = true;
    return !rejected;
  });
  return rejected;
}

void SelectorFilter::collectHashes(const css::ComplexSelectorView& selector, uint32_t out[4], bool idsAndClasses) {
  uint32_t n = 0;
  out[0] = out[1] = out[2] = out[3] = 0;
  forEachAncestorSimple(selector, [&](const css::SimpleSelector& s) {
    // Ids and classes compare ASCII case-insensitively in quirks documents, so stored keys hold names only.
    if (!idsAndClasses && (s.match == css::SelectorMatch::Id || s.match == css::SelectorMatch::Class)) return true;
    const uint32_t h = hashOf(s, false);
    if (h) out[n++] = h;
    return n < 4;
  });
}

}  // namespace web::style
