// ScriptValue / ValueHandle and the slot and string accessors of
// quickjs_interop.h (docs/design/js.md §3). Owner after wave 0: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/value.h"

#include "js/exceptions.h"
#include "js/gc.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"

namespace web::js {

namespace {

Runtime* runtimeOf(const JSValueSlot& slot) {
  auto* rt = static_cast<Runtime*>(slot.runtime());
  return rt && !rt->isShutdown() ? rt : nullptr;
}

JSContext* utilityFor(const JSValueSlot& slot) {
  Runtime* rt = runtimeOf(slot);
  return rt ? rt->utilityContext() : nullptr;
}

}  // namespace

// --- ScriptValue ---------------------------------------------------------------------

ScriptValue ScriptValue::undefined() { return ScriptValue(); }

ScriptValue ScriptValue::null() {
  ScriptValue v;
  Runtime* rt = Runtime::current();
  if (rt && !rt->isShutdown()) writeSlot(v.slot_, *rt, JS_NULL);
  return v;
}

bool ScriptValue::isUndefined() const { return JS_IsUndefined(raw(slot_)); }
bool ScriptValue::isNull() const { return JS_IsNull(raw(slot_)); }
bool ScriptValue::isObject() const { return JS_IsObject(raw(slot_)); }
bool ScriptValue::isString() const { return JS_IsString(raw(slot_)); }
bool ScriptValue::isNumber() const { return JS_IsNumber(raw(slot_)); }
bool ScriptValue::isBoolean() const { return JS_IsBool(raw(slot_)); }
bool ScriptValue::isBigInt() const { return JS_IsBigInt(raw(slot_)); }
bool ScriptValue::isSymbol() const { return JS_IsSymbol(raw(slot_)); }

bool ScriptValue::isFunction() const {
  JSContext* ctx = utilityFor(slot_);
  return ctx && JS_IsFunction(ctx, raw(slot_));
}

std::optional<double> ScriptValue::asNumber() const {
  JSValueConst v = raw(slot_);
  JSContext* ctx = utilityFor(slot_);
  double d = 0;
  if (!ctx || !JS_IsNumber(v) || JS_ToFloat64(ctx, &d, v) < 0) return std::nullopt;
  return d;
}

std::optional<bool> ScriptValue::asBoolean() const {
  JSValueConst v = raw(slot_);
  if (!JS_IsBool(v)) return std::nullopt;
  return JS_VALUE_GET_BOOL(v) != 0;
}

std::optional<String> ScriptValue::asString() const {
  JSContext* ctx = utilityFor(slot_);
  if (!ctx || !JS_IsString(raw(slot_))) return std::nullopt;
  return toStringValue(ctx, raw(slot_));
}

bool ScriptValue::strictEquals(const ScriptValue& other) const {
  JSContext* ctx = utilityFor(slot_);
  if (!ctx) ctx = utilityFor(other.slot_);
  if (!ctx) return isEmpty() && other.isEmpty();
  return JS_IsStrictEqual(ctx, raw(slot_), raw(other.slot_));
}

// --- ValueHandle ---------------------------------------------------------------------

void ValueHandle::set(ScriptWrappable& owner, const ScriptValue& value) {
  slot_ = value.slot();  // dups through the hooks
  ensureWrapper(owner);  // ARCHITECTURE.md §6.4 invariant
}

// --- quickjs_interop.h: slots ----------------------------------------------------------

void adoptIntoSlot(JSValueSlot& slot, JSContext* ctx, JSValue value) {
  slot.clear();
  Runtime* rt = runtimeFor(ctx);
  if (!rt || rt->isShutdown()) {
    if (ctx) JS_FreeValue(ctx, value);
    return;
  }
  writeSlot(slot, *rt, value);
}

void setSlot(JSValueSlot& slot, JSContext* ctx, JSValueConst value) {
  adoptIntoSlot(slot, ctx, JS_DupValue(ctx, value));
}

JSValue dupSlot(JSContext* ctx, const JSValueSlot& slot) {
  return slot.isEmpty() ? JS_UNDEFINED : JS_DupValue(ctx, raw(slot));
}

ScriptValue adopt(JSContext* ctx, JSValue value) {
  ScriptValue v;
  adoptIntoSlot(v.mutableSlot(), ctx, value);
  return v;
}

ScriptValue copyValue(JSContext* ctx, JSValueConst value) { return adopt(ctx, JS_DupValue(ctx, value)); }

void setHandle(ValueHandle& handle, ScriptWrappable& owner, JSContext* ctx, JSValueConst value) {
  setSlot(handle.mutableSlot(), ctx, value);
  ensureWrapper(owner);
}

// --- quickjs_interop.h: strings --------------------------------------------------------

JSValue newString(JSContext* ctx, const String& s) {
  static const uint16_t kEmpty[1] = {0};
  const auto* data = s.isNull() ? kEmpty : reinterpret_cast<const uint16_t*>(s.data());
  return JS_NewStringUTF16(ctx, data, s.length());
}

JSValue newStringUtf8(JSContext* ctx, const std::string& s) { return JS_NewStringLen(ctx, s.data(), s.size()); }

std::optional<String> toStringValue(JSContext* ctx, JSValueConst value) {
  size_t length = 0;
  const uint16_t* chars = JS_ToCStringLenUTF16(ctx, &length, value);
  if (!chars) return std::nullopt;
  String result(StringView(reinterpret_cast<const char16_t*>(chars), length));
  JS_FreeCStringUTF16(ctx, chars);
  return result;
}

std::string toUtf8ForDisplay(JSContext* ctx, JSValueConst value) {
  size_t length = 0;
  const char* chars = JS_ToCStringLen(ctx, &length, value);
  if (!chars) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return "<exception>";
  }
  std::string result(chars, length);
  JS_FreeCString(ctx, chars);
  return result;
}

// --- quickjs_interop.h: jobs -----------------------------------------------------------

namespace {

// HTML §8.1.7.2 queueMicrotask: "invoke callback with « » and "report"".
JSValue callbackJob(JSContext* ctx, int argc, JSValueConst* argv) {
  Realm* realm = realmFor(ctx);
  if (!realm || !realm->isAlive() || argc < 1) return JS_UNDEFINED;
  Realm::Scope scope(*realm);
  JSValue result = JS_Call(ctx, argv[0], JS_UNDEFINED, 0, nullptr);
  if (JS_IsException(result))
    reportPendingException(ctx);
  else
    JS_FreeValue(ctx, result);
  return JS_UNDEFINED;
}

}  // namespace

bool enqueueCallbackJob(JSContext* ctx, JSValueConst callback) {
  return JS_EnqueueJob(ctx, callbackJob, 1, &callback) == 0;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
