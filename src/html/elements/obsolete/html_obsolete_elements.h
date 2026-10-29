// Obsolete elements with IDL interfaces (HTML §15.5): font, marquee, frameset, dir, param. (frame belongs to the embedded
// package, with iframe.)
#pragma once

#include "html/elements/html_element.h"
#include "html/elements/sections/html_sections.h"

namespace web::html {

// HTML §15.5.? font: color, face and the legacy size keywords become presentational hints.
class HTMLFontElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLFontElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

// HTML §15.5.? "rules for parsing a legacy font size": the CSS font-size keyword, or null when the value is invalid.
const char* legacyFontSizeKeyword(StringView value);

// marquee: the DOM and its UA-style rendering; the scrolling animation is not run (documented gap).
class HTMLMarqueeElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLMarqueeElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  int loop() const;  // -1 (infinite) unless a positive integer
  void setLoop(int value, ExceptionState& es);
  unsigned scrollAmount() const;  // default 6
  unsigned scrollDelay() const;   // default 85
  void start() {}
  void stop() {}
  // Binding-facing reflection shim for [ReflectDefault=6] scrollAmount and [ReflectDefault=85] scrollDelay.
  const AtomicString& getAttribute(const AtomicString& name) const;
  using HTMLElement::getAttribute;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

class HTMLFrameSetElement final : public HTMLWindowReflectingElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLFrameSetElement(dom::Document& document, const dom::QualifiedName& name) : HTMLWindowReflectingElement(document, name) {}
};

HTML_SIMPLE_ELEMENT(HTMLDirectoryElement);
HTML_SIMPLE_ELEMENT(HTMLParamElement);

}  // namespace web::html
