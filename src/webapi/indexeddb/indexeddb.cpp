// IndexedDB 3: the context handle, requests, the factory (open and delete database, §5.1-§5.2) and connections (§4.5).
// Owner: webapi-storage-idb.
#include "webapi/indexeddb/indexeddb.h"

#include <algorithm>

#include "base/json.h"
#include "dom/document.h"
#include "dom/execution_context.h"
#include "webapi/indexeddb/idb_script.h"
#include "webapi/storage/storage.h"

#if CPP_HTML_ENABLE_JS
#include "js/quickjs_interop.h"
#include "js/wrapper.h"
#endif

namespace web::webapi {

using idb::Key;

// --- IDBContext ---------------------------------------------------------------------------------------------------

IDBContext::IDBContext(dom::ExecutionContext& context) : context_(&context) {
  context.addContextDestroyedObserver(this);
  const std::string& key = context.storageKey();
  if (!key.empty() && key != "null") registry_ = storageNamespaceFor(context).indexedDBRegistry(key);
}

RefPtr<IDBContext> IDBContext::create(dom::ExecutionContext& context) { return adoptRef(new IDBContext(context)); }

IDBContext::~IDBContext() {
  if (context_) context_->removeContextDestroyedObserver(this);
}

bool IDBContext::post(std::function<void()> task) {
  if (!context_) return false;
  context_->eventLoop().postTask(TaskSource::DOMManipulation, std::move(task), &context_->taskGroup());
  return true;
}

// The context is gone: its connections close at once (their transactions abort silently) and a job it was running
// for a database no longer blocks the database's queue (§2.4 "connection queue").
void IDBContext::contextDestroyed(dom::ExecutionContext&) {
  context_ = nullptr;
  std::vector<RefPtr<IDBDatabase>> connections;
  for (IDBDatabase* c : connections_) connections.emplace_back(c);
  for (auto& c : connections) c->closeConnection(true);
  if (registry_) {
    for (RefPtr<idb::Database>& db : registry_->all()) {
      if (db->busyOwner != this) continue;
      db->busyOwner = nullptr;
      db->busy = false;
      db->onConnectionsChanged = nullptr;
    }
  }
}

namespace {
// Runs the next queued open/delete job of `db` unless one is running (the jobs are started in order, §2.4).
void pumpJobs(const RefPtr<idb::Database>& db) {
  while (!db->busy && !db->jobs.empty()) {
    db->busy = true;
    auto job = std::move(db->jobs.front());
    db->jobs.pop_front();
    job();
  }
}
void finishJob(const RefPtr<idb::Database>& db) {
  db->busy = false;
  db->busyOwner = nullptr;
  db->onConnectionsChanged = nullptr;
  pumpJobs(db);
}
void fire(dom::EventTarget& target, const char* type, bool bubbles, bool cancelable) {
  RefPtr<dom::Event> event = dom::Event::create(AtomicString(type), bubbles, cancelable);
  target.dispatchEvent(*event);
}
String versionText(uint64_t v) { return String::number(v); }
}  // namespace

// --- IDBEventTarget -------------------------------------------------------------------------------------------------

void IDBEventTarget::traceJS(JSTracer& tracer) const {
  dom::EventTarget::traceJS(tracer);
  handlers_.trace(tracer);
}

// --- IDBRequest -------------------------------------------------------------------------------------------------------

IDBRequest::~IDBRequest() = default;

dom::EventTarget* IDBRequest::eventParent(dom::Event&) { return transaction_.get(); }

void IDBRequest::traceJS(JSTracer& tracer) const {
  IDBEventTarget::traceJS(tracer);
  jsResult_.trace(tracer);
}

std::optional<std::variant<RefPtr<IDBObjectStore>, RefPtr<IDBIndex>, RefPtr<IDBCursor>>> IDBRequest::source() const {
  if (auto* s = std::get_if<RefPtr<IDBObjectStore>>(&source_)) return std::variant<RefPtr<IDBObjectStore>, RefPtr<IDBIndex>, RefPtr<IDBCursor>>(*s);
  if (auto* i = std::get_if<RefPtr<IDBIndex>>(&source_)) return std::variant<RefPtr<IDBObjectStore>, RefPtr<IDBIndex>, RefPtr<IDBCursor>>(*i);
  if (auto* c = std::get_if<RefPtr<IDBCursor>>(&source_)) return std::variant<RefPtr<IDBObjectStore>, RefPtr<IDBIndex>, RefPtr<IDBCursor>>(*c);
  return std::nullopt;
}

// §4.2 result: InvalidStateError while the request is pending; the JS value is made on first read and kept when it is an
// object, so `request.result === request.result`.
js::ScriptValue IDBRequest::result(ExceptionState& es) {
  if (readyState_ != IDBRequestReadyState::Done) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The request has not finished.");
    return js::ScriptValue();
  }
  if (resultConverted_) return jsResult_.get();
  dom::ExecutionContext* context = context_->get();
  js::Realm* realm = context ? idb::script::realmFor(*context) : nullptr;
  if (!realm) return js::ScriptValue();
  js::ScriptValue value = idb::script::toScript(*realm, result_);
  if (value.isObject()) {
    jsResult_.set(*this, value);
    resultConverted_ = true;
  }
  return value;
}

