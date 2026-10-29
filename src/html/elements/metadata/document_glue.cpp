#include "html/elements/metadata/document_glue.h"

#include "html/elements/sections/core_support.h"
#include "html/event_handlers.h"

namespace web::html {

namespace {

class DocumentHTMLState final : public RefCounted<DocumentHTMLState> {
 public:
  String domain;  // set by document.domain
  bool domainSet = false;
  EventHandlerMap handlers;
};
const void* stateKey() {
  static const char key = 0;
  return &key;
}
DocumentHTMLState& state(dom::Document& document) {
  if (auto* existing = static_cast<DocumentHTMLState*>(document.supplement(stateKey()))) return *existing;
  RefPtr<DocumentHTMLState> created = makeRef<DocumentHTMLState>();
  document.setSupplement(stateKey(), created);
  return *created;
}

String bodyAttribute(dom::Document& document, const char* name) {
  dom::Element* body = document.body();
  if (!body || !body->isHTMLElement()) return String::emptyString();
  String value = body->getAttribute(AtomicString(name)).string();
  return value.isNull() ? String::emptyString() : value;
}
void setBodyAttribute(dom::Document& document, const char* name, const String& value) {
  dom::Element* body = document.body();
  if (body && body->isHTMLElement()) body->setAttribute(dom::QualifiedName::attribute(AtomicString(name)), AtomicString(value));
}

}  // namespace

String domain(dom::Document& document) {
  DocumentHTMLState& s = state(document);
  if (s.domainSet) return s.domain;
  // The effective domain of an opaque origin (file:, data:, sandboxed) is null: Chrome returns the empty string.
  if (document.origin() == "null" || !document.url().host()) return String::emptyString();
  return String::fromUtf8(document.url().hostname());
}

void setDomain(dom::Document& document, const String& value, ExceptionState& es) {
  String host = document.origin() == "null" ? String() : String::fromUtf8(document.url().hostname());
  String current = domain(document);
  // HTML "document.domain setter": the new value must be a suffix of the current domain on a label boundary, and not a
  // bare public suffix (not checked: no public suffix list is shipped).
  String lower = value.toLowerASCII();
  bool ok = !host.isNull() && !lower.isEmpty() && (lower == current || (current.endsWith(lower.view()) && current.length() > lower.length() &&
                                                                            current.view()[current.length() - lower.length() - 1] == '.'));
  if (!ok) {
    es.throwDOMException(DOMExceptionCode::SecurityError, "'" + value + "' is not a suffix of '" + current + "'.");
    return;
  }
  DocumentHTMLState& s = state(document);
  s.domain = lower;
  s.domainSet = true;
}

String cookie(dom::Document& document, ExceptionState& es) {
  if (!document.host()) return String::emptyString();  // cookie-averse: no browsing context
  // Chrome: a file: page reads no cookies and ignores writes (the network service keeps none for file:); only the
  // other opaque origins (sandboxed documents, data:, about:blank) throw.
  if (document.url().isFileURL()) return String::emptyString();
  if (document.origin() == "null") {
    es.throwDOMException(DOMExceptionCode::SecurityError, "Access is denied for this document.");
    return String();
  }
  String value = document.cookie(es);
  return value.isNull() ? String::emptyString() : value;
}
void setCookie(dom::Document& document, const String& value, ExceptionState& es) {
  if (!document.host()) return;
  if (document.url().isFileURL()) return;
  if (document.origin() == "null") {
    es.throwDOMException(DOMExceptionCode::SecurityError, "Access is denied for this document.");
    return;
  }
  document.setCookie(value, es);
}

String fgColor(dom::Document& d) { return bodyAttribute(d, "text"); }
void setFgColor(dom::Document& d, const String& v) { setBodyAttribute(d, "text", v); }
String linkColor(dom::Document& d) { return bodyAttribute(d, "link"); }
void setLinkColor(dom::Document& d, const String& v) { setBodyAttribute(d, "link", v); }
String vlinkColor(dom::Document& d) { return bodyAttribute(d, "vlink"); }
void setVlinkColor(dom::Document& d, const String& v) { setBodyAttribute(d, "vlink", v); }
String alinkColor(dom::Document& d) { return bodyAttribute(d, "alink"); }
void setAlinkColor(dom::Document& d, const String& v) { setBodyAttribute(d, "alink", v); }
String bgColor(dom::Document& d) { return bodyAttribute(d, "bgcolor"); }
void setBgColor(dom::Document& d, const String& v) { setBodyAttribute(d, "bgcolor", v); }

DocumentVisibilityState visibilityState(dom::Document& document) {
  return document.hidden() ? DocumentVisibilityState::Hidden : DocumentVisibilityState::Visible;
}

void setBody(dom::Document& document, HTMLElement* value, ExceptionState& es) {
  document.setBody(RefPtr<dom::Element>(value), es);
}

void clear(dom::Document&) {}
void captureEvents(dom::Document&) {}
void releaseEvents(dom::Document&) {}

dom::EventListener* onreadystatechange(dom::Document& d) { return state(d).handlers.get(AtomicString("readystatechange")); }
void setOnreadystatechange(dom::Document& d, RefPtr<dom::EventListener> l) {
  state(d).handlers.set(&d, AtomicString("readystatechange"), std::move(l));
}
dom::EventListener* onvisibilitychange(dom::Document& d) { return state(d).handlers.get(AtomicString("visibilitychange")); }
void setOnvisibilitychange(dom::Document& d, RefPtr<dom::EventListener> l) {
  state(d).handlers.set(&d, AtomicString("visibilitychange"), std::move(l));
}

#define HTML_DEFINE_DOCUMENT_EVENT_HANDLER(name)                                                              \
  dom::EventListener* documentOn##name(dom::Document& d) { return state(d).handlers.get(AtomicString(#name)); } \
  void setDocumentOn##name(dom::Document& d, RefPtr<dom::EventListener> l) {                                  \
    state(d).handlers.set(&d, AtomicString(#name), std::move(l));                                             \
  }
HTML_GLOBAL_EVENT_HANDLERS(HTML_DEFINE_DOCUMENT_EVENT_HANDLER)
HTML_EXTRA_GLOBAL_EVENT_HANDLERS(HTML_DEFINE_DOCUMENT_EVENT_HANDLER)
#undef HTML_DEFINE_DOCUMENT_EVENT_HANDLER

}  // namespace web::html
