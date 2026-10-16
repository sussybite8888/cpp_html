// IndexedDB 3. Wave-0 stubs (w0-webapi-browser); owner: webapi-storage-idb.
#include "webapi/indexeddb/indexeddb.h"

#include "dom/document.h"
#include "dom/execution_context.h"

namespace web::webapi {

RefPtr<IDBFactory> IDBFactory::create(dom::ExecutionContext& context) {
  auto factory = makeRef<IDBFactory>();
  factory->context_ = &context;
  return factory;
}

RefPtr<IDBOpenDBRequest> IDBFactory::open(const String&, std::optional<uint64_t> version, ExceptionState& es) {
  // IndexedDB §4.3 open() step 2: a version of 0 is a TypeError.
  if (version && *version == 0) {
    es.throwTypeError(String("Failed to execute 'open' on 'IDBFactory': The version provided must not be 0."));
    return nullptr;
  }
  return IDBOpenDBRequest::create(*context_);
}
RefPtr<IDBOpenDBRequest> IDBFactory::deleteDatabase(const String&, ExceptionState&) {
  return IDBOpenDBRequest::create(*context_);
}
RefPtr<Promise> IDBFactory::databases() { return Promise::resolved(PromiseValue(std::vector<WrappableRef>())); }

// IndexedDB §2.9 "compare two keys", for the key types a wave-0 ScriptValue exposes (numbers, strings).
short IDBFactory::cmp(const js::ScriptValue& a, const js::ScriptValue& b, ExceptionState& es) {
  auto rank = [](const js::ScriptValue& v) { return v.isNumber() ? 0 : v.isString() ? 2 : -1; };
  int ra = rank(a), rb = rank(b);
  if (ra < 0 || rb < 0) {
    es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
    return 0;
  }
  if (ra != rb) return ra < rb ? -1 : 1;
  if (ra == 0) {
    double x = *a.asNumber(), y = *b.asNumber();
    return x < y ? -1 : x > y ? 1 : 0;
  }
  String x = *a.asString(), y = *b.asString();
  return x.view() < y.view() ? -1 : x.view() > y.view() ? 1 : 0;
}

RefPtr<IDBFactory> indexedDB(dom::ExecutionContext& context) {
  static const char kKey = 0;
  dom::Document* document = context.responsibleDocument();
  if (!document) return IDBFactory::create(context);
  if (RefCountedBase* existing = document->supplement(&kKey)) return RefPtr<IDBFactory>(static_cast<IDBFactory*>(existing));
  RefPtr<IDBFactory> factory = IDBFactory::create(context);
  document->setSupplement(&kKey, factory);
  return factory;
}

RefPtr<IDBTransaction> IDBDatabase::transaction(const std::vector<String>&, IDBTransactionMode, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NotFoundError, "One of the specified object stores was not found.");
  return nullptr;
}
RefPtr<IDBObjectStore> IDBDatabase::createObjectStore(const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::InvalidStateError, "The database is not running a version change transaction.");
  return nullptr;
}
void IDBDatabase::deleteObjectStore(const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::InvalidStateError, "The database is not running a version change transaction.");
}

RefPtr<IDBObjectStore> IDBTransaction::objectStore(const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NotFoundError, "The specified object store was not found.");
  return nullptr;
}

namespace {
RefPtr<IDBKeyRange> dataError(ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
  return nullptr;
}
}  // namespace
RefPtr<IDBKeyRange> IDBKeyRange::only(const js::ScriptValue&, ExceptionState& es) { return dataError(es); }
RefPtr<IDBKeyRange> IDBKeyRange::lowerBound(const js::ScriptValue&, bool, ExceptionState& es) { return dataError(es); }
RefPtr<IDBKeyRange> IDBKeyRange::upperBound(const js::ScriptValue&, bool, ExceptionState& es) { return dataError(es); }
RefPtr<IDBKeyRange> IDBKeyRange::bound(const js::ScriptValue&, const js::ScriptValue&, bool, bool, ExceptionState& es) {
  return dataError(es);
}

RefPtr<IDBRequest> IDBObjectStore::notFound(ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::TransactionInactiveError, "The transaction has finished.");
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
RefPtr<IDBIndex> IDBObjectStore::index(const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NotFoundError, "The specified index was not found.");
  return nullptr;
}
RefPtr<IDBIndex> IDBObjectStore::createIndex(const String&, const String&, bool, bool, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::InvalidStateError, "The database is not running a version change transaction.");
  return nullptr;
}
void IDBObjectStore::deleteIndex(const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::InvalidStateError, "The database is not running a version change transaction.");
}

}  // namespace web::webapi
