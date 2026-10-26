#include "dom/node.h"

#include <algorithm>

#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/traversal_api.h"
#include "generated/dom/attribute_names.h"
#include "generated/dom/element_names.h"

namespace web::dom {

// Per-node data most nodes never need.
class NodeRareData {
 public:
  RefPtr<ChildNodeList> childNodes;
  RefPtr<HTMLCollection> children;
  struct CachedCollection {
    uint8_t type;
    AtomicString a, b;
    RefCountedBase* object;
  };
  std::vector<CachedCollection> collections;  // weak; removed by the collection
  Element* assignedSlot = nullptr;             // DOM "assigned slot"
  Element* manualSlot = nullptr;               // DOM "manual slot assignment"
};

namespace {
// DOM §5.4 updates "each live range". A range stays registered with the document it was set in after its boundary
// nodes are adopted elsewhere (Document::liveRanges() would miss it), so the process-wide set is filtered by the
// boundary nodes' current document; both boundary points always share one root, hence one document.
template <typename F>
void forEachLiveRange(const Document& document, F&& f) {
  for (Range* r : Range::allLiveRanges())
    if (&r->startContainer()->document() == &document) f(*r);
}

// Children of a dying node are released from this list, not recursively, so
// destroying a deep tree uses constant stack (ARCHITECTURE.md §2.4).
struct NodeGraveyard {
  std::vector<RefPtr<Node>> pending;
  bool draining = false;
};
NodeGraveyard& graveyard() {
  static NodeGraveyard* g = new NodeGraveyard();
  return *g;
}

// The tree scope whose id map holds the nodes of `parent`'s tree, if any: a
// document tree (connected, not in a shadow tree) or a shadow tree.
TreeScope* mapScopeFor(const Node& n) { return n.isConnected() || n.isInShadowTree() ? &n.treeScope() : nullptr; }

bool containsSlot(const Node& root) {
  for (const Node* n = &root; n; n = NodeTraversal::next(*n, &root))
    if (n->isElementNode() && static_cast<const Element*>(n)->isSlotElement()) return true;
  return false;
}

bool isSlotWithEmptyAssignedNodesInShadowTree(const Node& n) {
  if (!n.isElementNode() || !n.isInShadowTree()) return false;
  auto& e = static_cast<const Element&>(n);
  return e.isSlotElement() && e.assignedNodesInternal().empty();
}

bool isCustom(const Node& n) { return n.isElementNode() && n.customElementState() == Element::kCustom; }

// DOM "host-including inclusive ancestor".
bool isHostIncludingInclusiveAncestor(const Node& a, const Node& b) {
  // Every node on the walk up from a connected b is connected, and a node
  // without children has no descendants: both answer without the walk.
  if (!a.isContainerNode() || (b.isConnected() && !a.isConnected())) return &a == &b;
  for (const Node* n = &b; n;) {
    if (n == &a) return true;
    if (n->parentNode()) {
      n = n->parentNode();
    } else if (n->isShadowRoot()) {
      n = static_cast<const ShadowRoot*>(n)->hostElement();
    } else if (n->isDocumentFragment()) {
      n = static_cast<const DocumentFragment*>(n)->fragmentHost();
    } else {
      n = nullptr;
    }
  }
  return false;
}

bool hasDoctypeChild(const Node& n, const Node* except = nullptr) {
  for (Node* k = n.firstChild(); k; k = k->nextSibling())
    if (k->isDocumentTypeNode() && k != except) return true;
  return false;
}
bool hasElementChild(const Node& n, const Node* except = nullptr) {
  for (Node* k = n.firstChild(); k; k = k->nextSibling())
    if (k->isElementNode() && k != except) return true;
  return false;
}
bool doctypeFollows(const Node* child) {
  for (const Node* k = child ? child->nextSibling() : nullptr; k; k = k->nextSibling())
    if (k->isDocumentTypeNode()) return true;
  return false;
}
bool elementPrecedes(const Node& child) {
  for (const Node* k = child.previousSibling(); k; k = k->previousSibling())
    if (k->isElementNode()) return true;
  return false;
}

// Shared steps 1-5 of "ensure pre-insert/pre-replace validity".
bool checkCommonValidity(const ContainerNode& parent, const Node& node, ExceptionState& es) {
  if (!parent.isDocumentNode() && !parent.isDocumentFragment() && !parent.isElementNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "This node type does not support children.");
    return false;
  }
  if (isHostIncludingInclusiveAncestor(node, parent)) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The new child element contains the parent.");
    return false;
  }
  return true;
}
bool checkNodeTypeValidity(const ContainerNode& parent, const Node& node, ExceptionState& es) {
  if (!(node.isDocumentFragment() || node.isDocumentTypeNode() || node.isElementNode() || node.isCharacterDataNode())) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Nodes of type '" + node.nodeName() + "' may not be inserted.");
    return false;
  }
  if ((node.isTextNode() && parent.isDocumentNode()) || (node.isDocumentTypeNode() && !parent.isDocumentNode())) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Nodes of type '" + node.nodeName() + "' may not be inserted here.");
    return false;
  }
  return true;
}
bool hierarchyError(ExceptionState& es, const char* message) {
  es.throwDOMException(DOMExceptionCode::HierarchyRequestError, message);
  return false;
}

std::vector<RefPtr<Node>> childrenOf(const Node& n) {
  std::vector<RefPtr<Node>> out;
  for (Node* c = n.firstChild(); c; c = c->nextSibling()) out.push_back(c);
  return out;
}

void notifyRenderingInserted(ContainerNode& parent, Node& n) {
  if (RenderingHost* rendering = parent.document().renderingHost())
    rendering->childrenChanged(parent, ChildChange{ChildChange::Type::Inserted, n.previousSibling(), n.nextSibling(), &n});
}

// Steps after the node is linked into its new parent, shared by insert (DOM
// §4.2.3 steps 7.3-7.5) and move (steps 20-22).
void runSlotStepsAfterLink(ContainerNode& parent, Node& n, bool subtreeHasSlot) {
  // The spec limits this to named assignment; Chrome also reveals a manually
  // assigned slottable when it is inserted into its host
  // (shadow-dom/imperative-slot-api.html "Assigning invalid nodes").
  if (parent.isElementNode() && static_cast<Element&>(parent).shadowRootForSlotting() && n.isSlottable()) assignInsertedSlottable(n);
  if (isSlotWithEmptyAssignedNodesInShadowTree(parent)) signalSlotChange(static_cast<Element&>(parent));
  if (subtreeHasSlot) {
    Node* root = n.getRootNode();
    if (root->isShadowRoot()) static_cast<ShadowRoot*>(root)->setSlotAssignmentDirty();
    assignSlottablesForTree(*root);
  }
}

// Steps after the node is unlinked, shared by remove (steps 9-11) and move (14-16).
void runSlotStepsAfterUnlink(ContainerNode& oldParent, Node& n, Element* oldAssignedSlot, bool subtreeHasSlot) {
  if (oldAssignedSlot) unassignRemovedSlottable(*oldAssignedSlot, n);
  if (isSlotWithEmptyAssignedNodesInShadowTree(oldParent)) signalSlotChange(static_cast<Element&>(oldParent));
  if (subtreeHasSlot) {
    Node* root = oldParent.getRootNode();
    if (root->isShadowRoot()) static_cast<ShadowRoot*>(root)->setSlotAssignmentDirty();
    assignSlottablesForTree(*root);
    assignSlottablesForTree(n);
  }
}
}  // namespace

