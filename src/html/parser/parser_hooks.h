// Parser hooks for element packages (ARCHITECTURE.md §2.5 mechanism 4).
//
// The HTML parser does not know element classes, but several element
// behaviours are tied to moments only the parser sees. Element packages
// register a hook per (namespace, local name); the parser calls it:
//
//   Created  - HTML §13.2.6.1 "create an element for a token" steps 14-15,
//              after the token's attributes were appended: resettable
//              elements run their reset algorithm; form-associated elements
//              associate with `formElementPointer` (non-null exactly when the
//              step 15 conditions hold) and set their parser-inserted flag;
//              scripts created by the fragment parser set "already started"
//              (`fragmentParsing`).
//   Popped   - the element was popped off the stack of open elements (the
//              HTML element popping steps, e.g. option's "maybe clone an
//              option into selectedcontent", style/link "update a style
//              block", Blink's FinishParsingChildren).
//   ScriptAbandonedAtEOF - "text" insertion mode, end-of-file while the
//              current node is a script: set its "already started" flag.
//
// The XML parser can call notifyParserElementEvent() for the same hooks.
#pragma once

#include "base/atomic_string.h"

namespace web::dom {
class Element;
}

namespace web::html {

enum class ParserElementEvent : uint8_t { Created, Popped, ScriptAbandonedAtEOF };

struct ParserElementEventInfo {
  dom::Element* formElementPointer = nullptr;
  bool fragmentParsing = false;
};

using ParserElementHook = void (*)(dom::Element& element, ParserElementEvent event, const ParserElementEventInfo& info);

// Several hooks may be registered for one name; they run in registration order.
void registerParserElementHook(const AtomicString& namespaceURI, const AtomicString& localName, ParserElementHook hook);
void notifyParserElementEvent(dom::Element& element, ParserElementEvent event, const ParserElementEventInfo& info);
bool hasParserElementHooks();

// SVG <script> end tag (HTML §13.2.6.5): "process the SVG script element
// according to the SVG rules", called with the parser's insertion point and
// script nesting level set up. Installed by the svg module.
using SVGScriptProcessor = void (*)(dom::Element& svgScript);
void setSVGScriptProcessor(SVGScriptProcessor processor);
SVGScriptProcessor svgScriptProcessor();

}  // namespace web::html
