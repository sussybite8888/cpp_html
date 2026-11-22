// IndexedDB 3: the interfaces (IDBFactory, IDBDatabase, IDBTransaction, IDBObjectStore, IDBIndex, IDBCursor,
// IDBKeyRange, IDBRequest, IDBVersionChangeEvent) over the in-memory engine of idb_store.h. One idb::Registry of
// databases exists per storage key and Page (StorageNamespace); values are structured-serialized, requests run in order
// inside their transaction as tasks of the opening context's event loop, and an aborted transaction undoes its changes.
// Owner: webapi-storage-idb.
//
// Deliberate deviations from the specification, each also in the package report:
//  * objectStoreNames / indexNames are frozen arrays with item() and contains(), not DOMStringList objects (that class
//    lives in browser, which webapi cannot depend on).
//  * An exception thrown by an event handler does not abort the transaction (the script host reports it and returns
//    nothing the engine could see).
#pragma once

#include <deque>
#include <functional>

#include "base/event_loop.h"
#include "dom/event.h"
#include "dom/events/event_support.h"
#include "dom/execution_context.h"
#include "html/event_handlers.h"
#include "webapi/indexeddb/idb_store.h"
#include "webapi/webapi_types.h"

#if CPP_HTML_ENABLE_JS
#include "js/exceptions.h"
#endif

namespace web::webapi {

class IDBCursor;
class IDBDatabase;
class IDBFactory;
class IDBIndex;
class IDBObjectStore;
class IDBRequest;
class IDBTransaction;

enum class IDBRequestReadyState : uint8_t { Pending, Done };
enum class IDBTransactionMode : uint8_t { ReadOnly, ReadWrite, VersionChange };
enum class IDBTransactionDurability : uint8_t { Default, Strict, Relaxed };
enum class IDBCursorDirection : uint8_t { Next, NextUnique, Prev, PrevUnique };
enum class IDBQuery : uint8_t { Get, GetKey, GetAll, GetAllKeys, GetAllRecords, Count, OpenCursor, OpenKeyCursor };

// --- dictionaries -------------------------------------------------------------------------------------------------
struct IDBVersionChangeEventInit : dom::EventInit {
  uint64_t oldVersion = 0;
  std::optional<uint64_t> newVersion;
};
struct IDBDatabaseInfo {
  String name;
  uint64_t version = 0;
};
struct IDBTransactionOptions {
  IDBTransactionDurability durability = IDBTransactionDurability::Default;
};
struct IDBObjectStoreParameters {
  std::optional<std::variant<String, std::vector<String>>> keyPath;
  bool autoIncrement = false;
};
struct IDBIndexParameters {
  bool unique = false;
  bool multiEntry = false;
};
struct IDBGetAllOptions {
  js::ScriptValue query = js::ScriptValue::null();
  std::optional<uint32_t> count;
  IDBCursorDirection direction = IDBCursorDirection::Next;
};

// §4.1 IDBVersionChangeEvent.
class IDBVersionChangeEvent final : public dom::Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using Init = IDBVersionChangeEventInit;
  IDBVersionChangeEvent(const AtomicString& type, const Init& init)
      : Event(type, init), oldVersion_(init.oldVersion), newVersion_(init.newVersion) {}
  // The IDL constructor: an event made by script is untrusted.
  static RefPtr<IDBVersionChangeEvent> create(dom::ExecutionContext&, const String& type, const Init& init, ExceptionState&) {
    auto event = makeRef<IDBVersionChangeEvent>(AtomicString(type), init);
    event->setTrusted(false);
    return event;
  }
  static RefPtr<IDBVersionChangeEvent> make(const char* type, uint64_t oldVersion, std::optional<uint64_t> newVersion) {
    Init init;
    init.oldVersion = oldVersion;
    init.newVersion = newVersion;
    return makeRef<IDBVersionChangeEvent>(AtomicString(type), init);
  }
  uint64_t oldVersion() const { return oldVersion_; }
  std::optional<uint64_t> newVersion() const { return newVersion_; }
  const char* interfaceName() const override { return "IDBVersionChangeEvent"; }

