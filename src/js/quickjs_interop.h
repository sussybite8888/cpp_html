// QuickJS-typed accessors for the public js types (docs/design/js.md §1-§3).
//
// Internal header: included only by src/js and src/bindings (the quickjs
// include directory exists only there and only with CPP_HTML_ENABLE_JS).
//
// Slot storage: a JSValueSlot holds one counted JSValue in valueStorage() and
// the owning js::Runtime* in runtime(); non-empty slots are linked into that
// Runtime's live list (gc.cpp maintains the links).
#pragma once

#include <cstring>

#include "js/realm.h"
#include "js/runtime.h"
#include "js/value.h"
#include "quickjs.h"

namespace web::js {

static_assert(sizeof(JSValue) <= JSValueSlot::kValueSize, "JSValue must fit in a JSValueSlot");

// --- realms and runtimes -------------------------------------------------------------
JSContext* context(Realm& realm);
JSValueConst global(Realm& realm);
// The interface prototype object of `type` in `realm`, created on first use
// (its parent chain first; generated installPrototype fills it). Returns a
// new reference.
JSValue prototypeFor(Realm& realm, const WrapperTypeInfo& type);
JSRuntime* rawRuntime(Runtime& runtime);
Runtime* runtimeFor(JSContext* ctx);
Realm* realmFor(JSContext* ctx);  // null for the utility context and destroyed realms

// --- slots and values ----------------------------------------------------------------
inline JSValueConst raw(const JSValueSlot& slot) {
  if (slot.isEmpty()) return JS_UNDEFINED;
  JSValue v;
  std::memcpy(&v, slot.valueStorage(), sizeof(JSValue));
  return v;
}
inline JSValueConst raw(const ScriptValue& value) { return raw(value.slot()); }
// Stores `value` (ownership taken) in the empty-or-not `slot`, freeing any old
// value. With a dead or missing runtime the value is freed and the slot stays
// empty.
void adoptIntoSlot(JSValueSlot& slot, JSContext* ctx, JSValue value);
// Same with a dup of `value`.
void setSlot(JSValueSlot& slot, JSContext* ctx, JSValueConst value);
// A new reference to the slot's value (JS_UNDEFINED when empty).
JSValue dupSlot(JSContext* ctx, const JSValueSlot& slot);

ScriptValue adopt(JSContext* ctx, JSValue value);           // takes ownership
ScriptValue copyValue(JSContext* ctx, JSValueConst value);  // dups
// ValueHandle::set(ScriptWrappable& owner, JSContext*, JSValueConst) of js.md
// §3, as a free function (a member taking JSValueConst cannot be declared in
// the QuickJS-free value.h).
void setHandle(ValueHandle& handle, ScriptWrappable& owner, JSContext* ctx, JSValueConst value);

// --- strings -------------------------------------------------------------------------
JSValue newString(JSContext* ctx, const String& s);  // null String -> ""
JSValue newStringUtf8(JSContext* ctx, const std::string& s);
// ToString(value) as UTF-16; nullopt (exception pending) on failure.
std::optional<String> toStringValue(JSContext* ctx, JSValueConst value);
// ToString(value) as UTF-8 for diagnostics; never fails ("<exception>").
std::string toUtf8ForDisplay(JSContext* ctx, JSValueConst value);

// The atom of the well-known symbol Symbol.<name> ("iterator", "toStringTag")
// of the realm of `ctx`; the caller frees it.
JSAtom wellKnownSymbol(JSContext* ctx, const char* name);
// Defines object[@@toStringTag] = tag (WebIDL §3.7.3: not writable, not
// enumerable, configurable).
void defineToStringTag(JSContext* ctx, JSValueConst object, const char* tag);

// --- jobs ----------------------------------------------------------------------------
// Queues `callback` (a function) as a microtask (JS queueMicrotask, HTML
// §8.1.7.2): it runs with `this` undefined; exceptions are reported.
bool enqueueCallbackJob(JSContext* ctx, JSValueConst callback);

}  // namespace web::js
