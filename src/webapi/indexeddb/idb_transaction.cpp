// IndexedDB 3 §4.6 and §3.4: IDBTransaction, its request queue, scheduling against the other transactions of the
// database, auto-commit and abort. Owner: webapi-storage-idb.
#include <algorithm>

#include "webapi/indexeddb/indexeddb.h"

namespace web::webapi {

namespace {
// §3.4.1 "transaction scheduling": a transaction starts when no earlier unfinished transaction with an overlapping scope
// would conflict (a readwrite or versionchange one never overlaps anything earlier; a readonly one only avoids earlier
// writers).
void scheduleTransactions(idb::Database& db) {
  std::vector<RefPtr<IDBTransaction>> list;
  for (IDBTransaction* t : db.transactions) list.emplace_back(t);
  for (size_t i = 0; i < list.size(); ++i) {
    IDBTransaction& tx = *list[i];
    if (tx.hasStarted() || tx.isFinished()) continue;
    bool blocked = false;
    for (size_t j = 0; j < i && !blocked; ++j) {
      const IDBTransaction& earlier = *list[j];
      if (earlier.isFinished()) continue;
      if (!tx.isWritable() && !earlier.isWritable()) continue;
      for (const auto& store : tx.scope())
        for (const auto& other : earlier.scope())
          if (store == other) blocked = true;
    }
    if (!blocked) tx.start();
  }
}

// Runs `body(true)` as a task of the transaction's context; when the context is gone, `body(false)` at once (no events
// reach a destroyed context, but the bookkeeping must still finish).
void runTask(IDBContext& context, std::function<void(bool)> body) {
  if (!context.post([body] { body(true); })) body(false);
}
void fire(dom::EventTarget& target, const char* type, bool bubbles, bool cancelable) {
  RefPtr<dom::Event> event = dom::Event::create(AtomicString(type), bubbles, cancelable);
  target.dispatchEvent(*event);
}
}  // namespace

IDBTransaction::IDBTransaction(RefPtr<IDBDatabase> db, std::vector<RefPtr<idb::StoreData>> scope, IDBTransactionMode mode,
                               IDBTransactionDurability durability)
    : db_(std::move(db)), scope_(std::move(scope)), mode_(mode), durability_(durability) {}

IDBTransaction::~IDBTransaction() { std::erase(db_->data().transactions, this); }

// §4.5 transaction() steps 7-: the transaction is active when created; the task that follows the creating one makes it
// inactive ("cleanup Indexed Database transactions"), which is what lets it auto-commit.
RefPtr<IDBTransaction> IDBTransaction::create(RefPtr<IDBDatabase> db, std::vector<RefPtr<idb::StoreData>> scope, IDBTransactionMode mode,
                                              IDBTransactionDurability durability) {
  RefPtr<IDBTransaction> tx = adoptRef(new IDBTransaction(db, std::move(scope), mode, durability));
  db->data().transactions.push_back(tx.get());
  db->addTransaction(*tx);
  tx->creationDone();
  scheduleTransactions(db->data());
  return tx;
}

void IDBTransaction::creationDone() {
  RefPtr<IDBTransaction> self(this);
  db_->context().post([self] { self->deactivate(); });
}

std::vector<String> IDBTransaction::objectStoreNames() const {
  std::vector<String> names;
  if (isVersionChange()) {
    names = db_->objectStoreNames();
  } else {
    for (const auto& s : scope_) names.push_back(s->name);
    std::sort(names.begin(), names.end(), [](const String& a, const String& b) { return a.view() < b.view(); });
  }
  return names;
}

bool IDBTransaction::inScope(const idb::StoreData& store) const {
  for (const auto& s : scope_)
    if (s.get() == &store) return true;
  return false;
}

dom::EventTarget* IDBTransaction::eventParent(dom::Event&) { return db_.get(); }

void IDBTransaction::traceJS(JSTracer& tracer) const { IDBEventTarget::traceJS(tracer); }

#if CPP_HTML_ENABLE_JS
RefPtr<js::DOMException> IDBTransaction::error() {
  if (errorCode_ == DOMExceptionCode::None) return nullptr;
  if (!errorObject_) errorObject_ = js::DOMException::create(errorCode_, errorMessage_);
  return errorObject_;
}
#endif

RefPtr<IDBObjectStore> IDBTransaction::handleFor(idb::StoreData& store) {
  for (auto& [data, handle] : handles_)
    if (data.get() == &store) return handle;
  RefPtr<IDBObjectStore> handle = IDBObjectStore::create(RefPtr<IDBTransaction>(this), RefPtr<idb::StoreData>(&store));
  handles_.emplace_back(RefPtr<idb::StoreData>(&store), handle);
  return handle;
}

// A finished transaction no longer owns its store handles (they point back at it).
void IDBTransaction::releaseHandles() { handles_.clear(); }

// §4.6 objectStore().
RefPtr<IDBObjectStore> IDBTransaction::objectStore(const String& name, ExceptionState& es) {
  if (isFinished()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The transaction has finished.");
    return nullptr;
  }
  for (const auto& store : scope_)
    if (store->name == name && db_->data().findStore(name) == store.get()) return handleFor(*store);
  es.throwDOMException(DOMExceptionCode::NotFoundError, "The specified object store was not found.");
  return nullptr;
}

// §4.6 commit().
void IDBTransaction::commit(ExceptionState& es) {
  if (state_ != State::Active) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, state_ == State::Inactive ? "The transaction is not active." : "The transaction has finished.");
    return;
  }
  commitRequested_ = true;
  state_ = State::Inactive;
  if (started_) scheduleProcess();
}

