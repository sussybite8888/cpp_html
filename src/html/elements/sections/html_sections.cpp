#include "html/elements/sections/html_sections.h"

#include "base/string_utils.h"
#include "dom/document.h"
#include "html/elements/sections/core_support.h"

namespace web::html {

namespace {
bool nameIn(const dom::QualifiedName& name, std::initializer_list<const char*> names) {
  if (!name.namespaceURI().isNull()) return false;
  for (const char* n : names)
    if (name.localName() == n) return true;
  return false;
}

// HTML / Blink ListTypeAttributeToStyle: the list `type` attribute as list-style-type. The letters are case
// sensitive (they name different numbering systems); the bullet keywords are not.
void addListTypeHint(dom::PresentationalHintCollector& out, const AtomicString& value, bool allowLetters) {
  if (value.isNull()) return;
  if (allowLetters) {
    if (value == "a") return out.add("list-style-type", "lower-alpha");
    if (value == "A") return out.add("list-style-type", "upper-alpha");
    if (value == "i") return out.add("list-style-type", "lower-roman");
    if (value == "I") return out.add("list-style-type", "upper-roman");
    if (value == "1") return out.add("list-style-type", "decimal");
  }
  for (const char* k : {"disc", "circle", "square", "none"})
    if (value.equalsIgnoringASCIICase(String(k).view())) return out.add("list-style-type", k);
}
}  // namespace

// --- p, div, pre, hr ---------------------------------------------------------------------------------------------------------

bool HTMLParagraphElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"align"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLParagraphElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  core::addAlignTextHint(out, getAttribute(CORE_ATTR("align")));
}
bool HTMLHeadingElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"align"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLHeadingElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  core::addAlignTextHint(out, getAttribute(CORE_ATTR("align")));
}
bool HTMLDivElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"align"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLDivElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  core::addAlignTextHint(out, getAttribute(CORE_ATTR("align")));
}

bool HTMLPreElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"wrap"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLPreElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  if (hasAttribute(CORE_ATTR("wrap"))) out.add("white-space", "pre-wrap");
}

bool HTMLHRElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"align", "width", "color", "noshade", "size"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLHRElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  // Blink HTMLHRElement::CollectStyleForPresentationAttribute (HTML §15.3.3 "The hr element").
  const AtomicString& align = getAttribute(CORE_ATTR("align"));
  if (!align.isNull()) {
    if (align.equalsIgnoringASCIICase(u"left")) {
      out.add("margin-left", "0");
      out.add("margin-right", "auto");
    } else if (align.equalsIgnoringASCIICase(u"right")) {
      out.add("margin-left", "auto");
      out.add("margin-right", "0");
    } else {
      out.add("margin-left", "auto");
      out.add("margin-right", "auto");
    }
  }
  const AtomicString& width = getAttribute(CORE_ATTR("width"));
  if (!width.isNull()) {
    std::optional<int> n = parseHTMLInteger(width.view());
    if (n && *n == 0) out.add("width", "1px");
    else core::addDimensionHint(out, "width", width);
  }
  const AtomicString& color = getAttribute(CORE_ATTR("color"));
  if (!color.isNull()) {
    out.add("border-style", "solid");
    core::addColorHint(out, "border-color", color);
    core::addColorHint(out, "background-color", color);
  } else if (hasAttribute(CORE_ATTR("noshade"))) {
    out.add("border-style", "solid");
    out.add("border-color", "#808080");
    out.add("background-color", "#808080");
  }
  const AtomicString& size = getAttribute(CORE_ATTR("size"));
  if (!size.isNull()) {
    // Blink StringToInt: the leading integer, 0 when the value is not numeric.
    std::optional<int> n = parseHTMLInteger(size.view());
    int px = n ? *n : 0;
    if (px <= 1) out.add("border-bottom-width", "0");
    else out.add("height", String::number(px - 2) + "px");
  }
  HTMLElement::collectPresentationalHints(out);
}

