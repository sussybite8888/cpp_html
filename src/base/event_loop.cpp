// EventLoop (ARCHITECTURE.md §8.3; HTML §8.1.7.3 event loop processing
// model). Frozen after wave 0 (package w0-existing).
#include "base/event_loop.h"

#include <algorithm>
#include <chrono>

#include "base/time.h"

namespace web {

// --- TaskGroup -------------------------------------------------------------------------

TaskGroup::TaskGroup() : state_(std::make_shared<State>()) {}

TaskGroup::~TaskGroup() {
  state_->alive = false;
  state_->microtaskRunner = nullptr;
}

void TaskGroup::cancelAll() { ++state_->generation; }
void TaskGroup::setSuspended(bool suspended) { state_->suspended = suspended; }
bool TaskGroup::isSuspended() const { return state_->suspended; }
void TaskGroup::setMicrotaskRunner(std::function<void()> runner) { state_->microtaskRunner = std::move(runner); }

// --- current loop ------------------------------------------------------------------------

namespace {
std::vector<EventLoop*>& loopStack() {
  static auto* stack = new std::vector<EventLoop*>();
  return *stack;
}
EventLoop* g_explicitCurrent = nullptr;
}  // namespace

EventLoop* EventLoop::current() {
  if (g_explicitCurrent) return g_explicitCurrent;
  auto& stack = loopStack();
  return stack.empty() ? nullptr : stack.back();
}

void EventLoop::setCurrent(EventLoop* loop) { g_explicitCurrent = loop; }

EventLoop::EventLoop() { loopStack().push_back(this); }

EventLoop::~EventLoop() {
  auto& stack = loopStack();
  stack.erase(std::remove(stack.begin(), stack.end(), this), stack.end());
  if (g_explicitCurrent == this) g_explicitCurrent = nullptr;
}

// --- time ------------------------------------------------------------------------------------

double EventLoop::now() const { return virtualTime_ ? *virtualTime_ : monotonicNow(); }

void EventLoop::setVirtualTime(bool enabled) {
  if (enabled && !virtualTime_)
    virtualTime_ = monotonicNow();
  else if (!enabled)
    virtualTime_.reset();
}

void EventLoop::advanceVirtualTime(double seconds) {
  if (virtualTime_) *virtualTime_ += std::max(0.0, seconds);
}

// --- posting -------------------------------------------------------------------------------

void EventLoop::postTask(TaskSource source, Task task, TaskGroup* group) {
  std::shared_ptr<TaskGroup::State> g = group ? group->state() : nullptr;
  uint64_t generation = g ? g->generation : 0;
  queues_[static_cast<size_t>(source)].push_back(QueuedTask{nextSequence_++, std::move(task), std::move(g), generation, 0});
}

void EventLoop::insertTimer(Timer timer) {
  auto it = std::upper_bound(timers_.begin(), timers_.end(), timer, [](const Timer& a, const Timer& b) {
    return a.deadline < b.deadline || (a.deadline == b.deadline && a.order < b.order);
  });
  timers_.insert(it, std::move(timer));
}

TimerId EventLoop::postDelayedTask(TaskSource source, double delaySeconds, Task task, TaskGroup* group) {
  std::shared_ptr<TaskGroup::State> g = group ? group->state() : nullptr;
  uint64_t generation = g ? g->generation : 0;
  TimerId id = nextTimerId_++;
  insertTimer(Timer{id, now() + std::max(0.0, delaySeconds), 0, nextTimerOrder_++, source, std::move(task), std::move(g), generation});
  return id;
}

TimerId EventLoop::postRepeatingTask(TaskSource source, double intervalSeconds, Task task, TaskGroup* group) {
  std::shared_ptr<TaskGroup::State> g = group ? group->state() : nullptr;
  uint64_t generation = g ? g->generation : 0;
  TimerId id = nextTimerId_++;
  double interval = std::max(0.0, intervalSeconds);
  // A zero interval still has to yield to other tasks; one nanosecond keeps
  // the deadline strictly increasing.
  insertTimer(Timer{id, now() + interval, std::max(interval, 1e-9), nextTimerOrder_++, source, std::move(task), std::move(g),
                    generation});
  return id;
}

void EventLoop::cancelTimer(TimerId id) {
  if (!id) return;
  timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [&](const Timer& t) { return t.id == id; }), timers_.end());
  auto& q = queues_[static_cast<size_t>(TaskSource::Timer)];
  q.erase(std::remove_if(q.begin(), q.end(), [&](const QueuedTask& t) { return t.timerId == id; }), q.end());
  for (auto& queue : queues_) {
    if (&queue == &q) continue;
    queue.erase(std::remove_if(queue.begin(), queue.end(), [&](const QueuedTask& t) { return t.timerId == id; }), queue.end());
  }
}

