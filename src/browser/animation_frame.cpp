// Animation frame and idle callbacks, the Prioritized Task Scheduling scheduler. Owner after wave 0: browser-core.
#include "browser/animation_frame.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>

#include "base/time.h"
#include "dom/abort_controller.h"
#include "dom/document.h"
#include "js/realm.h"

namespace web::browser {

IdleDeadline::IdleDeadline(double budgetMs, bool didTimeout)
    : deadlineSeconds_(monotonicNow() + budgetMs / 1000.0), didTimeout_(didTimeout) {}

double IdleDeadline::timeRemaining() const {
  if (didTimeout_) return 0;
  return std::max(0.0, (deadlineSeconds_ - monotonicNow()) * 1000.0);
}

unsigned AnimationFrameCallbackList::add(RefPtr<FrameRequestCallback> callback) {
  unsigned handle = nextHandle_++;
  callbacks_.emplace_back(handle, std::move(callback));
  return handle;
}

void AnimationFrameCallbackList::cancel(unsigned handle) {
  callbacks_.erase(std::remove_if(callbacks_.begin(), callbacks_.end(), [&](const auto& c) { return c.first == handle; }),
                   callbacks_.end());
}

// HTML §8.1.7.3 "run the animation frame callbacks": take the handles of the map as it is now; for each handle
// still in the map, remove it and invoke its callback with `now`.
void AnimationFrameCallbackList::run(double timestampMs) {
  std::vector<unsigned> handles;
  handles.reserve(callbacks_.size());
  for (const auto& c : callbacks_) handles.push_back(c.first);
  for (unsigned handle : handles) {
    auto it = std::find_if(callbacks_.begin(), callbacks_.end(), [&](const auto& c) { return c.first == handle; });
    if (it == callbacks_.end()) continue;  // cancelled by an earlier callback
    RefPtr<FrameRequestCallback> callback = std::move(it->second);
    callbacks_.erase(it);
    callback->call(timestampMs);
  }
}

// --- idle callbacks ------------------------------------------------------------------------------------------

struct IdleCallbackList::State {
  std::map<unsigned, RefPtr<IdleRequestCallback>> callbacks;
  std::map<unsigned, TimerId> timeouts;
  EventLoop* loop = nullptr;
  unsigned nextHandle = 1;
};

IdleCallbackList::IdleCallbackList() : state_(std::make_shared<State>()) {}
IdleCallbackList::~IdleCallbackList() { clear(); }

namespace {
// Cooperative Scheduling §5.4 "invoke idle callbacks": an idle period lasts at most 50 ms.
constexpr double kIdlePeriodMs = 50;
// A timer due a hair after the period starts must still end it later than now, or nothing would ever advance the clock.
constexpr double kMinIdlePeriodMs = 1;

}  // namespace

unsigned IdleCallbackList::add(RefPtr<IdleRequestCallback> callback, const IdleRequestOptions& options, EventLoop& loop,
                               TaskGroup& group, IdlePeriod& period) {
  unsigned handle = state_->nextHandle++;
  state_->callbacks[handle] = std::move(callback);
  state_->loop = &loop;
  std::weak_ptr<State> weak = state_;
  EventLoop* loopPointer = &loop;
  IdlePeriod* periodPointer = &period;  // the Page's; the loop's tasks are cleared before the Page goes
  auto run = [weak, handle, loopPointer, periodPointer](bool didTimeout) {
    std::shared_ptr<State> state = weak.lock();
    if (!state) return;
    auto it = state->callbacks.find(handle);
    if (it == state->callbacks.end()) return;
    RefPtr<IdleRequestCallback> cb = std::move(it->second);
    state->callbacks.erase(it);
    if (auto t = state->timeouts.find(handle); t != state->timeouts.end()) {
      if (!didTimeout && state->loop) state->loop->cancelTimer(t->second);
      state->timeouts.erase(t);
    }
    // §5.4 "start an idle period": at most 50 ms, and over by the next timer.
    double budget = kIdlePeriodMs;
    if (std::optional<double> next = loopPointer->nextTimerDeadline())
      budget = std::min(budget, std::max(0.0, (*next - loopPointer->now()) * 1000.0));
    if (!didTimeout && !periodPointer->contains(loopPointer->now()))
      periodPointer->end = loopPointer->now() + std::max(budget, kMinIdlePeriodMs) / 1000.0;
    RefPtr<IdleDeadline> deadline = makeRef<IdleDeadline>(budget, didTimeout);
    cb->call(*deadline);
  };
  // Idle tasks carry no TaskGroup: the weak state makes a cleared list (detached document) drop them.
  auto post = [loopPointer, run] { loopPointer->postIdleTask([run] { run(false); }); };
  // §5.2: posted during an idle period (from a callback, its microtasks or a task it queued, on any window of the page), the
  // callback belongs to the next period. Chrome's long idle periods behave the same: a recursive callback runs every 50 ms.
  if (period.contains(loop.now()))
    loop.postDelayedTask(TaskSource::Idle, period.end - loop.now(), post, &group);
  else
    post();
  if (options.timeout && *options.timeout > 0)
    state_->timeouts[handle] =
        loop.postDelayedTask(TaskSource::Idle, *options.timeout / 1000.0, [run] { run(true); }, &group);
  return handle;
}

void IdleCallbackList::cancel(unsigned handle) {
  state_->callbacks.erase(handle);
  if (auto t = state_->timeouts.find(handle); t != state_->timeouts.end()) {
    if (state_->loop) state_->loop->cancelTimer(t->second);
    state_->timeouts.erase(t);
  }
}

void IdleCallbackList::clear() {
  if (state_->loop)
    for (const auto& [handle, timer] : state_->timeouts) state_->loop->cancelTimer(timer);
  state_->timeouts.clear();
  state_->callbacks.clear();
}

size_t IdleCallbackList::size() const { return state_->callbacks.size(); }

// --- Prioritized Task Scheduling -------------------------------------------------------------------------------

SchedulerPostTaskOptions::SchedulerPostTaskOptions() = default;
SchedulerPostTaskOptions::SchedulerPostTaskOptions(const SchedulerPostTaskOptions&) = default;
SchedulerPostTaskOptions& SchedulerPostTaskOptions::operator=(const SchedulerPostTaskOptions&) = default;
SchedulerPostTaskOptions::~SchedulerPostTaskOptions() = default;

struct Scheduler::State : std::enable_shared_from_this<Scheduler::State> {
  struct Entry {
    RefPtr<SchedulerPostTaskCallback> callback;  // null: a yield() continuation
    RefPtr<js::ScriptPromiseResolver> resolver;
    RefPtr<dom::AbortSignal> signal;
    size_t abortHandle = 0;
    TaskPriority priority = TaskPriority::UserVisible;
    TimerId delayTimer = 0;
  };
  // §5.2 "the next task queue to run": highest priority first; a continuation before plain tasks of its priority.
  static constexpr size_t kRanks = 6;
  static size_t rank(TaskPriority priority, bool continuation) { return static_cast<size_t>(priority) * 2 + (continuation ? 0 : 1); }

