// Cross-origin WindowProxy / Location objects (docs/design/js.md §4, HTML
// §7.2.3 "Cross-origin objects"). Owner: js-runtime-gc; browser-navigation
// decides when they are handed out.
//
// QuickJS has no WindowProxy, so a cross-origin view of another realm's
// Window (or Location) is a separate exotic object: every internal method
// follows the cross-origin branch of HTML §7.2.3.3-§7.2.3.7 and §7.10.5
// (CrossOriginGetOwnPropertyHelper, CrossOriginGet, CrossOriginSet,
// CrossOriginOwnPropertyKeys, CrossOriginPropertyFallback); everything else
// throws a SecurityError. The [[CrossOriginPropertyDescriptorMap]] lives in
// the object (one per accessing realm, cached on the target realm), so
// `w.postMessage === w.postMessage`. Values that leave the target (window,
// self, frames, top, parent, opener, location) are filtered again, so a
// cross-origin global or Location never escapes unwrapped, and a destroyed
// realm's global or Location never escapes at all (null).
// Once the target realm is destroyed (a navigated or removed frame), every
// property throws a SecurityError except `closed`, which is true, and the
// CrossOriginPropertyFallback names: nothing runs in, or comes out of, the
// discarded realm (Chrome parity for a detached cross-origin window).
// Deliberate deviation: [[GetPrototypeOf]] is null by construction, but
// QuickJS has no exotic [[SetPrototypeOf]] / [[PreventExtensions]] /
// [[IsExtensible]] hooks, so Object.setPrototypeOf(w, {}) and
// Object.preventExtensions(w) succeed (on the accessing realm's object only;
// nothing reaches the target) where HTML §7.2.3 and Chrome throw a TypeError.
#if CPP_HTML_ENABLE_JS

#include "js/cross_origin.h"

#include <cstring>
#include <string>
#include <unordered_map>

#include "js/exceptions.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/state.h"
#include "js/window_properties.h"
#include "js/wrapper.h"

