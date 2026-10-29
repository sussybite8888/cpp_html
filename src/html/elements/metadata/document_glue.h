// The members of the Document partial interface in html.idl that html-elements-core owns and dom::Document does not
// implement as methods (HTML §3.1): domain, the legacy colour attributes, the no-op legacy methods and the Document-only
// event handlers. The bindings manifest (manifests/html_core.json) maps them as free functions of namespace web::html.
#pragma once

#include "base/exception_state.h"
#include "dom/document.h"
#include "html/elements/html_element.h"

namespace web::html {

// document.domain (HTML "relaxing the same-origin restriction"): the host of the document's URL, "" for an opaque
// origin; the setter accepts the host or a registrable suffix of it and is otherwise a SecurityError.
String domain(dom::Document& document);
void setDomain(dom::Document& document, const String& value, ExceptionState& es);

// document.cookie (HTML "cookie" getter and setter): a document with an opaque origin (file:, data:, sandboxed)
// throws SecurityError, as Chrome does; a document without a browsing context has no cookies; everything else reads and
// writes the loader::CookieJar through dom::Document::cookie / setCookie.
String cookie(dom::Document& document, ExceptionState& es);
void setCookie(dom::Document& document, const String& value, ExceptionState& es);

// fgColor / linkColor / vlinkColor / alinkColor / bgColor (HTML "Obsolete features" of Document): the body's
// text, link, vlink, alink and bgcolor content attributes.
String fgColor(dom::Document& document);
void setFgColor(dom::Document& document, const String& value);
String linkColor(dom::Document& document);
void setLinkColor(dom::Document& document, const String& value);
String vlinkColor(dom::Document& document);
void setVlinkColor(dom::Document& document, const String& value);
String alinkColor(dom::Document& document);
void setAlinkColor(dom::Document& document, const String& value);
String bgColor(dom::Document& document);
void setBgColor(dom::Document& document, const String& value);

// document.visibilityState (Page Visibility): the document is "visible" unless the host hid it.
enum class DocumentVisibilityState : uint8_t { Visible, Hidden };
DocumentVisibilityState visibilityState(dom::Document& document);

// document.body = value: dom::Document::setBody takes a RefPtr<Element>, the binding passes the HTMLElement.
void setBody(dom::Document& document, HTMLElement* value, ExceptionState& es);

// document.clear(), captureEvents(), releaseEvents(): no-ops (HTML "obsolete").
void clear(dom::Document& document);
void captureEvents(dom::Document& document);
void releaseEvents(dom::Document& document);

// readystatechange and visibilitychange handlers (HTML "Document-specific event handler IDL attributes").
dom::EventListener* onreadystatechange(dom::Document& document);
void setOnreadystatechange(dom::Document& document, RefPtr<dom::EventListener> listener);
dom::EventListener* onvisibilitychange(dom::Document& document);
void setOnvisibilitychange(dom::Document& document, RefPtr<dom::EventListener> listener);

// GlobalEventHandlers on Document (HTML "event handlers": every Document object supports them as IDL attributes):
// documentOn<type>(document) / setDocumentOn<type>(document, listener), over the document's EventHandlerMap. Not yet
// named in html_core.json: the generator cannot claim a mixin's members for one includer (contract change request);
// the manifest entries are {"get": "web::html::documentOn<type>", "set": "web::html::setDocumentOn<type>"}.
#define HTML_DECLARE_DOCUMENT_EVENT_HANDLER(name)                  \
  dom::EventListener* documentOn##name(dom::Document& document);   \
  void setDocumentOn##name(dom::Document& document, RefPtr<dom::EventListener> listener);
HTML_GLOBAL_EVENT_HANDLERS(HTML_DECLARE_DOCUMENT_EVENT_HANDLER)
HTML_EXTRA_GLOBAL_EVENT_HANDLERS(HTML_DECLARE_DOCUMENT_EVENT_HANDLER)
#undef HTML_DECLARE_DOCUMENT_EVENT_HANDLER

}  // namespace web::html
