// Location and History (wave-0 subset, see location.h). Owner: browser-navigation.
#include "browser/navigation/location.h"

#include "browser/frame.h"
#include "browser/navigation/frame_loader.h"
#include "browser/window.h"
#include "dom/document.h"

namespace web::browser {

namespace {
String ascii(const std::string& s) { return String::fromUtf8(s); }
}  // namespace

url::URL Location::currentURL() const {
  if (window_ && window_->document()) return window_->document()->url();
  return url::URL::parse(std::string_view("about:blank"));
}

String Location::href() const { return ascii(currentURL().serialize()); }
// Chrome serializes the origin of file: URLs as "file://" (ARCHITECTURE.md §12), unlike self.origin.
String Location::origin() const {
  url::URL u = currentURL();
  return ascii(u.isFileURL() ? std::string("file://") : u.origin());
}
String Location::protocol() const { return ascii(currentURL().protocol()); }
String Location::host() const { return ascii(currentURL().serializeHost()); }
String Location::hostname() const { return ascii(currentURL().hostname()); }
String Location::port() const { return ascii(currentURL().portString()); }
String Location::pathname() const { return ascii(currentURL().pathname()); }
String Location::search() const { return ascii(currentURL().search()); }
String Location::hash() const { return ascii(currentURL().hash()); }

void Location::navigateTo(const url::URL& u, bool replace) {
  if (!window_ || !window_->frame()) return;
  NavigationRequest request;
  request.url = u;
  request.replace = replace;
  if (window_->document()) request.referrer = window_->document()->url();
  window_->frame()->loader().navigate(std::move(request));
}

void Location::setHref(const String& value, ExceptionState& es) {
  url::URL base = currentURL();
  url::URL u = url::URL::parse(value.toWellFormed().view(), &base);
  if (!u.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("Failed to set the 'href' property on 'Location': '") +
                                                            value + "' is not a valid URL.");
    return;
  }
  navigateTo(u, false);
}

// HTML §7.2.4.1 component setters: copy the URL, run the basic URL parser with a state override, navigate.
void Location::setComponent(const String& value, void (url::URL::*setter)(StringView), ExceptionState&) {
  url::URL copy = currentURL();
  (copy.*setter)(value.toWellFormed().view());
  if (copy.isValid()) navigateTo(copy, false);
}
void Location::setProtocol(const String& v, ExceptionState& es) { setComponent(v, &url::URL::setProtocol, es); }
void Location::setHost(const String& v, ExceptionState& es) { setComponent(v, &url::URL::setHost, es); }
void Location::setHostname(const String& v, ExceptionState& es) { setComponent(v, &url::URL::setHostname, es); }
void Location::setPort(const String& v, ExceptionState& es) { setComponent(v, &url::URL::setPort, es); }
void Location::setPathname(const String& v, ExceptionState& es) { setComponent(v, &url::URL::setPathname, es); }
void Location::setSearch(const String& v, ExceptionState& es) { setComponent(v, &url::URL::setSearch, es); }
// The hash setter: an unchanged fragment does not navigate (HTML §7.2.4.1 hash setter step 6).
void Location::setHash(const String& v, ExceptionState& es) {
  url::URL copy = currentURL();
  String input = v.startsWith(u"#") ? v.substring(1) : v;
  copy.setHash(input.toWellFormed().view());
  if (copy.fragment() == currentURL().fragment()) return;
  navigateTo(copy, false);
}

void Location::assign(const String& value, ExceptionState& es) { setHref(value, es); }

void Location::replace(const String& value, ExceptionState& es) {
  url::URL base = currentURL();
  url::URL u = url::URL::parse(value.toWellFormed().view(), &base);
  if (!u.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("Failed to execute 'replace' on 'Location': '") + value +
                                                            "' is not a valid URL.");
    return;
  }
  navigateTo(u, true);
}

void Location::reload() {
  if (!window_ || !window_->frame()) return;
  NavigationRequest request;
  request.url = currentURL();
  request.kind = NavigationRequest::Kind::Reload;
  request.replace = true;
  window_->frame()->loader().navigate(std::move(request));
}

std::vector<String> Location::ancestorOrigins() const {
  std::vector<String> out;
  if (!window_ || !window_->frame()) return out;
  for (Frame* f = window_->frame()->parent(); f; f = f->parent())
    if (f->document()) out.push_back(ascii(f->document()->origin()));
  return out;
}

// --- History -------------------------------------------------------------------------------------------------

void History::go(int) {}  // one session history entry until browser-navigation

// HTML §7.4.3.3 "shared history push/replace state steps": the new URL must be same origin and differ from the
// document URL only in path, query and fragment (SecurityError otherwise).
void History::updateState(const js::ScriptValue& data, const std::optional<String>& value, bool push,
                          ExceptionState& es) {
  dom::Document* doc = window_ ? window_->document() : nullptr;
  if (!doc) {
    es.throwSecurityError(String("History is not available for a detached window."));
    return;
  }
  if (value) {
    url::URL u = url::URL::parse(value->toWellFormed().view(), &doc->url());
    if (!u.isValid()) {
      es.throwDOMException(DOMExceptionCode::SyntaxError, String("Failed to execute 'pushState' on 'History': '") +
                                                              *value + "' is not a valid URL.");
      return;
    }
    if (u.scheme() != doc->url().scheme() || u.serializeHost() != doc->url().serializeHost() ||
        u.username() != doc->url().username() || u.password() != doc->url().password()) {
      es.throwSecurityError(String("Failed to execute 'pushState' on 'History': A history state object with URL '") +
                            String::fromUtf8(u.serialize()) + "' cannot be created in a document with origin '" +
                            String::fromUtf8(doc->origin()) + "'.");
      return;
    }
    doc->setURL(u);
  }
  state_ = data;
  if (push) ++length_;
}

void History::pushState(const js::ScriptValue& data, const String&, const std::optional<String>& u, ExceptionState& es) {
  updateState(data, u, true, es);
}
void History::replaceState(const js::ScriptValue& data, const String&, const std::optional<String>& u,
                           ExceptionState& es) {
  updateState(data, u, false, es);
}

}  // namespace web::browser
