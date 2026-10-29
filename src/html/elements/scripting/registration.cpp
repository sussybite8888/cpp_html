// Element class registration: HTML §4.12 scripting (script noscript template slot), and the parser hooks of the
// script element (HTML §13.2.6.1 "create an element for a token" for the fragment case, §13.2.6.4.8 end of file in
// the "text" insertion mode).
#include "html/elements/html_element.h"
#include "html/elements/scripting/html_script_element.h"
#include "html/elements/scripting/html_template_slot.h"
#include "html/parser/parser_hooks.h"

namespace web::html {

namespace {
void scriptParserHook(dom::Element& element, ParserElementEvent event, const ParserElementEventInfo& info) {
  if (!element.isHTMLElement() || !static_cast<HTMLElement&>(element).isScriptElement()) return;
  auto& script = static_cast<HTMLScriptElement&>(element);
  // "If the parser was created as part of the HTML fragment parsing algorithm, then set the script element's
  // already started to true." / "If the current node is a script element, then set its already started to true."
  if ((event == ParserElementEvent::Created && info.fragmentParsing) || event == ParserElementEvent::ScriptAbandonedAtEOF)
    script.setAlreadyStarted(true);
}
}  // namespace

void registerScriptingElements(ElementClassRegistry& registry) {
  registry.add(AtomicString("script"), [](dom::Document& d, const dom::QualifiedName& n, bool parser) -> RefPtr<HTMLElement> {
    return adoptRef(new HTMLScriptElement(d, n, parser));
  });
  registry.add<HTMLNoScriptElement>(AtomicString("noscript"));
  registry.add<HTMLTemplateElement>(AtomicString("template"));
  registry.add<HTMLSlotElement>(AtomicString("slot"));
  registerParserElementHook(AtomicString("http://www.w3.org/1999/xhtml"), AtomicString("script"), scriptParserHook);
}

}  // namespace web::html
