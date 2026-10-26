// Legacy platform objects (WebIDL §3.9): the exotic [[GetOwnProperty]],
// [[DefineOwnProperty]], [[Delete]], [[Set]] and [[OwnPropertyKeys]] of
// interfaces with indexed or named property getters, on QuickJS exotic
// class methods (docs/design/js.md §5). Owner: js-runtime-gc.
//
// QuickJS consults the exotic methods only after the ordinary own-property
// lookup missed (quickjs.c JS_GetPropertyInternal / JS_GetOwnPropertyInternal2),
// so "O has an own property named P" of the visibility algorithm is already
// false whenever these run. Deliberate deviations (QuickJS has no strict-mode
// query and orders exotic keys after ordinary ones): a failed [[Set]] or
// [[DefineOwnProperty]] in strict code returns false instead of throwing
// unless QuickJS passed JS_PROP_THROW, and [[OwnPropertyKeys]] lists
// expandos before the supported indices and names.
#if CPP_HTML_ENABLE_JS

#include <cstring>

#include "js/binding_support.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/state.h"

namespace web::js {

namespace {

int falseOrThrow(JSContext* ctx, int flags, const char* message) {
  if (flags & JS_PROP_THROW) {
    JS_ThrowTypeError(ctx, "%s", message);
    return -1;
  }
  return 0;
}

void fillData(JSPropertyDescriptor* desc, JSContext* ctx, JSValue value, int flags) {
  if (!desc) {
    JS_FreeValue(ctx, value);
    return;
  }
  desc->flags = flags;
  desc->value = value;
  desc->getter = JS_UNDEFINED;
  desc->setter = JS_UNDEFINED;
}

// WebIDL §3.9 "named property visibility algorithm" steps 3-5 (steps 1-2:
// see the file comment; the supported-name check is the named getter).
int namedPropertyVisible(JSContext* ctx, JSValueConst obj, JSAtom prop, const LegacyPlatformObjectOps& ops) {
  if (ops.overrideBuiltIns) return 1;
  JSValue proto = JS_GetPrototype(ctx, obj);
  if (JS_IsException(proto)) return -1;
  int has = JS_IsObject(proto) ? prototypeChainHas(ctx, proto, prop) : 0;
  JS_FreeValue(ctx, proto);
  if (has < 0) return -1;
  return has ? 0 : 1;
}

ScriptWrappable* nativeOf(JSValueConst obj) {
  WrapperData* data = wrapperDataOf(obj);
  return data ? data->object : nullptr;
}

// LegacyPlatformObjectGetOwnProperty(O, P, ignoreNamedProps) (WebIDL §3.9.1).
int getOwn(JSContext* ctx, JSPropertyDescriptor* desc, JSValueConst obj, JSAtom prop,
           const LegacyPlatformObjectOps& ops, bool ignoreNamedProps) {
  ScriptWrappable* native = nativeOf(obj);
  if (!native) return 0;
  const AtomEntry atom = atomEntry(ctx, prop);
  if (ops.indexedGet && atom.isArrayIndex) {
    // Step 1: supported property index -> {value, [[Writable]]: has an
    // indexed setter, enumerable, configurable}; otherwise named
    // properties are ignored.
    JSValue value = JS_UNDEFINED;
    int found = ops.indexedGet(ctx, *native, atom.index, &value);
    if (found != 0) {
      if (found < 0) return -1;
      fillData(desc, ctx, value, (ops.indexedSet ? JS_PROP_WRITABLE : 0) | JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE);
      return 1;
    }
    ignoreNamedProps = true;
  }
  if (ops.namedGet && !ignoreNamedProps && atom.isString) {
    // Step 2.
    int visible = namedPropertyVisible(ctx, obj, prop, ops);
    if (visible <= 0) return visible;
    JSValue value = JS_UNDEFINED;
    int found = ops.namedGet(ctx, *native, atom.name, &value);
    if (found <= 0) return found;
    int flags = JS_PROP_CONFIGURABLE | (ops.namedSet ? JS_PROP_WRITABLE : 0) |
                (ops.unenumerableNamedProperties ? 0 : JS_PROP_ENUMERABLE);
    fillData(desc, ctx, value, flags);
    return 1;
  }
  return 0;  // step 3: OrdinaryGetOwnProperty (QuickJS already looked)
}

bool appendAtom(JSContext* ctx, std::vector<JSAtom>& atoms, JSAtom atom) {
  if (atom == JS_ATOM_NULL) return false;
  atoms.push_back(atom);
  return true;
}

}  // namespace

// --- prototype-first lookup ---------------------------------------------------------------

int prototypeChainHas(JSContext* ctx, JSValueConst proto, JSAtom atom) {
  Runtime::State& s = runtimeFor(ctx)->state();
  std::pair<const void*, JSAtom> key{JS_VALUE_GET_PTR(proto), atom};
  bool cacheable = s.interfacePrototypes.count(key.first) != 0;
  if (cacheable && s.protoHas.count(key)) return 1;
  int has = JS_HasProperty(ctx, proto, atom);
  // Only positive answers are cached, and only for interface prototypes: a
  // property later added to a prototype is found by the uncached lookup;
  // deleting a built-in from a prototype (or re-parenting one) is the
  // accepted stale case.
  if (has > 0 && cacheable && s.protoHas.size() < 16384) {
    JS_DupAtom(ctx, atom);
    s.protoHas.insert(key);
  }
  return has;
}

void clearPrototypeCache(Runtime& runtime) {
  Runtime::State& s = runtime.state();
  if (!s.rt) return;
  for (const auto& key : s.protoHas) JS_FreeAtomRT(s.rt, key.second);
  s.protoHas.clear();
}

// --- the exotic methods -------------------------------------------------------------------

int legacyGetOwnProperty(JSContext* ctx, JSPropertyDescriptor* desc, JSValueConst obj, JSAtom prop,
                         const LegacyPlatformObjectOps& ops) {
  return getOwn(ctx, desc, obj, prop, ops, false);
}

// WebIDL §3.9.6 [[OwnPropertyKeys]] steps 2-3: the supported indices, then
// the visible supported names (QuickJS appends them after the ordinary keys).
int legacyGetOwnPropertyNames(JSContext* ctx, JSPropertyEnum** tab, uint32_t* len, JSValueConst obj,
                              const LegacyPlatformObjectOps& ops) {
  *tab = nullptr;
  *len = 0;
  ScriptWrappable* native = nativeOf(obj);
  std::vector<JSAtom> atoms;
  bool ok = true;
  if (native && ops.indexedGet && ops.indexedLength) {
    uint32_t n = ops.indexedLength(*native);
    for (uint32_t i = 0; ok && i < n; ++i) ok = appendAtom(ctx, atoms, JS_NewAtomUInt32(ctx, i));
  }
  if (native && ok && ops.namedGet && ops.supportedNames) {
    for (const AtomicString& name : ops.supportedNames(*native)) {
      std::string utf8 = name.string().toUtf8();
      JSAtom atom = JS_NewAtomLen(ctx, utf8.data(), utf8.size());
      if (atom == JS_ATOM_NULL) {
        ok = false;
        break;
      }
      const AtomEntry entry = atomEntry(ctx, atom);
      bool duplicate = entry.isArrayIndex && ops.indexedGet;  // indices already listed
      int visible = duplicate ? 0 : namedPropertyVisible(ctx, obj, atom, ops);
      if (visible < 0) {
        JS_FreeAtom(ctx, atom);
        ok = false;
        break;
      }
      if (visible)
        atoms.push_back(atom);
      else
        JS_FreeAtom(ctx, atom);
    }
  }
  if (ok) {
    auto* out = static_cast<JSPropertyEnum*>(js_malloc(ctx, sizeof(JSPropertyEnum) * (atoms.empty() ? 1 : atoms.size())));
    if (out) {
      for (size_t i = 0; i < atoms.size(); ++i) {
        out[i].atom = atoms[i];
        out[i].is_enumerable = false;  // recomputed by QuickJS through get_own_property
      }
      *tab = out;
      *len = static_cast<uint32_t>(atoms.size());
      return 0;
    }
  }
  for (JSAtom a : atoms) JS_FreeAtom(ctx, a);
  return -1;
}

// WebIDL §3.9.4 [[Delete]].
int legacyDeleteProperty(JSContext* ctx, JSValueConst obj, JSAtom prop, const LegacyPlatformObjectOps& ops) {
  ScriptWrappable* native = nativeOf(obj);
  if (!native) return 1;
  const AtomEntry atom = atomEntry(ctx, prop);
  if (ops.indexedGet && atom.isArrayIndex) {
    // Step 1: deleting a supported index fails.
    JSValue value = JS_UNDEFINED;
    int found = ops.indexedGet(ctx, *native, atom.index, &value);
    JS_FreeValue(ctx, value);
    if (found < 0) return -1;
    return found ? 0 : 1;
  }
  if (ops.namedGet && atom.isString) {
    int visible = namedPropertyVisible(ctx, obj, prop, ops);
    if (visible < 0) return -1;
    if (visible) {
      JSValue value = JS_UNDEFINED;
      int found = ops.namedGet(ctx, *native, atom.name, &value);
      JS_FreeValue(ctx, value);
      if (found < 0) return -1;
      if (found) {
        // Step 2: no deleter, or a failed deletion, returns false.
        if (!ops.namedDelete) return 0;
        ExceptionState es;
        bool deleted = ops.namedDelete(ctx, *native, atom.name, es);
        if (throwIfException(ctx, es)) return -1;
        return deleted ? 1 : 0;
      }
    }
  }
  return 1;  // steps 3-4: no own property (QuickJS handled ordinary ones)
}

// WebIDL §3.9.3 [[DefineOwnProperty]] (only reached for properties that do
// not exist yet as ordinary own properties).
int legacyDefineOwnProperty(JSContext* ctx, JSValueConst obj, JSAtom prop, JSValueConst value, JSValueConst getter,
                            JSValueConst setter, int flags, const LegacyPlatformObjectOps& ops) {
  ScriptWrappable* native = nativeOf(obj);
  const AtomEntry atom = atomEntry(ctx, prop);
  bool isAccessor = (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET)) != 0;
  if (native && ops.indexedGet && atom.isArrayIndex) {
    // Step 1.
    if (isAccessor || !ops.indexedSet) return falseOrThrow(ctx, flags, "Index property setter is not supported.");
    ExceptionState es;
    ops.indexedSet(ctx, *native, atom.index, (flags & JS_PROP_HAS_VALUE) ? value : JS_UNDEFINED, es);
    return throwIfException(ctx, es) ? -1 : 1;
  }
  if (native && ops.namedGet && atom.isString) {
    // Step 2 ([Global] interfaces use the WindowProperties object instead).
    JSValue current = JS_UNDEFINED;
    int found = ops.namedGet(ctx, *native, atom.name, &current);
    JS_FreeValue(ctx, current);
    if (found < 0) return -1;
    bool creating = found == 0;
    if (!creating || ops.namedSet) {
      if (!ops.namedSet || isAccessor)
        return falseOrThrow(ctx, flags, "Named property setter is not supported.");
      ExceptionState es;
      ops.namedSet(ctx, *native, atom.name, (flags & JS_PROP_HAS_VALUE) ? value : JS_UNDEFINED, es);
      return throwIfException(ctx, es) ? -1 : 1;
    }
  }
  // Step 3: OrdinaryDefineOwnProperty.
  return JS_DefineProperty(ctx, obj, prop, value, getter, setter, flags | JS_PROP_NO_EXOTIC);
}