void EventLoop::queueMicrotask(Task task) {
  if (microtaskEnqueuer_)
    microtaskEnqueuer_(std::move(task));
  else
    microtasks_.push_back(std::move(task));
}

void EventLoop::postCrossThread(Task task) {
  {
    std::lock_guard<std::mutex> lock(crossMutex_);
    crossThreadTasks_.push_back(std::move(task));
  }
  crossCv_.notify_all();
}

void EventLoop::clear() {
  for (auto& q : queues_) q.clear();
  timers_.clear();
  microtasks_.clear();
  idleTasks_.clear();
  std::deque<Task> cross;
  {
    std::lock_guard<std::mutex> lock(crossMutex_);
    cross.swap(crossThreadTasks_);
  }
  // `cross` is destroyed outside the lock (captured objects may post).
}

// --- selection -----------------------------------------------------------------------------

void EventLoop::drainCrossThread() {
  std::deque<Task> taken;
  {
    std::lock_guard<std::mutex> lock(crossMutex_);
    taken.swap(crossThreadTasks_);
  }
  for (auto& t : taken) postTask(TaskSource::Networking, std::move(t));
}

void EventLoop::promoteDueTimers() {
  // Due timers enter the Timer queue in deadline order and get their
  // sequence number now, so they interleave fairly with other sources.
  // Repeating timers re-enter for their next occurrence, which is only
  // considered by the next pass (no unbounded catch-up loop).
  double t = now();
  size_t due = 0;
  while (due < timers_.size() && timers_[due].deadline <= t) ++due;
  if (!due) return;
  std::vector<Timer> fired(std::make_move_iterator(timers_.begin()), std::make_move_iterator(timers_.begin() + due));
  timers_.erase(timers_.begin(), timers_.begin() + due);
  for (Timer& timer : fired) {
    if (isCancelled(timer.group, timer.generation)) continue;
    if (timer.interval > 0) {
      Timer again{timer.id, std::max(timer.deadline + timer.interval, t), timer.interval, nextTimerOrder_++, timer.source,
                  timer.task, timer.group, timer.generation};
      insertTimer(std::move(again));
    }
    queues_[static_cast<size_t>(TaskSource::Timer)].push_back(
        QueuedTask{nextSequence_++, std::move(timer.task), std::move(timer.group), timer.generation, timer.id});
  }
}

void EventLoop::purgeCancelled() {
  for (auto& q : queues_)
    q.erase(std::remove_if(q.begin(), q.end(), [](const QueuedTask& t) { return isCancelled(t.group, t.generation); }), q.end());
  timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [](const Timer& t) { return isCancelled(t.group, t.generation); }),
                timers_.end());
}

bool EventLoop::hasRunnableQueuedTask() const {
  for (const auto& q : queues_)
    for (const QueuedTask& t : q)
      if (!isCancelled(t.group, t.generation) && !isSuspended(t.group)) return true;
  return false;
}

bool EventLoop::hasReadyTasks() const {
  if (hasRunnableQueuedTask()) return true;
  double t = now();
  for (const Timer& timer : timers_) {
    if (timer.deadline > t) break;
    if (!isCancelled(timer.group, timer.generation) && !isSuspended(timer.group)) return true;
  }
  std::lock_guard<std::mutex> lock(crossMutex_);
  return !crossThreadTasks_.empty();
}

bool EventLoop::hasPendingWork() const {
  if (hasReadyTasks() || !microtasks_.empty()) return true;
  for (const Timer& timer : timers_)
    if (!isCancelled(timer.group, timer.generation) && !isSuspended(timer.group)) return true;
  return false;
}

std::optional<double> EventLoop::nextTimerDeadline() const {
  for (const Timer& timer : timers_)
    if (!isCancelled(timer.group, timer.generation) && !isSuspended(timer.group)) return timer.deadline;
  return std::nullopt;
}

size_t EventLoop::pendingTimerCount() const {
  size_t n = 0;
  for (const Timer& timer : timers_) n += !isCancelled(timer.group, timer.generation);
  return n;
}

