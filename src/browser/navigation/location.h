// Location (HTML §7.2.4) and History (HTML §7.4.3). Owner after wave 0:
// browser-navigation. Wave 0: Location getters are real over the document URL (origin is "file://" for file:
// documents, as Chrome); setters, assign() and replace() navigate the frame; reload() re-navigates; History has a
// single entry (pushState/replaceState update the URL and the serialized state).
#pragma once

#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "js/value.h"
#include "url/url.h"

namespace web::browser {

class Frame;
class Window;

class Location final : public RefCounted<Location>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Location> create(Window& window) { return adoptRef(new Location(window)); }
  void detach() { window_ = nullptr; }

  String href() const;
  void setHref(const String&, ExceptionState&);
  String origin() const;
  String protocol() const;
  void setProtocol(const String&, ExceptionState&);
  String host() const;
  void setHost(const String&, ExceptionState&);
  String hostname() const;
  void setHostname(const String&, ExceptionState&);
  String port() const;
  void setPort(const String&, ExceptionState&);
  String pathname() const;
  void setPathname(const String&, ExceptionState&);
  String search() const;
  void setSearch(const String&, ExceptionState&);
  String hash() const;
  void setHash(const String&, ExceptionState&);
  void assign(const String& url, ExceptionState&);
  void replace(const String& url, ExceptionState&);
  void reload();
  std::vector<String> ancestorOrigins() const;  // DOMStringList, nearest ancestor first
  String toString() const { return href(); }

 private:
  explicit Location(Window& window) : window_(&window) {}
  url::URL currentURL() const;
  // HTML §7.2.4 "Location-object navigate" (parse against the entry settings object = the document here).
  void navigateTo(const url::URL&, bool replace);
  void setComponent(const String& value, void (url::URL::*setter)(StringView), ExceptionState&);
  Window* window_;
};

enum class ScrollRestoration : uint8_t { Auto, Manual };

class History final : public RefCounted<History>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<History> create(Window& window) { return adoptRef(new History(window)); }
  void detach() { window_ = nullptr; }
  unsigned length() const { return length_; }
  ScrollRestoration scrollRestoration() const { return scrollRestoration_; }
  void setScrollRestoration(ScrollRestoration r) { scrollRestoration_ = r; }
  // `state` is deserialized by the binding from serializedState() (structured clone; js.md §8).
  const js::ScriptValue& state() const { return state_; }
  void go(int delta);
  void back() { go(-1); }
  void forward() { go(1); }
  void pushState(const js::ScriptValue& data, const String& unused, const std::optional<String>& url, ExceptionState&);
  void replaceState(const js::ScriptValue& data, const String& unused, const std::optional<String>& url,
                    ExceptionState&);
  void traceJS(JSTracer& tracer) const override { tracer.trace(state_.slot()); }

 private:
  explicit History(Window& window) : window_(&window) {}
  void updateState(const js::ScriptValue& data, const std::optional<String>& url, bool push, ExceptionState&);
  Window* window_;
  unsigned length_ = 1;
  ScrollRestoration scrollRestoration_ = ScrollRestoration::Auto;
  js::ScriptValue state_ = js::ScriptValue::null();
};

}  // namespace web::browser
