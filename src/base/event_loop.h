// EventLoop: the HTML event loop's task queues, timers, virtual time and
// microtask checkpoint hook, independent of any platform loop
// (ARCHITECTURE.md §8.3). Frozen after wave 0 (package w0-existing).
//
// Model (HTML §8.1.7.3 "event loop processing model"): tasks are tagged with
// a TaskSource and an optional TaskGroup. Every posted task gets a global
// sequence number. runOneTask() picks, among all queues, the runnable task
// (its group not suspended) with the lowest sequence number; UserInteraction
// and Rendering tasks are promoted ahead of every other source, as Chrome's
// scheduler does. Due timers are moved into the Timer queue in deadline
// order and receive their sequence number at that moment. So a
// self-reposting task cannot starve timers or other sources. After the task a
// microtask checkpoint runs (with the task group's microtask runner when it
// has one), then the after-task hook (browser: "update the rendering").
// The loop never renders itself; it exposes nextTimerDeadline() so a driver
// (headless run-to-quiescence, SDL window) can sleep or poll.
//
// Microtasks: there is one FIFO microtask queue. With JS on, js installs a
// microtask enqueuer: every C++ microtask (queueMicrotask) becomes a QuickJS
// job, so C++ and JS microtasks interleave in FIFO order; js also installs
// the microtask runner that drains them. Without an enqueuer the C++ queue
// is used and drained by the checkpoint.
//
// Virtual time (headless): time advances only by jumping to the next timer
// deadline. While the virtual-time pauser returns true (fetches or decodes
// in flight), waitForWork blocks in real time on the cross-thread condition
// variable and does not advance virtual time (Chrome's
// pauseIfNetworkFetchesPending policy), so `setTimeout(f, 3000)` plus a
// 50 ms XHR completes the XHR first.
//
// Threading: everything is main-thread except postCrossThread(), which the
// network thread and the worker pool use to deliver completions; it wakes a
// blocking wait.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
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

class EventLoop;

// The tasks of one agent context (a Document or a WorkerGlobalScope). Every
// task and timer posted with a group can be dropped with cancelAll() (a
// navigated-away or detached document, whose lambdas capture raw pointers)
// or parked with setSuspended(true). Destroying the group cancels its tasks.
// A group may outlive the loops it posted to and vice versa.
class TaskGroup {
 public:
  TaskGroup();
  ~TaskGroup();
  TaskGroup(const TaskGroup&) = delete;
  TaskGroup& operator=(const TaskGroup&) = delete;

  // Drops every queued task and pending timer of the group. Tasks posted
  // afterwards run normally.
  void cancelAll();
  void setSuspended(bool suspended);
  bool isSuspended() const;
  // The microtask checkpoint after one of the group's tasks calls this
  // runner (a worker's runtime) instead of the loop's.
  void setMicrotaskRunner(std::function<void()> runner);

  // Shared with queued tasks so a destroyed group is detected safely.
  struct State {
    uint64_t generation = 0;
    bool suspended = false;
    bool alive = true;
    std::function<void()> microtaskRunner;
  };
  const std::shared_ptr<State>& state() const { return state_; }

 private:
  std::shared_ptr<State> state_;
};

class EventLoop {
 public:
  EventLoop();
  ~EventLoop();
  EventLoop(const EventLoop&) = delete;
  EventLoop& operator=(const EventLoop&) = delete;

  // The loop of the running page (main thread): the most recently
  // constructed loop that is still alive, or the one set explicitly. Used by
  // C++ code without a context, such as Promise continuations.
  static EventLoop* current();
  static void setCurrent(EventLoop* loop);

  // --- posting --------------------------------------------------------------
  void postTask(TaskSource source, Task task, TaskGroup* group = nullptr);
  // Fires after `delaySeconds` of loop time; returns an id for cancellation.
  TimerId postDelayedTask(TaskSource source, double delaySeconds, Task task, TaskGroup* group = nullptr);
  // Repeating timer (setInterval). The task runs every `intervalSeconds`.
  TimerId postRepeatingTask(TaskSource source, double intervalSeconds, Task task, TaskGroup* group = nullptr);
  void cancelTimer(TimerId id);
  // Queues a C++ microtask (through the enqueuer when one is installed).
  void queueMicrotask(Task task);
  // Thread-safe. Runs on the main thread as a Networking task.
  void postCrossThread(Task task);
  // Idle callbacks (requestIdleCallback): run when no task is runnable.
  void postIdleTask(Task task) { idleTasks_.push_back(std::move(task)); }
  // Drops every queued task, timer, microtask, idle and cross-thread task
  // (Page teardown, ARCHITECTURE.md §6.9 step 3).
  void clear();