namespace web::js {

namespace {

char kWindowProxyClassKey;
char kLocationClassKey;

struct CrossOriginProperty {
  const char* name;
  bool needsGet;
  bool needsSet;
  bool isMethod;
};

// HTML §7.2.3.1 CrossOriginProperties(O).
constexpr CrossOriginProperty kWindowProperties[] = {
    {"window", true, false, false},  {"self", true, false, false},   {"location", true, true, false},
    {"close", false, false, true},   {"closed", true, false, false}, {"focus", false, false, true},
    {"blur", false, false, true},    {"frames", true, false, false}, {"length", true, false, false},
    {"top", true, false, false},     {"opener", true, false, false}, {"parent", true, false, false},
    {"postMessage", false, false, true}};
constexpr CrossOriginProperty kLocationProperties[] = {{"href", false, true, false}, {"replace", false, false, true}};

struct CachedDescriptor {
  JSValue value = JS_UNDEFINED, getter = JS_UNDEFINED, setter = JS_UNDEFINED;
  bool isMethod = false;
};

// The magic of a descriptor-map function (crossOriginFunction).
enum : int { kMethod = 0, kGetter = 1, kSetter = 2, kDataGetter = 3, kKindMask = 3, kClosedGetter = 4 };

struct CrossOriginData {
  bool isWindow;
  Realm* accessing;
  uint64_t accessingSerial;
  Realm* target;
  uint64_t targetSerial;
  JSValue targetObject;  // counted: the target global or Location wrapper
  std::unordered_map<JSAtom, CachedDescriptor> descriptors;  // atoms dup'ed, values counted
};

CrossOriginData* dataOf(JSValueConst obj) {
  JSClassID id = 0;
  return JS_IsObject(obj) ? static_cast<CrossOriginData*>(JS_GetAnyOpaque(obj, &id)) : nullptr;
}

void finalize(JSRuntime* rt, JSValueConst value) {
  CrossOriginData* data = dataOf(value);
  if (!data) return;
  for (auto& [atom, d] : data->descriptors) {
    JS_FreeValueRT(rt, d.value);
    JS_FreeValueRT(rt, d.getter);
    JS_FreeValueRT(rt, d.setter);
    JS_FreeAtomRT(rt, atom);
  }
  JS_FreeValueRT(rt, data->targetObject);
  delete data;
}

void mark(JSRuntime* rt, JSValueConst value, JS_MarkFunc* markFunc) {
  CrossOriginData* data = dataOf(value);
  if (!data) return;
  JS_MarkValue(rt, data->targetObject, markFunc);
  for (auto& [atom, d] : data->descriptors) {
    JS_MarkValue(rt, d.value, markFunc);
    JS_MarkValue(rt, d.getter, markFunc);
    JS_MarkValue(rt, d.setter, markFunc);
  }
}

JSValue throwSecurityError(JSContext* ctx, JSAtom prop, const char* verb) {
  const char* name = JS_AtomToCString(ctx, prop);
  std::string message = std::string("Blocked a frame from ") + verb + " a cross-origin frame (property '" +
                        (name ? name : "?") + "').";
  if (name) JS_FreeCString(ctx, name);
  return throwDOMException(ctx, DOMExceptionCode::SecurityError, String::fromUtf8(message));
}

bool sameOrigin(Realm& a, Realm& b) { return &a == &b || (a.origin() == b.origin() && a.origin() != "null"); }

JSValue blocked(JSContext* ctx) {
  return throwDOMException(ctx, DOMExceptionCode::SecurityError,
                           String("Blocked a frame from accessing a cross-origin frame."));
}

// The target realm, or null once it is destroyed.
Realm* liveTarget(const CrossOriginData& data) { return liveRealm(data.target, data.targetSerial); }

// The cross-origin filter for values coming out of the target: a global or
// a Location of a realm the accessing realm may not see becomes its
// cross-origin object; one of a destroyed realm becomes null. Takes
// ownership of `value`.
JSValue expose(JSContext* ctx, Realm& accessing, JSValue value) {
  if (!JS_IsObject(value)) return value;
  Runtime* runtime = runtimeFor(ctx);
  Realm* owner = runtime ? runtime->realmForGlobal(JS_VALUE_GET_PTR(value)) : nullptr;
  if (owner && owner->isAlive()) {
    if (sameOrigin(accessing, *owner)) return value;
    JS_FreeValue(ctx, value);
    return CrossOriginWindowProxy::create(accessing, *owner);
  }
  if (isRealmGlobalObject(ctx, value)) {
    JS_FreeValue(ctx, value);
    return JS_NULL;
  }
  if (WrapperData* data = wrapperDataOf(value)) {
    if (data->type && std::strcmp(data->type->interfaceName, "Location") == 0) {
      Realm* realm = liveRealm(data->relevantRealm, data->realmSerial);
      if (realm && sameOrigin(accessing, *realm)) return value;
      ScriptWrappable* location = data->object;
      JS_FreeValue(ctx, value);
      return realm ? CrossOriginLocation::create(accessing, *location) : JS_NULL;
    }
  }
  return value;
}

// The built-in functions of the descriptor map (HTML §7.2.3.3 step 1.2):
// data[0] = the cross-origin object, data[1] = the original function,
// magic kMethod / kGetter / kSetter / kDataGetter (the getter of a plain
// data property: a value standing in for an attribute), plus kClosedGetter
// for `closed`. They run "the same steps as the IDL member on object O":
// `this` is always the target, and only while the target realm is alive.
JSValue crossOriginFunction(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int magic, JSValueConst* data) {
  CrossOriginData* object = dataOf(data[0]);
  if (!object || !liveTarget(*object)) {
    // The target realm is gone: `closed` is true, everything else blocked.
    return magic & kClosedGetter ? JS_TRUE : blocked(ctx);
  }
  JSValueConst target = object->targetObject;
  JSValueConst original = data[1];
  magic &= kKindMask;
  if (magic == kDataGetter) {
    Realm* accessing = realmFor(ctx);
    JSValue value = JS_DupValue(ctx, original);
    return accessing ? expose(ctx, *accessing, value) : value;
  }
  if (!JS_IsFunction(ctx, original)) return blocked(ctx);
  JSValue result = JS_Call(ctx, original, target, magic == kSetter ? (argc > 0 ? 1 : 0) : argc, argv);
  if (JS_IsException(result)) return result;
  if (magic == kSetter) {  // a setter's result is ignored
    JS_FreeValue(ctx, result);
    return JS_UNDEFINED;
  }
  Realm* accessing = realmFor(ctx);
  return accessing ? expose(ctx, *accessing, result) : result;
}

const CrossOriginProperty* findProperty(JSContext* ctx, bool isWindow, JSAtom prop) {
  const AtomEntry atom = atomEntry(ctx, prop);
  if (!atom.isString) return nullptr;
  std::string name = atom.name.string().toUtf8();
  const CrossOriginProperty* begin = isWindow ? kWindowProperties : kLocationProperties;
  size_t n = isWindow ? std::size(kWindowProperties) : std::size(kLocationProperties);
  for (size_t i = 0; i < n; ++i) {
    if (name == begin[i].name) return &begin[i];
  }
  return nullptr;
}

bool isFallbackProperty(JSContext* ctx, JSAtom prop) {
  const AtomEntry atom = atomEntry(ctx, prop);
  if (atom.isString) return atom.name == "then";
  for (const char* symbol : {"toStringTag", "hasInstance", "isConcatSpreadable"}) {
    JSAtom s = wellKnownSymbol(ctx, symbol);
    bool match = s == prop;
    JS_FreeAtom(ctx, s);
    if (match) return true;
  }
  return false;
}

// CrossOriginGetOwnPropertyHelper (HTML §7.2.3.3): the cached descriptor
// of an allowed property of `obj`. 1 found (desc filled), 0 not allowed
// (only `closed` is allowed once the target realm is gone), -1 error.
int helper(JSContext* ctx, JSValueConst obj, CrossOriginData& data, JSAtom prop, JSPropertyDescriptor* desc) {
  const CrossOriginProperty* e = findProperty(ctx, data.isWindow, prop);
  if (!e) return 0;
  const bool closed = data.isWindow && std::strcmp(e->name, "closed") == 0;
  const bool alive = liveTarget(data) != nullptr;
  if (!alive && !closed) return 0;
  auto it = data.descriptors.find(prop);
  if (it == data.descriptors.end()) {
    // originalDesc = OrdinaryGetOwnProperty(O, P) on the real object (never
    // read once the target realm is gone).
    JSPropertyDescriptor original;
    int found = alive ? JS_GetOwnProperty(ctx, &original, data.targetObject, prop) : 0;
    if (found < 0) return -1;
    JSValue value = found ? original.value : JS_UNDEFINED;
    JSValue getter = found ? original.getter : JS_UNDEFINED;
    JSValue setter = found ? original.setter : JS_UNDEFINED;
    // A data property standing in for an attribute (an expando or a value
    // the embedder defined directly): its getter returns the value.
    bool dataAttribute = found && !(original.flags & JS_PROP_GETSET) && !e->isMethod;
    CachedDescriptor d;
    d.isMethod = e->isMethod;
    // The functions reference `obj` (a cycle through the descriptor map
    // that the GC collects: both sides are marked).
    auto make = [&](JSValueConst fn, int magic) {
      JSValueConst fnData[2] = {obj, fn};
      return JS_NewCFunctionData(ctx, crossOriginFunction, magic == kSetter ? 1 : 0, magic, 2, fnData);
    };
    if (e->isMethod) {
      d.value = make(value, kMethod);
    } else {
      if (e->needsGet)
        d.getter = make(dataAttribute ? value : getter,
                        (dataAttribute ? kDataGetter : kGetter) | (closed ? kClosedGetter : 0));
      if (e->needsSet && !dataAttribute) d.setter = make(setter, kSetter);
    }
    JS_FreeValue(ctx, value);
    JS_FreeValue(ctx, getter);
    JS_FreeValue(ctx, setter);
    it = data.descriptors.emplace(JS_DupAtom(ctx, prop), d).first;
  }
  if (desc) {
    const CachedDescriptor& d = it->second;
    if (d.isMethod) {
      desc->flags = JS_PROP_CONFIGURABLE;
      desc->value = JS_DupValue(ctx, d.value);
      desc->getter = desc->setter = JS_UNDEFINED;
    } else {
      desc->flags = JS_PROP_CONFIGURABLE | JS_PROP_GETSET;
      desc->value = JS_UNDEFINED;
      desc->getter = JS_DupValue(ctx, d.getter);
      desc->setter = JS_DupValue(ctx, d.setter);
    }
  }
  return 1;
}

// [[GetOwnProperty]] (HTML §7.2.3.3 / WindowProxy §7.4.3 and Location §7.10.5.5).
int getOwnProperty(JSContext* ctx, JSPropertyDescriptor* desc, JSValueConst obj, JSAtom prop) {
  CrossOriginData* data = dataOf(obj);
  if (!data) return 0;
  Realm* target = liveTarget(*data);
  const AtomEntry atom = atomEntry(ctx, prop);
  const WindowNamedFrames* frames = windowNamedFrames();
  if (data->isWindow && atom.isArrayIndex) {
    // WindowProxy [[GetOwnProperty]] step 2: the index-th child navigable.
    JSValue value = JS_UNDEFINED;
    Realm* accessing = realmFor(ctx);
    if (target && accessing && frames && frames->count && frames->at && atom.index < frames->count(*target))
      value = frames->at(*target, *accessing, atom.index);
    if (JS_IsException(value)) return -1;
    if (JS_IsUndefined(value)) {
      throwSecurityError(ctx, prop, "accessing");
      return -1;
    }
    if (desc) {
      desc->flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE;
      desc->value = value;
      desc->getter = desc->setter = JS_UNDEFINED;
    } else {
      JS_FreeValue(ctx, value);
    }
    return 1;
  }
  int found = helper(ctx, obj, *data, prop, desc);
  if (found != 0) return found;
  if (data->isWindow && target && atom.isString && frames && frames->byName) {
    // A child navigable's target name.
    Realm* accessing = realmFor(ctx);
    JSValue value = accessing ? frames->byName(*target, *accessing, atom.name) : JS_UNDEFINED;
    if (JS_IsException(value)) return -1;
    if (!JS_IsUndefined(value)) {
      if (desc) {
        desc->flags = JS_PROP_CONFIGURABLE;
        desc->value = value;
        desc->getter = desc->setter = JS_UNDEFINED;
      } else {
        JS_FreeValue(ctx, value);
      }
      return 1;
    }
  }
  // CrossOriginPropertyFallback (HTML §7.2.3.2).
  if (isFallbackProperty(ctx, prop)) {
    if (desc) {
      desc->flags = JS_PROP_CONFIGURABLE;
      desc->value = desc->getter = desc->setter = JS_UNDEFINED;
    }
    return 1;
  }
  throwSecurityError(ctx, prop, "accessing");
  return -1;
}

// CrossOriginGet (HTML §7.2.3.6).
JSValue getProperty(JSContext* ctx, JSValueConst obj, JSAtom prop, JSValueConst receiver) {
  JSPropertyDescriptor desc;
  int found = getOwnProperty(ctx, &desc, obj, prop);
  if (found < 0) return JS_EXCEPTION;
  if (!(desc.flags & JS_PROP_GETSET)) return desc.value;
  JS_FreeValue(ctx, desc.setter);
  if (JS_IsUndefined(desc.getter)) return throwSecurityError(ctx, prop, "reading");
  JSValue result = JS_Call(ctx, desc.getter, receiver, 0, nullptr);
  JS_FreeValue(ctx, desc.getter);
  return result;
}

// CrossOriginSet (HTML §7.2.3.7).
int setProperty(JSContext* ctx, JSValueConst obj, JSAtom prop, JSValueConst value, JSValueConst receiver, int) {
  JSPropertyDescriptor desc;
  int found = getOwnProperty(ctx, &desc, obj, prop);
  if (found < 0) return -1;
  if (desc.flags & JS_PROP_GETSET) {
    JS_FreeValue(ctx, desc.getter);
    if (!JS_IsUndefined(desc.setter)) {
      JSValue r = JS_Call(ctx, desc.setter, receiver, 1, &value);
      JS_FreeValue(ctx, desc.setter);
      if (JS_IsException(r)) return -1;
      JS_FreeValue(ctx, r);
      return 1;
    }
    JS_FreeValue(ctx, desc.setter);
  } else {
    JS_FreeValue(ctx, desc.value);
  }
  throwSecurityError(ctx, prop, "writing");
  return -1;
}

int defineOwnProperty(JSContext* ctx, JSValueConst, JSAtom prop, JSValueConst, JSValueConst, JSValueConst, int) {
  throwSecurityError(ctx, prop, "defining a property on");
  return -1;
}

int deleteProperty(JSContext* ctx, JSValueConst, JSAtom prop) {
  throwSecurityError(ctx, prop, "deleting a property of");
  return -1;
}

// CrossOriginOwnPropertyKeys (HTML §7.2.3.5): the child indices (Window),
// the allowed names, then "then", @@toStringTag, @@hasInstance,
// @@isConcatSpreadable.
int ownPropertyNames(JSContext* ctx, JSPropertyEnum** tab, uint32_t* len, JSValueConst obj) {
  CrossOriginData* data = dataOf(obj);
  std::vector<JSAtom> atoms;
  if (data) {
    Realm* target = liveTarget(*data);
    const WindowNamedFrames* frames = windowNamedFrames();
    if (data->isWindow && target && frames && frames->count) {
      size_t n = frames->count(*target);
      for (size_t i = 0; i < n; ++i) atoms.push_back(JS_NewAtomUInt32(ctx, static_cast<uint32_t>(i)));
    }
    const CrossOriginProperty* props = data->isWindow ? kWindowProperties : kLocationProperties;
    size_t n = data->isWindow ? std::size(kWindowProperties) : std::size(kLocationProperties);
    for (size_t i = 0; i < n; ++i) atoms.push_back(JS_NewAtom(ctx, props[i].name));
  }
  atoms.push_back(JS_NewAtom(ctx, "then"));
  for (const char* symbol : {"toStringTag", "hasInstance", "isConcatSpreadable"})
    atoms.push_back(wellKnownSymbol(ctx, symbol));
  auto* out = static_cast<JSPropertyEnum*>(js_malloc(ctx, sizeof(JSPropertyEnum) * atoms.size()));
  if (!out) {
    for (JSAtom a : atoms) JS_FreeAtom(ctx, a);
    return -1;
  }
  for (size_t i = 0; i < atoms.size(); ++i) out[i] = {false, atoms[i]};
  *tab = out;
  *len = static_cast<uint32_t>(atoms.size());
  return 0;
}

const JSClassExoticMethods kExotic = {getOwnProperty, ownPropertyNames, deleteProperty, defineOwnProperty,
                                      nullptr,        getProperty,      setProperty};

JSClassID classFor(JSContext* ctx, bool isWindow) {
  JSClassDef def{};
  def.class_name = isWindow ? "Window" : "Location";
  def.finalizer = finalize;
  def.gc_mark = mark;
  def.exotic = const_cast<JSClassExoticMethods*>(&kExotic);
  return internalClassId(JS_GetRuntime(ctx), isWindow ? &kWindowProxyClassKey : &kLocationClassKey, def);
}

JSValue newCrossOriginObject(Realm& accessing, Realm& target, JSValueConst targetObject, bool isWindow) {
  JSContext* ctx = context(accessing);
  JSValue obj = JS_NewObjectProtoClass(ctx, JS_NULL, classFor(ctx, isWindow));  // [[GetPrototypeOf]] null
  if (JS_IsException(obj)) return obj;
  JS_SetOpaque(obj, new CrossOriginData{isWindow, &accessing, accessing.serial(), &target, target.serial(),
                                        JS_DupValue(ctx, targetObject), {}});
  return obj;
}

JSValue cached(std::unordered_map<const Realm*, std::pair<uint64_t, JSValue>>& cache, Realm& accessing,
               JSContext* ctx) {
  auto it = cache.find(&accessing);
  if (it == cache.end()) return JS_UNDEFINED;
  if (it->second.first == accessing.serial()) return JS_DupValue(ctx, it->second.second);
  JS_FreeValue(ctx, it->second.second);  // a destroyed realm's entry at a reused address
  cache.erase(it);
  return JS_UNDEFINED;
}

}  // namespace

JSValue CrossOriginWindowProxy::create(Realm& accessingRealm, Realm& targetRealm) {
  if (!accessingRealm.isAlive() || !targetRealm.isAlive()) return JS_UNDEFINED;
  if (&accessingRealm.runtime() != &targetRealm.runtime()) return JS_UNDEFINED;
  JSContext* ctx = context(accessingRealm);
  auto& cache = targetRealm.state().crossOriginProxies;
  JSValue existing = cached(cache, accessingRealm, ctx);
  if (!JS_IsUndefined(existing)) return existing;
  JSValue proxy = newCrossOriginObject(accessingRealm, targetRealm, global(targetRealm), true);
  if (JS_IsObject(proxy)) cache[&accessingRealm] = {accessingRealm.serial(), JS_DupValue(ctx, proxy)};
  return proxy;
}

bool CrossOriginWindowProxy::is(JSValueConst value) {
  CrossOriginData* data = dataOf(value);
  return data && JS_GetClassID(value) == processClassId(&kWindowProxyClassKey, false);
}

Realm* CrossOriginWindowProxy::targetRealm(JSValueConst proxy) {
  return is(proxy) ? liveTarget(*dataOf(proxy)) : nullptr;
}

JSValue CrossOriginLocation::create(Realm& accessingRealm, ScriptWrappable& targetLocation) {
  if (!accessingRealm.isAlive()) return JS_UNDEFINED;
  void* wrapper = targetLocation.wrapperObject();
  Realm* target = wrapper ? relevantRealmOf(JS_MKPTR(JS_TAG_OBJECT, wrapper)) : nullptr;
  if (!target || &target->runtime() != &accessingRealm.runtime()) return JS_UNDEFINED;
  JSContext* ctx = context(accessingRealm);
  auto& cache = target->state().crossOriginLocations;
  JSValue existing = cached(cache, accessingRealm, ctx);
  if (!JS_IsUndefined(existing)) return existing;
  JSValue proxy = newCrossOriginObject(accessingRealm, *target, JS_MKPTR(JS_TAG_OBJECT, wrapper), false);
  if (JS_IsObject(proxy)) cache[&accessingRealm] = {accessingRealm.serial(), JS_DupValue(ctx, proxy)};
  return proxy;
}

bool CrossOriginLocation::is(JSValueConst value) {
  return dataOf(value) && JS_GetClassID(value) == processClassId(&kLocationClassKey, false);
}

ScriptWrappable* CrossOriginLocation::target(JSValueConst proxy) {
  if (!is(proxy)) return nullptr;
  WrapperData* data = wrapperDataOf(dataOf(proxy)->targetObject);
  return data ? data->object : nullptr;
}

// HTML §7.2.3.1 CrossOriginProperties(O), Window case (indexed frames are
// array-index names and are allowed by the caller).
bool isCrossOriginWindowProperty(const char* name) {
  for (const CrossOriginProperty& p : kWindowProperties) {
    if (std::strcmp(p.name, name) == 0) return true;
  }
  return false;
}

// HTML §7.2.3.1, Location case: href (setter only) and replace.
bool isCrossOriginLocationProperty(const char* name) {
  for (const CrossOriginProperty& p : kLocationProperties) {
    if (std::strcmp(p.name, name) == 0) return true;
  }
  return false;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
