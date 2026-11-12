// Sequential focus navigation (HTML §6.6.5): the "flattened tabindex-ordered focus navigation scope" of the page and
// Tab / Shift+Tab over it.
//
// A focus navigation scope is a document, a shadow root (owned by its host) or a slot's assigned nodes (owned by the
// slot); an iframe's content document is inlined at the iframe (Chrome). Within a scope the elements that are focusable
// or own a scope are ordered by tabindex: positive values ascending, then 0 in tree order (a scope owner without a
// tabindex counts as 0, Blink's AdjustedTabIndex); a negative tabindex leaves the element and its scope out. A
// delegatesFocus host is skipped itself but its scope is visited.
#include <algorithm>
#include <unordered_map>

#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/page.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/frame_owner.h"

namespace web::browser {

namespace {

constexpr int kMaxScopeDepth = 64;  // nested shadow roots, slots and frames

Frame* frameOf(dom::Document& document) { return dynamic_cast<Frame*>(document.host()); }

bool hasTabindexAttribute(const dom::Element& e) {
  return e.hasAttribute(dom::QualifiedName::attribute(AtomicString("tabindex")));
}

class OrderBuilder {
 public:
  std::vector<RefPtr<dom::Element>> out;

  void appendDocument(Frame& frame, int depth) {
    dom::Document* doc = frame.document();
    if (!doc || frame.isDetached() || depth > kMaxScopeDepth) return;
    doc->updateStyleAndLayoutIfNeeded();
    if (!frame.document() || frame.isDetached()) return;
    std::vector<dom::Element*> candidates;
    collectTreeScope(*frame.document(), candidates);
    appendScope(frame, candidates, depth);
  }

 private:
  // The elements of a tree scope in tree order, without descending into shadow hosts (their light children belong to
  // the slots of the shadow tree) or slots (their assigned nodes and fallback are the slot's scope).
  static void collectTreeScope(dom::ContainerNode& root, std::vector<dom::Element*>& out) {
    dom::Element* e = dom::ElementTraversal::firstWithin(root);
    while (e) {
      out.push_back(e);
      bool stop = e->authorShadowRoot() || (e->isSlotElement() && e->isInShadowTree());
      e = stop ? dom::ElementTraversal::nextSkippingChildren(*e, &root) : dom::ElementTraversal::next(*e, &root);
    }
  }

  // A slot's scope: its assigned elements (each with its light subtree), or its fallback children.
  static void collectSlotScope(dom::Element& slot, std::vector<dom::Element*>& out) {
    std::vector<dom::Node*> assigned = slot.assignedNodes(false);
    auto addSubtree = [&](dom::Element& root) {
      out.push_back(&root);
      if (root.authorShadowRoot() || (root.isSlotElement() && root.isInShadowTree())) return;
      dom::Element* e = dom::ElementTraversal::firstWithin(root);
      while (e) {
        out.push_back(e);
        bool stop = e->authorShadowRoot() || (e->isSlotElement() && e->isInShadowTree());
        e = stop ? dom::ElementTraversal::nextSkippingChildren(*e, &root) : dom::ElementTraversal::next(*e, &root);
      }
    };
    if (!assigned.empty()) {
      for (dom::Node* n : assigned)
        if (n->isElementNode()) addSubtree(static_cast<dom::Element&>(*n));
      return;
    }
    for (dom::Element* c = dom::ElementTraversal::firstChild(slot); c; c = dom::ElementTraversal::nextSibling(*c)) addSubtree(*c);
  }

  Frame* childFrame(Frame& frame, dom::Element& e) {
    auto* owner = dynamic_cast<html::HTMLFrameOwnerElement*>(&e);
    Frame* child = owner ? frame.childFor(*owner) : nullptr;
    return child && child->document() ? child : nullptr;
  }

  bool ownsScope(Frame& frame, dom::Element& e) {
    return e.authorShadowRoot() || (e.isSlotElement() && e.isInShadowTree()) || childFrame(frame, e);
  }

