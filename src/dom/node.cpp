#include "dom/node.h"

#include <algorithm>

#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "generated/dom/element_names.h"

namespace web::dom {

Node::Node(Document& document, NodeType type) : document_(&document), treeScope_(&document), nodeType_(type) {
  // DOM §4.2.1: a node is connected when its shadow-including root is a
  // document, so a Document is always connected.
  isConnected_ = type == NodeType::Document;
  document.nodeCreated();
}

Node::~Node() {
  // Children are released through next_ chains; make sure none still point at us.
  if (layoutObject_ && document_->renderingHost()) document_->renderingHost()->nodeWillBeDestroyed(*this);
  MutationObserver::nodeWillBeDestroyed(*this);
  while (RefPtr<Node> child = firstChild_) {
    firstChild_ = std::move(child->next_);
    child->parent_ = nullptr;
    child->previous_ = nullptr;
  }
  lastChild_ = nullptr;
  if (document_ != this) document_->nodeDestroyed();
}

Element* Node::parentElement() const { return parent_ && parent_->isElementNode() ? static_cast<Element*>(parent_) : nullptr; }

size_t Node::childCount() const {
  size_t n = 0;
  for (Node* c = firstChild(); c; c = c->nextSibling()) ++n;
  return n;
}

NodeList* Node::childNodes() {
  // One ChildNodeList per node, kept alive by the node for identity.
  static std::unordered_map<const Node*, RefPtr<ChildNodeList>> lists;
  auto& slot = lists[this];
  if (!slot && isContainerNode()) slot = makeRef<ChildNodeList>(static_cast<ContainerNode&>(*this));
  if (!slot) {
    static RefPtr<StaticNodeList> empty = StaticNodeList::create({});
    return empty.get();
  }
  return slot.get();
}

bool Node::contains(const Node* other) const {
  for (const Node* n = other; n; n = n->parentNode())
    if (n == this) return true;
  return false;
}

bool Node::isDescendantOf(const Node* ancestor) const { return ancestor && ancestor != this && ancestor->contains(this); }

Node* Node::getRootNode(const GetRootNodeOptions& options) const {
  const Node* n = this;
  while (true) {
    if (n->parentNode()) {
      n = n->parentNode();
      continue;
    }
    if (options.composed && n->isShadowRoot()) {
      n = &static_cast<const ShadowRoot*>(n)->host();
      continue;
    }
    break;
  }
  return const_cast<Node*>(n);
}

Node* Node::shadowIncludingRoot() const { return getRootNode(GetRootNodeOptions{true}); }

ShadowRoot* Node::containingShadowRoot() const {
  Node* root = getRootNode();
  return root->isShadowRoot() ? static_cast<ShadowRoot*>(root) : nullptr;
}

Element* Node::shadowHost() const { return isShadowRoot() ? &static_cast<const ShadowRoot*>(this)->host() : nullptr; }

Document* Node::ownerDocument() const { return isDocumentNode() ? nullptr : document_; }

uint16_t Node::compareDocumentPosition(const Node& other) const {
  enum : uint16_t { kDisconnected = 1, kPreceding = 2, kFollowing = 4, kContains = 8, kContainedBy = 16, kImplementationSpecific = 32 };
  if (this == &other) return 0;
  const Node* node1 = &other;
  const Node* node2 = this;
  const Attr* attr1 = node1->isAttributeNode() ? static_cast<const Attr*>(node1) : nullptr;
  const Attr* attr2 = node2->isAttributeNode() ? static_cast<const Attr*>(node2) : nullptr;
  (void)attr1;
  (void)attr2;
  // Attr handling is simplified: attributes compare by owner element.
  if (node1->getRootNode() != node2->getRootNode()) {
    return kDisconnected | kImplementationSpecific | (node1 < node2 ? kPreceding : kFollowing);
  }
  if (node1->contains(node2) ) return kContains | kPreceding;
  if (node2->contains(node1)) return kContainedBy | kFollowing;
  return NodeTraversal::precedes(*node1, *node2) ? kPreceding : kFollowing;
}

bool Node::isEqualNode(const Node* other) const {
  if (!other || other->nodeType() != nodeType()) return false;
  switch (nodeType()) {
    case NodeType::Element: {
      const Element& a = static_cast<const Element&>(*this);
      const Element& b = static_cast<const Element&>(*other);
      if (!(a.tagQName() == b.tagQName()) || a.prefix() != b.prefix() || a.attributeCount() != b.attributeCount()) return false;
      for (const Attribute& attr : a.attributes())
        if (b.getAttribute(attr.name) != attr.value) return false;
      break;
    }
    case NodeType::Text:
    case NodeType::CDATASection:
    case NodeType::Comment:
    case NodeType::ProcessingInstruction:
      if (nodeValue() != other->nodeValue() || nodeName() != other->nodeName()) return false;
      break;
    case NodeType::DocumentType:
    case NodeType::Attribute:
      if (nodeName() != other->nodeName() || nodeValue() != other->nodeValue()) return false;
      break;
    default: break;
  }
  if (childCount() != other->childCount()) return false;
  for (Node *a = firstChild(), *b = other->firstChild(); a; a = a->nextSibling(), b = b->nextSibling())
    if (!a->isEqualNode(b)) return false;
  return true;
}

String Node::textContent() const {
  if (isDocumentNode() || isDocumentTypeNode()) return String();
  StringBuilder sb;
  for (Node* n = NodeTraversal::next(*this, this); n; n = NodeTraversal::next(*n, this))
    if (n->isTextNode()) sb.append(static_cast<const CharacterData*>(n)->data());
  return sb.releaseString();
}

void Node::setTextContent(const String& value, ExceptionState&) {
  if (isDocumentNode() || isDocumentTypeNode()) return;
  RefPtr<Node> text = value.isEmpty() ? nullptr : RefPtr<Node>(Text::create(document(), value));
  replaceAllChildren(std::move(text));
}

void Node::replaceAllChildren(RefPtr<Node> node) {
  // DOM "replace all": remove every child, then insert node (with observers
  // suppressed), queue one childList record.
  std::vector<RefPtr<Node>> removed;
  for (Node* c = firstChild(); c; c = c->nextSibling()) removed.push_back(c);
  for (auto& c : removed) removeChildInternal(*c, true);
  std::vector<RefPtr<Node>> added;
  if (node) {
    if (node->isDocumentFragment())
      for (Node* c = node->firstChild(); c; c = c->nextSibling()) added.push_back(c);
    else
      added.push_back(node);
    appendChildInternal(std::move(node), true);
  }
  if (!removed.empty() || !added.empty()) MutationObserver::queueChildListRecord(*this, std::move(added), std::move(removed), nullptr, nullptr);
}

// --- mutation -------------------------------------------------------------------------

namespace {
bool isHostIncludingInclusiveAncestor(const Node& a, const Node& b) {
  // DOM: A is a host-including inclusive ancestor of B if A is an inclusive
  // ancestor of B, or B's root is a shadow root/fragment whose host is a
  // descendant of A.
  for (const Node* n = &b; n; n = n->parentNode()) {
    if (n == &a) return true;
    if (!n->parentNode()) {
      if (n->isShadowRoot()) return isHostIncludingInclusiveAncestor(a, static_cast<const ShadowRoot*>(n)->host());
    }
  }
  return false;
}
}  // namespace

bool ContainerNode::checkPreInsertionValidity(const Node& node, const Node* child, ExceptionState& es) const {
  if (!isDocumentNode() && !isDocumentFragment() && !isElementNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "This node type does not support children.");
    return false;
  }
  if (isHostIncludingInclusiveAncestor(node, *this)) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The new child element contains the parent.");
    return false;
  }
  if (child && child->parentNode() != this) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The node before which the new node is to be inserted is not a child of this node.");
    return false;
  }
  if (!(node.isDocumentFragment() || node.isDocumentTypeNode() || node.isElementNode() || node.isCharacterDataNode())) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Nodes of this type may not be inserted.");
    return false;
  }
  if ((node.isTextNode() && isDocumentNode()) || (node.isDocumentTypeNode() && !isDocumentNode())) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Nodes of this type may not be inserted here.");
    return false;
  }
  if (isDocumentNode()) {
    auto countElementChildren = [](const Node& n) {
      int c = 0;
      for (Node* k = n.firstChild(); k; k = k->nextSibling()) c += k->isElementNode();
      return c;
    };
    auto hasFollowingDoctype = [&](const Node* from) {
      for (const Node* k = from; k; k = k->nextSibling())
        if (k->isDocumentTypeNode()) return true;
      return false;
    };
    if (node.isDocumentFragment()) {
      int elements = countElementChildren(node);
      bool hasText = false;
      for (Node* k = node.firstChild(); k; k = k->nextSibling()) hasText |= k->isTextNode();
      if (elements > 1 || hasText || (elements == 1 && (countElementChildren(*this) > 0 || (child && child->isDocumentTypeNode()) ||
                                                        (child && hasFollowingDoctype(child->nextSibling()))))) {
        es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Only one element on document allowed.");
        return false;
      }
    } else if (node.isElementNode()) {
      if (countElementChildren(*this) > 0 || (child && child->isDocumentTypeNode()) || (child && hasFollowingDoctype(child->nextSibling()))) {
        es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Only one element on document allowed.");
        return false;
      }
    } else if (node.isDocumentTypeNode()) {
      bool hasDoctype = false;
      for (Node* k = firstChild(); k; k = k->nextSibling()) hasDoctype |= k->isDocumentTypeNode();
      bool elementBefore = false;
      if (child) {
        for (Node* k = firstChild(); k && k != child; k = k->nextSibling()) elementBefore |= k->isElementNode();
      } else {
        elementBefore = countElementChildren(*this) > 0;
      }
      if (hasDoctype || elementBefore) {
        es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Only one doctype on document allowed.");
        return false;
      }
    }
  }
  return true;
}

