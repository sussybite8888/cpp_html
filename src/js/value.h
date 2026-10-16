// ScriptValue and ValueHandle (docs/design/js.md §3, ARCHITECTURE.md §6.4).
//
// Public header: no QuickJS types. Both are backed by web::JSValueSlot, whose
// copy/move/destroy go through the ScriptHooks js installs; every non-empty
// slot is linked into its Runtime's live list and emptied by
// Runtime::shutdown(). An empty slot reads as `undefined`. With JS compiled
// out every value is empty (no_js.cpp).
//
// The QuickJS-typed accessors (adopt, raw, setHandle) are in
// js/quickjs_interop.h.
#pragma once

#include <optional>

#include "base/script_wrappable.h"
#include "base/string.h"

namespace web::js {

// Owning, copyable handle on one JS value.
class ScriptValue {
 public:
  ScriptValue() = default;  // undefined
  explicit ScriptValue(JSValueSlot slot) : slot_(std::move(slot)) {}
  static ScriptValue undefined();
  static ScriptValue null();

  bool isEmpty() const { return slot_.isEmpty(); }  // no value (reads as undefined)
  bool isUndefined() const;
  bool isNull() const;
  bool isNullOrUndefined() const { return isUndefined() || isNull(); }
  bool isObject() const;
  bool isFunction() const;
  bool isString() const;
  bool isNumber() const;
  bool isBoolean() const;
  bool isBigInt() const;
  bool isSymbol() const;
  // Primitive accessors (no conversion: nullopt when the type differs).
  std::optional<double> asNumber() const;
  std::optional<bool> asBoolean() const;
  std::optional<String> asString() const;
  // SameValue-style identity for objects, strict equality for primitives.
  bool strictEquals(const ScriptValue& other) const;

  const JSValueSlot& slot() const { return slot_; }
  JSValueSlot& mutableSlot() { return slot_; }  // js module only

 private:
  JSValueSlot slot_;
};

// Member storage for a JS value inside a C++ object. The owner MUST report
// it from its traceJS (ARCHITECTURE.md §6.4); set() ensures the owner has a
// wrapper so the edge is visible from that wrapper's gc_mark.
class ValueHandle {
 public:
  void set(ScriptWrappable& owner, const ScriptValue& value);  // dups; calls ensureWrapper(owner)
  void clear() { slot_.clear(); }
  bool isEmpty() const { return slot_.isEmpty(); }
  ScriptValue get() const { return ScriptValue(slot_); }
  void trace(JSTracer& t) const { t.trace(slot_); }

  const JSValueSlot& slot() const { return slot_; }
  JSValueSlot& mutableSlot() { return slot_; }  // js module only

 private:
  JSValueSlot slot_;
};

}  // namespace web::js
