// ExecutionContext (ARCHITECTURE.md §6.10): what APIs exposed to both Window
// and workers (URL, encoding, Blob, fetch, streams, AbortSignal.timeout,
// MessageChannel, performance, crypto, timers, WebSocket, IndexedDB,
// structuredClone) receive instead of a dom::Document.
//
// Implemented by dom::Document for Window realms (the Window-specific parts
// come from its DocumentHost) and by webapi::WorkerGlobalScope for dedicated
// workers. Owner after wave 0: dom-core-shadow-custom.
#pragma once

#include <string>
#include <vector>

#include "base/string.h"

namespace web {
class EventLoop;
class TaskGroup;
}  // namespace web
namespace web::loader {
class ResourceFetcher;
}
namespace web::url {
class URL;
}

namespace web::dom {

class Document;
class DOMTimerManager;
class ExecutionContext;

// Notified once when the context is destroyed (document detached from its
// frame or destroyed, worker terminated). Observers unregister themselves or
// are dropped after the notification.
class ContextDestroyedObserver {
 public:
  virtual ~ContextDestroyedObserver() = default;
  virtual void contextDestroyed(ExecutionContext& context) = 0;
};

class ExecutionContext {
 public:
  virtual ~ExecutionContext();
  virtual EventLoop& eventLoop() = 0;
  virtual TaskGroup& taskGroup() = 0;                 // cancelled/suspended with the context (§8.3)
  virtual loader::ResourceFetcher& fetcher() = 0;
  virtual const url::URL& url() const = 0;
  virtual const url::URL& baseURL() const = 0;
  virtual const std::string& origin() const = 0;      // serialized; "null" for opaque
  virtual const std::string& storageKey() const = 0;  // "file://" for every file: document (§12)
  virtual bool isSecureContext() const = 0;
  virtual bool isWindowContext() const = 0;
  virtual DOMTimerManager& timers() = 0;              // dom/timers.h
  virtual void reportException(const String& message, const url::URL&, int line, int column) = 0;
  virtual Document* responsibleDocument() = 0;        // null in workers

  void addContextDestroyedObserver(ContextDestroyedObserver* observer);
  void removeContextDestroyedObserver(ContextDestroyedObserver* observer);
  bool isContextDestroyed() const { return destroyed_; }

  // Runs the "context destroyed" steps once: cancels the task group, clears
  // the timers and notifies the observers. Called by the implementer (a
  // Document when it is detached from its frame or destroyed; a worker
  // global when it terminates).
  void notifyContextDestroyed();

 private:
  std::vector<ContextDestroyedObserver*> observers_;
  std::vector<ContextDestroyedObserver*> notifying_;  // the observers of a notification in progress (nulled on removal)
  bool destroyed_ = false;
};

}  // namespace web::dom
