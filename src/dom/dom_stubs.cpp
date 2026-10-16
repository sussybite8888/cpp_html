// Implementations for the remaining DOM classes. Shadow roots, fragments,
// doctype, Attr and NamedNodeMap are complete; Range/Selection, mutation
// observers, NodeIterator/TreeWalker, custom elements and AbortSignal are
// minimal and belong to the dom-* work packages.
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

// --- DocumentType / DOMImplementation --------------------------------------------------------

RefPtr<DocumentType> DocumentType::create(Document& document, const String& name, const String& publicId, const String& systemId) {
  return adoptRef(new DocumentType(document, name, publicId, systemId));
}
RefPtr<Node> DocumentType::cloneNodeSelf(Document& document) const { return DocumentType::create(document, name_, publicId_, systemId_); }

RefPtr<DocumentType> DOMImplementation::createDocumentType(const String& qualifiedName, const String& publicId, const String& systemId, ExceptionState& es) {
  if (qualifiedName.isEmpty()) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The qualified name provided is empty.");
    return nullptr;
  }
  return DocumentType::create(*document_, qualifiedName, publicId, systemId);
}

RefPtr<Document> DOMImplementation::createDocument(const AtomicString& namespaceURI, const String& qualifiedName, DocumentType* doctype, ExceptionState& es) {
  Document::Init init;
  init.type = DocumentType_::XML;
  init.contentType = namespaceURI == ns_names::kHTML ? "application/xhtml+xml" : namespaceURI == ns_names::kSVG ? "image/svg+xml" : "application/xml";
  init.url = document_->url();
  init.inertScripting = true;
  RefPtr<Document> doc = Document::create(init);
  if (doctype) doc->appendChildInternal(doctype);
  if (!qualifiedName.isEmpty()) {
    RefPtr<Element> root = doc->createElementNS(namespaceURI, AtomicString(qualifiedName), es);
    if (root) doc->appendChildInternal(root);
  }
  return doc;
}

RefPtr<Document> DOMImplementation::createHTMLDocument(const String& title) {
  Document::Init init;
  init.url = document_->url();
  init.inertScripting = true;
  RefPtr<Document> doc = Document::create(init);
  doc->appendChildInternal(DocumentType::create(*doc, "html", String::emptyString(), String::emptyString()));
  RefPtr<Element> html = doc->createElement(QualifiedName::html(html_names::kHtml), false);
  RefPtr<Element> head = doc->createElement(QualifiedName::html(html_names::kHead), false);
  if (!title.isNull()) {
    RefPtr<Element> t = doc->createElement(QualifiedName::html(html_names::kTitle), false);
    t->appendChildInternal(Text::create(*doc, title));
    head->appendChildInternal(t);
  }
  html->appendChildInternal(head);
  html->appendChildInternal(doc->createElement(QualifiedName::html(html_names::kBody), false));
  doc->appendChildInternal(html);
  return doc;
}

const ScriptWrappable* DOMImplementation::wrapperOwner() const { return document_; }

// --- Attr / NamedNodeMap ---------------------------------------------------------------------------

Attr::Attr(Document& document, const QualifiedName& name, const AtomicString& value, Element* element)
    : Node(document, NodeType::Attribute), name_(name), standaloneValue_(value), element_(element) {}

RefPtr<Attr> Attr::create(Document& document, const QualifiedName& name, const AtomicString& value) {
  return adoptRef(new Attr(document, name, value, nullptr));
}
RefPtr<Attr> Attr::createForElement(Element& element, const QualifiedName& name) {
  return adoptRef(new Attr(element.document(), name, AtomicString::null(), &element));
}
const AtomicString& Attr::value() const { return element_ ? element_->getAttribute(name_) : standaloneValue_; }
void Attr::setValue(const AtomicString& value) {
  if (element_)
    element_->setAttribute(name_, value);
  else
    standaloneValue_ = value;
}
void Attr::setOwnerElement(Element* e, const AtomicString& detachedValue) {
  if (!e) standaloneValue_ = detachedValue;
  element_ = e;
}
RefPtr<Node> Attr::cloneNodeSelf(Document& document) const { return Attr::create(document, name_, value()); }
const ScriptWrappable* Attr::wrapperOwner() const { return element_; }

Attr* NamedNodeMap::item(unsigned index) {
  if (index >= element_->attributeCount()) return nullptr;
  return element_->getAttributeNode(AtomicString(element_->attributeAt(index).name.toString()));
}
Attr* NamedNodeMap::getNamedItem(const AtomicString& qualifiedName) { return element_->getAttributeNode(qualifiedName); }
Attr* NamedNodeMap::getNamedItemNS(const AtomicString& namespaceURI, const AtomicString& localName) {
  return element_->getAttributeNodeNS(namespaceURI, localName);
}
RefPtr<Attr> NamedNodeMap::setNamedItem(Attr& attr, ExceptionState& es) { return element_->setAttributeNode(attr, es); }
RefPtr<Attr> NamedNodeMap::removeNamedItem(const AtomicString& qualifiedName, ExceptionState& es) {
  Attr* attr = element_->getAttributeNode(qualifiedName);
  if (!attr) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "No item with name '" + qualifiedName.string() + "' was found.");
    return nullptr;
  }
  return element_->removeAttributeNode(*attr, es);
}
RefPtr<Attr> NamedNodeMap::removeNamedItemNS(const AtomicString& namespaceURI, const AtomicString& localName, ExceptionState& es) {
  Attr* attr = element_->getAttributeNodeNS(namespaceURI, localName);
  if (!attr) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "No item with name '" + localName.string() + "' was found.");
    return nullptr;
  }
  return element_->removeAttributeNode(*attr, es);
}
std::vector<String> NamedNodeMap::supportedPropertyNames() const { return element_->getAttributeNames(); }
const ScriptWrappable* NamedNodeMap::wrapperOwner() const { return element_; }

// --- Range (skeleton) -------------------------------------------------------------------------

unsigned nodeLength(const Node& node) {
  if (node.isCharacterDataNode()) return static_cast<const CharacterData&>(node).length();
  if (node.isDocumentTypeNode() || node.isAttributeNode()) return 0;
  return static_cast<unsigned>(node.childCount());
}

