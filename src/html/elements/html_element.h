// HTMLElement (HTML §3.2.2) and the registration mechanism for element
// classes.
//
// Every HTML tag maps to a C++ class derived from HTMLElement. The map is
// filled at startup by registerHTMLElements(), which calls the per-package
// registration hooks declared below (weak symbols so that a package adds
// its own strong definition in a file it owns, without editing this one).
// Tags without a registered class instantiate HTMLElement itself; unknown
// tags HTMLUnknownElement.
//
// Element classes implement: content attribute reflection (through
// Element::getAttribute/setAttribute helpers), attributeChanged side effects,
// presentational hints (collectPresentationalHints), insertedInto/removedFrom
// (loading resources, form owner association), activation behaviour, focus
// rules, and the pieces of their IDL interface that are not plain reflection.
// Rendering-specific behaviour (replaced content, UA shadow trees for form
// controls) is created in ensureUserAgentShadowRoot()/layoutObjectIsNeeded().
#pragma once

#include <functional>
#include <map>

#include "dom/element.h"

namespace web::html {

class HTMLElement : public dom::Element {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLElement(dom::Document& document, const dom::QualifiedName& name);
  ~HTMLElement() override;

  // --- global attribute reflection -----------------------------------------------
  String title() const;
  String lang() const;
  bool translate() const;
  void setTranslate(bool v);
  String dir() const;  // "ltr" | "rtl" | "auto" | ""
  void setDir(const String& v);
  bool hidden() const;
  void setHidden(bool v);
  bool inert() const;
  void setInert(bool v);
  String accessKey() const;
  bool draggable() const;
  void setDraggable(bool v);
  bool spellcheck() const;
  void setSpellcheck(bool v);
  String autocapitalize() const;
  void setAutocapitalize(const String& v);
  bool autofocus() const;
  String contentEditable() const;  // "true" | "false" | "plaintext-only" | "inherit"
  void setContentEditable(const String& v, ExceptionState& es);
  bool isContentEditable() const;
  String enterKeyHint() const;
  String inputMode() const;
  String popover() const;  // "auto" | "manual" | "hint" | null
  void setPopover(const String& v);
  String nonce() const;
  void setNonce(const String& v);
  // innerText/outerText need layout (CSS "rendered text"); implemented by the
  // layout module and mapped by the manifest; the setters are here.
  void setInnerText(const String& text);
  void setOuterText(const String& text, ExceptionState& es);
  dom::DOMStringMap* dataset();

  // --- behaviour -------------------------------------------------------------------
  void click();
  // focus()/blur() go through the browser's focus controller via Document host.
  void focus(bool preventScroll = false, bool focusVisible = false);
  void blur();
  // Popover API.
  void showPopover(ExceptionState& es);
  void hidePopover(ExceptionState& es);
  bool togglePopover(std::optional<bool> force, ExceptionState& es);
  bool popoverOpen() const { return popoverOpen_; }
  // HTML "the directionality" with dir=auto text-content rules for HTML elements.
  gfx::TextDirection directionality() const override;
  int tabIndex() const override;
  bool supportsFocus() const override;
  bool isInteractiveContent() const override;
  bool isLabelable() const override { return false; }
  bool isHTMLElement() const override { return true; }
  // Element type checks without RTTI (overridden by subclasses).
  virtual bool isFormControlElement() const { return false; }
  virtual bool isFormElement() const { return false; }
  virtual bool isImageElement() const { return false; }
  virtual bool isScriptElement() const { return false; }
  virtual bool isStyleElement() const { return false; }
  virtual bool isLinkElement() const { return false; }
  virtual bool isAnchorElement() const { return false; }
  virtual bool isTemplateElement() const { return false; }
  virtual bool isSlotElementBase() const { return false; }
  virtual bool isTableElement() const { return false; }
  virtual bool isCanvasElement() const { return false; }
  virtual bool isMediaElement() const { return false; }
  virtual bool isFrameElementBase() const { return false; }
  virtual bool isSelectElement() const { return false; }
  // Event handler IDL attributes (onclick, ...) are stored here; the html
  // module's event_handlers.cpp maps content attributes to listeners via
  // ScriptHost::createAttributeEventHandler.
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);
  void attributeChanged(const dom::AttributeModification& mod) override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
  void traceJS(JSTracer& tracer) const override;

 protected:
  // Default "bubble click to activation" helpers for subclasses.
  void dispatchSimulatedClick();

 private:
  std::map<AtomicString, RefPtr<dom::EventListener>> handlers_;
  RefPtr<dom::DOMStringMap> dataset_;
  bool popoverOpen_ = false;
};

class HTMLUnknownElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLUnknownElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
};

// --- registration --------------------------------------------------------------------

using HTMLElementFactoryFn = std::function<RefPtr<HTMLElement>(dom::Document&, const dom::QualifiedName&, bool createdByParser)>;

class ElementClassRegistry {
 public:
  // Registers the class for one or more local names. Later registrations win.
  void add(const AtomicString& localName, HTMLElementFactoryFn factory);
  template <typename T>
  void add(const AtomicString& localName) {
    add(localName, [](dom::Document& d, const dom::QualifiedName& n, bool) -> RefPtr<HTMLElement> { return adoptRef(new T(d, n)); });
  }
  HTMLElementFactoryFn* lookup(const AtomicString& localName);

 private:
  std::map<AtomicString, HTMLElementFactoryFn> factories_;
};

// Installs the HTML namespace factory into dom::registerElementFactory, runs
// the package hooks below and registers the MathML element factory
// (html/mathml/mathml_element.h). Idempotent; called by
// browser::initializeEngine(), the parser and tests.
void registerHTMLElements();
ElementClassRegistry& elementClassRegistry();

// Per-package registration hooks, each defined in the owning package's
// src/html/elements/<area>/registration.cpp (wave 0 created empty stubs).
#define HTML_ELEMENT_PACKAGE_HOOKS(X) \
  X(registerDocumentMetadataElements) /* html head title base link meta style */ \
  X(registerSectioningAndGroupingElements) /* body div p headings lists hr pre blockquote ... */ \
  X(registerTextLevelElements)       /* a span em strong br wbr ... */ \
  X(registerEmbeddedContentElements) /* img picture source iframe embed object video audio track canvas map area */ \
  X(registerTableElements)           /* table caption colgroup col tbody thead tfoot tr td th */ \
  X(registerFormElements)            /* form label input button select datalist optgroup option textarea output progress meter fieldset legend */ \
  X(registerInteractiveElements)     /* details summary dialog menu */ \
  X(registerScriptingElements)       /* script noscript template slot */ \
  X(registerObsoleteElements)        /* font marquee frame frameset dir ... */

#define DECLARE_HOOK(name) void name(ElementClassRegistry& registry);
HTML_ELEMENT_PACKAGE_HOOKS(DECLARE_HOOK)
#undef DECLARE_HOOK

}  // namespace web::html
