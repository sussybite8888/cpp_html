// Hand-written bindings (js.md §6 "custom") for the IndexedDB attributes typed DOMStringList: IDBDatabase.objectStoreNames,
// IDBTransaction.objectStoreNames and IDBObjectStore.indexNames. DOMStringList belongs to browser, which webapi cannot
// depend on, so these return a frozen array that has item() and contains() and reports itself as a DOMStringList
// (documented deviation in indexeddb.h). Declared by the generated IDBDatabase.cpp, IDBTransaction.cpp and
// IDBObjectStore.cpp as web::bindings::custom::*. Owner: webapi-storage-idb.
#if CPP_HTML_ENABLE_JS

#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"
#include "webapi/indexeddb/idb_script.h"
#include "webapi/indexeddb/indexeddb.h"

namespace web::bindings::custom {

namespace {

const js::WrapperTypeInfo* infoOf(const WrapperTypeKey& key) { return static_cast<const js::WrapperTypeInfo*>(key.info); }

template <class T, class Names>
JSValue stringListGetter(JSContext* ctx, JSValueConst thisVal, Names names) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = static_cast<T*>(js::thisObject(ctx, thisVal, infoOf(T::kWrapperTypeKey), es));
  if (!self) return js::throwException(ctx, es);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_NULL;
  return js::dupSlot(ctx, webapi::idb::script::makeStringList(*realm, names(*self)).slot());
}

}  // namespace

JSValue IDBDatabase_get_objectStoreNames(JSContext* ctx, JSValueConst thisVal) {
  return stringListGetter<webapi::IDBDatabase>(ctx, thisVal, [](webapi::IDBDatabase& db) { return db.objectStoreNames(); });
}
JSValue IDBTransaction_get_objectStoreNames(JSContext* ctx, JSValueConst thisVal) {
  return stringListGetter<webapi::IDBTransaction>(ctx, thisVal, [](webapi::IDBTransaction& tx) { return tx.objectStoreNames(); });
}
JSValue IDBObjectStore_get_indexNames(JSContext* ctx, JSValueConst thisVal) {
  return stringListGetter<webapi::IDBObjectStore>(ctx, thisVal, [](webapi::IDBObjectStore& store) { return store.indexNames(); });
}

}  // namespace web::bindings::custom

#endif  // CPP_HTML_ENABLE_JS