unsigned nodeIndex(const Node& node) { return NodeTraversal::index(node); }

int compareBoundaryPoints(const BoundaryPoint& a, const BoundaryPoint& b) {
  if (a.node == b.node) return a.offset < b.offset ? -1 : a.offset > b.offset ? 1 : 0;
  if (NodeTraversal::precedes(*b.node, *a.node)) return -compareBoundaryPoints(b, a);
  if (a.node->contains(b.node.get())) {
    Node* child = b.node.get();
    while (child->parentNode() != a.node.get()) child = child->parentNode();
    return nodeIndex(*child) < a.offset ? 1 : -1;
  }
  return -1;
}

RefPtr<StaticRange> StaticRange::create(const BoundaryPoint& start, const BoundaryPoint& end, ExceptionState& es) {
  if (start.node->isDocumentTypeNode() || start.node->isAttributeNode() || end.node->isDocumentTypeNode() || end.node->isAttributeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "Invalid node type.");
    return nullptr;
  }
  auto r = adoptRef(new StaticRange());
  r->start_ = start;
  r->end_ = end;
  return r;
}

bool StaticRange::valid() const {
  if (start_.node->getRootNode() != end_.node->getRootNode()) return false;
  if (start_.offset > nodeLength(*start_.node) || end_.offset > nodeLength(*end_.node)) return false;
  return compareBoundaryPoints(start_, end_) <= 0;
}

Range::Range(Document& document) : document_(&document) {
  start_ = {&document, 0};
  end_ = {&document, 0};
  document.attachRange(*this);
}
Range::~Range() { document_->detachRange(*this); }
RefPtr<Range> Range::create(Document& document) { return adoptRef(new Range(document)); }

Node* Range::commonAncestorContainer() const { return NodeTraversal::commonAncestor(*start_.node, *end_.node); }

void Range::setBoundary(BoundaryPoint& bp, Node& node, unsigned offset, bool isStart, ExceptionState& es) {
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  if (offset > nodeLength(node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is larger than the node's length (" + String::number(nodeLength(node)) + ").");
    return;
  }
  BoundaryPoint np{&node, offset};
  bp = np;
  bool differentRoot = start_.node->getRootNode() != end_.node->getRootNode();
  if (isStart) {
    if (differentRoot || compareBoundaryPoints(np, end_) > 0) end_ = np;
  } else {
    if (differentRoot || compareBoundaryPoints(np, start_) < 0) start_ = np;
  }
}

void Range::setStart(Node& node, unsigned offset, ExceptionState& es) { setBoundary(start_, node, offset, true, es); }
void Range::setEnd(Node& node, unsigned offset, ExceptionState& es) { setBoundary(end_, node, offset, false, es); }
void Range::setStartBefore(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  setStart(*node.parentNode(), nodeIndex(node), es);
}
void Range::setStartAfter(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  setStart(*node.parentNode(), nodeIndex(node) + 1, es);
}
void Range::setEndBefore(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  setEnd(*node.parentNode(), nodeIndex(node), es);
}
void Range::setEndAfter(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  setEnd(*node.parentNode(), nodeIndex(node) + 1, es);
}
void Range::collapse(bool toStart) {
  if (toStart)
    end_ = start_;
  else
    start_ = end_;
}
void Range::selectNode(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  unsigned index = nodeIndex(node);
  start_ = {node.parentNode(), index};
  end_ = {node.parentNode(), index + 1};
}
void Range::selectNodeContents(Node& node, ExceptionState& es) {
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  start_ = {&node, 0};
  end_ = {&node, nodeLength(node)};
}
short Range::compareBoundaryPointsWith(CompareHow how, const Range& source, ExceptionState& es) const {
  if (how > kEndToStart) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "Invalid comparison method.");
    return 0;
  }
  if (start_.node->getRootNode() != source.start_.node->getRootNode()) {
    es.throwDOMException(DOMExceptionCode::WrongDocumentError, "The two ranges are in separate documents.");
    return 0;
  }
  switch (how) {
    case kStartToStart: return static_cast<short>(compareBoundaryPoints(start_, source.start_));
    case kStartToEnd: return static_cast<short>(compareBoundaryPoints(end_, source.start_));
    case kEndToEnd: return static_cast<short>(compareBoundaryPoints(end_, source.end_));
    case kEndToStart: return static_cast<short>(compareBoundaryPoints(start_, source.end_));
  }
  return 0;
}
void Range::deleteContents(ExceptionState&) {}
RefPtr<DocumentFragment> Range::extractContents(ExceptionState&) { return DocumentFragment::create(*document_); }
RefPtr<DocumentFragment> Range::cloneContents(ExceptionState&) { return DocumentFragment::create(*document_); }
void Range::insertNode(RefPtr<Node> node, ExceptionState& es) {
  Node* parent = start_.node.get();
  Node* ref = nullptr;
  if (parent->isTextNode()) {
    ref = parent->nextSibling();
    parent = parent->parentNode();
  } else {
    ref = NodeTraversal::childAt(static_cast<ContainerNode&>(*parent), start_.offset);
  }
  if (parent) parent->insertBefore(std::move(node), ref, es);
}
void Range::surroundContents(RefPtr<Node>, ExceptionState& es) { es.throwDOMException(DOMExceptionCode::NotSupportedError, "Not implemented."); }
RefPtr<Range> Range::cloneRange() const {
  RefPtr<Range> r = create(*document_);
  r->start_ = start_;
  r->end_ = end_;
  return r;
}
bool Range::isPointInRange(const Node& node, unsigned offset, ExceptionState& es) const {
  if (node.getRootNode() != start_.node->getRootNode()) return false;
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "DocumentType node.");
    return false;
  }
  if (offset > nodeLength(node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "Offset out of range.");
    return false;
  }
  BoundaryPoint bp{const_cast<Node*>(&node), offset};
  return compareBoundaryPoints(bp, start_) >= 0 && compareBoundaryPoints(bp, end_) <= 0;
}
short Range::comparePoint(const Node& node, unsigned offset, ExceptionState& es) const {
  if (node.getRootNode() != start_.node->getRootNode()) {
    es.throwDOMException(DOMExceptionCode::WrongDocumentError, "Different root.");
    return 0;
  }
  BoundaryPoint bp{const_cast<Node*>(&node), offset};
  if (compareBoundaryPoints(bp, start_) < 0) return -1;
  if (compareBoundaryPoints(bp, end_) > 0) return 1;
  return 0;
}
bool Range::intersectsNode(const Node& node) const {
  if (node.getRootNode() != start_.node->getRootNode()) return false;
  ContainerNode* parent = node.parentNode();
  if (!parent) return true;
  unsigned offset = nodeIndex(node);
  BoundaryPoint before{parent, offset}, after{parent, offset + 1};
  return compareBoundaryPoints(before, end_) < 0 && compareBoundaryPoints(after, start_) > 0;
}
String Range::toString() const {
  StringBuilder sb;
  if (start_.node == end_.node && start_.node->isTextNode()) {
    return static_cast<CharacterData*>(start_.node.get())->data().substring(start_.offset, end_.offset - start_.offset);
  }
  if (start_.node->isTextNode()) sb.append(static_cast<CharacterData*>(start_.node.get())->data().substring(start_.offset));
  for (Node* n = NodeTraversal::next(*start_.node); n && n != end_.node.get(); n = NodeTraversal::next(*n)) {
    if (!n->isTextNode()) continue;
    if (start_.node->contains(n) && !start_.node->isTextNode()) {
      // Only text after the start offset within start container.
      Node* child = n;
      while (child->parentNode() != start_.node.get()) child = child->parentNode();
      if (nodeIndex(*child) < start_.offset) continue;
    }
    if (end_.node->contains(n) && !end_.node->isTextNode()) {
      Node* child = n;
      while (child->parentNode() != end_.node.get()) child = child->parentNode();
      if (nodeIndex(*child) >= end_.offset) continue;
    }
    sb.append(static_cast<CharacterData*>(n)->data());
  }
  if (end_.node->isTextNode() && end_.node != start_.node) sb.append(static_cast<CharacterData*>(end_.node.get())->data().substring(0, end_.offset));
  return sb.releaseString();
}
void Range::nodeWillBeRemoved(Node& node) {
  ContainerNode* parent = node.parentNode();
  if (!parent) return;
  unsigned index = nodeIndex(node);
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (node.contains(bp->node.get())) {
      *bp = {parent, index};
    } else if (bp->node == parent && bp->offset > index) {
      bp->offset--;
    }
  }
}
void Range::didInsertNode(Node& parent, unsigned index, unsigned count) {
  for (BoundaryPoint* bp : {&start_, &end_})
    if (bp->node == &parent && bp->offset > index) bp->offset += count;
}
void Range::didReplaceData(Node& node, unsigned offset, unsigned count, unsigned dataLength) {
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (bp->node != &node) continue;
    if (bp->offset > offset && bp->offset <= offset + count) bp->offset = offset;
    else if (bp->offset > offset + count) bp->offset = bp->offset + dataLength - count;
  }
}
void Range::didSplitText(Text& oldNode, Text& newNode, unsigned offset) {
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (bp->node == &oldNode && bp->offset > offset) *bp = {&newNode, bp->offset - offset};
    else if (bp->node == oldNode.parentNode() && bp->offset == nodeIndex(oldNode) + 1) bp->offset++;
  }
}
void Range::didMergeText(Text& removed, Text& into, unsigned offsetInto) {
  for (BoundaryPoint* bp : {&start_, &end_})
    if (bp->node == &removed) *bp = {&into, bp->offset + offsetInto};
}

