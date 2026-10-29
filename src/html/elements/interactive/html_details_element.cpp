// HTMLDetailsElement and the summary element (HTML §4.11.1, §4.11.2).
#include "html/elements/interactive/html_details_element.h"

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/interactive/interactive_names.h"

namespace web::html {

namespace {

bool isSummary(const dom::Node* node) {
  return node && node->isElementNode() && static_cast<const dom::Element*>(node)->isHTMLElement() &&
         static_cast<const dom::Element*>(node)->localName() == "summary";
}

HTMLDetailsElement* asDetails(dom::Node* node) {
  if (!node || !node->isElementNode() || !static_cast<dom::Element*>(node)->isHTMLElement()) return nullptr;
  return dynamic_cast<HTMLDetailsElement*>(node);
}

// The "details name group" members other than `element`, in tree order: details elements in the same tree whose
// name attribute is non-empty and equal to element's.
std::vector<HTMLDetailsElement*> otherGroupMembers(HTMLDetailsElement& element) {
  std::vector<HTMLDetailsElement*> out;
  const AtomicString& name = element.getAttribute(names::name());
  if (name.isNull() || name.isEmpty()) return out;
  dom::Node& root = *element.treeRoot();
  for (dom::Element* e = dom::ElementTraversal::firstWithin(root); e; e = dom::ElementTraversal::next(*e, &root))
    if (HTMLDetailsElement* d = e != &element ? asDetails(e) : nullptr; d && d->getAttribute(names::name()) == name)
      out.push_back(d);
  return out;
}

}  // namespace

HTMLDetailsElement::HTMLDetailsElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
HTMLDetailsElement::~HTMLDetailsElement() = default;

bool HTMLDetailsElement::isOpen() const { return hasAttribute(names::open()); }

dom::Element* HTMLDetailsElement::summaryForDetails() const {
  for (dom::Node* c = firstChild(); c; c = c->nextSibling())
    if (isSummary(c)) return static_cast<dom::Element*>(c);
  return nullptr;
}

// Blink HTMLDetailsElement::DidAddUserAgentShadowRoot: <slot id=details-summary><summary>Details</summary></slot>
// and <slot id=details-content pseudo=details-content style="display: block; content-visibility: hidden">, with
// manual slot assignment.
void HTMLDetailsElement::buildShadowTree() {
  if (summarySlot_) return;
  dom::Document& doc = document();
  dom::ShadowRoot& root = ensureUserAgentShadowRoot();
  RefPtr<dom::Element> defaultSummary = doc.createElement(dom::QualifiedName::html(AtomicString("summary")), false);
  defaultSummary->appendChildInternal(dom::Text::create(doc, "Details"));
  summarySlot_ = doc.createElement(dom::QualifiedName::html(AtomicString("slot")), false);
  summarySlot_->setAttribute(names::id(), AtomicString("details-summary"));
  summarySlot_->appendChildInternal(defaultSummary);
  root.appendChildInternal(summarySlot_);
  contentSlot_ = doc.createElement(dom::QualifiedName::html(AtomicString("slot")), false);
  contentSlot_->setAttribute(names::id(), AtomicString("details-content"));
  contentSlot_->setAttribute(names::pseudo(), AtomicString("details-content"));
  root.appendChildInternal(contentSlot_);
  updateContentVisibility();
  assignSlots();
}

void HTMLDetailsElement::assignSlots() {
  if (!summarySlot_) return;
  dom::Element* summary = summaryForDetails();
  std::vector<RefPtr<dom::Node>> summaryNodes, contentNodes;
  for (dom::Node* c = firstChild(); c; c = c->nextSibling()) {
    if (!c->isSlottable()) continue;
    (c == summary ? summaryNodes : contentNodes).emplace_back(c);
  }
  summarySlot_->assign(summaryNodes);
  contentSlot_->assign(contentNodes);
  // dom creates every UA shadow root in named slot assignment mode (Element::ensureUserAgentShadowRoot), where
  // assign() records the manual assignment without using it; apply the assignment to the slot state directly.
  if (dom::ShadowRoot* root = userAgentShadowRoot(); root && root->slotAssignment() == dom::SlotAssignmentMode::Named) {
    auto apply = [](dom::Element& slot, const std::vector<RefPtr<dom::Node>>& nodes) {
      std::vector<dom::Node*> raw;
      for (const RefPtr<dom::Node>& n : nodes) {
        raw.push_back(n.get());
        n->setAssignedSlotInternal(&slot);
      }
      slot.setAssignedNodesInternal(std::move(raw));
      slot.setNeedsStyleRecalc(dom::StyleChangeType::Reattach);
    };
    apply(*summarySlot_, summaryNodes);
    apply(*contentSlot_, contentNodes);
  }
}

// Blink HTMLDetailsElement::ParseAttribute(open): the content slot is content-visibility: hidden while closed.
void HTMLDetailsElement::updateContentVisibility() {
  if (!contentSlot_) return;
  contentSlot_->setAttribute(names::style(), AtomicString(isOpen() ? "display: block;" : "display: block; content-visibility: hidden;"));
}

// HTML §4.11.1 "the details HTML element attribute change steps".
void HTMLDetailsElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& local = mod.name.localName();
  if (local == names::name().localName()) closeThisIfGroupHasOpenElement();
  if (local != names::open().localName()) return;
  if (mod.oldValue.isNull() != mod.newValue.isNull()) {
    // The details notification task steps.
    if (mod.oldValue.isNull())
      queueToggleEventTask("closed", "open");
    else
      queueToggleEventTask("open", "closed");
    updateContentVisibility();
    if (dom::RenderingHost* rendering = document().renderingHost()) rendering->pseudoStateChanged(*this, dom::PseudoState::Open);
    if (dom::Element* summary = summaryForDetails()) summary->setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  }
  if (mod.oldValue.isNull() && !mod.newValue.isNull()) closeOtherElementsInGroup();
}

