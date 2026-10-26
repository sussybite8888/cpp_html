// DocumentType and DOMImplementation (DOM §4.6, §4.5.1).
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

// --- DocumentType / DOMImplementation --------------------------------------------------------

RefPtr<DocumentType> DocumentType::create(Document& document, const String& name, const String& publicId, const String& systemId) {
  return adoptRef(new DocumentType(document, name, publicId, systemId));
}
RefPtr<Node> DocumentType::cloneNodeSelf(Document& document) const { return DocumentType::create(document, name_, publicId_, systemId_); }

RefPtr<DocumentType> DOMImplementation::createDocumentType(const String& qualifiedName, const String& publicId, const String& systemId, ExceptionState& es) {
  // DOM §4.5.1 createDocumentType(): a valid doctype name (may be empty).
  if (!isValidDoctypeName(qualifiedName.view())) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The qualified name provided ('" + qualifiedName + "') contains an invalid character.");
    return nullptr;
  }
  return DocumentType::create(*document_, qualifiedName, publicId, systemId);
}

RefPtr<Document> DOMImplementation::createDocument(const AtomicString& namespaceURI, const String& qualifiedName, DocumentType* doctype, ExceptionState& es) {
  // DOM §4.5.1 createDocument(): an XMLDocument whose content type follows
  // the namespace; the element is created before the doctype is appended.
  Document::Init init;
  init.type = DocumentType_::XML;
  init.contentType = namespaceURI == ns_names::kHTML ? "application/xhtml+xml" : namespaceURI == ns_names::kSVG ? "image/svg+xml" : "application/xml";
  init.url = url::URL::parse(std::string_view("about:blank"));
  init.inertScripting = true;
  RefPtr<Document> doc = Document::create(init);
  RefPtr<Element> element;
  if (!qualifiedName.isEmpty()) {
    element = doc->createElementNS(namespaceURI, AtomicString(qualifiedName), es);
    if (!element) return nullptr;
  }
  if (doctype) doc->appendChild(doctype, es);
  if (element) doc->appendChild(element, es);
  if (es.hadException()) return nullptr;
  doc->setOrigin(document_->origin());
  return doc;
}

RefPtr<Document> DOMImplementation::createHTMLDocument(const String& title) {
  // DOM §4.5.1 createHTMLDocument().
  Document::Init init;
  init.url = url::URL::parse(std::string_view("about:blank"));
  init.inertScripting = true;
  RefPtr<Document> doc = Document::create(init);
  doc->setOrigin(document_->origin());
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

}  // namespace web::dom