// --- Selection (skeleton) -------------------------------------------------------------------------

Selection::Selection(Document& document) : document_(&document) {}
Node* Selection::anchorNode() const { return range_ ? (backward_ ? range_->endContainer() : range_->startContainer()) : nullptr; }
unsigned Selection::anchorOffset() const { return range_ ? (backward_ ? range_->endOffset() : range_->startOffset()) : 0; }
Node* Selection::focusNode() const { return range_ ? (backward_ ? range_->startContainer() : range_->endContainer()) : nullptr; }
unsigned Selection::focusOffset() const { return range_ ? (backward_ ? range_->startOffset() : range_->endOffset()) : 0; }
bool Selection::isCollapsed() const { return !range_ || range_->collapsed(); }
String Selection::type() const { return !range_ ? "None" : range_->collapsed() ? "Caret" : "Range"; }
String Selection::direction() const { return !range_ ? "none" : backward_ ? "backward" : "forward"; }
Range* Selection::getRangeAt(unsigned index, ExceptionState& es) const {
  if (index != 0 || !range_) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, String::number(index) + " is not a valid index.");
    return nullptr;
  }
  return range_.get();
}
void Selection::addRange(Range& range) {
  if (range_) return;
  range_ = &range;
  backward_ = false;
  didChange();
}
void Selection::removeRange(Range& range, ExceptionState& es) {
  if (range_.get() != &range) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The given range isn't in the selection.");
    return;
  }
  range_ = nullptr;
  didChange();
}
void Selection::removeAllRanges() {
  range_ = nullptr;
  didChange();
}
void Selection::collapse(Node* node, unsigned offset, ExceptionState& es) {
  if (!node) {
    removeAllRanges();
    return;
  }
  if (offset > nodeLength(*node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "Offset out of range.");
    return;
  }
  if (node->getRootNode() != document_) return;
  RefPtr<Range> r = Range::create(*document_);
  r->setStart(*node, offset, es);
  r->setEnd(*node, offset, es);
  range_ = r;
  backward_ = false;
  didChange();
}
void Selection::collapseToStart(ExceptionState& es) {
  if (!range_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "There is no selection.");
    return;
  }
  collapse(range_->startContainer(), range_->startOffset(), es);
}
void Selection::collapseToEnd(ExceptionState& es) {
  if (!range_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "There is no selection.");
    return;
  }
  collapse(range_->endContainer(), range_->endOffset(), es);
}
void Selection::extend(Node& node, unsigned offset, ExceptionState& es) {
  if (!range_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "There is no selection.");
    return;
  }
  BoundaryPoint anchor{anchorNode(), anchorOffset()}, focus{&node, offset};
  RefPtr<Range> r = Range::create(*document_);
  if (compareBoundaryPoints(anchor, focus) <= 0) {
    r->setStart(*anchor.node, anchor.offset, es);
    r->setEnd(node, offset, es);
    backward_ = false;
  } else {
    r->setStart(node, offset, es);
    r->setEnd(*anchor.node, anchor.offset, es);
    backward_ = true;
  }
  range_ = r;
  didChange();
}
void Selection::setBaseAndExtent(Node& anchor, unsigned anchorOffset, Node& focus, unsigned focusOffset, ExceptionState& es) {
  collapse(&anchor, anchorOffset, es);
  if (!es.hadException()) extend(focus, focusOffset, es);
}
void Selection::selectAllChildren(Node& node, ExceptionState& es) {
  RefPtr<Range> r = Range::create(*document_);
  r->selectNodeContents(node, es);
  range_ = r;
  backward_ = false;
  didChange();
}
void Selection::modify(const String&, const String&, const String&) {}
void Selection::deleteFromDocument(ExceptionState& es) {
  if (range_) range_->deleteContents(es);
}
bool Selection::containsNode(const Node& node, bool allowPartial) const {
  if (!range_) return false;
  if (allowPartial) return range_->intersectsNode(node);
  if (!node.parentNode()) return false;
  BoundaryPoint before{node.parentNode(), nodeIndex(node)}, after{node.parentNode(), nodeIndex(node) + 1};
  return compareBoundaryPoints(range_->start(), before) <= 0 && compareBoundaryPoints(range_->end(), after) >= 0;
}
String Selection::toString() const { return range_ ? range_->toString() : String::emptyString(); }
void Selection::didChange() {
  if (EventLoop* loop = document_->eventLoop()) {
    RefPtr<Document> doc(document_);
    loop->postTask(TaskSource::UserInteraction, [doc] { doc->dispatchSimpleEvent(AtomicString("selectionchange")); });
  }
}
const ScriptWrappable* Selection::wrapperOwner() const { return document_; }

