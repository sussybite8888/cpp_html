// Node (DOM §4.4) and the tree.
//
// Ownership: a parent holds a RefPtr to its first child; each child holds a
// RefPtr to its next sibling. Parent and previous-sibling pointers are raw.
// Removing a node from the tree releases the tree's reference; whoever
// still holds a RefPtr (JS wrapper, Range, C++ code) keeps it alive. The
// DOM tree is therefore acyclic in refcount terms. Wrapper identity and
// cycle collection are described in base/script_wrappable.h.
//
// Mutation algorithms (DOM §4.2.3 "insert", "remove", "replace",
// "adopt") are implemented here and are the ONLY way to change the tree.
// They run the hooks every other module relies on:
//   * ChildrenChanged / insertedInto / removedFrom virtuals on nodes,
//   * live collection invalidation (document tree version),
//   * Range boundary point fix-ups (Document::liveRanges),
//   * MutationObserver record queueing,
//   * custom element reactions (connected/disconnected callbacks),
//   * slot assignment and shadow tree bookkeeping,
//   * rendering invalidation through Document::renderingHost().
//
// Rendering state hangs off nodes without the dom module depending on
// style/layout: computedStyle() is an opaque shared_ptr<const
// style::ComputedStyle> and layoutObject() a raw layout::LayoutObject*
// owned by the layout tree (the layout module clears it in
// RenderingHost::nodeWillBeDestroyed).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

#include "base/atomic_string.h"
#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "dom/event_target.h"
#include "dom/qualified_name.h"

namespace web::style {
class ComputedStyle;
}
namespace web::layout {
class LayoutObject;
}

namespace web::dom {

class Attr;
class CharacterData;
class Node;
class ContainerNode;
class Document;
class DocumentFragment;
class Element;
class HTMLCollection;
class NodeList;
class ShadowRoot;
class Text;
class TreeScope;
class NodeRareData;

// ParentNode/ChildNode "(Node or DOMString)..." arguments (DOM §4.2.6).
using NodeOrString = std::variant<RefPtr<Node>, String>;

enum class NodeType : uint16_t {
  Element = 1,
  Attribute = 2,
  Text = 3,
  CDATASection = 4,
  ProcessingInstruction = 7,
  Comment = 8,
  Document = 9,
  DocumentType = 10,
  DocumentFragment = 11,
};

// Style/layout dirtiness, maintained by dom and consumed by style/layout.
enum class StyleChangeType : uint8_t {
  NoChange = 0,
  LocalChange = 1,      // this node needs recalc
  SubtreeChange = 2,    // this node and all descendants
  Reattach = 3,         // layout tree must be rebuilt for this node
};

struct GetRootNodeOptions {
  bool composed = false;
};

class Node : public EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ~Node() override;

  // --- identity ---------------------------------------------------------------
  NodeType nodeType() const { return nodeType_; }
  virtual String nodeName() const = 0;
  virtual String nodeValue() const { return String(); }
  virtual void setNodeValue(const String&, ExceptionState&) {}
  virtual String textContent() const;
  virtual void setTextContent(const String& value, ExceptionState& es);
  bool isElementNode() const { return nodeType_ == NodeType::Element; }
  bool isTextNode() const { return nodeType_ == NodeType::Text || nodeType_ == NodeType::CDATASection; }
  bool isCharacterDataNode() const { return isTextNode() || nodeType_ == NodeType::Comment || nodeType_ == NodeType::ProcessingInstruction; }
  bool isDocumentNode() const { return nodeType_ == NodeType::Document; }
  bool isDocumentFragment() const { return nodeType_ == NodeType::DocumentFragment; }
  bool isDocumentTypeNode() const { return nodeType_ == NodeType::DocumentType; }
  bool isAttributeNode() const { return nodeType_ == NodeType::Attribute; }
  virtual bool isShadowRoot() const { return false; }
  virtual bool isContainerNode() const { return false; }
  virtual bool isHTMLElement() const { return false; }
  virtual bool isSVGElement() const { return false; }
  virtual bool isMathMLElement() const { return false; }
  bool isNode() const override { return true; }