// HTML §4.11.1 "the details HTML element insertion steps".
void HTMLDetailsElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  closeThisIfGroupHasOpenElement();
}

void HTMLDetailsElement::childrenChanged(const ChildrenChange& change) {
  HTMLElement::childrenChanged(change);
  if (change.type != ChildrenChange::Type::TextChanged) assignSlots();
}

// HTML §4.11.1 "queue a details toggle event task".
void HTMLDetailsElement::queueToggleEventTask(String oldState, const String& newState) {
  static uint64_t nextTask = 0;
  if (toggleTask_) oldState = toggleOldState_;
  uint64_t id = ++nextTask;
  toggleTask_ = id;
  toggleOldState_ = oldState;
  RefPtr<HTMLDetailsElement> target(this);
  document().eventLoop().postTask(
      TaskSource::DOMManipulation,
      [target, oldState, newState, id] {
        if (target->toggleTask_ != id) return;
        target->toggleTask_ = 0;
        RefPtr<dom::ToggleEvent> event = makeRef<dom::ToggleEvent>(names::toggleEvent(), oldState, newState);
        target->dispatchEvent(*event);
      },
      &document().taskGroup());
}

// "Ensure details exclusivity by closing other elements if needed".
void HTMLDetailsElement::closeOtherElementsInGroup() {
  if (!isOpen()) return;
  RefPtr<HTMLDetailsElement> keep(this);
  for (HTMLDetailsElement* other : otherGroupMembers(*this))
    if (other->isOpen()) {
      RefPtr<HTMLDetailsElement> keepOther(other);
      other->removeAttribute(names::open());
      break;
    }
}

// "Ensure details exclusivity by closing the given element if needed".
void HTMLDetailsElement::closeThisIfGroupHasOpenElement() {
  if (!isOpen()) return;
  for (HTMLDetailsElement* other : otherGroupMembers(*this))
    if (other->isOpen()) {
      RefPtr<HTMLDetailsElement> keep(this);
      removeAttribute(names::open());
      break;
    }
}

// --- summary ------------------------------------------------------------------------------------------------------

bool HTMLSummaryElement::isSummaryForParentDetails() const {
  HTMLDetailsElement* details = asDetails(parentNode());
  return details && details->summaryForDetails() == this;
}

void HTMLSummaryElement::activationBehavior(dom::Event&) {
  // HTML §4.11.2: "If this summary element is not the summary for its parent details, then return. Let parent be
  // this summary element's parent. If the open attribute is present on parent, then remove it. Otherwise, set
  // parent's open attribute to the empty string."
  if (!isSummaryForParentDetails()) return;
  RefPtr<dom::Element> parent(parentElement());
  if (parent->hasAttribute(names::open()))
    parent->removeAttribute(names::open());
  else
    parent->setAttribute(names::open(), AtomicString::empty());
}

bool HTMLSummaryElement::supportsFocus() const { return isSummaryForParentDetails() || HTMLElement::supportsFocus(); }

int HTMLSummaryElement::tabIndex() const {
  if (!hasAttribute(dom::QualifiedName::attribute(AtomicString("tabindex"))) && isSummaryForParentDetails()) return 0;
  return HTMLElement::tabIndex();
}

}  // namespace web::html
