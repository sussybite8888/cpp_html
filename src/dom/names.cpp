// Storage and initialisation for the generated well-known names.
#include "generated/dom/attribute_names.h"
#include "generated/dom/element_names.h"

namespace web {

namespace ns_names {
const AtomicString kHTML;
const AtomicString kSVG;
const AtomicString kMathML;
const AtomicString kXLink;
const AtomicString kXML;
const AtomicString kXMLNS;
}  // namespace ns_names

namespace html_names {
#define HTML_TAG(ident, name, iface) const AtomicString ident;
#include "generated/dom/element_names.inc"
#undef HTML_TAG
const char* interfaceForTag(const AtomicString& localName) {
#define HTML_TAG(ident, name, iface) \
  if (localName == ident) return iface;
#include "generated/dom/element_names.inc"
#undef HTML_TAG
  return nullptr;
}
}  // namespace html_names

namespace svg_names {
#define SVG_TAG(ident, name, iface) const AtomicString ident;
#include "generated/dom/element_names.inc"
#undef SVG_TAG
const char* interfaceForTag(const AtomicString& localName) {
#define SVG_TAG(ident, name, iface) \
  if (localName == ident) return iface;
#include "generated/dom/element_names.inc"
#undef SVG_TAG
  return nullptr;
}
}  // namespace svg_names

namespace mathml_names {
#define MATHML_TAG(ident, name, iface) const AtomicString ident;
#include "generated/dom/element_names.inc"
#undef MATHML_TAG
const char* interfaceForTag(const AtomicString& localName) {
#define MATHML_TAG(ident, name, iface) \
  if (localName == ident) return iface;
#include "generated/dom/element_names.inc"
#undef MATHML_TAG
  return nullptr;
}
}  // namespace mathml_names

namespace attr_names {
#define ATTR(ident, name) const AtomicString ident;
#include "generated/dom/attribute_names.inc"
#undef ATTR
}  // namespace attr_names

namespace {
// const AtomicStrings are initialised in place: const_cast is confined to this
// one-time initialiser, which runs before any Document exists.
void init(const AtomicString& slot, const char* value) { const_cast<AtomicString&>(slot) = AtomicString(value); }
}  // namespace

void initWellKnownNames() {
  static bool done = false;
  if (done) return;
  done = true;
  init(ns_names::kHTML, "http://www.w3.org/1999/xhtml");
  init(ns_names::kSVG, "http://www.w3.org/2000/svg");
  init(ns_names::kMathML, "http://www.w3.org/1998/Math/MathML");
  init(ns_names::kXLink, "http://www.w3.org/1999/xlink");
  init(ns_names::kXML, "http://www.w3.org/XML/1998/namespace");
  init(ns_names::kXMLNS, "http://www.w3.org/2000/xmlns/");
#define HTML_TAG(ident, name, iface) init(html_names::ident, name);
#define SVG_TAG(ident, name, iface) init(svg_names::ident, name);
#define MATHML_TAG(ident, name, iface) init(mathml_names::ident, name);
#include "generated/dom/element_names.inc"
#undef HTML_TAG
#undef SVG_TAG
#undef MATHML_TAG
#define ATTR(ident, name) init(attr_names::ident, name);
#include "generated/dom/attribute_names.inc"
#undef ATTR
}

}  // namespace web
