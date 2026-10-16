// JS-backed callback functions and callback interfaces (docs/design/js.md §5,
// ARCHITECTURE.md §6.6). Internal header (src/js, src/bindings).
//
// Generated `class JS<CallbackName> final : public <CppCallbackClass>, public
// CallbackBase` objects hold the callable in a slot (reported by their
// owner's traceJS), the callback context realm and an isCallbackInterface
// flag. Invocation pushes the execution-context stack (Realm::Scope),
// converts arguments, calls the function (or the interface's method, e.g.
// handleEvent), and either reports an uncaught exception (reportException:
// event listeners, timers) or leaves it pending with
// ExceptionState::Kind::JSException so C++ callers (TreeWalker filters,
// custom element constructors) stop and propagate it.
#pragma once

#include "base/exception_state.h"
#include "base/script_wrappable.h"
#include "dom/event_target.h"
#include "js/quickjs_interop.h"

namespace web::js {

class CallbackBase {
 public:
  CallbackBase(Realm& realm, JSContext* ctx, JSValueConst callable, bool isCallbackInterface);
  virtual ~CallbackBase();
  CallbackBase(const CallbackBase&) = delete;
  CallbackBase& operator=(const CallbackBase&) = delete;

  Realm* callbackRealm() const;  // null once the realm is gone
  bool isCallbackInterface() const { return isCallbackInterface_; }
  const JSValueSlot& callable() const { return callable_; }
  void traceCallback(JSTracer& tracer) const { tracer.trace(callable_); }
  bool sameCallback(const CallbackBase& other) const;

  // WebIDL §3.11 "call a user object's operation" / §3.12 "invoke a callback
  // function": returns the completion value (new reference) or JS_EXCEPTION.
  // On an exception, Report reports it (es untouched); Rethrow leaves it
  // pending in the callback realm's context and sets es to JSException. A
  // callback interface object without a callable `methodName` throws
  // TypeError. JS_UNDEFINED without calling when the realm is gone.
  enum class OnException : uint8_t { Report, Rethrow };
  JSValue invoke(JSValueConst thisArg, int argc, JSValueConst* argv, const char* methodName, ExceptionState& es,
                 OnException mode = OnException::Report);

 protected:
  Realm* realm_;
  Runtime* runtime_;
  JSValueSlot callable_;
  bool isCallbackInterface_;
};

// dom::EventListener for addEventListener (a function or an object with
// handleEvent).
class JSEventListener : public dom::EventListener, public CallbackBase {
 public:
  static RefPtr<JSEventListener> create(Realm& realm, JSContext* ctx, JSValueConst listener);
  void handleEvent(dom::EventTarget& currentTarget, dom::Event& event) override;
  bool matches(const dom::EventListener& other) const override;
  void traceJS(JSTracer& tracer) const override { traceCallback(tracer); }

 protected:
  JSEventListener(Realm& realm, JSContext* ctx, JSValueConst callable, bool isCallbackInterface)
      : CallbackBase(realm, ctx, callable, isCallbackInterface) {}
};

// Event handler IDL / content attributes (HTML §8.1.8.1): `return false`
// cancels, the onerror 5-argument form, the onbeforeunload return value.
class JSEventHandler final : public JSEventListener {
 public:
  enum class Kind : uint8_t { Normal, OnError, OnBeforeUnload };
  static RefPtr<JSEventHandler> create(Realm& realm, JSContext* ctx, JSValueConst function, Kind kind);
  void handleEvent(dom::EventTarget& currentTarget, dom::Event& event) override;
  bool isAttributeHandler() const override { return true; }
  Kind kind() const { return kind_; }

 private:
  JSEventHandler(Realm& realm, JSContext* ctx, JSValueConst function, Kind kind)
      : JSEventListener(realm, ctx, function, false), kind_(kind) {}
  Kind kind_;
};

}  // namespace web::js
