// XML 1.0 (5th ed.) + Namespaces 1.0 streaming parser for XML, XHTML and SVG
// documents, DOMParser and innerHTML in XML documents. Owner after wave 0:
// xml-parser (wave-0 stub in xml_parser.cpp builds nothing and reports an
// error).
#pragma once

#include <memory>

#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/string.h"

namespace web::dom {
class Document;
class DocumentFragment;
class Element;
}  // namespace web::dom

namespace web::html {

struct XMLParseError {
  String message;
  int line = 0, column = 0;
};

class XMLDocumentParser {
 public:
  struct Options {
    // XHTML documents run scripts (html::ScriptRunner) when true.
    bool scriptingEnabled = true;
  };
  XMLDocumentParser(dom::Document& document, const Options& options);
  ~XMLDocumentParser();
  XMLDocumentParser(const XMLDocumentParser&) = delete;
  XMLDocumentParser& operator=(const XMLDocumentParser&) = delete;

  // Byte input (encoding from the XML declaration, BOM or transport).
  void appendBytes(ByteSpan bytes);
  void append(StringView text);
  // End of input. On a well-formedness error the document is replaced by
  // Chrome's <parsererror> document; then Document::finishedParsing runs.
  void finish();
  bool isFinished() const;
  bool hadError() const;
  const XMLParseError& error() const;
  dom::Document& document() const { return *document_; }

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  dom::Document* document_;
};

// Parses `source` into the empty `document` (DOMParser, XHR responseXML).
// Returns false on a well-formedness error, with `error` filled when given.
bool parseXMLDocument(dom::Document& document, StringView source, XMLParseError* error = nullptr);
// XML fragment parsing (DOM Parsing §2.4) for innerHTML/insertAdjacentHTML
// in XML documents; throws SyntaxError when the markup is not well formed.
RefPtr<dom::DocumentFragment> parseXMLFragment(dom::Element& context, StringView markup, ExceptionState& es);

}  // namespace web::html
