// web::Promise: a JS-agnostic promise (ARCHITECTURE.md §6.6) so that dom,
// css, style, html and canvas2d can expose promise-returning APIs without
// linking QuickJS. Frozen after wave 0 (package w0-existing).
//
// Promise is a ScriptWrappable whose wrapper IS the bridged JS promise:
// js::toJS of the same web::Promise returns the same JS promise object, so
// [SameObject] promises keep identity (document.fonts.ready). The binding
// layer installs an Observer (js/promise_bridge.h) that resolves the JS
// promise when this one settles; C++ code chains with then(), whose
// continuations run as microtasks of EventLoop::current().
//
// A promise-returning operation whose ExceptionState is set returns a
// rejected promise and does not throw (WebIDL §3.6.9); use
// Promise::rejected(PromiseRejection::from(es)).
#pragma once

#include <cstdint>
#include <functional>
#include <variant>
#include <vector>

#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/json.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"

namespace web {

// A reference to a wrappable that keeps it alive (keepAlive) and names it for
// conversion (object).
struct WrappableRef {
  RefPtr<RefCountedBase> keepAlive;
  ScriptWrappable* object = nullptr;
  template <class T>
  static WrappableRef of(T* o) {
    return {RefPtr<RefCountedBase>(o), o};
  }
};

struct PromiseNull {};

using PromiseValue = std::variant<std::monostate /* undefined */, PromiseNull, bool, double, String, WrappableRef,
                                  std::vector<WrappableRef>, Bytes, JsonValue, JSValueSlot /* any JS value */>;

struct PromiseRejection {
  ExceptionState::Kind kind = ExceptionState::Kind::None;
  DOMExceptionCode code = DOMExceptionCode::None;
  String message;
  JSValueSlot reason;  // arbitrary JS reason when kind == JSException
  // Captures the exception recorded in `es` (and clears it).
  static PromiseRejection from(ExceptionState& es);
};

class Promise final : public RefCounted<Promise>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();  // the wrapper IS the bridged JS promise

 public:
  enum class State : uint8_t { Pending, Fulfilled, Rejected };
  static RefPtr<Promise> create();
  static RefPtr<Promise> resolved(PromiseValue v);
  static RefPtr<Promise> rejected(PromiseRejection r);
  ~Promise() override;

  State state() const { return state_; }
  bool isPending() const { return state_ == State::Pending; }
  const PromiseValue& value() const { return value_; }
  const PromiseRejection& rejection() const { return rejection_; }

  // No-ops unless Pending.
  void resolve(PromiseValue v);
  void reject(PromiseRejection r);
  void rejectWithDOMException(DOMExceptionCode code, String message = String());

  // The binding layer's JS promise bridge. promiseSettled runs synchronously
  // when the promise settles (immediately if it already has).
  class Observer {
   public:
    virtual ~Observer() = default;
    virtual void promiseSettled(Promise&) = 0;
  };
  void setObserver(Observer* o);
  Observer* observer() const { return observer_; }

  // C++ continuation; runs as a microtask after settlement (FIFO among the
  // promise's continuations). The promise is kept alive until it has run.
  void then(std::function<void(Promise&)> continuation);

  void traceJS(JSTracer&) const override;  // value/reason slots

 private:
  Promise() = default;
  void settle();
  void scheduleContinuations();

  State state_ = State::Pending;
  PromiseValue value_;
  PromiseRejection rejection_;
  Observer* observer_ = nullptr;
  std::vector<std::function<void(Promise&)>> continuations_;
};

}  // namespace web