RefPtr<Node> Node::insertBefore(RefPtr<Node> node, Node* child, ExceptionState& es) {
  if (!isContainerNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "This node type does not support children.");
    return nullptr;
  }
  auto& self = static_cast<ContainerNode&>(*this);
  if (!self.checkPreInsertionValidity(*node, child, es)) return nullptr;
  Node* referenceChild = child;
  if (referenceChild == node.get()) referenceChild = node->nextSibling();
  document().adoptNodeInternal(*node);
  insertBeforeInternal(node, referenceChild, false);
  return node;
}

RefPtr<Node> Node::appendChild(RefPtr<Node> node, ExceptionState& es) { return insertBefore(std::move(node), nullptr, es); }

RefPtr<Node> Node::replaceChild(RefPtr<Node> node, Node& child, ExceptionState& es) {
  if (!isContainerNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "This node type does not support children.");
    return nullptr;
  }
  if (child.parentNode() != this) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The node to be replaced is not a child of this node.");
    return nullptr;
  }
  auto& self = static_cast<ContainerNode&>(*this);
  // Pre-replace validity differs slightly from pre-insert (the replaced child
  // is excluded from the element/doctype counting); approximate via insert checks
  // after temporarily considering the child removed.
  Node* referenceChild = child.nextSibling();
  if (referenceChild == node.get()) referenceChild = node->nextSibling();
  RefPtr<Node> keepChild(&child);
  if (!self.checkPreInsertionValidity(*node, &child, es)) return nullptr;
  document().adoptNodeInternal(*node);
  removeChildInternal(child, true);
  insertBeforeInternal(node, referenceChild, true);
  std::vector<RefPtr<Node>> added;
  if (node->isDocumentFragment())
    for (Node* c = node->firstChild(); c; c = c->nextSibling()) added.push_back(c);
  else
    added.push_back(node);
  MutationObserver::queueChildListRecord(*this, std::move(added), {keepChild}, child.previousSibling(), referenceChild);
  return keepChild;
}

