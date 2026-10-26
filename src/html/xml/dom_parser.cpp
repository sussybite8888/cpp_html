// DOMParser.parseFromString (HTML DOM parsing and serialization, "The
// DOMParser interface"). Owner: xml-parser.
#include "html/xml/dom_parser.h"

#include "dom/document.h"
#include "dom/execution_context.h"
#include "html/parser/html_parser.h"
#include "html/xml/xml_parser.h"

namespace web::html {

RefPtr<DOMParser> DOMParser::create(dom::ExecutionContext& context, ExceptionState&) { return adoptRef(new DOMParser(context.url())); }

RefPtr<dom::Document> DOMParser::parseFromString(const String& string, DOMParserSupportedType type, ExceptionState&) {
  static const char* const kTypes[] = {"text/html", "text/xml", "application/xml", "application/xhtml+xml", "image/svg+xml"};
  const bool isHTML = type == DOMParserSupportedType::TextHTML;
  // 1. A new Document of the given type and content type, with the URL of the
  // creator's document; scripting stays off for it ("inert").
  dom::Document::Init init;
  init.url = url_;
  init.type = isHTML ? dom::DocumentType_::HTML : dom::DocumentType_::XML;
  init.contentType = kTypes[static_cast<int>(type)];
  init.inertScripting = true;
  RefPtr<dom::Document> document = dom::Document::create(init);
  if (isHTML) {
    // 2. text/html: parse with scripting disabled (the document has no browsing context).
    parseDocument(*document, string.view());
    document->setReadyState(dom::DocumentReadyState::Complete);
  } else {
    // 3. XML types: the XML parser; an error leaves the <parsererror> document.
    parseXMLDocument(*document, string.view());
  }
  return document;
}

}  // namespace web::html
