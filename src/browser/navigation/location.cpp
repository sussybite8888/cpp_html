// HTML §7.2.4 the Location interface. Owner: browser-navigation.
#include "browser/navigation/location.h"

#include <algorithm>

#include "browser/frame.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigation/navigation_policy.h"
#include "browser/window.h"
#include "dom/document.h"
#include "js/realm.h"

namespace web::browser {

namespace {
String ascii(const std::string& s) { return String::fromUtf8(s); }

// Chrome reports the origin of a file: URL as "file://" in location.origin and location.ancestorOrigins (ARCHITECTURE.md §12).
std::string reportedOrigin(const url::URL& u) { return u.isFileURL() ? std::string("file://") : u.origin(); }

// URL §4.5 scheme: an ASCII letter, then letters, digits, "+", "-" and ".".
bool isValidScheme(StringView value) {
  if (value.empty()) return false;
  auto alpha = [](char16_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  if (!alpha(value[0])) return false;
  for (size_t i = 1; i < value.size(); ++i)
    if (!alpha(value[i]) && !(value[i] >= '0' && value[i] <= '9') && value[i] != '+' && value[i] != '-' && value[i] != '.') return false;
  return true;
}
}  // namespace

Location* location(dom::Document& document) {
  Window* window = defaultView(document);
  return window && window->frame() ? &window->location() : nullptr;
}

bool DOMStringList::contains(const String& string) const { return std::find(strings_.begin(), strings_.end(), string) != strings_.end(); }

void Location::detach() {
  if (window_ && window_->document()) detachedURL_ = window_->document()->url();
  window_ = nullptr;
}

url::URL Location::currentURL() const {
  if (window_ && window_->document()) return window_->document()->url();
  if (detachedURL_.isValid()) return detachedURL_;
  return url::URL::parse(std::string_view("about:blank"));
}

bool Location::accessible(ExceptionState& es) const {
  dom::Document* mine = window_ ? window_->document() : nullptr;
  dom::Document* entry = entryDocument();
  if (!mine || !entry || !entry->host() || sameOriginDomain(*mine, *entry)) return true;
  es.throwSecurityError(String("Blocked a frame with origin \"") + ascii(entry->origin()) + "\" from accessing a cross-origin frame.");
  return false;
}

String Location::origin() const { return ascii(reportedOrigin(currentURL())); }
String Location::href(ExceptionState& es) const { return accessible(es) ? href() : String(); }
String Location::origin(ExceptionState& es) const { return accessible(es) ? origin() : String(); }
String Location::protocol(ExceptionState& es) const { return accessible(es) ? protocol() : String(); }
String Location::host(ExceptionState& es) const { return accessible(es) ? host() : String(); }
String Location::hostname(ExceptionState& es) const { return accessible(es) ? hostname() : String(); }
String Location::port(ExceptionState& es) const { return accessible(es) ? port() : String(); }
String Location::pathname(ExceptionState& es) const { return accessible(es) ? pathname() : String(); }
String Location::search(ExceptionState& es) const { return accessible(es) ? search() : String(); }
String Location::hash(ExceptionState& es) const { return accessible(es) ? hash() : String(); }

// HTML §7.2.4 "Location-object navigate".
void Location::navigateTo(const url::URL& u, bool replace) {
  Frame* frame = window_ ? window_->frame() : nullptr;
  if (!frame) return;
  Frame* source = entryFrame();
  // "If this's relevant Document is not yet completely loaded, and the incumbent global has no transient activation, replace."
  Window* activation = source ? source->windowIfExists() : nullptr;
  if (window_->document() && !window_->document()->loadEventFinished() && !(activation && activation->hasTransientActivation())) replace = true;
  NavigationRequest request;
  request.url = u;
  request.replace = replace;
  if (dom::Document* document = source ? source->document() : window_->document()) request.referrer = document->url();
  frame->loader().navigate(std::move(request));
}

void Location::navigateToString(const String& value, bool replace, ExceptionState& es) {
  Frame* frame = window_ ? window_->frame() : nullptr;
  if (!frame) return;
  // Blink's Location::SetLocation: the permission to navigate comes before the URL is looked at.
  Frame* source = entryFrame();
  if (source) {
    std::string reason = navigationDeniedReason(*source, *frame);
    if (!reason.empty()) {
      if (frame->page().client()) frame->page().client()->consoleMessage(2, ascii("Unsafe attempt to initiate navigation: " + reason));
      es.throwSecurityError(String("The current window does not have permission to navigate the target frame to '") + value + "'.");
      return;
    }
  }
  js::Realm* entry = js::Realm::entry();
  const url::URL& base = entry ? entry->baseURL() : currentURL();
  url::URL u = url::URL::parse(value.toWellFormed().view(), &base);
  if (!u.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("'") + value + "' is not a valid URL.");
    return;
  }
  navigateTo(u, replace);
}

void Location::setHref(const String& value, ExceptionState& es) { navigateToString(value, false, es); }
void Location::assign(const String& value, ExceptionState& es) {
  if (accessible(es)) navigateToString(value, false, es);
}
void Location::replace(const String& value, ExceptionState& es) { navigateToString(value, true, es); }

// HTML §7.2.4 reload(): the same origin-domain check, then "reload".
void Location::reload(ExceptionState& es) {
  if (!accessible(es)) return;
  if (Frame* frame = window_ ? window_->frame() : nullptr) frame->loader().reload();
}

// --- HTML §7.2.4 setters: copy the URL, change one part with the basic URL parser, navigate. ---------------------------------

void Location::setProtocol(const String& value, ExceptionState& es) {
  if (!accessible(es) || !window_) return;
  url::URL copy = currentURL();
  String well = value.toWellFormed();
  StringView view = well.view();
  if (size_t colon = view.find(u':'); colon != StringView::npos) view = view.substr(0, colon);
  if (!isValidScheme(view)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("'") + value + "' is an invalid protocol.");
    return;
  }
  copy.setProtocol(view);
  if (!copy.isValid() || !copy.isHttpFamily()) return;  // "If copyURL's scheme is not an HTTP(S) scheme, terminate these steps."
  navigateTo(copy, false);
}