Node::Node(Document& document, NodeType type) : document_(&document), treeScope_(&document), nodeType_(type) {
  // DOM §4.2.1: a node is connected when its shadow-including root is a
  // document, so a Document is always connected.
  isConnected_ = type == NodeType::Document;
  if (type != NodeType::Document) document.nodeCreated();  // the document's own count excludes itself
}

Node::~Node() {
  if (layoutObject_ && document_->renderingHost()) document_->renderingHost()->nodeWillBeDestroyed(*this);
  MutationObserver::nodeWillBeDestroyed(*this);
  if (rareData_) {
    // A live slot clears these pointers when it dies, so they are valid here.
    if (Element* slot = rareData_->assignedSlot) {
      std::vector<Node*>& nodes = slot->assignedNodesForUpdate();
      if (auto it = std::find(nodes.rbegin(), nodes.rend(), this); it != nodes.rend()) nodes.erase(std::next(it).base());
    }
    if (rareData_->manualSlot) setManualSlotAssignment(nullptr);
  }
  NodeGraveyard& g = graveyard();
  while (RefPtr<Node> child = std::move(firstChild_)) {
    firstChild_ = std::move(child->next_);
    child->parent_ = nullptr;
    child->previous_ = nullptr;
    // A child that survives (held elsewhere) must not point at a dying scope.
    if (child->refCount() > 1) child->setTreeScopeRecursively(nullptr, *document_, false, false);
    g.pending.push_back(std::move(child));
  }
  lastChild_ = nullptr;
  if (!g.draining) {
    g.draining = true;
    while (!g.pending.empty()) {
      RefPtr<Node> n = std::move(g.pending.back());
      g.pending.pop_back();
    }
    g.draining = false;
  }
  // Last: this may release the document's keep-alive reference (and the
  // document), so nothing that can reach the document runs after it.
  rareData_.reset();
  if (document_ != this) document_->nodeDestroyed();
}

NodeRareData& Node::ensureNodeRareData() {
  if (!rareData_) rareData_ = std::make_unique<NodeRareData>();
  return *rareData_;
}

Element* Node::parentElement() const { return parent_ && parent_->isElementNode() ? static_cast<Element*>(parent_) : nullptr; }

size_t Node::childCount() const {
  size_t n = 0;
  for (Node* c = firstChild(); c; c = c->nextSibling()) ++n;
  return n;
}

NodeList* Node::childNodes() {
  // [SameObject]: one list per node, held by the node; it points back raw.
  NodeRareData& rd = ensureNodeRareData();
  if (!rd.childNodes) {
    if (!isContainerNode()) {
      static StaticNodeList* empty = StaticNodeList::create({}).release();
      return empty;
    }
    rd.childNodes = makeRef<ChildNodeList>(static_cast<ContainerNode&>(*this));
  }
  return rd.childNodes.get();
}

bool Node::contains(const Node* other) const {
  for (const Node* n = other; n; n = n->parentNode())
    if (n == this) return true;
  return false;
}

bool Node::isDescendantOf(const Node* ancestor) const { return ancestor && ancestor != this && ancestor->contains(this); }

Node* Node::getRootNode(const GetRootNodeOptions& options) const {
  // DOM §4.4 getRootNode(): the root, or the shadow-including root.
  const Node* n = this;
  while (true) {
    if (n->parentNode()) {
      n = n->parentNode();
    } else if (options.composed && n->isShadowRoot() && static_cast<const ShadowRoot*>(n)->hostElement()) {
      n = static_cast<const ShadowRoot*>(n)->hostElement();
    } else {
      break;
    }
  }
  return const_cast<Node*>(n);
}

Node* Node::shadowIncludingRoot() const { return getRootNode(GetRootNodeOptions{true}); }

Node* Node::treeRoot() const {
  if (isInShadowTree_) return &treeScope_->rootNode();
  if (isConnected_) return document_;
  return getRootNode();
}

bool Node::isShadowIncludingInclusiveAncestorOf(const Node& other) const {
  if (!parentNode()) {
    // A root is one of the roots on other's chain of shadow hosts: O(depth
    // of shadow nesting) instead of O(depth of other).
    for (const Node* r = other.treeRoot(); r;) {
      if (r == this) return true;
      const Element* host = r->shadowHost();
      r = host ? host->treeRoot() : nullptr;
    }
    return false;
  }
  for (const Node* n = &other; n; n = n->parentNode() ? n->parentNode() : n->shadowHost())
    if (n == this) return true;
  return false;
}

ShadowRoot* Node::containingShadowRoot() const {
  Node* root = getRootNode();
  return root->isShadowRoot() ? static_cast<ShadowRoot*>(root) : nullptr;
}

Element* Node::shadowHost() const { return isShadowRoot() ? static_cast<const ShadowRoot*>(this)->hostElement() : nullptr; }

Document* Node::ownerDocument() const { return isDocumentNode() ? nullptr : document_; }

uint16_t Node::compareDocumentPosition(const Node& other) const {
  // DOM §4.4 compareDocumentPosition().
  enum : uint16_t { kDisconnected = 1, kPreceding = 2, kFollowing = 4, kContains = 8, kContainedBy = 16, kImplementationSpecific = 32 };
  if (this == &other) return 0;
  const Node* node1 = &other;
  const Node* node2 = this;
  const Attr* attr1 = nullptr;
  const Attr* attr2 = nullptr;
  if (node1->isAttributeNode()) {
    attr1 = static_cast<const Attr*>(node1);
    node1 = attr1->ownerElement();
  }
  if (node2->isAttributeNode()) {
    attr2 = static_cast<const Attr*>(node2);
    node2 = attr2->ownerElement();
    if (attr1 && node1 && node2 == node1) {
      for (const Attribute& a : static_cast<const Element*>(node2)->attributes()) {
        if (a.name == attr1->qualifiedName()) return kImplementationSpecific | kPreceding;
        if (a.name == attr2->qualifiedName()) return kImplementationSpecific | kFollowing;
      }
    }
  }
  if (!node1 || !node2 || node1->getRootNode() != node2->getRootNode())
    return kDisconnected | kImplementationSpecific | (node1 < node2 ? kPreceding : kFollowing);
  if ((node1 != node2 && node1->contains(node2) && !attr1) || (node1 == node2 && attr2)) return kContains | kPreceding;
  if ((node1 != node2 && node2->contains(node1) && !attr2) || (node1 == node2 && attr1)) return kContainedBy | kFollowing;
  return NodeTraversal::precedes(*node1, *node2) ? kPreceding : kFollowing;
}

