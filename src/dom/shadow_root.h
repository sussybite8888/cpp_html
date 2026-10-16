// ShadowRoot (DOM §4.8) and slot assignment (DOM §4.2.2.3-§4.2.2.5).
//
// The flat tree (CSS Scoping §3.1 "flattened element tree") is what style
// and layout traverse: FlatTreeTraversal in node_traversal.h walks children
// through shadow roots and assigned slots. Slot assignment is recomputed
// lazily (dirty flag set by mutations of host children / slot names) and
// fires slotchange on the signal slots list at the microtask checkpoint.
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

 protected:
  DocumentFragment(Document& document, NodeType type = NodeType::DocumentFragment) : ContainerNode(document, type) {}

 private:
  bool isTemplateContent_ = false;
};

class ShadowRoot final : public DocumentFragment, public TreeScope {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ShadowRoot> create(Document& document, Element& host, const ShadowRootInit& init, bool userAgent);
  ~ShadowRoot() override;
  bool isShadowRoot() const override { return true; }
  String nodeName() const override { return "#document-fragment"; }
  Element& host() const { return *host_; }
  ShadowRootMode mode() const { return init_.mode; }
  bool delegatesFocus() const { return init_.delegatesFocus; }
  SlotAssignmentMode slotAssignment() const { return init_.slotAssignment; }
  bool clonable() const { return init_.clonable; }
  bool serializable() const { return init_.serializable; }
  bool isUserAgent() const { return userAgent_; }
  bool isOpen() const { return init_.mode == ShadowRootMode::Open; }
  bool isDeclarative() const { return declarative_; }
  void setIsDeclarative(bool v) { declarative_ = v; }
  // innerHTML / setHTMLUnsafe / getHTML are implemented by the html module.

  // Slot assignment.
  void setSlotAssignmentDirty() { slotsDirty_ = true; }
  bool slotAssignmentDirty() const { return slotsDirty_; }
  // Recomputes assignments for all slots in this tree (DOM "assign slottables for a tree").
  void recalcSlotAssignment();
  // Named slots lookup (first slot in tree order with that name).
  Element* slotForName(const AtomicString& name) const;
  // The slot a light-tree child of the host is assigned to, or null.
  Element* assignedSlotFor(const Node& slottable) const;
  // Manual assignment (slot.assign()).
  void setManualAssignment(Element& slot, std::vector<RefPtr<Node>> nodes);
  void didAddSlot(Element& slot);
  void didRemoveSlot(Element& slot);
  const std::vector<Element*>& slots() const { return slots_; }

  RefPtr<Node> cloneNodeSelf(Document& document) const override;
  const ScriptWrappable* wrapperOwner() const override;
  EventTarget* eventParent(Event& event) override;

 private:
  ShadowRoot(Document& document, Element& host, const ShadowRootInit& init, bool userAgent);
  Element* host_;
  ShadowRootInit init_;
  bool userAgent_, declarative_ = false, slotsDirty_ = true;
  std::vector<Element*> slots_;  // in tree order
  std::unordered_map<const Node*, Element*> assignments_;
  std::unordered_map<Element*, std::vector<RefPtr<Node>>> manualAssignments_;
};

}  // namespace web::dom
