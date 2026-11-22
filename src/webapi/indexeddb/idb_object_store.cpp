// IndexedDB 3 §4.7-§4.10: IDBObjectStore, IDBIndex, IDBKeyRange, IDBCursor and IDBRecord, with the request operations
// of §3.4 ("store a record", "retrieve a value", "iterate a cursor", ...). Owner: webapi-storage-idb.
#include <algorithm>
#include <memory>

#include "dom/execution_context.h"
#include "webapi/indexeddb/idb_script.h"
#include "webapi/indexeddb/indexeddb.h"

#if CPP_HTML_ENABLE_JS
#include "js/wrapper.h"
#endif

namespace web::webapi {

using idb::Key;
using idb::KeyRange;
using idb::Result;

namespace {

js::Realm* currentRealm(IDBTransaction& tx) {
  dom::ExecutionContext* context = tx.context().get();
  return context ? idb::script::realmFor(*context) : nullptr;
}
js::Realm* currentRealm() { return js::Realm::current(); }

IDBOutcome fail(DOMExceptionCode code, String message) { return IDBOutcome::fail(code, std::move(message)); }

// Why a request cannot be placed (§4.7 steps shared by every operation): the store or index was deleted, or the
// transaction is not active, or (writes) read-only.
bool checkUsable(IDBTransaction& tx, bool deleted, bool write, ExceptionState& es, const char* what = "The object store has been deleted.") {
  if (deleted) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, what);
    return false;
  }
  if (!tx.isActive()) {
    es.throwDOMException(DOMExceptionCode::TransactionInactiveError,
                         tx.isFinished() ? "The transaction has finished." : "The transaction is not active.");
    return false;
  }
  if (write && !tx.isWritable()) {
    es.throwDOMException(DOMExceptionCode::ReadOnlyError, "The transaction is read-only.");
    return false;
  }
  return true;
}

String uniqueMessage(const String& indexName) {
  return String("Unable to add key to index '") + indexName + "': at least one key does not satisfy the uniqueness requirements.";
}

// The index keys of `value` (§3.4.7 step: "evaluate the index's key path"): none when the path yields nothing usable.
std::vector<Key> extractIndexKeys(js::Realm& realm, const js::ScriptValue& value, const idb::IndexData& index) {
  std::vector<Key> keys;
  if (index.multiEntry && index.keyPath.kind == idb::KeyPath::Kind::String) {
    if (std::optional<js::ScriptValue> raw = idb::script::evaluateKeyPath(realm, value, index.keyPath.string)) {
      bool valid = true;
      keys = idb::script::toMultiEntryKeys(realm, *raw, valid);
      if (!valid) keys.clear();
    }
    return keys;
  }
  idb::script::Extracted ex = idb::script::extractKey(realm, value, index.keyPath);
  if (ex.status == idb::script::Extracted::Status::Ok) keys.push_back(std::move(ex.key));
  return keys;
}

// §3.4.7 "store a record into an object store".
IDBOutcome performPut(IDBTransaction& tx, const RefPtr<idb::StoreData>& store, const idb::Value& value, const std::optional<Key>& key,
                      bool noOverwrite) {
  js::Realm* realm = currentRealm(tx);
  idb::UndoLog* undo = tx.undo();
  Key k;
  bool generated = false;
  if (key) {
    k = *key;
  } else {
    if (!store->generateKey(k, undo)) return fail(DOMExceptionCode::ConstraintError, "Maximum key generator value reached.");
    generated = true;
  }
  idb::Value toStore = value;
  js::ScriptValue script;
  if (generated && store->usesInlineKeys()) {  // §3.4.7 step 2: inject the generated key into the clone
    if (!realm) return fail(DOMExceptionCode::UnknownError, "Scripting is unavailable.");
    script = idb::script::deserialize(*realm, *value);
    if (!idb::script::injectKey(*realm, script, store->keyPath.string, k))
      return fail(DOMExceptionCode::DataError, "A generated key could not be inserted into the value.");
    ExceptionState es;
    toStore = idb::script::serialize(*realm, script, es);
    if (!toStore) return fail(DOMExceptionCode::DataCloneError, es.message());
  }
  if (noOverwrite && store->contains(k)) return fail(DOMExceptionCode::ConstraintError, "Key already exists in the object store.");
  std::vector<std::vector<Key>> indexKeys;
  for (const auto& index : store->indexes) {
    std::vector<Key> keys;
    if (realm) {
      if (script.isEmpty()) script = idb::script::deserialize(*realm, *toStore);
      keys = extractIndexKeys(*realm, script, *index);
    }
    if (index->conflicts(keys, k)) return fail(DOMExceptionCode::ConstraintError, uniqueMessage(index->name));
    indexKeys.push_back(std::move(keys));
  }
  if (!generated && store->autoIncrement) store->updateGenerator(k, undo);
  store->put(k, toStore, indexKeys, undo);
  IDBOutcome out;
  out.result.kind = Result::Kind::Key;
  out.result.key = std::move(k);
  return out;
}

using Query = IDBQuery;