bool Node::isEqualNode(const Node* other) const {
  // DOM §4.4 "equals".
  if (!other || other->nodeType() != nodeType()) return false;
  switch (nodeType()) {
    case NodeType::Element: {
      const Element& a = static_cast<const Element&>(*this);
      const Element& b = static_cast<const Element&>(*other);
      if (!(a.tagQName() == b.tagQName()) || a.prefix() != b.prefix() || a.attributeCount() != b.attributeCount()) return false;
      for (const Attribute& attr : a.attributes()) {
        const AtomicString& v = b.getAttribute(attr.name);
        if (v.isNull() || v != attr.value) return false;
      }
      break;
    }
    case NodeType::DocumentType: {
      auto& a = static_cast<const DocumentType&>(*this);
      auto& b = static_cast<const DocumentType&>(*other);
      if (a.name() != b.name() || a.publicId() != b.publicId() || a.systemId() != b.systemId()) return false;
      break;
    }
    case NodeType::Attribute: {
      auto& a = static_cast<const Attr&>(*this);
      auto& b = static_cast<const Attr&>(*other);
      if (!(a.qualifiedName() == b.qualifiedName()) || a.value() != b.value()) return false;
      break;
    }
    case NodeType::Text:
    case NodeType::CDATASection:
    case NodeType::Comment:
    case NodeType::ProcessingInstruction:
      if (nodeValue() != other->nodeValue() || nodeName() != other->nodeName()) return false;
      break;
    default: break;
  }
  if (childCount() != other->childCount()) return false;
  for (Node *a = firstChild(), *b = other->firstChild(); a; a = a->nextSibling(), b = b->nextSibling())
    if (!a->isEqualNode(b)) return false;
  return true;
}

String Node::textContent() const {
  // DOM §4.4 textContent: the descendant text content for elements and
  // fragments; documents and doctypes return null.
  if (isDocumentNode() || isDocumentTypeNode()) return String();
  StringBuilder sb;
  for (Node* n = NodeTraversal::next(*this, this); n; n = NodeTraversal::next(*n, this))
    if (n->isTextNode()) sb.append(static_cast<const CharacterData*>(n)->data());
  return sb.releaseString();
}

void Node::setTextContent(const String& value, ExceptionState&) {
  // DOM "string replace all".
  if (isDocumentNode() || isDocumentTypeNode()) return;
  RefPtr<Node> text = value.isEmpty() ? nullptr : RefPtr<Node>(Text::create(document(), value));
  replaceAllChildren(std::move(text));
}

void Node::replaceAllChildren(RefPtr<Node> node) {
  // DOM §4.2.3 "replace all".
  if (node) document().adoptNodeInternal(*node);
  std::vector<RefPtr<Node>> removed = childrenOf(*this);
  std::vector<RefPtr<Node>> added;
  if (node && node->isDocumentFragment())
    added = childrenOf(*node);
  else if (node)
    added.push_back(node);
  for (auto& c : removed)
    if (c->parentNode() == this) removeChildInternal(*c, true);
  if (node) insertBeforeInternal(std::move(node), nullptr, true);
  if (!removed.empty() || !added.empty()) MutationObserver::queueChildListRecord(*this, std::move(added), std::move(removed), nullptr, nullptr);
}

// --- mutation -------------------------------------------------------------------------

bool ContainerNode::checkPreInsertionValidity(const Node& node, const Node* child, ExceptionState& es) const {
  // DOM §4.2.3 "ensure pre-insert validity".
  if (!checkCommonValidity(*this, node, es)) return false;
  if (child && child->parentNode() != this) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The node before which the new node is to be inserted is not a child of this node.");
    return false;
  }
  if (!checkNodeTypeValidity(*this, node, es)) return false;
  if (!isDocumentNode()) return true;
  bool childIsDoctype = child && child->isDocumentTypeNode();
  if (node.isDocumentFragment()) {
    int elements = 0;
    for (Node* k = node.firstChild(); k; k = k->nextSibling()) {
      elements += k->isElementNode();
      if (k->isTextNode()) return hierarchyError(es, "Text nodes may not be inserted into a document.");
    }
    if (elements > 1) return hierarchyError(es, "Only one element on document allowed.");
    if (elements == 1 && (hasElementChild(*this) || childIsDoctype || doctypeFollows(child)))
      return hierarchyError(es, "Only one element on document allowed.");
  } else if (node.isElementNode()) {
    if (hasElementChild(*this) || childIsDoctype || doctypeFollows(child)) return hierarchyError(es, "Only one element on document allowed.");
  } else if (node.isDocumentTypeNode()) {
    if (hasDoctypeChild(*this) || (child && elementPrecedes(*child)) || (!child && hasElementChild(*this)))
      return hierarchyError(es, "Only one doctype on document allowed.");
  }
  return true;
}

bool ContainerNode::checkPreReplaceValidity(const Node& node, const Node& child, ExceptionState& es) const {
  // DOM §4.2.3 "replace" steps 1-6.
  if (!checkCommonValidity(*this, node, es)) return false;
  if (child.parentNode() != this) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The node to be replaced is not a child of this node.");
    return false;
  }
  if (!checkNodeTypeValidity(*this, node, es)) return false;
  if (!isDocumentNode()) return true;
  if (node.isDocumentFragment()) {
    int elements = 0;
    for (Node* k = node.firstChild(); k; k = k->nextSibling()) {
      elements += k->isElementNode();
      if (k->isTextNode()) return hierarchyError(es, "Text nodes may not be inserted into a document.");
    }
    if (elements > 1) return hierarchyError(es, "Only one element on document allowed.");
    if (elements == 1 && (hasElementChild(*this, &child) || doctypeFollows(&child))) return hierarchyError(es, "Only one element on document allowed.");
  } else if (node.isElementNode()) {
    if (hasElementChild(*this, &child) || doctypeFollows(&child)) return hierarchyError(es, "Only one element on document allowed.");
  } else if (node.isDocumentTypeNode()) {
    if (hasDoctypeChild(*this, &child) || elementPrecedes(child)) return hierarchyError(es, "Only one doctype on document allowed.");
  }
  return true;
}

RefPtr<Node> Node::insertBefore(RefPtr<Node> node, Node* child, ExceptionState& es) {
  // DOM §4.2.3 "pre-insert".
  if (!node) {
    es.throwTypeError("parameter 1 is not of type 'Node'.");
    return nullptr;
  }
  if (!isContainerNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "This node type does not support children.");
    return nullptr;
  }
  if (!static_cast<ContainerNode&>(*this).checkPreInsertionValidity(*node, child, es)) return nullptr;
  Node* referenceChild = child;
  if (referenceChild == node.get()) referenceChild = node->nextSibling();
  RefPtr<Node> keepReference(referenceChild);
  insertBeforeInternal(node, referenceChild, false);
  return node;
}

RefPtr<Node> Node::appendChild(RefPtr<Node> node, ExceptionState& es) { return insertBefore(std::move(node), nullptr, es); }