 private:
  uint64_t oldVersion_;
  std::optional<uint64_t> newVersion_;
};

// The execution context an IndexedDB object lives in: a handle that goes null when the context is destroyed, so no
// object ever touches a freed context, plus the databases of the context's storage key.
class IDBContext final : public RefCounted<IDBContext>, public dom::ContextDestroyedObserver {
 public:
  static RefPtr<IDBContext> create(dom::ExecutionContext&);
  ~IDBContext() override;
  dom::ExecutionContext* get() const { return context_; }
  RefPtr<idb::Registry> registry() const { return registry_; }
  // Queues `task` on the context's loop (a task of its group, so a destroyed context drops it); false without a context.
  bool post(std::function<void()> task);
  void contextDestroyed(dom::ExecutionContext&) override;
  // Connections open in this context are closed (forced) when it is destroyed.
  void addConnection(IDBDatabase* connection) { connections_.push_back(connection); }
  void removeConnection(IDBDatabase* connection) { std::erase(connections_, connection); }

 private:
  explicit IDBContext(dom::ExecutionContext&);
  dom::ExecutionContext* context_;
  RefPtr<idb::Registry> registry_;
  std::vector<IDBDatabase*> connections_;
};

// Event handler IDL attributes of an EventTarget of this area.
class IDBEventTarget : public dom::EventTarget {
 public:
  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }
  void traceJS(JSTracer& tracer) const override;

 protected:
  IDBEventTarget() = default;

 private:
  html::EventHandlerMap handlers_;
};

// What a request's operation produced (or why it failed).
struct IDBOutcome {
  bool ok = true;
  idb::Result result;
  RefPtr<IDBCursor> cursor;  // Result::Kind::Cursor
  DOMExceptionCode code = DOMExceptionCode::None;
  String message;
  static IDBOutcome fail(DOMExceptionCode code, String message) {
    IDBOutcome o;
    o.ok = false;
    o.code = code;
    o.message = std::move(message);
    return o;
  }
};

// §4.2 IDBRequest.
class IDBRequest : public IDBEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using Source = std::variant<std::monostate, RefPtr<IDBObjectStore>, RefPtr<IDBIndex>, RefPtr<IDBCursor>>;
  static RefPtr<IDBRequest> create(RefPtr<IDBContext> context, Source source, RefPtr<IDBTransaction> transaction) {
    RefPtr<IDBRequest> r = adoptRef(new IDBRequest(std::move(context)));
    r->source_ = std::move(source);
    r->transaction_ = std::move(transaction);
    return r;
  }
  ~IDBRequest() override;

  js::ScriptValue result(ExceptionState&);
#if CPP_HTML_ENABLE_JS
  RefPtr<js::DOMException> error(ExceptionState&);
#endif
  std::optional<std::variant<RefPtr<IDBObjectStore>, RefPtr<IDBIndex>, RefPtr<IDBCursor>>> source() const;
  RefPtr<IDBTransaction> transaction() const { return transaction_; }
  IDBRequestReadyState readyState() const { return readyState_; }
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(success)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(error)

  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return readyState_ == IDBRequestReadyState::Pending && hasAnyEventListeners(); }
  dom::EventTarget* eventParent(dom::Event&) override;
  void traceJS(JSTracer& tracer) const override;

  // C++ view for tests and the engine.
  const idb::Result& resultData() const { return result_; }
  DOMExceptionCode errorCode() const { return errorCode_; }
  const String& errorMessage() const { return errorMessage_; }
  IDBCursor* cursorResult() const { return cursor_.get(); }

 protected:
  explicit IDBRequest(RefPtr<IDBContext> context) : context_(std::move(context)) {}
  friend class IDBTransaction;
  friend class IDBFactory;
  friend class IDBDatabase;
  friend class IDBCursor;
  void setPending();                      // continue()/advance() reuse the request
  void setSuccess(IDBOutcome&);           // result is available, readyState done
  void setError(DOMExceptionCode, String);
  RefPtr<IDBContext> context_;
  Source source_;
  RefPtr<IDBTransaction> transaction_;
  IDBRequestReadyState readyState_ = IDBRequestReadyState::Pending;
  idb::Result result_;
  js::ValueHandle jsResult_;
  bool resultConverted_ = false;
  RefPtr<IDBCursor> cursor_;  // only while no JS value holds the cursor (scripting off)
  DOMExceptionCode errorCode_ = DOMExceptionCode::None;
  String errorMessage_;
