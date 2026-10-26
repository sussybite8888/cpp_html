// Shared pieces of the Event subclasses (dom-event-interfaces).
//
// IDL dictionary rules (docs/design/js.md section 6): every `Init` struct below mirrors one IDL dictionary, inherits the
// parent dictionary's struct, applies the IDL default through its member initializer, and uses std::optional only
// where the IDL member has no default and the interface derives behaviour from its absence (PointerEvent tilt and
// altitude/azimuth). Required members (FormDataEvent.formData, PromiseRejectionEvent.promise) are checked by the
// generated conversion before `create` is reached; the constructors accept whatever they are given and never crash.
#pragma once

#include "base/promise.h"
#include "base/script_wrappable.h"
#include "dom/event.h"

namespace web::dom {

// A strong reference to a ScriptWrappable owned by another module (DataTransfer, FormData, Animation, TextTrack,
// ViewTransition, Storage ...) that also keeps its wrapper alive (traceJS reports it). Built from a WrappableRef,
// the init type for such members.
class ForeignRef final : public WrapperRefBase {
 public:
  ForeignRef() = default;
  explicit ForeignRef(const WrappableRef& r) { set(r); }
  ForeignRef(const ForeignRef& o) : WrapperRefBase() { set(o.keep_, o.object_); }
  ForeignRef& operator=(const ForeignRef& o) {
    if (this != &o) set(o.keep_, o.object_);
    return *this;
  }
  void set(const WrappableRef& r) { set(r.keepAlive, r.object); }
  ScriptWrappable* get() const { return object_; }
  explicit operator bool() const { return object_ != nullptr; }

 private:
  void set(RefPtr<RefCountedBase> keep, ScriptWrappable* object) {
    RefPtr<RefCountedBase> old = std::move(keep_);  // released after the new wrapper reference is taken
    keep_ = std::move(keep);
    object_ = object;
    retarget(object);
  }
  RefPtr<RefCountedBase> keep_;
  ScriptWrappable* object_ = nullptr;
};

// `Class::create(type)` and `Class::create(type, init)`: the IDL constructor of a class with a nested Init struct
// (a defaulted `const Init&` parameter cannot name the struct inside its own enclosing class).
#define DOM_EVENT_CREATE(Class)                                                          \
  static RefPtr<Class> create(const AtomicString& type) { return makeRef<Class>(type, Class::Init{}); } \
  static RefPtr<Class> create(const AtomicString& type, const Init& init) { return makeRef<Class>(type, init); }

}  // namespace web::dom