RefPtr<Node> Node::replaceChild(RefPtr<Node> node, Node& child, ExceptionState& es) {
  // DOM §4.2.3 "replace".
  if (!node) {
    es.throwTypeError("parameter 1 is not of type 'Node'.");
    return nullptr;
  }
  if (!isContainerNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "This node type does not support children.");
    return nullptr;
  }
  if (!static_cast<ContainerNode&>(*this).checkPreReplaceValidity(*node, child, es)) return nullptr;
  RefPtr<Node> keepChild(&child);
  RefPtr<Node> referenceChild = child.nextSibling();
  if (referenceChild == node) referenceChild = node->nextSibling();
  RefPtr<Node> previousSibling = child.previousSibling();
  if (previousSibling == node) previousSibling = node->previousSibling();
  document().adoptNodeInternal(*node);
  std::vector<RefPtr<Node>> removed;
  if (child.parentNode()) {
    removed.push_back(keepChild);
    child.parentNode()->removeChildInternal(child, true);
  }
  std::vector<RefPtr<Node>> nodes = node->isDocumentFragment() ? childrenOf(*node) : std::vector<RefPtr<Node>>{node};
  insertBeforeInternal(node, referenceChild.get(), true);
  MutationObserver::queueChildListRecord(*this, std::move(nodes), std::move(removed), previousSibling.get(), referenceChild.get());
  return keepChild;
}

RefPtr<Node> Node::removeChild(Node& child, ExceptionState& es) {
  // DOM §4.2.3 "pre-remove".
  if (child.parentNode() != this) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The node to be removed is not a child of this node.");
    return nullptr;
  }
  RefPtr<Node> keep(&child);
  removeChildInternal(child, false);
  return keep;
}

void Node::remove() {
  // ChildNode.remove() (DOM §4.2.8).
  if (parent_) parent_->removeChildInternal(*this, false);
}

void Node::appendChildInternal(RefPtr<Node> node, bool suppressObservers) { insertBeforeInternal(std::move(node), nullptr, suppressObservers); }

void Node::linkBefore(ContainerNode& parent, RefPtr<Node> n, Node* child) {
  n->parent_ = &parent;
  if (child) {
    Node* prev = child->previous_;
    n->previous_ = prev;
    n->next_ = RefPtr<Node>(child);
    child->previous_ = n.get();
    if (prev)
      prev->next_ = std::move(n);
    else
      parent.firstChild_ = std::move(n);
  } else {
    Node* last = parent.lastChild_;
    n->previous_ = last;
    n->next_ = nullptr;
    parent.lastChild_ = n.get();
    if (last)
      last->next_ = std::move(n);
    else
      parent.firstChild_ = std::move(n);
  }
}

void Node::unlinkChild(Node& child) {
  RefPtr<Node> keep(&child);
  Node* oldPrevious = child.previous_;
  Node* oldNext = child.next_.get();
  if (oldPrevious)
    oldPrevious->next_ = std::move(child.next_);
  else
    firstChild_ = std::move(child.next_);
  if (oldNext)
    oldNext->previous_ = oldPrevious;
  else
    lastChild_ = oldPrevious;
  child.parent_ = nullptr;
  child.previous_ = nullptr;
  child.next_ = nullptr;
}

void Node::insertBeforeInternal(RefPtr<Node> node, Node* child, bool suppressObservers) {
  // DOM §4.2.3 "insert".
  auto* parent = static_cast<ContainerNode*>(this);
  RefPtr<Node> protect(this);
  std::vector<RefPtr<Node>> nodes = node->isDocumentFragment() ? childrenOf(*node) : std::vector<RefPtr<Node>>{node};
  if (nodes.empty()) return;
  if (node->isDocumentFragment()) {
    for (auto& c : nodes) node->removeChildInternal(*c, true);
    MutationObserver::queueChildListRecord(*node, {}, nodes, nullptr, nullptr);
  }
  RefPtr<Node> keepChild(child);
  // Deliberate deviation (Chrome's ContainerNode::InsertBefore, CollectChildrenAndRemoveFromOldParent): a node
  // that has a parent is removed from it before the live-range insert steps, so `child`'s index and the ranges
  // the removal adjusted are those of the tree after the removal. The spec removes in step 7.1 (adopt) after them,
  // which leaves a boundary point between the old and new positions off by one.
  if (!node->isDocumentFragment())
    if (ContainerNode* oldParent = node->parentNode()) oldParent->removeChildInternal(*node, false);
  if (child && child->parentNode() != this) child = nullptr;  // defensive: script cannot run here
  if (child && !Range::allLiveRanges().empty()) {
    unsigned index = NodeTraversal::index(*child);
    forEachLiveRange(document(), [&](Range& r) { r.didInsertNode(*this, index, static_cast<unsigned>(nodes.size())); });
  }
  RefPtr<Node> previousSibling = child ? child->previousSibling() : lastChild();
  bool inShadow = isInShadowTree_ || isShadowRoot();
  for (auto& n : nodes) {
    document().adoptNodeInternal(*n);  // step 7.1 (also removes n from its old parent)
    if (child && child->parentNode() != this) child = nullptr;  // defensive: script cannot run here
    linkBefore(*parent, n, child);
    n->setTreeScopeRecursively(nullptr, treeScope(), isConnected_, inShadow);
    document().incrementTreeVersion();
    // The subtree's root changed (§6.3); js re-homes wrappers at its next safe point.
    web::notifyWrapperOwnerChanged(*n);
    bool subtreeHasSlot = containsSlot(*n);
    runSlotStepsAfterLink(*parent, *n, subtreeHasSlot);
    // Step 7.7: insertion steps and custom element reactions in
    // shadow-including tree order.
    for (Node* d = n.get(); d; d = ShadowIncludingTraversal::next(*d, n.get())) {
      if (d->isShadowRoot()) web::notifyWrapperOwnerChanged(*d);  // a host's root changed
      d->insertedInto(*parent);
      if (d->isConnected_ && d->isElementNode()) {
        auto& e = static_cast<Element&>(*d);
        if (isCustom(e))
          CustomElementReactionQueue::enqueueCallbackReaction(e, "connectedCallback", std::vector<CustomElementCallbackArg>{});
        else
          tryToUpgradeElement(e);
      }
    }
    n->setNeedsStyleRecalc(StyleChangeType::SubtreeChange);
  }
  if (!suppressObservers) MutationObserver::queueChildListRecord(*this, nodes, {}, previousSibling.get(), child);
  // Step 9: children changed steps (per inserted node, with its siblings).
  for (auto& n : nodes) {
    if (n->parentNode() != this) continue;
    childrenChanged(ChildrenChange{ChildrenChange::Type::Inserted, n.get(), n->previousSibling(), n->nextSibling(), n->createdByParser()});
    notifyRenderingInserted(*parent, *n);
  }
  setNeedsStyleRecalc(StyleChangeType::LocalChange);
  // Step 10: post-connection steps for the connected shadow-including inclusive descendants.
  std::vector<RefPtr<Node>> connected;
  for (auto& n : nodes)
    if (n->isConnected_)
      for (Node* d = n.get(); d; d = ShadowIncludingTraversal::next(*d, n.get())) connected.push_back(d);
  for (auto& d : connected)
    if (d->isConnected_) d->didFinishInsertingIntoDocument();
}