// §4.6 abort().
void IDBTransaction::abort(ExceptionState& es) {
  if (isFinished()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The transaction has finished.");
    return;
  }
  abortInternal(DOMExceptionCode::None, String());
}

// --- requests ---------------------------------------------------------------------------------------------------------

RefPtr<IDBRequest> IDBTransaction::enqueue(IDBRequest::Source source, Operation op) {
  RefPtr<IDBRequest> request = IDBRequest::create(RefPtr<IDBContext>(&db_->context()), std::move(source), RefPtr<IDBTransaction>(this));
  queue_.push_back({request, std::move(op)});
  if (started_) scheduleProcess();
  return request;
}

void IDBTransaction::enqueueExisting(RefPtr<IDBRequest> request, Operation op) {
  request->setPending();
  queue_.push_back({std::move(request), std::move(op)});
  if (started_) scheduleProcess();
}

void IDBTransaction::start() {
  if (started_ || isFinished()) return;
  started_ = true;
  scheduleProcess();
}

// After script: inactive, and with nothing queued the transaction commits (§3.4.3 auto-commit).
void IDBTransaction::deactivate() {
  if (state_ == State::Active) state_ = State::Inactive;
  if (started_) scheduleProcess();
}

void IDBTransaction::scheduleProcess() {
  if (processing_ || state_ == State::Finished) return;
  processing_ = true;
  RefPtr<IDBTransaction> self(this);
  if (!db_->context().post([self] { self->process(); })) processing_ = false;
}

// One task: run the oldest request, deliver its event; the next request gets its own task.
void IDBTransaction::process() {
  processing_ = false;
  if (state_ == State::Finished) return;
  if (queue_.empty()) {
    maybeCommit();
    return;
  }
  if (state_ == State::Active) return;  // still in the task that created it: the deactivation task reschedules
  Pending pending = std::move(queue_.front());
  queue_.pop_front();
  RefPtr<IDBTransaction> self(this);
  IDBOutcome outcome = pending.op ? pending.op(*pending.request) : IDBOutcome();
  deliver(*pending.request, std::move(outcome));
  if (state_ == State::Finished) return;
  if (!queue_.empty()) scheduleProcess();
  else maybeCommit();
}

// §3.4.2 "fire a success event" / "fire an error event": the transaction is active while the event runs; an error
// event that is not cancelled aborts the transaction with the request's error.
void IDBTransaction::deliver(IDBRequest& request, IDBOutcome outcome) {
  RefPtr<IDBRequest> keep(&request);
  bool ok = outcome.ok;
  DOMExceptionCode code = outcome.code;
  String message = outcome.message;
  if (ok) request.setSuccess(outcome);
  else request.setError(code, message);
  state_ = State::Active;
  RefPtr<dom::Event> event = dom::Event::create(AtomicString(ok ? "success" : "error"), !ok, !ok);
  bool notPrevented = request.dispatchEvent(*event);
  if (state_ == State::Active) state_ = State::Inactive;
  if (!ok && notPrevented && !isFinished()) abortInternal(code, message);
}

// §3.4.3: an inactive transaction with no request left commits.
void IDBTransaction::maybeCommit() {
  if (state_ != State::Inactive || !queue_.empty() || !started_) return;
  state_ = State::Committing;
  RefPtr<IDBTransaction> self(this);
  runTask(db_->context(), [self](bool) {
    if (self->state_ == State::Committing) self->finish(true);
  });
}

// §3.4.4/§3.4.3 the end of the transaction: the complete event, then the next transactions may start.
void IDBTransaction::finish(bool committed) {
  state_ = State::Finished;
  RefPtr<IDBTransaction> self(this);
  std::erase(db_->data().transactions, this);
  undo_.clear();
  if (committed) fire(*this, "complete", false, false);
  releaseHandles();
  scheduleTransactions(db_->data());
  db_->transactionFinished(*this);
  if (finished_) {
    auto callback = std::move(finished_);
    callback(false);
  }
}

// §3.4.4 "abort a transaction": the changes are undone at once; every request that had not run gets an AbortError
// `error` event, then `abort` fires at the transaction.
void IDBTransaction::abortInternal(DOMExceptionCode code, String message) {
  if (state_ == State::Finished) return;
  state_ = State::Finished;
  errorCode_ = code;
  errorMessage_ = message;
#if CPP_HTML_ENABLE_JS
  errorObject_ = nullptr;
#endif
  for (size_t i = undo_.size(); i-- > 0;) undo_[i]();
  undo_.clear();
  std::vector<RefPtr<IDBRequest>> pending;
  for (Pending& p : queue_) pending.push_back(p.request);
  queue_.clear();
  RefPtr<IDBTransaction> self(this);
  runTask(db_->context(), [self, pending](bool events) {
    if (events) {
      for (const RefPtr<IDBRequest>& request : pending) {
        request->setError(DOMExceptionCode::AbortError, "The transaction was aborted, so the request cannot be fulfilled.");
        fire(*request, "error", true, true);
      }
      fire(*self, "abort", true, false);
    }
    std::erase(self->db_->data().transactions, self.get());
    self->releaseHandles();
    scheduleTransactions(self->db_->data());
    self->db_->transactionFinished(*self);
    if (self->finished_) {
      auto callback = std::move(self->finished_);
      callback(true);
    }
  });
}

}  // namespace web::webapi
