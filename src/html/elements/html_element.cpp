#include "html/elements/html_element.h"

#include <cmath>

#include "base/string_utils.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/shadow_root.h"
#include "dom/events/ui_events.h"
#include "generated/dom/attribute_names.h"
#include "generated/dom/element_names.h"
#include "html/elements/sections/aria_reflection.h"
#include "html/elements/sections/core_support.h"
#include "html/mathml/mathml_element.h"
#include "unicode/bidi.h"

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
  // HTML translate: the nearest ancestor with a translate attribute in the yes/no states decides.
  for (const dom::Element* e = this; e; e = e->parentElement()) {
    const AtomicString& v = e->getAttribute(qn(attr_names::kTranslate));
    if (v.equalsIgnoringASCIICase(u"no")) return false;
    if (v.equalsIgnoringASCIICase(u"yes") || v.isEmpty() && !v.isNull()) return true;
  }
  return true;
}
void HTMLElement::setTranslate(bool v) { setAttribute(qn(attr_names::kTranslate), AtomicString(v ? "yes" : "no")); }
String HTMLElement::dir() const { return core::enumerated(*this, qn(attr_names::kDir), {"ltr", "rtl", "auto"}, nullptr, nullptr); }
void HTMLElement::setDir(const String& v) { setAttribute(qn(attr_names::kDir), AtomicString(v)); }

// HTML the hidden attribute: the "until-found" keyword is its own state; any other present value is "hidden".
HiddenValue HTMLElement::hidden() const {
  const AtomicString& v = getAttribute(qn(attr_names::kHidden));
  if (v.equalsIgnoringASCIICase(u"until-found")) return std::variant<bool, double, String>(String("until-found"));
  return std::variant<bool, double, String>(!v.isNull());
}
void HTMLElement::setHidden(const HiddenValue& value) {
  // The IDL setter (HTML "hidden" attribute setter steps).
  bool remove = !value;
  bool untilFound = false;
  if (value) {
    if (auto* b = std::get_if<bool>(&*value)) remove = !*b;
    else if (auto* d = std::get_if<double>(&*value)) remove = (*d == 0 || std::isnan(*d));
    else if (auto* s = std::get_if<String>(&*value)) {
      untilFound = s->equalsIgnoringASCIICase(u"until-found");
      remove = s->isEmpty();
    }
  }
  if (untilFound) setAttribute(qn(attr_names::kHidden), AtomicString("until-found"));
  else if (remove) removeAttribute(qn(attr_names::kHidden));
  else setAttribute(qn(attr_names::kHidden), AtomicString(""));
}
bool HTMLElement::inert() const { return hasAttribute(qn(attr_names::kInert)); }
void HTMLElement::setInert(bool v) { setBooleanAttribute(qn(attr_names::kInert), v); }
String HTMLElement::accessKey() const { return getAttribute(qn(attr_names::kAccesskey)).string(); }
String HTMLElement::accessKeyLabel() const {
  // Blink on macOS: the access key modifiers are Control+Option.
  const AtomicString& k = getAttribute(qn(attr_names::kAccesskey));
  return k.length() == 1 ? String(u"⌃⌥") + k.string() : String::emptyString();
}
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
    if (v.equalsIgnoringASCIICase(u"true") || (v.isEmpty() && !v.isNull())) return true;
  }
  return true;
}
void HTMLElement::setSpellcheck(bool v) { setAttribute(qn(attr_names::kSpellcheck), AtomicString(v ? "true" : "false")); }
String HTMLElement::autocapitalize() const {
  // HTML autocapitalization hint: "off" is the none state, "on" is sentences; a missing attribute is "" and, as Chrome
  // does, an invalid value is the sentences state.
  String v = core::enumerated(*this, qn(attr_names::kAutocapitalize), {"", "none", "off", "on", "sentences", "words", "characters"}, "", "sentences");
  return v == "off" ? String("none") : v == "on" ? String("sentences") : v;
}
void HTMLElement::setAutocapitalize(const String& v) { setAttribute(qn(attr_names::kAutocapitalize), AtomicString(v)); }
bool HTMLElement::autocorrect() const {
  return !getAttribute(qn(attr_names::kAutocorrect)).equalsIgnoringASCIICase(u"off");
}
void HTMLElement::setAutocorrect(bool v) { setAttribute(qn(attr_names::kAutocorrect), AtomicString(v ? "on" : "off")); }
String HTMLElement::writingSuggestions() const {
  return core::enumerated(*this, qn(attr_names::kWritingsuggestions), {"true", "false"}, "true", "true");
}
void HTMLElement::setWritingSuggestions(const String& v) { setAttribute(qn(attr_names::kWritingsuggestions), AtomicString(v)); }
unsigned HTMLElement::headingOffset() const { return core::reflectedUnsigned(*this, qn(attr_names::kHeadingoffset), 0, 0, 8); }
void HTMLElement::setHeadingOffset(unsigned v) { core::setReflectedUnsigned(*this, qn(attr_names::kHeadingoffset), v, 0, 0, 8); }
bool HTMLElement::headingReset() const { return hasAttribute(qn(attr_names::kHeadingreset)); }
void HTMLElement::setHeadingReset(bool v) { setBooleanAttribute(qn(attr_names::kHeadingreset), v); }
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
String HTMLElement::enterKeyHint() const {
  return core::enumerated(*this, qn(attr_names::kEnterkeyhint), {"enter", "done", "go", "next", "previous", "search", "send"}, nullptr, nullptr);
}
void HTMLElement::setEnterKeyHint(const String& v) { setAttribute(qn(attr_names::kEnterkeyhint), AtomicString(v)); }
String HTMLElement::inputMode() const {
  return core::enumerated(*this, qn(attr_names::kInputmode), {"none", "text", "tel", "url", "email", "numeric", "decimal", "search"}, nullptr, nullptr);
}
void HTMLElement::setInputMode(const String& v) { setAttribute(qn(attr_names::kInputmode), AtomicString(v)); }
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
// The [CryptographicNonce] internal slot (CSP §"nonce hiding"): the IDL attribute reads and writes the slot, never the
// content attribute (Chrome: tests/probes/html-elements-core); the content attribute updates the slot.
String HTMLElement::nonce() const { return nonce_.isNull() ? String::emptyString() : nonce_; }
void HTMLElement::setNonce(const String& v) { nonce_ = v; }

