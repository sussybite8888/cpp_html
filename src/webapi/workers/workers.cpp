// HTML §10 workers and Web Locks. Wave-0 subset (w0-webapi-browser); owner: webapi-messaging-workers.
#include "webapi/workers/workers.h"

#include <cstdio>

#include "js/realm.h"
#include "js/runtime.h"
#include "loader/resource_loader.h"

namespace web::webapi {

WorkerGlobalScope::WorkerGlobalScope(const Init& init)
    : url_(init.url),
      origin_(init.origin),
      storageKey_(init.storageKey),
      secure_(init.secureContext),
      name_(init.name),
      loop_(init.loop),
      fetcher_(init.fetcher) {
  timers_ = std::make_unique<dom::DOMTimerManager>(*this);
}

RefPtr<WorkerGlobalScope> WorkerGlobalScope::create(const Init& init) {
  if (!init.loop || !init.fetcher) return nullptr;
  return adoptRef(new WorkerGlobalScope(init));
}

// The realm goes before the runtime (js.md §2: a Realm lives only as long as its global and its runtime).
WorkerGlobalScope::~WorkerGlobalScope() {
  notifyContextDestroyed();
  realm_.reset();
  if (runtime_) runtime_->shutdown();
  runtime_.reset();
  timers_.reset();
}

WorkerLocation& WorkerGlobalScope::location() {
  if (!location_) location_ = makeRef<WorkerLocation>(url_);
  return *location_;
}

void WorkerGlobalScope::importScripts(const std::vector<String>&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NetworkError, "Failed to execute 'importScripts' on 'WorkerGlobalScope'.");
}

void WorkerGlobalScope::postMessage(const js::ScriptValue&, const std::vector<js::ScriptValue>&, ExceptionState&) {}

// HTML §10.2.4 "close a worker": discard queued tasks and set the closing flag.
void WorkerGlobalScope::close() {
  closing_ = true;
  taskGroup_.cancelAll();
  timers_->clearAll();
}

void WorkerGlobalScope::reportException(const String& message, const url::URL&, int, int) {
  std::fprintf(stderr, "%s\n", message.toUtf8().c_str());
}

// HTML §10.2.6.3 Worker constructor: parse the URL against the settings object (SyntaxError on failure).
RefPtr<Worker> Worker::create(dom::ExecutionContext& context, const String& scriptURL, const WorkerOptions&,
                              ExceptionState& es) {
  url::URL parsed = url::URL::parse(scriptURL.toWellFormed().view(), &context.baseURL());
  if (!parsed.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         String("Failed to construct 'Worker': The URL '") + scriptURL + "' is invalid.");
    return nullptr;
  }
  return adoptRef(new Worker(context, parsed));
}

Worker::~Worker() = default;

void Worker::postMessage(const js::ScriptValue&, const std::vector<js::ScriptValue>&, ExceptionState&) {}

void Worker::terminate() {
  terminated_ = true;
  if (global_) global_->close();
  global_ = nullptr;
}

RefPtr<Promise> LockManager::request(const String&, const LockOptions&, RefPtr<LockGrantedCallback>) {
  RefPtr<Promise> p = Promise::create();
  p->rejectWithDOMException(DOMExceptionCode::NotSupportedError, "Web Locks are not available yet.");
  return p;
}

RefPtr<Promise> LockManager::query() { return Promise::resolved(PromiseValue()); }

}  // namespace web::webapi