#if CPP_HTML_ENABLE_JS
RefPtr<js::DOMException> IDBRequest::error(ExceptionState& es) {
  if (readyState_ != IDBRequestReadyState::Done) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The request has not finished.");
    return nullptr;
  }
  if (errorCode_ == DOMExceptionCode::None) return nullptr;
  if (!errorObject_) errorObject_ = js::DOMException::create(errorCode_, errorMessage_);
  return errorObject_;
}
#endif

void IDBRequest::setPending() {
  readyState_ = IDBRequestReadyState::Pending;
  result_ = idb::Result();
  jsResult_.clear();
  resultConverted_ = false;
  cursor_ = nullptr;
  errorCode_ = DOMExceptionCode::None;
  errorMessage_ = String();
#if CPP_HTML_ENABLE_JS
  errorObject_ = nullptr;
#endif
}

void IDBRequest::setSuccess(IDBOutcome& outcome) {
  readyState_ = IDBRequestReadyState::Done;
  errorCode_ = DOMExceptionCode::None;
  jsResult_.clear();
  resultConverted_ = false;
  cursor_ = nullptr;
  result_ = std::move(outcome.result);
  if (result_.kind != idb::Result::Kind::Cursor || !outcome.cursor) return;
  // The cursor is the result: the request holds its wrapper (a JS-level reference the collector can cycle-collect with
  // the cursor's own reference to this request); without scripting the request keeps the cursor itself.
  dom::ExecutionContext* context = context_->get();
  js::Realm* realm = context ? idb::script::realmFor(*context) : nullptr;
#if CPP_HTML_ENABLE_JS
  if (realm) {
    JSContext* ctx = js::context(*realm);
    js::ScriptValue wrapper = js::adopt(ctx, js::toJS(*realm, outcome.cursor.get()));
    jsResult_.set(*this, wrapper);
    resultConverted_ = true;
    return;
  }
#endif
  (void)realm;
  cursor_ = std::move(outcome.cursor);
}

void IDBRequest::setError(DOMExceptionCode code, String message) {
  readyState_ = IDBRequestReadyState::Done;
  result_ = idb::Result();
  jsResult_.clear();
  resultConverted_ = false;
  cursor_ = nullptr;
  errorCode_ = code;
  errorMessage_ = std::move(message);
#if CPP_HTML_ENABLE_JS
  errorObject_ = nullptr;
#endif
}

void IDBOpenDBRequest::traceJS(JSTracer& tracer) const { IDBRequest::traceJS(tracer); }

void IDBOpenDBRequest::setConnection(RefPtr<IDBDatabase> connection) {
  connection_ = std::move(connection);
  jsResult_.clear();
  resultConverted_ = false;
  if (!connection_) return;
#if CPP_HTML_ENABLE_JS
  dom::ExecutionContext* context = context_->get();
  js::Realm* realm = context ? idb::script::realmFor(*context) : nullptr;
  if (realm) {
    js::ScriptValue wrapper = js::adopt(js::context(*realm), js::toJS(*realm, connection_.get()));
    jsResult_.set(*this, wrapper);
    resultConverted_ = true;
  }
#endif
}