void Node::removeChildInternal(Node& child, bool suppressObservers) {
  // DOM §4.2.3 "remove".
  if (child.parent_ != this) return;
  RefPtr<Node> keep(&child);
  RefPtr<Node> protect(refCount() ? this : nullptr);  // not while ~Document empties itself
  auto* parent = static_cast<ContainerNode*>(this);
  // Rendering is told first, while the parent is still set (style walks
  // `:has()` ancestors and siblings, layout detaches synchronously).
  if (RenderingHost* rendering = document().renderingHost()) rendering->nodeWillBeRemoved(child);
  forEachLiveRange(document(), [&](Range& r) { r.nodeWillBeRemoved(child); });  // live range pre-remove steps
  child.document().forEachNodeIterator([&](NodeIterator& it) { it.nodeWillBeRemoved(child); });
  RefPtr<Node> oldPrevious = child.previous_;
  RefPtr<Node> oldNext = child.next_;
  Element* oldAssignedSlot = child.assignedSlotInternal();
  bool subtreeHasSlot = containsSlot(child);
  TreeScope* oldMap = mapScopeFor(child);
  unlinkChild(child);
  child.setTreeScopeRecursively(oldMap, document(), false, false);
  document().incrementTreeVersion();
  web::notifyWrapperOwnerChanged(child);  // the removed subtree is now its own root (§6.3)
  runSlotStepsAfterUnlink(*parent, child, oldAssignedSlot, subtreeHasSlot);
  // Steps 12-15: removing steps and disconnected reactions.
  bool parentConnected = isConnected_;
  for (Node* d = &child; d; d = ShadowIncludingTraversal::next(*d, &child)) {
    if (d->isShadowRoot()) web::notifyWrapperOwnerChanged(*d);
    d->removedFrom(*parent);
    if (parentConnected && isCustom(*d))
      CustomElementReactionQueue::enqueueCallbackReaction(static_cast<Element&>(*d), "disconnectedCallback",
                                                          std::vector<CustomElementCallbackArg>{});
  }
  if (RenderingHost* rendering = document().renderingHost()) rendering->subtreeRemoved(child);
  if (!suppressObservers) MutationObserver::queueChildListRecord(*this, {}, {keep}, oldPrevious.get(), oldNext.get());
  childrenChanged(ChildrenChange{ChildrenChange::Type::Removed, &child, oldPrevious.get(), oldNext.get(), false});
  if (RenderingHost* rendering = document().renderingHost())
    rendering->childrenChanged(*parent, ChildChange{ChildChange::Type::Removed, oldPrevious.get(), oldNext.get(), &child});
  setNeedsStyleRecalc(StyleChangeType::LocalChange);
}

void Node::removeAllChildren() {
  // Removes every child in tree order (each removal queues its record).
  while (Node* c = firstChild()) removeChildInternal(*c, false);
}

void Node::moveBefore(Node& node, Node* child, ExceptionState& es) {
  // DOM §4.2.3 moveBefore() and "move".
  if (!isContainerNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "This node type does not support children.");
    return;
  }
  auto* newParent = static_cast<ContainerNode*>(this);
  Node* referenceChild = child == &node ? node.nextSibling() : child;
  if (shadowIncludingRoot() != node.shadowIncludingRoot()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The node to be moved and the new parent are in different trees.");
    return;
  }
  if (isHostIncludingInclusiveAncestor(node, *newParent)) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The new child element contains the parent.");
    return;
  }
  if (referenceChild && referenceChild->parentNode() != this) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The node before which the new node is to be moved is not a child of this node.");
    return;
  }
  if (!node.isElementNode() && !node.isCharacterDataNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Only elements and character data can be moved.");
    return;
  }
  if (node.isTextNode() && isDocumentNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Text nodes may not be moved into a document.");
    return;
  }
  if (isDocumentNode() && node.isElementNode() &&
      (hasElementChild(*this) || (referenceChild && referenceChild->isDocumentTypeNode()) || doctypeFollows(referenceChild))) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Only one element on document allowed.");
    return;
  }
  ContainerNode* oldParent = node.parentNode();
  if (!oldParent) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The node to be moved has no parent.");
    return;
  }
  RefPtr<Node> keep(&node), keepOld(oldParent), keepRef(referenceChild), protect(this);
  if (RenderingHost* rendering = document().renderingHost()) rendering->nodeWillBeRemoved(node);
  forEachLiveRange(document(), [&](Range& r) { r.nodeWillBeRemoved(node); });
  document().forEachNodeIterator([&](NodeIterator& it) { it.nodeWillBeRemoved(node); });
  RefPtr<Node> oldPrevious = node.previous_, oldNext = node.next_;
  Element* oldAssignedSlot = node.assignedSlotInternal();
  bool subtreeHasSlot = containsSlot(node);
  TreeScope* oldMap = mapScopeFor(node);
  oldParent->unlinkChild(node);
  node.setTreeScopeRecursively(oldMap, document(), false, false);
  runSlotStepsAfterUnlink(*oldParent, node, oldAssignedSlot, subtreeHasSlot);
  if (RenderingHost* rendering = document().renderingHost()) {
    rendering->subtreeRemoved(node);
    rendering->childrenChanged(*oldParent, ChildChange{ChildChange::Type::Removed, oldPrevious.get(), oldNext.get(), &node});
  }
  if (referenceChild && !Range::allLiveRanges().empty()) {
    unsigned index = NodeTraversal::index(*referenceChild);
    forEachLiveRange(document(), [&](Range& r) { r.didInsertNode(*this, index, 1); });
  }
  RefPtr<Node> newPrevious = referenceChild ? referenceChild->previousSibling() : lastChild();
  linkBefore(*newParent, keep, referenceChild);
  node.setTreeScopeRecursively(nullptr, treeScope(), isConnected_, isInShadowTree_ || isShadowRoot());
  document().incrementTreeVersion();
  web::notifyWrapperOwnerChanged(node);
  runSlotStepsAfterLink(*newParent, node, subtreeHasSlot);
  for (Node* d = &node; d; d = ShadowIncludingTraversal::next(*d, &node)) {
    d->movedFrom(*oldParent);
    if (isCustom(*d) && isConnected_)
      CustomElementReactionQueue::enqueueCallbackReaction(static_cast<Element&>(*d), "connectedMoveCallback",
                                                          std::vector<CustomElementCallbackArg>{});
  }
  MutationObserver::queueChildListRecord(*oldParent, {}, {keep}, oldPrevious.get(), oldNext.get());
  MutationObserver::queueChildListRecord(*this, {keep}, {}, newPrevious.get(), referenceChild);
  oldParent->childrenChanged(ChildrenChange{ChildrenChange::Type::Removed, &node, oldPrevious.get(), oldNext.get(), false});
  childrenChanged(ChildrenChange{ChildrenChange::Type::Inserted, &node, node.previousSibling(), node.nextSibling(), false});
  notifyRenderingInserted(*newParent, node);
  oldParent->setNeedsStyleRecalc(StyleChangeType::LocalChange);
  setNeedsStyleRecalc(StyleChangeType::LocalChange);
  node.setNeedsStyleRecalc(StyleChangeType::SubtreeChange);
}