// --- MutationObserver (skeleton: records queued, delivered on checkpoint) ---------------------

namespace {
std::unordered_map<const Node*, std::vector<MutationObserver::Registration*>>& registrations() {
  static auto* m = new std::unordered_map<const Node*, std::vector<MutationObserver::Registration*>>();
  return *m;
}
std::vector<MutationObserver*>& pendingObservers() {
  static auto* v = new std::vector<MutationObserver*>();
  return *v;
}
}  // namespace

String MutationRecord::typeName() const {
  switch (type) {
    case Type::Attributes: return "attributes";
    case Type::CharacterData: return "characterData";
    case Type::ChildList: return "childList";
  }
  return String();
}

MutationObserver::MutationObserver(RefPtr<MutationCallback> callback) : callback_(std::move(callback)) {}
MutationObserver::~MutationObserver() { disconnect(); }

void MutationObserver::observe(Node& target, const MutationObserverInit& options, ExceptionState& es) {
  MutationObserverInit o = options;
  if (!o.attributesSpecified && (o.attributeOldValueSpecified || o.attributeFilterSpecified)) o.attributes = true;
  if (!o.characterDataSpecified && o.characterDataOldValueSpecified) o.characterData = true;
  if (!o.childList && !o.attributes && !o.characterData) {
    es.throwTypeError("The options object must set at least one of 'attributes', 'characterData', or 'childList' to true.");
    return;
  }
  if (o.attributeOldValue && !o.attributes) {
    es.throwTypeError("The options object may only set 'attributeOldValue' to true when 'attributes' is true or not present.");
    return;
  }
  if (o.characterDataOldValue && !o.characterData) {
    es.throwTypeError("The options object may only set 'characterDataOldValue' to true when 'characterData' is true or not present.");
    return;
  }
  for (auto& reg : registrations_)
    if (reg->node == &target) {
      reg->options = o;
      return;
    }
  auto reg = std::make_unique<Registration>(Registration{this, o, &target, {}});
  registrations()[&target].push_back(reg.get());
  registrations_.push_back(std::move(reg));
  nodes_.push_back(&target);
}

void MutationObserver::disconnect() {
  for (auto& reg : registrations_) {
    auto& list = registrations()[reg->node];
    list.erase(std::remove(list.begin(), list.end(), reg.get()), list.end());
  }
  registrations_.clear();
  nodes_.clear();
  records_.clear();
}

std::vector<RefPtr<MutationRecord>> MutationObserver::takeRecords() {
  auto out = std::move(records_);
  records_.clear();
  return out;
}

void MutationObserver::enqueueRecord(RefPtr<MutationRecord> record) {
  records_.push_back(std::move(record));
  auto& pending = pendingObservers();
  if (std::find(pending.begin(), pending.end(), this) == pending.end()) {
    pending.push_back(this);
    if (!nodes_.empty()) nodes_.front()->document().eventLoop()->queueMicrotask([] { MutationObserver::deliverAll(); });
  }
}

void MutationObserver::traceJS(JSTracer& tracer) const {
  if (callback_) callback_->traceJS(tracer);
}

const std::vector<MutationObserver::Registration*>* MutationObserver::registrationsFor(const Node& node) {
  auto it = registrations().find(&node);
  return it == registrations().end() ? nullptr : &it->second;
}

namespace {
template <typename Fn>
void forInterestedObservers(Node& target, Fn fn) {
  // DOM "queue a mutation record": walk inclusive ancestors.
  std::vector<std::pair<MutationObserver*, const MutationObserverInit*>> interested;
  for (Node* n = &target; n; n = n->parentNode()) {
    auto* regs = MutationObserver::registrationsFor(*n);
    if (!regs) continue;
    for (auto* reg : *regs) {
      if (n != &target && !reg->options.subtree) continue;
      bool already = false;
      for (auto& [obs, _] : interested)
        if (obs == reg->observer) already = true;
      if (!already) interested.emplace_back(reg->observer, &reg->options);
    }
  }
  for (auto& [observer, options] : interested) fn(*observer, *options);
}
}  // namespace

