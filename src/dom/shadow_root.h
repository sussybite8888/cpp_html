// ShadowRoot (DOM §4.8) and slot assignment (DOM §4.2.2.3-§4.2.2.5).
//
// The flat tree (CSS Scoping §3.1 "flattened element tree") is what style
// and layout traverse: FlatTreeTraversal in node_traversal.h walks children
// through shadow roots and assigned slots. Slot assignment follows the DOM
// algorithms eagerly (the mutation algorithms run "assign slottables" as the
// spec orders them), so a slot's assigned nodes and a slottable's assigned
// slot are always current; slotchange fires from the signal slots list in
// the mutation observer microtask, after the observers' callbacks.
#pragma once

#include "dom/document.h"
#include "dom/node.h"
#include "dom/tree_scope.h"

namespace web::dom {

class DocumentFragment : public ContainerNode {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DocumentFragment> create(Document& document);
  String nodeName() const override { return "#document-fragment"; }
  RefPtr<Node> cloneNodeSelf(Document& document) const override;
  // Template contents fragments belong to an inert document.
  bool isTemplateContent() const { return isTemplateContent_; }
  void setIsTemplateContent(bool v) { isTemplateContent_ = v; }
  // NonElementParentNode.getElementById (DOM §4.2.4), first in tree order.
  Element* getElementById(const AtomicString& id) const;
  // DOM "host" of a DocumentFragment (the template element for template
  // contents; html sets and clears it). ShadowRoot uses hostElement().
  Element* fragmentHost() const { return fragmentHost_; }
  void setFragmentHost(Element* host) { fragmentHost_ = host; }

 protected:
  DocumentFragment(Document& document, NodeType type = NodeType::DocumentFragment) : ContainerNode(document, type) {}

 private:
  bool isTemplateContent_ = false;
  Element* fragmentHost_ = nullptr;
};

class ShadowRoot final : public DocumentFragment, public TreeScope {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ShadowRoot> create(Document& document, Element& host, const ShadowRootInit& init, bool userAgent);
  ~ShadowRoot() override;
  bool isShadowRoot() const override { return true; }
  String nodeName() const override { return "#document-fragment"; }
  Element& host() const { return *host_; }
  // Null only after the host was destroyed while the root was still referenced.
  Element* hostElement() const { return host_; }
  void hostDestroyed() { host_ = nullptr; }
  ShadowRootMode mode() const { return init_.mode; }
  bool delegatesFocus() const { return init_.delegatesFocus; }
  SlotAssignmentMode slotAssignment() const { return init_.slotAssignment; }
  bool clonable() const { return init_.clonable; }
  bool serializable() const { return init_.serializable; }
  bool isUserAgent() const { return userAgent_; }
  bool isOpen() const { return init_.mode == ShadowRootMode::Open; }
  bool isDeclarative() const { return declarative_; }
  void setIsDeclarative(bool v) { declarative_ = v; }
  bool availableToElementInternals() const { return availableToInternals_; }
  void setAvailableToElementInternals(bool v) { availableToInternals_ = v; }
  using TreeScope::getElementById;
  // DocumentOrShadowRoot.activeElement (HTML §6.6.3).
  Element* activeElement() const;
  // innerHTML / setHTMLUnsafe / getHTML are implemented by the html module.

  // Slot assignment. Assignment is eager; the dirty flag only marks the
  // cached tree-order slot list for recomputation.
  void setSlotAssignmentDirty() { slotsDirty_ = true; }
  bool slotAssignmentDirty() const { return false; }
  // DOM "assign slottables for a tree" over this shadow tree.
  void recalcSlotAssignment();
  // Named slots lookup (first slot in tree order with that name).
  Element* slotForName(const AtomicString& name) const;
  // The slot a light-tree child of the host is assigned to, or null.
  Element* assignedSlotFor(const Node& slottable) const;
  // Manual assignment (slot.assign()).
  void setManualAssignment(Element& slot, std::vector<RefPtr<Node>> nodes);
  void didAddSlot(Element& slot);
  void didRemoveSlot(Element& slot);
  const std::vector<Element*>& slots() const;  // slots in tree order

  RefPtr<Node> cloneNodeSelf(Document& document) const override;
  const ScriptWrappable* wrapperOwner() const override;
  EventTarget* eventParent(Event& event) override;

 private:
  ShadowRoot(Document& document, Element& host, const ShadowRootInit& init, bool userAgent);
  friend class Node;
  friend class Document;
  void setScopeDocument(Document& d) { TreeScope::setScopeDocument(d); }
  Element* host_;
  ShadowRootInit init_;
  bool userAgent_, declarative_ = false, availableToInternals_ = false;
  mutable bool slotsDirty_ = true;
  mutable std::vector<Element*> slots_;  // in tree order (rebuilt when dirty)
};

// DOM §4.2.2.3-§4.2.2.5 slot algorithms.
Element* findSlot(const Node& slottable, bool openOnly = false);
std::vector<Node*> findSlottables(const Element& slot);
std::vector<Node*> findFlattenedSlottables(const Element& slot);
void assignSlottables(Element& slot);
void assignSlottablesForTree(Node& root);
void assignSlot(Node& slottable);
// "assign a slot" for a slottable just inserted into its host, and "assign
// slottables" for `slot` after its assigned `slottable` left the host:
// incremental, equal to the full algorithms.
void assignInsertedSlottable(Node& slottable);
void unassignRemovedSlottable(Element& slot, Node& slottable);
// DOM "signal a slot change": slotchange fires in the mutation observer
// microtask (after MutationObserver callbacks, as Chrome).
void signalSlotChange(Element& slot);
// Fires slotchange at every signal slot (the "notify mutation observers" tail).
void fireSlotChangeEvents();
// Drops the signal slots of a dying document (`loop`: its own event loop, if any).
void discardSignalSlots(Document& document, EventLoop* loop);

}  // namespace web::dom