  dom::Document* document = nullptr;
  std::deque<std::shared_ptr<Entry>> queues[kRanks];
  std::vector<std::shared_ptr<Entry>> delayed;
  std::optional<TaskPriority> running;  // the priority of the task on the stack

  void removeAbort(Entry& entry) {
    if (entry.signal && entry.abortHandle) entry.signal->removeAlgorithm(entry.abortHandle);
    entry.abortHandle = 0;
  }

  // Runs one queued task per pump; pumps are posted per task, at the source that gives the task its place among the
  // page's other tasks.
  void pump() {
    if (!document) return;
    for (auto& queue : queues) {
      if (queue.empty()) continue;
      std::shared_ptr<Entry> entry = queue.front();
      queue.pop_front();
      removeAbort(*entry);
      std::optional<TaskPriority> previous = running;
      running = entry->priority;
      if (!entry->callback) {
        entry->resolver->resolveUndefined();
      } else {
        // §5.4 "invoke the callback": the result settles the promise.
        ExceptionState es;
        js::ScriptValue result = entry->callback->call(es);
        if (es.hadException())
          entry->resolver->reject(es);
        else
          entry->resolver->resolve(result);
      }
      running = previous;
      return;
    }
  }

  void schedule(TaskPriority priority) {
    if (!document) return;
    EventLoop& loop = document->eventLoop();
    std::weak_ptr<State> weak = weak_from_this();
    auto task = [weak] {
      if (std::shared_ptr<State> self = weak.lock()) self->pump();
    };
    if (priority == TaskPriority::UserBlocking)
      loop.postTask(TaskSource::UserInteraction, task, &document->taskGroup());
    else if (priority == TaskPriority::UserVisible)
      loop.postDelayedTask(TaskSource::Timer, 0, task, &document->taskGroup());  // in posting order with due timers
    else
      loop.postIdleTask(task);  // the weak state drops it once the document is gone
  }