void MutationObserver::queueAttributeRecord(Element& target, const QualifiedName& name, const AtomicString& oldValue) {
  forInterestedObservers(target, [&](MutationObserver& obs, const MutationObserverInit& o) {
    if (!o.attributes) return;
    if (o.attributeFilterSpecified && name.namespaceURI().isNull() &&
        std::find(o.attributeFilter.begin(), o.attributeFilter.end(), name.localName()) == o.attributeFilter.end())
      return;
    if (o.attributeFilterSpecified && !name.namespaceURI().isNull()) return;
    auto rec = makeRef<MutationRecord>();
    rec->type = MutationRecord::Type::Attributes;
    rec->target = &target;
    rec->attributeName = name.localName();
    rec->attributeNamespace = name.namespaceURI();
    if (o.attributeOldValue) rec->oldValue = oldValue.string();
    obs.enqueueRecord(std::move(rec));
  });
}

void MutationObserver::queueCharacterDataRecord(CharacterData& target, const String& oldValue) {
  forInterestedObservers(target, [&](MutationObserver& obs, const MutationObserverInit& o) {
    if (!o.characterData) return;
    auto rec = makeRef<MutationRecord>();
    rec->type = MutationRecord::Type::CharacterData;
    rec->target = &target;
    if (o.characterDataOldValue) rec->oldValue = oldValue;
    obs.enqueueRecord(std::move(rec));
  });
}

void MutationObserver::queueChildListRecord(Node& target, std::vector<RefPtr<Node>> added, std::vector<RefPtr<Node>> removed,
                                            Node* previousSibling, Node* nextSibling) {
  if (registrations().empty()) return;
  forInterestedObservers(target, [&](MutationObserver& obs, const MutationObserverInit& o) {
    if (!o.childList) return;
    auto rec = makeRef<MutationRecord>();
    rec->type = MutationRecord::Type::ChildList;
    rec->target = &target;
    rec->addedNodes = added;
    rec->removedNodes = removed;
    rec->previousSibling = previousSibling;
    rec->nextSibling = nextSibling;
    obs.enqueueRecord(std::move(rec));
  });
}

void MutationObserver::deliverAll() {
  auto pending = std::move(pendingObservers());
  pendingObservers().clear();
  for (MutationObserver* obs : pending) {
    RefPtr<MutationObserver> keep(obs);
    auto records = obs->takeRecords();
    if (!records.empty() && obs->callback_) obs->callback_->call(records, *obs);
  }
}

void MutationObserver::nodeWillBeDestroyed(Node& node) {
  auto it = registrations().find(&node);
  if (it == registrations().end()) return;
  for (auto* reg : it->second) {
    auto& regs = reg->observer->registrations_;
    regs.erase(std::remove_if(regs.begin(), regs.end(), [&](const std::unique_ptr<Registration>& r) { return r.get() == reg; }), regs.end());
    auto& nodes = reg->observer->nodes_;
    nodes.erase(std::remove(nodes.begin(), nodes.end(), &node), nodes.end());
  }
  registrations().erase(it);
}

// --- NodeIterator / TreeWalker ----------------------------------------------------------------------

NodeIterator::NodeIterator(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter)
    : root_(&root), reference_(&root), whatToShow_(whatToShow), filter_(std::move(filter)) {}
NodeIterator::~NodeIterator() = default;

uint16_t NodeIterator::filterNode(Node& node, ExceptionState& es) {
  if (active_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Filter function can't be recursive");
    return NodeFilter::kFilterReject;
  }
  unsigned n = static_cast<unsigned>(node.nodeType());
  if (!((1u << (n - 1)) & whatToShow_)) return NodeFilter::kFilterSkip;
  if (!filter_) return NodeFilter::kFilterAccept;
  active_ = true;
  uint16_t r = filter_->acceptNode(node, es);
  active_ = false;
  return r;
}

Node* NodeIterator::traverse(bool forward, ExceptionState& es) {
  Node* node = reference_.get();
  bool before = pointerBefore_;
  while (true) {
    if (forward) {
      if (!before) {
        node = NodeTraversal::next(*node, root_.get());
        if (!node) return nullptr;
      }
      before = false;
    } else {
      if (before) {
        node = NodeTraversal::previous(*node, root_.get());
        if (!node) return nullptr;
      }
      before = true;
    }
    uint16_t r = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (r == NodeFilter::kFilterAccept) break;
  }
  reference_ = node;
  pointerBefore_ = before;
  return node;
}

Node* NodeIterator::nextNode(ExceptionState& es) { return traverse(true, es); }
Node* NodeIterator::previousNode(ExceptionState& es) { return traverse(false, es); }
void NodeIterator::nodeWillBeRemoved(Node&) {}
void NodeIterator::traceJS(JSTracer& tracer) const {
  if (filter_) filter_->traceJS(tracer);
}

TreeWalker::TreeWalker(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter)
    : root_(&root), current_(&root), whatToShow_(whatToShow), filter_(std::move(filter)) {}

uint16_t TreeWalker::filterNode(Node& node, ExceptionState& es) {
  if (active_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Filter function can't be recursive");
    return NodeFilter::kFilterReject;
  }
  unsigned n = static_cast<unsigned>(node.nodeType());
  if (!((1u << (n - 1)) & whatToShow_)) return NodeFilter::kFilterSkip;
  if (!filter_) return NodeFilter::kFilterAccept;
  active_ = true;
  uint16_t r = filter_->acceptNode(node, es);
  active_ = false;
  return r;
}

Node* TreeWalker::parentNode(ExceptionState& es) {
  for (Node* n = current_.get(); n && n != root_.get(); n = n->parentNode()) {
    Node* p = n->parentNode();
    if (!p) break;
    if (filterNode(*p, es) == NodeFilter::kFilterAccept) {
      current_ = p;
      return p;
    }
    if (es.hadException()) return nullptr;
    n = p;
    if (n == root_.get()) break;
    // continue loop with n's parent
    if (!n->parentNode()) break;
    Node* pp = n->parentNode();
    (void)pp;
  }
  return nullptr;
}

