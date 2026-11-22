// The IndexedDB data model without any JavaScript: object stores, indexes, the databases that own them and the cursor
// walk over their ordered entries (IndexedDB 3 §2). Values are structured-serialized (js::SerializedScriptValue), keys
// are idb::Key, and everything that needs a JS value (key path evaluation, key generation injection) is done by the
// caller, which hands this layer the finished index keys. Every mutation can append an undo step to a transaction's
// undo log, which is how an aborted transaction restores the database (§3.4.4). Owner: webapi-storage-idb.
#pragma once

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include "base/ref_counted.h"
#include "js/structured_clone.h"
#include "webapi/indexeddb/idb_key.h"

namespace web::webapi {
class IDBDatabase;
class IDBTransaction;
}  // namespace web::webapi

namespace web::webapi::idb {

using Value = RefPtr<js::SerializedScriptValue>;
using UndoLog = std::vector<std::function<void()>>;

// One ordered entry: an object store record (key == primary) or an index record (index key, then the primary key).
struct EntryKey {
  Key key, primary;
};
struct EntryLess {
  bool operator()(const EntryKey& a, const EntryKey& b) const {
    if (int c = compare(a.key, b.key)) return c < 0;
    return compare(a.primary, b.primary) < 0;
  }
};
using Entries = std::map<EntryKey, Value, EntryLess>;  // index entries carry a null value

enum class Direction : uint8_t { Next, NextUnique, Prev, PrevUnique };

// §4.9 "iterate a cursor": the first entry of `entries` after `position` (null: before the first entry, or after the
// last for Prev directions) that lies in `range`, at or beyond the seek target. `targetKey` is continue(key),
// `targetPrimary` continuePrimaryKey's second argument. Returns entries.end() when the walk is over. NextUnique and
// PrevUnique visit the first entry (lowest primary key) of every distinct key.
Entries::const_iterator seek(const Entries& entries, Direction direction, const KeyRange* range, const EntryKey* position,
                             const Key* targetKey = nullptr, const Key* targetPrimary = nullptr);
// The entries of `range` in key order; used by get/getAll/count/delete (Next direction, no position).
Entries::const_iterator firstInRange(const Entries& entries, const KeyRange* range);
inline bool withinUpper(const KeyRange* range, const Key& key) {
  if (!range || !range->upper) return true;
  int c = compare(key, *range->upper);
  return c < 0 || (c == 0 && !range->upperOpen);
}

// The outcome of one request before it becomes a JS value (§4 "result" of an IDBRequest); the JS conversion is
// idb::script::toScript. Cursor results carry the cursor object separately.
struct Result {
  enum class Kind : uint8_t { Undefined, Null, Key, Value, Number, Keys, Values, Records, Cursor };
  struct Record {
    Key key, primary;
    Value value;
  };
  Kind kind = Kind::Undefined;
  Key key;
  Value value;
  double number = 0;
  std::vector<Key> keys;
  std::vector<Value> values;
  std::vector<Record> records;
};

class IndexData final : public RefCounted<IndexData> {
 public:
  String name;
  KeyPath keyPath;
  bool unique = false, multiEntry = false;
  Entries entries;                                      // (index key, primary key) -> null
  std::map<Key, std::vector<Key>, KeyLess> keysOf;      // primary key -> its index keys (what deletion removes)

  // §2.6: a unique index refuses a key that another record already holds.
  bool conflicts(const std::vector<Key>& keys, const Key& primary) const;
  // Replaces the index keys of `primary` (an empty list removes the record from the index).
  void setKeys(const Key& primary, std::vector<Key> keys);
  std::vector<Key> keysFor(const Key& primary) const;
};

class StoreData final : public RefCounted<StoreData> {
 public:
  static constexpr double kMaxGeneratorValue = 9007199254740992.0;  // 2^53
  String name;
  KeyPath keyPath;
  bool autoIncrement = false;
  double generator = 1;                  // §2.7 "current number"
  Entries records;                       // key == primary
  std::vector<RefPtr<IndexData>> indexes;  // sorted by name (UTF-16 code units)

  bool usesInlineKeys() const { return !keyPath.isNull(); }
  IndexData* findIndex(const String& name) const;
  void addIndex(RefPtr<IndexData> index, UndoLog* undo);
  void removeIndex(const String& name, UndoLog* undo);
  void renameIndex(IndexData& index, const String& newName, UndoLog* undo);

  Value find(const Key& key) const;
  bool contains(const Key& key) const { return records.count({key, key}) != 0; }
  // §2.7 "generate a key": false when the generator is exhausted.
  bool generateKey(Key& out, UndoLog* undo);
  // §2.7 "possibly update the key generator" for an explicit numeric key.
  void updateGenerator(const Key& key, UndoLog* undo);
  // §3.4.7 "store a record": `indexKeys[i]` are the keys of indexes[i] for this value (already unique-checked).
  void put(const Key& primary, Value value, const std::vector<std::vector<Key>>& indexKeys, UndoLog* undo);
  // §3.4.8 "delete records from an object store": the number of records removed.
  size_t removeRange(const KeyRange& range, UndoLog* undo);
  void clear(UndoLog* undo);
};

// A database (§2.4): name, version and object stores; the connections and transactions bookkeeping of the front end
// hangs off it (the pointers are owned by the connection and transaction objects, which unregister themselves).
class Database final : public RefCounted<Database> {
 public:
  String name;
  uint64_t version = 0;
  bool deleted = false;
  std::vector<RefPtr<StoreData>> stores;  // sorted by name
  std::vector<IDBDatabase*> connections;
  std::vector<IDBTransaction*> transactions;  // unfinished, in creation order
  std::deque<std::function<void()>> jobs;     // the connection queue (§2.4): open and delete requests in order
  bool busy = false;                          // a job is running
  const void* busyOwner = nullptr;            // the IDBContext whose job it is (released when that context dies)
  std::function<void()> onConnectionsChanged;  // the running job waits for connections to close

  StoreData* findStore(const String& name) const;
  void addStore(RefPtr<StoreData> store, UndoLog* undo);
  void removeStore(const String& name, UndoLog* undo);
  void renameStore(StoreData& store, const String& newName, UndoLog* undo);
};

// The databases of one storage key (owned by the Page's StorageNamespace).
class Registry final : public RefCounted<Registry> {
 public:
  RefPtr<Database> find(const String& name) const;
  RefPtr<Database> findOrCreate(const String& name);
  void remove(const String& name);
  std::vector<RefPtr<Database>> all() const;

 private:
  std::map<std::u16string, RefPtr<Database>> databases_;
};

}  // namespace web::webapi::idb
