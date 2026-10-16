// IndexedDB 3: an in-memory engine per storage key. Owner after wave 0: webapi-storage-idb.
// Wave 0: the interfaces are declared; open()/deleteDatabase() return requests that never fire, databases()
// resolves with an empty list, cmp() compares numbers and strings only.
#pragma once

#include "webapi/webapi_types.h"

namespace web::webapi {

class IDBDatabase;
class IDBTransaction;
class IDBObjectStore;
class IDBIndex;

enum class IDBRequestReadyState : uint8_t { Pending, Done };
enum class IDBTransactionMode : uint8_t { ReadOnly, ReadWrite, VersionChange };
enum class IDBTransactionDurability : uint8_t { Default, Strict, Relaxed };
enum class IDBCursorDirection : uint8_t { Next, NextUnique, Prev, PrevUnique };

class IDBRequest : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBRequest> create(dom::ExecutionContext& context) { return adoptRef(new IDBRequest(context)); }
  js::ScriptValue result(ExceptionState&) const { return result_.get(); }
  dom::Event* error(ExceptionState&) const { return nullptr; }  // DOMException? in IDL; owner stores it
  ScriptWrappable* source() const { return nullptr; }
  IDBTransaction* transaction() const { return nullptr; }
  IDBRequestReadyState readyState() const { return readyState_; }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return readyState_ == IDBRequestReadyState::Pending && hasAnyEventListeners(); }
  void traceJS(JSTracer& tracer) const override {
    result_.trace(tracer);
    dom::EventTarget::traceJS(tracer);
  }

 protected:
  explicit IDBRequest(dom::ExecutionContext& context) : context_(&context) {}
  dom::ExecutionContext* context_;
  js::ValueHandle result_;
  IDBRequestReadyState readyState_ = IDBRequestReadyState::Pending;
};

class IDBOpenDBRequest final : public IDBRequest {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBOpenDBRequest> create(dom::ExecutionContext& context) { return adoptRef(new IDBOpenDBRequest(context)); }

 private:
  using IDBRequest::IDBRequest;
};

struct IDBDatabaseInfo {
  String name;
  uint64_t version = 0;
};

class IDBFactory final : public RefCounted<IDBFactory>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBFactory> create(dom::ExecutionContext& context);
  RefPtr<IDBOpenDBRequest> open(const String& name, std::optional<uint64_t> version, ExceptionState&);
  RefPtr<IDBOpenDBRequest> deleteDatabase(const String& name, ExceptionState&);
  RefPtr<Promise> databases();  // sequence<IDBDatabaseInfo>
  // IndexedDB §2.9 key comparison (numbers < dates < strings < binary < arrays); -1, 0 or 1.
  short cmp(const js::ScriptValue& first, const js::ScriptValue& second, ExceptionState&);

 private:
  dom::ExecutionContext* context_ = nullptr;
};

// WindowOrWorkerGlobalScope.indexedDB (one factory per context).
RefPtr<IDBFactory> indexedDB(dom::ExecutionContext&);

class IDBDatabase final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  String name() const { return name_; }
  uint64_t version() const { return version_; }
  std::vector<String> objectStoreNames() const { return {}; }  // DOMStringList
  RefPtr<IDBTransaction> transaction(const std::vector<String>& storeNames, IDBTransactionMode, ExceptionState&);
  void close() {}
  RefPtr<IDBObjectStore> createObjectStore(const String& name, ExceptionState&);
  void deleteObjectStore(const String& name, ExceptionState&);
  bool mayHavePendingActivity() const override { return true; }

 private:
  String name_;
  uint64_t version_ = 0;
};

class IDBTransaction final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  std::vector<String> objectStoreNames() const { return {}; }
  IDBTransactionMode mode() const { return mode_; }
  IDBTransactionDurability durability() const { return IDBTransactionDurability::Default; }
  IDBDatabase* db() const { return nullptr; }
  RefPtr<IDBObjectStore> objectStore(const String& name, ExceptionState&);
  void commit(ExceptionState&) {}
  void abort(ExceptionState&) {}
  bool mayHavePendingActivity() const override { return true; }

 private:
  IDBTransactionMode mode_ = IDBTransactionMode::ReadOnly;
};

class IDBKeyRange final : public RefCounted<IDBKeyRange>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBKeyRange> only(const js::ScriptValue& value, ExceptionState&);
  static RefPtr<IDBKeyRange> lowerBound(const js::ScriptValue& lower, bool open, ExceptionState&);
  static RefPtr<IDBKeyRange> upperBound(const js::ScriptValue& upper, bool open, ExceptionState&);
  static RefPtr<IDBKeyRange> bound(const js::ScriptValue& lower, const js::ScriptValue& upper, bool lowerOpen,
                                   bool upperOpen, ExceptionState&);
  js::ScriptValue lower() const { return js::ScriptValue(); }
  js::ScriptValue upper() const { return js::ScriptValue(); }
  bool lowerOpen() const { return lowerOpen_; }
  bool upperOpen() const { return upperOpen_; }
  bool includes(const js::ScriptValue& key, ExceptionState&) const { return false; }

 private:
  bool lowerOpen_ = false, upperOpen_ = false;
};

class IDBObjectStore final : public RefCounted<IDBObjectStore>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  String name() const { return name_; }
  bool autoIncrement() const { return false; }
  RefPtr<IDBRequest> put(const js::ScriptValue& value, const js::ScriptValue& key, ExceptionState&);
  RefPtr<IDBRequest> add(const js::ScriptValue& value, const js::ScriptValue& key, ExceptionState&);
  RefPtr<IDBRequest> remove(const js::ScriptValue& query, ExceptionState&);  // IDL delete()
  RefPtr<IDBRequest> clear(ExceptionState&);
  RefPtr<IDBRequest> get(const js::ScriptValue& query, ExceptionState&);
  RefPtr<IDBRequest> getAll(const js::ScriptValue& query, std::optional<uint32_t> count, ExceptionState&);
  RefPtr<IDBRequest> count(const js::ScriptValue& query, ExceptionState&);
  RefPtr<IDBRequest> openCursor(const js::ScriptValue& query, IDBCursorDirection, ExceptionState&);
  RefPtr<IDBIndex> index(const String& name, ExceptionState&);
  RefPtr<IDBIndex> createIndex(const String& name, const String& keyPath, bool unique, bool multiEntry, ExceptionState&);
  void deleteIndex(const String& name, ExceptionState&);

 private:
  RefPtr<IDBRequest> notFound(ExceptionState&);
  String name_;
};

class IDBIndex final : public RefCounted<IDBIndex>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  String name() const { return name_; }
  bool unique() const { return false; }
  bool multiEntry() const { return false; }

 private:
  String name_;
};

class IDBCursor : public RefCounted<IDBCursor>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  IDBCursorDirection direction() const { return IDBCursorDirection::Next; }
  js::ScriptValue key() const { return js::ScriptValue(); }
  js::ScriptValue primaryKey() const { return js::ScriptValue(); }
  void advance(uint32_t count, ExceptionState&) {}
  void continueCursor(const js::ScriptValue& key, ExceptionState&) {}  // IDL continue()
};

class IDBCursorWithValue final : public IDBCursor {
  DEFINE_WRAPPERTYPEINFO();

 public:
  js::ScriptValue value() const { return js::ScriptValue(); }
};

}  // namespace web::webapi
