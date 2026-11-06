// History (HTML §7.2.5): the script interface of the session history. Every member first requires a fully active document. The
// entries are FrameLoader's (navigation/session_history.h); `state` is the current entry's classic history state, deserialized
// once per entry into this window's realm. Owner: browser-navigation.
#pragma once

#include <optional>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "browser/navigation/session_history.h"
#include "js/value.h"

namespace web::browser {

class Frame;
class Window;

class History final : public RefCounted<History>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<History> create(Window& window) { return adoptRef(new History(window)); }
  void detach() { window_ = nullptr; }
  unsigned length(ExceptionState&) const;
  ScrollRestoration scrollRestoration(ExceptionState&) const;
  void setScrollRestoration(ScrollRestoration, ExceptionState&);
  js::ScriptValue state(ExceptionState&);
  void go(int delta, ExceptionState&);
  void back(ExceptionState&);
  void forward(ExceptionState&);
  void pushState(const js::ScriptValue& data, const String& unused, const std::optional<String>& url, ExceptionState&);
  void replaceState(const js::ScriptValue& data, const String& unused, const std::optional<String>& url, ExceptionState&);
  void traceJS(JSTracer& tracer) const override { state_.trace(tracer); }

 private:
  explicit History(Window& window) : window_(&window) {}
  Frame* fullyActiveFrame(ExceptionState&) const;
  void updateState(const js::ScriptValue& data, const std::optional<String>& url, bool push, const char* method, ExceptionState&);
  Window* window_;
  js::ValueHandle state_;                             // the deserialized state of ...
  const js::SerializedScriptValue* stateOf_ = nullptr;  // ... this serialization (kept alive by stateHolder_)
  RefPtr<js::SerializedScriptValue> stateHolder_;
  bool stateRead_ = false;
};

}  // namespace web::browser