// WebIDL §3.9.2 [[Set]].
int legacySetProperty(JSContext* ctx, JSValueConst obj, JSAtom prop, JSValueConst value, JSValueConst receiver,
                      int flags, const LegacyPlatformObjectOps& ops) {
  ScriptWrappable* native = nativeOf(obj);
  const AtomEntry atom = atomEntry(ctx, prop);
  bool sameObject = JS_IsObject(receiver) && JS_VALUE_GET_PTR(receiver) == JS_VALUE_GET_PTR(obj);
  if (native && sameObject) {
    // Step 1: the setters win over the prototype chain.
    if (ops.indexedSet && atom.isArrayIndex) {
      ExceptionState es;
      ops.indexedSet(ctx, *native, atom.index, value, es);
      return throwIfException(ctx, es) ? -1 : 1;
    }
    if (ops.namedSet && atom.isString && !atom.isArrayIndex) {
      ExceptionState es;
      ops.namedSet(ctx, *native, atom.name, value, es);
      return throwIfException(ctx, es) ? -1 : 1;
    }
  }
  // Steps 2-3: OrdinarySetWithOwnDescriptor with the indexed own
  // descriptor (named properties ignored).
  JSPropertyDescriptor desc;
  int own = getOwn(ctx, &desc, obj, prop, ops, true);
  if (own < 0) return -1;
  if (own > 0) {
    JS_FreeValue(ctx, desc.value);
    if (!(desc.flags & JS_PROP_WRITABLE)) return falseOrThrow(ctx, flags, "Cannot assign to read only property.");
    // A writable indexed property implies an indexed setter (handled above
    // for O == Receiver); another receiver gets a data property.
    return JS_DefinePropertyValue(ctx, receiver, prop, JS_DupValue(ctx, value), JS_PROP_C_W_E | (flags & JS_PROP_THROW));
  }
  // ownDesc undefined: the parent's [[Set]] with the original receiver
  // (Reflect.set, the realm's intrinsic, carries the receiver).
  JSValue parent = JS_GetPrototype(ctx, obj);
  if (JS_IsException(parent)) return -1;
  if (!JS_IsObject(parent)) {
    JS_FreeValue(ctx, parent);
    if (!JS_IsObject(receiver)) return falseOrThrow(ctx, flags, "Cannot create property on a primitive.");
    return JS_DefinePropertyValue(ctx, receiver, prop, JS_DupValue(ctx, value), JS_PROP_C_W_E | (flags & JS_PROP_THROW));
  }
  Realm* realm = realmFor(ctx);
  JSValueConst reflectSet = realm ? realm->state().intrinsic(Intrinsic::ReflectSet) : JS_UNDEFINED;
  if (!JS_IsFunction(ctx, reflectSet)) {
    JS_FreeValue(ctx, parent);
    return JS_SetProperty(ctx, receiver, prop, JS_DupValue(ctx, value));
  }
  JSValue key = JS_AtomToValue(ctx, prop);
  JSValueConst args[4] = {parent, key, value, receiver};
  JSValue result = JS_Call(ctx, reflectSet, JS_UNDEFINED, 4, args);
  JS_FreeValue(ctx, key);
  JS_FreeValue(ctx, parent);
  if (JS_IsException(result)) return -1;
  int ok = JS_ToBool(ctx, result);
  JS_FreeValue(ctx, result);
  return ok ? 1 : falseOrThrow(ctx, flags, "Cannot assign to property.");
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