#if CPP_HTML_ENABLE_JS
  RefPtr<js::DOMException> errorObject_;
#endif
};

// §4.3 IDBOpenDBRequest.
class IDBOpenDBRequest final : public IDBRequest {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBOpenDBRequest> create(RefPtr<IDBContext> context) { return adoptRef(new IDBOpenDBRequest(std::move(context))); }
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(blocked)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(upgradeneeded)
  void traceJS(JSTracer& tracer) const override;
  // The result (a connection, or undefined) as a JS value; a connection is kept by the request until it is delivered.
  void setConnection(RefPtr<IDBDatabase> connection);
  IDBDatabase* connection() const { return connection_.get(); }
  void fail(DOMExceptionCode code, String message);  // result undefined, error set, readyState done
  void markDone(bool done) { readyState_ = done ? IDBRequestReadyState::Done : IDBRequestReadyState::Pending; }
  void setTransaction(RefPtr<IDBTransaction> tx) { transaction_ = std::move(tx); }

 private:
  explicit IDBOpenDBRequest(RefPtr<IDBContext> context) : IDBRequest(std::move(context)) {}
  RefPtr<IDBDatabase> connection_;
  friend class IDBFactory;
};

// §4.4 IDBFactory.
class IDBFactory final : public RefCounted<IDBFactory>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBFactory> create(dom::ExecutionContext& context);
  RefPtr<IDBOpenDBRequest> open(const String& name, std::optional<uint64_t> version, ExceptionState&);
  RefPtr<IDBOpenDBRequest> deleteDatabase(const String& name, ExceptionState&);
  RefPtr<Promise> databases();  // sequence<IDBDatabaseInfo>
  // §2.8 compare two keys; DataError for an invalid key.
  int16_t cmp(const js::ScriptValue& first, const js::ScriptValue& second, ExceptionState&);

 private:
  bool allowed(ExceptionState&, const char* method) const;
  void pump(const RefPtr<idb::Database>& db);
  void runOpen(RefPtr<idb::Database> db, RefPtr<IDBOpenDBRequest> request, std::optional<uint64_t> version);
  void runDelete(RefPtr<idb::Database> db, RefPtr<IDBOpenDBRequest> request);
  RefPtr<IDBContext> context_;
};
// WindowOrWorkerGlobalScope.indexedDB.
RefPtr<IDBFactory> indexedDB(dom::ExecutionContext&);

