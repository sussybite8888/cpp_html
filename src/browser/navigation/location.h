// Location (HTML §7.2.4) and the DOMStringList of its ancestorOrigins. Cross-origin script never holds this object: it gets
// js::CrossOriginLocation (js/cross_origin.h). Each member still makes the spec's same origin-domain check, which is what stops
// a Location obtained before its document changed hands. Owner: browser-navigation.
#pragma once

#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "url/url.h"

namespace web::dom {
class Document;
}

namespace web::browser {

class Frame;
class Window;

// HTML §2.7.7 DOMStringList.
class DOMStringList final : public RefCounted<DOMStringList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit DOMStringList(std::vector<String> strings) : strings_(std::move(strings)) {}
  unsigned length() const { return static_cast<unsigned>(strings_.size()); }
  String item(unsigned index) const { return index < strings_.size() ? strings_[index] : String(); }
  bool contains(const String& string) const;

 private:
  std::vector<String> strings_;
};

class Location final : public RefCounted<Location>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Location> create(Window& window) { return adoptRef(new Location(window)); }
  void detach();

  // Native callers read the URL without the check script goes through.
  String href() const { return String::fromUtf8(currentURL().serialize()); }
  String origin() const;
  String protocol() const { return String::fromUtf8(currentURL().protocol()); }
  String host() const { return String::fromUtf8(currentURL().serializeHost()); }
  String hostname() const { return String::fromUtf8(currentURL().hostname()); }
  String port() const { return String::fromUtf8(currentURL().portString()); }
  String pathname() const { return String::fromUtf8(currentURL().pathname()); }
  String search() const { return String::fromUtf8(currentURL().search()); }
  String hash() const { return String::fromUtf8(currentURL().hash()); }

  String href(ExceptionState&) const;
  void setHref(const String&, ExceptionState&);
  String origin(ExceptionState&) const;
  String protocol(ExceptionState&) const;
  void setProtocol(const String&, ExceptionState&);
  String host(ExceptionState&) const;
  void setHost(const String&, ExceptionState&);
  String hostname(ExceptionState&) const;
  void setHostname(const String&, ExceptionState&);
  String port(ExceptionState&) const;
  void setPort(const String&, ExceptionState&);
  String pathname(ExceptionState&) const;
  void setPathname(const String&, ExceptionState&);
  String search(ExceptionState&) const;
  void setSearch(const String&, ExceptionState&);
  String hash(ExceptionState&) const;
  void setHash(const String&, ExceptionState&);
  void assign(const String& url, ExceptionState&);
  void replace(const String& url, ExceptionState&);
  void reload(ExceptionState&);
  DOMStringList* ancestorOrigins(ExceptionState&);  // [SameObject]: nearest ancestor first

 private:
  explicit Location(Window& window) : window_(&window) {}
  url::URL currentURL() const;
  bool accessible(ExceptionState&) const;  // §7.2.4: same origin-domain with the entry settings object
  // Parses `value` against the entry settings object's API base URL and runs the Location-object navigate steps.
  void navigateToString(const String& value, bool replace, ExceptionState&);
  void navigateTo(const url::URL&, bool replace);
  // A host setter's value that leaves no host: Chrome's SetLocation refuses that URL where the standard ignores the setter.
  void throwInvalidHost(const String& value, ExceptionState&) const;
  Window* window_;
  url::URL detachedURL_;  // the document's URL when the window went away: a stale Location keeps reporting it (Chrome)
  RefPtr<DOMStringList> ancestorOrigins_;
};

// HTML §3.1.3 document.location: the Location of the document's Window, null for a document not in a frame.
Location* location(dom::Document&);

}  // namespace web::browser

// window.cpp reaches History through this header.
#include "browser/navigation/history.h"
