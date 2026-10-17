// WorkerPool: a fixed pool of threads for pure kernels on plain buffers
// (image decode, blur, gradient generation, resampling), ARCHITECTURE.md §16.
// Results return to the main thread through EventLoop::postCrossThread.
//
// The pool has max(hardwareConcurrency - 2, 0) threads, started on first use.
// With zero threads (a machine with <= 2 cores, or CPP_HTML_WORKER_THREADS=0)
// work runs synchronously on the calling thread and the reply is still delivered
// as a cross-thread task, so callers always see the asynchronous shape.
// CPP_HTML_WORKER_THREADS=<n> overrides the thread count.
//
// Work items must be pure: no DOM, JS, RefCounted (non-atomic) objects shared
// with the main thread, or cpp_canvas path state.
#pragma once

#include <cstddef>
#include <functional>

namespace web {

class EventLoop;

class WorkerPool {
 public:
  // The process-wide pool.
  static WorkerPool& shared();

  // Runs `work` on a pool thread, then `reply` on `replyLoop`'s thread as a
  // cross-thread task. `reply` may be empty. `replyLoop` must stay alive until
  // the reply was posted (call waitForIdle() before destroying it).
  void post(std::function<void()> work, EventLoop& replyLoop, std::function<void()> reply);
  // Runs `work` on a pool thread with no reply.
  void post(std::function<void()> work);

  // Number of pool threads (0 when work runs synchronously).
  size_t threadCount() const;
  // True when work runs on other threads.
  bool isParallel() const { return threadCount() > 0; }
  // Blocks until every posted work item has finished and its reply was posted.
  void waitForIdle();

  WorkerPool(const WorkerPool&) = delete;
  WorkerPool& operator=(const WorkerPool&) = delete;

 private:
  WorkerPool();
  struct Impl;
  Impl* impl_;
};

}  // namespace web