// --- innerText / outerText (HTML §3.2.8) -------------------------------------------------------------------------------

namespace {

HTMLElement::InnerTextProvider& innerTextProvider() {
  static HTMLElement::InnerTextProvider* p = new HTMLElement::InnerTextProvider();
  return *p;
}

// One item of the "rendered text collection steps" result: a string, or a required line break count.
struct TextItem {
  String text;
  int breaks = 0;
  bool preserved = false;  // white-space: pre-like text keeps its spaces
};

bool isOneOf(const dom::Element& e, std::initializer_list<const char*> names) {
  for (const char* n : names)
    if (e.localName() == n) return true;
  return false;
}

// The UA default `display: block` (or table-caption) elements of html.css, for a DOM-level approximation of "block-level".
bool isBlockLevelTag(const dom::Element& e) {
  return isOneOf(e, {"address", "article", "aside", "blockquote", "body", "caption", "center", "dd", "details", "dialog", "dir", "div",
                     "dl", "dt", "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3", "h4", "h5", "h6", "header",
                     "hgroup", "hr", "html", "legend", "li", "listing", "main", "menu", "nav", "ol", "optgroup", "option", "p",
                     "plaintext", "pre", "search", "section", "summary", "table", "ul", "xmp"});
}

// HTML §3.2.8.2 "rendered text collection steps" over the DOM. `preserve` is white-space: pre-like inheritance.
void collectRenderedText(const dom::Node& node, bool preserve, std::vector<TextItem>& out) {
  if (node.isElementNode()) {
    const auto& element = static_cast<const dom::Element&>(node);
    // "If node is not being rendered": no layout object (display: none, or never laid out). display: contents has none
    // either but its children are rendered, so they are visited.
    bool rendered = element.layoutObject() != nullptr;
    if (!rendered && !element.computedStyle()) return;
    // A textarea is a replaced-like control: its text is not part of the rendered text of its container.
    if (element.isHTMLElement() && element.localName() == "textarea") return;
    bool pre = preserve || isOneOf(element, {"pre", "listing", "xmp", "plaintext"});
    size_t start = out.size();
    for (const dom::Node* c = element.firstChild(); c; c = c->nextSibling()) collectRenderedText(*c, pre, out);
    if (element.isHTMLElement() && element.localName() == "br") out.push_back({"\n", 0});
    if (!element.isHTMLElement()) return;
    if (isOneOf(element, {"td", "th"})) {
      const dom::Element* next = element.nextElementSibling();
      if (next && isOneOf(*next, {"td", "th"})) out.push_back({"\t", 0});
    } else if (element.localName() == "tr") {
      const dom::Element* next = element.nextElementSibling();
      if (next && next->localName() == "tr") {
        out.insert(out.begin() + start, {String(), 1});
        out.push_back({String(), 1});
      }
    }
    int count = element.localName() == "p" ? 2 : isBlockLevelTag(element) ? 1 : 0;
    if (count) {
      out.insert(out.begin() + start, {String(), count});
      out.push_back({String(), count});
    }
    return;
  }
  if (node.isTextNode() && node.layoutObject()) {
    String data = static_cast<const dom::CharacterData&>(node).data();
    if (preserve) {
      out.push_back({data, 0, true});
      return;
    }
    // white-space: normal: collapse each run of ASCII whitespace to one space.
    StringBuilder b;
    bool space = false;
    for (char16_t c : data.view()) {
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
        space = true;
        continue;
      }
      if (space) b.append(u' ');
      space = false;
      b.append(c);
    }
    if (space) b.append(u' ');
    out.push_back({b.releaseString(), 0});
  }
}

}  // namespace