void Node::setTreeScopeRecursively(TreeScope* oldMap, TreeScope& scope, bool connected, bool inShadow) {
  // Light-tree inclusive descendants move to `scope`; shadow trees keep their
  // own scope (their root does not change) but follow the connected flag.
  TreeScope* newMap = (connected || inShadow) ? &scope : nullptr;
  for (Node* n = this; n; n = NodeTraversal::next(*n, this)) {
    if (n->isElementNode()) {
      auto* e = static_cast<Element*>(n);
      if (oldMap != newMap) {
        const AtomicString& name = e->getAttribute(QualifiedName::attribute(attr_names::kName));
        if (oldMap && e->hasID()) oldMap->removeElementById(e->idAttribute(), *e);
        if (oldMap && !name.isEmpty()) oldMap->removeElementByName(name, *e);
        if (newMap && e->hasID()) newMap->addElementById(e->idAttribute(), *e);
        if (newMap && !name.isEmpty()) newMap->addElementByName(name, *e);
      }
      for (ShadowRoot* root : {e->authorShadowRoot(), e->userAgentShadowRoot()}) {
        if (!root) continue;
        root->setParentTreeScope(&scope);
        for (Node* s = root; s; s = ShadowIncludingTraversal::next(*s, root)) s->isConnected_ = connected;
      }
    }
    n->treeScope_ = &scope;
    n->isConnected_ = connected;
    n->isInShadowTree_ = inShadow;
  }
}

void Node::normalize() {
  // DOM §4.4 normalize().
  RefPtr<Node> protect(this);
  for (Node* n = NodeTraversal::next(*this, this); n;) {
    if (n->nodeType() != NodeType::Text) {
      n = NodeTraversal::next(*n, this);
      continue;
    }
    RefPtr<Text> node(static_cast<Text*>(n));
    unsigned length = node->length();
    if (length == 0) {
      Node* next = NodeTraversal::nextSkippingChildren(*node, this);
      node->remove();
      n = next;
      continue;
    }
    StringBuilder data;
    std::vector<RefPtr<Text>> siblings;
    for (Node* s = node->nextSibling(); s && s->nodeType() == NodeType::Text; s = s->nextSibling()) {
      siblings.push_back(static_cast<Text*>(s));
      data.append(static_cast<Text*>(s)->data());
    }
    if (!siblings.empty()) {
      IgnoredExceptionState es;
      node->replaceData(length, 0, data.releaseString(), es);
      for (auto& current : siblings) {
        ContainerNode* parent = current->parentNode();
        unsigned index = NodeTraversal::index(*current);
        forEachLiveRange(document(), [&](Range& r) {
          r.didMergeText(*current, *node, length);
          if (r.startContainer() == parent && r.startOffset() == index) r.setStartInternal(*node, length);
          if (r.endContainer() == parent && r.endOffset() == index) r.setEndInternal(*node, length);
        });
        length += current->length();
      }
      for (auto& current : siblings) current->remove();
    }
    n = NodeTraversal::nextSkippingChildren(*node, this);
  }
}

RefPtr<Node> Node::cloneNode(bool deep, ExceptionState& es) {
  // DOM §4.4 cloneNode(): shadow roots throw NotSupportedError.
  if (isShadowRoot()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "ShadowRoot nodes are not clonable.");
    return nullptr;
  }
  return cloneNodeInto(isDocumentNode() ? static_cast<Document&>(*this) : document(), deep, es);
}

RefPtr<Node> Node::cloneNodeInto(Document& document, bool subtree, ExceptionState& es) const {
  // DOM §4.4 "clone a node", iterative over the subtree. A work item clones
  // `node` into `parent`, or (attachShadowOf) attaches the copy of a clonable
  // shadow root after the host's light children were cloned (step 6).
  struct Work {
    const Node* node;
    RefPtr<Node> parent;
    bool deep;
    bool attachShadowOf = false;
  };
  RefPtr<Node> result;
  std::vector<Work> work{{this, nullptr, subtree}};
  auto pushChildren = [&](const Node& from, const RefPtr<Node>& into, bool deep) {
    size_t at = work.size();
    for (Node* c = from.firstChild(); c; c = c->nextSibling()) work.push_back({c, into, deep});
    std::reverse(work.begin() + static_cast<long>(at), work.end());
  };
  while (!work.empty()) {
    Work item = std::move(work.back());
    work.pop_back();
    if (item.attachShadowOf) {
      ShadowRoot* root = static_cast<const Element*>(item.node)->authorShadowRoot();
      ShadowRootInit init{root->mode(), root->delegatesFocus(), root->slotAssignment(), true, root->serializable()};
      ShadowRoot* newRoot = static_cast<Element&>(*item.parent).attachShadowRoot(init, false, es);
      if (!newRoot) return nullptr;
      newRoot->setIsDeclarative(root->isDeclarative());
      pushChildren(*root, newRoot, true);
      continue;
    }
    const Node* node = item.node;
    RefPtr<Node> copy = node->cloneNodeSelf(item.parent ? item.parent->document() : document);
    if (!copy) continue;
    node->cloningSteps(*copy, item.deep);
    // "Append copy to parent": a clone of a valid tree is valid, so the
    // pre-insert checks (O(depth) each) are skipped.
    if (item.parent)
      item.parent->appendChildInternal(copy);
    else
      result = copy;
    if (node->isElementNode() && copy->isElementNode()) {
      ShadowRoot* root = static_cast<const Element*>(node)->authorShadowRoot();
      if (root && root->clonable()) work.push_back({node, copy, true, true});
    }
    if (item.deep) pushChildren(*node, copy, true);
  }
  return result;
}

// --- namespaces ----------------------------------------------------------------------

namespace {
const Element* namespaceContextElement(const Node& n) {
  // DOM §4.4 "locate a namespace" / "locate a namespace prefix" dispatch.
  switch (n.nodeType()) {
    case NodeType::Element: return static_cast<const Element*>(&n);
    case NodeType::Document: return static_cast<const Document&>(n).documentElement();
    case NodeType::DocumentType:
    case NodeType::DocumentFragment: return nullptr;
    case NodeType::Attribute: return static_cast<const Attr&>(n).ownerElement();
    default: return n.parentElement();
  }
}
}  // namespace

String Node::lookupPrefix(const AtomicString& namespaceURI) const {
  // DOM §4.4 lookupPrefix() / "locate a namespace prefix".
  if (namespaceURI.isEmpty()) return String();
  for (const Element* e = namespaceContextElement(*this); e; e = e->parentElement()) {
    if (e->namespaceURI() == namespaceURI && !e->prefix().isNull()) return e->prefix();
    for (const Attribute& a : e->attributes())
      if (a.name.prefix() == "xmlns" && a.value == namespaceURI) return a.name.localName();
  }
  return String();
}