void IDBOpenDBRequest::fail(DOMExceptionCode code, String message) {
  connection_ = nullptr;
  setError(code, std::move(message));
}

// --- IDBFactory -------------------------------------------------------------------------------------------------------

RefPtr<IDBFactory> IDBFactory::create(dom::ExecutionContext& context) {
  auto factory = makeRef<IDBFactory>();
  factory->context_ = IDBContext::create(context);
  return factory;
}

// [SameObject]: one factory per Document (a document supplement, like the Storage objects); a context without a document
// (a worker global) gets a new factory per call.
RefPtr<IDBFactory> indexedDB(dom::ExecutionContext& context) {
  static const char kKey = 0;
  dom::Document* document = context.responsibleDocument();
  if (!document) return IDBFactory::create(context);
  if (RefCountedBase* existing = document->supplement(&kKey)) return RefPtr<IDBFactory>(static_cast<IDBFactory*>(existing));
  RefPtr<IDBFactory> factory = IDBFactory::create(context);
  document->setSupplement(&kKey, factory);
  return factory;
}

// An opaque origin may not use the API (Chrome: SecurityError).
bool IDBFactory::allowed(ExceptionState& es, const char*) const {
  if (context_->registry() && context_->get()) return true;
  es.throwDOMException(DOMExceptionCode::SecurityError, "access to the Indexed Database API is denied in this context.");
  return false;
}

// §5.1 open(): TypeError for version 0; the request is returned at once and the open runs in the connection queue.
RefPtr<IDBOpenDBRequest> IDBFactory::open(const String& name, std::optional<uint64_t> version, ExceptionState& es) {
  if (version && *version == 0) {
    es.throwTypeError("The version provided must not be 0.");
    return nullptr;
  }
  if (!allowed(es, "open")) return nullptr;
  RefPtr<idb::Database> db = context_->registry()->findOrCreate(name);
  RefPtr<IDBOpenDBRequest> request = IDBOpenDBRequest::create(context_);
  RefPtr<IDBFactory> self(this);
  db->jobs.push_back([self, db, request, version] {
    db->busyOwner = self->context_.get();
    if (!self->context_->post([self, db, request, version] { self->runOpen(db, request, version); })) finishJob(db);
  });
  pumpJobs(db);
  return request;
}

// §5.2 deleteDatabase().
RefPtr<IDBOpenDBRequest> IDBFactory::deleteDatabase(const String& name, ExceptionState& es) {
  if (!allowed(es, "deleteDatabase")) return nullptr;
  RefPtr<idb::Database> db = context_->registry()->findOrCreate(name);
  RefPtr<IDBOpenDBRequest> request = IDBOpenDBRequest::create(context_);
  RefPtr<IDBFactory> self(this);
  db->jobs.push_back([self, db, request] {
    db->busyOwner = self->context_.get();
    if (!self->context_->post([self, db, request] { self->runDelete(db, request); })) finishJob(db);
  });
  pumpJobs(db);
  return request;
}

// Sends `versionchange` to every other open connection, then `blocked` to the request if some stay open, and calls
// `proceed` once all of them are closed (§5.1 steps 9-10, §5.2 steps 6-7). A connection that closes later wakes the wait.
namespace {
void waitForConnections(const RefPtr<IDBContext>& context, const RefPtr<idb::Database>& db, const RefPtr<IDBOpenDBRequest>& request,
                        IDBDatabase* self, uint64_t oldVersion, std::optional<uint64_t> newVersion, std::function<void()> proceed) {
  std::vector<RefPtr<IDBDatabase>> others;
  for (IDBDatabase* c : db->connections)
    if (c != self && !c->isClosed()) others.emplace_back(c);
  for (auto& c : others) c->fireVersionChange(oldVersion, newVersion);
  auto blockedFired = std::make_shared<bool>(false);
  auto check = std::make_shared<std::function<void()>>();
  *check = [=] {
    if (!context->get()) return;
    size_t open = 0;
    for (IDBDatabase* c : db->connections)
      if (c != self && !c->isClosed()) ++open;
    if (open > 0) {
      // The wake-up is set first: a handler of `blocked` that closes its connection must find it.
      db->onConnectionsChanged = [context, check] { context->post(*check); };
      if (!*blockedFired) {
        *blockedFired = true;
        RefPtr<dom::Event> event = IDBVersionChangeEvent::make("blocked", oldVersion, newVersion);
        request->dispatchEvent(*event);
      }
      return;
    }
    db->onConnectionsChanged = nullptr;
    proceed();
  };
  context->post(*check);
}
}  // namespace

