// ExceptionState -> JS throw, exception reporting, DOMException
// (docs/design/js.md §5, WebIDL §2.8 and §3.14, HTML §8.1.4.6).
// Owner after wave 0: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/exceptions.h"

#include <cstdio>
#include <string>

#include "dom/execution_context.h"
#include "js/state.h"
#include "js/structured_clone.h"
#include "js/wrapper.h"
#include "url/url.h"

namespace web::js {

namespace {

ExceptionObserver g_observer = nullptr;
void* g_observerData = nullptr;
JSValue g_reported = JS_UNDEFINED;  // uncounted, valid inside reportException()

JSValue takeException(JSContext* ctx) { return JS_GetException(ctx); }

void setStringProperty(JSContext* ctx, JSValueConst object, const char* name, const String& value) {
  JS_DefinePropertyValueStr(ctx, object, name, newString(ctx, value), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

// Parses the first "    at <function> (<file>:<line>:<column>)" or
// "    at <file>:<line>:<column>" frame of a QuickJS backtrace.
void parseStackPosition(const std::string& stack, ExceptionDetails& out) {
  size_t at = stack.find("    at ");
  if (at == std::string::npos) return;
  size_t end = stack.find('\n', at);
  std::string frame = stack.substr(at + 7, end == std::string::npos ? std::string::npos : end - at - 7);
  if (!frame.empty() && frame.back() == ')') {
    size_t open = frame.rfind('(');
    if (open != std::string::npos) frame = frame.substr(open + 1, frame.size() - open - 2);
  }
  size_t colSep = frame.rfind(':');
  if (colSep == std::string::npos) return;
  size_t lineSep = frame.rfind(':', colSep - 1);
  if (lineSep == std::string::npos || lineSep == 0) return;
  int line = std::atoi(frame.c_str() + lineSep + 1);
  int column = std::atoi(frame.c_str() + colSep + 1);
  if (line <= 0) return;
  out.sourceURL = String::fromUtf8(frame.substr(0, lineSep));
  out.line = line;
  out.column = column;
}

}  // namespace

// --- throwing --------------------------------------------------------------------------

JSValue createSimpleError(JSContext* ctx, ExceptionState::Kind kind, const String& message) {
  std::string text = message.toUtf8();
  JSValue error = JS_UNDEFINED;
  switch (kind) {
    case ExceptionState::Kind::TypeError: error = JS_NewTypeError(ctx, "%s", text.c_str()); break;
    case ExceptionState::Kind::RangeError: error = JS_NewRangeError(ctx, "%s", text.c_str()); break;
    case ExceptionState::Kind::SyntaxError: error = JS_NewSyntaxError(ctx, "%s", text.c_str()); break;
    case ExceptionState::Kind::ReferenceError: error = JS_NewReferenceError(ctx, "%s", text.c_str()); break;
    case ExceptionState::Kind::EvalError:
    case ExceptionState::Kind::URIError: {
      // No QuickJS helper: construct %EvalError% / %URIError% (captured at
      // realm creation, so a script-replaced global is never used).
      Realm* realm = realmFor(ctx);
      Intrinsic which = kind == ExceptionState::Kind::EvalError ? Intrinsic::EvalError : Intrinsic::URIError;
      JSValueConst ctor = realm && realm->isAlive() ? realm->state().intrinsic(which) : JS_UNDEFINED;
      JSValue msg = newString(ctx, message);
      error = JS_IsConstructor(ctx, ctor) ? JS_CallConstructor(ctx, ctor, 1, &msg) : JS_NewError(ctx);
      JS_FreeValue(ctx, msg);
      break;
    }
    default: error = JS_NewPlainError(ctx, "%s", text.c_str()); break;
  }
  return error;
}

JSValue createDOMException(JSContext* ctx, DOMExceptionCode code, const String& message) {
  String text = message.isNull() ? String(domExceptionDefaultMessage(code)) : message;
  // With the generated DOMException interface (js_core.json) the instance is
  // a wrapper of js::DOMException; before that, an Error carrying the same
  // name / message / code fields.
  if (DOMException::kWrapperTypeKey.info) {
    if (Realm* realm = realmFor(ctx)) {
      JSValue wrapper = toJS(*realm, DOMException::create(code, text).get());
      if (JS_IsObject(wrapper)) return wrapper;
      JS_FreeValue(ctx, wrapper);
    }
  }
  JSValue error = JS_NewError(ctx);
  setStringProperty(ctx, error, "name", String(domExceptionName(code)));
  setStringProperty(ctx, error, "message", text);
  JS_DefinePropertyValueStr(ctx, error, "code", JS_NewInt32(ctx, domExceptionLegacyCode(code)),
                            JS_PROP_CONFIGURABLE);
  return error;
}

JSValue throwDOMException(JSContext* ctx, DOMExceptionCode code, const String& message) {
  return JS_Throw(ctx, createDOMException(ctx, code, message));
}

JSValue exceptionToValue(JSContext* ctx, ExceptionState& es) {
  using Kind = ExceptionState::Kind;
  JSValue value = JS_UNDEFINED;
  switch (es.kind()) {
    case Kind::None: return JS_UNDEFINED;
    case Kind::JSException: value = JS_GetException(ctx); break;
    case Kind::DOMException: value = createDOMException(ctx, es.code(), es.message()); break;
    case Kind::SecurityError: value = createDOMException(ctx, DOMExceptionCode::SecurityError, es.message()); break;
    default: value = createSimpleError(ctx, es.kind(), es.message()); break;
  }
  es.clear();
  return value;
}

bool throwIfException(JSContext* ctx, ExceptionState& es) {
  if (!es.hadException()) return false;
  if (es.isJSException()) {  // already pending in ctx
    es.clear();
    return true;
  }
  JS_Throw(ctx, exceptionToValue(ctx, es));
  return true;
}

JSValue throwException(JSContext* ctx, ExceptionState& es) {
  if (!throwIfException(ctx, es)) return JS_ThrowInternalError(ctx, "throwException without an exception");
  return JS_EXCEPTION;
}

void capturePendingException(JSContext*, ExceptionState& es) { es.rethrowJSException(); }

// --- reporting (HTML §8.1.4.6) ---------------------------------------------------------

ExceptionDetails exceptionDetails(JSContext* ctx, JSValueConst exception) {
  ExceptionDetails details;
  // Chrome's console form: "Uncaught " + ToString(error) ("Uncaught Error: x").
  std::optional<String> text = toStringValue(ctx, exception);
  if (!text) {
    JS_FreeValue(ctx, takeException(ctx));
    text = String("exception");
  }
  details.message = String("Uncaught ") + *text;
  if (JS_IsObject(exception)) {
    JSValue stack = JS_GetPropertyStr(ctx, exception, "stack");
    if (JS_IsString(stack)) parseStackPosition(toUtf8ForDisplay(ctx, stack), details);
    JS_FreeValue(ctx, stack);
    if (JS_IsException(stack)) JS_FreeValue(ctx, takeException(ctx));
  }
  return details;
}

void reportException(JSContext* ctx, JSValueConst exception, bool mutedErrors) {
  ExceptionDetails details = exceptionDetails(ctx, exception);
  if (mutedErrors) {
    // HTML §8.1.4.6 step 3: muted errors expose nothing about the script.
    details.message = String("Script error.");
    details.sourceURL = String("");
    details.line = details.column = 0;
  }
  if (g_observer) g_observer(details, g_observerData);
  Realm* realm = realmFor(ctx);
  if (realm && realm->isAlive()) {
    // Steps 5-7 (the ErrorEvent at the global, then the console when it was
    // not cancelled) belong to the global's ExecutionContext: Document routes
    // them to ScriptHostImpl::reportException, a worker global to itself.
    url::URL url = url::URL::parse(details.sourceURL.view());
    JSValue outer = g_reported;
    g_reported = mutedErrors ? JS_NULL : exception;
    realm->executionContext().reportException(details.message, url, details.line, details.column);
    g_reported = outer;
  } else {
    std::fprintf(stderr, "%s\n", details.message.toUtf8().c_str());
  }
}

void reportPendingException(JSContext* ctx, bool mutedErrors) {
  JSValue exception = takeException(ctx);
  reportException(ctx, exception, mutedErrors);
  JS_FreeValue(ctx, exception);
}

JSValueConst reportedExceptionValue() { return g_reported; }

void setExceptionObserver(ExceptionObserver observer, void* data) {
  g_observer = observer;
  g_observerData = data;
}

// --- DOMException (WebIDL §3.14.1) -----------------------------------------------------

RefPtr<DOMException> DOMException::create(dom::ExecutionContext&, const String& message, const String& name,
                                          ExceptionState&) {
  return adoptRef(new DOMException(name.isNull() ? String("Error") : name, message.isNull() ? String("") : message));
}

RefPtr<DOMException> DOMException::create(DOMExceptionCode code, const String& message) {
  return adoptRef(new DOMException(String(domExceptionName(code)),
                                   message.isNull() ? String(domExceptionDefaultMessage(code)) : message));
}

uint16_t DOMException::code() const {
  // WebIDL §3.14.1: the legacy code of the name in the error names table.
  for (int c = 1; c <= static_cast<int>(DOMExceptionCode::DataCloneError); ++c) {
    auto code = static_cast<DOMExceptionCode>(c);
    if (name_ == String(domExceptionName(code))) return domExceptionLegacyCode(code);
  }
  return 0;
}

namespace {

bool serializeDOMException(ScriptWrappable& object, SerializedWriter& writer, ExceptionState&) {
  auto& e = static_cast<DOMException&>(object);
  writer.writeString(e.name());
  writer.writeString(e.message());
  writer.writeString(e.stack());
  return true;
}

RefPtr<RefCountedBase> deserializeDOMException(Realm& realm, SerializedReader& reader, ExceptionState& es) {
  String name, message, stack;
  if (!reader.readString(name) || !reader.readString(message) || !reader.readString(stack)) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "The serialized DOMException is corrupt.");
    return nullptr;
  }
  RefPtr<DOMException> e = DOMException::create(realm.executionContext(), message, name, es);
  if (e) e->setStack(std::move(stack));
  return e;
}

}  // namespace

const SerializableOps& DOMException::serializableOps() {
  static const SerializableOps ops{serializeDOMException, deserializeDOMException, nullptr, nullptr};
  return ops;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
