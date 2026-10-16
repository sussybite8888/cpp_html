#include "base/event_loop.h"

#include <algorithm>
#include <chrono>

#include "base/time.h"

namespace web {

EventLoop::EventLoop() = default;
EventLoop::~EventLoop() = default;

double EventLoop::now() const { return virtualTime_ ? *virtualTime_ : monotonicNow(); }

void EventLoop::setVirtualTime(bool enabled) {
  if (enabled && !virtualTime_)
    virtualTime_ = monotonicNow();
  else if (!enabled)
    virtualTime_.reset();
}

void EventLoop::advanceVirtualTime(double seconds) {
  if (virtualTime_) *virtualTime_ += seconds;
}

void EventLoop::postTask(TaskSource source, Task task) { queues_[static_cast<size_t>(source)].push_back(std::move(task)); }

TimerId EventLoop::postDelayedTask(TaskSource source, double delaySeconds, Task task) {
  Timer t{nextTimerId_++, now() + std::max(0.0, delaySeconds), 0, source, std::move(task)};
  auto it = std::upper_bound(timers_.begin(), timers_.end(), t.deadline,
                             [](double d, const Timer& x) { return d < x.deadline; });
  timers_.insert(it, std::move(t));
  return nextTimerId_ - 1;
}

TimerId EventLoop::postRepeatingTask(TaskSource source, double intervalSeconds, Task task) {
  TimerId id = postDelayedTask(source, intervalSeconds, std::move(task));
  for (auto& t : timers_)
    if (t.id == id) t.interval = std::max(intervalSeconds, 0.0);
  return id;
}

void EventLoop::cancelTimer(TimerId id) {
  timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [&](const Timer& t) { return t.id == id; }), timers_.end());
}

void EventLoop::queueMicrotask(Task task) { microtasks_.push_back(std::move(task)); }

void EventLoop::postCrossThread(Task task) {
  {
    std::lock_guard<std::mutex> lock(crossMutex_);
    crossThreadTasks_.push_back(std::move(task));
  }
  crossCv_.notify_all();
}

void EventLoop::drainCrossThread() {
  std::deque<Task> taken;
  {
    std::lock_guard<std::mutex> lock(crossMutex_);
    taken.swap(crossThreadTasks_);
  }
  for (auto& t : taken) queues_[static_cast<size_t>(TaskSource::Networking)].push_back(std::move(t));
}

std::optional<EventLoop::Timer> EventLoop::takeDueTimer() {
  if (timers_.empty() || timers_.front().deadline > now()) return std::nullopt;
  Timer t = std::move(timers_.front());
  timers_.erase(timers_.begin());
  if (t.interval > 0) {
    Timer again{t.id, std::max(t.deadline + t.interval, now()), t.interval, t.source, t.task};
    auto it = std::upper_bound(timers_.begin(), timers_.end(), again.deadline,
                               [](double d, const Timer& x) { return d < x.deadline; });
    timers_.insert(it, std::move(again));
  }
  return t;
}

bool EventLoop::hasReadyTasks() const {
  for (const auto& q : queues_)
    if (!q.empty()) return true;
  if (!timers_.empty() && timers_.front().deadline <= now()) return true;
  std::lock_guard<std::mutex> lock(crossMutex_);
  return !crossThreadTasks_.empty();
}

bool EventLoop::hasPendingWork() const {
  if (hasReadyTasks() || !timers_.empty() || !microtasks_.empty()) return true;
  return false;
}

std::optional<double> EventLoop::nextTimerDeadline() const {
  if (timers_.empty()) return std::nullopt;
  return timers_.front().deadline;
}

bool EventLoop::runOneTask() {
  drainCrossThread();
  // Oldest-first across sources is approximated by fixed source priority:
  // user interaction and DOM manipulation before networking before timers.
  static const TaskSource kOrder[] = {TaskSource::UserInteraction, TaskSource::DOMManipulation, TaskSource::Navigation,
                                      TaskSource::PostedMessage, TaskSource::Networking, TaskSource::WebSocket,
                                      TaskSource::Media, TaskSource::Rendering, TaskSource::Timer};
  Task task;
  bool found = false;
  for (TaskSource s : kOrder) {
    auto& q = queues_[static_cast<size_t>(s)];
    if (!q.empty()) {
      task = std::move(q.front());
      q.pop_front();
      found = true;
      break;
    }
  }
  if (!found) {
    if (auto t = takeDueTimer()) {
      task = std::move(t->task);
      found = true;
    }
  }
  if (!found && !idleTasks_.empty()) {
    task = std::move(idleTasks_.front());
    idleTasks_.erase(idleTasks_.begin());
    found = true;
  }
  if (!found) return false;
  if (task) task();
  performMicrotaskCheckpoint();
  if (afterTask_) afterTask_();
  return true;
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
  if (inCheckpoint_) return;
  inCheckpoint_ = true;
  if (microtaskRunner_)
    microtaskRunner_();
  else
    runCppMicrotasks();
  inCheckpoint_ = false;
}

void EventLoop::waitForWork(double maxWaitSeconds) {
  if (hasReadyTasks()) return;
  double wait = maxWaitSeconds;
  if (auto d = nextTimerDeadline()) wait = std::min(wait, std::max(0.0, *d - now()));
  if (virtualTime_) {
    // Virtual time: jump straight to the next deadline instead of sleeping,
    // unless cross-thread work could arrive (then poll briefly).
    if (auto d = nextTimerDeadline()) *virtualTime_ = std::max(*virtualTime_, *d);
    std::unique_lock<std::mutex> lock(crossMutex_);
    if (crossThreadTasks_.empty() && timers_.empty())
      crossCv_.wait_for(lock, std::chrono::duration<double>(std::min(wait, 0.01)));
    return;
  }
  std::unique_lock<std::mutex> lock(crossMutex_);
  if (crossThreadTasks_.empty()) crossCv_.wait_for(lock, std::chrono::duration<double>(wait));
}

bool EventLoop::runUntilIdle(double maxSeconds) {
  double start = now();
  while (true) {
    runReadyTasks();
    if (!hasPendingWork()) {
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
