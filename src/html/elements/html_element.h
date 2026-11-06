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
#include <optional>
#include <variant>

#include "dom/element.h"
#include "html/event_handlers.h"

namespace web::html {

// The FocusOptions dictionary (HTML §6.6.3).
struct FocusOptions {
  bool preventScroll = false;
  std::optional<bool> focusVisible;
};
class HTMLElement;
// ShowPopoverOptions / TogglePopoverOptions (HTML popover API).
struct ShowPopoverOptions {
  RefPtr<HTMLElement> source;
  ShowPopoverOptions();
  ~ShowPopoverOptions();
  ShowPopoverOptions(const ShowPopoverOptions&);
  ShowPopoverOptions& operator=(const ShowPopoverOptions&);
};
struct TogglePopoverOptions : ShowPopoverOptions {
  std::optional<bool> force;
};
// The `hidden` IDL attribute type: (boolean or unrestricted double or DOMString)?
using HiddenValue = std::optional<std::variant<bool, double, String>>;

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
  // HTML §6.1 hidden: "until-found" or a boolean; the setter maps strings, numbers and null to the attribute states.
  HiddenValue hidden() const;
  void setHidden(const HiddenValue& v);
  bool inert() const;
  void setInert(bool v);
  String accessKey() const;
  String accessKeyLabel() const;
  bool draggable() const;
  void setDraggable(bool v);
  bool spellcheck() const;
  void setSpellcheck(bool v);
  String autocapitalize() const;
  void setAutocapitalize(const String& v);
  bool autocorrect() const;
  void setAutocorrect(bool v);
  String writingSuggestions() const;
  void setWritingSuggestions(const String& v);
  unsigned headingOffset() const;
  void setHeadingOffset(unsigned v);
  bool headingReset() const;
  void setHeadingReset(bool v);
  bool autofocus() const;
  String contentEditable() const;  // "true" | "false" | "plaintext-only" | "inherit"
  void setContentEditable(const String& v, ExceptionState& es);
  bool isContentEditable() const;
  String enterKeyHint() const;
  void setEnterKeyHint(const String& v);
  String inputMode() const;
  void setInputMode(const String& v);
  String popover() const;  // "auto" | "manual" | "hint" | null
  void setPopover(const String& v);
  String nonce() const;
  void setNonce(const String& v);
  // HTML §3.2.8 innerText / outerText. The getter runs the "rendered text collection steps": through the provider a
  // style-aware module installs (setInnerTextProvider), else the DOM-level algorithm below that treats an element
  // with a layout object as rendered and uses the UA defaults of the HTML elements for block-ness.
  String innerText() const;
  void setInnerText(const String& text);
  String outerText() const { return innerText(); }
  void setOuterText(const String& text, ExceptionState& es);
  using InnerTextProvider = std::function<std::optional<String>(const HTMLElement&)>;
  static void setInnerTextProvider(InnerTextProvider provider);
  dom::DOMStringMap* dataset();
  int tabIndex() const override;
  void setTabIndex(int v);

  // --- behaviour -------------------------------------------------------------------
  void click();
  // focus()/blur() go through the browser's focus controller via Document host.
  void focus(bool preventScroll = false, bool focusVisible = false);
  void focus(const FocusOptions& options) { focus(options.preventScroll, options.focusVisible.value_or(false)); }
  void blur();
  // Popover API.
  void showPopover(const ShowPopoverOptions& options, ExceptionState& es);
  void showPopover(ExceptionState& es);
  void hidePopover(ExceptionState& es);
  bool togglePopover(const std::variant<TogglePopoverOptions, bool>& options, ExceptionState& es);
  bool togglePopover(std::optional<bool> force, ExceptionState& es);
  bool popoverOpen() const;  // the popover visibility state is showing (interactive/popover.h)
  // HTML "the directionality" with dir=auto text-content rules for HTML elements.
  gfx::TextDirection directionality() const override;
  // HTML §3.2.6.1 "auto directionality" input of a form-associated text control (textarea, text-like input): its
  // value, when `this` is one. The forms package overrides it.
  virtual bool autoDirectionalityControlValue(String& value) const { return false; }
  bool supportsFocus() const override;
  bool isInteractiveContent() const override;
  bool matchesReadWritePseudo() const override;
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
  // Event handler IDL attributes (onclick, ...) are stored in an EventHandlerMap (html/event_handlers.h), which
  // keeps one activation listener per handler; content attributes become uncompiled handlers through
  // ScriptHost::createAttributeEventHandler. body and frameset override these two for the Window-reflecting set.
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  virtual void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);
#define HTML_ELEMENT_EH(name) HTML_DECLARE_EVENT_HANDLER_ACCESSOR(name)
  HTML_GLOBAL_EVENT_HANDLERS(HTML_ELEMENT_EH)
#undef HTML_ELEMENT_EH
  HTML_EXTRA_GLOBAL_EVENT_HANDLERS(HTML_DECLARE_EVENT_HANDLER_ACCESSOR)
  void attributeChanged(const dom::AttributeModification& mod) override;
  void childrenChanged(const ChildrenChange& change) override;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
  void traceJS(JSTracer& tracer) const override;
  // Registers an autofocus candidate when inserted into a connected tree (HTML "autofocus processing model"); element
  // classes that override insertedInto must call this first.
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;

 protected:
  // Default "bubble click to activation" helpers for subclasses.
  void dispatchSimulatedClick();

 private:
  EventHandlerMap handlers_;
  RefPtr<dom::DOMStringMap> dataset_;
  String nonce_;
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
