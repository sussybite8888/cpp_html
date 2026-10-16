// DocumentType (DOM §4.6) and DOMImplementation (DOM §4.5.1).
#pragma once

#include "dom/node.h"

namespace web::dom {

class Document;

class DocumentType final : public Node {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DocumentType> create(Document& document, const String& name, const String& publicId, const String& systemId);
  const String& name() const { return name_; }
  const String& publicId() const { return publicId_; }
  const String& systemId() const { return systemId_; }
  String nodeName() const override { return name_; }
  RefPtr<Node> cloneNodeSelf(Document& document) const override;

 private:
  DocumentType(Document& document, const String& name, const String& publicId, const String& systemId)
      : Node(document, NodeType::DocumentType), name_(name), publicId_(publicId), systemId_(systemId) {}
  String name_, publicId_, systemId_;
};

class DOMImplementation : public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit DOMImplementation(Document& document) : document_(&document) {}
  RefPtr<DocumentType> createDocumentType(const String& qualifiedName, const String& publicId, const String& systemId, ExceptionState& es);
  RefPtr<Document> createDocument(const AtomicString& namespaceURI, const String& qualifiedName, DocumentType* doctype, ExceptionState& es);
  RefPtr<Document> createHTMLDocument(const String& title);
  bool hasFeature() const { return true; }
  const ScriptWrappable* wrapperOwner() const override;

 private:
  Document* document_;
};

}  // namespace web::dom
