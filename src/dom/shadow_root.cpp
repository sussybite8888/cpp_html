// DocumentFragment and ShadowRoot (DOM §4.7, §4.8) and the slot algorithms
// (DOM §4.2.2.3-§4.2.2.5).
#include "dom/shadow_root.h"

#include <algorithm>
#include <unordered_set>

#include "dom/event.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"

namespace web::dom {

// --- DocumentFragment / ShadowRoot --------------------------------------------------------

RefPtr<DocumentFragment> DocumentFragment::create(Document& document) { return adoptRef(new DocumentFragment(document)); }
RefPtr<Node> DocumentFragment::cloneNodeSelf(Document& document) const { return DocumentFragment::create(document); }

Element* DocumentFragment::getElementById(const AtomicString& id) const {
  // DOM §4.2.4: the first element in tree order whose ID is id.
  if (id.isEmpty()) return nullptr;
  for (Element* e = ElementTraversal::firstWithin(*this); e; e = ElementTraversal::next(*e, this))
    if (e->idAttribute() == id) return e;
  return nullptr;
}

ShadowRoot::ShadowRoot(Document& document, Element& host, const ShadowRootInit& init, bool userAgent)
    : DocumentFragment(document), TreeScope(*this, document, &host.treeScope()), host_(&host), init_(init), userAgent_(userAgent) {
  treeScope_ = this;
  isInShadowTree_ = true;
  isConnected_ = host.isConnected();
}

ShadowRoot::~ShadowRoot() = default;

RefPtr<ShadowRoot> ShadowRoot::create(Document& document, Element& host, const ShadowRootInit& init, bool userAgent) {
  return adoptRef(new ShadowRoot(document, host, init, userAgent));
}

Element* ShadowRoot::activeElement() const { return activeElementForScope(); }

const std::vector<Element*>& ShadowRoot::slots() const {
  if (slotsDirty_) {
    slots_.clear();
    for (Element* e = ElementTraversal::firstWithin(*this); e; e = ElementTraversal::next(*e, this))
      if (e->isSlotElement()) slots_.push_back(e);
    slotsDirty_ = false;
  }
  return slots_;
}

void ShadowRoot::recalcSlotAssignment() { assignSlottablesForTree(*this); }

Element* ShadowRoot::slotForName(const AtomicString& name) const {
  for (Element* slot : slots())
    if (slot->slotName() == name) return slot;
  return nullptr;
}

Element* ShadowRoot::assignedSlotFor(const Node& slottable) const {
  return slottable.parentNode() == host_ ? slottable.assignedSlotInternal() : nullptr;
}

void ShadowRoot::setManualAssignment(Element& slot, std::vector<RefPtr<Node>> nodes) { slot.assign(nodes); }
void ShadowRoot::didAddSlot(Element&) { slotsDirty_ = true; }
void ShadowRoot::didRemoveSlot(Element&) { slotsDirty_ = true; }
RefPtr<Node> ShadowRoot::cloneNodeSelf(Document&) const { return nullptr; }
const ScriptWrappable* ShadowRoot::wrapperOwner() const { return host_; }

EventTarget* ShadowRoot::eventParent(Event& event) {
  // DOM §4.8 "get the parent": null when the event is not composed and this
  // shadow root is the root of the path's first invocation target.
  if (!event.composed() && !event.path().empty()) {
    EventTarget* first = event.path().front().invocationTarget.get();
    if (first && first->isNode() && static_cast<Node*>(first)->getRootNode() == this) return nullptr;
  }
  return host_;
}

// --- slot algorithms ----------------------------------------------------------------------

namespace {
const AtomicString& slottableName(const Node& n) {
  if (!n.isElementNode()) return AtomicString::empty();
  const AtomicString& v = static_cast<const Element&>(n).slotAttribute();
  return v.isNull() ? AtomicString::empty() : v;
}
bool isSlotInShadowTree(const Node& n) {
  return n.isElementNode() && static_cast<const Element&>(n).isSlotElement() && n.getRootNode()->isShadowRoot();
}

std::vector<RefPtr<Element>>& signalSlots() {
  static auto* v = new std::vector<RefPtr<Element>>();
  return *v;
}
// The loop whose microtask queue holds the pending slotchange microtask.
EventLoop* g_slotMicrotaskLoop = nullptr;
}  // namespace

Element* findSlot(const Node& slottable, bool openOnly) {
  // DOM §4.2.2.3 "find a slot".
  ContainerNode* parent = slottable.parentNode();
  if (!parent || !parent->isElementNode()) return nullptr;
  ShadowRoot* shadow = static_cast<Element*>(parent)->shadowRootForSlotting();
  if (!shadow || (openOnly && !shadow->isOpen())) return nullptr;
  if (shadow->slotAssignment() == SlotAssignmentMode::Manual) {
    Element* slot = slottable.manualSlotAssignment();
    return slot && slot->getRootNode() == shadow ? slot : nullptr;
  }
  return shadow->slotForName(slottableName(slottable));
}

std::vector<Node*> findSlottables(const Element& slot) {
  // DOM §4.2.2.3 "find slottables".
  std::vector<Node*> result;
  Node* root = slot.getRootNode();
  if (!root->isShadowRoot()) return result;
  auto* shadow = static_cast<ShadowRoot*>(root);
  Element* host = shadow->hostElement();
  if (!host) return result;
  if (shadow->slotAssignment() == SlotAssignmentMode::Manual) {
    for (Node* n : slot.manuallyAssignedNodes())
      if (n->parentNode() == host) result.push_back(n);
    return result;
  }
  for (Node* c = host->firstChild(); c; c = c->nextSibling())
    if (c->isSlottable() && findSlot(*c) == &slot) result.push_back(c);
  return result;
}

std::vector<Node*> findFlattenedSlottables(const Element& slot) {
  // DOM §4.2.2.3 "find flattened slottables", iterative: a slot in a shadow
  // tree is replaced by its slottables (or its slottable children).
  std::vector<Node*> result;
  if (!slot.getRootNode()->isShadowRoot()) return result;
  auto slottablesOrFallback = [](const Element& s) {
    std::vector<Node*> list = findSlottables(s);
    if (list.empty())
      for (Node* c = s.firstChild(); c; c = c->nextSibling())
        if (c->isSlottable()) list.push_back(c);
    return list;
  };
  std::vector<Node*> stack = slottablesOrFallback(slot);
  std::reverse(stack.begin(), stack.end());
  while (!stack.empty()) {
    Node* n = stack.back();
    stack.pop_back();
    if (isSlotInShadowTree(*n)) {
      std::vector<Node*> inner = slottablesOrFallback(static_cast<Element&>(*n));
      stack.insert(stack.end(), inner.rbegin(), inner.rend());
    } else {
      result.push_back(n);
    }
  }
  return result;
}

void assignSlottables(Element& slot) {
  // DOM §4.2.2.4 "assign slottables". Slottables that left this slot and are
  // not claimed by another slot lose their assigned slot.
  std::vector<Node*> slottables = findSlottables(slot);
  const std::vector<Node*>& old = slot.assignedNodesInternal();
  bool changed = slottables != old;
  if (changed) {
    signalSlotChange(slot);
    std::unordered_set<Node*> kept(slottables.begin(), slottables.end());
    for (Node* n : old)
      if (!kept.count(n) && n->assignedSlotInternal() == &slot) {
        n->setAssignedSlotInternal(nullptr);
        n->setNeedsStyleRecalc(StyleChangeType::Reattach);
      }
  }
  for (Node* n : slottables)
    if (n->assignedSlotInternal() != &slot) {
      n->setAssignedSlotInternal(&slot);
      n->setNeedsStyleRecalc(StyleChangeType::Reattach);
    }
  slot.setAssignedNodesInternal(std::move(slottables));
  if (changed) slot.setNeedsStyleRecalc(StyleChangeType::Reattach);
}

void assignSlottablesForTree(Node& root) {
  // DOM §4.2.2.4 "assign slottables for a tree": every slot of root's
  // inclusive descendants, in tree order.
  std::vector<RefPtr<Element>> slots;
  if (root.isShadowRoot()) {
    for (Element* s : static_cast<ShadowRoot&>(root).slots()) slots.push_back(s);
  } else {
    for (Node* n = &root; n; n = NodeTraversal::next(*n, &root))
      if (n->isElementNode() && static_cast<Element*>(n)->isSlotElement()) slots.push_back(static_cast<Element*>(n));
  }
  for (auto& s : slots) assignSlottables(*s);
}

void assignSlot(Node& slottable) {
  // DOM §4.2.2.4 "assign a slot".
  if (Element* slot = findSlot(slottable)) assignSlottables(*slot);
}

// The incremental forms of "assign slottables" below give the same result
// as the full algorithm when only one slottable joined or left the host
// (the assigned nodes are current before the mutation), in O(1) for an
// append or a removal at either end instead of O(children).
namespace {
void slotChangedBy(Element& slot, Node& n, bool assigned) {
  signalSlotChange(slot);
  if (assigned || n.assignedSlotInternal() == &slot) {
    n.setAssignedSlotInternal(assigned ? &slot : nullptr);
    n.setNeedsStyleRecalc(StyleChangeType::Reattach);
  }
  slot.setNeedsStyleRecalc(StyleChangeType::Reattach);
}
}  // namespace

void assignInsertedSlottable(Node& slottable) {
  auto* host = static_cast<Element*>(slottable.parentNode());
  ShadowRoot* shadow = host->shadowRootForSlotting();
  if (shadow->slotAssignment() != SlotAssignmentMode::Named || slottable.assignedSlotInternal()) return assignSlot(slottable);
  Element* slot = findSlot(slottable);
  if (!slot) return;
  // Tree order: before the first following sibling assigned to the same slot.
  Node* next = slottable.nextSibling();
  while (next && next->assignedSlotInternal() != slot) next = next->nextSibling();
  std::vector<Node*>& nodes = slot->assignedNodesForUpdate();
  auto pos = next ? std::find(nodes.begin(), nodes.end(), next) : nodes.end();
  if (next && pos == nodes.end()) return assignSlottables(*slot);
  nodes.insert(pos, &slottable);
  slotChangedBy(*slot, slottable, true);
}

void unassignRemovedSlottable(Element& slot, Node& slottable) {
  std::vector<Node*>& nodes = slot.assignedNodesForUpdate();
  auto pos = !nodes.empty() && nodes.back() == &slottable ? nodes.end() - 1 : std::find(nodes.begin(), nodes.end(), &slottable);
  if (pos == nodes.end()) return assignSlottables(slot);
  nodes.erase(pos);
  slotChangedBy(slot, slottable, false);
}

void signalSlotChange(Element& slot) {
  // DOM §4.2.2.5 "signal a slot change" + "queue a mutation observer
  // microtask": observers' callbacks run first, then slotchange.
  auto& list = signalSlots();
  if (std::find(list.begin(), list.end(), &slot) == list.end()) list.push_back(&slot);
  EventLoop& loop = slot.document().eventLoop();
  if (g_slotMicrotaskLoop == &loop) return;
  g_slotMicrotaskLoop = &loop;
  loop.queueMicrotask([] {
    MutationObserver::deliverAll();
    fireSlotChangeEvents();
  });
}

void fireSlotChangeEvents() {
  // DOM §4.3.2 "notify mutation observers" steps 5-6.
  g_slotMicrotaskLoop = nullptr;
  std::vector<RefPtr<Element>> signalSet = std::move(signalSlots());
  signalSlots().clear();
  for (auto& slot : signalSet) slot->dispatchEvent(*Event::create(AtomicString("slotchange"), true, false));
}

void discardSignalSlots(Document& document, EventLoop* loop) {
  auto& list = signalSlots();
  list.erase(std::remove_if(list.begin(), list.end(), [&](const RefPtr<Element>& s) { return &s->document() == &document; }), list.end());
  if (!loop || g_slotMicrotaskLoop != loop) return;
  // The pending microtask died with this loop: requeue it for the slots of
  // other documents still waiting.
  g_slotMicrotaskLoop = nullptr;
  if (list.empty()) return;
  g_slotMicrotaskLoop = &list.front()->document().eventLoop();
  g_slotMicrotaskLoop->queueMicrotask([] {
    MutationObserver::deliverAll();
    fireSlotChangeEvents();
  });
}

}  // namespace web::dom
