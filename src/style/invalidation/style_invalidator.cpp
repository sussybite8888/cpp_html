// StyleInvalidator (docs/design/style.md §7): one walk of the tree applies every pending set. The walk goes where
// kChildHasPendingInvalidation leads and where a set is active; each element is visited once however many sets reach
// it, so toggling a class on every element of a deep tree stays linear (Blink's StyleInvalidator).
#include "style/invalidation/style_invalidator.h"

#include <algorithm>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "style/selector/selector_checker.h"

namespace web::style {

namespace {

dom::Element* parentOrHostElement(const dom::Node& n) {
  dom::ContainerNode* p = n.parentNode();
  if (!p) return n.isShadowRoot() ? static_cast<const dom::ShadowRoot&>(n).hostElement() : nullptr;
  if (p->isElementNode()) return static_cast<dom::Element*>(static_cast<dom::Node*>(p));
  return p->isShadowRoot() ? static_cast<dom::ShadowRoot*>(p)->hostElement() : nullptr;
}

void addFlag(dom::Element& e, uint32_t flag) { e.setStyleAffectedFlags(e.styleAffectedFlags() | flag); }
void clearFlags(dom::Element& e, uint32_t flags) { e.setStyleAffectedFlags(e.styleAffectedFlags() & ~flags); }

void markPath(const dom::Node& node) {
  for (dom::Element* a = parentOrHostElement(node); a; a = parentOrHostElement(*a)) {
    if (a->styleAffectedFlags() & kChildHasPendingInvalidation) return;
    addFlag(*a, kChildHasPendingInvalidation);
  }
}

}  // namespace

StyleInvalidator::StyleInvalidator() = default;
StyleInvalidator::~StyleInvalidator() = default;

StyleInvalidator::Pending& StyleInvalidator::pendingFor(dom::Node& node) {
  Pending& p = pending_[&node];
  if (!p.node) {
    p.node = RefPtr<dom::Node>(&node);
    if (node.isElementNode()) addFlag(static_cast<dom::Element&>(node), kHasPendingInvalidation);
    markPath(node);
  }
  return p;
}

void StyleInvalidator::schedule(dom::Element& element, const InvalidationSet& set, bool includeSelf) {
  if (includeSelf && set.invalidatesSelf()) element.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  const InvalidationSet* descendants = set.type() == InvalidationSet::Type::Siblings ? set.descendants() : &set;
  if (descendants) {
    if (descendants->wholeSubtreeInvalid()) {
      element.setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
    } else if (descendants->hasFeatures()) {
      auto& list = pendingFor(element).descendants;
      if (std::none_of(list.begin(), list.end(), [&](const auto& s) { return s.get() == descendants; })) list.emplace_back(descendants);
    }
  }
  if (const InvalidationSet* siblings = set.siblings()) {
    auto& list = pendingFor(element).siblings;
    if (std::none_of(list.begin(), list.end(), [&](const auto& s) { return s.get() == siblings; })) list.emplace_back(siblings);
  }
}

void StyleInvalidator::scheduleChildren(dom::ContainerNode& parent, const InvalidationSet& set, dom::Element* first, dom::Element* last, unsigned distance) {
  if (!set.hasFeatures() && !set.wholeSubtreeInvalid()) return;
  auto& ranges = pendingFor(parent).ranges;
  for (Range& r : ranges) {
    if (r.set.get() == &set) {
      r.whole = true;
      return;
    }
  }
  Range range;
  range.set = RefPtr<const InvalidationSet>(&set);
  range.first = RefPtr<dom::Element>(first);
  range.last = RefPtr<dom::Element>(last);
  range.distance = distance;
  ranges.push_back(std::move(range));
}

void StyleInvalidator::nodeInserted(dom::Element& element) {
  if (element.styleAffectedFlags() & (kHasPendingInvalidation | kChildHasPendingInvalidation)) markPath(element);
}

void StyleInvalidator::clear() {
  for (auto& [node, p] : pending_) {
    if (!p.node->isElementNode()) continue;
    clearFlags(static_cast<dom::Element&>(*p.node), kHasPendingInvalidation);
  }
  for (auto& [node, p] : pending_) {
    for (dom::Element* a = parentOrHostElement(*p.node); a; a = parentOrHostElement(*a)) {
      if (!(a->styleAffectedFlags() & kChildHasPendingInvalidation)) break;
      clearFlags(*a, kChildHasPendingInvalidation);
    }
  }
  pending_.clear();
}

// The walk keeps its own stack: script-built trees can be far deeper than the parser's 512 levels.
void StyleInvalidator::invalidate(dom::Document& document) {
  if (pending_.empty()) return;
  struct ActiveSiblings {
    const InvalidationSet* set;
    unsigned remaining;  // 0: unbounded
    dom::Element* first;   // active from here (null: now)
    dom::Element* last;    // up to and including this (null: the end)
  };
  struct Frame {
    dom::Node* next;
    size_t activeBase;     // active[activeBase..] applies below this container
    size_t restore;        // active's size to go back to when this frame ends
    std::vector<ActiveSiblings> siblings;
  };
  std::vector<const InvalidationSet*> active, chained;
  std::vector<Frame> stack;
  // A container's structural ranges start the frame of its children.
  auto rangesOf = [&](const dom::Node& container, std::vector<ActiveSiblings>& out) {
    auto it = pending_.find(&container);
    if (it == pending_.end()) return;
    for (const Range& r : it->second.ranges) {
      const bool usable = !r.whole && (!r.first || r.first->parentNode() == &container) && (!r.last || r.last->parentNode() == &container);
      out.push_back({r.set.get(), usable ? r.distance : 0, usable ? r.first.get() : nullptr, usable ? r.last.get() : nullptr});
    }
  };
  {
    Frame top{document.firstChild(), 0, 0, {}};
    rangesOf(document, top.siblings);
    stack.push_back(std::move(top));
  }
  while (!stack.empty()) {
    Frame& frame = stack.back();
    dom::Node* node = frame.next;
    if (!node) {
      active.resize(frame.restore);
      stack.pop_back();
      continue;
    }
    frame.next = node->nextSibling();
    if (!node->isElementNode()) continue;
    auto& e = static_cast<dom::Element&>(*node);
    const size_t restore = active.size();

    // Sibling walks and structural ranges: filter this child; the set says what happens to a match.
    chained.clear();
    for (size_t i = 0; i < frame.siblings.size();) {
      ActiveSiblings& s = frame.siblings[i];
      if (s.first && s.first != &e) {
        ++i;
        continue;
      }
      s.first = nullptr;
      if (s.set->invalidatesElement(e)) {
        if (s.set->invalidatesSelf()) e.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
        if (const InvalidationSet* below = s.set->descendants()) {
          if (below->wholeSubtreeInvalid()) e.setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
          else if (below->hasFeatures()) active.push_back(below);
        }
        // `:nth-child(2) + .b`: the structural change restyles what follows the child it moved.
        if (const InvalidationSet* next = s.set->siblings()) chained.push_back(next);
      }
      const bool ended = s.last == &e || (s.remaining && --s.remaining == 0);
      if (ended) frame.siblings.erase(frame.siblings.begin() + static_cast<std::ptrdiff_t>(i));
      else ++i;
    }
    for (const InvalidationSet* next : chained) frame.siblings.push_back({next, next->siblingDistance(), nullptr, nullptr});
    // Sets scheduled on ancestors.
    for (size_t i = frame.activeBase; i < restore; ++i) {
      if (active[i]->invalidatesElement(e)) e.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
    }
    // Slots: ::slotted() targets are the nodes assigned to them.
    if (e.isSlotElement()) {
      for (size_t i = frame.activeBase; i < active.size(); ++i) {
        if (!active[i]->crossesSlots()) continue;
        for (dom::Element* assigned : e.assignedElements(true)) {
          if (active[i]->invalidatesElement(*assigned)) assigned->setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
        }
      }
    }
    // What was scheduled on this element.
    const uint32_t flags = e.styleAffectedFlags();
    if (flags & kHasPendingInvalidation) {
      auto it = pending_.find(&e);
      if (it != pending_.end()) {
        for (const auto& s : it->second.descendants) {
          active.push_back(s.get());
          if (s->crossesSlots() && e.isSlotElement()) {
            for (dom::Element* assigned : e.assignedElements(true)) {
              if (s->invalidatesElement(*assigned)) assigned->setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
            }
          }
        }
        for (const auto& s : it->second.siblings) frame.siblings.push_back({s.get(), s->siblingDistance(), nullptr, nullptr});
      }
    }
    if (flags & (kHasPendingInvalidation | kChildHasPendingInvalidation)) {
      clearFlags(e, kHasPendingInvalidation | kChildHasPendingInvalidation);
    }

    // Below this element. A restyled subtree needs no more tests; pending sets further down still have to be found.
    const bool wholeSubtree = e.styleChangeType() >= dom::StyleChangeType::SubtreeChange;
    const size_t activeBase = wholeSubtree ? active.size() : frame.activeBase;
    const bool anyActive = active.size() > activeBase;
    const bool pendingBelow = flags & (kChildHasPendingInvalidation | kHasPendingInvalidation);
    if (!anyActive && !pendingBelow) {
      active.resize(restore);
      continue;
    }
    const size_t shadowActiveEnd = active.size();
    dom::ShadowRoot* roots[2] = {e.authorShadowRoot(), e.userAgentShadowRoot()};
    Frame light{e.firstChild(), activeBase, restore, {}};
    rangesOf(e, light.siblings);
    stack.push_back(std::move(light));
    for (dom::ShadowRoot* root : roots) {
      if (!root) continue;
      // Rules of an outer tree reach into a shadow tree only through sets that say so.
      std::vector<const InvalidationSet*> crossing;
      for (size_t i = activeBase; i < shadowActiveEnd; ++i) {
        if (active[i]->crossesShadowBoundary()) crossing.push_back(active[i]);
      }
      if (crossing.empty() && !pendingBelow) continue;
      const size_t base = active.size();
      active.insert(active.end(), crossing.begin(), crossing.end());
      Frame shadow{root->firstChild(), base, base, {}};
      rangesOf(*root, shadow.siblings);
      stack.push_back(std::move(shadow));
    }
  }
  clear();
}

}  // namespace web::style
