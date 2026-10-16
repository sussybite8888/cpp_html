// IndexedDB 3. Wave-0 stubs (w0-webapi-browser): requests never fire; every other operation returns null.
// Owner: webapi-storage-idb.
#include "webapi/indexeddb/indexeddb.h"

#include "dom/execution_context.h"

namespace web::webapi {

RefPtr<IDBFactory> IDBFactory::create(dom::ExecutionContext& context) {
  auto factory = makeRef<IDBFactory>();
  factory->context_ = &context;
  return factory;
}
RefPtr<IDBOpenDBRequest> IDBFactory::open(const String&, std::optional<uint64_t>, ExceptionState&) {
  return IDBOpenDBRequest::create(*context_);
}
RefPtr<IDBOpenDBRequest> IDBFactory::deleteDatabase(const String&, ExceptionState&) {
  return IDBOpenDBRequest::create(*context_);
}
RefPtr<Promise> IDBFactory::databases() { return Promise::resolved(PromiseValue(std::vector<WrappableRef>())); }
short IDBFactory::cmp(const js::ScriptValue&, const js::ScriptValue&, ExceptionState&) { return 0; }
RefPtr<IDBFactory> indexedDB(dom::ExecutionContext& context) { return IDBFactory::create(context); }

RefPtr<IDBTransaction> IDBDatabase::transaction(const std::vector<String>&, IDBTransactionMode, ExceptionState&) {
  return nullptr;
}
RefPtr<IDBObjectStore> IDBDatabase::createObjectStore(const String&, ExceptionState&) { return nullptr; }
void IDBDatabase::deleteObjectStore(const String&, ExceptionState&) {}
RefPtr<IDBObjectStore> IDBTransaction::objectStore(const String&, ExceptionState&) { return nullptr; }

RefPtr<IDBKeyRange> IDBKeyRange::only(const js::ScriptValue&, ExceptionState&) { return makeRef<IDBKeyRange>(); }
RefPtr<IDBKeyRange> IDBKeyRange::lowerBound(const js::ScriptValue&, bool, ExceptionState&) { return makeRef<IDBKeyRange>(); }
RefPtr<IDBKeyRange> IDBKeyRange::upperBound(const js::ScriptValue&, bool, ExceptionState&) { return makeRef<IDBKeyRange>(); }
RefPtr<IDBKeyRange> IDBKeyRange::bound(const js::ScriptValue&, const js::ScriptValue&, bool, bool, ExceptionState&) {
  return makeRef<IDBKeyRange>();
}

// IndexedDB 3 §4.5 (put/add/delete/clear/get/getAll/count/openCursor) step "if transaction's state is not active,
// throw a TransactionInactiveError": wave 0 never has an active transaction, so every request throws.
RefPtr<IDBRequest> IDBObjectStore::notFound(ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::TransactionInactiveError, "The transaction is not active.");
  return nullptr;
}
RefPtr<IDBRequest> IDBObjectStore::put(const js::ScriptValue&, const js::ScriptValue&, ExceptionState& es) { return notFound(es); }
RefPtr<IDBRequest> IDBObjectStore::add(const js::ScriptValue&, const js::ScriptValue&, ExceptionState& es) { return notFound(es); }
RefPtr<IDBRequest> IDBObjectStore::remove(const js::ScriptValue&, ExceptionState& es) { return notFound(es); }
RefPtr<IDBRequest> IDBObjectStore::clear(ExceptionState& es) { return notFound(es); }
RefPtr<IDBRequest> IDBObjectStore::get(const js::ScriptValue&, ExceptionState& es) { return notFound(es); }
RefPtr<IDBRequest> IDBObjectStore::getAll(const js::ScriptValue&, std::optional<uint32_t>, ExceptionState& es) {
  return notFound(es);
}
RefPtr<IDBRequest> IDBObjectStore::count(const js::ScriptValue&, ExceptionState& es) { return notFound(es); }
RefPtr<IDBRequest> IDBObjectStore::openCursor(const js::ScriptValue&, IDBCursorDirection, ExceptionState& es) {
  return notFound(es);
}
RefPtr<IDBIndex> IDBObjectStore::index(const String&, ExceptionState&) { return nullptr; }
RefPtr<IDBIndex> IDBObjectStore::createIndex(const String&, const String&, bool, bool, ExceptionState&) { return nullptr; }
void IDBObjectStore::deleteIndex(const String&, ExceptionState&) {}

}  // namespace web::webapi