// §4.5 IDBDatabase: a connection.
class IDBDatabase final : public IDBEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBDatabase> create(RefPtr<IDBContext> context, RefPtr<idb::Database> data);
  ~IDBDatabase() override;
  String name() const { return data_->name; }
  uint64_t version() const { return version_; }
  std::vector<String> objectStoreNames() const;
  RefPtr<IDBTransaction> transaction(const std::variant<String, std::vector<String>>& storeNames, IDBTransactionMode mode,
                                     const IDBTransactionOptions& options, ExceptionState&);
  void close();
  RefPtr<IDBObjectStore> createObjectStore(const String& name, const IDBObjectStoreParameters& options, ExceptionState&);
  void deleteObjectStore(const String& name, ExceptionState&);
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(abort)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(close)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(error)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(versionchange)
  bool mayHavePendingActivity() const override { return true; }
  // Like Blink: an open connection nobody can observe any more (no listeners, no references) is collectable, and its
  // destructor closes it, so an abandoned connection never blocks a version change.
  bool hasPendingActivity() const override { return !closed_ && hasAnyEventListeners(); }

  // Engine side.
  idb::Database& data() const { return *data_; }
  IDBContext& context() const { return *context_; }
  bool isClosePending() const { return closePending_; }
  bool isClosed() const { return closed_; }
  IDBTransaction* upgradeTransaction() const { return upgradeTransaction_.get(); }
  void setUpgradeTransaction(RefPtr<IDBTransaction> tx) { upgradeTransaction_ = std::move(tx); }
  // §5.6 "close a database connection": closing finishes once its transactions have.
  void closeConnection(bool forced);
  void transactionFinished(IDBTransaction&);
  void addTransaction(IDBTransaction&);
  void fireVersionChange(uint64_t oldVersion, std::optional<uint64_t> newVersion);
  void setVersion(uint64_t v) { version_ = v; }

 private:
  IDBDatabase(RefPtr<IDBContext> context, RefPtr<idb::Database> data);
  void finishClose();
  RefPtr<IDBContext> context_;
  RefPtr<idb::Database> data_;
  uint64_t version_ = 0;
  bool closePending_ = false, closed_ = false;
  RefPtr<IDBTransaction> upgradeTransaction_;  // while the version change transaction runs
  std::vector<IDBTransaction*> transactions_;  // unfinished
};

// §4.6 IDBTransaction.
class IDBTransaction final : public IDBEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class State : uint8_t { Active, Inactive, Committing, Finished };
  using Operation = std::function<IDBOutcome(IDBRequest&)>;
  static RefPtr<IDBTransaction> create(RefPtr<IDBDatabase> db, std::vector<RefPtr<idb::StoreData>> scope, IDBTransactionMode mode,
                                       IDBTransactionDurability durability);
  ~IDBTransaction() override;

  std::vector<String> objectStoreNames() const;
  IDBTransactionMode mode() const { return mode_; }
  IDBTransactionDurability durability() const { return durability_; }
  RefPtr<IDBDatabase> db() const { return db_; }
#if CPP_HTML_ENABLE_JS
  RefPtr<js::DOMException> error();
#endif
  RefPtr<IDBObjectStore> objectStore(const String& name, ExceptionState&);
  void commit(ExceptionState&);
  void abort(ExceptionState&);
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(abort)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(complete)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(error)
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return state_ != State::Finished; }
  dom::EventTarget* eventParent(dom::Event&) override;
  void traceJS(JSTracer& tracer) const override;

  // Engine side.
  State state() const { return state_; }
  bool isActive() const { return state_ == State::Active; }
  bool isFinished() const { return state_ == State::Finished || state_ == State::Committing; }
  bool isWritable() const { return mode_ != IDBTransactionMode::ReadOnly; }
  bool isVersionChange() const { return mode_ == IDBTransactionMode::VersionChange; }
  bool inScope(const idb::StoreData& store) const;
  const std::vector<RefPtr<idb::StoreData>>& scope() const { return scope_; }
  void addToScope(RefPtr<idb::StoreData> store) { scope_.push_back(std::move(store)); }
  idb::UndoLog* undo() { return &undo_; }
  IDBContext& context() const { return db_->context(); }
  DOMExceptionCode errorCode() const { return errorCode_; }
  const String& errorMessage() const { return errorMessage_; }
  // Places a request in the transaction's queue; the transaction must be active (the caller checked).
  RefPtr<IDBRequest> enqueue(IDBRequest::Source source, Operation op);
  void enqueueExisting(RefPtr<IDBRequest> request, Operation op);  // continue()/advance(): the same request again
  void start();  // the scheduler lets it run
  void setActive() { if (state_ == State::Inactive) state_ = State::Active; }
  void deactivate();  // after script ran: inactive, and commit when nothing is left to do
  void abortInternal(DOMExceptionCode code, String message);
  void onFinished(std::function<void(bool aborted)> callback) { finished_ = std::move(callback); }
  RefPtr<IDBObjectStore> handleFor(idb::StoreData&);
  void releaseHandles();
  bool hasStarted() const { return started_; }
  void creationDone();  // schedules the end of the task that created the transaction

 private:
  IDBTransaction(RefPtr<IDBDatabase> db, std::vector<RefPtr<idb::StoreData>> scope, IDBTransactionMode mode, IDBTransactionDurability durability);
  struct Pending {
    RefPtr<IDBRequest> request;
    Operation op;
  };
  void scheduleProcess();
  void process();
  void deliver(IDBRequest& request, IDBOutcome outcome);
  void maybeCommit();
  void finish(bool committed);
  RefPtr<IDBDatabase> db_;
  std::vector<RefPtr<idb::StoreData>> scope_;
  IDBTransactionMode mode_;
  IDBTransactionDurability durability_;
  State state_ = State::Active;
  bool started_ = false, processing_ = false, commitRequested_ = false;
  std::deque<Pending> queue_;
  idb::UndoLog undo_;
  DOMExceptionCode errorCode_ = DOMExceptionCode::None;
  String errorMessage_;
