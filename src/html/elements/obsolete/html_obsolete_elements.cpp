#include "html/elements/obsolete/html_obsolete_elements.h"

#include "base/string_utils.h"
#include "html/elements/sections/core_support.h"

namespace web::html {

namespace {
bool nameIn(const dom::QualifiedName& name, std::initializer_list<const char*> names) {
  if (!name.namespaceURI().isNull()) return false;
  for (const char* n : names)
    if (name.localName() == n) return true;
  return false;
}
}  // namespace

const char* legacyFontSizeKeyword(StringView input) {
  // HTML "rules for parsing a legacy font size".
  size_t pos = 0, end = input.size();
  while (pos < end && isASCIIWhitespace(input[pos])) ++pos;
  if (pos == end) return nullptr;
  enum { Absolute, Plus, Minus } mode = Absolute;
  if (input[pos] == '+') mode = Plus, ++pos;
  else if (input[pos] == '-') mode = Minus, ++pos;
  if (pos == end || !isASCIIDigit(input[pos])) return nullptr;
  long value = 0;
  while (pos < end && isASCIIDigit(input[pos])) {
    value = std::min(value * 10 + (input[pos] - '0'), 1000000L);
    ++pos;
  }
  if (mode == Plus) value += 3;
  else if (mode == Minus) value = 3 - value;
  value = std::max(1L, std::min(7L, value));
  static const char* const kKeywords[] = {"x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large"};
  return kKeywords[value - 1];
}

bool HTMLFontElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"size", "color", "face"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLFontElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  const AtomicString& size = getAttribute(CORE_ATTR("size"));
  if (!size.isNull())
    if (const char* keyword = legacyFontSizeKeyword(size.view())) out.add("font-size", keyword);
  core::addColorHint(out, "color", getAttribute(CORE_ATTR("color")));
  const AtomicString& face = getAttribute(CORE_ATTR("face"));
  if (!face.isNull() && !face.isEmpty()) out.add("font-family", face.string());
}

int HTMLMarqueeElement::loop() const {
  const AtomicString& v = HTMLElement::getAttribute(CORE_ATTR("loop"));
  std::optional<int> n = v.isNull() ? std::nullopt : parseHTMLInteger(v.view());
  return n && *n > 0 ? *n : -1;
}
void HTMLMarqueeElement::setLoop(int value, ExceptionState& es) {
  if (value <= 0 && value != -1) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The provided value (" + String::number(value) + ") is neither positive nor -1.");
    return;
  }
  setAttribute(CORE_ATTR("loop"), AtomicString(String::number(value)));
}
unsigned HTMLMarqueeElement::scrollAmount() const { return core::reflectedUnsigned(*this, CORE_ATTR("scrollamount"), 6, 0, 2147483647u); }
unsigned HTMLMarqueeElement::scrollDelay() const { return core::reflectedUnsigned(*this, CORE_ATTR("scrolldelay"), 85, 0, 2147483647u); }
const AtomicString& HTMLMarqueeElement::getAttribute(const AtomicString& name) const {
  if (name == "scrollamount" || name == "scrolldelay") {
    static thread_local AtomicString value;
    value = AtomicString(String::number(name == "scrollamount" ? scrollAmount() : scrollDelay()));
    return value;
  }
  return Element::getAttribute(name);
}

bool HTMLMarqueeElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"bgcolor", "vspace", "hspace", "scrollamount", "scrolldelay", "loop", "behavior", "direction", "width", "height"}) ||
         HTMLElement::isPresentationAttribute(name);
}
void HTMLMarqueeElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  // Blink HTMLMarqueeElement::CollectStyleForPresentationAttribute.
  HTMLElement::collectPresentationalHints(out);
  out.add("white-space", "nowrap");  // Blink's marquee shadow host style: inline-block, overflow hidden, text-align initial, nowrap
  out.add("text-align", "initial");
  core::addDimensionHint(out, "width", HTMLElement::getAttribute(CORE_ATTR("width")));
  core::addDimensionHint(out, "height", HTMLElement::getAttribute(CORE_ATTR("height")));
  core::addColorHint(out, "background-color", HTMLElement::getAttribute(CORE_ATTR("bgcolor")));
  const AtomicString& vspace = HTMLElement::getAttribute(CORE_ATTR("vspace"));
  core::addPixelHint(out, "margin-top", vspace);
  core::addPixelHint(out, "margin-bottom", vspace);
  const AtomicString& hspace = HTMLElement::getAttribute(CORE_ATTR("hspace"));
  core::addPixelHint(out, "margin-left", hspace);
  core::addPixelHint(out, "margin-right", hspace);
  if (HTMLElement::hasAttribute(CORE_ATTR("scrollamount"))) out.add("-webkit-marquee-increment", String::number(static_cast<int>(scrollAmount())) + "px");
  if (HTMLElement::hasAttribute(CORE_ATTR("scrolldelay"))) out.add("-webkit-marquee-speed", String::number(static_cast<int>(scrollDelay())) + "ms");
  if (HTMLElement::hasAttribute(CORE_ATTR("loop"))) out.add("-webkit-marquee-repetition", loop() < 0 ? String("infinite") : String::number(loop()));
  const AtomicString& behavior = HTMLElement::getAttribute(CORE_ATTR("behavior"));
  if (!behavior.isNull()) out.add("-webkit-marquee-style", behavior.string().toLowerASCII());
  const AtomicString& direction = HTMLElement::getAttribute(CORE_ATTR("direction"));
  if (!direction.isNull()) out.add("-webkit-marquee-direction", direction.string().toLowerASCII());
}

}  // namespace web::html