Node* TreeWalker::traverseChildren(bool first, ExceptionState& es) {
  Node* node = first ? current_->firstChild() : current_->lastChild();
  while (node) {
    uint16_t r = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (r == NodeFilter::kFilterAccept) {
      current_ = node;
      return node;
    }
    if (r == NodeFilter::kFilterSkip) {
      Node* child = first ? node->firstChild() : node->lastChild();
      if (child) {
        node = child;
        continue;
      }
    }
    while (node) {
      Node* sibling = first ? node->nextSibling() : node->previousSibling();
      if (sibling) {
        node = sibling;
        break;
      }
      Node* parent = node->parentNode();
      if (!parent || parent == root_.get() || parent == current_.get()) return nullptr;
      node = parent;
    }
  }
  return nullptr;
}

Node* TreeWalker::firstChild(ExceptionState& es) { return traverseChildren(true, es); }
Node* TreeWalker::lastChild(ExceptionState& es) { return traverseChildren(false, es); }

Node* TreeWalker::traverseSiblings(bool next, ExceptionState& es) {
  Node* node = current_.get();
  if (node == root_.get()) return nullptr;
  while (true) {
    Node* sibling = next ? node->nextSibling() : node->previousSibling();
    while (sibling) {
      node = sibling;
      uint16_t r = filterNode(*node, es);
      if (es.hadException()) return nullptr;
      if (r == NodeFilter::kFilterAccept) {
        current_ = node;
        return node;
      }
      sibling = next ? node->firstChild() : node->lastChild();
      if (r == NodeFilter::kFilterReject || !sibling) sibling = next ? node->nextSibling() : node->previousSibling();
    }
    node = node->parentNode();
    if (!node || node == root_.get()) return nullptr;
    uint16_t r = filterNode(*node, es);
    if (es.hadException() || r == NodeFilter::kFilterAccept) return nullptr;
  }
}

Node* TreeWalker::nextSibling(ExceptionState& es) { return traverseSiblings(true, es); }
Node* TreeWalker::previousSibling(ExceptionState& es) { return traverseSiblings(false, es); }

Node* TreeWalker::previousNode(ExceptionState& es) {
  Node* node = current_.get();
  while (node != root_.get()) {
    Node* sibling = node->previousSibling();
    while (sibling) {
      node = sibling;
      uint16_t r = filterNode(*node, es);
      if (es.hadException()) return nullptr;
      while (r != NodeFilter::kFilterReject && node->lastChild()) {
        node = node->lastChild();
        r = filterNode(*node, es);
        if (es.hadException()) return nullptr;
      }
      if (r == NodeFilter::kFilterAccept) {
        current_ = node;
        return node;
      }
      sibling = node->previousSibling();
    }
    if (node == root_.get() || !node->parentNode()) return nullptr;
    node = node->parentNode();
    uint16_t r = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (r == NodeFilter::kFilterAccept) {
      current_ = node;
      return node;
    }
  }
  return nullptr;
}

Node* TreeWalker::nextNode(ExceptionState& es) {
  Node* node = current_.get();
  uint16_t result = NodeFilter::kFilterAccept;
  while (true) {
    while (result != NodeFilter::kFilterReject && node->firstChild()) {
      node = node->firstChild();
      result = filterNode(*node, es);
      if (es.hadException()) return nullptr;
      if (result == NodeFilter::kFilterAccept) {
        current_ = node;
        return node;
      }
    }
    Node* sibling = nullptr;
    Node* temp = node;
    while (temp) {
      if (temp == root_.get()) return nullptr;
      sibling = temp->nextSibling();
      if (sibling) {
        node = sibling;
        break;
      }
      temp = temp->parentNode();
    }
    if (!sibling) return nullptr;
    result = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (result == NodeFilter::kFilterAccept) {
      current_ = node;
      return node;
    }
  }
}

void TreeWalker::traceJS(JSTracer& tracer) const {
  if (filter_) filter_->traceJS(tracer);
}

// --- Custom elements (skeleton) ------------------------------------------------------------------

bool CustomElementDefinition::observesAttribute(const AtomicString& attr) const {
  return std::find(observedAttributes.begin(), observedAttributes.end(), attr) != observedAttributes.end();
}

CustomElementRegistry::CustomElementRegistry() = default;

bool CustomElementRegistry::isValidCustomElementName(const AtomicString& name) {
  if (name.isEmpty() || !isASCIILower(name[0]) || !name.string().contains(u'-')) return false;
  for (char16_t c : name.view())
    if (isASCIIUpper(c)) return false;
  static const char* const kReserved[] = {"annotation-xml", "color-profile", "font-face", "font-face-src", "font-face-uri",
                                          "font-face-format", "font-face-name", "missing-glyph"};
  for (const char* r : kReserved)
    if (name == r) return false;
  return true;
}

void CustomElementRegistry::define(const AtomicString& name, RefPtr<CustomElementConstructor> constructor,
                                   const std::vector<AtomicString>& observedAttributes, const DefineOptions& options, bool disableShadow,
                                   bool disableInternals, bool formAssociated, ExceptionState& es) {
  if (!isValidCustomElementName(name)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "\"" + name.string() + "\" is not a valid custom element name");
    return;
  }
  if (definitions_.count(name)) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "the name \"" + name.string() + "\" has already been used with this registry");
    return;
  }
  if (definitionForConstructor(*constructor)) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "this constructor has already been used with this registry");
    return;
  }
  auto def = makeRef<CustomElementDefinition>();
  def->name = name;
  def->localName = options.extends.isNull() ? name : options.extends;
  def->constructor = std::move(constructor);
  def->observedAttributes = observedAttributes;
  def->disableShadow = disableShadow;
  def->disableInternals = disableInternals;
  def->formAssociated = formAssociated;
  def->hasConnectedCallback = def->constructor->hasCallback("connectedCallback");
  def->hasDisconnectedCallback = def->constructor->hasCallback("disconnectedCallback");
  def->hasAdoptedCallback = def->constructor->hasCallback("adoptedCallback");
  def->hasAttributeChangedCallback = def->constructor->hasCallback("attributeChangedCallback");
  definitions_[name] = def;
  auto it = whenDefined_.find(name);
  if (it != whenDefined_.end()) {
    auto callbacks = std::move(it->second);
    whenDefined_.erase(it);
    for (auto& cb : callbacks) cb();
  }
}