AtomicString Node::lookupNamespaceURI(const AtomicString& prefixIn) const {
  // DOM §4.4 lookupNamespaceURI() / "locate a namespace".
  AtomicString prefix = prefixIn.isEmpty() ? AtomicString::null() : prefixIn;
  const Element* e = namespaceContextElement(*this);
  if (!e) return AtomicString::null();
  if (prefix == "xml") return ns_names::kXML;
  if (prefix == "xmlns") return ns_names::kXMLNS;
  for (; e; e = e->parentElement()) {
    if (!e->namespaceURI().isNull() && e->prefix() == prefix) return e->namespaceURI();
    for (const Attribute& a : e->attributes()) {
      if (a.name.namespaceURI() != ns_names::kXMLNS) continue;
      if ((a.name.prefix() == "xmlns" && a.name.localName() == prefix) || (prefix.isNull() && a.name.prefix().isNull() && a.name.localName() == "xmlns"))
        return a.value.isEmpty() ? AtomicString::null() : a.value;
    }
  }
  return AtomicString::null();
}

bool Node::isDefaultNamespace(const AtomicString& namespaceURI) const {
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  return lookupNamespaceURI(AtomicString::null()) == ns;
}

String Node::baseURI() const { return document().baseURL().toString(); }

// --- slottables -------------------------------------------------------------------------

Element* Node::assignedSlot() const { return isSlottable() ? findSlot(*this, true) : nullptr; }
Element* Node::assignedSlotInternal() const { return rareData_ ? rareData_->assignedSlot : nullptr; }
void Node::setAssignedSlotInternal(Element* slot) {
  if (slot || rareData_) ensureNodeRareData().assignedSlot = slot;
}
Element* Node::manualSlotAssignment() const { return rareData_ ? rareData_->manualSlot : nullptr; }
void Node::setManualSlotAssignment(Element* slot) {
  Element* old = manualSlotAssignment();
  if (old == slot) return;
  if (old) {
    std::vector<Node*>& list = const_cast<std::vector<Node*>&>(old->manuallyAssignedNodes());
    list.erase(std::remove(list.begin(), list.end(), this), list.end());
  }
  ensureNodeRareData().manualSlot = slot;
}

// --- rendering flags ------------------------------------------------------------------

void Node::setNeedsStyleRecalc(StyleChangeType type) {
  if (type == StyleChangeType::NoChange) return;
  if (static_cast<uint8_t>(type) > static_cast<uint8_t>(styleChange_)) styleChange_ = type;
  for (ContainerNode* p = parent_ ? parent_ : shadowHost(); p; p = p->parent_ ? p->parent_ : p->shadowHost()) {
    if (p->childNeedsStyleRecalc_) break;
    p->childNeedsStyleRecalc_ = true;
  }
  if (document_->renderingHost()) document_->renderingHost()->styleInvalidated(*this, type);
  if (document_->host()) document_->host()->scheduleRenderingUpdate();
}

uint64_t Node::domTreeVersion() const { return document_->domTreeVersion(); }

void Node::setHovered(bool v) {
  if (hovered_ == v) return;
  hovered_ = v;
  userAction_ = true;
  if (isElementNode() && document_->renderingHost()) document_->renderingHost()->pseudoStateChanged(static_cast<Element&>(*this), PseudoState::Hover);
}
void Node::setActive(bool v) {
  if (active_ == v) return;
  active_ = v;
  userAction_ = true;
  if (isElementNode() && document_->renderingHost()) document_->renderingHost()->pseudoStateChanged(static_cast<Element&>(*this), PseudoState::Active);
}
void Node::setFocused(bool v) {
  if (focused_ == v) return;
  focused_ = v;
  userAction_ = true;
  if (isElementNode() && document_->renderingHost()) document_->renderingHost()->pseudoStateChanged(static_cast<Element&>(*this), PseudoState::Focus);
}

// --- events ------------------------------------------------------------------------------

EventTarget* Node::eventParent(Event& event) {
  // DOM §4.4 "get the parent": the assigned slot when assigned, else the parent.
  if (Element* slot = assignedSlotInternal()) return slot;
  return parent_;
}

const ScriptWrappable* Node::wrapperOwner() const {
  const Node* root = getRootNode();
  return root == this ? nullptr : root;
}

void Node::traceJS(JSTracer& tracer) const { EventTarget::traceJS(tracer); }

// --- ChildNode ----------------------------------------------------------------------------

namespace {
bool inNodes(const Node* n, const std::vector<NodeOrString>& nodes) {
  for (const auto& v : nodes)
    if (const auto* p = std::get_if<RefPtr<Node>>(&v); p && p->get() == n) return true;
  return false;
}
std::vector<NodeOrString> toVariants(std::vector<RefPtr<Node>> nodes) { return std::vector<NodeOrString>(nodes.begin(), nodes.end()); }
}  // namespace

void Node::before(std::vector<NodeOrString> nodes, ExceptionState& es) {
  // DOM §4.2.8 before().
  RefPtr<ContainerNode> parent = parent_;
  if (!parent) return;
  Node* viablePrevious = previousSibling();
  while (viablePrevious && inNodes(viablePrevious, nodes)) viablePrevious = viablePrevious->previousSibling();
  RefPtr<Node> keepViable(viablePrevious);
  RefPtr<Node> node = parent->convertNodesIntoNode(std::move(nodes), es);
  if (!node) return;
  Node* reference = viablePrevious ? viablePrevious->nextSibling() : parent->firstChild();
  parent->insertBefore(node, reference, es);
}

void Node::after(std::vector<NodeOrString> nodes, ExceptionState& es) {
  // DOM §4.2.8 after().
  RefPtr<ContainerNode> parent = parent_;
  if (!parent) return;
  Node* viableNext = nextSibling();
  while (viableNext && inNodes(viableNext, nodes)) viableNext = viableNext->nextSibling();
  RefPtr<Node> keepViable(viableNext);
  RefPtr<Node> node = parent->convertNodesIntoNode(std::move(nodes), es);
  if (node) parent->insertBefore(node, viableNext, es);
}

void Node::replaceWith(std::vector<NodeOrString> nodes, ExceptionState& es) {
  // DOM §4.2.8 replaceWith().
  RefPtr<ContainerNode> parent = parent_;
  if (!parent) return;
  Node* viableNext = nextSibling();
  while (viableNext && inNodes(viableNext, nodes)) viableNext = viableNext->nextSibling();
  RefPtr<Node> keepViable(viableNext);
  RefPtr<Node> node = parent->convertNodesIntoNode(std::move(nodes), es);
  if (!node) return;
  if (parent_ == parent.get())
    parent->replaceChild(node, *this, es);
  else
    parent->insertBefore(node, viableNext, es);
}

// --- ContainerNode ----------------------------------------------------------------------

Element* ContainerNode::firstElementChild() const { return ElementTraversal::firstChild(*this); }
Element* ContainerNode::lastElementChild() const { return ElementTraversal::lastChild(*this); }
unsigned ContainerNode::childElementCount() const {
  unsigned n = 0;
  for (Element* e = firstElementChild(); e; e = ElementTraversal::nextSibling(*e)) ++n;
  return n;
}

HTMLCollection* ContainerNode::children() {
  // [SameObject]: cached strongly by the node, so the collection drops its
  // reference to the node.
  NodeRareData& rd = ensureNodeRareData();
  if (!rd.children) {
    rd.children = makeRef<HTMLCollection>(*this, CollectionType::Children, nullptr, false);
    rd.children->releaseRootKeepAlive();
  }
  return rd.children.get();
}