// §4.7/§4.8 the read operations over a store's records or an index's entries.
IDBOutcome runQuery(Query kind, const RefPtr<idb::StoreData>& store, const RefPtr<idb::IndexData>& index,
                    const std::optional<KeyRange>& range, uint32_t limit, idb::Direction direction) {
  const idb::Entries& entries = index ? index->entries : store->records;
  const KeyRange* r = range ? &*range : nullptr;
  auto valueOf = [&](const idb::Entries::const_iterator& it) -> idb::Value { return index ? store->find(it->first.primary) : it->second; };
  auto primaryOf = [&](const idb::Entries::const_iterator& it) { return index ? it->first.primary : it->first.key; };
  IDBOutcome out;
  switch (kind) {
    case Query::Get:
    case Query::GetKey: {
      auto it = idb::firstInRange(entries, r);
      if (it == entries.end()) return out;  // undefined
      if (kind == Query::Get) {
        out.result.kind = Result::Kind::Value;
        out.result.value = valueOf(it);
      } else {
        out.result.kind = Result::Kind::Key;
        out.result.key = primaryOf(it);
      }
      return out;
    }
    case Query::Count: {
      double n = 0;
      idb::EntryKey position;
      bool have = false;
      for (auto it = idb::seek(entries, idb::Direction::Next, r, nullptr); it != entries.end();
           it = idb::seek(entries, idb::Direction::Next, r, &position)) {
        ++n;
        position = it->first;
        have = true;
      }
      (void)have;
      out.result.kind = Result::Kind::Number;
      out.result.number = n;
      return out;
    }
    default: {
      out.result.kind = kind == Query::GetAll ? Result::Kind::Values : kind == Query::GetAllKeys ? Result::Kind::Keys : Result::Kind::Records;
      idb::EntryKey position;
      bool have = false;
      for (uint32_t n = 0; limit == 0 || n < limit; ++n) {
        auto it = idb::seek(entries, direction, r, have ? &position : nullptr);
        if (it == entries.end()) break;
        position = it->first;
        have = true;
        if (kind == Query::GetAll) out.result.values.push_back(valueOf(it));
        else if (kind == Query::GetAllKeys) out.result.keys.push_back(primaryOf(it));
        else out.result.records.push_back({index ? it->first.key : it->first.key, primaryOf(it), valueOf(it)});
      }
      return out;
    }
  }
}

idb::Direction toDirection(IDBCursorDirection d) { return static_cast<idb::Direction>(d); }

// The script-facing front of every read operation: converts the arguments (§2.9 "convert a value to a key range", the
// getAll options dictionary), then queues the operation through the C++ entry point below.
RefPtr<IDBRequest> placeQuery(IDBObjectStore& store, IDBIndex* index, Query kind, const js::ScriptValue& queryOrOptions,
                              std::optional<uint32_t> count, IDBCursorDirection direction, const IDBGetAllOptions* options,
                              ExceptionState& es) {
  IDBTransaction& tx = *store.transaction();
  bool deleted = store.isDeleted() || (index && index->isDeleted());
  if (!checkUsable(tx, deleted, false, es, index ? "The index or its object store has been deleted." : "The object store has been deleted."))
    return nullptr;
  js::Realm* realm = currentRealm();
  if (!realm) realm = currentRealm(tx);
  if (!realm) {
    es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
    return nullptr;
  }
  bool require = kind == Query::Get || kind == Query::GetKey;
  js::ScriptValue queryValue = queryOrOptions;
  uint32_t limit = count.value_or(0);
  bool isAll = kind == Query::GetAll || kind == Query::GetAllKeys || kind == Query::GetAllRecords;
  if (options) {  // getAllRecords(options)
    queryValue = options->query;
    limit = options->count.value_or(0);
    direction = options->direction;
  } else if (isAll && idb::script::isGetAllOptions(*realm, queryOrOptions)) {  // getAll(options)
    idb::script::GetAllOptions parsed;
    if (!idb::script::readGetAllOptions(*realm, queryOrOptions, parsed, es)) return nullptr;
    queryValue = parsed.query;
    limit = parsed.count.value_or(0);
    if (parsed.direction) {
      static const std::pair<const char*, IDBCursorDirection> kNames[] = {
          {"next", IDBCursorDirection::Next}, {"nextunique", IDBCursorDirection::NextUnique},
          {"prev", IDBCursorDirection::Prev}, {"prevunique", IDBCursorDirection::PrevUnique}};
      bool found = false;
      for (const auto& [name, d] : kNames)
        if (*parsed.direction == name) direction = d, found = true;
      if (!found) {
        es.throwTypeError(String("Failed to read the 'direction' property from 'IDBGetAllOptions': The provided value '") +
                          String::fromUtf8(*parsed.direction) + "' is not a valid enum value of type IDBCursorDirection.");
        return nullptr;
      }
    }
  }
  idb::script::QueryRange query;
  if (!idb::script::toKeyRange(*realm, queryValue, require, query, es)) return nullptr;
  std::optional<KeyRange> range;
  if (query.present) range = std::move(query.range);
  return index ? index->query(kind, range, limit, direction, es) : store.query(kind, range, limit, direction, es);
}