#if CPP_HTML_ENABLE_JS
  RefPtr<js::DOMException> errorObject_;
#endif
  std::vector<std::pair<RefPtr<idb::StoreData>, RefPtr<IDBObjectStore>>> handles_;
  std::function<void(bool)> finished_;
};

// §4.7 IDBObjectStore.
class IDBObjectStore final : public RefCounted<IDBObjectStore>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBObjectStore> create(RefPtr<IDBTransaction> tx, RefPtr<idb::StoreData> data) {
    auto store = makeRef<IDBObjectStore>();
    store->tx_ = std::move(tx);
    store->data_ = std::move(data);
    return store;
  }
  String name() const { return data_->name; }
  void setName(const String&, ExceptionState&);
  js::ScriptValue keyPath() const;
  std::vector<String> indexNames() const;
  RefPtr<IDBTransaction> transaction() const { return tx_; }
  bool autoIncrement() const { return data_->autoIncrement; }
  RefPtr<IDBRequest> put(const js::ScriptValue& value, const js::ScriptValue& key, ExceptionState&);
  RefPtr<IDBRequest> add(const js::ScriptValue& value, const js::ScriptValue& key, ExceptionState&);
  RefPtr<IDBRequest> delete_(const js::ScriptValue& query, ExceptionState&);
  RefPtr<IDBRequest> clear(ExceptionState&);
  RefPtr<IDBRequest> get(const js::ScriptValue& query, ExceptionState&);
  RefPtr<IDBRequest> getKey(const js::ScriptValue& query, ExceptionState&);
  RefPtr<IDBRequest> getAll(const js::ScriptValue& queryOrOptions, std::optional<uint32_t> count, ExceptionState&);
  RefPtr<IDBRequest> getAllKeys(const js::ScriptValue& queryOrOptions, std::optional<uint32_t> count, ExceptionState&);
  RefPtr<IDBRequest> getAllRecords(const IDBGetAllOptions& options, ExceptionState&);
  RefPtr<IDBRequest> count(const js::ScriptValue& query, ExceptionState&);
  RefPtr<IDBRequest> openCursor(const js::ScriptValue& query, IDBCursorDirection, ExceptionState&);
  RefPtr<IDBRequest> openKeyCursor(const js::ScriptValue& query, IDBCursorDirection, ExceptionState&);
  RefPtr<IDBIndex> index(const String& name, ExceptionState&);
  RefPtr<IDBIndex> indexHandle(idb::IndexData&);
  RefPtr<IDBIndex> createIndex(const String& name, const std::variant<String, std::vector<String>>& keyPath,
                               const IDBIndexParameters& options, ExceptionState&);
  void deleteIndex(const String& name, ExceptionState&);

  // Queues a read with an already converted key range (the script-facing methods convert, then call this; `limit` 0 is
  // no limit, and only the GetAll kinds and the cursors read `direction`).
  RefPtr<IDBRequest> query(IDBQuery, const std::optional<idb::KeyRange>& range, uint32_t limit, IDBCursorDirection, ExceptionState&);
  idb::StoreData& data() const { return *data_; }
  bool isDeleted() const { return deleted_; }
  void markDeleted() { deleted_ = true; }
  void markRestored() { deleted_ = false; }
  // C++ entry points of put/add with an already serialized value (tests and the JS entry points share them).
  RefPtr<IDBRequest> putSerialized(idb::Value value, std::optional<idb::Key> key, bool noOverwrite, ExceptionState&);
  IDBObjectStore() = default;

 private:
  friend class IDBIndex;
  friend class IDBCursor;
  RefPtr<IDBRequest> storeRecord(const js::ScriptValue& value, const js::ScriptValue& key, bool noOverwrite, const char* method, ExceptionState&);
  RefPtr<IDBTransaction> tx_;
  RefPtr<idb::StoreData> data_;
  std::vector<std::pair<RefPtr<idb::IndexData>, RefPtr<IDBIndex>>> indexes_;
  bool deleted_ = false;
};

