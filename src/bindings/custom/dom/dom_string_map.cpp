// DOMStringMap (HTML section 3.2.6.6): a legacy platform object with a named getter, setter and deleter over the
// data-* attributes of an element (element.dataset, bound by html). The interface is written by hand because
// dom::DOMStringMap reports presence through an out parameter (`get(name, found)`) and lists its names as `names()`,
// not in the shapes the generated named property code calls, and the class is final.
#include "bindings/custom/dom/dom_glue.h"
#include "generated/bindings/wrapper_types.h"

namespace web::bindings {

namespace {

// Named property visibility algorithm: the data-* attribute of that name exists.
int namedGet(JSContext* ctx, ScriptWrappable& object, const AtomicString& name, JSValue* out) {
  bool found = false;
  String value = static_cast<dom::DOMStringMap&>(object).get(name.string(), found);
  if (!found) return 0;
  *out = js::newString(ctx, value);
  return JS_IsException(*out) ? -1 : 1;
}

std::vector<AtomicString> supportedNames(ScriptWrappable& object) {
  std::vector<AtomicString> names;
  for (const String& n : static_cast<dom::DOMStringMap&>(object).names()) names.emplace_back(n);
  return names;
}

// [CEReactions] setter: ToString(value), then "set a named property": InvalidCharacterError for a name that
// would not round-trip through a data-* attribute (uppercase ASCII after a hyphen).
bool namedSet(JSContext* ctx, ScriptWrappable& object, const AtomicString& name, JSValueConst value, ExceptionState& es) {
  String v = js::toDOMString(ctx, value, es);
  if (es.hadException()) return false;
  js::CEReactionsScope reactions;
  static_cast<dom::DOMStringMap&>(object).set(name.string(), v, es);
  return !es.hadException();
}

bool namedDelete(JSContext*, ScriptWrappable& object, const AtomicString& name, ExceptionState&) {
  js::CEReactionsScope reactions;
  static_cast<dom::DOMStringMap&>(object).remove(name.string());
  return true;
}

// [LegacyOverrideBuiltIns]: the named properties shadow the (absent) prototype members.
const js::LegacyPlatformObjectOps kLegacyOps{nullptr, nullptr, nullptr, &namedGet, &supportedNames, &namedSet, &namedDelete,
                                              true, false};

JSValue illegalConstructor(JSContext* ctx, JSValueConst newTarget, int, JSValueConst*) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "DOMStringMap");
  return support::throwIllegalConstructor(ctx);
}

void installPrototype(js::Realm&, JSValue) {}

void installInterface(js::Realm& realm, JSValue global) {
  JSContext* ctx = js::context(realm);
  JSValue object = support::createInterfaceObject(realm, kDOMStringMapWrapperTypeInfo, "DOMStringMap", 0, &illegalConstructor);
  support::defineHidden(ctx, global, "DOMStringMap", JS_DupValue(ctx, object));
  JS_FreeValue(ctx, object);
}

ScriptWrappable* toNative(void* opaque) { return static_cast<ScriptWrappable*>(opaque); }

}  // namespace

extern const js::WrapperTypeInfo kDOMStringMapWrapperTypeInfo = {
    .interfaceName = "DOMStringMap",
    .parent = nullptr,
    .installPrototype = &installPrototype,
    .installInterface = &installInterface,
    .installUnforgeable = nullptr,
    .toNative = &toNative,
    .exotic = &js::LegacyPlatformExotic<kLegacyOps>::methods,
    .call = nullptr,
    .exposureMask = 1,
    .sameObjectSlotCount = 0,
    .serializable = nullptr,
    .isNode = false,
    .isGlobal = false,
    .isLegacyPlatformObject = true,
    .isActive = false,
};

void registerDOMStringMap() {
  dom::DOMStringMap::kWrapperTypeKey.info = &kDOMStringMapWrapperTypeInfo;
  js::registerWrapperTypeInfo(kDOMStringMapWrapperTypeInfo);
}

void installIndexedIterators(js::Realm& realm);  // indexed_iterators.cpp

void installDOMStringMap(js::Realm& realm) {
  installIndexedIterators(realm);
  if (!support::exposedIn(realm, 1, false)) return;
  kDOMStringMapWrapperTypeInfo.installInterface(realm, js::global(realm));
}

}  // namespace web::bindings
