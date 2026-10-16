#include "html/elements/html_element.h"

#include "base/string_utils.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/shadow_root.h"
#include "dom/events/ui_events.h"
#include "generated/dom/attribute_names.h"
#include "generated/dom/element_names.h"
#include "html/mathml/mathml_element.h"

namespace web::html {

using dom::QualifiedName;

namespace {
QualifiedName qn(const AtomicString& name) { return QualifiedName::attribute(name); }
}  // namespace

HTMLElement::HTMLElement(dom::Document& document, const QualifiedName& name) : dom::Element(document, name) {}
HTMLElement::~HTMLElement() = default;

String HTMLElement::title() const { return getAttribute(qn(attr_names::kTitle)).string(); }
String HTMLElement::lang() const { return getAttribute(qn(attr_names::kLang)).string(); }
bool HTMLElement::translate() const {
  for (const dom::Element* e = this; e; e = e->parentElement()) {
    const AtomicString& v = e->getAttribute(qn(attr_names::kTranslate));
    if (v.equalsIgnoringASCIICase(u"no")) return false;
    if (!v.isNull()) return true;
  }
  return true;
}
void HTMLElement::setTranslate(bool v) { setAttribute(qn(attr_names::kTranslate), AtomicString(v ? "yes" : "no")); }
String HTMLElement::dir() const {
  const AtomicString& v = getAttribute(qn(attr_names::kDir));
  for (const char* k : {"ltr", "rtl", "auto"})
    if (v.equalsIgnoringASCIICase(String(k).view())) return k;
  return String::emptyString();
}
void HTMLElement::setDir(const String& v) { setAttribute(qn(attr_names::kDir), AtomicString(v)); }
bool HTMLElement::hidden() const { return hasAttribute(qn(attr_names::kHidden)); }
void HTMLElement::setHidden(bool v) { setBooleanAttribute(qn(attr_names::kHidden), v); }
bool HTMLElement::inert() const { return hasAttribute(qn(attr_names::kInert)); }
void HTMLElement::setInert(bool v) { setBooleanAttribute(qn(attr_names::kInert), v); }
String HTMLElement::accessKey() const { return getAttribute(qn(attr_names::kAccesskey)).string(); }
bool HTMLElement::draggable() const {
  const AtomicString& v = getAttribute(qn(attr_names::kDraggable));
  if (v.equalsIgnoringASCIICase(u"true")) return true;
  if (v.equalsIgnoringASCIICase(u"false")) return false;
  return isImageElement() || (isAnchorElement() && hasAttribute(qn(attr_names::kHref)));
}
void HTMLElement::setDraggable(bool v) { setAttribute(qn(attr_names::kDraggable), AtomicString(v ? "true" : "false")); }
bool HTMLElement::spellcheck() const {
  for (const dom::Element* e = this; e; e = e->parentElement()) {
    const AtomicString& v = e->getAttribute(qn(attr_names::kSpellcheck));
    if (v.equalsIgnoringASCIICase(u"false")) return false;
    if (!v.isNull()) return true;
  }
  return true;
}
void HTMLElement::setSpellcheck(bool v) { setAttribute(qn(attr_names::kSpellcheck), AtomicString(v ? "true" : "false")); }
String HTMLElement::autocapitalize() const { return getAttribute(qn(attr_names::kAutocapitalize)).string(); }
void HTMLElement::setAutocapitalize(const String& v) { setAttribute(qn(attr_names::kAutocapitalize), AtomicString(v)); }
bool HTMLElement::autofocus() const { return hasAttribute(qn(attr_names::kAutofocus)); }

String HTMLElement::contentEditable() const {
  const AtomicString& v = getAttribute(qn(attr_names::kContenteditable));
  if (v.isNull()) return "inherit";
  if (v.isEmpty() || v.equalsIgnoringASCIICase(u"true")) return "true";
  if (v.equalsIgnoringASCIICase(u"false")) return "false";
  if (v.equalsIgnoringASCIICase(u"plaintext-only")) return "plaintext-only";
  return "inherit";
}
void HTMLElement::setContentEditable(const String& v, ExceptionState& es) {
  String lower = v.toLowerASCII();
  if (lower == "inherit") {
    removeAttribute(qn(attr_names::kContenteditable));
  } else if (lower == "true" || lower == "false" || lower == "plaintext-only") {
    setAttribute(qn(attr_names::kContenteditable), AtomicString(lower));
  } else {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The value provided ('" + v + "') is not one of 'true', 'false', 'plaintext-only', or 'inherit'.");
  }
}
bool HTMLElement::isContentEditable() const {
  for (const dom::Element* e = this; e; e = e->parentElement()) {
    const AtomicString& v = e->getAttribute(qn(attr_names::kContenteditable));
    if (v.isNull()) continue;
    if (v.isEmpty() || v.equalsIgnoringASCIICase(u"true") || v.equalsIgnoringASCIICase(u"plaintext-only")) return true;
    if (v.equalsIgnoringASCIICase(u"false")) return false;
  }
  return document().designMode() == "on";
}
String HTMLElement::enterKeyHint() const { return getAttribute(qn(attr_names::kEnterkeyhint)).string(); }
String HTMLElement::inputMode() const { return getAttribute(qn(attr_names::kInputmode)).string(); }
String HTMLElement::popover() const {
  const AtomicString& v = getAttribute(qn(attr_names::kPopover));
  if (v.isNull()) return String();
  if (v.isEmpty() || v.equalsIgnoringASCIICase(u"auto")) return "auto";
  if (v.equalsIgnoringASCIICase(u"hint")) return "hint";
  return "manual";
}
void HTMLElement::setPopover(const String& v) {
  if (v.isNull())
    removeAttribute(qn(attr_names::kPopover));
  else
    setAttribute(qn(attr_names::kPopover), AtomicString(v));
}
String HTMLElement::nonce() const { return getAttribute(qn(attr_names::kNonce)).string(); }
void HTMLElement::setNonce(const String& v) { setAttribute(qn(attr_names::kNonce), AtomicString(v)); }

void HTMLElement::setInnerText(const String& text) {
  // HTML "set the inner text": split on LF/CRLF into text nodes and <br>.
  removeAllChildren();
  StringView v = text.view();
  size_t start = 0;
  for (size_t i = 0; i <= v.size(); ++i) {
    bool lineBreak = i < v.size() && (v[i] == '\n' || v[i] == '\r');
    if (i == v.size() || lineBreak) {
      if (i > start) appendChildInternal(dom::Text::create(document(), String(v.substr(start, i - start))));
      if (lineBreak) {
        appendChildInternal(document().createElement(QualifiedName::html(html_names::kBr), false));
        if (v[i] == '\r' && i + 1 < v.size() && v[i + 1] == '\n') ++i;
      }
      start = i + 1;
    }
  }
}

void HTMLElement::setOuterText(const String& text, ExceptionState& es) {
  dom::ContainerNode* parent = parentNode();
  if (!parent) {
    es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, "The element has no parent.");
    return;
  }
  RefPtr<dom::DocumentFragment> frag = document().createDocumentFragment();
  RefPtr<HTMLElement> keep(this);
  frag->appendChildInternal(dom::Text::create(document(), text));
  parent->replaceChild(frag, *this, es);
}