// §5.1 "open a database connection".
void IDBFactory::runOpen(RefPtr<idb::Database> db, RefPtr<IDBOpenDBRequest> request, std::optional<uint64_t> version) {
  RefPtr<IDBFactory> self(this);
  if (!context_->get()) return finishJob(db);
  uint64_t requested = version ? *version : (db->version == 0 ? 1 : db->version);
  if (db->version > requested) {
    request->fail(DOMExceptionCode::VersionError, String("The requested version (") + versionText(requested) +
                                                      ") is less than the existing version (" + versionText(db->version) + ").");
    fire(*request, "error", true, true);
    return finishJob(db);
  }
  RefPtr<IDBDatabase> connection = IDBDatabase::create(context_, db);
  if (db->version == requested) {
    connection->setVersion(db->version);
    request->setConnection(connection);
    request->markDone(true);
    fire(*request, "success", false, false);
    return finishJob(db);
  }
  uint64_t oldVersion = db->version;
  waitForConnections(context_, db, request, connection.get(), oldVersion, requested, [self, db, request, connection, oldVersion, requested] {
    // §5.1 steps 11-13: the version change transaction.
    if (connection->isClosePending() || !self->context_->get()) {
      request->fail(DOMExceptionCode::AbortError, "The connection was closed.");
      fire(*request, "error", true, true);
      return finishJob(db);
    }
    db->version = requested;
    connection->setVersion(requested);
    std::vector<RefPtr<idb::StoreData>> scope(db->stores.begin(), db->stores.end());
    RefPtr<IDBTransaction> tx = IDBTransaction::create(connection, scope, IDBTransactionMode::VersionChange, IDBTransactionDurability::Default);
    tx->undo()->push_back([db, oldVersion, connection] {
      db->version = oldVersion;
      connection->setVersion(oldVersion);
    });
    connection->setUpgradeTransaction(tx);
    request->setConnection(connection);
    request->setTransaction(tx);
    request->markDone(true);
    tx->onFinished([self, db, request, connection](bool aborted) {
      connection->setUpgradeTransaction(nullptr);
      request->setTransaction(nullptr);
      if (aborted) {
        connection->closeConnection(false);
        request->fail(DOMExceptionCode::AbortError, "Version change transaction was aborted in upgradeneeded event handler.");
        fire(*request, "error", true, true);
      } else if (connection->isClosePending()) {
        request->fail(DOMExceptionCode::AbortError, "The connection was closed.");
        fire(*request, "error", true, true);
      } else {
        request->setConnection(connection);
        request->markDone(true);
        fire(*request, "success", false, false);
      }
      finishJob(db);
    });
    RefPtr<dom::Event> event = IDBVersionChangeEvent::make("upgradeneeded", oldVersion, requested);
    request->dispatchEvent(*event);
    tx->deactivate();
  });
}

// §5.2 "delete a database": versionchange to the open connections, blocked while they stay open, then the database is
// emptied (kept as an object so the queue behind this job runs against the same database).
void IDBFactory::runDelete(RefPtr<idb::Database> db, RefPtr<IDBOpenDBRequest> request) {
  RefPtr<IDBFactory> self(this);
  if (!context_->get()) return finishJob(db);
  uint64_t oldVersion = db->version;
  waitForConnections(context_, db, request, nullptr, oldVersion, std::nullopt, [self, db, request, oldVersion] {
    db->version = 0;
    db->stores.clear();
    request->markDone(true);
    RefPtr<dom::Event> event = IDBVersionChangeEvent::make("success", oldVersion, std::nullopt);
    request->dispatchEvent(*event);
    finishJob(db);
  });
}