// §4.7/§4.8 the operation as queued: `range` is the converted query (absent: every record).
RefPtr<IDBRequest> queueQuery(IDBObjectStore& store, IDBIndex* index, Query kind, const std::optional<KeyRange>& range, uint32_t limit,
                              IDBCursorDirection direction, ExceptionState& es) {
  IDBTransaction& tx = *store.transaction();
  bool deleted = store.isDeleted() || (index && index->isDeleted());
  if (!checkUsable(tx, deleted, false, es, index ? "The index or its object store has been deleted." : "The object store has been deleted."))
    return nullptr;
  RefPtr<idb::StoreData> storeData(&store.data());
  RefPtr<idb::IndexData> indexData = index ? RefPtr<idb::IndexData>(&index->data()) : nullptr;
  IDBRequest::Source source = index ? IDBRequest::Source(RefPtr<IDBIndex>(index)) : IDBRequest::Source(RefPtr<IDBObjectStore>(&store));
  if (kind == Query::OpenCursor || kind == Query::OpenKeyCursor) {
    RefPtr<IDBObjectStore> storeRef(&store);
    RefPtr<IDBIndex> indexRef(index);
    bool keyOnly = kind == Query::OpenKeyCursor;
    return tx.enqueue(std::move(source), [storeRef, indexRef, direction, keyOnly, range](IDBRequest& request) {
      RefPtr<IDBCursor> cursor = IDBCursor::create(storeRef.get(), indexRef.get(), direction, keyOnly, range, RefPtr<IDBRequest>(&request));
      IDBOutcome out;
      if (!cursor->iterate(nullptr, nullptr, 1)) {
        cursor->clearRequest();  // no cursor reaches script: break the request <-> cursor reference
        out.result.kind = Result::Kind::Null;
        return out;
      }
      out.result.kind = Result::Kind::Cursor;
      out.cursor = cursor;
      return out;
    });
  }
  idb::Direction walk = toDirection(direction);
  return tx.enqueue(std::move(source), [kind, storeData, indexData, range, limit, walk](IDBRequest&) {
    return runQuery(kind, storeData, indexData, range, limit, walk);
  });
}

}  // namespace

// --- IDBKeyRange -------------------------------------------------------------------------------------------------------

namespace {
std::optional<Key> keyArgument(js::Realm* realm, const js::ScriptValue& value, ExceptionState& es) {
  std::optional<Key> key = realm ? idb::script::toKey(*realm, value) : std::nullopt;
  if (!key) es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
  return key;
}
js::Realm* realmOfCall(dom::ExecutionContext& context) { return idb::script::realmFor(context); }
}  // namespace

RefPtr<IDBKeyRange> IDBKeyRange::only(dom::ExecutionContext& context, const js::ScriptValue& value, ExceptionState& es) {
  std::optional<Key> key = keyArgument(realmOfCall(context), value, es);
  return key ? fromRange(KeyRange::only(std::move(*key))) : nullptr;
}

RefPtr<IDBKeyRange> IDBKeyRange::lowerBound(dom::ExecutionContext& context, const js::ScriptValue& lower, bool open, ExceptionState& es) {
  std::optional<Key> key = keyArgument(realmOfCall(context), lower, es);
  if (!key) return nullptr;
  KeyRange r;
  r.lower = std::move(*key);
  r.lowerOpen = open;
  r.upperOpen = true;  // §4.9 lowerBound(): the absent upper bound counts as open (Chrome reports it)
  return fromRange(std::move(r));
}

RefPtr<IDBKeyRange> IDBKeyRange::upperBound(dom::ExecutionContext& context, const js::ScriptValue& upper, bool open, ExceptionState& es) {
  std::optional<Key> key = keyArgument(realmOfCall(context), upper, es);
  if (!key) return nullptr;
  KeyRange r;
  r.upper = std::move(*key);
  r.upperOpen = open;
  r.lowerOpen = true;
  return fromRange(std::move(r));
}

RefPtr<IDBKeyRange> IDBKeyRange::bound(dom::ExecutionContext& context, const js::ScriptValue& lower, const js::ScriptValue& upper,
                                       bool lowerOpen, bool upperOpen, ExceptionState& es) {
  js::Realm* realm = realmOfCall(context);
  std::optional<Key> lo = keyArgument(realm, lower, es);
  if (!lo) return nullptr;
  std::optional<Key> hi = keyArgument(realm, upper, es);
  if (!hi) return nullptr;
  int c = idb::compare(*lo, *hi);
  if (c > 0) {
    es.throwDOMException(DOMExceptionCode::DataError, "The lower key is greater than the upper key.");
    return nullptr;
  }
  if (c == 0 && (lowerOpen || upperOpen)) {
    es.throwDOMException(DOMExceptionCode::DataError, "The lower key and upper key are equal and one of the bounds is open.");
    return nullptr;
  }
  KeyRange r;
  r.lower = std::move(*lo);
  r.upper = std::move(*hi);
  r.lowerOpen = lowerOpen;
  r.upperOpen = upperOpen;
  return fromRange(std::move(r));
}

js::ScriptValue IDBKeyRange::lower() const {
  js::Realm* realm = currentRealm();
  if (!realm || !range_.lower) return js::ScriptValue();
  return idb::script::fromKey(*realm, *range_.lower);
}
js::ScriptValue IDBKeyRange::upper() const {
  js::Realm* realm = currentRealm();
  if (!realm || !range_.upper) return js::ScriptValue();
  return idb::script::fromKey(*realm, *range_.upper);
}

