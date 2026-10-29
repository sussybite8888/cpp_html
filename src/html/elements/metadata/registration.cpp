// Element class registration: HTML §4.2 document metadata (html head title base link meta style).
#include "generated/dom/element_names.h"
#include "html/elements/html_element.h"
#include "html/elements/metadata/html_link_element.h"
#include "html/elements/metadata/html_metadata_elements.h"
#include "html/elements/metadata/html_style_element.h"
#include "html/parser/parser_hooks.h"

namespace web::html {

namespace {
// The HTML parser popped a style element: its child text is complete (HTML §4.2.6, Blink's FinishParsingChildren).
void styleParserHook(dom::Element& element, ParserElementEvent event, const ParserElementEventInfo&) {
  if (event != ParserElementEvent::Popped || !element.isHTMLElement()) return;
  auto& html = static_cast<HTMLElement&>(element);
  if (html.isStyleElement()) static_cast<HTMLStyleElement&>(html).parsingFinished();
}
}  // namespace

void registerDocumentMetadataElements(ElementClassRegistry& registry) {
  registry.add<HTMLHtmlElement>(AtomicString("html"));
  registry.add<HTMLHeadElement>(AtomicString("head"));
  registry.add<HTMLTitleElement>(AtomicString("title"));
  registry.add<HTMLBaseElement>(AtomicString("base"));
  registry.add<HTMLMetaElement>(AtomicString("meta"));
  registry.add(AtomicString("link"), [](dom::Document& d, const dom::QualifiedName& n, bool createdByParser) -> RefPtr<HTMLElement> {
    return adoptRef(new HTMLLinkElement(d, n, createdByParser));
  });
  registry.add(AtomicString("style"), [](dom::Document& d, const dom::QualifiedName& n, bool createdByParser) -> RefPtr<HTMLElement> {
    return adoptRef(new HTMLStyleElement(d, n, createdByParser));
  });
  registerParserElementHook(ns_names::kHTML, AtomicString("style"), styleParserHook);
}

}  // namespace web::html