RefPtr<Node> Node::removeChild(Node& child, ExceptionState& es) {
  if (child.parentNode() != this) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The node to be removed is not a child of this node.");
    return nullptr;
  }
  RefPtr<Node> keep(&child);
  removeChildInternal(child, false);
  return keep;
}

void Node::remove() {
  if (parent_) parent_->removeChildInternal(*this, false);
}

void Node::appendChildInternal(RefPtr<Node> node, bool suppressObservers) { insertBeforeInternal(std::move(node), nullptr, suppressObservers); }

void Node::insertBeforeInternal(RefPtr<Node> node, Node* child, bool suppressObservers) {
  // DOM §4.2.3 "insert".
  std::vector<RefPtr<Node>> nodes;
  if (node->isDocumentFragment()) {
    for (Node* c = node->firstChild(); c; c = c->nextSibling()) nodes.push_back(c);
    for (auto& c : nodes) node->removeChildInternal(*c, true);
    if (!nodes.empty() && !suppressObservers) MutationObserver::queueChildListRecord(*node, {}, nodes, nullptr, nullptr);
  } else {
    nodes.push_back(node);
  }
  if (nodes.empty()) return;
  Node* previousSibling = child ? child->previousSibling() : lastChild();
  // Live range fix-ups.
  unsigned index = child ? NodeTraversal::index(*child) : static_cast<unsigned>(childCount());
  for (Range* r : document().liveRanges()) r->didInsertNode(*this, index, static_cast<unsigned>(nodes.size()));
  auto* self = static_cast<ContainerNode*>(this);
  for (auto& n : nodes) {
    if (n->parent_) n->parent_->removeChildInternal(*n, true);
    // Link into the sibling chain before `child`.
    n->parent_ = self;
    if (child) {
      Node* prev = child->previous_;
      n->previous_ = prev;
      n->next_ = RefPtr<Node>(child);
      child->previous_ = n.get();
      if (prev)
        prev->next_ = n;
      else
        firstChild_ = n;
    } else {
      n->previous_ = lastChild_;
      n->next_ = nullptr;
      if (lastChild_)
        lastChild_->next_ = n;
      else
        firstChild_ = n;
      lastChild_ = n.get();
    }
    n->setTreeScopeRecursively(treeScope(), isConnected_, isInShadowTree_ || isShadowRoot());
    document().incrementTreeVersion();
    // The subtree's root changed from itself to this tree's root (§6.3);
    // js re-homes the wrappers at its next safe point.
    web::notifyWrapperOwnerChanged(*n);
    n->notifyInserted(*self);
    ChildrenChange change{ChildrenChange::Type::Inserted, n.get(), n->previousSibling(), n->nextSibling(), n->createdByParser()};
    childrenChanged(change);
    // "Children changed steps" for rendering (ARCHITECTURE.md §8.2).
    if (RenderingHost* rendering = document().renderingHost())
      rendering->childrenChanged(*self, ChildChange{ChildChange::Type::Inserted, n->previousSibling(), n->nextSibling(), n.get()});
  }
  if (isShadowRoot()) static_cast<ShadowRoot*>(this)->setSlotAssignmentDirty();
  if (parent_ && parent_->isElementNode() && static_cast<Element*>(parent_)->isShadowHost()) {
    if (auto* root = static_cast<Element*>(parent_)->authorShadowRoot()) root->setSlotAssignmentDirty();
  }
  if (!suppressObservers) MutationObserver::queueChildListRecord(*this, nodes, {}, previousSibling, child);
  setNeedsStyleRecalc(StyleChangeType::LocalChange);
  for (auto& n : nodes) n->setNeedsStyleRecalc(StyleChangeType::SubtreeChange);
}

