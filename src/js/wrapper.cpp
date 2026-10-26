// Wrappers (docs/design/js.md §4, ARCHITECTURE.md §6.2-§6.5): creation with
// owner sets, [SameObject] slots, unforgeables and the custom-element
// prototype; the exact gc_mark rule; the releasing finalizer; deferred
// re-homing; the active (pending-activity) list. Owner: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/wrapper.h"

#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>

#include "base/log.h"
#include "base/promise.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node.h"
#include "dom/node_traversal.h"
#include "js/custom_element.h"
#include "js/gc.h"
#include "js/runtime.h"
#include "js/state.h"

namespace web::js {

JSValue promiseToJS(Realm& realm, Promise& promise);  // promise_bridge.cpp

namespace {

std::vector<JSContext*>& bindingContexts() {
  static auto* contexts = new std::vector<JSContext*>();
  return *contexts;
}

struct TypeRegistry {
  std::mutex mutex;
  std::unordered_map<std::string, const WrapperTypeInfo*> byName;
};
TypeRegistry& typeRegistry() {
  static auto* registry = new TypeRegistry();
  return *registry;
}

dom::Node* asNode(ScriptWrappable& object, const WrapperTypeInfo* type) {
  return type && type->isNode ? dynamic_cast<dom::Node*>(&object) : nullptr;
}

// ARCHITECTURE.md §6.2 "which realm": nodes live in their document's realm.
Realm& realmForNewWrapper(Realm& requested, ScriptWrappable& object, const WrapperTypeInfo& type) {
  if (dom::Node* node = asNode(object, &type)) {
    Realm* r = Realm::forDocument(node->document());
    if (r && r->isAlive() && &r->runtime() == &requested.runtime()) return *r;
  }
  return requested;
}

// The owner's counted reference to `wrapper` goes into its owned set; the
// owner reference (ownership of `ownerWrapper` taken) into ours.
void attachToOwner(JSRuntime* rt, JSValueConst wrapper, WrapperData* data, JSValue ownerWrapper) {
  WrapperData* owner = wrapperDataOf(ownerWrapper);
  if (!owner || owner == data) {
    JS_FreeValueRT(rt, ownerWrapper);
    return;
  }
  data->ownerWrapper = ownerWrapper;
  data->ownedIndex = static_cast<uint32_t>(owner->ownedWrappers.size());
  owner->ownedWrappers.push_back(JS_DupValueRT(rt, wrapper));
}

// Removes `wrapper` from its owner's owned set (swap-remove, O(1)). The
// owner's former reference to the wrapper and the wrapper's former owner
// reference are returned so the caller frees them once the wrapper is safe.
std::pair<JSValue, JSValue> detachFromOwner(JSValueConst wrapper, WrapperData* data) {
  JSValue oldOwner = data->ownerWrapper;
  data->ownerWrapper = JS_UNDEFINED;
  JSValue removed = JS_UNDEFINED;
  if (WrapperData* owner = wrapperDataOf(oldOwner)) {
    auto& list = owner->ownedWrappers;
    size_t i = data->ownedIndex;
    if (i >= list.size() || JS_VALUE_GET_PTR(list[i]) != JS_VALUE_GET_PTR(wrapper)) {
      for (i = 0; i < list.size() && JS_VALUE_GET_PTR(list[i]) != JS_VALUE_GET_PTR(wrapper); ++i) {
      }
    }
    if (i < list.size()) {
      removed = list[i];
      if (i + 1 != list.size()) {
        list[i] = list.back();
        if (WrapperData* moved = wrapperDataOf(list[i])) moved->ownedIndex = static_cast<uint32_t>(i);
      }
      list.pop_back();
    }
  }
  return {removed, oldOwner};
}

void installUnforgeables(Realm& realm, const WrapperTypeInfo& type, JSValue object) {
  const WrapperTypeInfo* chain[32];
  int n = 0;
  for (const WrapperTypeInfo* t = &type; t && n < 32; t = t->parent) chain[n++] = t;
  while (n-- > 0) {
    if (chain[n]->installUnforgeable) chain[n]->installUnforgeable(realm, object);
  }
}

void addToActiveList(Runtime& runtime, Realm& realm, JSValueConst wrapper, WrapperData* data) {
  Runtime::State& s = runtime.state();
  data->activeIndex = static_cast<uint32_t>(s.active.size());
  // Held from creation until the first poll: an object that becomes active
  // inside the creating task (`x.send(); x.onload = f` in a function whose
  // locals die before the task ends) is never collected in between.
  s.active.push_back({wrapper, &realm, true});
  JS_DupValueRT(s.rt, wrapper);
}

void removeActiveEntry(Runtime::State& s, uint32_t index) {
  if (index >= s.active.size()) return;
  if (index + 1 != s.active.size()) {
    s.active[index] = s.active.back();
    if (WrapperData* moved = wrapperDataOf(s.active[index].wrapper)) moved->activeIndex = index;
  }
  s.active.pop_back();
}

JSValue createWrapperImpl(Realm& realm, ScriptWrappable& object, const WrapperTypeInfo& type, JSValueConst protoOverride) {
  Runtime& runtime = realm.runtime();
  if (!realm.isAlive() || runtime.inGC()) return JS_NULL;  // finalizers never create wrappers
  auto* ref = dynamic_cast<RefCountedBase*>(&object);
  if (!ref) {
    LOG(Error) << "js::toJS: " << type.interfaceName << " is not reference counted";
    return JS_NULL;
  }
  JSContext* ctx = context(realm);
  JSRuntime* rt = JS_GetRuntime(ctx);
  RefPtr<RefCountedBase> keep(ref);  // creating the owner's wrapper may run a GC

  // ARCHITECTURE.md §6.3: the owner's wrapper first.
  JSValue ownerWrapper = JS_UNDEFINED;
  const ScriptWrappable* owner = object.wrapperOwner();
  if (owner && owner != &object) {
    ownerWrapper = toJS(realm, const_cast<ScriptWrappable*>(owner));
    if (JS_IsException(ownerWrapper)) return ownerWrapper;
    if (!JS_IsObject(ownerWrapper)) {
      JS_FreeValue(ctx, ownerWrapper);
      ownerWrapper = JS_UNDEFINED;
    }
    if (void* existing = object.wrapperObject()) {  // created meanwhile (owner chain re-entry)
      JS_FreeValue(ctx, ownerWrapper);
      return JS_DupValue(ctx, JS_MKPTR(JS_TAG_OBJECT, existing));
    }
  }

  JSValue proto;
  if (JS_IsObject(protoOverride)) {
    proto = JS_DupValue(ctx, protoOverride);
  } else {
    JSValueConst custom = JS_UNDEFINED;
    if (dom::Node* node = asNode(object, &type); node && node->isElementNode())
      custom = customElementPrototype(realm, static_cast<dom::Element&>(*node));
    proto = JS_IsObject(custom) ? JS_DupValue(ctx, custom) : prototypeFor(realm, type);
  }
  ClassId id = runtime.classIdFor(type);
  JSValue wrapper = id ? JS_NewObjectProtoClass(ctx, proto, id) : JS_ThrowInternalError(ctx, "no wrapper class");
  JS_FreeValue(ctx, proto);
  if (JS_IsException(wrapper)) {
    JS_FreeValue(ctx, ownerWrapper);
    return wrapper;
  }
  size_t size = sizeof(WrapperData) + type.sameObjectSlotCount * sizeof(JSValue);
  void* memory = js_mallocz_rt(rt, size);
  if (!memory) {
    JS_FreeValue(ctx, wrapper);  // no opaque yet: the finalizer does nothing
    JS_FreeValue(ctx, ownerWrapper);
    return JS_ThrowOutOfMemory(ctx);
  }
  auto* data = new (memory) WrapperData{};
  data->object = &object;
  data->ref = ref;
  data->type = &type;
  data->relevantRealm = &realm;
  data->ownerWrapper = JS_UNDEFINED;
  data->realmSerial = realm.serial();
  data->activeIndex = WrapperData::kNotActive;
  for (uint8_t i = 0; i < type.sameObjectSlotCount; ++i) data->sameObjectSlots[i] = JS_UNDEFINED;
  ref->ref();  // the wrapper's strong reference (released by the finalizer)
  JS_SetOpaque(wrapper, data);
  object.setWrapperObject(JS_VALUE_GET_PTR(wrapper));
  runtime.adjustWrapperCount(1);

  if (JS_IsObject(ownerWrapper)) attachToOwner(rt, wrapper, data, ownerWrapper);
  installUnforgeables(realm, type, wrapper);
  if (type.isActive || object.mayHavePendingActivity()) addToActiveList(runtime, realm, wrapper, data);
  // HTML §2.6.2.1 HTMLAllCollection: [[IsHTMLDDA]] (typeof "undefined", falsy).
  if (type.call && type.isLegacyPlatformObject && std::strcmp(type.interfaceName, "HTMLAllCollection") == 0)
    JS_SetIsHTMLDDA(ctx, wrapper);
  return wrapper;
}

// Re-homes one wrapper (ARCHITECTURE.md §6.3): old edges released, the new
// owner's wrapper created and the wrapper appended to its owned set.
void rehomeOne(Runtime& runtime, ScriptWrappable& object) {
  JSValue wrapper = JS_MKPTR(JS_TAG_OBJECT, object.wrapperObject());
  WrapperData* data = wrapperDataOf(wrapper);
  if (!data) return;
  const ScriptWrappable* desired = object.wrapperOwner();
  if (desired == &object) desired = nullptr;
  WrapperData* current = wrapperDataOf(data->ownerWrapper);
  if ((current ? current->object : nullptr) == desired) return;
  JSRuntime* rt = runtime.rawRuntime();
  JSValue keep = JS_DupValueRT(rt, wrapper);
  auto [removed, oldOwner] = detachFromOwner(wrapper, data);
  if (desired) {
    Realm* realm = liveRealm(data->relevantRealm, data->realmSerial);
    if (!realm) {
      if (dom::Node* node = asNode(object, data->type)) realm = Realm::forDocument(node->document());
    }
    if (realm && realm->isAlive()) {
      JSValue ownerWrapper = toJS(*realm, const_cast<ScriptWrappable*>(desired));
      if (JS_IsObject(ownerWrapper))
        attachToOwner(rt, wrapper, data, ownerWrapper);
      else
        JS_FreeValueRT(rt, ownerWrapper);
    }
  }
  JS_FreeValueRT(rt, removed);
  JS_FreeValueRT(rt, oldOwner);
  JS_FreeValueRT(rt, keep);  // may finalize the wrapper (a safe point)
}

void rehomeSubtree(Runtime& runtime, ScriptWrappable& root) {
  auto* node = dynamic_cast<dom::Node*>(&root);
  if (!node) {
    if (root.hasWrapper()) rehomeOne(runtime, root);
    return;
  }
  // The light subtree: shadow roots stay owned by their host and their
  // contents by the shadow root, so they never move with it.
  RefPtr<dom::Node> keep(node);
  for (dom::Node* n = node; n; n = dom::NodeTraversal::next(*n, node)) {
    if (n->hasWrapper()) {
      RefPtr<dom::Node> keepNode(n);
      rehomeOne(runtime, *n);
    }
  }
}

}  // namespace

JSValue createWrapperObject(Realm& realm, ScriptWrappable& object, const WrapperTypeInfo& type,
                            JSValueConst prototype) {
  return createWrapperImpl(realm, object, type, prototype);
}

// --- type lookups ----------------------------------------------------------------------

const WrapperTypeInfo* wrapperTypeInfoFor(const ScriptWrappable& object) {
  for (const WrapperTypeKey* key = object.wrapperTypeKey(); key; key = key->fallback) {
    if (key->info) return static_cast<const WrapperTypeInfo*>(key->info);
  }
  return nullptr;
}

bool inheritsFrom(const WrapperTypeInfo* type, const WrapperTypeInfo* base) {
  for (; type; type = type->parent) {
    if (type == base) return true;
  }
  return false;
}

WrapperData* wrapperDataOf(JSValueConst value) {
  if (!JS_IsObject(value)) return nullptr;
  JSClassID id = 0;
  void* opaque = JS_GetAnyOpaque(value, &id);
  // Only classes registered by Runtime::classIdFor carry WrapperData (built-in
  // classes, such as the realm's global, carry none; a finalized zombie in a
  // collected cycle has class id 0 and no opaque).
  return opaque && isWrapperClassId(id) ? static_cast<WrapperData*>(opaque) : nullptr;
}

Realm* relevantRealmOf(JSValueConst wrapper) {
  if (WrapperData* data = wrapperDataOf(wrapper)) return liveRealm(data->relevantRealm, data->realmSerial);
  // A global is not a wrapper: its realm comes from the global -> Realm map
  // of the running script's runtime (a global's relevant realm is its own).
  if (!JS_IsObject(wrapper)) return nullptr;
  Runtime* runtime = Runtime::current();
  Realm* realm = runtime && !runtime->isShutdown() ? runtime->realmForGlobal(JS_VALUE_GET_PTR(wrapper)) : nullptr;
  return realm && realm->isAlive() ? realm : nullptr;
}

ScriptWrappable* unwrapChecked(JSContext* ctx, JSValueConst value, const WrapperTypeInfo* expected,
                               const char* interfaceName, ExceptionState& es) {
  WrapperData* data = wrapperDataOf(value);
  if (data && expected && inheritsFrom(data->type, expected)) {
    return expected->toNative ? expected->toNative(data->object) : data->object;
  }
  if (expected && expected->isGlobal && JS_IsObject(value)) {
    Runtime* rt = runtimeFor(ctx);
    Realm* realm = rt ? rt->realmForGlobal(JS_VALUE_GET_PTR(value)) : nullptr;
    if (realm && realm->isAlive() && inheritsFrom(&realm->globalType(), expected)) return &realm->globalObject();
  }
  es.throwTypeError(String::fromUtf8(std::string("parameter is not of type '") +
                                     (expected ? expected->interfaceName : interfaceName) + "'."));
  return nullptr;
}

void registerWrapperTypeInfo(const WrapperTypeInfo& type) {
  if (!type.interfaceName) return;
  TypeRegistry& r = typeRegistry();
  std::lock_guard<std::mutex> lock(r.mutex);
  r.byName.emplace(type.interfaceName, &type);
}

const WrapperTypeInfo* wrapperTypeInfoByName(const char* interfaceName) {
  if (!interfaceName) return nullptr;
  TypeRegistry& r = typeRegistry();
  std::lock_guard<std::mutex> lock(r.mutex);
  auto it = r.byName.find(interfaceName);
  return it == r.byName.end() ? nullptr : it->second;
}

// --- toJS / ensureWrapper --------------------------------------------------------------

namespace {

// ARCHITECTURE.md §6.3: a Window / WorkerGlobalScope is never a wrapper (its
// wrapperObject() stays null); it converts to its realm's plain global
// object, so `event.currentTarget === window` and handler `this` hold.
JSValue globalToJS(Realm& realm, ScriptWrappable& object) {
  if (&realm.globalObject() == &object) return JS_DupValue(context(realm), global(realm));
  for (Realm* other : realm.runtime().realms()) {
    if (&other->globalObject() == &object && other->isAlive()) return JS_DupValue(context(realm), global(*other));
  }
  return JS_NULL;  // the realm is gone: a detached Window has no global any more
}

}  // namespace

JSValue toJS(Realm& realm, ScriptWrappable* object) {
  if (!object) return JS_NULL;
  if (!realm.isAlive()) return JS_NULL;
  JSContext* ctx = context(realm);
  if (&realm.globalObject() == object) return JS_DupValue(ctx, global(realm));
  if (object->wrapperTypeKey() == &Promise::kWrapperTypeKey) return promiseToJS(realm, static_cast<Promise&>(*object));
  if (void* existing = object->wrapperObject()) {
    JSValue wrapper = JS_MKPTR(JS_TAG_OBJECT, existing);
    // One wrapper per object, in one runtime: a wrapper of another runtime
    // (a worker's) is never handed to this one.
    WrapperData* data = wrapperDataOf(wrapper);
    Realm* home = data ? liveRealm(data->relevantRealm, data->realmSerial) : nullptr;
    if (home && &home->runtime() != &realm.runtime()) return JS_NULL;
    return JS_DupValue(ctx, wrapper);
  }
  const WrapperTypeInfo* type = wrapperTypeInfoFor(*object);
  if (!type) return JS_NULL;  // not bound (no generated interface)
  if (type->isGlobal) return globalToJS(realm, *object);
  return createWrapperImpl(realmForNewWrapper(realm, *object, *type), *object, *type, JS_UNDEFINED);
}

JSValue toJSWithPrototype(Realm& realm, ScriptWrappable& object, JSValueConst prototype) {
  if (!realm.isAlive()) return JS_NULL;
  JSContext* ctx = context(realm);
  if (void* existing = object.wrapperObject()) {
    JSValue wrapper = JS_DupValue(ctx, JS_MKPTR(JS_TAG_OBJECT, existing));
    if (JS_IsObject(prototype) && JS_SetPrototype(ctx, wrapper, prototype) < 0) {
      JS_FreeValue(ctx, wrapper);
      return JS_EXCEPTION;
    }
    return wrapper;
  }
  const WrapperTypeInfo* type = wrapperTypeInfoFor(object);
  if (!type) return JS_NULL;
  return createWrapperImpl(realmForNewWrapper(realm, object, *type), object, *type, prototype);
}

void ensureWrapper(ScriptWrappable& object) {
  if (object.hasWrapper()) return;
  const WrapperTypeInfo* type = wrapperTypeInfoFor(object);
  // A global's values are realm roots (it has no wrapper to report them).
  if (!type || type->isGlobal) return;
  // The realm: the owner chain's wrapper realm, the node's document realm,
  // else the current realm.
  Realm* realm = nullptr;
  int depth = 0;
  for (const ScriptWrappable* o = object.wrapperOwner(); o && !realm && depth < 64; o = o->wrapperOwner(), ++depth) {
    if (o->wrapperObject()) realm = relevantRealmOf(JS_MKPTR(JS_TAG_OBJECT, o->wrapperObject()));
  }
  if (!realm) {
    if (dom::Node* node = asNode(object, type)) realm = Realm::forDocument(node->document());
  }
  if (!realm) realm = Realm::current();
  if (!realm) {
    Runtime* rt = Runtime::current();
    if (rt && !rt->realms().empty()) realm = rt->realms().back();
  }
  if (!realm || !realm->isAlive() || realm->runtime().inGC()) return;
  JSValue wrapper = toJS(*realm, &object);
  if (JS_IsObject(wrapper))
    realm->runtime().state().temporaryRoots.push_back(wrapper);
  else
    JS_FreeValue(context(*realm), wrapper);
}

void releaseTemporaryRoots(Runtime& runtime) {
  Runtime::State& s = runtime.state();
  while (!s.temporaryRoots.empty()) {
    std::vector<JSValue> roots;
    roots.swap(s.temporaryRoots);
    for (JSValue v : roots) JS_FreeValueRT(s.rt, v);
  }
}

// --- re-homing (ARCHITECTURE.md §6.3) ---------------------------------------------------

void queueRehoming(ScriptWrappable& subtreeRoot) {
  Runtime* runtime = nullptr;
  if (auto* node = dynamic_cast<dom::Node*>(&subtreeRoot)) {
    if (Realm* realm = Realm::forDocument(node->document())) runtime = &realm->runtime();
  }
  if (!runtime) runtime = Runtime::current();
  if (!runtime || runtime->isShutdown() || runtime->inGC()) return;
  auto* ref = dynamic_cast<RefCountedBase*>(&subtreeRoot);
  if (!ref) return;
  Runtime::State& s = runtime->state();
  if (!s.pendingRehoming.empty() && s.pendingRehoming.back().second == &subtreeRoot) return;
  if (!s.gcThresholdSaved) {
    // No automatic collection while a tree is half-moved (wrapper.h).
    s.savedGCThreshold = JS_GetGCThreshold(s.rt);
    JS_SetGCThreshold(s.rt, static_cast<size_t>(-1));
    s.gcThresholdSaved = true;
  }
  s.pendingRehoming.emplace_back(RefPtr<RefCountedBase>(ref), &subtreeRoot);
}

void applyPendingRehoming(Runtime& runtime) {
  Runtime::State& s = runtime.state();
  if (s.applyingRehoming || s.shutdown || runtime.inGC()) return;
  if (!s.pendingRehoming.empty()) {
    s.applyingRehoming = true;
    while (!s.pendingRehoming.empty()) {
      auto pending = std::move(s.pendingRehoming);
      s.pendingRehoming.clear();
      for (auto& entry : pending) rehomeSubtree(runtime, *entry.second);
    }
    s.applyingRehoming = false;
  }
  if (s.gcThresholdSaved) {
    JS_SetGCThreshold(s.rt, s.savedGCThreshold);
    s.gcThresholdSaved = false;
  }
}

// --- active list (ARCHITECTURE.md §6.5) --------------------------------------------------

void pollActiveList(Runtime& runtime) {
  Runtime::State& s = runtime.state();
  if (s.shutdown || runtime.inGC()) return;
  std::vector<JSValue> release;
  for (ActiveEntry& e : s.active) {
    WrapperData* data = wrapperDataOf(e.wrapper);
    bool active = data && data->object && data->object->hasPendingActivity();
    if (active && !e.held) {
      JS_DupValueRT(s.rt, e.wrapper);
      e.held = true;
    } else if (!active && e.held) {
      e.held = false;
      release.push_back(e.wrapper);
    }
  }
  // Released after the walk: a release may finalize a wrapper, whose
  // finalizer removes its entry from the list.
  for (JSValue v : release) JS_FreeValueRT(s.rt, v);
}

void pollActiveObject(ScriptWrappable& object) {
  if (!object.wrapperObject()) return;
  WrapperData* data = wrapperDataOf(JS_MKPTR(JS_TAG_OBJECT, object.wrapperObject()));
  Realm* realm = data ? liveRealm(data->relevantRealm, data->realmSerial) : nullptr;
  if (!realm || data->activeIndex == WrapperData::kNotActive) return;
  Runtime& runtime = realm->runtime();
  Runtime::State& s = runtime.state();
  if (s.shutdown || runtime.inGC() || data->activeIndex >= s.active.size()) return;
  ActiveEntry& e = s.active[data->activeIndex];
  if (!e.held && object.hasPendingActivity()) {
    JS_DupValueRT(s.rt, e.wrapper);
    e.held = true;
  }
}

void clearActiveList(Runtime& runtime, Realm* realm) {
  Runtime::State& s = runtime.state();
  std::vector<JSValue> release;
  size_t kept = 0;
  for (size_t i = 0; i < s.active.size(); ++i) {
    ActiveEntry e = s.active[i];
    WrapperData* data = wrapperDataOf(e.wrapper);
    if (realm && e.realm != realm) {
      if (data) data->activeIndex = static_cast<uint32_t>(kept);
      s.active[kept++] = e;
      continue;
    }
    if (data) data->activeIndex = WrapperData::kNotActive;
    if (e.held) release.push_back(e.wrapper);
  }
  s.active.resize(kept);
  for (JSValue v : release) JS_FreeValueRT(s.rt, v);
}

// --- class callbacks ---------------------------------------------------------------------

// js.md §4 finalizer, steps 1-5. WrapperData is allocated with js_mallocz_rt
// (size includes type->sameObjectSlotCount trailing JSValues).
void wrapperFinalizer(JSRuntime* rt, JSValueConst value) {
  JSClassID id = 0;
  auto* data = static_cast<WrapperData*>(JS_GetAnyOpaque(value, &id));
  if (!data) return;
  // From here on nothing reaches this WrapperData through the wrapper.
  JS_SetOpaque(value, nullptr);
  Runtime* runtime = Runtime::fromRaw(rt);
  Runtime::State* s = runtime ? &runtime->state() : nullptr;
  if (s) ++s->finalizerDepth;
  if (s && data->activeIndex != WrapperData::kNotActive) removeActiveEntry(*s, data->activeIndex);
  ScriptWrappable* object = data->object;
  // (1) Free and empty every reported slot and WrapperRef: the object may
  // outlive its wrapper (a loader client, a queued task) and is then left
  // with empty callbacks, never dangling ones.
  if (object) {
    ReleasingTracer releasing;
    object->traceJS(releasing);
  }
  // (2) Owned wrappers and [SameObject] slots. Inside a collected cycle they
  // may already be finalized zombies; freeing a count on them is legal.
  for (JSValue owned : data->ownedWrappers) JS_FreeValueRT(rt, owned);
  data->ownedWrappers.clear();
  for (uint8_t i = 0; data->type && i < data->type->sameObjectSlotCount; ++i)
    JS_FreeValueRT(rt, data->sameObjectSlots[i]);
  // (3) The owner edge: only our own count, the owner's data is not touched
  // (it may be finalized first, its opaque then null).
  JS_FreeValueRT(rt, data->ownerWrapper);
  // (4) The weak back pointer.
  if (object && object->wrapperObject() == JS_VALUE_GET_PTR(value)) object->setWrapperObject(nullptr);
  RefCountedBase* ref = data->ref;
  data->~WrapperData();
  js_free_rt(rt, data);
  if (runtime) runtime->adjustWrapperCount(-1);
  // (5) The strong reference, last: it may destroy the object.
  if (ref) ref->deref();
  if (s) --s->finalizerDepth;
}

// js.md §4 / ARCHITECTURE.md §6.3 gc_mark rule (exact): only counted references.
void wrapperGCMark(JSRuntime* rt, JSValueConst value, JS_MarkFunc* markFunc) {
  JSClassID id = 0;
  auto* data = static_cast<WrapperData*>(JS_GetAnyOpaque(value, &id));
  if (!data) return;
  JS_MarkValue(rt, data->ownerWrapper, markFunc);
  for (JSValue owned : data->ownedWrappers) JS_MarkValue(rt, owned, markFunc);
  for (uint8_t i = 0; data->type && i < data->type->sameObjectSlotCount; ++i)
    JS_MarkValue(rt, data->sameObjectSlots[i], markFunc);
  if (data->object) {
    MarkingTracer marking(rt, markFunc);
    data->object->traceJS(marking);
  }
}

// --- binding calls --------------------------------------------------------------------------

BindingCallScope::BindingCallScope(JSContext* ctx) : ctx_(ctx) { bindingContexts().push_back(ctx); }

BindingCallScope::~BindingCallScope() {
  auto& contexts = bindingContexts();
  if (!contexts.empty()) contexts.pop_back();
  // A binding call return is a re-homing safe point (ARCHITECTURE.md §6.3).
  if (Runtime* runtime = runtimeFor(ctx_); runtime && !runtime->isShutdown()) applyPendingRehoming(*runtime);
}

JSContext* BindingCallScope::currentContext() {
  auto& contexts = bindingContexts();
  return contexts.empty() ? nullptr : contexts.back();
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