void HTMLElement::setInnerTextProvider(InnerTextProvider provider) { innerTextProvider() = std::move(provider); }

String HTMLElement::innerText() const {
  // Blink's HTMLElement::innerText brings style and layout up to date first, so edits made by script are seen.
  if (isConnected()) const_cast<dom::Document&>(document()).updateStyleAndLayoutIfNeeded();
  // Step 1: not rendered (no layout object) -> the descendant text content.
  if (!layoutObject()) return textContent();
  if (innerTextProvider()) {
    if (std::optional<String> r = innerTextProvider()(*this)) return *r;
  }
  std::vector<TextItem> items;
  collectRenderedText(*this, false, items);
  // Steps 3-5: drop the leading and trailing required line break counts, turn each interior run into that many LFs;
  // collapsible spaces next to a line break are removed (the white-space processing "at start and end of lines").
  StringBuilder b;
  int pending = 0;
  bool lineStart = true, started = false, lastPreserved = false;
  auto trimTrailingSpaces = [&b]() {
    String s = b.toString();
    size_t n = s.length();
    while (n && s.view()[n - 1] == ' ') --n;
    b.clear();
    b.append(s.view().substr(0, n));
  };
  for (const TextItem& item : items) {
    if (item.text.isNull() || (item.text.isEmpty() && item.breaks)) {
      pending = std::max(pending, item.breaks);
      continue;
    }
    if (item.text == "\n" && !item.preserved) {
      if (!lastPreserved) trimTrailingSpaces();
      b.append(u'\n');
      lineStart = true;
      started = true;
      continue;
    }
    String text = item.text;
    if (pending && started) {
      if (!lastPreserved) trimTrailingSpaces();
      for (int i = 0; i < pending; ++i) b.append(u'\n');
      lineStart = true;
    }
    pending = 0;
    if (lineStart && !item.preserved) {
      size_t skip = 0;
      while (skip < text.length() && text.view()[skip] == ' ') ++skip;
      text = String(text.view().substr(skip));
    }
    if (text.isEmpty()) continue;
    b.append(text.view());
    lineStart = text.view().back() == '\n';
    started = true;
    lastPreserved = item.preserved;
  }
  if (!lastPreserved) trimTrailingSpaces();
  return b.releaseString();
}