bool EventLoop::runOneTask() {
  drainCrossThread();
  promoteDueTimers();
  purgeCancelled();

  // HTML §8.1.7.3 step 2: choose a task queue. The runnable task with the
  // lowest global sequence number wins; UserInteraction and Rendering are
  // promoted ahead of every other source (Chrome's prioritisation).
  auto firstRunnable = [](std::deque<QueuedTask>& q) -> std::deque<QueuedTask>::iterator {
    for (auto it = q.begin(); it != q.end(); ++it)
      if (!isSuspended(it->group)) return it;
    return q.end();
  };
  auto pick = [&](bool promoted, std::deque<QueuedTask>*& bestQueue, std::deque<QueuedTask>::iterator& bestIt) {
    for (size_t i = 0; i < static_cast<size_t>(TaskSource::Count); ++i) {
      auto source = static_cast<TaskSource>(i);
      bool isPromoted = source == TaskSource::UserInteraction || source == TaskSource::Rendering;
      if (isPromoted != promoted) continue;
      auto& q = queues_[i];
      auto it = firstRunnable(q);
      if (it == q.end()) continue;
      if (!bestQueue || it->sequence < bestIt->sequence) {
        bestQueue = &q;
        bestIt = it;
      }
    }
  };
  std::deque<QueuedTask>* bestQueue = nullptr;
  std::deque<QueuedTask>::iterator bestIt;
  pick(true, bestQueue, bestIt);
  if (!bestQueue) pick(false, bestQueue, bestIt);

  if (bestQueue) {
    QueuedTask task = std::move(*bestIt);
    bestQueue->erase(bestIt);
    if (task.task) task.task();
    // Microtask checkpoint with the agent's runner (a worker task drains the
    // worker's runtime).
    if (task.group && task.group->alive && task.group->microtaskRunner) {
      std::function<void()> runner = task.group->microtaskRunner;
      runner();
      runCppMicrotasks();
    } else {
      performMicrotaskCheckpoint();
    }
    if (afterTask_) afterTask_();
    return true;
  }
  if (!idleTasks_.empty()) {
    Task task = std::move(idleTasks_.front());
    idleTasks_.erase(idleTasks_.begin());
    if (task) task();
    performMicrotaskCheckpoint();
    if (afterTask_) afterTask_();
    return true;
  }
  return false;
}

size_t EventLoop::runReadyTasks() {
  size_t n = 0;
  while (hasReadyTasks() && runOneTask()) ++n;
  return n;
}

void EventLoop::runCppMicrotasks() {
  while (!microtasks_.empty()) {
    Task t = std::move(microtasks_.front());
    microtasks_.pop_front();
    if (t) t();
  }
}

void EventLoop::performMicrotaskCheckpoint() {
  // HTML §8.1.7.4 "perform a microtask checkpoint" (reentrancy guard).
  if (inCheckpoint_) return;
  inCheckpoint_ = true;
  if (microtaskRunner_) microtaskRunner_();
  runCppMicrotasks();
  inCheckpoint_ = false;
}

void EventLoop::waitForWork(double maxWaitSeconds) {
  if (hasReadyTasks()) return;
  maxWaitSeconds = std::max(0.0, maxWaitSeconds);
  if (virtualTime_) {
    if (pauserActive()) {
      // Work is in flight: block in real time until a cross-thread
      // completion arrives or the pauser releases, without advancing
      // virtual time.
      double realDeadline = monotonicNow() + maxWaitSeconds;
      while (true) {
        {
          std::unique_lock<std::mutex> lock(crossMutex_);
          if (!crossThreadTasks_.empty()) return;
          double remaining = realDeadline - monotonicNow();
          if (remaining <= 0) return;
          crossCv_.wait_for(lock, std::chrono::duration<double>(std::min(remaining, 0.01)));
          if (!crossThreadTasks_.empty()) return;
        }
        if (!pauserActive() || hasReadyTasks()) return;
      }
    }
    // Jump straight to the next deadline (bounded by the wait).
    if (auto d = nextTimerDeadline()) {
      *virtualTime_ = std::max(*virtualTime_, std::min(*d, *virtualTime_ + maxWaitSeconds));
      return;
    }
    // No timers: cross-thread work is the only thing that can arrive.
    std::unique_lock<std::mutex> lock(crossMutex_);
    if (crossThreadTasks_.empty()) crossCv_.wait_for(lock, std::chrono::duration<double>(std::min(maxWaitSeconds, 0.01)));
    return;
  }
  double wait = maxWaitSeconds;
  if (auto d = nextTimerDeadline()) wait = std::min(wait, std::max(0.0, *d - now()));
  std::unique_lock<std::mutex> lock(crossMutex_);
  if (crossThreadTasks_.empty()) crossCv_.wait_for(lock, std::chrono::duration<double>(wait));
}

bool EventLoop::runUntilIdle(double maxSeconds) {
  double start = now();
  while (true) {
    runReadyTasks();
    if (!hasPendingWork() && !pauserActive()) {
      std::lock_guard<std::mutex> lock(crossMutex_);
      if (crossThreadTasks_.empty()) return true;
      continue;
    }
    double elapsed = now() - start;
    if (elapsed >= maxSeconds) return false;
    waitForWork(maxSeconds - elapsed);
  }
}

}  // namespace web