// §5.3 databases(): the databases of the storage key (those that exist: version above zero).
RefPtr<Promise> IDBFactory::databases() {
  if (!context_->registry() || !context_->get()) {
    PromiseRejection r;
    r.kind = ExceptionState::Kind::SecurityError;
    r.code = DOMExceptionCode::SecurityError;
    r.message = "access to the Indexed Database API is denied in this context.";
    return Promise::rejected(std::move(r));
  }
  JsonValue list = JsonValue::array();
  for (const RefPtr<idb::Database>& db : context_->registry()->all()) {
    if (db->version == 0) continue;
    JsonValue info = JsonValue::object();
    info.set("name", db->name.toUtf8());
    info.set("version", static_cast<double>(db->version));
    list.push(std::move(info));
  }
  return Promise::resolved(PromiseValue(std::move(list)));
}

// §5.4 cmp(): DataError when either argument is not a valid key.
int16_t IDBFactory::cmp(const js::ScriptValue& first, const js::ScriptValue& second, ExceptionState& es) {
  js::Realm* realm = context_->get() ? idb::script::realmFor(*context_->get()) : nullptr;
  std::optional<Key> a = realm ? idb::script::toKey(*realm, first) : std::nullopt;
  std::optional<Key> b = a && realm ? idb::script::toKey(*realm, second) : std::nullopt;
  if (!a || !b) {
    es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
    return 0;
  }
  return static_cast<int16_t>(idb::compare(*a, *b));
}

// --- IDBDatabase ----------------------------------------------------------------------------------------------------

IDBDatabase::IDBDatabase(RefPtr<IDBContext> context, RefPtr<idb::Database> data) : context_(std::move(context)), data_(std::move(data)) {}

RefPtr<IDBDatabase> IDBDatabase::create(RefPtr<IDBContext> context, RefPtr<idb::Database> data) {
  RefPtr<IDBDatabase> db = adoptRef(new IDBDatabase(std::move(context), std::move(data)));
  db->data_->connections.push_back(db.get());
  db->context_->addConnection(db.get());
  return db;
}

IDBDatabase::~IDBDatabase() {
  bool wasOpen = !closed_;
  std::erase(data_->connections, this);
  context_->removeConnection(this);
  // A connection dropped without close() (garbage collected): a version change or delete waiting for it goes on.
  if (wasOpen && data_->onConnectionsChanged) {
    auto notify = data_->onConnectionsChanged;
    if (!context_->post(notify)) notify();
  }
}

std::vector<String> IDBDatabase::objectStoreNames() const {
  std::vector<String> names;
  for (const auto& s : data_->stores) names.push_back(s->name);
  return names;
}

// §4.5 transaction().
RefPtr<IDBTransaction> IDBDatabase::transaction(const std::variant<String, std::vector<String>>& storeNames, IDBTransactionMode mode,
                                                const IDBTransactionOptions& options, ExceptionState& es) {
  if (mode == IDBTransactionMode::VersionChange) {
    es.throwTypeError("The mode provided ('versionchange') is not one of 'readonly' or 'readwrite'.");
    return nullptr;
  }
  if (upgradeTransaction_ && !upgradeTransaction_->isFinished()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "A version change transaction is running.");
    return nullptr;
  }
  if (closePending_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The database connection is closing.");
    return nullptr;
  }
  std::vector<String> names;
  if (auto* one = std::get_if<String>(&storeNames)) names.push_back(*one);
  else names = std::get<std::vector<String>>(storeNames);
  if (names.empty()) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError, "The storeNames parameter was empty.");
    return nullptr;
  }
  std::vector<RefPtr<idb::StoreData>> scope;
  for (const String& n : names) {
    idb::StoreData* store = data_->findStore(n);
    if (!store) {
      es.throwDOMException(DOMExceptionCode::NotFoundError, "One of the specified object stores was not found.");
      return nullptr;
    }
    if (std::find_if(scope.begin(), scope.end(), [&](const auto& s) { return s.get() == store; }) == scope.end()) scope.emplace_back(store);
  }
  return IDBTransaction::create(RefPtr<IDBDatabase>(this), std::move(scope), mode, options.durability);
}

void IDBDatabase::close() { closeConnection(false); }

