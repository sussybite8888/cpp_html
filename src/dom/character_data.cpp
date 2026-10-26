#include "dom/character_data.h"

#include "dom/document.h"
#include "dom/mutation_observer.h"
#include "dom/range.h"

namespace web::dom {

namespace {
// DOM §5.4 updates "each live range". A range stays registered with the document it was set in after its boundary
// nodes are adopted elsewhere (Document::liveRanges() would miss it), so the process-wide set is filtered by the
// boundary nodes' current document; both boundary points always share one root, hence one document.
template <typename F>
void forEachLiveRange(const Document& document, F&& f) {
  for (Range* r : Range::allLiveRanges())
    if (&r->startContainer()->document() == &document) f(*r);
}
}  // namespace

void CharacterData::setData(const String& data) { replaceDataInternal(0, length(), data.isNull() ? String::emptyString() : data); }

String CharacterData::substringData(unsigned offset, unsigned count, ExceptionState& es) const {
  if (offset > length()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is greater than the node's length (" + String::number(length()) + ").");
    return String();
  }
  return data_.substring(offset, count);
}

void CharacterData::appendData(const String& data) { replaceDataInternal(length(), 0, data); }

void CharacterData::insertData(unsigned offset, const String& data, ExceptionState& es) {
  if (offset > length()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is greater than the node's length (" + String::number(length()) + ").");
    return;
  }
  replaceDataInternal(offset, 0, data);
}

void CharacterData::deleteData(unsigned offset, unsigned count, ExceptionState& es) {
  if (offset > length()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is greater than the node's length (" + String::number(length()) + ").");
    return;
  }
  replaceDataInternal(offset, count, String::emptyString());
}

void CharacterData::replaceData(unsigned offset, unsigned count, const String& data, ExceptionState& es) {
  if (offset > length()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is greater than the node's length (" + String::number(length()) + ").");
    return;
  }
  replaceDataInternal(offset, count, data);
}

void CharacterData::parserAppendData(StringView data) {
  StringBuilder sb;
  sb.append(data_);
  sb.append(data);
  data_ = sb.releaseString();
  document().incrementTreeVersion();
  if (RenderingHost* rendering = document().renderingHost()) {
    rendering->textChanged(*this);
    if (ContainerNode* p = parentNode())
      rendering->childrenChanged(*p, ChildChange{ChildChange::Type::TextChanged, previousSibling(), nextSibling(), this});
  }
}

void CharacterData::replaceDataInternal(unsigned offset, unsigned count, const String& data) {
  // DOM §4.10 "replace data" (offset already checked by the callers).
  RefPtr<CharacterData> protect(this);
  unsigned len = length();
  if (offset > len) offset = len;
  if (count > len - offset) count = len - offset;
  MutationObserver::queueCharacterDataRecord(*this, data_);
  StringBuilder sb;
  sb.append(data_.view().substr(0, offset));
  sb.append(data);
  sb.append(data_.view().substr(offset + count));
  data_ = sb.releaseString();
  forEachLiveRange(document(), [&](Range& r) { r.didReplaceData(*this, offset, count, static_cast<unsigned>(data.length())); });
  document().incrementTreeVersion();
  if (ContainerNode* p = parentNode()) {
    Node::ChildrenChange change{Node::ChildrenChange::Type::TextChanged, this, previousSibling(), nextSibling(), false};
    p->childrenChanged(change);
  }
  if (RenderingHost* rendering = document().renderingHost()) {
    rendering->textChanged(*this);
    if (ContainerNode* p = parentNode())
      rendering->childrenChanged(*p, ChildChange{ChildChange::Type::TextChanged, previousSibling(), nextSibling(), this});
  }
  setNeedsStyleRecalc(StyleChangeType::LocalChange);
}

// --- Text ------------------------------------------------------------------------------------

RefPtr<Text> Text::create(Document& document, const String& data) { return adoptRef(new Text(document, data)); }

RefPtr<Text> Text::splitText(unsigned offset, ExceptionState& es) {
  unsigned len = length();
  if (offset > len) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is larger than the Text node's length.");
    return nullptr;
  }
  // DOM §4.11 "split a Text node". Chrome keeps the node's interface, so a
  // CDATASection splits into two CDATASections.
  unsigned count = len - offset;
  String newData = data_.substring(offset, count);
  RefPtr<Text> newNode = nodeType() == NodeType::CDATASection ? RefPtr<Text>(CDATASection::create(document(), newData)) : Text::create(document(), newData);
  RefPtr<Text> protect(this);
  if (RefPtr<ContainerNode> parent = parentNode()) {
    parent->insertBeforeInternal(newNode, nextSibling(), false);
    forEachLiveRange(document(), [&](Range& r) { r.didSplitText(*this, *newNode, offset); });
  }
  replaceDataInternal(offset, count, String::emptyString());
  return newNode;
}

String Text::wholeText() const {
  const Node* first = this;
  while (first->previousSibling() && first->previousSibling()->isTextNode()) first = first->previousSibling();
  StringBuilder sb;
  for (const Node* n = first; n && n->isTextNode(); n = n->nextSibling()) sb.append(static_cast<const Text*>(n)->data());
  return sb.releaseString();
}

bool Text::containsOnlyWhitespace() const {
  for (char16_t c : data_.view())
    if (!(c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f')) return false;
  return true;
}

RefPtr<Node> Text::cloneNodeSelf(Document& document) const { return Text::create(document, data_); }

RefPtr<CDATASection> CDATASection::create(Document& document, const String& data) { return adoptRef(new CDATASection(document, data)); }
RefPtr<Node> CDATASection::cloneNodeSelf(Document& document) const { return CDATASection::create(document, data_); }

RefPtr<Comment> Comment::create(Document& document, const String& data) { return adoptRef(new Comment(document, data)); }
RefPtr<Node> Comment::cloneNodeSelf(Document& document) const { return Comment::create(document, data_); }

RefPtr<ProcessingInstruction> ProcessingInstruction::create(Document& document, const String& target, const String& data) {
  return adoptRef(new ProcessingInstruction(document, target, data));
}
RefPtr<Node> ProcessingInstruction::cloneNodeSelf(Document& document) const { return ProcessingInstruction::create(document, target_, data_); }

}  // namespace web::dom