String HTMLQuoteElement::cite() const { return core::reflectedURL(*this, CORE_ATTR("cite")); }
void HTMLQuoteElement::setCite(const String& value) { setAttribute(CORE_ATTR("cite"), AtomicString(value)); }

// --- lists ------------------------------------------------------------------------------------------------------------------

int HTMLOListElement::start() const {
  const AtomicString& v = HTMLElement::getAttribute(CORE_ATTR("start"));
  std::optional<int> n = v.isNull() ? std::nullopt : parseHTMLInteger(v.view());
  return n ? *n : 1;
}
void HTMLOListElement::setStart(int value) { setAttribute(CORE_ATTR("start"), AtomicString(String::number(value))); }
const AtomicString& HTMLOListElement::getAttribute(const AtomicString& name) const {
  // [Reflect, ReflectDefault=1] long start: an absent or unparsable value reads as 1, which the generic reflection (0)
  // cannot say.
  if (name == "start") {
    static thread_local AtomicString value;
    value = AtomicString(String::number(start()));
    return value;
  }
  return Element::getAttribute(name);
}
bool HTMLOListElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"type"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLOListElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  addListTypeHint(out, getAttribute(CORE_ATTR("type")), true);
}
bool HTMLUListElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"type"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLUListElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  addListTypeHint(out, getAttribute(CORE_ATTR("type")), false);
}
bool HTMLLIElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"type"}) || HTMLElement::isPresentationAttribute(name);
}
void HTMLLIElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  addListTypeHint(out, getAttribute(CORE_ATTR("type")), true);
}

// --- body -------------------------------------------------------------------------------------------------------------------

dom::EventListener* HTMLWindowReflectingElement::attributeEventHandler(const AtomicString& type) {
  if (isWindowReflectingHandlerType(type)) return windowEventHandlers(document()).get(type);
  return HTMLElement::attributeEventHandler(type);
}

void HTMLWindowReflectingElement::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  if (isWindowReflectingHandlerType(type)) windowEventHandlers(document()).set(document().windowEventTarget(), type, std::move(listener));
  else HTMLElement::setAttributeEventHandler(type, std::move(listener));
}

void HTMLBodyElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  // link, vlink and alink colour every link of the document (anchors read them in their hints).
  if (nameIn(mod.name, {"link", "vlink", "alink"}))
    if (dom::Element* root = document().documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

bool HTMLBodyElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return nameIn(name, {"background", "bgcolor", "text", "marginwidth", "marginheight", "leftmargin", "rightmargin", "topmargin",
                       "bottommargin"}) ||
         HTMLElement::isPresentationAttribute(name);
}

void HTMLBodyElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  // Blink HTMLBodyElement::CollectStyleForPresentationAttribute.
  core::addBackgroundHint(out, *this, getAttribute(CORE_ATTR("background")));
  core::addColorHint(out, "background-color", getAttribute(CORE_ATTR("bgcolor")));
  core::addColorHint(out, "color", getAttribute(CORE_ATTR("text")));
  const AtomicString& marginWidth = getAttribute(CORE_ATTR("marginwidth"));
  const AtomicString& marginHeight = getAttribute(CORE_ATTR("marginheight"));
  const AtomicString& left = marginWidth.isNull() ? getAttribute(CORE_ATTR("leftmargin")) : marginWidth;
  const AtomicString& right = marginWidth.isNull() ? getAttribute(CORE_ATTR("rightmargin")) : marginWidth;
  const AtomicString& top = marginHeight.isNull() ? getAttribute(CORE_ATTR("topmargin")) : marginHeight;
  const AtomicString& bottom = marginHeight.isNull() ? getAttribute(CORE_ATTR("bottommargin")) : marginHeight;
  core::addDimensionHint(out, "margin-left", left);
  core::addDimensionHint(out, "margin-right", right);
  core::addDimensionHint(out, "margin-top", top);
  core::addDimensionHint(out, "margin-bottom", bottom);
  HTMLElement::collectPresentationalHints(out);
}

}  // namespace web::html