bool IDBKeyRange::includes(const js::ScriptValue& key, ExceptionState& es) const {
  std::optional<Key> k = keyArgument(currentRealm(), key, es);
  return k && range_.contains(*k);
}

// --- IDBObjectStore ------------------------------------------------------------------------------------------------------

RefPtr<IDBRequest> IDBObjectStore::query(IDBQuery kind, const std::optional<idb::KeyRange>& range, uint32_t limit, IDBCursorDirection direction, ExceptionState& es) {
  return queueQuery(*this, nullptr, kind, range, limit, direction, es);
}
RefPtr<IDBRequest> IDBIndex::query(IDBQuery kind, const std::optional<idb::KeyRange>& range, uint32_t limit, IDBCursorDirection direction, ExceptionState& es) {
  return queueQuery(*store_, this, kind, range, limit, direction, es);
}

namespace {
bool versionChangeOnly(IDBTransaction& tx, ExceptionState& es) {
  if (!tx.isVersionChange() || tx.isFinished()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The database is not running a version change transaction.");
    return false;
  }
  return true;
}
}  // namespace

js::ScriptValue IDBObjectStore::keyPath() const {
  js::Realm* realm = currentRealm();
  if (!realm) return js::ScriptValue();
  return idb::script::fromKeyPath(*realm, data_->keyPath);
}

std::vector<String> IDBObjectStore::indexNames() const {
  std::vector<String> names;
  for (const auto& i : data_->indexes) names.push_back(i->name);
  return names;
}

// §4.7 name setter: version change transactions only; ConstraintError for a duplicate name.
void IDBObjectStore::setName(const String& name, ExceptionState& es) {
  if (!versionChangeOnly(*tx_, es)) return;
  if (deleted_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The object store has been deleted.");
    return;
  }
  if (!tx_->isActive()) {
    es.throwDOMException(DOMExceptionCode::TransactionInactiveError, "The transaction is not active.");
    return;
  }
  if (name == data_->name) return;
  if (tx_->db()->data().findStore(name)) {
    es.throwDOMException(DOMExceptionCode::ConstraintError, "An object store with the specified name already exists.");
    return;
  }
  tx_->db()->data().renameStore(*data_, name, tx_->undo());
}

// §4.7 put()/add(): the value is cloned now (DataCloneError), the key is checked now, the write runs in the queue.
RefPtr<IDBRequest> IDBObjectStore::storeRecord(const js::ScriptValue& value, const js::ScriptValue& key, bool noOverwrite, const char*,
                                               ExceptionState& es) {
  if (!checkUsable(*tx_, deleted_, true, es)) return nullptr;
  bool keyGiven = !key.isEmpty() && !key.isUndefined();
  if (data_->usesInlineKeys() && keyGiven) {
    es.throwDOMException(DOMExceptionCode::DataError, "The object store uses in-line keys and the key parameter was provided.");
    return nullptr;
  }
  if (!data_->usesInlineKeys() && !data_->autoIncrement && !keyGiven) {
    es.throwDOMException(DOMExceptionCode::DataError,
                         "The object store uses out-of-line keys and has no key generator and the key parameter was not provided.");
    return nullptr;
  }
  js::Realm* realm = currentRealm();
  if (!realm) realm = currentRealm(*tx_);
  if (!realm) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "Scripting is unavailable.");
    return nullptr;
  }
  std::optional<Key> explicitKey;
  if (keyGiven) {
    explicitKey = idb::script::toKey(*realm, key);
    if (!explicitKey) {
      es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
      return nullptr;
    }
  }
  idb::Value clone = idb::script::serialize(*realm, value, es);
  if (!clone) return nullptr;
  if (data_->usesInlineKeys()) {  // §3.4.7: the key comes out of the clone
    js::ScriptValue cloned = idb::script::deserialize(*realm, *clone);
    idb::script::Extracted ex = idb::script::extractKey(*realm, cloned, data_->keyPath);
    if (ex.status == idb::script::Extracted::Status::Ok) {
      explicitKey = std::move(ex.key);
    } else if (ex.status == idb::script::Extracted::Status::Invalid) {
      es.throwDOMException(DOMExceptionCode::DataError, "Evaluating the object store's key path yielded a value that is not a valid key.");
      return nullptr;
    } else if (!data_->autoIncrement) {
      es.throwDOMException(DOMExceptionCode::DataError, "Evaluating the object store's key path did not yield a value.");
      return nullptr;
    } else if (!idb::script::canInjectKey(*realm, cloned, data_->keyPath.string)) {
      es.throwDOMException(DOMExceptionCode::DataError, "A generated key could not be inserted into the value.");
      return nullptr;
    }
  }
  return putSerialized(std::move(clone), std::move(explicitKey), noOverwrite, es);
}

RefPtr<IDBRequest> IDBObjectStore::putSerialized(idb::Value value, std::optional<Key> key, bool noOverwrite, ExceptionState& es) {
  if (!checkUsable(*tx_, deleted_, true, es)) return nullptr;
  RefPtr<IDBTransaction> tx = tx_;
  RefPtr<idb::StoreData> data = data_;
  return tx_->enqueue(IDBRequest::Source(RefPtr<IDBObjectStore>(this)), [tx, data, value, key, noOverwrite](IDBRequest&) {
    return performPut(*tx, data, value, key, noOverwrite);
  });
}

