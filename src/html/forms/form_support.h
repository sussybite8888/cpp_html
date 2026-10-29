// Helpers shared by the forms package (HTML §4.10): attribute access, string rules from HTML §2.3, event firing and the
// pattern matcher hook. Owner: html-forms-dom.
#pragma once

#include <functional>
#include <optional>
#include <vector>

#include "base/atomic_string.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event.h"
#include "generated/dom/attribute_names.h"
#include "generated/dom/element_names.h"

namespace web::html {
class HTMLFormElement;
}

namespace web::html::forms {

inline dom::QualifiedName qa(const AtomicString& name) { return dom::QualifiedName::attribute(name); }
inline bool hasAttr(const dom::Element& e, const AtomicString& name) { return e.hasAttribute(qa(name)); }
inline const AtomicString& attrOf(const dom::Element& e, const AtomicString& name) { return e.getAttribute(qa(name)); }
// The attribute value, "" when absent (a DOMString reflecting attribute without a nullable type).
inline String attrString(const dom::Element& e, const AtomicString& name) {
  const AtomicString& v = e.getAttribute(qa(name));
  return v.isNull() ? String::emptyString() : v.string();
}
inline void setAttr(dom::Element& e, const AtomicString& name, const String& value) { e.setAttribute(qa(name), AtomicString(value)); }
// True when `node` is an HTML-namespace element with this local name.
inline bool isHTMLTag(const dom::Node* node, const AtomicString& localName) {
  return node && node->isElementNode() && static_cast<const dom::Element*>(node)->isHTMLElement() &&
         static_cast<const dom::Element*>(node)->localName() == localName;
}

// --- HTML §2.3 string rules -----------------------------------------------------------------------------------
String stripNewlines(const String& s);                      // removes every LF and CR
String stripLeadingAndTrailingWhitespace(const String& s);  // ASCII whitespace
String normalizeNewlines(const String& s);                  // CR, LF and CRLF all become CRLF (HTML §4.10.21.4 "normalize newlines")
String convertToLF(const String& s);                        // CRLF and CR become LF (textarea API value)
// §2.3.4.3 "valid floating-point number": strict grammar, finite result.
std::optional<double> parseValidFloat(const String& s);
// §2.3.4.3 "best representation of the number as a floating-point number".
String floatToString(double v);
// §2.3.4.2 "rules for parsing integers" (lenient); nullopt on error. Values beyond int64 saturate to error.
std::optional<int64_t> parseInteger(const String& s);
// §2.6.1 "limited to only non-negative numbers": the parsed value, `fallback` when absent or negative or unparsable.
long limitedNonNegative(const dom::Element& e, const AtomicString& name, long fallback);
// The `action` / `formaction` IDL getters (HTML §4.10.18.x): the URL parsed against the document's base URL, the document's
// URL when the attribute is missing or empty (Chrome returns "" for an about:blank document), the raw value when it does not parse.
String actionURLReflection(const dom::Element& e, const AtomicString& attribute);
// Keyword matching: the canonical keyword whose ASCII-case-insensitive match is `v`, else nullptr.
const char* matchKeyword(const AtomicString& v, std::initializer_list<const char*> keywords);

// --- events ---------------------------------------------------------------------------------------------------
// DOM §2.6 "fire an event named type at target"; returns !defaultPrevented.
bool fireEvent(dom::EventTarget& target, const char* type, bool bubbles, bool cancelable);
// "input" then "change" as the user-edit steps fire them (UI Events: bubbling, "input" is an InputEvent).
void fireInputEvent(dom::Element& target);
void fireChangeEvent(dom::Element& target);
// Style invalidation for a dynamic pseudo-class (no-op without a rendering host).
void pseudoChanged(dom::Element& e, dom::PseudoState state);

// --- JavaScript RegExp hook for the pattern attribute (HTML §4.10.5.3.6) ---------------------------------------------
// Returns true when `value` matches ^(?:pattern)$ ; `valid` is false when the pattern does not compile (then the
// attribute is ignored). The default is a compact backtracking matcher for the common syntax (pattern_matcher.cpp);
// browser may install QuickJS's libregexp for exact `v`-flag semantics.
using PatternMatcher = bool (*)(const String& pattern, const String& value, bool& valid);
void setPatternMatcher(PatternMatcher matcher);
bool patternMatches(const String& pattern, const String& value, bool& valid);

}  // namespace web::html::forms