void Node::removeChildInternal(Node& child, bool suppressObservers) {
  // DOM §4.2.3 "remove".
  DCHECK(child.parent_ == this);
  RefPtr<Node> keep(&child);
  // Rendering is told first, while the parent is still set (style walks
  // `:has()` ancestors and siblings, layout detaches synchronously).
  if (RenderingHost* rendering = document().renderingHost()) rendering->nodeWillBeRemoved(child);
  unsigned index = NodeTraversal::index(child);
  for (Range* r : document().liveRanges()) r->nodeWillBeRemoved(child);
  (void)index;
  Node* oldPrevious = child.previous_;
  Node* oldNext = child.next_.get();
  // Unlink.
  if (oldPrevious)
    oldPrevious->next_ = child.next_;
  else
    firstChild_ = child.next_;
  if (oldNext)
    oldNext->previous_ = oldPrevious;
  else
    lastChild_ = oldPrevious;
  child.parent_ = nullptr;
  child.previous_ = nullptr;
  child.next_ = nullptr;
  document().incrementTreeVersion();
  auto* self = static_cast<ContainerNode*>(this);
  child.setTreeScopeRecursively(child.isShadowRoot() ? child.treeScope() : document(), false, false);
  // The removed subtree is now its own root (§6.3).
  web::notifyWrapperOwnerChanged(child);
  child.notifyRemoved(*self);
  if (RenderingHost* rendering = document().renderingHost()) rendering->subtreeRemoved(child);
  ChildrenChange change{ChildrenChange::Type::Removed, &child, oldPrevious, oldNext, false};
  childrenChanged(change);
  if (RenderingHost* rendering = document().renderingHost())
    rendering->childrenChanged(*self, ChildChange{ChildChange::Type::Removed, oldPrevious, oldNext, &child});
  if (isShadowRoot()) static_cast<ShadowRoot*>(this)->setSlotAssignmentDirty();
  if (isElementNode() && static_cast<Element*>(this)->isShadowHost())
    if (auto* root = static_cast<Element*>(this)->authorShadowRoot()) root->setSlotAssignmentDirty();
  if (!suppressObservers) MutationObserver::queueChildListRecord(*this, {}, {keep}, oldPrevious, oldNext);
  setNeedsStyleRecalc(StyleChangeType::LocalChange);
}