  void enqueue(const std::shared_ptr<Entry>& entry, bool continuation) {
    queues[rank(entry->priority, continuation)].push_back(entry);
    schedule(entry->priority);
  }

  void forget(const std::shared_ptr<Entry>& entry) {
    for (auto& queue : queues) queue.erase(std::remove(queue.begin(), queue.end(), entry), queue.end());
    delayed.erase(std::remove(delayed.begin(), delayed.end(), entry), delayed.end());
    if (entry->delayTimer && document) document->eventLoop().cancelTimer(entry->delayTimer);
    entry->delayTimer = 0;
  }
};

namespace {
js::Realm* realmOfDocument(dom::Document* document) { return document ? js::Realm::forDocument(*document) : nullptr; }
}  // namespace

Scheduler::Scheduler(dom::Document& document) : state_(std::make_shared<State>()) { state_->document = &document; }
Scheduler::~Scheduler() { clear(); }

void Scheduler::clear() {
  state_->document = nullptr;
  for (auto& queue : state_->queues) queue.clear();
  state_->delayed.clear();
}

size_t Scheduler::pendingTaskCount() const {
  size_t count = state_->delayed.size();
  for (const auto& queue : state_->queues) count += queue.size();
  return count;
}

RefPtr<js::ScriptPromiseResolver> Scheduler::postTask(RefPtr<SchedulerPostTaskCallback> callback,
                                                      const SchedulerPostTaskOptions& options) {
  js::Realm* realm = realmOfDocument(state_->document);
  if (!realm) return nullptr;  // a stale scheduler: the binding returns undefined
  RefPtr<js::ScriptPromiseResolver> resolver = js::ScriptPromiseResolver::create(*realm);
  // §5.3 step 3: "If signal is aborted, reject with signal's abort reason".
  if (options.signal && options.signal->aborted()) {
    if (options.signal->reason().isEmpty())
      resolver->reject(options.signal->defaultReasonCode(), "signal is aborted without reason");
    else
      resolver->reject(js::ScriptValue(options.signal->reason()));
    return resolver;
  }
  auto entry = std::make_shared<State::Entry>();
  entry->callback = std::move(callback);
  entry->resolver = resolver;
  entry->signal = options.signal;
  entry->priority = options.priority.value_or(TaskPriority::UserVisible);
  std::weak_ptr<State> weakState = state_;
  std::weak_ptr<State::Entry> weakEntry = entry;
  // §5.3 step 7: the signal's abort algorithm removes the task and rejects the promise.
  if (entry->signal) {
    entry->abortHandle = entry->signal->addAlgorithm([weakState, weakEntry] {
      std::shared_ptr<State> state = weakState.lock();
      std::shared_ptr<State::Entry> e = weakEntry.lock();
      if (!state || !e) return;
      e->abortHandle = 0;
      state->forget(e);
      if (e->signal->reason().isEmpty())
        e->resolver->reject(e->signal->defaultReasonCode(), "The operation was aborted.");
      else
        e->resolver->reject(js::ScriptValue(e->signal->reason()));
    });
  }
  // §5.3 step 8: a delay waits on a timer before the task enters its queue.
  if (options.delay > 0) {
    state_->delayed.push_back(entry);
    double seconds = static_cast<double>(options.delay) / 1000.0;
    if (!std::isfinite(seconds) || seconds > 1e12) seconds = 1e12;
    entry->delayTimer = state_->document->eventLoop().postDelayedTask(
        TaskSource::Timer, seconds,
        [weakState, weakEntry] {
          std::shared_ptr<State> state = weakState.lock();
          std::shared_ptr<State::Entry> e = weakEntry.lock();
          if (!state || !e) return;
          e->delayTimer = 0;
          state->delayed.erase(std::remove(state->delayed.begin(), state->delayed.end(), e), state->delayed.end());
          state->enqueue(e, false);
        },
        &state_->document->taskGroup());
    return resolver;
  }
  state_->enqueue(entry, false);
  return resolver;
}

RefPtr<js::ScriptPromiseResolver> Scheduler::yield() {
  js::Realm* realm = realmOfDocument(state_->document);
  if (!realm) return nullptr;
  auto entry = std::make_shared<State::Entry>();
  entry->resolver = js::ScriptPromiseResolver::create(*realm);
  entry->priority = state_->running.value_or(TaskPriority::UserVisible);
  state_->enqueue(entry, true);
  return entry->resolver;
}

}  // namespace web::browser
