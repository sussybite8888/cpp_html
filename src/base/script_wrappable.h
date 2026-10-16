// ScriptWrappable: the C++ side of the JavaScript wrapper contract
// (ARCHITECTURE.md §6.2-§6.5). Frozen after wave 0 (package w0-existing);
// js-runtime-gc implements the hooks declared here.
//
// Every object that can be exposed to JavaScript (nodes, events, CSSOM
// objects, URL, canvas contexts, promises, ...) derives from RefCounted<T>
// (through RefCountedBase) and ScriptWrappable, and puts
// DEFINE_WRAPPERTYPEINFO(); in its class body. wrapperTypeKey() is pure
// virtual, so a concrete web-exposed class that no base gives a key does not
// compile. The js module owns everything else (js/wrapper.h); lower layers
// never include QuickJS.
//
// Lifetime rules:
//  * wrapper -> C++ object: strong (the wrapper's finalizer derefs).
//  * C++ object -> wrapper: weak (wrapperObject() is a raw JSObject* that the
//    finalizer clears). Never dereference it outside the js module.
//  * An object's wrapper stays alive while the wrapper of its wrapper owner
//    (wrapperOwner(): tree root for nodes, sheet for rules, ...) is alive; the
//    owned sets live in the owner's js::WrapperData (§6.3).
//  * JS values held by C++ objects are stored only in JSValueSlot; another
//    wrappable's wrapper is kept alive only through WrapperRef<T> (§6.4).
//    traceJS(JSTracer&) reports every slot and WrapperRef the object holds and
//    nothing else (there is deliberately no traceWrapper: marking a wrapper
//    the object holds no count on corrupts QuickJS's trial-deletion GC).
//  * Classes whose objects stay observable while unreachable (an in-flight
//    XHR with listeners, a loading image) override mayHavePendingActivity()
//    to return true and implement hasPendingActivity() (§6.5).
//  * Destructor rule: no destructor may call into js; every hook is a no-op
//    while scriptHooks().inGC() is true.
//
// With JavaScript compiled out (or before js installs its hooks) every
// JSValueSlot stays empty, WrapperRef is a plain RefPtr and the hooks do
// nothing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

#include "base/ref_counted.h"

namespace web {

class JSValueSlot;
class ScriptWrappable;
class WrapperRefBase;

// --- wrapper type keys (§6.2) --------------------------------------------------------

// One per C++ class with DEFINE_WRAPPERTYPEINFO(). The generated bindings
// registry fills `info` with the class's js::WrapperTypeInfo in
// bindings::initialize(); with JS off it stays null and nothing reads it.
// `fallback` is set by DEFINE_WRAPPERTYPEINFO_AS(Base) for C++ classes that
// implement no IDL interface of their own.
struct WrapperTypeKey {
  const char* cppName;
  mutable const void* info = nullptr;
  const WrapperTypeKey* fallback = nullptr;
};

namespace internal {
// Extracts "ns::Class" from the __PRETTY_FUNCTION__ of the static member
// function the macro defines. The returned string is interned for the life of
// the process.
const char* wrapperTypeNameFromSignature(const char* prettyFunction);
}  // namespace internal

// Usage, first thing in the class body (it leaves the access level private):
//   class Text : public CharacterData {
//     DEFINE_WRAPPERTYPEINFO();
//    public:
//     ...
#define DEFINE_WRAPPERTYPEINFO_IMPL_(FALLBACK)                                                                \
 public:                                                                                                      \
  static const char* wrapperTypeCppName_() {                                                                  \
    return ::web::internal::wrapperTypeNameFromSignature(__PRETTY_FUNCTION__);                                \
  }                                                                                                           \
  static inline const ::web::WrapperTypeKey kWrapperTypeKey{wrapperTypeCppName_(), nullptr, FALLBACK};       \
  const ::web::WrapperTypeKey* wrapperTypeKey() const override { return &kWrapperTypeKey; }                   \
                                                                                                              \
 private:                                                                                                     \
  static_assert(true, "")

#define DEFINE_WRAPPERTYPEINFO() DEFINE_WRAPPERTYPEINFO_IMPL_(nullptr)
#define DEFINE_WRAPPERTYPEINFO_AS(Base) DEFINE_WRAPPERTYPEINFO_IMPL_(&Base::kWrapperTypeKey)

// --- JS values held by C++ (§6.4) ---------------------------------------------------

// Opaque storage for one counted JSValue plus its runtime. Copy dups, destroy
// frees, both through scriptHooks(); js links every non-empty slot into its
// Runtime's intrusive live list (the `link` fields) for teardown. Empty and
// inert without JS. js::ValueHandle / js::ScriptValue are the js-side views.
class JSValueSlot {
 public:
  JSValueSlot() = default;
  JSValueSlot(const JSValueSlot& other);
  JSValueSlot(JSValueSlot&& other) noexcept;
  JSValueSlot& operator=(const JSValueSlot& other);
  JSValueSlot& operator=(JSValueSlot&& other) noexcept;
  ~JSValueSlot();

