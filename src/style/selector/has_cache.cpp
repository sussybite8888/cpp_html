// :has() (Selectors 4 §4.5, docs/design/style.md §6, §7.1): relative selector traversal limited by the argument's
// shape (child, descendant, sibling), a result per (subject, argument) that lives for one recalc pass or one query
// call, and the flags invalidation walks. Blink's CheckPseudoHas, with its result cache reduced to the two cases that
// make nested anchors linear: a single compound among the descendants, and one among the following siblings.
#include <unordered_set>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "style/invalidation/rule_features.h"
#include "style/selector/selector_internal.h"

namespace web::style::selector_internal {

using css::Combinator;
using css::SimpleSelector;
using Data = SelectorCaches::Data;

namespace {

constexpr size_t kMaxBelowEntries = 1u << 20;  // false entries past this are not kept; only time is lost

uint32_t subjectCompoundLength(const css::ComplexSelectorView& v) {
  uint32_t n = 1;
  while (n < v.length && !v.rightmost[n - 1].isLastInComplex && v.rightmost[n - 1].relation == Combinator::SubSelector) ++n;
  return n;
}

// Does the selector read element state, or (through a nested complex selector) look above the anchor? Each list once:
// the expansion of nested rules shares them.
void scanSimples(const SimpleSelector* s, uint32_t length, Data::HasArgument& out, bool nested, std::unordered_set<const css::SelectorList*>& seen) {
  auto scanList = [&](const css::SelectorList& list) {
    if (!seen.insert(&list).second) return;
    for (size_t i = 0; i < list.size(); ++i) {
      const css::ComplexSelectorView v = list.at(i);
      scanSimples(v.rightmost, v.length, out, true, seen);
    }
  };
  for (uint32_t i = 0; i < length; ++i) {
    if (s[i].match == css::SelectorMatch::PseudoClass && invalidationKeyFor(s[i].pseudoClass) >= 0) out.readsState = true;
    if (nested && !s[i].isLastInComplex && s[i].relation != Combinator::SubSelector) out.logical = true;
    if (s[i].match == css::SelectorMatch::PseudoClass && s[i].pseudoClass == css::PseudoClass::Scope) out.logical = true;
    if (s[i].argument) scanList(*s[i].argument);
    if (s[i].nth && s[i].nth->of) scanList(*s[i].nth->of);
  }
}

}  // namespace

// Selectors 4 §4.5: the combinators from the anchor to the subject say where the subject can be.
void analyseHasArgument(const css::ComplexSelectorView& v, Data::HasArgument& arg) {
  arg.analysed = true;
  std::vector<Combinator> steps;  // right to left; the last one relates the leftmost compound to the anchor
  for (uint32_t i = 0; i < v.length; ++i) {
    const SimpleSelector& s = v.rightmost[i];
    if (i + 1 == v.length || s.isLastInComplex) {
      steps.push_back(s.relation);
      break;
    }
    if (s.relation != Combinator::SubSelector) steps.push_back(s.relation);
  }
  arg.simple = steps.size() == 1;
  const Combinator first = steps.back();
  arg.leadingSibling = first == Combinator::RelativeNextSibling || first == Combinator::RelativeSubsequentSibling;
  arg.subtree = !arg.leadingSibling;
  uint32_t adjacent = 0, depth = 0;
  bool adjacentUnbounded = false, depthUnbounded = false, stillLeading = arg.leadingSibling;
  for (auto it = steps.rbegin(); it != steps.rend(); ++it) {
    switch (*it) {
      case Combinator::RelativeNextSibling:
      case Combinator::NextSibling:
        if (stillLeading) ++adjacent;
        break;
      case Combinator::RelativeSubsequentSibling:
      case Combinator::SubsequentSibling:
        if (stillLeading) adjacentUnbounded = true;
        break;
      case Combinator::RelativeChild:
      case Combinator::Child:
        ++depth;
        stillLeading = false;
        arg.subtree = true;
        break;
      default:
        depthUnbounded = true;
        stillLeading = false;
        arg.subtree = true;
        break;
    }
  }
  arg.adjacentLimit = adjacentUnbounded ? 0 : adjacent;
  arg.depthLimit = depthUnbounded ? 0 : depth;
  std::unordered_set<const css::SelectorList*> seen;
  scanSimples(v.rightmost, v.length, arg, false, seen);
}

// One walk of the subtree finds the subject's compound and answers for every element it leaves behind: anchors nested
// in each other cost O(elements) together. anyBelow[x] = a descendant of x matches the compound.
bool Matcher::anySubjectBelow(const css::ComplexSelectorView& v, Data::HasArgument& arg, const dom::Element& anchor, const dom::Node& children, uint32_t flags) {
  auto& below = arg.anyBelow;
  if (auto it = below.find(&anchor); it != below.end()) return it->second;
  Data& d = data();
  const uint32_t visited = flags | kAncestorsOrAncestorSiblingsAffectedByHas;
  const uint32_t compoundLength = subjectCompoundLength(v);
  auto rememberFalse = [&](const dom::Element* e) {
    if (d.hasBelowEntries < kMaxBelowEntries && below.emplace(e, false).second) ++d.hasBelowEntries;
  };
  std::vector<const dom::Element*> path{&anchor};
  const Frame plain;
  const dom::Element* e = dom::ElementTraversal::firstChild(children);
  while (e) {
    note(*e, visited);
    const auto known = below.find(e);
    if (matchCompound(v.rightmost, compoundLength, *e, plain) || (known != below.end() && known->second)) {
      for (const dom::Element* p : path) below[p] = true;  // bounded by the depth, and by the anchors asking
      return true;
    }
    if (known == below.end()) {
      if (const dom::Element* child = dom::ElementTraversal::firstChild(*e)) {
        path.push_back(e);
        e = child;
        continue;
      }
    }
    if (known == below.end()) rememberFalse(e);
    while (!(e = dom::ElementTraversal::nextSibling(*e)) && path.size() > 1) {
      e = path.back();
      rememberFalse(e);
      path.pop_back();
    }
  }
  below[&anchor] = false;
  return false;
}

// anyBelow[x] here = a following sibling of x matches the compound (only for arguments that start with ~).
bool Matcher::anySubjectFollowing(const css::ComplexSelectorView& v, Data::HasArgument& arg, const dom::Element& anchor, uint32_t flags) {
  auto& following = arg.anyBelow;
  if (auto it = following.find(&anchor); it != following.end()) return it->second;
  const uint32_t compoundLength = subjectCompoundLength(v);
  std::vector<const dom::Element*> visited{&anchor};
  const Frame plain;
  bool result = false;
  for (const dom::Element* s = anchor.nextElementSibling(); s; s = s->nextElementSibling()) {
    note(*s, flags | kSiblingsAffectedByHas);
    if (matchCompound(v.rightmost, compoundLength, *s, plain)) {
      result = true;
      break;
    }
    if (auto it = following.find(s); it != following.end()) {
      result = it->second;
      break;
    }
    visited.push_back(s);
  }
  Data& d = data();
  for (const dom::Element* e : visited) {
    if (d.hasBelowEntries >= kMaxBelowEntries && e != &anchor) break;
    if (following.emplace(e, result).second) ++d.hasBelowEntries;
  }
  return result;
}

// Tries every element below `root` down to depthLimit (0: all) as the argument's subject.
bool Matcher::walkSubtree(const css::ComplexSelectorView& v, const dom::Node& root, uint32_t depthLimit, uint32_t flags, const Frame& frame) {
  const uint32_t visited = flags | kAncestorsOrAncestorSiblingsAffectedByHas;
  const dom::Element* e = dom::ElementTraversal::firstChild(root);
  uint32_t depth = 1;
  while (e) {
    note(*e, visited);
    if (matchComplex(v.rightmost, v.length, *e, frame)) return true;
    if (const dom::Element* child = !depthLimit || depth < depthLimit ? dom::ElementTraversal::firstChild(*e) : nullptr) {
      e = child;
      ++depth;
      continue;
    }
    const dom::Element* next = nullptr;
    while (e && !(next = dom::ElementTraversal::nextSibling(*e))) {
      if (e->parentNode() == &root) return false;
      e = e->parentElement();
      --depth;
    }
    e = next;
  }
  return false;
}

// The general shapes: every element the argument's first steps allow is tried as the subject, right to left, ending at
// the anchor (Matcher::matchComplex checks the leftmost relation).
bool Matcher::walkGeneral(const css::ComplexSelectorView& v, const Data::HasArgument& arg, const dom::Element& anchor, const dom::Node& children, uint32_t flags) {
  Frame frame;
  frame.anchor = &anchor;
  frame.anchorChildren = &children;
  frame.stopAt = arg.leadingSibling ? anchor.parentElement() : &anchor;
  if (!arg.leadingSibling) return walkSubtree(v, children, arg.depthLimit, flags, frame);
  uint32_t distance = 0;
  for (const dom::Element* s = anchor.nextElementSibling(); s; s = s->nextElementSibling()) {
    if (arg.adjacentLimit && ++distance > arg.adjacentLimit) break;
    note(*s, flags | kSiblingsAffectedByHas);
    if (arg.subtree ? walkSubtree(v, *s, arg.depthLimit, flags, frame) : matchComplex(v.rightmost, v.length, *s, frame)) return true;
  }
  return false;
}

bool Matcher::hasArgumentMatches(const css::ComplexSelectorView& v, Data::HasArgument& arg, const dom::Element& anchor, const dom::Node& children) {
  const uint32_t flags = arg.readsState ? kAffectedByPseudoInHas : 0;
  if (arg.leadingSibling && &children != &anchor) return false;  // the host has no siblings in its own shadow tree
  if (arg.simple) {
    const Frame plain;
    switch (v.rightmost[v.length - 1].relation) {
      case Combinator::RelativeChild:
        for (const dom::Element* c = dom::ElementTraversal::firstChild(children); c; c = dom::ElementTraversal::nextSibling(*c)) {
          note(*c, flags | kAncestorsOrAncestorSiblingsAffectedByHas);
          if (matchCompound(v.rightmost, v.length, *c, plain)) return true;
        }
        return false;
      case Combinator::RelativeNextSibling: {
        const dom::Element* next = anchor.nextElementSibling();
        if (!next) return false;
        note(*next, flags | kSiblingsAffectedByHas);
        return matchCompound(v.rightmost, v.length, *next, plain);
      }
      case Combinator::RelativeSubsequentSibling: return anySubjectFollowing(v, arg, anchor, flags);
      default: return anySubjectBelow(v, arg, anchor, children, flags);
    }
  }
  // Most complex arguments fail because no element has the subject's compound at all.
  if (!arg.leadingSibling && !anySubjectBelow(v, arg, anchor, children, flags)) return false;
  return walkGeneral(v, arg, anchor, children, flags);
}

bool Matcher::matchHas(const SimpleSelector& s, const dom::Element& anchor, const Frame& frame, bool compoundHasHost) {
  const css::SelectorList& list = *s.argument;
  if (list.empty()) return false;
  if (ctx_.flags && frame.inSubject) ctx_.flags->affectedByHas = true;
  // Chrome: `:host:has(.x)` looks in the shadow tree the rule belongs to (the host's light children are outside it);
  // without :host in its own compound (`:host:is(:has(.x))`) it looks at the light children.
  const dom::Node* children = &anchor;
  if (&anchor == sheetHost_ && !frame.hostAsNormal && compoundHasHost) children = &ctx_.sheetScope->rootNode();
  Data& d = data();
  uint32_t anchorFlags = frame.inSubject ? kAffectedBySubjectHas : kAffectedByNonSubjectHas;
  if (list.size() > 1) anchorFlags |= kAffectedByMultipleHas;
  if (recording_) {
    const void*& last = d.hasAnchors[&anchor];
    if (last && last != &list) anchorFlags |= kAffectedByMultipleHas;
    last = &list;
  }
  std::vector<Data::HasArgument*> arguments;
  arguments.reserve(list.size());
  for (size_t i = 0; i < list.size(); ++i) {
    const css::ComplexSelectorView v = list.at(i);
    Data::HasArgument& arg = d.has[Data::MemoKey{v.rightmost, nullptr, ctx_.scope, ctx_.sheetScope, 0}];
    if (!arg.analysed) analyseHasArgument(v, arg);
    if (arg.readsState) anchorFlags |= kAffectedByPseudoInHas;
    if (arg.logical) anchorFlags |= kAffectedByLogicalCombinationsInHas;
    arguments.push_back(&arg);
  }
  note(anchor, anchorFlags);
  for (size_t i = 0; i < list.size(); ++i) {
    Data::HasArgument& arg = *arguments[i];
    auto known = arg.results.find(&anchor);
    const bool result = known != arg.results.end() ? known->second : hasArgumentMatches(list.at(i), arg, anchor, *children);
    if (known == arg.results.end()) arg.results.emplace(&anchor, result);
    if (result) return true;
  }
  return false;
}

}  // namespace web::style::selector_internal
