// DOMParser (HTML DOM parsing and serialization, "The DOMParser interface").
// `text/html` goes through the HTML parser with scripting disabled; the XML
// types through html::XMLDocumentParser. Owner: xml-parser (manifest
// src/html/manifests/dom_parser.json).
#pragma once

#include "base/ref_counted.h"
#include "base/exception_state.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "url/url.h"

namespace web::dom {
class Document;
class ExecutionContext;
}  // namespace web::dom

namespace web::html {

// The IDL enum DOMParserSupportedType.
enum class DOMParserSupportedType : uint8_t { TextHTML, TextXML, ApplicationXML, ApplicationXHTMLXML, ImageSVGXML };

class DOMParser final : public RefCounted<DOMParser>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // `new DOMParser()`: documents it creates get the URL of the creator's document.
  static RefPtr<DOMParser> create(dom::ExecutionContext& context, ExceptionState& es);
  // parseFromString: always returns a document; a well-formedness error in an
  // XML type yields Chrome's <parsererror> document.
  RefPtr<dom::Document> parseFromString(const String& string, DOMParserSupportedType type, ExceptionState& es);

 private:
  explicit DOMParser(const url::URL& url) : url_(url) {}
  url::URL url_;
};

}  // namespace web::html
