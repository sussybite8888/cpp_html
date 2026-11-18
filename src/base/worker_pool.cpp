// WorkerPool: a FIFO task queue served by a fixed set of threads (ARCHITECTURE.md §16).
#include "base/worker_pool.h"

#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#include "base/event_loop.h"

namespace web {

struct WorkerPool::Impl {
  std::mutex mutex;
  std::condition_variable wake, idle;
  std::deque<std::function<void()>> queue;
  std::vector<std::thread> threads;
  size_t threadTarget = 0;
  size_t running = 0;  // items being executed
  bool stopping = false;
  bool started = false;

  // Pool size: hardwareConcurrency - 2 (the main thread and the network thread keep a core each).
  static size_t chooseThreadCount() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    return 0;  // no threads in a single-threaded WebAssembly build: work runs synchronously
#elif defined(__EMSCRIPTEN_PTHREADS__)
    // html_web: every thread is a Web Worker from the pool the module starts with (apps/html_web, -sPTHREAD_POOL_SIZE,
    // which counts these four). One created beyond that pool would only start once the main thread returned to the
    // browser, so a waitForIdle() on the main thread could wait for it forever.
    {
      const unsigned hc = std::thread::hardware_concurrency();  // navigator.hardwareConcurrency
      return std::min<size_t>(hc > 2 ? hc - 2 : 0, 4);
    }
#endif
    if (const char* env = std::getenv("CPP_HTML_WORKER_THREADS")) {
      char* end = nullptr;
      long v = std::strtol(env, &end, 10);
      if (end != env && v >= 0) return static_cast<size_t>(std::min(v, 64L));
    }
    unsigned hc = std::thread::hardware_concurrency();
    return hc > 2 ? hc - 2 : 0;
  }

  void loop() {
    std::unique_lock<std::mutex> lock(mutex);
    for (;;) {
      wake.wait(lock, [&] { return stopping || !queue.empty(); });
      if (queue.empty()) return;  // stopping with nothing left
      std::function<void()> task = std::move(queue.front());
      queue.pop_front();
      ++running;
      lock.unlock();
      task();
      task = nullptr;  // destroy captures outside the lock
      lock.lock();
      --running;
      if (queue.empty() && running == 0) idle.notify_all();
    }
  }

  // Called with the lock held; starts the threads on first use.
  void ensureStarted() {
    if (started) return;
    started = true;
    threadTarget = chooseThreadCount();
    for (size_t i = 0; i < threadTarget; ++i) {
      try {
        threads.emplace_back([this] { loop(); });
      } catch (const std::system_error&) {  // out of threads: run with the ones we have (maybe none: synchronous)
        threadTarget = threads.size();
        break;
      }
    }
  }

  // At exit: finish queued work, then join, so no thread runs during static destruction.
  void shutdown() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      stopping = true;
    }
    wake.notify_all();
    for (std::thread& t : threads) t.join();
    threads.clear();
  }
};

WorkerPool::WorkerPool() : impl_(new Impl) {}

WorkerPool& WorkerPool::shared() {
  static WorkerPool* pool = [] {
    auto* p = new WorkerPool();
    std::atexit([] { shared().impl_->shutdown(); });
    return p;
  }();
  return *pool;
}

void WorkerPool::post(std::function<void()> work, EventLoop& replyLoop, std::function<void()> reply) {
  EventLoop* loop = &replyLoop;
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
  // html_web_st (no threads): the work runs as a task of its own on the reply loop, so the caller's task stays short and
  // the host's frame budget (WebHost::tick) is checked between them; the reply follows in the same task. waitForIdle()
  // has nothing to wait for (a queued item that never runs only frees its captures with the loop).
  if (work) {
    loop->postCrossThread([work = std::move(work), reply = std::move(reply)]() mutable {
      work();
      if (reply) reply();
    });
    return;
  }
#endif
  post([work = std::move(work), loop, reply = std::move(reply)]() mutable {
    if (work) work();
    if (reply) loop->postCrossThread(std::move(reply));
  });
}

void WorkerPool::post(std::function<void()> work) {
  if (!work) return;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->ensureStarted();
    if (impl_->threadTarget > 0 && !impl_->stopping) {
      impl_->queue.push_back(std::move(work));
      impl_->wake.notify_one();
      return;
    }
  }
  work();  // zero threads (or shutting down): run synchronously
}

size_t WorkerPool::threadCount() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->ensureStarted();
  return impl_->threadTarget;
}

void WorkerPool::waitForIdle() {
  std::unique_lock<std::mutex> lock(impl_->mutex);
  impl_->idle.wait(lock, [&] { return impl_->queue.empty() && impl_->running == 0; });
}

}  // namespace web