void Location::throwInvalidHost(const String& value, ExceptionState& es) const {
  url::URL u = currentURL();
  std::string port = u.port() ? ":" + u.portString() : std::string();
  es.throwDOMException(DOMExceptionCode::SyntaxError, String("'") + ascii(u.protocol() + "//") + value + ascii(port + u.pathname() + u.search() + u.hash()) + "' is not a valid URL.");
}

void Location::setHost(const String& value, ExceptionState& es) {
  if (!accessible(es) || !window_) return;
  url::URL copy = currentURL();
  if (copy.hasOpaquePath()) return;
  if (value.isEmpty() && copy.isSpecial()) return throwInvalidHost(value, es);
  std::string before = copy.serialize();
  copy.setHost(value.toWellFormed().view());
  if (copy.isValid() && copy.serialize() != before) navigateTo(copy, false);
}

void Location::setHostname(const String& value, ExceptionState& es) {
  if (!accessible(es) || !window_) return;
  url::URL copy = currentURL();
  if (copy.hasOpaquePath()) return;
  if (value.isEmpty() && copy.isSpecial()) return throwInvalidHost(value, es);
  std::string before = copy.serialize();
  copy.setHostname(value.toWellFormed().view());
  if (copy.isValid() && copy.serialize() != before) navigateTo(copy, false);
}

void Location::setPort(const String& value, ExceptionState& es) {
  if (!accessible(es) || !window_) return;
  url::URL copy = currentURL();
  if (copy.cannotHaveUsernamePasswordPort()) return;
  std::string before = copy.serialize();
  copy.setPort(value.toWellFormed().view());
  if (copy.isValid() && copy.serialize() != before) navigateTo(copy, false);
}

void Location::setPathname(const String& value, ExceptionState& es) {
  if (!accessible(es) || !window_) return;
  url::URL copy = currentURL();
  if (copy.hasOpaquePath()) return;
  copy.setPathname(value.toWellFormed().view());
  if (copy.isValid()) navigateTo(copy, false);
}

// The standard makes "" remove the query; Chrome keeps an empty one ("page?#f"), and the fragment.
void Location::setSearch(const String& value, ExceptionState& es) {
  if (!accessible(es) || !window_) return;
  url::URL copy = currentURL();
  copy.setSearch(value.toWellFormed().view());
  if (value.isEmpty()) {
    url::URL current = currentURL();
    std::string text = copy.serialize(true) + "?" + (current.fragment() ? "#" + *current.fragment() : std::string());
    copy = url::URL::parse(std::string_view(text));
  }
  if (copy.isValid()) navigateTo(copy, false);
}

// HTML §7.2.4 hash setter: a single leading "#" goes, an empty fragment stays non-null, and an unchanged fragment does nothing.
void Location::setHash(const String& value, ExceptionState& es) {
  if (!accessible(es) || !window_) return;
  url::URL current = currentURL();
  String input = value.startsWith(u"#") ? value.substring(1) : value;
  url::URL copy = url::URL::parse(ascii(current.serialize(true) + "#") + input.toWellFormed());
  // Blink compares with EqualIgnoringNullity: clearing a hash that is not there changes nothing, where the standard's null against ""
  // would navigate to "page#" with a new entry, popstate and hashchange.
  if (!copy.isValid() || copy.fragment().value_or("") == current.fragment().value_or("")) return;
  navigateTo(copy, false);
}

// HTML §7.2.4 ancestorOrigins.
DOMStringList* Location::ancestorOrigins(ExceptionState& es) {
  if (!accessible(es)) return nullptr;
  if (!ancestorOrigins_) {
    std::vector<String> origins;
    if (Frame* frame = window_ ? window_->frame() : nullptr)
      for (Frame* f = frame->parent(); f; f = f->parent())
        if (dom::Document* document = f->document()) origins.push_back(ascii(document->url().isFileURL() ? "file://" : document->origin()));
    ancestorOrigins_ = makeRef<DOMStringList>(std::move(origins));
  }
  return ancestorOrigins_.get();
}

}  // namespace web::browser