RefPtr<IDBRequest> IDBObjectStore::put(const js::ScriptValue& value, const js::ScriptValue& key, ExceptionState& es) {
  return storeRecord(value, key, false, "put", es);
}
RefPtr<IDBRequest> IDBObjectStore::add(const js::ScriptValue& value, const js::ScriptValue& key, ExceptionState& es) {
  return storeRecord(value, key, true, "add", es);
}

// §4.7 delete().
RefPtr<IDBRequest> IDBObjectStore::delete_(const js::ScriptValue& query, ExceptionState& es) {
  if (!checkUsable(*tx_, deleted_, true, es)) return nullptr;
  js::Realm* realm = currentRealm();
  if (!realm) realm = currentRealm(*tx_);
  idb::script::QueryRange q;
  if (!realm || !idb::script::toKeyRange(*realm, query, true, q, es)) return nullptr;
  RefPtr<idb::StoreData> data = data_;
  RefPtr<IDBTransaction> tx = tx_;
  KeyRange range = q.range;
  return tx_->enqueue(IDBRequest::Source(RefPtr<IDBObjectStore>(this)), [tx, data, range](IDBRequest&) {
    data->removeRange(range, tx->undo());
    return IDBOutcome();
  });
}

RefPtr<IDBRequest> IDBObjectStore::clear(ExceptionState& es) {
  if (!checkUsable(*tx_, deleted_, true, es)) return nullptr;
  RefPtr<idb::StoreData> data = data_;
  RefPtr<IDBTransaction> tx = tx_;
  return tx_->enqueue(IDBRequest::Source(RefPtr<IDBObjectStore>(this)), [tx, data](IDBRequest&) {
    data->clear(tx->undo());
    return IDBOutcome();
  });
}

