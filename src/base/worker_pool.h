// WorkerPool: an optional pool of threads for pure kernels on plain buffers
// (image decode, blur, gradient generation, resampling), ARCHITECTURE.md §16.
// Results return to the main thread through EventLoop::postCrossThread.
//
// Owner: codec-jpeg (wave 2) makes it real (a fixed pool of
// hardwareConcurrency - 2 threads). The wave-0 stub (w0-existing) runs the
// work synchronously on the calling thread and still delivers the reply as a
// cross-thread task, so callers already have the asynchronous shape.
#pragma once

#include <cstddef>
#include <functional>

namespace web {

class EventLoop;

class WorkerPool {
 public:
  // The process-wide pool.
  static WorkerPool& shared();

  // Runs `work` on a pool thread (never touching DOM, JS or cpp_canvas
  // path state), then `reply` on `replyLoop`'s thread as a cross-thread
  // task. `reply` may be empty.
  void post(std::function<void()> work, EventLoop& replyLoop, std::function<void()> reply);
  // Runs `work` on a pool thread with no reply.
  void post(std::function<void()> work);

  // Number of pool threads (0 for the synchronous stub).
  size_t threadCount() const;
  // True when work runs on other threads.
  bool isParallel() const { return threadCount() > 0; }
};

}  // namespace web
