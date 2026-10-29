// WebIDL section 3.7.9 (@@iterator): an interface with an indexed property getter and no iterable<> declaration still
// gets `%Array.prototype.values%` as its @@iterator. The generator only emits that for `iterable<>`, so the four dom
// interfaces affected (HTMLCollection, NamedNodeMap, TouchList, DOMRectList) get it here. Called from the realm
// install of DOMStringMap, the one whole-interface custom binding of this module. The prototypes are created now
// (they are otherwise lazy); the generated installPrototype fills in the members afterwards.
#include "bindings/custom/dom/dom_glue.h"
#include "generated/bindings/wrapper_types.h"
#include "js/quickjs_interop.h"
#include "js/state.h"

namespace web::bindings {

namespace {

void installArrayIterator(js::Realm& realm, const js::WrapperTypeInfo& info) {
  if (!support::exposedIn(realm, info.exposureMask, false)) return;
  JSContext* ctx = js::context(realm);
  JSValue proto = js::prototypeFor(realm, info);
  JSAtom key = js::wellKnownSymbol(ctx, "iterator");
  JS_DefinePropertyValue(ctx, proto, key, JS_DupValue(ctx, realm.state().intrinsic(js::Intrinsic::ArrayValues)),
                         JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeAtom(ctx, key);
  JS_FreeValue(ctx, proto);
}

}  // namespace

void installIndexedIterators(js::Realm& realm) {
  installArrayIterator(realm, kHTMLCollectionWrapperTypeInfo);
  installArrayIterator(realm, kNamedNodeMapWrapperTypeInfo);
  installArrayIterator(realm, kTouchListWrapperTypeInfo);
  installArrayIterator(realm, kDOMRectListWrapperTypeInfo);
}

}  // namespace web::bindings