RefCountedBase* ContainerNode::cachedCollection(uint8_t type, const AtomicString& a, const AtomicString& b) const {
  if (!nodeRareData()) return nullptr;
  for (auto& c : nodeRareData()->collections)
    if (c.type == type && c.a == a && c.b == b) return c.object;
  return nullptr;
}
void ContainerNode::registerCachedCollection(uint8_t type, const AtomicString& a, const AtomicString& b, RefCountedBase* c) {
  ensureNodeRareData().collections.push_back({type, a, b, c});
}
void ContainerNode::unregisterCachedCollection(RefCountedBase* c) {
  if (!nodeRareData()) return;
  auto& v = nodeRareData()->collections;
  v.erase(std::remove_if(v.begin(), v.end(), [c](const NodeRareData::CachedCollection& e) { return e.object == c; }), v.end());
}

RefPtr<Node> ContainerNode::convertNodesIntoNode(std::vector<NodeOrString> nodes, ExceptionState& es) {
  // DOM §4.2.6 "convert nodes into a node".
  std::vector<RefPtr<Node>> list;
  for (auto& v : nodes) {
    if (auto* p = std::get_if<RefPtr<Node>>(&v)) {
      if (!*p) {
        es.throwTypeError("parameter is not of type 'Node'.");
        return nullptr;
      }
      list.push_back(*p);
    } else {
      list.push_back(Text::create(document(), std::get<String>(v)));
    }
  }
  if (list.empty()) return nullptr;
  if (list.size() == 1) return list[0];
  RefPtr<DocumentFragment> fragment = DocumentFragment::create(document());
  for (auto& n : list) {
    fragment->appendChild(n, es);
    if (es.hadException()) return nullptr;
  }
  return fragment;
}

void ContainerNode::prepend(std::vector<NodeOrString> nodes, ExceptionState& es) {
  // DOM §4.2.6 prepend().
  RefPtr<Node> node = convertNodesIntoNode(std::move(nodes), es);
  if (node) insertBefore(node, firstChild(), es);
}
void ContainerNode::append(std::vector<NodeOrString> nodes, ExceptionState& es) {
  RefPtr<Node> node = convertNodesIntoNode(std::move(nodes), es);
  if (node) appendChild(node, es);
}
void ContainerNode::replaceChildren(std::vector<NodeOrString> nodes, ExceptionState& es) {
  // DOM §4.2.6 replaceChildren().
  RefPtr<Node> node = convertNodesIntoNode(std::move(nodes), es);
  if (es.hadException()) return;
  if (node && !checkPreInsertionValidity(*node, nullptr, es)) return;
  replaceAllChildren(std::move(node));
}
void ContainerNode::prepend(std::vector<RefPtr<Node>> nodes, ExceptionState& es) { prepend(toVariants(std::move(nodes)), es); }
void ContainerNode::append(std::vector<RefPtr<Node>> nodes, ExceptionState& es) { append(toVariants(std::move(nodes)), es); }
void ContainerNode::replaceChildren(std::vector<RefPtr<Node>> nodes, ExceptionState& es) { replaceChildren(toVariants(std::move(nodes)), es); }

Element* ContainerNode::querySelector(const String& selectors, ExceptionState& es) {
  SelectorEngine* engine = document().selectorEngine();
  if (!engine) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "No selector engine.");
    return nullptr;
  }
  RefPtr<SelectorEngine::Compiled> compiled = engine->compile(selectors, document(), es);
  if (!compiled) return nullptr;
  std::vector<Element*> out;
  engine->queryAll(*compiled, *this, out, true);
  return out.empty() ? nullptr : out.front();
}

RefPtr<NodeList> ContainerNode::querySelectorAll(const String& selectors, ExceptionState& es) {
  SelectorEngine* engine = document().selectorEngine();
  if (!engine) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "No selector engine.");
    return nullptr;
  }
  RefPtr<SelectorEngine::Compiled> compiled = engine->compile(selectors, document(), es);
  if (!compiled) return nullptr;
  std::vector<Element*> out;
  engine->queryAll(*compiled, *this, out, false);
  std::vector<RefPtr<Node>> nodes(out.begin(), out.end());
  return StaticNodeList::create(std::move(nodes));
}

namespace {
template <typename F>
RefPtr<HTMLCollection> cachedCollectionFor(ContainerNode& root, CollectionType type, const AtomicString& a, const AtomicString& b, F makeFilter) {
  if (auto* existing = root.cachedCollection(static_cast<uint8_t>(type), a, b)) return static_cast<HTMLCollection*>(existing);
  auto collection = makeRef<HTMLCollection>(root, type, makeFilter());
  collection->setCacheKey(a, b);
  return collection;
}
}  // namespace

RefPtr<HTMLCollection> ContainerNode::getElementsByTagName(const AtomicString& qualifiedName) {
  // DOM §4.2.6 "list of elements with qualified name qualifiedName".
  return cachedCollectionFor(*this, CollectionType::TagName, qualifiedName, AtomicString::null(), [&]() -> HTMLCollection::Filter {
    if (qualifiedName == "*") return [](const Element&) { return true; };
    AtomicString lower = qualifiedName.toLowerASCII();
    if (!document().isHTMLDocument()) return [qualifiedName](const Element& e) { return e.tagQName().matchesQualifiedName(qualifiedName.view()); };
    return [qualifiedName, lower](const Element& e) {
      return e.namespaceURI() == ns_names::kHTML ? e.tagQName().matchesQualifiedName(lower.view()) : e.tagQName().matchesQualifiedName(qualifiedName.view());
    };
  });
}

RefPtr<HTMLCollection> ContainerNode::getElementsByTagNameNS(const AtomicString& namespaceURI, const AtomicString& localName) {
  // DOM §4.2.6 "list of elements with namespace namespace and local name localName".
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  return cachedCollectionFor(*this, CollectionType::TagNameNS, ns, localName, [&]() -> HTMLCollection::Filter {
    return [ns, localName](const Element& e) { return (ns == "*" || e.namespaceURI() == ns) && (localName == "*" || e.localName() == localName); };
  });
}

RefPtr<HTMLCollection> ContainerNode::getElementsByClassName(const String& classNames) {
  // DOM §4.2.6 "list of elements with class names classNames".
  return cachedCollectionFor(*this, CollectionType::ClassName, AtomicString(classNames), AtomicString::null(), [&]() -> HTMLCollection::Filter {
    std::vector<AtomicString> classes;
    for (const String& c : classNames.splitOnWhitespace())
      if (std::find(classes.begin(), classes.end(), AtomicString(c)) == classes.end()) classes.emplace_back(c);
    bool quirks = document().inQuirksMode();
    return [classes, quirks](const Element& e) {
      if (classes.empty()) return false;
      for (const AtomicString& c : classes) {
        bool found = false;
        for (const AtomicString& have : e.classNames())
          if (quirks ? have.equalsIgnoringASCIICase(c.view()) : have == c) {
            found = true;
            break;
          }
        if (!found) return false;
      }
      return true;
    };
  });
}

}  // namespace web::dom
