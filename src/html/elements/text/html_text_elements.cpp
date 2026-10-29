#include "html/elements/text/html_text_elements.h"

#include "base/string_utils.h"
#include "dom/collections.h"
#include "dom/node_traversal.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/sections/core_support.h"

namespace web::html {

HTMLAnchorElement::~HTMLAnchorElement() = default;

void HTMLAnchorElement::setText(const String& value) {
  IgnoredExceptionState es;
  setTextContent(value, es);
}

dom::DOMTokenList* HTMLAnchorElement::relList() {
  if (!relList_) relList_ = makeRef<dom::DOMTokenList>(*this, CORE_ATTR("rel"), [](const String& t) {
    for (const char* k : {"noreferrer", "noopener", "opener"})
      if (t.equalsIgnoringASCIICase(String(k).view())) return true;
    return false;
  });
  return relList_.get();
}

String HTMLAnchorElement::referrerPolicy() const {
  return core::enumerated(*this, CORE_ATTR("referrerpolicy"),
                          {"no-referrer", "no-referrer-when-downgrade", "same-origin", "origin", "strict-origin",
                           "origin-when-cross-origin", "strict-origin-when-cross-origin", "unsafe-url"},
                          nullptr, nullptr);
}
void HTMLAnchorElement::setReferrerPolicy(const String& value) { setAttribute(CORE_ATTR("referrerpolicy"), AtomicString(value)); }

// --- URL decomposition (HTML §4.6.5) ----------------------------------------------------------------------------------------

url::URL HTMLAnchorElement::parsedHref() const {
  const AtomicString& v = getAttribute(CORE_ATTR("href"));
  if (v.isNull()) return url::URL();
  return embedded::parseAttributeURL(document(), v.string());
}

void HTMLAnchorElement::setURLComponent(void (url::URL::*setter)(StringView), const String& value) {
  // "Reinitialize url" then run the URL API setter, then "update href" with the serialization.
  url::URL u = parsedHref();
  if (!u.isValid()) return;
  (u.*setter)(value.view());
  setAttribute(CORE_ATTR("href"), AtomicString(u.toString()));
}

String HTMLAnchorElement::href() const {
  const AtomicString& v = getAttribute(CORE_ATTR("href"));
  if (v.isNull()) return String::emptyString();
  url::URL u = parsedHref();
  return u.isValid() ? u.toString() : v.string();
}
void HTMLAnchorElement::setHref(const String& value) { setAttribute(CORE_ATTR("href"), AtomicString(value)); }

String HTMLAnchorElement::origin() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.origin()) : String::emptyString();
}
String HTMLAnchorElement::protocol() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.protocol()) : String(":");
}
void HTMLAnchorElement::setProtocol(const String& value) { setURLComponent(&url::URL::setProtocol, value); }
String HTMLAnchorElement::username() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.username()) : String::emptyString();
}
void HTMLAnchorElement::setUsername(const String& value) {
  url::URL u = parsedHref();
  if (!u.isValid() || u.cannotHaveUsernamePasswordPort()) return;
  setURLComponent(&url::URL::setUsername, value);
}
String HTMLAnchorElement::password() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.password()) : String::emptyString();
}
void HTMLAnchorElement::setPassword(const String& value) {
  url::URL u = parsedHref();
  if (!u.isValid() || u.cannotHaveUsernamePasswordPort()) return;
  setURLComponent(&url::URL::setPassword, value);
}
String HTMLAnchorElement::host() const {
  url::URL u = parsedHref();
  return u.isValid() && u.host() ? String::fromUtf8(u.serializeHost()) : String::emptyString();
}
void HTMLAnchorElement::setHost(const String& value) { setURLComponent(&url::URL::setHost, value); }
String HTMLAnchorElement::hostname() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.hostname()) : String::emptyString();
}
void HTMLAnchorElement::setHostname(const String& value) { setURLComponent(&url::URL::setHostname, value); }
String HTMLAnchorElement::port() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.portString()) : String::emptyString();
}
void HTMLAnchorElement::setPort(const String& value) {
  url::URL u = parsedHref();
  if (!u.isValid() || u.cannotHaveUsernamePasswordPort()) return;
  setURLComponent(&url::URL::setPort, value);
}
String HTMLAnchorElement::pathname() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.pathname()) : String::emptyString();
}
void HTMLAnchorElement::setPathname(const String& value) { setURLComponent(&url::URL::setPathname, value); }
String HTMLAnchorElement::search() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.search()) : String::emptyString();
}
void HTMLAnchorElement::setSearch(const String& value) { setURLComponent(&url::URL::setSearch, value); }
String HTMLAnchorElement::hash() const {
  url::URL u = parsedHref();
  return u.isValid() ? String::fromUtf8(u.hash()) : String::emptyString();
}
void HTMLAnchorElement::setHash(const String& value) { setURLComponent(&url::URL::setHash, value); }

int HTMLAnchorElement::tabIndex() const {
  const AtomicString& v = getAttribute(CORE_ATTR("tabindex"));
  std::optional<int> n = v.isNull() ? std::nullopt : parseHTMLInteger(v.view());
  return n ? *n : 0;
}

// --- activation ------------------------------------------------------------------------------------------------------------

String hyperlinkTarget(const dom::Element& element) {
  const AtomicString& target = element.getAttribute(CORE_ATTR("target"));
  if (!target.isNull()) return target.string();
  for (const dom::Element* e = dom::ElementTraversal::firstWithin(element.document()); e; e = dom::ElementTraversal::next(*e)) {
    if (!e->isHTMLElement() || e->localName() != "base") continue;
    const AtomicString& t = e->getAttribute(CORE_ATTR("target"));
    if (!t.isNull()) return t.string();
  }
  return String();
}

// HTML §4.6.? "follow the hyperlink". A `download` attribute makes the activation a download, which this engine does not
// perform (it has no download manager): the activation does nothing then, as a headless Chrome with downloads denied.
void HTMLAnchorElement::activationBehavior(dom::Event&) {
  url::URL u = parsedHref();
  if (!u.isValid() || !document().host() || hasAttribute(CORE_ATTR("download"))) return;
  document().host()->navigate(u, hyperlinkTarget(*this), false);
}

void HTMLAnchorElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (mod.name.namespaceURI().isNull() && mod.name.localName() == "href") {
    // :link / :any-link and the body link colour depend on href.
    if (document().renderingHost()) document().renderingHost()->pseudoStateChanged(*this, dom::PseudoState::Link);
    setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  }
}

void HTMLAnchorElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  // HTML §15.3.? "body link, vlink, alink": the body's `link` colours unvisited links. (There is no visited history,
  // and alink applies while active, which hints cannot express.)
  if (!isLink()) return;
  if (dom::Element* body = document().body()) core::addColorHint(out, "color", body->getAttribute(CORE_ATTR("link")));
}

// --- br, ins/del -------------------------------------------------------------------------------------------------------------

bool HTMLBRElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  return (name.namespaceURI().isNull() && name.localName() == "clear") || HTMLElement::isPresentationAttribute(name);
}
void HTMLBRElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  const AtomicString& clear = getAttribute(CORE_ATTR("clear"));
  if (clear.isNull() || clear.isEmpty()) return;
  out.add("clear", clear.equalsIgnoringASCIICase(u"all") ? String("both") : clear.string());
}

String HTMLModElement::cite() const { return core::reflectedURL(*this, CORE_ATTR("cite")); }
void HTMLModElement::setCite(const String& value) { setAttribute(CORE_ATTR("cite"), AtomicString(value)); }

}  // namespace web::html