  // --- running --------------------------------------------------------------
  // Runs runnable tasks (and a microtask checkpoint after each) until none
  // is runnable. Returns the number of tasks run. Does not wait.
  size_t runReadyTasks();
  // Runs one task (or one idle task) if any is runnable; false otherwise.
  bool runOneTask();
  void performMicrotaskCheckpoint();
  // Runs tasks until there is nothing pending at all (no timers, no work in
  // flight per the virtual-time pauser), or until `maxSeconds` of loop time
  // elapses. Blocks waiting for timers/cross-thread work. Returns true if
  // the loop became idle.
  bool runUntilIdle(double maxSeconds = 1e9);
  // Blocks until a task is runnable or `maxWaitSeconds` passes. With virtual
  // time it jumps to the next timer deadline instead, unless the pauser
  // reports work in flight (then it waits in real time without advancing).
  void waitForWork(double maxWaitSeconds);
  bool hasPendingWork() const;  // tasks, timers or microtasks (not idle callbacks)
  bool hasReadyTasks() const;
  // Loop time of the earliest timer, if any.
  std::optional<double> nextTimerDeadline() const;
  size_t pendingTimerCount() const;

  // --- time -----------------------------------------------------------------
  // Loop time in seconds. Real monotonic time unless virtual time is on.
  double now() const;
  void setVirtualTime(bool enabled);
  bool virtualTimeEnabled() const { return virtualTime_.has_value(); }
  void advanceVirtualTime(double seconds);
  // While `pauser()` returns true, virtual time does not advance.
  void setVirtualTimePauser(std::function<bool()> pauser) { virtualTimePauser_ = std::move(pauser); }

  // --- hooks ----------------------------------------------------------------
  // Installed by js: drains JS jobs (which include enqueued C++ microtasks).
  void setMicrotaskRunner(std::function<void()> runner) { microtaskRunner_ = std::move(runner); }
  // Installed by js: turns a C++ microtask into a JS job (one FIFO queue).
  void setMicrotaskEnqueuer(std::function<void(Task)> enqueuer) { microtaskEnqueuer_ = std::move(enqueuer); }
  // Called after each task + checkpoint; browser runs "update the
  // rendering" when a rendering opportunity is due.
  void setAfterTaskHook(std::function<void()> hook) { afterTask_ = std::move(hook); }
  // Runs C++ microtasks of the loop's own queue only.
  void runCppMicrotasks();

 private:
  struct QueuedTask {
    uint64_t sequence;
    Task task;
    std::shared_ptr<TaskGroup::State> group;
    uint64_t generation;
    TimerId timerId;  // non-zero for promoted timers (cancelTimer removes them)
  };
  struct Timer {
    TimerId id;
    double deadline;
    double interval;  // 0 for one-shot
    uint64_t order;   // FIFO among equal deadlines
    TaskSource source;
    Task task;
    std::shared_ptr<TaskGroup::State> group;
    uint64_t generation;
  };
  static bool isCancelled(const std::shared_ptr<TaskGroup::State>& g, uint64_t generation) {
    return g && (!g->alive || g->generation != generation);
  }
  static bool isSuspended(const std::shared_ptr<TaskGroup::State>& g) { return g && g->suspended; }
  void insertTimer(Timer timer);
  void drainCrossThread();
  void promoteDueTimers();
  void purgeCancelled();
  bool hasRunnableQueuedTask() const;
  bool pauserActive() const { return virtualTimePauser_ && virtualTimePauser_(); }

  std::deque<QueuedTask> queues_[static_cast<size_t>(TaskSource::Count)];
  std::vector<Timer> timers_;  // sorted by (deadline, order)
  std::deque<Task> microtasks_;
  std::vector<Task> idleTasks_;
  TimerId nextTimerId_ = 1;
  uint64_t nextSequence_ = 1;
  uint64_t nextTimerOrder_ = 1;
  bool inCheckpoint_ = false;
  std::optional<double> virtualTime_;
  std::function<void()> microtaskRunner_;
  std::function<void(Task)> microtaskEnqueuer_;
  std::function<bool()> virtualTimePauser_;
  std::function<void()> afterTask_;

  mutable std::mutex crossMutex_;
  std::condition_variable crossCv_;
  std::deque<Task> crossThreadTasks_;
};

}  // namespace web