CustomElementDefinition* CustomElementRegistry::get(const AtomicString& name) const {
  auto it = definitions_.find(name);
  return it == definitions_.end() ? nullptr : it->second.get();
}

CustomElementDefinition* CustomElementRegistry::lookup(const AtomicString& namespaceURI, const AtomicString& localName, const AtomicString& isValue) const {
  if (namespaceURI != ns_names::kHTML) return nullptr;
  for (auto& [name, def] : definitions_) {
    if (def->localName != localName) continue;
    if (def->name == localName || def->name == isValue) return def.get();
  }
  return nullptr;
}

CustomElementDefinition* CustomElementRegistry::definitionForConstructor(const CustomElementConstructor& ctor) const {
  for (auto& [name, def] : definitions_)
    if (def->constructor->isSameConstructor(ctor)) return def.get();
  return nullptr;
}

AtomicString CustomElementRegistry::getName(const CustomElementConstructor& ctor) const {
  CustomElementDefinition* def = definitionForConstructor(ctor);
  return def ? def->name : AtomicString::null();
}

void CustomElementRegistry::addWhenDefinedCallback(const AtomicString& name, std::function<void()> callback) {
  if (definitions_.count(name)) {
    callback();
    return;
  }
  whenDefined_[name].push_back(std::move(callback));
}

void CustomElementRegistry::upgrade(Node& root) {
  for (Node* n = &root; n; n = ShadowIncludingTraversal::next(*n, &root))
    if (n->isElementNode()) tryToUpgrade(static_cast<Element&>(*n));
}

void CustomElementRegistry::tryToUpgrade(Element& element) {
  if (element.customElementState() != Element::kUndefined) return;
  if (CustomElementDefinition* def = lookup(element.namespaceURI(), element.localName(), element.isValue()))
    CustomElementReactionQueue::enqueueUpgradeReaction(element, *def);
}

void CustomElementRegistry::traceJS(JSTracer& tracer) const {
  for (auto& [name, def] : definitions_)
    if (def->constructor) def->constructor->traceJS(tracer);
}

namespace {
CEReactionsScope* g_currentScope = nullptr;
struct PendingReaction {
  enum class Kind { Upgrade, Callback } kind;
  RefPtr<CustomElementDefinition> definition;
  std::string callback;
  std::vector<String> args;
};
std::unordered_map<Element*, std::vector<PendingReaction>>& reactionQueues() {
  static auto* q = new std::unordered_map<Element*, std::vector<PendingReaction>>();
  return *q;
}
std::vector<RefPtr<Element>>& backupQueue() {
  static auto* q = new std::vector<RefPtr<Element>>();
  return *q;
}
bool g_backupQueueScheduled = false;

void enqueueElement(Element& element) {
  if (CEReactionsScope* scope = CEReactionsScope::current()) {
    scope->enqueue(element);
    return;
  }
  backupQueue().push_back(&element);
  if (!g_backupQueueScheduled) {
    g_backupQueueScheduled = true;
    element.document().eventLoop()->queueMicrotask([] { CustomElementReactionQueue::processBackupQueue(); });
  }
}
}  // namespace

void CustomElementReactionQueue::enqueueCallbackReaction(Element& element, const char* callback, std::vector<String> args) {
  CustomElementDefinition* def = element.customElementDefinition();
  if (!def || !def->constructor->hasCallback(callback)) return;
  reactionQueues()[&element].push_back({PendingReaction::Kind::Callback, def, callback, std::move(args)});
  enqueueElement(element);
}

void CustomElementReactionQueue::enqueueUpgradeReaction(Element& element, CustomElementDefinition& definition) {
  reactionQueues()[&element].push_back({PendingReaction::Kind::Upgrade, &definition, "", {}});
  enqueueElement(element);
}

void CustomElementReactionQueue::invokeReactions(Element& element) {
  auto it = reactionQueues().find(&element);
  if (it == reactionQueues().end()) return;
  auto reactions = std::move(it->second);
  reactionQueues().erase(it);
  for (PendingReaction& r : reactions) {
    if (r.kind == PendingReaction::Kind::Upgrade)
      upgradeElement(element, *r.definition);
    else if (r.definition && r.definition->constructor)
      r.definition->constructor->invokeCallback(r.callback.c_str(), element, r.args);
  }
}

void CustomElementReactionQueue::processBackupQueue() {
  g_backupQueueScheduled = false;
  auto queue = std::move(backupQueue());
  backupQueue().clear();
  for (auto& e : queue) invokeReactions(*e);
}

void CustomElementReactionQueue::elementWillBeDestroyed(Element& element) { reactionQueues().erase(&element); }

CEReactionsScope::CEReactionsScope() : previous_(g_currentScope) { g_currentScope = this; }
CEReactionsScope::~CEReactionsScope() {
  g_currentScope = previous_;
  for (auto& e : queue_) CustomElementReactionQueue::invokeReactions(*e);
}
CEReactionsScope* CEReactionsScope::current() { return g_currentScope; }
void CEReactionsScope::enqueue(Element& element) { queue_.push_back(&element); }

void upgradeElement(Element& element, CustomElementDefinition& definition) {
  if (element.customElementState() != Element::kUndefined) return;
  element.setCustomElementDefinition(&definition);
  element.setCustomElementState(Element::kFailed);
  // attributeChangedCallback for existing attributes, connectedCallback if connected.
  for (const Attribute& a : element.attributes())
    if (definition.observesAttribute(a.name.localName()))
      definition.constructor->invokeCallback("attributeChangedCallback", element,
                                             {a.name.localName().string(), String(), a.value.string(), a.name.namespaceURI().string()});
  ExceptionState es;
  if (!definition.constructor->construct(element, es)) {
    element.setCustomElementState(Element::kFailed);
    return;
  }
  element.setCustomElementState(Element::kCustom);
  if (element.isConnected() && definition.hasConnectedCallback) definition.constructor->invokeCallback("connectedCallback", element, {});
  if (element.document().renderingHost()) element.document().renderingHost()->pseudoStateChanged(element, "defined");
}