namespace {
// HTML §3.2.8 "rendered text fragment": the text split at LF/CR/CRLF into Text nodes separated by <br>.
RefPtr<dom::DocumentFragment> renderedTextFragment(dom::Document& document, const String& input) {
  RefPtr<dom::DocumentFragment> fragment = document.createDocumentFragment();
  StringView v = input.view();
  size_t start = 0;
  for (size_t i = 0; i <= v.size(); ++i) {
    bool lineBreak = i < v.size() && (v[i] == '\n' || v[i] == '\r');
    if (i == v.size() || lineBreak) {
      if (i > start) fragment->appendChildInternal(dom::Text::create(document, String(v.substr(start, i - start))));
      if (lineBreak) {
        fragment->appendChildInternal(document.createElement(QualifiedName::html(html_names::kBr), false));
        if (v[i] == '\r' && i + 1 < v.size() && v[i + 1] == '\n') ++i;
      }
      start = i + 1;
    }
  }
  return fragment;
}
}  // namespace

void HTMLElement::setInnerText(const String& text) {
  // HTML "set the inner text": replace all with the rendered text fragment.
  RefPtr<dom::DocumentFragment> fragment = renderedTextFragment(document(), text);
  replaceAllChildren(fragment->hasChildNodes() ? RefPtr<dom::Node>(fragment) : nullptr);
}

void HTMLElement::setOuterText(const String& text, ExceptionState& es) {
  // HTML §3.2.8 outerText setter steps.
  dom::ContainerNode* parent = parentNode();
  if (!parent) {
    es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, "The element has no parent.");
    return;
  }
  RefPtr<HTMLElement> keep(this);
  RefPtr<dom::Node> next = nextSibling(), previous = previousSibling();
  RefPtr<dom::DocumentFragment> fragment = renderedTextFragment(document(), text);
  if (!fragment->hasChildNodes()) fragment->appendChildInternal(dom::Text::create(document(), String()));
  parent->replaceChild(fragment, *this, es);
  if (es.hadException()) return;
  // Merge the new text with adjacent Text nodes.
  auto merge = [&](dom::Node* left, dom::Node* right) {
    if (!left || !right || !left->isTextNode() || !right->isTextNode()) return;
    auto& l = static_cast<dom::CharacterData&>(*left);
    l.appendData(static_cast<dom::CharacterData&>(*right).data());
    right->remove();
  };
  if (next) merge(next->previousSibling(), next.get());
  if (previous) merge(previous.get(), previous->nextSibling());
}

dom::DOMStringMap* HTMLElement::dataset() {
  if (!dataset_) dataset_ = makeRef<dom::DOMStringMap>(*this);
  return dataset_.get();
}

