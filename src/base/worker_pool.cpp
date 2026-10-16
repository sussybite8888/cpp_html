// WorkerPool wave-0 stub (owner: codec-jpeg). Work runs synchronously on the
// calling thread; replies are still delivered through postCrossThread.
#include "base/worker_pool.h"

#include "base/event_loop.h"

namespace web {

WorkerPool& WorkerPool::shared() {
  static WorkerPool* pool = new WorkerPool();
  return *pool;
}

void WorkerPool::post(std::function<void()> work, EventLoop& replyLoop, std::function<void()> reply) {
  if (work) work();
  if (reply) replyLoop.postCrossThread(std::move(reply));
}

void WorkerPool::post(std::function<void()> work) {
  if (work) work();
}

size_t WorkerPool::threadCount() const { return 0; }

}  // namespace web
