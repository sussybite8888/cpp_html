// DocumentFragment and ShadowRoot (DOM §4.7, §4.8).
// Owner: dom-core-shadow-custom (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
#include <algorithm>
#include "base/string_utils.h"
#include "dom/abort_controller.h"
#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/events/ui_events.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/traversal_api.h"
#include "generated/dom/attribute_names.h"

namespace web::dom {

// --- DocumentFragment / ShadowRoot --------------------------------------------------------

RefPtr<DocumentFragment> DocumentFragment::create(Document& document) { return adoptRef(new DocumentFragment(document)); }
RefPtr<Node> DocumentFragment::cloneNodeSelf(Document& document) const { return DocumentFragment::create(document); }

ShadowRoot::ShadowRoot(Document& document, Element& host, const ShadowRootInit& init, bool userAgent)
    : DocumentFragment(document), TreeScope(*this, document, &host.treeScope()), host_(&host), init_(init), userAgent_(userAgent) {
  treeScope_ = this;
}

ShadowRoot::~ShadowRoot() = default;

RefPtr<ShadowRoot> ShadowRoot::create(Document& document, Element& host, const ShadowRootInit& init, bool userAgent) {
  return adoptRef(new ShadowRoot(document, host, init, userAgent));
}

void ShadowRoot::recalcSlotAssignment() {
  slotsDirty_ = false;
  assignments_.clear();
  slots_.clear();
  for (Element* e = ElementTraversal::firstWithin(*this); e; e = ElementTraversal::next(*e, this))
    if (e->isSlotElement()) slots_.push_back(e);
  if (init_.slotAssignment == SlotAssignmentMode::Manual) {
    for (auto& [slot, nodes] : manualAssignments_)
      for (auto& n : nodes)
        if (n->parentNode() == host_) assignments_[n.get()] = slot;
    return;
  }
  for (Node* c = host_->firstChild(); c; c = c->nextSibling()) {
    AtomicString name;
    if (c->isElementNode()) name = static_cast<Element*>(c)->slotAttribute();
    else if (!c->isTextNode()) continue;
    if (name.isNull()) name = AtomicString::empty();
    if (Element* slot = slotForName(name)) assignments_[c] = slot;
  }
}

Element* ShadowRoot::slotForName(const AtomicString& name) const {
  for (Element* slot : slots_) {
    const AtomicString& slotName = slot->getAttribute(QualifiedName::attribute(attr_names::kName));
    if ((slotName.isNull() ? AtomicString::empty() : slotName) == name) return slot;
  }
  return nullptr;
}

Element* ShadowRoot::assignedSlotFor(const Node& slottable) const {
  auto it = assignments_.find(&slottable);
  return it == assignments_.end() ? nullptr : it->second;
}

void ShadowRoot::setManualAssignment(Element& slot, std::vector<RefPtr<Node>> nodes) {
  manualAssignments_[&slot] = std::move(nodes);
  slotsDirty_ = true;
}
void ShadowRoot::didAddSlot(Element&) { slotsDirty_ = true; }
void ShadowRoot::didRemoveSlot(Element& slot) {
  manualAssignments_.erase(&slot);
  slotsDirty_ = true;
}
RefPtr<Node> ShadowRoot::cloneNodeSelf(Document&) const { return nullptr; }
const ScriptWrappable* ShadowRoot::wrapperOwner() const { return host_; }
EventTarget* ShadowRoot::eventParent(Event& event) { return Node::eventParent(event); }

}  // namespace web::dom