// §4.8 IDBIndex.
class IDBIndex final : public RefCounted<IDBIndex>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBIndex> create(RefPtr<IDBObjectStore> store, RefPtr<idb::IndexData> data) {
    auto index = makeRef<IDBIndex>();
    index->store_ = std::move(store);
    index->data_ = std::move(data);
    return index;
  }
  String name() const { return data_->name; }
  void setName(const String&, ExceptionState&);
  RefPtr<IDBObjectStore> objectStore() const { return store_; }
  js::ScriptValue keyPath() const;
  bool multiEntry() const { return data_->multiEntry; }
  bool unique() const { return data_->unique; }
  RefPtr<IDBRequest> get(const js::ScriptValue& query, ExceptionState&);
  RefPtr<IDBRequest> getKey(const js::ScriptValue& query, ExceptionState&);
  RefPtr<IDBRequest> getAll(const js::ScriptValue& queryOrOptions, std::optional<uint32_t> count, ExceptionState&);
  RefPtr<IDBRequest> getAllKeys(const js::ScriptValue& queryOrOptions, std::optional<uint32_t> count, ExceptionState&);
  RefPtr<IDBRequest> getAllRecords(const IDBGetAllOptions& options, ExceptionState&);
  RefPtr<IDBRequest> count(const js::ScriptValue& query, ExceptionState&);
  RefPtr<IDBRequest> openCursor(const js::ScriptValue& query, IDBCursorDirection, ExceptionState&);
  RefPtr<IDBRequest> openKeyCursor(const js::ScriptValue& query, IDBCursorDirection, ExceptionState&);
  RefPtr<IDBRequest> query(IDBQuery, const std::optional<idb::KeyRange>& range, uint32_t limit, IDBCursorDirection, ExceptionState&);
  idb::IndexData& data() const { return *data_; }
  bool isDeleted() const { return deleted_; }
  void markDeleted() { deleted_ = true; }
  void markRestored() { deleted_ = false; }
  IDBIndex() = default;

 private:
  RefPtr<IDBObjectStore> store_;
  RefPtr<idb::IndexData> data_;
  bool deleted_ = false;
};

// §4.9 IDBKeyRange.
class IDBKeyRange final : public RefCounted<IDBKeyRange>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBKeyRange> only(dom::ExecutionContext&, const js::ScriptValue& value, ExceptionState&);
  static RefPtr<IDBKeyRange> lowerBound(dom::ExecutionContext&, const js::ScriptValue& lower, bool open, ExceptionState&);
  static RefPtr<IDBKeyRange> upperBound(dom::ExecutionContext&, const js::ScriptValue& upper, bool open, ExceptionState&);
  static RefPtr<IDBKeyRange> bound(dom::ExecutionContext&, const js::ScriptValue& lower, const js::ScriptValue& upper,
                                   bool lowerOpen, bool upperOpen, ExceptionState&);
  static RefPtr<IDBKeyRange> fromRange(idb::KeyRange range) {
    auto r = makeRef<IDBKeyRange>();
    r->range_ = std::move(range);
    return r;
  }
  js::ScriptValue lower() const;
  js::ScriptValue upper() const;
  bool lowerOpen() const { return range_.lowerOpen; }
  bool upperOpen() const { return range_.upperOpen; }
  bool includes(const js::ScriptValue& key, ExceptionState&) const;
  const idb::KeyRange& range() const { return range_; }
  IDBKeyRange() = default;

 private:
  idb::KeyRange range_;
};

