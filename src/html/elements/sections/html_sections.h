// Sectioning and grouping content (HTML §4.3, §4.4), the body element and the legacy attributes of those elements
// (HTML §15.3 rendering of legacy attributes). Elements with no IDL members of their own (section, article, nav, ...)
// are plain HTMLElement.
#pragma once

#include "html/elements/html_element.h"

namespace web::html {

// An element class with no members beyond HTMLElement's, bound to its own IDL interface.
#define HTML_SIMPLE_ELEMENT(ClassName)                                                          \
  class ClassName final : public HTMLElement {                                                  \
    DEFINE_WRAPPERTYPEINFO();                                                                   \
                                                                                                \
   public:                                                                                      \
    ClassName(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {} \
  }

HTML_SIMPLE_ELEMENT(HTMLMenuElement);
HTML_SIMPLE_ELEMENT(HTMLDListElement);

// h1-h6, p and div map the legacy `align` attribute onto text-align (HTML §15.3.? "Flow content", Blink -webkit-* values).
class HTMLHeadingElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLHeadingElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

// HTML §4.4: p and div map their `align` attribute to -webkit-* text-align values (Blink).
class HTMLParagraphElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLParagraphElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

class HTMLDivElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLDivElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

// pre, listing, xmp: the obsolete `wrap` attribute selects pre-wrap.
class HTMLPreElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLPreElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

class HTMLHRElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLHRElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

// blockquote and q.
class HTMLQuoteElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLQuoteElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  String cite() const;  // [ReflectURL]
  void setCite(const String& value);
};

// ol: `start` reflects as a long with default 1 (HTML §4.4.5).
class HTMLOListElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLOListElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  int start() const;
  void setStart(int value);
  // Binding-facing reflection shim: [ReflectDefault=1] on `start` (see core_support.h "reflection defaults").
  const AtomicString& getAttribute(const AtomicString& name) const;
  using HTMLElement::getAttribute;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

class HTMLUListElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLUListElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

class HTMLLIElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLLIElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

// body and frameset: their blur, error, focus, load, resize, scroll and WindowEventHandlers handlers are the Window's
// (HTML §8.1.8.2 "Window-reflecting body element event handler set").
class HTMLWindowReflectingElement : public HTMLElement {
 public:
  HTMLWindowReflectingElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  HTML_WINDOW_EVENT_HANDLERS(HTML_DECLARE_EVENT_HANDLER_ACCESSOR)
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) override;
};

// HTML §15.3.? body: bgcolor, background, text, margins; link/vlink/alink colour the document's links.
class HTMLBodyElement final : public HTMLWindowReflectingElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLBodyElement(dom::Document& document, const dom::QualifiedName& name) : HTMLWindowReflectingElement(document, name) {}
  void attributeChanged(const dom::AttributeModification& mod) override;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

}  // namespace web::html
