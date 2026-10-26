// DOMTimerManager (HTML §8.6 timers). Owner after wave 0:
// dom-observers-traversal.
#include "dom/timers.h"

#include <algorithm>
#include <cstdint>

#include "dom/execution_context.h"

namespace web::dom {

DOMTimerManager::DOMTimerManager(ExecutionContext& context) : context_(context) {}

DOMTimerManager::~DOMTimerManager() { clearAll(); }

int DOMTimerManager::setTimeout(RefPtr<TimerHandler> handler, int timeoutMs) {
  return initializeTimer(std::move(handler), timeoutMs, false, 0);
}

int DOMTimerManager::setInterval(RefPtr<TimerHandler> handler, int timeoutMs) {
  return initializeTimer(std::move(handler), timeoutMs, true, 0);
}

// HTML §8.6 "timer initialization steps".
int DOMTimerManager::initializeTimer(RefPtr<TimerHandler> handler, int timeoutMs, bool repeat, int previousId) {
  if (!handler || context_.isContextDestroyed()) return 0;
  // Steps 2-3: the id (reused by interval repetitions).
  int id = previousId;
  if (id <= 0) {
    // Ids stay positive and unique among live timers even after 2^31 - 1 timers.
    do {
      id = nextId_;
      nextId_ = nextId_ == INT32_MAX ? 1 : nextId_ + 1;
    } while (timers_.count(id));
  }
  Timer& timer = timers_[id];
  timer.handler = std::move(handler);
  timer.timeoutMs = timeoutMs;
  timer.repeat = repeat;
  schedule(id, timer, currentNestingLevel_);
  return id;
}

void DOMTimerManager::schedule(int id, Timer& timer, int initiatorNestingLevel) {
  // Step 10: a negative timeout becomes 0. Step 11: clamp to 4 ms once the
  // initiating task's nesting level is greater than 5 (Chrome: no 1 ms
  // minimum otherwise).
  double timeout = std::max(0, timer.timeoutMs);
  if (initiatorNestingLevel > kMaxTimerNestingLevel && timeout < kMinimumNestedTimeoutMs) timeout = kMinimumNestedTimeoutMs;
  timer.nestingLevel = initiatorNestingLevel + 1;
  lastScheduledTimeoutMs_ = timeout;
  timer.loopTimer = context_.eventLoop().postDelayedTask(
      TaskSource::Timer, timeout / 1000.0, [this, id] { runTimer(id); }, &context_.taskGroup());
}

void DOMTimerManager::runTimer(int id) {
  // Task steps: abort if the id was cleared.
  auto it = timers_.find(id);
  if (it == timers_.end()) return;
  it->second.loopTimer = 0;
  RefPtr<TimerHandler> handler = it->second.handler;
  int level = it->second.nestingLevel;
  int savedLevel = currentNestingLevel_;
  currentNestingLevel_ = level;
  handler->invoke(context_);
  // The callback may have cleared this or other timers, or rescheduled.
  it = timers_.find(id);
  if (it != timers_.end() && it->second.loopTimer == 0) {
    if (it->second.repeat && !context_.isContextDestroyed())
      schedule(id, it->second, level);  // re-run the initialization steps with the same id
    else
      timers_.erase(it);
  }
  currentNestingLevel_ = savedLevel;
}

void DOMTimerManager::clearTimer(int id) {
  auto it = timers_.find(id);
  if (it == timers_.end()) return;
  if (it->second.loopTimer) context_.eventLoop().cancelTimer(it->second.loopTimer);
  timers_.erase(it);
}

void DOMTimerManager::clearAll() {
  if (timers_.empty()) return;
  EventLoop& loop = context_.eventLoop();
  for (auto& [id, timer] : timers_)
    if (timer.loopTimer) loop.cancelTimer(timer.loopTimer);
  timers_.clear();
}

}  // namespace web::dom