void HTMLElement::click() {
  // HTML click(): disabled form controls do nothing, and a click already in progress does not nest.
  static thread_local std::vector<const HTMLElement*> inProgress;
  if (isDisabledFormControl()) return;
  for (const HTMLElement* e : inProgress)
    if (e == this) return;
  inProgress.push_back(this);
  // "fire a synthetic pointer event named click" (not trusted).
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
  inProgress.pop_back();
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

ShowPopoverOptions::ShowPopoverOptions() = default;
ShowPopoverOptions::~ShowPopoverOptions() = default;
ShowPopoverOptions::ShowPopoverOptions(const ShowPopoverOptions&) = default;
ShowPopoverOptions& ShowPopoverOptions::operator=(const ShowPopoverOptions&) = default;

// The `source` option (the invoker that anchors the popover) belongs to html-interactive-scripting's popover work.
void HTMLElement::showPopover(const ShowPopoverOptions&, ExceptionState& es) { showPopover(es); }

bool HTMLElement::togglePopover(const std::variant<TogglePopoverOptions, bool>& options, ExceptionState& es) {
  if (const bool* force = std::get_if<bool>(&options)) return togglePopover(std::optional<bool>(*force), es);
  return togglePopover(std::get<TogglePopoverOptions>(options).force, es);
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

// --- directionality (HTML §3.2.6.1) -------------------------------------------------------------------------------------

namespace {
bool hasDirState(const dom::Element& e, const AtomicString& v) {
  return v.equalsIgnoringASCIICase(u"ltr") || v.equalsIgnoringASCIICase(u"rtl") || v.equalsIgnoringASCIICase(u"auto");
}

// HTML "auto directionality" of `element`'s descendants (P2/P3 over the first strong character), skipping bdi, script,
// style, textarea and any element with a dir attribute in a defined state. Returns false when no strong character exists.
bool autoDirectionOfDescendants(const dom::Element& element, gfx::TextDirection& result) {
  const dom::Node* n = element.firstChild();
  while (n) {
    bool descend = true;
    if (n->isElementNode()) {
      const auto& e = static_cast<const dom::Element&>(*n);
      if (e.isHTMLElement() && (e.localName() == "bdi" || e.localName() == "script" || e.localName() == "style" || e.localName() == "textarea"))
        descend = false;
      if (hasDirState(e, e.getAttribute(qn(attr_names::kDir)))) descend = false;
    } else if (n->isTextNode()) {
      bool found = false;
      unicode::Direction d = unicode::detectBaseDirection(static_cast<const dom::CharacterData&>(*n).data().view(), &found);
      if (found) {
        result = d == unicode::Direction::Rtl ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr;
        return true;
      }
    }
    if (descend && n->firstChild()) {
      n = n->firstChild();
      continue;
    }
    while (!n->nextSibling()) {  // next node in tree order within `element` (iterative: the DOM can be deep)
      n = n->parentNode();
      if (!n || n == &element) return false;
    }
    n = n->nextSibling();
  }
  return false;
}
}  // namespace

gfx::TextDirection HTMLElement::directionality() const {
  const dom::Element* e = this;
  while (e) {
    if (e->isHTMLElement()) {
      const AtomicString& v = e->getAttribute(qn(attr_names::kDir));
      if (v.equalsIgnoringASCIICase(u"ltr")) return gfx::TextDirection::Ltr;
      if (v.equalsIgnoringASCIICase(u"rtl")) return gfx::TextDirection::Rtl;
      if (v.equalsIgnoringASCIICase(u"auto") || e->localName() == "bdi") {
        // A form-associated text control uses its value; every other element its descendant text.
        String value;
        gfx::TextDirection result = gfx::TextDirection::Ltr;
        if (static_cast<const HTMLElement*>(e)->autoDirectionalityControlValue(value)) {
          bool found = false;
          unicode::Direction d = unicode::detectBaseDirection(value.view(), &found);
          return d == unicode::Direction::Rtl ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr;
        }
        autoDirectionOfDescendants(*e, result);
        return result;
      }
    }
    // dir is missing or invalid: the parent's directionality (a shadow root's is its host's).
    const dom::ContainerNode* parent = e->parentNode();
    if (!parent) break;
    e = parent->isShadowRoot() ? &static_cast<const dom::ShadowRoot*>(parent)->host() : e->parentElement();
  }
  return gfx::TextDirection::Ltr;
}

int HTMLElement::tabIndex() const { return Element::tabIndex(); }
void HTMLElement::setTabIndex(int v) { setIntegerAttribute(qn(attr_names::kTabindex), v); }

bool HTMLElement::supportsFocus() const {
  if (hasAttribute(qn(attr_names::kTabindex))) return true;
  if (isContentEditable()) return true;
  return false;
}

bool HTMLElement::isInteractiveContent() const { return false; }

// :read-write matches editing hosts: an element whose own contenteditable state is true or plaintext-only.
bool HTMLElement::matchesReadWritePseudo() const {
  const AtomicString& v = getAttribute(qn(attr_names::kContenteditable));
  return !v.isNull() && (v.isEmpty() || v.equalsIgnoringASCIICase(u"true") || v.equalsIgnoringASCIICase(u"plaintext-only"));
}

// --- event handlers ------------------------------------------------------------------------------------------------------

dom::EventListener* HTMLElement::attributeEventHandler(const AtomicString& type) { return handlers_.get(type); }

void HTMLElement::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  handlers_.set(this, type, std::move(listener));
}

// --- autofocus (HTML "autofocus processing model") --------------------------------------------------------------

namespace {
// The document's autofocus candidates and "autofocus processed flag".
class AutofocusState final : public RefCounted<AutofocusState> {
 public:
  std::vector<RefPtr<dom::Element>> candidates;
  bool processed = false, flushQueued = false;
};
const void* autofocusKey() {
  static const char key = 0;
  return &key;
}

// "Flush autofocus candidates": focuses the first candidate that is still a focusable area.
void flushAutofocusCandidates(dom::Document& document) {
  auto* state = static_cast<AutofocusState*>(document.supplement(autofocusKey()));
  if (!state) return;
  state->flushQueued = false;
  while (!state->processed && !state->candidates.empty()) {
    RefPtr<dom::Element> target = state->candidates.front();
    state->candidates.erase(state->candidates.begin());
    if (&target->document() != &document || !target->isConnected() || !target->isFocusable()) continue;
    // A script or user already moved focus: the flag is set and the candidates are dropped.
    if (document.focusedElement() && document.focusedElement() != document.body()) {
      state->processed = true;
      break;
    }
    state->processed = true;
    if (target->isHTMLElement()) static_cast<HTMLElement&>(*target).focus();
  }
  if (state->processed) state->candidates.clear();
}
}  // namespace

void HTMLElement::insertedInto(dom::ContainerNode& insertionPoint) {
  Element::insertedInto(insertionPoint);
  if (!isConnected() || !autofocus()) return;
  // Insertion steps: add to the document's autofocus candidates unless the flag is already set, and flush from a task
  // (the rendering update's "flush autofocus candidates" step).
  dom::Document& doc = document();
  if (!doc.host()) return;
  auto* existing = static_cast<AutofocusState*>(doc.supplement(autofocusKey()));
  RefPtr<AutofocusState> state(existing);
  if (!state) {
    state = makeRef<AutofocusState>();
    doc.setSupplement(autofocusKey(), state);
  }
  if (state->processed) return;
  state->candidates.push_back(this);
  if (state->flushQueued) return;
  state->flushQueued = true;
  RefPtr<dom::Document> keep(&doc);
  doc.eventLoop().postTask(TaskSource::DOMManipulation, [keep] { flushAutofocusCandidates(*keep); }, &doc.taskGroup());
}

void HTMLElement::attributeChanged(const dom::AttributeModification& mod) {
  Element::attributeChanged(mod);
  processEventHandlerContentAttribute(*this, mod, [this](const AtomicString& type, RefPtr<dom::EventListener> value) {
    setAttributeEventHandler(type, std::move(value));
  });
  const AtomicString& local = mod.name.localName();
  if (mod.name.namespaceURI().isNull()) clearAriaReferences(*this, mod.name);
  if (mod.name.namespaceURI().isNull() && local == attr_names::kNonce && !mod.newValue.isNull()) nonce_ = mod.newValue.string();
  if (mod.name.namespaceURI().isNull() &&
      (local == attr_names::kHidden || local == attr_names::kDir || local == attr_names::kLang || local == attr_names::kContenteditable ||
       local == attr_names::kInert))
    setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
  // dir changes the directionality of the subtree (:dir(), bidi); lang changes :lang().
  if (local == attr_names::kDir && document().renderingHost()) document().renderingHost()->pseudoStateChanged(*this, dom::PseudoState::Dir);
  if (local == attr_names::kLang && document().renderingHost()) document().renderingHost()->pseudoStateChanged(*this, dom::PseudoState::Lang);
}

void HTMLElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  // contenteditable maps to -webkit-user-modify (Blink). `hidden` and `dir` are presentation attributes as in Blink
  // (HTMLElement::CollectStyleForPresentationAttribute): the UA stylesheet has no [hidden] rule and only sets unicode-bidi for [dir].
  const AtomicString& hiddenAttr = getAttribute(qn(attr_names::kHidden));
  if (!hiddenAttr.isNull() && localName() != "embed") {
    if (hiddenAttr.equalsIgnoringASCIICase(u"until-found")) out.add("content-visibility", "hidden");
    else out.add("display", "none");
  }
  const AtomicString& dirAttr = getAttribute(qn(attr_names::kDir));
  if (dirAttr.equalsIgnoringASCIICase(u"ltr") || dirAttr.equalsIgnoringASCIICase(u"rtl")) {
    out.add("direction", dirAttr.string().toLowerASCII());
  } else if (dirAttr.equalsIgnoringASCIICase(u"auto") || (localName() == "bdi" && dirAttr.isNull())) {
    out.add("direction", directionality() == gfx::TextDirection::Rtl ? "rtl" : "ltr");
  } else if (localName() == "body" && !dirAttr.isNull()) {
    out.add("direction", "ltr");  // an invalid dir on body resets the direction (Blink)
  }
  const AtomicString& ce = getAttribute(qn(attr_names::kContenteditable));
  if (!ce.isNull()) {
    bool plain = ce.equalsIgnoringASCIICase(u"plaintext-only");
    if (ce.isEmpty() || ce.equalsIgnoringASCIICase(u"true") || plain) {
      out.add("-webkit-user-modify", plain ? "read-write-plaintext-only" : "read-write");
      out.add("overflow-wrap", "break-word");
      out.add("-webkit-line-break", "after-white-space");
    } else if (ce.equalsIgnoringASCIICase(u"false")) {
      out.add("-webkit-user-modify", "read-only");
    }
  }
  const AtomicString& drag = getAttribute(qn(attr_names::kDraggable));
  if (drag.equalsIgnoringASCIICase(u"true")) out.add("-webkit-user-drag", "element");
  else if (drag.equalsIgnoringASCIICase(u"false")) out.add("-webkit-user-drag", "none");
}

bool HTMLElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return name.namespaceURI().isNull() && (name.localName() == attr_names::kContenteditable || name.localName() == attr_names::kDraggable ||
                                          name.localName() == attr_names::kHidden || name.localName() == attr_names::kDir);
}

void HTMLElement::childrenChanged(const ChildrenChange& change) {
  Element::childrenChanged(change);
  // dir=auto (and bdi) take their direction from the descendant text, which feeds the `direction` hint.
  if (document().renderingHost()) {
    const AtomicString& d = getAttribute(qn(attr_names::kDir));
    if (d.equalsIgnoringASCIICase(u"auto") || (localName() == "bdi" && d.isNull())) setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
  }
}

void HTMLElement::traceJS(JSTracer& tracer) const {
  // The event handler slots are listeners on this element, so EventTarget::traceJS (via Element) already reports them.
  Element::traceJS(tracer);
  handlers_.trace(tracer);  // only slots stored without a target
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
