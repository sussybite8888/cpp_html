// EventLoop: the HTML event loop's task queues, timers and microtask
// checkpoint hook, independent of any platform loop.
//
// Model (HTML §8.1.7): tasks are tagged with a TaskSource; the loop runs one
// task from the oldest-ready queue, then performs a microtask checkpoint. The
// browser module drives rendering opportunities (see browser/page.h); the
// loop itself knows nothing about rendering, it exposes "next deadline" so a
// driver (headless run-to-quiescence, SDL window, emscripten main loop) can
// sleep or poll.
//
// Threading: tasks are posted and run on the main thread. postCrossThread()
// is the one thread-safe entry point, used by the network thread to deliver
// completions; it wakes a blocking wait.
//
// Microtasks: JS promise jobs live inside QuickJS; the js module installs a
// microtask runner (runMicrotasks) that drains JS jobs and then DOM
// microtasks (MutationObserver notification, custom element reactions). Code
// without JS gets the DOM-only queue. queueMicrotask() posts a C++ microtask.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

namespace web {

enum class TaskSource : uint8_t {
  DOMManipulation,
  UserInteraction,
  Networking,
  Navigation,
  Timer,
  Rendering,  // rAF-adjacent bookkeeping, not the rendering steps themselves
  Media,
  PostedMessage,
  WebSocket,
  Microtask,  // internal
  Idle,
  Count
};

using Task = std::function<void()>;
using TimerId = uint64_t;

class EventLoop {
 public:
  EventLoop();
  ~EventLoop();
  EventLoop(const EventLoop&) = delete;
  EventLoop& operator=(const EventLoop&) = delete;

  // --- posting --------------------------------------------------------------
  void postTask(TaskSource source, Task task);
  // Fires after `delaySeconds` of loop time; returns an id for cancellation.
  TimerId postDelayedTask(TaskSource source, double delaySeconds, Task task);
  // Repeating timer (setInterval). The task runs every `intervalSeconds`.
  TimerId postRepeatingTask(TaskSource source, double intervalSeconds, Task task);
  void cancelTimer(TimerId id);
  void queueMicrotask(Task task);
  // Thread-safe. Runs on the main thread as a Networking task.
  void postCrossThread(Task task);

  // --- running --------------------------------------------------------------
  // Runs ready tasks (and a microtask checkpoint after each) until none are
  // ready. Returns the number of tasks run. Does not wait.
  size_t runReadyTasks();
  // Runs one task if any is ready; returns false otherwise.
  bool runOneTask();
  void performMicrotaskCheckpoint();
  // Runs tasks until there is nothing pending at all (no timers), or until
  // `maxSeconds` of loop time elapses. Blocks waiting for timers/cross-thread
  // work. Returns true if the loop became idle.
  bool runUntilIdle(double maxSeconds = 1e9);
  // Blocks until a task is ready or `maxWaitSeconds` passes.
  void waitForWork(double maxWaitSeconds);
  bool hasPendingWork() const;  // tasks or timers (not idle callbacks)
  bool hasReadyTasks() const;
  // Loop time of the earliest timer, if any.
  std::optional<double> nextTimerDeadline() const;
  size_t pendingTimerCount() const { return timers_.size(); }

  // --- time -----------------------------------------------------------------
  // Loop time in seconds. Real monotonic time unless virtual time is on, in
  // which case it advances only through advanceVirtualTime()/runUntilIdle
  // (which jumps to the next timer deadline instead of sleeping).
  double now() const;
  void setVirtualTime(bool enabled);
  bool virtualTimeEnabled() const { return virtualTime_.has_value(); }
  void advanceVirtualTime(double seconds);

  // --- hooks ----------------------------------------------------------------
  // Installed by the js module: drains JS jobs then C++ microtasks.
  void setMicrotaskRunner(std::function<void()> runner) { microtaskRunner_ = std::move(runner); }
  // Called after each task + checkpoint, used by browser to run "update the
  // rendering" when a rendering opportunity is due.
  void setAfterTaskHook(std::function<void()> hook) { afterTask_ = std::move(hook); }
  // Runs C++ microtasks only (the js runner calls this after JS jobs).
  void runCppMicrotasks();

  // Idle callbacks (requestIdleCallback): run when no task is ready.
  void postIdleTask(Task task) { idleTasks_.push_back(std::move(task)); }

 private:
  struct Timer {
    TimerId id;
    double deadline;
    double interval;  // 0 for one-shot
    TaskSource source;
    Task task;
  };
  void drainCrossThread();
  std::optional<Timer> takeDueTimer();

  std::deque<Task> queues_[static_cast<size_t>(TaskSource::Count)];
  std::vector<Timer> timers_;  // sorted by deadline
  std::deque<Task> microtasks_;
  std::vector<Task> idleTasks_;
  TimerId nextTimerId_ = 1;
  bool inCheckpoint_ = false;
  std::optional<double> virtualTime_;
  std::function<void()> microtaskRunner_;
  std::function<void()> afterTask_;

  mutable std::mutex crossMutex_;
  std::condition_variable crossCv_;
  std::deque<Task> crossThreadTasks_;
};

}  // namespace web