// --- AbortController / AbortSignal --------------------------------------------------------------------

RefPtr<AbortSignal> AbortSignal::create(Document& document) { return adoptRef(new AbortSignal(document)); }
RefPtr<AbortSignal> AbortSignal::abort(Document& document, void* reason) {
  auto s = create(document);
  s->aborted_ = true;
  s->reason_ = reason;
  return s;
}
RefPtr<AbortSignal> AbortSignal::timeout(Document& document, double milliseconds) {
  auto s = create(document);
  document.eventLoop()->postDelayedTask(TaskSource::Timer, milliseconds / 1000.0, [s] { s->signalAbort(nullptr); });
  return s;
}
RefPtr<AbortSignal> AbortSignal::any(Document& document, const std::vector<RefPtr<AbortSignal>>& signals) {
  auto s = create(document);
  s->dependent_ = true;
  for (auto& src : signals) {
    if (src->aborted()) {
      s->aborted_ = true;
      s->reason_ = src->reason_;
      return s;
    }
  }
  for (auto& src : signals) {
    s->sourceSignals_.push_back(src);
    src->dependentSignals_.push_back(s.get());
  }
  return s;
}
void AbortSignal::throwIfAborted(ExceptionState& es) const {
  if (aborted_) es.throwDOMException(DOMExceptionCode::AbortError, "signal is aborted without reason");
}
void AbortSignal::signalAbort(void* reason) {
  if (aborted_) return;
  aborted_ = true;
  reason_ = reason;
  auto algorithms = std::move(algorithms_);
  algorithms_.clear();
  for (auto& [h, alg] : algorithms) alg();
  dispatchSimpleEvent(AtomicString("abort"));
  for (AbortSignal* dep : dependentSignals_) dep->signalAbort(reason);
}
size_t AbortSignal::addAlgorithm(Algorithm algorithm) {
  if (aborted_) return 0;
  size_t h = nextHandle_++;
  algorithms_.emplace_back(h, std::move(algorithm));
  return h;
}
void AbortSignal::removeAlgorithm(size_t handle) {
  algorithms_.erase(std::remove_if(algorithms_.begin(), algorithms_.end(), [&](auto& p) { return p.first == handle; }), algorithms_.end());
}
void AbortSignal::traceJS(JSTracer& tracer) const {
  EventTarget::traceJS(tracer);
  if (reason_) tracer.trace(reason_);
}
RefPtr<AbortController> AbortController::create(Document& document) { return adoptRef(new AbortController(AbortSignal::create(document))); }
void AbortController::traceJS(JSTracer& tracer) const { tracer.traceWrapper(*signal_); }

// --- UI events --------------------------------------------------------------------------------------------

namespace {
MouseEvent::OffsetResolver g_offsetResolver = nullptr;
}

void UIEvent::initUIEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail) {
  initEvent(type, bubbles, cancelable);
  view_ = view;
  detail_ = detail;
}

MouseEvent::MouseEvent(const AtomicString& type, const Init& init)
    : UIEvent(type, init), screenX_(init.screenX), screenY_(init.screenY), clientX_(init.clientX), clientY_(init.clientY),
      movementX_(init.movementX), movementY_(init.movementY), mods_(init), button_(init.button), buttons_(init.buttons),
      relatedTarget_(init.relatedTarget) {}

double MouseEvent::pageX() const { return clientX_ + pageOffsetX_; }
double MouseEvent::pageY() const { return clientY_ + pageOffsetY_; }
double MouseEvent::offsetX() const { return g_offsetResolver ? g_offsetResolver(*this).first : pageX(); }
double MouseEvent::offsetY() const { return g_offsetResolver ? g_offsetResolver(*this).second : pageY(); }
void MouseEvent::setOffsetResolver(OffsetResolver r) { g_offsetResolver = r; }

bool MouseEvent::getModifierState(const String& key) const {
  if (key == "Control") return mods_.ctrlKey;
  if (key == "Shift") return mods_.shiftKey;
  if (key == "Alt") return mods_.altKey;
  if (key == "Meta") return mods_.metaKey;
  if (key == "AltGraph") return mods_.modifierAltGraph;
  if (key == "CapsLock") return mods_.modifierCapsLock;
  if (key == "Fn") return mods_.modifierFn;
  if (key == "NumLock") return mods_.modifierNumLock;
  return false;
}

void MouseEvent::initMouseEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail, double sx, double sy,
                                double cx, double cy, bool ctrl, bool alt, bool shift, bool meta, short button, EventTarget* related) {
  initUIEvent(type, bubbles, cancelable, view, detail);
  screenX_ = sx;
  screenY_ = sy;
  clientX_ = cx;
  clientY_ = cy;
  mods_.ctrlKey = ctrl;
  mods_.altKey = alt;
  mods_.shiftKey = shift;
  mods_.metaKey = meta;
  button_ = button;
  relatedTarget_ = related;
}

void MouseEvent::traceJS(JSTracer& tracer) const { UIEvent::traceJS(tracer); }

PointerEvent::PointerEvent(const AtomicString& type, const Init& init) : MouseEvent(type, init), init_(init) {}

bool KeyboardEvent::getModifierState(const String& key) const {
  if (key == "Control") return init_.ctrlKey;
  if (key == "Shift") return init_.shiftKey;
  if (key == "Alt") return init_.altKey;
  if (key == "Meta") return init_.metaKey;
  return false;
}

void KeyboardEvent::initKeyboardEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, const String& key,
                                      unsigned location, bool ctrl, bool alt, bool shift, bool meta) {
  initUIEvent(type, bubbles, cancelable, view, 0);
  init_.key = key;
  init_.location = location;
  init_.ctrlKey = ctrl;
  init_.altKey = alt;
  init_.shiftKey = shift;
  init_.metaKey = meta;
}

void ErrorEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  if (init_.errorHandle) tracer.trace(init_.errorHandle);
}

void PopStateEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  if (state_) tracer.trace(state_);
}

}  // namespace web::dom
