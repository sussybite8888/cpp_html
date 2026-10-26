// ExceptionState -> JS throw, exception reporting and the DOMException
// interface implementation (docs/design/js.md §5, WebIDL §2.8-§3.14).
// Internal header (src/js, src/bindings).
//
// ExceptionState::Kind::JSException means the exception is already pending in
// the QuickJS context: bindings return JS_EXCEPTION without creating a new
// one. SecurityError becomes a DOMException of that name.
#pragma once

#include <cstdint>

#include "base/exception_state.h"
#include "base/promise.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"

namespace web::dom {
class ExecutionContext;
}

namespace web::js {

// Turns a recorded exception into a pending JS exception and clears `es`.
// Returns true when an exception is now pending (including JSException).
bool throwIfException(JSContext* ctx, ExceptionState& es);
// Throws and returns JS_EXCEPTION (for `return throwException(ctx, es);`).
JSValue throwException(JSContext* ctx, ExceptionState& es);
// The error value `es` describes (new reference; for JSException the pending
// exception is taken out of `ctx`), clearing `es`. JS_UNDEFINED when `es` is
// clear. Used to reject promises instead of throwing (WebIDL §3.6.9).
JSValue exceptionToValue(JSContext* ctx, ExceptionState& es);
// A DOMException instance (name, message and legacy code per WebIDL §3.14.1).
JSValue createDOMException(JSContext* ctx, DOMExceptionCode code, const String& message = String());
JSValue throwDOMException(JSContext* ctx, DOMExceptionCode code, const String& message = String());
// The simple JS errors of WebIDL §2.8.1 by kind (TypeError, RangeError,
// SyntaxError, ReferenceError, EvalError, URIError).
JSValue createSimpleError(JSContext* ctx, ExceptionState::Kind kind, const String& message);
// The JS rejection reason of a web::Promise rejection (DOMException, simple
// error, or the JS value of a JSException rejection). New reference.
JSValue rejectionToJS(JSContext* ctx, const PromiseRejection& rejection);
// Records the pending JS exception of `ctx` as Kind::JSException in `es`
// (callback invokers, C++ callers that must stop and propagate).
void capturePendingException(JSContext* ctx, ExceptionState& es);

// HTML §8.1.4.6 "report an exception": the message ("Uncaught " +
// ToString(error); "Script error." for muted errors), the source URL and
// position, delivered to the realm's ExecutionContext::reportException
// (for a Document: ScriptHostImpl::reportException fires the ErrorEvent and
// logs to stderr unless it was cancelled); logged to stderr directly when
// the realm is gone.
struct ExceptionDetails {
  String message;
  String sourceURL;
  int line = 0;
  int column = 0;
};
ExceptionDetails exceptionDetails(JSContext* ctx, JSValueConst exception);
void reportException(JSContext* ctx, JSValueConst exception, bool mutedErrors = false);
// Takes the pending exception of `ctx` and reports it.
void reportPendingException(JSContext* ctx, bool mutedErrors = false);
// While reportException() delivers an exception to the realm's
// ExecutionContext: the value for the ErrorEvent's `error` attribute (the
// thrown value; null for muted errors, HTML §8.1.4.6). JS_UNDEFINED
// otherwise. Not a new reference.
JSValueConst reportedExceptionValue();
// Sink for reported exceptions (tests, html_render --script-test); called
// before ExecutionContext::reportException. Null restores stderr logging only.
using ExceptionObserver = void (*)(const ExceptionDetails&, void* data);
void setExceptionObserver(ExceptionObserver observer, void* data);

// The DOMException interface (WebIDL §3.14.1; manifest js_core.json).
class DOMException final : public RefCounted<DOMException>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // new DOMException(message, name)
  static RefPtr<DOMException> create(dom::ExecutionContext& context, const String& message, const String& name,
                                     ExceptionState& es);
  static RefPtr<DOMException> create(DOMExceptionCode code, const String& message = String());
  const String& name() const { return name_; }
  const String& message() const { return message_; }
  uint16_t code() const;  // legacy code, 0 for names without one
  // [Serializable] (WebIDL §3.14.1): name and message (and, as the spec
  // suggests, the stack when one was recorded).
  static const SerializableOps& serializableOps();
  const String& stack() const { return stack_; }
  void setStack(String stack) { stack_ = std::move(stack); }

 private:
  DOMException(String name, String message) : name_(std::move(name)), message_(std::move(message)) {}
  String name_;
  String message_;
  String stack_;
};

}  // namespace web::js
