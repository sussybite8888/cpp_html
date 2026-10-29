#include "html/elements/sections/core_support.h"

#include "base/string_utils.h"
#include "dom/character_data.h"
#include "gfx/color.h"
#include "html/elements/embedded/embedded_support.h"

namespace web::html::core {

String enumerated(const dom::Element& element, const dom::QualifiedName& name, std::initializer_list<const char*> keywords,
                  const char* missing, const char* invalid) {
  String v = embedded::enumeratedValue(element.getAttribute(name), keywords, missing, invalid);
  return v.isNull() ? String::emptyString() : v;  // a DOMString attribute reads as "", never as null
}

unsigned reflectedUnsigned(const dom::Element& element, const dom::QualifiedName& name, unsigned fallback, unsigned min, unsigned max) {
  const AtomicString& v = element.getAttribute(name);
  if (v.isNull()) return fallback;
  std::optional<int> n = parseHTMLInteger(v.view());
  if (!n || *n < 0) return fallback;
  return std::min(max, std::max(min, static_cast<unsigned>(*n)));
}

void setReflectedUnsigned(dom::Element& element, const dom::QualifiedName& name, unsigned value, unsigned fallback, unsigned, unsigned) {
  // HTML §2.6.1: an unsigned long above 2147483647 cannot be stored; the default is stored instead.
  element.setAttribute(name, AtomicString(String::number(value > 2147483647u ? fallback : value)));
}

String reflectedURL(const dom::Element& element, const dom::QualifiedName& name) { return embedded::reflectedURL(element, name); }

std::optional<String> parseLegacyColor(StringView input) {
  // HTML §2.3.5 "rules for parsing a legacy colour value".
  String stripped = String(input).stripWhitespace();
  if (stripped.isEmpty() || stripped.equalsIgnoringASCIICase(u"transparent")) return std::nullopt;
  // Step 4: a CSS named colour keyword is that colour (kept as the keyword; CSS resolves it).
  std::string utf8 = stripped.toUtf8();
  if (gfx::namedColorIndex(toASCIILowerString(utf8))) return String::fromUtf8(toASCIILowerString(utf8));
  StringView v = stripped.view();
  auto hex = [](char16_t c) { return hexDigitValue(c); };
  if (v.size() == 4 && v[0] == '#' && hex(v[1]) >= 0 && hex(v[2]) >= 0 && hex(v[3]) >= 0) {
    StringBuilder b;
    b.append(u'#');
    for (int i = 1; i <= 3; ++i) b.append(StringView(std::u16string(2, v[i])));
    return b.releaseString();
  }
  // Steps 6-9: code points above U+FFFF become "00" (two digits), truncate to 128, drop a leading '#', non-hex -> '0'.
  std::u16string s;
  for (size_t i = 0; i < v.size();) {
    uint32_t cp = decodeUtf16(v, i);
    if (cp > 0xFFFF) s += u"00";
    else s.push_back(static_cast<char16_t>(cp));
  }
  if (s.size() > 128) s.resize(128);
  if (!s.empty() && s[0] == '#') s.erase(0, 1);
  for (char16_t& c : s)
    if (hexDigitValue(c) < 0) c = '0';
  // Steps 10-14.
  while (s.empty() || s.size() % 3 != 0) s.push_back('0');
  size_t len = s.size() / 3;
  std::u16string comp[3] = {s.substr(0, len), s.substr(len, len), s.substr(2 * len, len)};
  if (len > 8)
    for (auto& c : comp) c.erase(0, len - 8);
  while (comp[0].size() > 2 && comp[0][0] == '0' && comp[1][0] == '0' && comp[2][0] == '0')
    for (auto& c : comp) c.erase(0, 1);
  if (comp[0].size() > 2)
    for (auto& c : comp) c.resize(2);
  StringBuilder b;
  b.append(u'#');
  for (auto& c : comp) {
    if (c.size() == 1) b.append(u'0');
    b.append(StringView(c));
  }
  return b.releaseString();
}

std::optional<String> dimensionToCSS(StringView input) {
  std::optional<HTMLDimension> d = parseHTMLDimension(input);
  if (!d) return std::nullopt;
  return String::number(d->value) + (d->isPercentage ? "%" : "px");
}

void addDimensionHint(dom::PresentationalHintCollector& out, const char* property, const AtomicString& value) {
  if (value.isNull()) return;
  if (std::optional<String> css = dimensionToCSS(value.view())) out.add(property, *css);
}

void addColorHint(dom::PresentationalHintCollector& out, const char* property, const AtomicString& value) {
  if (value.isNull()) return;
  if (std::optional<String> css = parseLegacyColor(value.view())) out.add(property, *css);
}

void addPixelHint(dom::PresentationalHintCollector& out, const char* property, const AtomicString& value) {
  if (value.isNull()) return;
  std::optional<HTMLDimension> d = parseHTMLDimension(value.view());
  if (d) out.add(property, String::number(d->value) + (d->isPercentage ? "%" : "px"));
}

void addBackgroundHint(dom::PresentationalHintCollector& out, const dom::Element& element, const AtomicString& value) {
  if (value.isNull() || value.isEmpty()) return;
  url::URL u = embedded::parseAttributeURL(element.document(), value.string());
  if (!u.isValid()) return;
  // A CSS <string>: escape the quote, the backslash and line breaks.
  StringBuilder b;
  b.append(StringView(u"url(\""));
  String serialized = u.toString();
  for (char16_t c : serialized.view()) {
    if (c == '"' || c == '\\') b.append(u'\\');
    if (c == '\n') b.append(StringView(u"\\a "));
    else b.append(c);
  }
  b.append(StringView(u"\")"));
  out.add("background-image", b.releaseString());
}

void addAlignTextHint(dom::PresentationalHintCollector& out, const AtomicString& value) {
  if (value.isNull()) return;
  if (value.equalsIgnoringASCIICase(u"middle") || value.equalsIgnoringASCIICase(u"center")) out.add("text-align", "-webkit-center");
  else if (value.equalsIgnoringASCIICase(u"left")) out.add("text-align", "-webkit-left");
  else if (value.equalsIgnoringASCIICase(u"right")) out.add("text-align", "-webkit-right");
  else out.add("text-align", value.string());
}

void queueTask(dom::Element& element, std::function<void()> task) { embedded::queueElementTask(element, std::move(task)); }
void fireEvent(dom::EventTarget& target, const char* type) { embedded::fireSimpleEvent(target, type); }

dom::Element* closestHTMLAncestor(const dom::Node& node, const char* localName) {
  for (dom::Element* e = node.parentElement(); e; e = e->parentElement())
    if (e->isHTMLElement() && e->localName() == localName) return e;
  return nullptr;
}

String childTextContent(const dom::Element& element) {
  StringBuilder b;
  for (const dom::Node* c = element.firstChild(); c; c = c->nextSibling())
    if (c->isTextNode() && c->nodeType() == dom::NodeType::Text) b.append(static_cast<const dom::CharacterData*>(c)->data());
  return b.releaseString();
}

}  // namespace web::html::core