void Node::removeAllChildren() {
  while (Node* c = firstChild()) removeChildInternal(*c, false);
}

void Node::setTreeScopeRecursively(TreeScope& scope, bool connected, bool inShadow) {
  // Shadow roots keep their own scope; their subtree follows.
  for (Node* n = this; n; n = NodeTraversal::next(*n, this)) {
    bool wasConnected = n->isConnected_;
    if (!n->isShadowRoot()) n->treeScope_ = (n == this || !n->isShadowRoot()) ? &scope : n->treeScope_;
    // Elements with id/name move between scopes' maps.
    if (n->isElementNode()) {
      auto* e = static_cast<Element*>(n);
      if (e->hasID() && wasConnected != connected) {
        if (connected)
          scope.addElementById(e->idAttribute(), *e);
        else
          scope.removeElementById(e->idAttribute(), *e);
      }
    }
    n->isConnected_ = connected;
    n->isInShadowTree_ = inShadow;
    if (n->isElementNode()) {
      auto* e = static_cast<Element*>(n);
      if (ShadowRoot* root = e->authorShadowRoot()) root->setTreeScopeRecursively(*root, connected, true);
      if (ShadowRoot* root = e->userAgentShadowRoot()) root->setTreeScopeRecursively(*root, connected, true);
    }
  }
}

void Node::notifyInserted(ContainerNode& insertionPoint) {
  for (Node* n = this; n; n = NodeTraversal::next(*n, this)) {
    n->insertedInto(insertionPoint);
    if (n->isConnected_) n->didFinishInsertingIntoDocument();
  }
}

void Node::notifyRemoved(ContainerNode& insertionPoint) {
  for (Node* n = this; n; n = NodeTraversal::next(*n, this)) n->removedFrom(insertionPoint);
}

void Node::normalize() {
  for (Node* n = firstChild(); n;) {
    Node* next = NodeTraversal::next(*n, this);
    if (n->isTextNode() && n->nodeType() == NodeType::Text) {
      auto* text = static_cast<Text*>(n);
      if (text->length() == 0) {
        next = NodeTraversal::nextSkippingChildren(*n, this);
        n->remove();
        n = next;
        continue;
      }
      while (Node* sib = text->nextSibling()) {
        if (!sib->isTextNode() || sib->nodeType() != NodeType::Text) break;
        auto* other = static_cast<Text*>(sib);
        unsigned offset = text->length();
        text->appendData(other->data());
        for (Range* r : document().liveRanges()) r->didMergeText(*other, *text, offset);
        other->remove();
      }
      next = NodeTraversal::nextSkippingChildren(*n, this);
    }
    n = next;
  }
}

