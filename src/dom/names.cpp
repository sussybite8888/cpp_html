// Storage and initialisation for the generated well-known names, and the
// DOM §1.4 name validation rules.
#include "base/string_utils.h"
#include "base/utf.h"
#include "dom/qualified_name.h"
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

namespace dom {

namespace {
bool containsAny(StringView name, StringView chars, bool whitespace) {
  for (char16_t c : name)
    if ((whitespace && isASCIIWhitespace(c)) || c == 0 || chars.find(c) != StringView::npos) return true;
  return false;
}
bool isXMLNameStart(uint32_t c) {
  return c == ':' || c == '_' || isASCIIAlpha(c) || (c >= 0xC0 && c <= 0xD6) || (c >= 0xD8 && c <= 0xF6) || (c >= 0xF8 && c <= 0x2FF) ||
         (c >= 0x370 && c <= 0x37D) || (c >= 0x37F && c <= 0x1FFF) || (c >= 0x200C && c <= 0x200D) || (c >= 0x2070 && c <= 0x218F) ||
         (c >= 0x2C00 && c <= 0x2FEF) || (c >= 0x3001 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFDCF) || (c >= 0xFDF0 && c <= 0xFFFD) ||
         (c >= 0x10000 && c <= 0xEFFFF);
}
bool isXMLNameChar(uint32_t c) {
  return isXMLNameStart(c) || c == '-' || c == '.' || isASCIIDigit(c) || c == 0xB7 || (c >= 0x300 && c <= 0x36F) || (c >= 0x203F && c <= 0x2040);
}
}  // namespace

bool isValidElementLocalName(StringView name) {
  // DOM §1.4 "valid element local name".
  if (name.empty()) return false;
  if (isASCIIAlpha(name[0])) return !containsAny(name, u"/>", true);
  if (!(name[0] == ':' || name[0] == '_' || name[0] >= 0x80)) return false;
  for (size_t i = 1; i < name.size(); ++i) {
    char16_t c = name[i];
    if (!(isASCIIAlphanumeric(c) || c == '-' || c == '.' || c == ':' || c == '_' || c >= 0x80)) return false;
  }
  return true;
}
bool isValidAttributeLocalName(StringView name) { return !name.empty() && !containsAny(name, u"/>=", true); }
bool isValidNamespacePrefix(StringView name) { return !name.empty() && !containsAny(name, u"/>", true); }
bool isValidDoctypeName(StringView name) { return !containsAny(name, u">", true); }

bool isXMLName(StringView name) {
  // XML 1.0 §2.3 Name.
  if (name.empty()) return false;
  for (size_t i = 0; i < name.size();) {
    bool first = i == 0;
    uint32_t c = decodeUtf16(name, i);
    if (first ? !isXMLNameStart(c) : !isXMLNameChar(c)) return false;
  }
  return true;
}

bool QualifiedName::matchesQualifiedName(StringView qualifiedName) const {
  StringView local = localName_.view();
  if (prefix_.isNull()) return qualifiedName == local;
  StringView prefix = prefix_.view();
  return qualifiedName.size() == prefix.size() + 1 + local.size() && qualifiedName.substr(0, prefix.size()) == prefix &&
         qualifiedName[prefix.size()] == ':' && qualifiedName.substr(prefix.size() + 1) == local;
}

std::optional<QualifiedName> validateAndExtract(const AtomicString& namespaceURI, const AtomicString& qualifiedName, bool forElement,
                                                ExceptionState& es) {
  // DOM §1.4 "validate and extract" (Chrome 155 and 156: "a:b:c" has prefix "a" and
  // local name "b", behaviors.chrome.json "createElementNS").
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  AtomicString prefix, localName = qualifiedName;
  StringView q = qualifiedName.view();
  if (size_t colon = q.find(u':'); colon != StringView::npos) {
    StringView p = q.substr(0, colon), rest = q.substr(colon + 1);
    size_t next = rest.find(u':');
    StringView l = next == StringView::npos ? rest : rest.substr(0, next);
    if (!isValidNamespacePrefix(p)) {
      es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The qualified name provided ('" + qualifiedName.string() + "') has an invalid prefix.");
      return std::nullopt;
    }
    prefix = AtomicString(p);
    localName = AtomicString(l);
  }
  if (forElement ? !isValidElementLocalName(localName.view()) : !isValidAttributeLocalName(localName.view())) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The qualified name provided ('" + qualifiedName.string() + "') contains the invalid name-start character '" +
                                                                       String(q.substr(0, q.empty() ? 0 : 1)) + "'.");
    return std::nullopt;
  }
  bool xmlns = ns == ns_names::kXMLNS;
  if ((!prefix.isNull() && ns.isNull()) || (prefix == "xml" && ns != ns_names::kXML) ||
      ((qualifiedName == "xmlns" || prefix == "xmlns") && !xmlns) || (xmlns && qualifiedName != "xmlns" && prefix != "xmlns")) {
    es.throwDOMException(DOMExceptionCode::NamespaceError, "The namespace URI provided ('" + namespaceURI.string() +
                                                               "') is not valid for the qualified name provided ('" + qualifiedName.string() + "').");
    return std::nullopt;
  }
  return QualifiedName(prefix, localName, ns);
}

}  // namespace dom

}  // namespace web