RefPtr<IDBRequest> IDBObjectStore::get(const js::ScriptValue& q, ExceptionState& es) {
  return placeQuery(*this, nullptr, Query::Get, q, std::nullopt, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBObjectStore::getKey(const js::ScriptValue& q, ExceptionState& es) {
  return placeQuery(*this, nullptr, Query::GetKey, q, std::nullopt, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBObjectStore::getAll(const js::ScriptValue& q, std::optional<uint32_t> count, ExceptionState& es) {
  return placeQuery(*this, nullptr, Query::GetAll, q, count, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBObjectStore::getAllKeys(const js::ScriptValue& q, std::optional<uint32_t> count, ExceptionState& es) {
  return placeQuery(*this, nullptr, Query::GetAllKeys, q, count, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBObjectStore::getAllRecords(const IDBGetAllOptions& options, ExceptionState& es) {
  return placeQuery(*this, nullptr, Query::GetAllRecords, js::ScriptValue(), std::nullopt, IDBCursorDirection::Next, &options, es);
}
RefPtr<IDBRequest> IDBObjectStore::count(const js::ScriptValue& q, ExceptionState& es) {
  return placeQuery(*this, nullptr, Query::Count, q, std::nullopt, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBObjectStore::openCursor(const js::ScriptValue& q, IDBCursorDirection d, ExceptionState& es) {
  return placeQuery(*this, nullptr, Query::OpenCursor, q, std::nullopt, d, nullptr, es);
}
RefPtr<IDBRequest> IDBObjectStore::openKeyCursor(const js::ScriptValue& q, IDBCursorDirection d, ExceptionState& es) {
  return placeQuery(*this, nullptr, Query::OpenKeyCursor, q, std::nullopt, d, nullptr, es);
}

// §4.7 index().
RefPtr<IDBIndex> IDBObjectStore::index(const String& name, ExceptionState& es) {
  if (deleted_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The object store has been deleted.");
    return nullptr;
  }
  if (tx_->isFinished()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The transaction has finished.");
    return nullptr;
  }
  idb::IndexData* data = data_->findIndex(name);
  if (!data) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The specified index was not found.");
    return nullptr;
  }
  return indexHandle(*data);
}

RefPtr<IDBIndex> IDBObjectStore::indexHandle(idb::IndexData& data) {
  for (auto& [d, handle] : indexes_)
    if (d.get() == &data) return handle;
  RefPtr<IDBIndex> handle = IDBIndex::create(RefPtr<IDBObjectStore>(this), RefPtr<idb::IndexData>(&data));
  indexes_.emplace_back(RefPtr<idb::IndexData>(&data), handle);
  return handle;
}

// §4.7 createIndex(): the index is filled from the existing records at once; a unique violation aborts the transaction.
RefPtr<IDBIndex> IDBObjectStore::createIndex(const String& name, const std::variant<String, std::vector<String>>& keyPath,
                                             const IDBIndexParameters& options, ExceptionState& es) {
  if (!versionChangeOnly(*tx_, es)) return nullptr;
  if (deleted_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The object store has been deleted.");
    return nullptr;
  }
  if (!tx_->isActive()) {
    es.throwDOMException(DOMExceptionCode::TransactionInactiveError, "The transaction is not active.");
    return nullptr;
  }
  if (data_->findIndex(name)) {
    es.throwDOMException(DOMExceptionCode::ConstraintError, "An index with the specified name already exists.");
    return nullptr;
  }
  idb::KeyPath path = std::holds_alternative<String>(keyPath) ? idb::KeyPath::ofString(std::get<String>(keyPath))
                                                              : idb::KeyPath::ofArray(std::get<std::vector<String>>(keyPath));
  if (!idb::isValidKeyPath(path)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The keyPath argument contains an invalid key path.");
    return nullptr;
  }
  if (path.kind == idb::KeyPath::Kind::Array && options.multiEntry) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError, "The keyPath argument was an array and the multiEntry option is true.");
    return nullptr;
  }
  auto index = makeRef<idb::IndexData>();
  index->name = name;
  index->keyPath = std::move(path);
  index->unique = options.unique;
  index->multiEntry = options.multiEntry;
  data_->addIndex(index, tx_->undo());
  if (js::Realm* realm = currentRealm(*tx_)) {
    for (const auto& [entry, value] : data_->records) {
      if (!value) continue;
      std::vector<Key> keys = extractIndexKeys(*realm, idb::script::deserialize(*realm, *value), *index);
      if (index->conflicts(keys, entry.key)) {
        tx_->abortInternal(DOMExceptionCode::ConstraintError, uniqueMessage(name));
        break;
      }
      index->setKeys(entry.key, std::move(keys));
    }
  }
  return indexHandle(*index);
}

void IDBObjectStore::deleteIndex(const String& name, ExceptionState& es) {
  if (!versionChangeOnly(*tx_, es)) return;
  if (deleted_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The object store has been deleted.");
    return;
  }
  if (!tx_->isActive()) {
    es.throwDOMException(DOMExceptionCode::TransactionInactiveError, "The transaction is not active.");
    return;
  }
  idb::IndexData* data = data_->findIndex(name);
  if (!data) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The specified index was not found.");
    return;
  }
  for (auto& [d, handle] : indexes_) {
    if (d.get() != data) continue;
    handle->markDeleted();
    tx_->undo()->push_back([handle = handle] { handle->markRestored(); });
  }
  data_->removeIndex(name, tx_->undo());
}

// --- IDBIndex ---------------------------------------------------------------------------------------------------------------

js::ScriptValue IDBIndex::keyPath() const {
  js::Realm* realm = currentRealm();
  if (!realm) return js::ScriptValue();
  return idb::script::fromKeyPath(*realm, data_->keyPath);
}

void IDBIndex::setName(const String& name, ExceptionState& es) {
  IDBTransaction& tx = *store_->transaction();
  if (!versionChangeOnly(tx, es)) return;
  if (deleted_ || store_->isDeleted()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The index or its object store has been deleted.");
    return;
  }
  if (!tx.isActive()) {
    es.throwDOMException(DOMExceptionCode::TransactionInactiveError, "The transaction is not active.");
    return;
  }
  if (name == data_->name) return;
  if (store_->data().findIndex(name)) {
    es.throwDOMException(DOMExceptionCode::ConstraintError, "An index with the specified name already exists.");
    return;
  }
  store_->data().renameIndex(*data_, name, tx.undo());
}

RefPtr<IDBRequest> IDBIndex::get(const js::ScriptValue& q, ExceptionState& es) {
  return placeQuery(*store_, this, Query::Get, q, std::nullopt, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBIndex::getKey(const js::ScriptValue& q, ExceptionState& es) {
  return placeQuery(*store_, this, Query::GetKey, q, std::nullopt, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBIndex::getAll(const js::ScriptValue& q, std::optional<uint32_t> count, ExceptionState& es) {
  return placeQuery(*store_, this, Query::GetAll, q, count, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBIndex::getAllKeys(const js::ScriptValue& q, std::optional<uint32_t> count, ExceptionState& es) {
  return placeQuery(*store_, this, Query::GetAllKeys, q, count, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBIndex::getAllRecords(const IDBGetAllOptions& options, ExceptionState& es) {
  return placeQuery(*store_, this, Query::GetAllRecords, js::ScriptValue(), std::nullopt, IDBCursorDirection::Next, &options, es);
}
RefPtr<IDBRequest> IDBIndex::count(const js::ScriptValue& q, ExceptionState& es) {
  return placeQuery(*store_, this, Query::Count, q, std::nullopt, IDBCursorDirection::Next, nullptr, es);
}
RefPtr<IDBRequest> IDBIndex::openCursor(const js::ScriptValue& q, IDBCursorDirection d, ExceptionState& es) {
  return placeQuery(*store_, this, Query::OpenCursor, q, std::nullopt, d, nullptr, es);
}
RefPtr<IDBRequest> IDBIndex::openKeyCursor(const js::ScriptValue& q, IDBCursorDirection d, ExceptionState& es) {
  return placeQuery(*store_, this, Query::OpenKeyCursor, q, std::nullopt, d, nullptr, es);
}

// --- IDBCursor ---------------------------------------------------------------------------------------------------------------

RefPtr<IDBCursor> IDBCursor::create(IDBObjectStore* store, IDBIndex* index, IDBCursorDirection direction, bool keyOnly,
                                    std::optional<KeyRange> range, RefPtr<IDBRequest> request) {
  RefPtr<IDBCursor> cursor = keyOnly ? makeRef<IDBCursor>() : RefPtr<IDBCursor>(makeRef<IDBCursorWithValue>());
  cursor->store_ = RefPtr<IDBObjectStore>(store);
  cursor->index_ = RefPtr<IDBIndex>(index);
  cursor->direction_ = direction;
  cursor->keyOnly_ = keyOnly;
  cursor->range_ = std::move(range);
  cursor->request_ = std::move(request);
  return cursor;
}

IDBCursor::~IDBCursor() = default;

std::variant<RefPtr<IDBObjectStore>, RefPtr<IDBIndex>> IDBCursor::source() const {
  if (index_) return index_;
  return store_;
}

const idb::Entries& IDBCursor::entries() const { return index_ ? index_->data().entries : store_->data().records; }

// §4.9 "iterate a cursor": `count` steps; the first honors the continue target.
bool IDBCursor::iterate(const Key* targetKey, const Key* targetPrimary, uint32_t count) {
  keyHandle_.clear();
  primaryHandle_.clear();
  valueHandle_.clear();
  keyCached_ = primaryCached_ = valueCached_ = false;
  const idb::Entries& e = entries();
  for (uint32_t i = 0; i < count; ++i) {
    auto it = idb::seek(e, toDirection(direction_), range_ ? &*range_ : nullptr, hasPosition_ ? &position_ : nullptr,
                        i == 0 ? targetKey : nullptr, i == 0 ? targetPrimary : nullptr);
    if (it == e.end()) {
      gotValue_ = false;
      return false;
    }
    position_ = it->first;
    hasPosition_ = true;
    value_ = keyOnly_ ? idb::Value() : (index_ ? store_->data().find(position_.primary) : it->second);
  }
  gotValue_ = true;
  return true;
}

namespace {
js::ScriptValue cachedKey(const Key& key, js::ValueHandle& handle, bool& cached, ScriptWrappable& owner) {
  if (cached) return handle.get();
  js::Realm* realm = currentRealm();
  if (!realm) return js::ScriptValue();
  js::ScriptValue v = idb::script::fromKey(*realm, key);
  if (v.isObject()) {
    handle.set(owner, v);
    cached = true;
  }
  return v;
}
}  // namespace

js::ScriptValue IDBCursor::key() const {
  if (!gotValue_) return js::ScriptValue::undefined();
  return cachedKey(position_.key, keyHandle_, keyCached_, const_cast<IDBCursor&>(*this));
}
js::ScriptValue IDBCursor::primaryKey() const {
  if (!gotValue_) return js::ScriptValue::undefined();
  return cachedKey(position_.primary, primaryHandle_, primaryCached_, const_cast<IDBCursor&>(*this));
}
js::ScriptValue IDBCursor::valueScript() const {
  if (!gotValue_ || !value_) return js::ScriptValue::undefined();
  if (valueCached_) return valueHandle_.get();
  js::Realm* realm = currentRealm();
  if (!realm) return js::ScriptValue();
  js::ScriptValue v = idb::script::deserialize(*realm, *value_);
  if (v.isObject()) {
    valueHandle_.set(const_cast<IDBCursor&>(*this), v);
    valueCached_ = true;
  }
  return v;
}

void IDBCursor::traceJS(JSTracer& tracer) const {
  keyHandle_.trace(tracer);
  primaryHandle_.trace(tracer);
  valueHandle_.trace(tracer);
  ScriptWrappable::traceJS(tracer);
}

// The checks shared by continue(), continuePrimaryKey() and advance() (§4.9), then the request is queued again.
void IDBCursor::step(uint32_t count, const Key* targetKey, const Key* targetPrimary, const char*, ExceptionState& es) {
  IDBTransaction& tx = *store_->transaction();
  if (!tx.isActive()) {
    es.throwDOMException(DOMExceptionCode::TransactionInactiveError, tx.isFinished() ? "The transaction has finished." : "The transaction is not active.");
    return;
  }
  if (store_->isDeleted() || (index_ && index_->isDeleted())) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The cursor's source or effective object store has been deleted.");
    return;
  }
  if (!gotValue_ || !request_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The cursor is being iterated or has iterated past its end.");
    return;
  }
  gotValue_ = false;
  RefPtr<IDBCursor> self(this);
  std::optional<Key> tk, tp;
  if (targetKey) tk = *targetKey;
  if (targetPrimary) tp = *targetPrimary;
  tx.enqueueExisting(request_, [self, count, tk, tp](IDBRequest&) {
    IDBOutcome out;
    if (self->iterate(tk ? &*tk : nullptr, tp ? &*tp : nullptr, count)) {
      out.result.kind = Result::Kind::Cursor;
      out.cursor = self;
    } else {
      out.result.kind = Result::Kind::Null;
    }
    return out;
  });
}

void IDBCursor::advance(uint32_t count, ExceptionState& es) {
  if (count == 0) {
    es.throwTypeError("A count argument with value 0 (zero) was supplied, must be greater than 0.");
    return;
  }
  step(count, nullptr, nullptr, "advance", es);
}

void IDBCursor::continue_(const js::ScriptValue& key, ExceptionState& es) {
  if (key.isEmpty() || key.isUndefined()) return step(1, nullptr, nullptr, "continue", es);
  js::Realm* realm = currentRealm();
  std::optional<Key> k = realm ? idb::script::toKey(*realm, key) : std::nullopt;
  if (!k) {
    es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
    return;
  }
  bool forward = direction_ == IDBCursorDirection::Next || direction_ == IDBCursorDirection::NextUnique;
  int c = idb::compare(*k, position_.key);
  if (gotValue_ && (forward ? c <= 0 : c >= 0)) {
    es.throwDOMException(DOMExceptionCode::DataError, forward ? "The parameter is less than or equal to this cursor's position."
                                                             : "The parameter is greater than or equal to this cursor's position.");
    return;
  }
  step(1, &*k, nullptr, "continue", es);
}

void IDBCursor::continuePrimaryKey(const js::ScriptValue& key, const js::ScriptValue& primaryKey, ExceptionState& es) {
  if (!index_) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError, "The cursor's source is not an index.");
    return;
  }
  if (direction_ == IDBCursorDirection::NextUnique || direction_ == IDBCursorDirection::PrevUnique) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError, "The cursor's direction is not 'next' or 'prev'.");
    return;
  }
  js::Realm* realm = currentRealm();
  std::optional<Key> k = realm ? idb::script::toKey(*realm, key) : std::nullopt;
  std::optional<Key> p = realm ? idb::script::toKey(*realm, primaryKey) : std::nullopt;
  if (!k || !p) {
    es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
    return;
  }
  bool forward = direction_ == IDBCursorDirection::Next;
  int c = idb::compare(*k, position_.key);
  if (gotValue_ && (forward ? (c < 0 || (c == 0 && idb::compare(*p, position_.primary) <= 0))
                            : (c > 0 || (c == 0 && idb::compare(*p, position_.primary) >= 0)))) {
    es.throwDOMException(DOMExceptionCode::DataError, "The parameters are not beyond this cursor's position.");
    return;
  }
  step(1, &*k, &*p, "continuePrimaryKey", es);
}

// §4.9 update(): a put of the cursor's primary key; in-line key stores need the value's key to agree.
RefPtr<IDBRequest> IDBCursor::update(const js::ScriptValue& value, ExceptionState& es) {
  IDBTransaction& tx = *store_->transaction();
  if (!checkUsable(tx, store_->isDeleted() || (index_ && index_->isDeleted()), true, es, "The cursor's source or effective object store has been deleted."))
    return nullptr;
  if (!gotValue_ || keyOnly_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, keyOnly_ ? "The cursor is a key cursor." : "The cursor is being iterated or has iterated past its end.");
    return nullptr;
  }
  js::Realm* realm = currentRealm();
  if (!realm) realm = currentRealm(tx);
  if (!realm) return nullptr;
  idb::Value clone = idb::script::serialize(*realm, value, es);
  if (!clone) return nullptr;
  idb::StoreData& store = store_->data();
  if (store.usesInlineKeys()) {
    js::ScriptValue cloned = idb::script::deserialize(*realm, *clone);
    idb::script::Extracted ex = idb::script::extractKey(*realm, cloned, store.keyPath);
    if (ex.status != idb::script::Extracted::Status::Ok || idb::compare(ex.key, position_.primary) != 0) {
      es.throwDOMException(DOMExceptionCode::DataError,
                           "The effective object store of this cursor uses in-line keys and evaluating the key path of the value parameter results in a different value than the cursor's effective key.");
      return nullptr;
    }
  }
  RefPtr<IDBTransaction> txRef(&tx);
  RefPtr<idb::StoreData> data(&store);
  std::optional<Key> primary = position_.primary;
  return tx.enqueue(IDBRequest::Source(RefPtr<IDBCursor>(this)), [txRef, data, clone, primary](IDBRequest&) {
    return performPut(*txRef, data, clone, primary, false);
  });
}

RefPtr<IDBRequest> IDBCursor::delete_(ExceptionState& es) {
  IDBTransaction& tx = *store_->transaction();
  if (!checkUsable(tx, store_->isDeleted() || (index_ && index_->isDeleted()), true, es, "The cursor's source or effective object store has been deleted."))
    return nullptr;
  if (!gotValue_ || keyOnly_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, keyOnly_ ? "The cursor is a key cursor." : "The cursor is being iterated or has iterated past its end.");
    return nullptr;
  }
  RefPtr<IDBTransaction> txRef(&tx);
  RefPtr<idb::StoreData> data(&store_->data());
  KeyRange range = KeyRange::only(position_.primary);
  return tx.enqueue(IDBRequest::Source(RefPtr<IDBCursor>(this)), [txRef, data, range](IDBRequest&) {
    data->removeRange(range, txRef->undo());
    return IDBOutcome();
  });
}

// --- IDBRecord ---------------------------------------------------------------------------------------------------------------

RefPtr<IDBRecord> IDBRecord::create(const js::ScriptValue& key, const js::ScriptValue& primaryKey, const js::ScriptValue& value) {
  auto record = makeRef<IDBRecord>();
  record->key_.set(*record, key);
  record->primaryKey_.set(*record, primaryKey);
  record->value_.set(*record, value);
  return record;
}

void IDBRecord::traceJS(JSTracer& tracer) const {
  key_.trace(tracer);
  primaryKey_.trace(tracer);
  value_.trace(tracer);
  ScriptWrappable::traceJS(tracer);
}

}  // namespace web::webapi
