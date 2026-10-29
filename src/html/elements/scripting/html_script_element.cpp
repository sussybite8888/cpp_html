// HTMLScriptElement (HTML §4.12.1): IDL members and the triggers of "prepare the script element".
#include "html/elements/scripting/html_script_element.h"

#include "base/string_utils.h"
#include "dom/character_data.h"
#include "html/elements/scripting/script_runner.h"
#include "html/elements/interactive/interactive_names.h"
#include "html/elements/scripting/script_fetch.h"

namespace web::html {

namespace {
// HTML §2.6.1 "limited to only known values": the canonical keyword matching `value` (ASCII case-insensitively),
// `missing` when the attribute is absent and `invalid` otherwise.
String enumerated(const AtomicString& value, std::initializer_list<const char*> keywords, const char* missing,
                  const char* invalid) {
  if (value.isNull()) return missing ? String(missing) : String();
  for (const char* k : keywords)
    if (value.equalsIgnoringASCIICase(String(k).view())) return k;
  return invalid;
}
}  // namespace

HTMLScriptElement::HTMLScriptElement(dom::Document& document, const dom::QualifiedName& name, bool createdByParser)
    : HTMLElement(document, name) {
  // HTML §13.2.6.4.4 (in head, "a start tag whose tag name is script") and "Parsing XML documents": the parser sets
  // the element's parser document and clears force async. The fragment case's "already started" is set by the
  // parser hook (registration.cpp).
  if (createdByParser) {
    setParserDocument(&document);
    forceAsync_ = false;
  }
}

HTMLScriptElement::~HTMLScriptElement() = default;

String HTMLScriptElement::src() const {
  const AtomicString& value = getAttribute(names::src());
  if (value.isNull()) return String::emptyString();
  url::URL parsed = url::URL::parse(value.view(), &document().baseURL());
  return parsed.isValid() ? String::fromUtf8(parsed.serialize()) : value.string();
}

void HTMLScriptElement::setSrc(const String& value) { setAttribute(names::src(), AtomicString(value)); }

bool HTMLScriptElement::async() const { return forceAsync_ || hasAttribute(names::async()); }

void HTMLScriptElement::setAsync(bool value) {
  // HTML §4.12.1: the async setter sets force async to false, then reflects.
  forceAsync_ = false;
  setBooleanAttribute(names::async(), value);
}

// HTML §2.5.4 CORS settings attributes: missing -> No CORS (null), invalid -> Anonymous.
String HTMLScriptElement::crossOrigin() const {
  return enumerated(getAttribute(names::crossorigin()), {"anonymous", "use-credentials"}, nullptr, "anonymous");
}

void HTMLScriptElement::setCrossOrigin(const String& value) {
  if (value.isNull())
    removeAttribute(names::crossorigin());
  else
    setAttribute(names::crossorigin(), AtomicString(value));
}

// Referrer Policy §3 referrer policy attributes (missing and invalid: the empty string).
String HTMLScriptElement::referrerPolicy() const {
  return enumerated(getAttribute(names::referrerpolicy()),
                    {"", "no-referrer", "no-referrer-when-downgrade", "same-origin", "origin", "strict-origin",
                     "origin-when-cross-origin", "strict-origin-when-cross-origin", "unsafe-url"},
                    "", "");
}

void HTMLScriptElement::setReferrerPolicy(const String& value) { setAttribute(names::referrerpolicy(), AtomicString(value)); }

// HTML §2.5.9 fetch priority attributes (missing and invalid: auto).
String HTMLScriptElement::fetchPriority() const {
  return enumerated(getAttribute(names::fetchpriority()), {"high", "low", "auto"}, "auto", "auto");
}

void HTMLScriptElement::setFetchPriority(const String& value) { setAttribute(names::fetchpriority(), AtomicString(value)); }

String HTMLScriptElement::text() const {
  StringBuilder sb;
  for (dom::Node* c = firstChild(); c; c = c->nextSibling())
    if (c->isTextNode()) sb.append(static_cast<const dom::CharacterData*>(c)->data());
  return sb.releaseString();
}

void HTMLScriptElement::setText(const String& value) {
  // "String replace all with the given value within this element".
  RefPtr<HTMLScriptElement> keep(this);
  replaceAllChildren(value.isEmpty() ? nullptr : RefPtr<dom::Node>(dom::Text::create(document(), value)));
}

dom::DOMTokenList* HTMLScriptElement::blocking() {
  // HTML §2.5.8 blocking attributes: the only supported token is "render".
  if (!blocking_)
    blocking_ = makeRef<dom::DOMTokenList>(*this, names::blocking(), [](const String& t) { return t.equalsIgnoringASCIICase(u"render"); });
  return blocking_.get();
}

bool HTMLScriptElement::supports(const String& type) {
  // HTML §4.12.1 supports(type): "classic", "module", "importmap" and "speculationrules" (Chrome parity: true for
  // speculation rules, which are parsed as nothing here). Case-sensitive.
  return type == "classic" || type == "module" || type == "importmap" || type == "speculationrules";
}

bool HTMLScriptElement::isPotentiallyRenderBlocking() const {
  // HTML §2.5.8: the blocking tokens contain "render", or the element is implicitly potentially render-blocking
  // (§4.12.1: a classic, parser-inserted script without async or defer).
  const AtomicString& blocking = getAttribute(names::blocking());
  if (!blocking.isNull())
    for (const String& token : blocking.string().splitOnWhitespace())
      if (token.equalsIgnoringASCIICase(u"render")) return true;
  return type_ == ScriptType::Classic && parserInserted_ && !hasAttribute(names::async()) && !hasAttribute(names::defer());
}

// HTML §4.12.1.1: "The script HTML element post-connection steps, given insertedNode": if it is connected and not
// parser-inserted, prepare the script element.
void HTMLScriptElement::didFinishInsertingIntoDocument() {
  HTMLElement::didFinishInsertingIntoDocument();
  if (isConnected() && !parserInserted_) ScriptRunner::of(document()).prepareScriptElement(*this, false, TextPosition{});
}

// "The script children changed steps": the post-connection steps again. Chrome (ScriptLoader::ChildrenChanged) runs
// them for child insertions only, not for text data changes or removals; so do we.
void HTMLScriptElement::childrenChanged(const ChildrenChange& change) {
  HTMLElement::childrenChanged(change);
  if (change.type == ChildrenChange::Type::Inserted && isConnected() && !parserInserted_)
    ScriptRunner::of(document()).prepareScriptElement(*this, false, TextPosition{});
}

void HTMLScriptElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& local = mod.name.localName();
  // "When an async attribute is added to a script element el, set el's force async to false."
  if (local == "async" && mod.oldValue.isNull() && !mod.newValue.isNull()) forceAsync_ = false;
  // "The script element is connected and has a src attribute set where previously the element had no such
  // attribute" (and is not parser-inserted).
  if (local == "src" && mod.oldValue.isNull() && !mod.newValue.isNull() && isConnected() && !parserInserted_ &&
      mod.reason != dom::AttributeModification::Reason::ByParser)
    ScriptRunner::of(document()).prepareScriptElement(*this, false, TextPosition{});
}

void HTMLScriptElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  // §2.5.8: an element that stops being connected no longer blocks rendering. The fetch continues: a removed script
  // still executes when its result arrives (§4.12.1.1 "execute the script element" only checks the document).
  if (!isConnected() && renderBlocking_) {
    renderBlocking_ = false;
    document().removeRenderBlockingResource();
  }
}

// HTML §4.12.1.1: "The cloning steps for script elements given node, copy, and subtree are to set copy's already
// started to node's already started."
void HTMLScriptElement::cloningSteps(dom::Node& copy, bool subtree) const {
  HTMLElement::cloningSteps(copy, subtree);
  if (copy.isElementNode() && static_cast<dom::Element&>(copy).isHTMLElement() &&
      static_cast<HTMLElement&>(copy).isScriptElement())
    static_cast<HTMLScriptElement&>(copy).alreadyStarted_ = alreadyStarted_;
}

void HTMLScriptElement::didMoveToNewDocument(dom::Document& oldDocument) {
  HTMLElement::didMoveToNewDocument(oldDocument);
  // The parser document stays "non-null" (parser-inserted) but can no longer be the preparation-time document.
  if (parserDocument_ && parserDocument_ != &document()) parserDocument_ = nullptr;
  if (renderBlocking_) {
    renderBlocking_ = false;
    oldDocument.removeRenderBlockingResource();
  }
}

}  // namespace web::html