  // --- tree ---------------------------------------------------------------------
  ContainerNode* parentNode() const { return parent_; }
  Element* parentElement() const;
  Node* firstChild() const { return firstChild_.get(); }
  Node* lastChild() const { return lastChild_; }
  Node* previousSibling() const { return previous_; }
  Node* nextSibling() const { return next_.get(); }
  bool hasChildNodes() const { return firstChild_ != nullptr; }
  size_t childCount() const;
  NodeList* childNodes();  // live
  bool contains(const Node* other) const;  // inclusive descendant
  bool isDescendantOf(const Node* ancestor) const;
  bool isInclusiveAncestorOf(const Node& other) const { return contains(&other); }  // DOM §4.2: this is other or one of its ancestors
  Node* getRootNode(const GetRootNodeOptions& options = {}) const;
  // getRootNode() through the tree scope: O(1) in a document or shadow tree;
  // only a detached subtree outside any shadow tree walks to its root.
  Node* treeRoot() const;
  bool isConnected() const { return isConnected_; }
  Document& document() const { return *document_; }  // node document (never null)
  Document* ownerDocument() const;                   // null for a Document itself
  TreeScope& treeScope() const { return *treeScope_; }
  ShadowRoot* containingShadowRoot() const;
  // Shadow-including root / host (DOM §4.2.2) used by retargeting and events.
  Node* shadowIncludingRoot() const;
  // DOM §4.2.2: this is a shadow-including inclusive ancestor of `other`.
  bool isShadowIncludingInclusiveAncestorOf(const Node& other) const;
  bool isInShadowTree() const { return isInShadowTree_; }
  Element* shadowHost() const;  // for ShadowRoot nodes; else null
  uint16_t compareDocumentPosition(const Node& other) const;
  bool isEqualNode(const Node* other) const;
  bool isSameNode(const Node* other) const { return this == other; }

  // --- mutation (DOM §4.2.3) ------------------------------------------------------
  RefPtr<Node> insertBefore(RefPtr<Node> node, Node* child, ExceptionState& es);
  RefPtr<Node> appendChild(RefPtr<Node> node, ExceptionState& es);
  RefPtr<Node> replaceChild(RefPtr<Node> node, Node& child, ExceptionState& es);
  RefPtr<Node> removeChild(Node& child, ExceptionState& es);
  // Internal variants (no exceptions, no pre-insertion validity): used by the
  // parser and by code that already validated. `suppressObservers` skips
  // mutation records (DOM "insert" with suppress observers flag).
  void appendChildInternal(RefPtr<Node> node, bool suppressObservers = false);
  void insertBeforeInternal(RefPtr<Node> node, Node* child, bool suppressObservers = false);
  void removeChildInternal(Node& child, bool suppressObservers = false);
  void removeAllChildren();
  void remove();  // ChildNode.remove()
  // ChildNode mixin (DOM §4.2.8); no-ops without a parent.
  void before(std::vector<NodeOrString> nodes, ExceptionState& es);
  void after(std::vector<NodeOrString> nodes, ExceptionState& es);
  void replaceWith(std::vector<NodeOrString> nodes, ExceptionState& es);
  // DOM §4.2.3 "move" (Node.moveBefore on ParentNode): keeps the node's
  // state; throws HierarchyRequestError across shadow-including roots.
  void moveBefore(Node& node, Node* child, ExceptionState& es);
  void normalize();
  RefPtr<Node> cloneNode(bool deep, ExceptionState& es);
  RefPtr<Node> cloneNode(bool deep) {
    IgnoredExceptionState es;
    return cloneNode(deep, es);
  }
  // DOM "clone a node" given a document and subtree flag (Document.importNode).
  RefPtr<Node> cloneNodeInto(Document& document, bool subtree, ExceptionState& es) const;
  // DOM "clone a single node": subclass creates a shallow copy in `document`.
  virtual RefPtr<Node> cloneNodeSelf(Document& document) const = 0;
  // DOM "cloning steps" (template contents, input state, script flags...).
  virtual void cloningSteps(Node& copy, bool subtree) const {}
  // Replaces all children with `node` (may be null) per DOM "replace all".
  void replaceAllChildren(RefPtr<Node> node);

  // --- namespaces -------------------------------------------------------------
  String lookupPrefix(const AtomicString& namespaceURI) const;
  AtomicString lookupNamespaceURI(const AtomicString& prefix) const;
  bool isDefaultNamespace(const AtomicString& namespaceURI) const;
  String baseURI() const;