RefPtr<Node> Node::cloneNode(bool deep, ExceptionState& es) {
  if (isShadowRoot()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "ShadowRoot nodes are not clonable.");
    return nullptr;
  }
  Document& doc = isDocumentNode() ? static_cast<Document&>(*this) : document();
  RefPtr<Node> copy = cloneNodeSelf(doc);
  if (!copy) return nullptr;
  Document& targetDoc = copy->isDocumentNode() ? static_cast<Document&>(*copy) : copy->document();
  if (isElementNode()) {
    auto& e = static_cast<Element&>(*this);
    if (ShadowRoot* root = e.authorShadowRoot(); root && root->clonable() && copy->isElementNode()) {
      ShadowRootInit init{root->mode(), root->delegatesFocus(), root->slotAssignment(), true, root->serializable()};
      IgnoredExceptionState ignored;
      RefPtr<ShadowRoot> newRoot = static_cast<Element&>(*copy).attachShadow(init, ignored);
      if (newRoot)
        for (Node* c = root->firstChild(); c; c = c->nextSibling()) {
          RefPtr<Node> cc = c->cloneNode(true, es);
          if (cc) newRoot->appendChildInternal(cc, true);
        }
    }
  }
  if (deep) {
    for (Node* c = firstChild(); c; c = c->nextSibling()) {
      RefPtr<Node> childCopy = c->cloneNode(true, es);
      if (es.hadException()) return nullptr;
      if (childCopy) {
        if (childCopy->document_ != &targetDoc) targetDoc.adoptNodeInternal(*childCopy);
        copy->appendChildInternal(childCopy, true);
      }
    }
  }
  return copy;
}

// --- namespaces ----------------------------------------------------------------------

String Node::lookupPrefix(const AtomicString& namespaceURI) const {
  if (namespaceURI.isEmpty()) return String();
  const Element* e = isElementNode() ? static_cast<const Element*>(this) : isDocumentNode() ? static_cast<const Document*>(this)->documentElement() : parentElement();
  if (isAttributeNode()) e = static_cast<const Attr*>(this)->ownerElement();
  for (; e; e = e->parentElement()) {
    if (e->namespaceURI() == namespaceURI && !e->prefix().isNull()) return e->prefix();
    for (const Attribute& a : e->attributes())
      if (a.name.prefix() == "xmlns" && a.value == namespaceURI) return a.name.localName();
  }
  return String();
}

AtomicString Node::lookupNamespaceURI(const AtomicString& prefix) const {
  const Element* e = isElementNode() ? static_cast<const Element*>(this) : isDocumentNode() ? static_cast<const Document*>(this)->documentElement() : parentElement();
  if (isAttributeNode()) e = static_cast<const Attr*>(this)->ownerElement();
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
  AtomicString ns = lookupNamespaceURI(AtomicString::null());
  return (ns.isEmpty() && namespaceURI.isEmpty()) || ns == namespaceURI;
}

String Node::baseURI() const { return document().baseURL().toString(); }

// --- rendering flags ------------------------------------------------------------------

