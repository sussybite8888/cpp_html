// XML parser. Owner: xml-parser. Wave-0 stub (w0-existing): builds nothing
// and reports "not implemented" as a parse error; finish() still runs the
// document's end-of-parsing steps so loads complete.
#include "html/xml/xml_parser.h"

#include "dom/document.h"
#include "dom/shadow_root.h"

namespace web::html {

namespace {
const char kNotImplemented[] = "XML parsing is not implemented yet";
}

struct XMLDocumentParser::Impl {
  Options options;
  bool finished = false;
  XMLParseError error{String(kNotImplemented), 1, 1};
};

XMLDocumentParser::XMLDocumentParser(dom::Document& document, const Options& options)
    : impl_(std::make_unique<Impl>()), document_(&document) {
  impl_->options = options;
  document.setParsing(true);
}

XMLDocumentParser::~XMLDocumentParser() = default;

void XMLDocumentParser::appendBytes(ByteSpan) {}
void XMLDocumentParser::append(StringView) {}

void XMLDocumentParser::finish() {
  if (impl_->finished) return;
  impl_->finished = true;
  document_->finishedParsing();
}

bool XMLDocumentParser::isFinished() const { return impl_->finished; }
bool XMLDocumentParser::hadError() const { return true; }
const XMLParseError& XMLDocumentParser::error() const { return impl_->error; }

bool parseXMLDocument(dom::Document&, StringView, XMLParseError* error) {
  if (error) *error = XMLParseError{String(kNotImplemented), 1, 1};
  return false;
}

RefPtr<dom::DocumentFragment> parseXMLFragment(dom::Element&, StringView, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::SyntaxError, kNotImplemented);
  return nullptr;
}

}  // namespace web::html