  // --- hooks for subclasses ---------------------------------------------------
  struct ChildrenChange {
    enum class Type : uint8_t { Inserted, Removed, AllRemoved, TextChanged } type;
    Node* node = nullptr;             // inserted or removed node
    Node* previousSibling = nullptr;  // siblings at the time of change
    Node* nextSibling = nullptr;
    bool byParser = false;
  };
  enum class InsertionNotificationRequest { Done, InsertionShouldCallDidNotifySubtreeInsertions };
  // Called on every node of an inserted subtree ("insertion steps"), with the
  // root of insertion. `insertedInto` runs before connected callbacks.
  virtual void insertedInto(ContainerNode& insertionPoint) {}
  virtual void removedFrom(ContainerNode& insertionPoint) {}
  virtual void childrenChanged(const ChildrenChange& change) {}
  // "post-connection steps" (HTML uses them for script, iframe, img...).
  virtual void didFinishInsertingIntoDocument() {}
  // DOM "adopting steps", after the node document changed.
  virtual void didMoveToNewDocument(Document& oldDocument) {}
  // DOM "moving steps" (moveBefore), run instead of removing/insertion steps.
  virtual void movedFrom(ContainerNode& oldParent) {}

  // --- rendering state (owned by style/layout, stored here) ------------------
  const std::shared_ptr<const style::ComputedStyle>& computedStyle() const { return computedStyle_; }
  void setComputedStyle(std::shared_ptr<const style::ComputedStyle> s) { computedStyle_ = std::move(s); }
  layout::LayoutObject* layoutObject() const { return layoutObject_; }
  void setLayoutObject(layout::LayoutObject* o) { layoutObject_ = o; }
  StyleChangeType styleChangeType() const { return styleChange_; }
  bool needsStyleRecalc() const { return styleChange_ != StyleChangeType::NoChange; }
  bool childNeedsStyleRecalc() const { return childNeedsStyleRecalc_; }
  // Marks this node dirty and propagates the child-dirty bit to ancestors;
  // notifies the rendering host so a rendering update is scheduled.
  void setNeedsStyleRecalc(StyleChangeType type = StyleChangeType::LocalChange);
  void clearNeedsStyleRecalc() {
    styleChange_ = StyleChangeType::NoChange;
  }
  void setChildNeedsStyleRecalc(bool v) { childNeedsStyleRecalc_ = v; }
  bool needsReattachLayoutTree() const { return styleChange_ == StyleChangeType::Reattach; }
  // Monotonic counter bumped by every tree mutation in the document; live
  // collections and selector caches compare against it.
  uint64_t domTreeVersion() const;

  // --- flags used across modules ----------------------------------------------
  bool hasEventTargetData() const { return hasAnyEventListeners(); }
  bool isUserActionElement() const { return userAction_; }  // hover/active/focus bits present
  bool hovered() const { return hovered_; }
  bool active() const { return active_; }
  bool focused() const { return focused_; }
  void setHovered(bool v);
  void setActive(bool v);
  void setFocused(bool v);
  bool isCustomElementCandidate() const { return customElementState_ != 0; }
  uint8_t customElementState() const { return customElementState_; }
  void setCustomElementState(uint8_t s) { customElementState_ = s; }
  // Slottable mixin (DOM §4.2.9): assignedSlot (open shadow roots only),
  // and the internal assigned slot / manual slot assignment.
  bool isSlottable() const { return isElementNode() || isTextNode(); }
  Element* assignedSlot() const;
  Element* assignedSlotInternal() const;
  void setAssignedSlotInternal(Element* slot);
  Element* manualSlotAssignment() const;
  void setManualSlotAssignment(Element* slot);
  NodeRareData* nodeRareData() const { return rareData_.get(); }
  NodeRareData& ensureNodeRareData();
  // Parser-inserted nodes skip some mutation side effects.
  bool createdByParser() const { return createdByParser_; }
  void setCreatedByParser(bool v) { createdByParser_ = v; }

  // --- EventTarget -------------------------------------------------------------
  EventTarget* eventParent(Event& event) override;
  const ScriptWrappable* wrapperOwner() const override;
  void traceJS(JSTracer& tracer) const override;

