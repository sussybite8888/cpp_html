// The WindowProperties object (HTML §7.2.3.4, WebIDL §3.7.4 "named
// properties object"): an exotic-class object resolving document-tree child
// navigable names and named elements, between the Window global and
// Window.prototype (docs/design/js.md §2 step 2). Owner: js-runtime-gc.
//
// Lookups are cheap: QuickJS consults [[GetOwnProperty]] here for every
// global name the global itself and the earlier prototype lookups missed,
// so the visibility check goes through the cached prototype-chain lookup
// and the named objects come from the document's TreeScope id and name
// maps (maintained by dom on every mutation), never from a tree walk.
// Deliberate deviations: QuickJS has no exotic [[SetPrototypeOf]] or
// [[PreventExtensions]], so the object's prototype is not immutable.
#if CPP_HTML_ENABLE_JS

#include "js/window_properties.h"

#include <algorithm>

#include "dom/collections.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "js/runtime.h"
#include "js/state.h"
#include "js/wrapper.h"

namespace web::js {

namespace {

const WindowNamedFrames* g_frames = nullptr;
char kWindowPropertiesClassKey;

struct WindowPropertiesData {
  Realm* realm;
  uint64_t serial;
};

Realm* realmOf(JSValueConst obj) {
  JSClassID id = 0;
  auto* data = static_cast<WindowPropertiesData*>(JS_GetAnyOpaque(obj, &id));
  return data ? liveRealm(data->realm, data->serial) : nullptr;
}

bool isNamedByName(const dom::Element& e) {
  if (!e.isHTMLElement()) return false;
  const AtomicString& n = e.localName();
  return n == "embed" || n == "form" || n == "img" || n == "object";
}

// The value of the named property `name` (HTML §7.2.2.3 steps 1-4): a child
// navigable's WindowProxy, the single named object, or an HTMLCollection of
// all of them. 1 found, 0 not found.
int namedValue(JSContext* ctx, Realm& window, const AtomicString& name, JSValue* out) {
  if (g_frames && g_frames->byName) {
    Realm* accessing = realmFor(ctx);
    JSValue frame = g_frames->byName(window, accessing ? *accessing : window, name);
    if (!JS_IsUndefined(frame)) {
      *out = frame;
      return JS_IsException(frame) ? -1 : 1;
    }
  }
  dom::Document* document = window.document();
  if (!document || name.isEmpty()) return 0;
  std::vector<dom::Element*> objects = windowNamedObjects(*document, name);
  if (objects.empty()) return 0;
  if (objects.size() == 1) {
    *out = toJS(window, objects[0]);
    return JS_IsException(*out) ? -1 : 1;
  }
  AtomicString key = name;
  RefPtr<dom::HTMLCollection> collection = adoptRef(new dom::HTMLCollection(
      *document, dom::CollectionType::Custom,
      [key](const dom::Element& e) {
        if (e.isInShadowTree()) return false;
        return (e.isHTMLElement() && e.id() == key) ||
               (isNamedByName(e) && e.getAttribute(dom::QualifiedName::attribute(AtomicString("name"))) == key);
      }));
  *out = toJS(window, collection.get());
  return JS_IsException(*out) ? -1 : 1;
}

// WebIDL §3.7.4.1 named properties object [[GetOwnProperty]].
int getOwnProperty(JSContext* ctx, JSPropertyDescriptor* desc, JSValueConst obj, JSAtom prop) {
  Realm* window = realmOf(obj);
  if (!window) return 0;
  const AtomEntry& atom = atomEntry(ctx, prop);
  if (!atom.isString || atom.name.isEmpty()) return 0;
  // The named property visibility algorithm with the global as O: an own
  // property of the global, or of a prototype after this object, wins.
  int own = JS_GetOwnProperty(ctx, nullptr, global(*window), prop);
  if (own != 0) return own < 0 ? -1 : 0;
  JSValue proto = JS_GetPrototype(ctx, obj);
  if (JS_IsException(proto)) return -1;
  int shadowed = JS_IsObject(proto) ? prototypeChainHas(ctx, proto, prop) : 0;
  JS_FreeValue(ctx, proto);
  if (shadowed != 0) return shadowed < 0 ? -1 : 0;
  JSValue value = JS_UNDEFINED;
  int found = namedValue(ctx, *window, atom.name, &value);
  if (found <= 0) return found;
  // Window has [LegacyUnenumerableNamedProperties].
  if (desc) {
    desc->flags = JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE;
    desc->value = value;
    desc->getter = JS_UNDEFINED;
    desc->setter = JS_UNDEFINED;
  } else {
    JS_FreeValue(ctx, value);
  }
  return 1;
}

// [[DefineOwnProperty]]: "Return false" (WebIDL §3.7.4.2).
int defineOwnProperty(JSContext* ctx, JSValueConst, JSAtom, JSValueConst, JSValueConst, JSValueConst, int flags) {
  if (flags & JS_PROP_THROW) {
    JS_ThrowTypeError(ctx, "Cannot define a property on the WindowProperties object");
    return -1;
  }
  return 0;
}

// [[Delete]] (WebIDL §3.7.4.3): a visible named property cannot be deleted.
int deleteProperty(JSContext* ctx, JSValueConst obj, JSAtom prop) {
  int found = getOwnProperty(ctx, nullptr, obj, prop);
  if (found < 0) return -1;
  return found ? 0 : 1;
}

void finalize(JSRuntime*, JSValueConst value) {
  JSClassID id = 0;
  delete static_cast<WindowPropertiesData*>(JS_GetAnyOpaque(value, &id));
}

const JSClassExoticMethods kExotic = {getOwnProperty, nullptr, deleteProperty, defineOwnProperty,
                                      nullptr,        nullptr, nullptr};

}  // namespace

void setWindowNamedFrames(const WindowNamedFrames* frames) { g_frames = frames; }
const WindowNamedFrames* windowNamedFrames() { return g_frames; }

std::vector<dom::Element*> windowNamedObjects(dom::Document& document, const AtomicString& name) {
  std::vector<dom::Element*> out;
  if (const std::vector<dom::Element*>* byId = document.elementsById(name)) {
    for (dom::Element* e : *byId) {
      if (e->isHTMLElement() && e->isConnected() && !e->isInShadowTree()) out.push_back(e);
    }
  }
  if (const std::vector<dom::Element*>* byName = document.elementsByName(name)) {
    for (dom::Element* e : *byName) {
      if (isNamedByName(*e) && e->isConnected() && !e->isInShadowTree() &&
          std::find(out.begin(), out.end(), e) == out.end())
        out.push_back(e);
    }
  }
  if (out.size() > 1) {
    std::sort(out.begin(), out.end(),
              [](dom::Element* a, dom::Element* b) { return dom::NodeTraversal::precedes(*a, *b); });
  }
  return out;
}

JSValue createWindowProperties(Realm& realm, JSValueConst windowPrototype) {
  JSContext* ctx = context(realm);
  JSClassDef def{};
  def.class_name = "WindowProperties";
  def.finalizer = finalize;
  def.exotic = const_cast<JSClassExoticMethods*>(&kExotic);
  JSClassID id = internalClassId(JS_GetRuntime(ctx), &kWindowPropertiesClassKey, def);
  JSValue obj = JS_NewObjectProtoClass(ctx, windowPrototype, id);
  if (JS_IsException(obj)) return obj;
  JS_SetOpaque(obj, new WindowPropertiesData{&realm, realm.serial()});
  // An own property of the object itself (its [[DefineOwnProperty]] refuses
  // script definitions, so the ordinary path is taken explicitly).
  JSAtom tag = wellKnownSymbol(ctx, "toStringTag");
  JS_DefinePropertyValue(ctx, obj, tag, JS_NewString(ctx, "WindowProperties"),
                         JS_PROP_CONFIGURABLE | JS_PROP_NO_EXOTIC);
  JS_FreeAtom(ctx, tag);
  return obj;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