dom::DOMStringMap* HTMLElement::dataset() {
  if (!dataset_) dataset_ = makeRef<dom::DOMStringMap>(*this);
  return dataset_.get();
}

void HTMLElement::click() {
  // HTML "fire a synthetic pointer event named click" (non-trusted isTrusted=false).
  dom::PointerEvent::Init init;
  init.bubbles = true;
  init.cancelable = true;
  init.composed = true;
  init.view = document().windowEventTarget();
  init.pointerId = 1;
  init.isPrimary = true;
  RefPtr<dom::PointerEvent> event = makeRef<dom::PointerEvent>(AtomicString("click"), init);
  event->setTrusted(false);
  dispatchEvent(*event);
}

void HTMLElement::dispatchSimulatedClick() { click(); }

void HTMLElement::focus(bool, bool) {
  if (!isFocusable()) return;
  if (document().host()) document().host()->requestFocusChange(this);
  else document().setFocusedElement(this);
}

void HTMLElement::blur() {
  if (document().focusedElement() != this) return;
  if (document().host()) document().host()->requestFocusChange(nullptr);
  else document().setFocusedElement(nullptr);
}

void HTMLElement::showPopover(ExceptionState& es) {
  if (popover().isNull()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "Not supported on elements that do not have a valid value for the 'popover' attribute.");
    return;
  }
  if (popoverOpen_ || !isConnected()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Invalid on popover elements which are already open or disconnected.");
    return;
  }
  RefPtr<dom::ToggleEvent> before = makeRef<dom::ToggleEvent>(AtomicString("beforetoggle"), "closed", "open", dom::EventInit{false, true, false});
  if (!dispatchEvent(*before)) return;
  popoverOpen_ = true;
  document().addToTopLayer(*this);
  if (document().renderingHost()) document().renderingHost()->pseudoStateChanged(*this, dom::PseudoState::PopoverOpen);
  RefPtr<dom::ToggleEvent> after = makeRef<dom::ToggleEvent>(AtomicString("toggle"), "closed", "open");
  document().eventLoop().postTask(TaskSource::DOMManipulation, [self = RefPtr<HTMLElement>(this), after] { self->dispatchEvent(*after); });
}