 protected:
  Node(Document& document, NodeType type);
  // Only ContainerNode subclasses may have children.
  void setFirstChild(RefPtr<Node> n) { firstChild_ = std::move(n); }
  friend class ContainerNode;
  friend class Document;
  friend class CharacterData;
  friend class Element;
  friend class TreeScope;
  friend class ShadowRoot;
  friend class NodeMutationScope;

 private:
  void setParent(ContainerNode* p) { parent_ = p; }
  // Moves this subtree into `scope` (null: detached): tree scope, connected
  // and in-shadow flags, id/name maps, nested shadow roots' parent scopes.
  void setTreeScopeRecursively(TreeScope* mapScope, TreeScope& scope, bool connected, bool inShadow);
  void linkBefore(ContainerNode& parent, RefPtr<Node> node, Node* child);
  void unlinkChild(Node& child);

  Document* document_;
  TreeScope* treeScope_;
  ContainerNode* parent_ = nullptr;
  Node* previous_ = nullptr;
  RefPtr<Node> next_;
  RefPtr<Node> firstChild_;
  Node* lastChild_ = nullptr;
  std::shared_ptr<const style::ComputedStyle> computedStyle_;
  layout::LayoutObject* layoutObject_ = nullptr;
  std::unique_ptr<NodeRareData> rareData_;
  NodeType nodeType_;
  StyleChangeType styleChange_ = StyleChangeType::NoChange;
  bool childNeedsStyleRecalc_ = false;
  bool isConnected_ = false;
  bool isInShadowTree_ = false;
  bool userAction_ = false, hovered_ = false, active_ = false, focused_ = false;
  bool createdByParser_ = false;
  uint8_t customElementState_ = 0;
};

// A node that can have children (Element, Document, DocumentFragment).
class ContainerNode : public Node {
 public:
  bool isContainerNode() const override { return true; }
  Element* firstElementChild() const;
  Element* lastElementChild() const;
  unsigned childElementCount() const;
  HTMLCollection* children();  // live
  // ParentNode mixin (DOM §4.2.6).
  void prepend(std::vector<RefPtr<Node>> nodes, ExceptionState& es);
  void append(std::vector<RefPtr<Node>> nodes, ExceptionState& es);
  void replaceChildren(std::vector<RefPtr<Node>> nodes, ExceptionState& es);
  void prepend(std::vector<NodeOrString> nodes, ExceptionState& es);
  void append(std::vector<NodeOrString> nodes, ExceptionState& es);
  void replaceChildren(std::vector<NodeOrString> nodes, ExceptionState& es);
  // DOM "convert nodes into a node" (null when `nodes` is empty).
  RefPtr<Node> convertNodesIntoNode(std::vector<NodeOrString> nodes, ExceptionState& es);
  // querySelector/querySelectorAll are implemented via Document::selectorEngine().
  Element* querySelector(const String& selectors, ExceptionState& es);
  RefPtr<NodeList> querySelectorAll(const String& selectors, ExceptionState& es);
  // getElementsBy* live collections (also on Document).
  RefPtr<HTMLCollection> getElementsByTagName(const AtomicString& qualifiedName);
  RefPtr<HTMLCollection> getElementsByTagNameNS(const AtomicString& namespaceURI, const AtomicString& localName);
  RefPtr<HTMLCollection> getElementsByClassName(const String& classNames);

  // DOM "ensure pre-insertion validity".
  bool checkPreInsertionValidity(const Node& node, const Node* child, ExceptionState& es) const;
  // DOM §4.2.3 replace step 1-6 ("ensure pre-replace validity").
  bool checkPreReplaceValidity(const Node& node, const Node& child, ExceptionState& es) const;
  // Live collection cache (same object for the same arguments while alive,
  // as Chrome): entries are weak and removed by the collection's destructor.
  RefCountedBase* cachedCollection(uint8_t type, const AtomicString& a, const AtomicString& b) const;
  void registerCachedCollection(uint8_t type, const AtomicString& a, const AtomicString& b, RefCountedBase* c);
  void unregisterCachedCollection(RefCountedBase* c);

 protected:
  ContainerNode(Document& document, NodeType type) : Node(document, type) {}
};

}  // namespace web::dom