  bool isEmpty() const { return runtime_ == nullptr; }
  explicit operator bool() const { return !isEmpty(); }
  // Frees the held value (through the hooks) and leaves the slot empty.
  void clear();
  // Reports this slot to `tracer` (owners call it from traceJS).
  void trace(class JSTracer& tracer) const;

  // --- js module only ---------------------------------------------------------
  static constexpr size_t kValueSize = 16;
  void* valueStorage() { return storage_; }
  const void* valueStorage() const { return storage_; }
  void* runtime() const { return runtime_; }
  // Marks the slot as holding a value of `runtime` (js has written storage).
  void setRuntime(void* runtime) { runtime_ = runtime; }
  // Intrusive live-list links, maintained by js.
  JSValueSlot* linkPrev = nullptr;
  JSValueSlot* linkNext = nullptr;

 private:
  alignas(8) unsigned char storage_[kValueSize] = {};
  void* runtime_ = nullptr;
};

// The non-template half of WrapperRef<T>: the target and an opaque counted
// reference to the target's wrapper, set through the hooks.
class WrapperRefBase {
 public:
  ScriptWrappable* targetWrappable() const { return target_; }
  // --- js module only ---------------------------------------------------------
  void* heldWrapper() const { return heldWrapper_; }
  void setHeldWrapper(void* wrapper) { heldWrapper_ = wrapper; }
  void* runtime() const { return runtime_; }
  void setRuntime(void* runtime) { runtime_ = runtime; }

 protected:
  WrapperRefBase() = default;
  ~WrapperRefBase();
  WrapperRefBase(const WrapperRefBase&) = delete;
  WrapperRefBase& operator=(const WrapperRefBase&) = delete;
  // Releases the held wrapper (if any), then dups the new target's wrapper.
  void retarget(ScriptWrappable* target);

 private:
  ScriptWrappable* target_ = nullptr;
  void* heldWrapper_ = nullptr;
  void* runtime_ = nullptr;
};

// A strong C++ reference to T that also keeps T's wrapper alive while the
// holder's wrapper is alive (it is reported by the holder's traceJS). Without
// JS it behaves exactly as RefPtr<T>.
template <typename T>
class WrapperRef final : public WrapperRefBase {
 public:
  WrapperRef() = default;
  WrapperRef(std::nullptr_t) {}
  WrapperRef(T* p) { reset(p); }
  WrapperRef(RefPtr<T> p) { reset(std::move(p)); }
  WrapperRef(const WrapperRef& o) : WrapperRefBase() { reset(o.ptr_); }
  WrapperRef& operator=(const WrapperRef& o) {
    if (this != &o) reset(o.ptr_);
    return *this;
  }
  WrapperRef& operator=(T* p) {
    reset(p);
    return *this;
  }
  WrapperRef& operator=(RefPtr<T> p) {
    reset(std::move(p));
    return *this;
  }
  WrapperRef& operator=(std::nullptr_t) {
    reset(nullptr);
    return *this;
  }
  ~WrapperRef() { retarget(nullptr); }

  void reset(RefPtr<T> p) {
    RefPtr<T> keep = std::move(p);
    retarget(keep.get());
    ptr_ = std::move(keep);
  }
  T* get() const { return ptr_.get(); }
  T* operator->() const { return ptr_.get(); }
  T& operator*() const { return *ptr_; }
  explicit operator bool() const { return static_cast<bool>(ptr_); }
  bool operator!() const { return !ptr_; }
  const RefPtr<T>& refPtr() const { return ptr_; }

