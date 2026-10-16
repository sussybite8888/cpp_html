// Dedicated workers (HTML §10) and Web Locks. WorkerGlobalScope implements dom::ExecutionContext with its own
// js::Runtime and js::Realm on the main thread and its own TaskGroup on the page loop (ARCHITECTURE.md §6.10,
// §16); importScripts, timers (dom::DOMTimerManager), fetch, console, self.location and a navigator subset.
// SharedWorker and ServiceWorker are not exposed. Owner after wave 0: webapi-messaging-workers.
// Wave 0: WorkerGlobalScope is a complete ExecutionContext (loop, task group, timers, URLs); Worker validates its
// URL and stays idle (no script runs); LockManager rejects requests with NotSupportedError.
#pragma once

#include <memory>

#include "base/event_loop.h"
#include "dom/abort_controller.h"
#include "dom/execution_context.h"
#include "dom/timers.h"
#include "loader/resource_loader.h"
#include "url/url.h"
#include "webapi/messaging/messaging.h"

namespace web::js {
class Runtime;
class Realm;
}  // namespace web::js
namespace web::loader {
class ResourceFetcher;
}

namespace web::webapi {

enum class WorkerType : uint8_t { Classic, Module };
struct WorkerOptions {
  WorkerType type = WorkerType::Classic;
  loader::CredentialsMode credentials = loader::CredentialsMode::SameOrigin;
  String name = String::emptyString();
};

class WorkerLocation final : public RefCounted<WorkerLocation>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit WorkerLocation(url::URL u) : url_(std::move(u)) {}
  String href() const { return String::fromUtf8(url_.serialize()); }
  String origin() const { return String::fromUtf8(url_.origin()); }
  String protocol() const { return String::fromUtf8(url_.protocol()); }
  String host() const { return String::fromUtf8(url_.serializeHost()); }
  String hostname() const { return String::fromUtf8(url_.hostname()); }
  String port() const { return String::fromUtf8(url_.portString()); }
  String pathname() const { return String::fromUtf8(url_.pathname()); }
  String search() const { return String::fromUtf8(url_.search()); }
  String hash() const { return String::fromUtf8(url_.hash()); }

 private:
  url::URL url_;
};

// HTML §10.2.1 WorkerGlobalScope and §10.2.2 DedicatedWorkerGlobalScope (one C++ class; the IDL split is the
// bindings' concern).
class WorkerGlobalScope : public dom::EventTarget, public dom::ExecutionContext {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init {
    url::URL url;
    std::string origin;      // the owner's origin (opaque "null" for file: owners)
    std::string storageKey;  // the owner's storage key
    bool secureContext = true;
    String name;
    EventLoop* loop = nullptr;
    loader::ResourceFetcher* fetcher = nullptr;
  };
  static RefPtr<WorkerGlobalScope> create(const Init& init);
  ~WorkerGlobalScope() override;

  WorkerGlobalScope& self() { return *this; }
  WorkerLocation& location();
  String name() const { return name_; }
  void importScripts(const std::vector<String>& urls, ExceptionState&);
  void postMessage(const js::ScriptValue& message, const std::vector<js::ScriptValue>& transfer, ExceptionState&);
  void close();  // HTML §10.2.1 "closing" flag: no further tasks run
  bool isClosing() const { return closing_; }
  js::Realm* realm() const { return realm_.get(); }
  js::Runtime* runtime() const { return runtime_.get(); }

  // dom::ExecutionContext
  EventLoop& eventLoop() override { return *loop_; }
  TaskGroup& taskGroup() override { return taskGroup_; }
  loader::ResourceFetcher& fetcher() override { return *fetcher_; }
  const url::URL& url() const override { return url_; }
  const url::URL& baseURL() const override { return url_; }
  const std::string& origin() const override { return origin_; }
  const std::string& storageKey() const override { return storageKey_; }
  bool isSecureContext() const override { return secure_; }
  bool isWindowContext() const override { return false; }
  dom::DOMTimerManager& timers() override { return *timers_; }
  void reportException(const String& message, const url::URL&, int line, int column) override;
  dom::Document* responsibleDocument() override { return nullptr; }

 protected:
  explicit WorkerGlobalScope(const Init& init);

 private:
  url::URL url_;
  std::string origin_, storageKey_;
  bool secure_ = true, closing_ = false;
  String name_;
  EventLoop* loop_;
  loader::ResourceFetcher* fetcher_;
  TaskGroup taskGroup_;
  std::unique_ptr<dom::DOMTimerManager> timers_;
  RefPtr<WorkerLocation> location_;
  std::unique_ptr<js::Runtime> runtime_;
  std::unique_ptr<js::Realm> realm_;
};

// HTML §10.2.6.3 Worker (the owner side).
class Worker final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Worker> create(dom::ExecutionContext&, const String& scriptURL, const WorkerOptions&, ExceptionState&);
  ~Worker() override;
  void postMessage(const js::ScriptValue& message, const std::vector<js::ScriptValue>& transfer, ExceptionState&);
  void terminate();
  dom::ExecutionContext& ownerContext() const { return *context_; }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return !terminated_ && hasAnyEventListeners(); }

 private:
  Worker(dom::ExecutionContext& context, url::URL u) : context_(&context), url_(std::move(u)) {}
  dom::ExecutionContext* context_;
  url::URL url_;
  RefPtr<WorkerGlobalScope> global_;
  bool terminated_ = false;
};

// --- Web Locks (navigator.locks) ------------------------------------------------------------------------------

enum class LockMode : uint8_t { Exclusive, Shared };
struct LockOptions {
  LockMode mode = LockMode::Exclusive;
  bool ifAvailable = false;
  bool steal = false;
  RefPtr<dom::AbortSignal> signal;
};
class Lock final : public RefCounted<Lock>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  Lock(String name, LockMode mode) : name_(std::move(name)), mode_(mode) {}
  const String& name() const { return name_; }
  LockMode mode() const { return mode_; }

 private:
  String name_;
  LockMode mode_;
};
class LockGrantedCallback : public RefCounted<LockGrantedCallback> {
 public:
  ~LockGrantedCallback() override = default;
  virtual RefPtr<Promise> call(Lock* lock) = 0;  // the callback's (promise) result
};
class LockManager final : public RefCounted<LockManager>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<LockManager> create(dom::ExecutionContext&) { return makeRef<LockManager>(); }
  RefPtr<Promise> request(const String& name, const LockOptions&, RefPtr<LockGrantedCallback> callback);
  RefPtr<Promise> query();  // LockManagerSnapshot
};

}  // namespace web::webapi