// §4.10 IDBCursor.
class IDBCursor : public RefCounted<IDBCursor>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBCursor> create(IDBObjectStore* store, IDBIndex* index, IDBCursorDirection direction, bool keyOnly,
                                  std::optional<idb::KeyRange> range, RefPtr<IDBRequest> request);
  ~IDBCursor() override;
  std::variant<RefPtr<IDBObjectStore>, RefPtr<IDBIndex>> source() const;
  IDBCursorDirection direction() const { return direction_; }
  js::ScriptValue key() const;
  js::ScriptValue primaryKey() const;
  RefPtr<IDBRequest> request() const { return request_; }
  void advance(uint32_t count, ExceptionState&);
  void continue_(const js::ScriptValue& key, ExceptionState&);
  void continuePrimaryKey(const js::ScriptValue& key, const js::ScriptValue& primaryKey, ExceptionState&);
  RefPtr<IDBRequest> update(const js::ScriptValue& value, ExceptionState&);
  RefPtr<IDBRequest> delete_(ExceptionState&);

  // Engine side: moves to the next entry (§4.9 "iterate a cursor"); false when the walk is over.
  bool iterate(const idb::Key* targetKey, const idb::Key* targetPrimary, uint32_t count);
  bool keyOnly() const { return keyOnly_; }
  bool hasValue() const { return gotValue_; }
  const idb::EntryKey& position() const { return position_; }
  const idb::Value& currentValue() const { return value_; }
  IDBObjectStore* store() const { return store_.get(); }
  IDBIndex* index() const { return index_.get(); }
  const idb::Entries& entries() const;
  void clearRequest() { request_ = nullptr; }
  void traceJS(JSTracer& tracer) const override;
  IDBCursor() = default;

 protected:
  void step(uint32_t count, const idb::Key* targetKey, const idb::Key* targetPrimary, const char* method, ExceptionState&);
  js::ScriptValue valueScript() const;
  RefPtr<IDBObjectStore> store_;  // for an index cursor, the index's store
  RefPtr<IDBIndex> index_;
  IDBCursorDirection direction_ = IDBCursorDirection::Next;
  bool keyOnly_ = false, gotValue_ = false, hasPosition_ = false;
  std::optional<idb::KeyRange> range_;
  RefPtr<IDBRequest> request_;
  idb::EntryKey position_;
  idb::Value value_;
  mutable js::ValueHandle keyHandle_, primaryHandle_, valueHandle_;
  mutable bool keyCached_ = false, primaryCached_ = false, valueCached_ = false;
  friend class IDBObjectStore;
  friend class IDBIndex;
};

class IDBCursorWithValue final : public IDBCursor {
  DEFINE_WRAPPERTYPEINFO();

 public:
  js::ScriptValue value() const { return valueScript(); }
  IDBCursorWithValue() = default;
};

// IDBRecord (Indexed Database API 3.0): the elements of getAllRecords().
class IDBRecord final : public RefCounted<IDBRecord>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IDBRecord> create(const js::ScriptValue& key, const js::ScriptValue& primaryKey, const js::ScriptValue& value);
  js::ScriptValue key() const { return key_.get(); }
  js::ScriptValue primaryKey() const { return primaryKey_.get(); }
  js::ScriptValue value() const { return value_.get(); }
  void traceJS(JSTracer& tracer) const override;
  IDBRecord() = default;

 private:
  js::ValueHandle key_, primaryKey_, value_;
};

}  // namespace web::webapi