void Node::setNeedsStyleRecalc(StyleChangeType type) {
  if (type == StyleChangeType::NoChange) return;
  if (static_cast<uint8_t>(type) > static_cast<uint8_t>(styleChange_)) styleChange_ = type;
  for (ContainerNode* p = parent_ ? parent_ : (isShadowRoot() ? shadowHost() : nullptr); p; p = p->parent_ ? p->parent_ : (p->isShadowRoot() ? p->shadowHost() : nullptr)) {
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
  // DOM "get the parent" for nodes: assigned slot if assigned, shadow host
  // for shadow roots (unless the event is not composed and we're at the
  // root), parent otherwise; Document -> Window (for events other than load).
  if (isShadowRoot()) {
    auto* root = static_cast<ShadowRoot*>(this);
    if (!event.composed() && event.target() && event.target()->isNode() && static_cast<Node*>(event.target())->getRootNode() == this)
      return nullptr;
    return &root->host();
  }
  if (isDocumentNode()) {
    if (event.type() == "load") return nullptr;
    return static_cast<Document*>(this)->windowEventTarget();
  }
  if (Element* slot = isInShadowTree_ || (parent_ && parent_->isElementNode() && static_cast<Element*>(parent_)->isShadowHost())
                          ? (parent_ && parent_->isElementNode() && static_cast<Element*>(parent_)->authorShadowRoot()
                                 ? static_cast<Element*>(parent_)->authorShadowRoot()->assignedSlotFor(*this)
                                 : nullptr)
                          : nullptr)
    return slot;
  return parent_;
}

const ScriptWrappable* Node::wrapperOwner() const {
  const Node* root = getRootNode();
  return root == this ? nullptr : root;
}

void Node::traceJS(JSTracer& tracer) const { EventTarget::traceJS(tracer); }

// --- ContainerNode ----------------------------------------------------------------------

Element* ContainerNode::firstElementChild() const { return ElementTraversal::firstChild(*this); }
Element* ContainerNode::lastElementChild() const { return ElementTraversal::lastChild(*this); }
unsigned ContainerNode::childElementCount() const {
  unsigned n = 0;
  for (Element* e = firstElementChild(); e; e = ElementTraversal::nextSibling(*e)) ++n;
  return n;
}

HTMLCollection* ContainerNode::children() {
  static std::unordered_map<const Node*, RefPtr<HTMLCollection>> lists;
  auto& slot = lists[this];
  if (!slot) slot = makeRef<HTMLCollection>(*this, CollectionType::Children, nullptr, false);
  return slot.get();
}

namespace {
RefPtr<Node> convertNodesIntoNode(Document& doc, std::vector<RefPtr<Node>> nodes) {
  if (nodes.size() == 1) return nodes[0];
  RefPtr<DocumentFragment> frag = DocumentFragment::create(doc);
  for (auto& n : nodes) frag->appendChildInternal(n, true);
  return frag;
}
}  // namespace

void ContainerNode::prepend(std::vector<RefPtr<Node>> nodes, ExceptionState& es) {
  RefPtr<Node> node = convertNodesIntoNode(document(), std::move(nodes));
  if (node) insertBefore(node, firstChild(), es);
}
void ContainerNode::append(std::vector<RefPtr<Node>> nodes, ExceptionState& es) {
  RefPtr<Node> node = convertNodesIntoNode(document(), std::move(nodes));
  if (node) appendChild(node, es);
}
void ContainerNode::replaceChildren(std::vector<RefPtr<Node>> nodes, ExceptionState& es) {
  RefPtr<Node> node = convertNodesIntoNode(document(), std::move(nodes));
  if (node && !checkPreInsertionValidity(*node, nullptr, es)) return;
  replaceAllChildren(std::move(node));
}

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

RefPtr<HTMLCollection> ContainerNode::getElementsByTagName(const AtomicString& qualifiedName) {
  if (qualifiedName == "*") return makeRef<HTMLCollection>(*this, CollectionType::TagName, [](const Element&) { return true; });
  AtomicString lower = qualifiedName.toLowerASCII();
  bool htmlDoc = document().isHTMLDocument();
  return makeRef<HTMLCollection>(*this, CollectionType::TagName, [=](const Element& e) {
    if (htmlDoc && e.isHTMLElement()) return e.tagQName().toString() == lower.string();
    return e.tagQName().toString() == qualifiedName.string();
  });
}

RefPtr<HTMLCollection> ContainerNode::getElementsByTagNameNS(const AtomicString& namespaceURI, const AtomicString& localName) {
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  return makeRef<HTMLCollection>(*this, CollectionType::TagNameNS, [=](const Element& e) {
    bool nsOk = ns == "*" || e.namespaceURI() == ns;
    bool nameOk = localName == "*" || e.localName() == localName;
    return nsOk && nameOk;
  });
}

RefPtr<HTMLCollection> ContainerNode::getElementsByClassName(const String& classNames) {
  std::vector<String> classes = classNames.splitOnWhitespace();
  bool quirks = document().inQuirksMode();
  return makeRef<HTMLCollection>(*this, CollectionType::ClassName, [=](const Element& e) {
    if (classes.empty()) return false;
    for (const String& c : classes) {
      bool found = false;
      for (const AtomicString& have : e.classNames())
        if (quirks ? have.equalsIgnoringASCIICase(c) : have == c) {
          found = true;
          break;
        }
      if (!found) return false;
    }
    return true;
  });
}

}  // namespace web::dom