  void appendScope(Frame& frame, const std::vector<dom::Element*>& elements, int depth) {
    // Candidates with their adjusted tabindex; a stable sort keeps tree order within one value.
    std::vector<std::pair<int, dom::Element*>> candidates;
    for (dom::Element* e : elements) {
      bool owner = ownsScope(frame, *e);
      bool focusable = FocusController::isFocusableArea(*e);
      if (!owner && !focusable) continue;
      int index = owner && !hasTabindexAttribute(*e) && !focusable ? 0 : e->tabIndex();
      if (index < 0) continue;
      candidates.emplace_back(index, e);
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
      // HTML §6.6.3: positive tabindex values first, ascending; then zero.
      if ((a.first > 0) != (b.first > 0)) return a.first > 0;
      return a.first > 0 && a.first < b.first;
    });
    for (const auto& [index, e] : candidates) {
      RefPtr<dom::Element> keep(e);
      dom::ShadowRoot* shadow = e->authorShadowRoot();
      bool delegating = shadow && shadow->delegatesFocus();
      Frame* child = childFrame(frame, *e);
      if (!delegating && !child && FocusController::isSequentiallyFocusable(*e)) out.push_back(e);
      if (depth >= kMaxScopeDepth) continue;
      if (shadow) {
        std::vector<dom::Element*> inner;
        collectTreeScope(*shadow, inner);
        appendScope(frame, inner, depth + 1);
      } else if (e->isSlotElement() && e->isInShadowTree()) {
        std::vector<dom::Element*> inner;
        collectSlotScope(*e, inner);
        appendScope(frame, inner, depth + 1);
      } else if (child) {
        appendDocument(*child, depth + 1);
      }
    }
  }
};

// The shadow-including tree order of every element of the page, frames inlined at their containers: where a starting
// point lies relative to the navigation order.
void ordinals(dom::Document& doc, Frame& frame, std::unordered_map<const dom::Node*, size_t>& out, size_t& next, int depth) {
  if (depth > kMaxScopeDepth) return;
  for (dom::Node* n = doc.firstChild(); n; n = dom::ShadowIncludingTraversal::next(*n, &doc)) {
    if (!n->isElementNode()) continue;
    out[n] = next++;
    if (auto* owner = dynamic_cast<html::HTMLFrameOwnerElement*>(n))
      if (Frame* child = frame.childFor(*owner); child && child->document()) ordinals(*child->document(), *child, out, next, depth + 1);
  }
}

}  // namespace

std::vector<RefPtr<dom::Element>> FocusController::sequentialOrder() {
  OrderBuilder builder;
  builder.appendDocument(page_.mainFrame(), 0);
  return std::move(builder.out);
}

// HTML §6.6.5 "sequential navigation search algorithm" over the flattened order, from the focused area or the starting
// point. Leaving either end blurs the focused element (Chrome moves focus to its own UI; the headless page keeps none).
bool FocusController::advanceFocus(FocusDirection direction) {
  if (page_.isTornDown() || !page_.mainFrame().document()) return false;
  std::vector<RefPtr<dom::Element>> order = sequentialOrder();
  const bool forward = direction == FocusDirection::Forward;
  RefPtr<dom::Element> current = focusedElement();
  Frame& frame = focusedFrame();
  long index = -1;
  bool found = false;
  if (current) {
    for (size_t i = 0; i < order.size(); ++i)
      if (order[i] == current) {
        index = static_cast<long>(i);
        found = true;
        break;
      }
  }
  if (!found) {
    // The starting point: the focused element that is not in the order (tabindex=-1), a clicked node, or the start of
    // the focused frame's document.
    bool inclusive = false;
    dom::Node* start = current ? current.get() : startingPointAnchor(inclusive);
    if (!start && &frame != &page_.mainFrame() && frame.owner()) start = frame.owner();
    if (start) {
      std::unordered_map<const dom::Node*, size_t> ord;
      size_t next = 0;
      ordinals(*page_.mainFrame().document(), page_.mainFrame(), ord, next, 0);
      dom::Node* anchor = start;
      while (anchor && !ord.count(anchor)) {
        anchor = dom::ShadowIncludingTraversal::parent(*anchor);
        inclusive = false;
      }
      if (anchor) {
        size_t at = ord[anchor];
        // Ordinals inline a frame's document right after its container, so a focused frame starts there.
        if (forward) {
          index = static_cast<long>(order.size());
          for (size_t i = 0; i < order.size(); ++i)
            if (auto it = ord.find(order[i].get()); it != ord.end() && (it->second > at || (inclusive && it->second == at))) {
              index = static_cast<long>(i) - 1;
              break;
            }
        } else {
          index = 0;  // nothing before the starting point: leave the page
          for (size_t i = order.size(); i-- > 0;)
            if (auto it = ord.find(order[i].get()); it != ord.end() && it->second < at) {
              index = static_cast<long>(i) + 1;
              break;
            }
        }
      }
    } else if (!forward) {
      index = static_cast<long>(order.size());
    }
  }
  long target = forward ? index + 1 : index - 1;
  setHadKeyboardEvent(true);
  if (target < 0 || target >= static_cast<long>(order.size())) {
    setSequentialFocusNavigationStartingPoint(nullptr);
    if (current) moveFocus(frame, nullptr, FocusType::Keyboard, FocusOptions{true, false, false});
    return false;
  }
  RefPtr<dom::Element> next = order[static_cast<size_t>(target)];
  Frame* nextFrame = frameOf(next->document());
  if (!nextFrame || nextFrame->isDetached()) return false;
  return moveFocus(*nextFrame, next.get(), FocusType::Keyboard, FocusOptions());
}

}  // namespace web::browser