 private:
  RefPtr<T> ptr_;
};

// Reports the JS references an object holds (§6.3 gc_mark rule). js provides
// a marking tracer and a releasing tracer (which frees and empties each
// reported slot; implementations may const_cast).
class JSTracer {
 public:
  virtual ~JSTracer() = default;
  virtual void trace(const JSValueSlot& slot) = 0;
  virtual void trace(const WrapperRefBase& ref) = 0;
};

inline void JSValueSlot::trace(JSTracer& tracer) const { tracer.trace(*this); }

class ScriptWrappable {
 public:
  ScriptWrappable() = default;
  ScriptWrappable(const ScriptWrappable&) = delete;
  ScriptWrappable& operator=(const ScriptWrappable&) = delete;
  virtual ~ScriptWrappable() = default;

  // The class's key (DEFINE_WRAPPERTYPEINFO); js::toJS dispatches on it.
  virtual const WrapperTypeKey* wrapperTypeKey() const = 0;

  // Opaque JSObject* of the current wrapper, or null. Only js/ touches it.
  void* wrapperObject() const { return wrapper_; }
  // Setting a non-null wrapper also raises the process-wide
  // anyWrappersExist() flag.
  void setWrapperObject(void* w);
  bool hasWrapper() const { return wrapper_ != nullptr; }

  // Reports every JSValueSlot and WrapperRef the object holds; overrides call
  // the base implementation.
  virtual void traceJS(JSTracer& tracer) const {}

  // The object whose wrapper's liveness implies this object's wrapper
  // liveness (e.g. the tree root for a Node). nullptr means self-owned.
  virtual const ScriptWrappable* wrapperOwner() const { return nullptr; }

  // Class-level flag (§6.5): true for classes that implement
  // hasPendingActivity(); js registers their wrappers in the realm's active
  // list and polls hasPendingActivity() after every task and before GC.
  virtual bool mayHavePendingActivity() const { return false; }
  // True while the object must stay observable to JS even if unreachable.
  virtual bool hasPendingActivity() const { return false; }

 private:
  void* wrapper_ = nullptr;
};

// --- hooks installed by js (§6.3-§6.5) --------------------------------------------------

// Every method has a no-op default (the JS-off behaviour). js-runtime-gc
// installs a subclass. Hooks run on the main thread only.
class ScriptHooks {
 public:
  virtual ~ScriptHooks() = default;
  // A subtree moved between roots (insert, remove, adopt, attachShadow, a
  // host's root change). js only queues the subtree root; the re-homing is
  // applied at the next safe point.
  virtual void wrapperOwnerChanged(ScriptWrappable& subtreeRoot) {}
  // `to` is empty; dup `from`'s value into it (and link it).
  virtual void copySlot(JSValueSlot& to, const JSValueSlot& from) {}
  // `to` is empty; transfer `from`'s value (and link) into it, leaving `from`
  // empty. The default moves the raw storage, which is correct for empty
  // slots (the only kind that exists without JS).
  virtual void moveSlot(JSValueSlot& to, JSValueSlot& from);
  // Free the value (and unlink); the caller then marks the slot empty.
  virtual void freeSlot(JSValueSlot& slot) {}
  // `ref` has just been retargeted: dup its target's wrapper into
  // ref.setHeldWrapper() if the target has one.
  virtual void dupWrapperRef(WrapperRefBase& ref) {}
  // Free ref.heldWrapper(); the caller then clears it.
  virtual void freeWrapperRef(WrapperRefBase& ref) {}
  // "Re-poll hasPendingActivity() now" hint.
  virtual void pendingActivityChanged(ScriptWrappable& object) {}
  // True inside JS_RunGC; slot and WrapperRef operations are no-ops then.
  virtual bool inGC() const { return false; }
};

// Installs `hooks` (not owned); null restores the no-op defaults.
void setScriptHooks(ScriptHooks* hooks);
ScriptHooks& scriptHooks();

// True once any ScriptWrappable has had a wrapper set in this process. Makes
// notifyWrapperOwnerChanged free when JS never touched the DOM.
bool anyWrappersExist();
// Called by dom when a subtree changes root (§6.3).
void notifyWrapperOwnerChanged(ScriptWrappable& subtreeRoot);
// "Re-poll pending activity now" hint (§6.5).
void notifyPendingActivity(ScriptWrappable& object);

}  // namespace web
