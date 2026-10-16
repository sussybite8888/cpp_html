// ScriptWrappable: the C++ side of the JavaScript wrapper contract.
//
// Every object that can be exposed to JavaScript (nodes, events, CSSOM
// objects, URL, canvas contexts, ...) derives from ScriptWrappable. The js
// module owns the details (see js/wrapper.h); this header only defines what
// lower layers need so that dom/css/etc. compile without QuickJS.
//
// Lifetime rules (ARCHITECTURE.md, "Object model and GC"):
//  * wrapper -> C++ object: strong (the wrapper's finalizer derefs).
//  * C++ object -> wrapper: weak (`wrapper_` is a raw JSObject pointer that
//    the finalizer clears). Never dereference it outside the js module.
//  * An object's wrapper stays alive while the wrapper of its *wrapper owner*
//    is alive (owner = tree root for nodes, stylesheet for rules, ...); the
//    owner's C++ object keeps counted references to every owned wrapper and
//    reports them in traceJS. Each owned wrapper in turn reports an edge to
//    the owner's wrapper. This lets QuickJS's cycle collector see the whole
//    structure and reclaim DOM <-> closure cycles.
//  * Objects with "pending activity" (an in-flight XHR, a loading image with
//    listeners, a running animation) are rooted by their Window until the
//    activity ends: ScriptWrappable::hasPendingActivity().
//
// traceJS(JSTracer&) must report every JS value the C++ object holds a
// counted reference to (event listener functions, callbacks, expando-like
// state) and nothing else. Omitting one leaks; adding a non-owned one
// corrupts the collector.
#pragma once

#include <cstdint>

namespace web {

class JSTracer {
 public:
  virtual ~JSTracer() = default;
  // Marks a JS value held by the traced object. `handle` is the opaque
  // js::ValueHandle (a stored JSValue); defined by the js module.
  virtual void trace(const void* valueHandle) = 0;
  // Marks another wrappable's wrapper (used for wrapper-owner edges).
  virtual void traceWrapper(const class ScriptWrappable& other) = 0;
};

class ScriptWrappable {
 public:
  ScriptWrappable() = default;
  ScriptWrappable(const ScriptWrappable&) = delete;
  ScriptWrappable& operator=(const ScriptWrappable&) = delete;
  virtual ~ScriptWrappable() = default;

  // Opaque JSObject* of the current wrapper, or null. Only js/ touches it.
  void* wrapperObject() const { return wrapper_; }
  void setWrapperObject(void* w) { wrapper_ = w; }
  bool hasWrapper() const { return wrapper_ != nullptr; }

  // Reports owned JS references; see the header comment. Subclasses that
  // override must call the base implementation.
  virtual void traceJS(JSTracer& tracer) const {}

  // The object whose wrapper's liveness implies this object's wrapper
  // liveness (e.g. the tree root for a Node). nullptr means "self-owned".
  virtual const ScriptWrappable* wrapperOwner() const { return nullptr; }

  // True while the object must stay observable to JS even if unreachable
  // (pending network activity, scheduled callbacks).
  virtual bool hasPendingActivity() const { return false; }

 private:
  void* wrapper_ = nullptr;
};

}  // namespace web