// §4.5 createObjectStore().
RefPtr<IDBObjectStore> IDBDatabase::createObjectStore(const String& name, const IDBObjectStoreParameters& options, ExceptionState& es) {
  IDBTransaction* tx = upgradeTransaction_.get();
  if (!tx || tx->isFinished()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The database is not running a version change transaction.");
    return nullptr;
  }
  if (!tx->isActive()) {
    es.throwDOMException(DOMExceptionCode::TransactionInactiveError, "The transaction is not active.");
    return nullptr;
  }
  idb::KeyPath keyPath;
  if (options.keyPath) {
    if (auto* s = std::get_if<String>(&*options.keyPath)) keyPath = idb::KeyPath::ofString(*s);
    else keyPath = idb::KeyPath::ofArray(std::get<std::vector<String>>(*options.keyPath));
  }
  if (!idb::isValidKeyPath(keyPath)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The keyPath option is not a valid key path.");
    return nullptr;
  }
  if (data_->findStore(name)) {
    es.throwDOMException(DOMExceptionCode::ConstraintError, "An object store with the specified name already exists.");
    return nullptr;
  }
  if (options.autoIncrement && (keyPath.kind == idb::KeyPath::Kind::Array || keyPath.isEmptyString())) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError,
                         "The autoIncrement option was set but the keyPath option was empty or an array.");
    return nullptr;
  }
  auto store = makeRef<idb::StoreData>();
  store->name = name;
  store->keyPath = std::move(keyPath);
  store->autoIncrement = options.autoIncrement;
  data_->addStore(store, tx->undo());
  tx->addToScope(store);
  return tx->handleFor(*store);
}

// §4.5 deleteObjectStore().
void IDBDatabase::deleteObjectStore(const String& name, ExceptionState& es) {
  IDBTransaction* tx = upgradeTransaction_.get();
  if (!tx || tx->isFinished()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The database is not running a version change transaction.");
    return;
  }
  if (!tx->isActive()) {
    es.throwDOMException(DOMExceptionCode::TransactionInactiveError, "The transaction is not active.");
    return;
  }
  idb::StoreData* store = data_->findStore(name);
  if (!store) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The specified object store was not found.");
    return;
  }
  RefPtr<IDBObjectStore> handle = tx->handleFor(*store);
  handle->markDeleted();
  data_->removeStore(name, tx->undo());
  tx->undo()->push_back([handle] { handle->markRestored(); });
}

void IDBDatabase::addTransaction(IDBTransaction& tx) { transactions_.push_back(&tx); }

void IDBDatabase::transactionFinished(IDBTransaction& tx) {
  std::erase(transactions_, &tx);
  if (closePending_ && !closed_ && transactions_.empty()) finishClose();
}

// §5.6 "close a database connection": the close pending flag stops new transactions; the connection is closed once its
// transactions have finished. A forced close (the context went away) aborts them.
void IDBDatabase::closeConnection(bool forced) {
  if (closed_) return;
  closePending_ = true;
  if (forced) {
    std::vector<RefPtr<IDBTransaction>> live;
    for (IDBTransaction* t : transactions_) live.emplace_back(t);
    for (auto& t : live) t->abortInternal(DOMExceptionCode::AbortError, "The connection was closed.");
    transactions_.clear();
  }
  if (transactions_.empty()) finishClose();
}

void IDBDatabase::finishClose() {
  closed_ = true;
  std::erase(data_->connections, this);
  upgradeTransaction_ = nullptr;
  RefPtr<IDBDatabase> keep(this);
  if (data_->onConnectionsChanged) {
    auto notify = data_->onConnectionsChanged;
    notify();
  }
}

// §5.6 step: the `versionchange` event at a connection that is not closing (a task of its own context).
void IDBDatabase::fireVersionChange(uint64_t oldVersion, std::optional<uint64_t> newVersion) {
  if (closePending_ || closed_) return;
  RefPtr<IDBDatabase> self(this);
  context_->post([self, oldVersion, newVersion] {
    if (self->closePending_ || self->closed_) return;
    RefPtr<dom::Event> event = IDBVersionChangeEvent::make("versionchange", oldVersion, newVersion);
    self->dispatchEvent(*event);
  });
}

}  // namespace web::webapi