void HTMLElement::hidePopover(ExceptionState& es) {
  if (popover().isNull()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "Not supported on elements that do not have a valid value for the 'popover' attribute.");
    return;
  }
  if (!popoverOpen_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Invalid on popover elements that aren't already showing.");
    return;
  }
  RefPtr<dom::ToggleEvent> before = makeRef<dom::ToggleEvent>(AtomicString("beforetoggle"), "open", "closed", dom::EventInit{false, false, false});
  dispatchEvent(*before);
  popoverOpen_ = false;
  document().removeFromTopLayer(*this);
  if (document().renderingHost()) document().renderingHost()->pseudoStateChanged(*this, dom::PseudoState::PopoverOpen);
  RefPtr<dom::ToggleEvent> after = makeRef<dom::ToggleEvent>(AtomicString("toggle"), "open", "closed");
  document().eventLoop().postTask(TaskSource::DOMManipulation, [self = RefPtr<HTMLElement>(this), after] { self->dispatchEvent(*after); });
}

bool HTMLElement::togglePopover(std::optional<bool> force, ExceptionState& es) {
  if (popoverOpen_ && (!force || !*force)) {
    hidePopover(es);
    return false;
  }
  if (!popoverOpen_ && (!force || *force)) {
    showPopover(es);
    return !es.hadException();
  }
  return popoverOpen_;
}

gfx::TextDirection HTMLElement::directionality() const { return Element::directionality(); }

int HTMLElement::tabIndex() const { return Element::tabIndex(); }

bool HTMLElement::supportsFocus() const {
  if (hasAttribute(qn(attr_names::kTabindex))) return true;
  if (isContentEditable()) return true;
  return false;
}

bool HTMLElement::isInteractiveContent() const { return false; }

dom::EventListener* HTMLElement::attributeEventHandler(const AtomicString& type) {
  auto it = handlers_.find(type);
  return it == handlers_.end() ? nullptr : it->second.get();
}

void HTMLElement::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  if (auto it = handlers_.find(type); it != handlers_.end()) removeEventListener(type, *it->second, false);
  if (!listener) {
    handlers_.erase(type);
    return;
  }
  handlers_[type] = listener;
  addEventListener(type, listener, false);
}

void HTMLElement::attributeChanged(const dom::AttributeModification& mod) {
  Element::attributeChanged(mod);
  const AtomicString& local = mod.name.localName();
  // Event handler content attributes: on<event>.
  if (local.length() > 2 && local[0] == 'o' && local[1] == 'n' && mod.name.namespaceURI().isNull()) {
    AtomicString type(local.string().substring(2));
    if (mod.newValue.isNull()) {
      setAttributeEventHandler(type, nullptr);
    } else if (dom::ScriptHost* host = document().scriptHost(); host && document().scriptingEnabled()) {
      setAttributeEventHandler(type, host->createAttributeEventHandler(*this, type, mod.newValue.string(), document().url(), 0));
    }
  }
  if (local == attr_names::kHidden || local == attr_names::kDir || local == attr_names::kLang || local == attr_names::kContenteditable ||
      local == attr_names::kInert)
    setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
}

void HTMLElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  // Element classes add their own; HTMLElement handles `dir` -> direction/unicode-bidi
  // which the UA stylesheet covers via attribute selectors, so nothing here.
  (void)out;
}

void HTMLElement::traceJS(JSTracer& tracer) const {
  Element::traceJS(tracer);
  for (auto& [type, listener] : handlers_) listener->traceJS(tracer);
}

// --- registration ------------------------------------------------------------------------

void ElementClassRegistry::add(const AtomicString& localName, HTMLElementFactoryFn factory) { factories_[localName] = std::move(factory); }
HTMLElementFactoryFn* ElementClassRegistry::lookup(const AtomicString& localName) {
  auto it = factories_.find(localName);
  return it == factories_.end() ? nullptr : &it->second;
}

ElementClassRegistry& elementClassRegistry() {
  static ElementClassRegistry* r = new ElementClassRegistry();
  return *r;
}

void registerHTMLElements() {
  static bool done = false;
  if (done) return;
  done = true;
  initWellKnownNames();
  ElementClassRegistry& registry = elementClassRegistry();
#define CALL_HOOK(name) name(registry);
  HTML_ELEMENT_PACKAGE_HOOKS(CALL_HOOK)
#undef CALL_HOOK
  dom::registerElementFactory(ns_names::kHTML, [](dom::Document& doc, const dom::QualifiedName& name, bool createdByParser) -> RefPtr<dom::Element> {
    if (HTMLElementFactoryFn* fn = elementClassRegistry().lookup(name.localName())) return (*fn)(doc, name, createdByParser);
    if (html_names::interfaceForTag(name.localName())) return adoptRef(new HTMLElement(doc, name));
    return adoptRef(new HTMLUnknownElement(doc, name));
  });
  registerMathMLElements();
}

}  // namespace web::html
