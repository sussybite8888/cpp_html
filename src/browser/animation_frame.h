// Animation frame callbacks (HTML §8.1.7.3 "run the animation frame callbacks"), idle callbacks (requestIdleCallback,
// W3C Cooperative Scheduling of Background Tasks) and scheduler.postTask / yield (WICG Prioritized Task Scheduling). The
// callbacks are IDL callback functions: the generated JS-backed subclasses hold the function as a realm root
// (js::Realm), so these lists report nothing to traceJS (ARCHITECTURE.md §6.4). Owner after wave 0: browser-core.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "base/event_loop.h"
#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "js/promise_bridge.h"
#include "js/value.h"

namespace web::dom {
class AbortSignal;
class Document;
}  // namespace web::dom

namespace web::browser {

class FrameRequestCallback : public RefCounted<FrameRequestCallback> {
 public:
  ~FrameRequestCallback() override = default;
  virtual void call(double highResTimeMs) = 0;
};

// A C++ callback (engine-internal and tests).
class NativeFrameRequestCallback final : public FrameRequestCallback {
 public:
  static RefPtr<NativeFrameRequestCallback> create(std::function<void(double)> fn) {
    return makeRef<NativeFrameRequestCallback>(std::move(fn));
  }
  explicit NativeFrameRequestCallback(std::function<void(double)> fn) : fn_(std::move(fn)) {}
  void call(double t) override {
    if (fn_) fn_(t);
  }

 private:
  std::function<void(double)> fn_;
};

// IDL IdleDeadline.
class IdleDeadline final : public RefCounted<IdleDeadline>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // `budgetMs`: the idle period left when the callback starts. It runs out in real time, also under virtual time,
  // where the loop clock stands still inside a task and a `while (d.timeRemaining() > 0)` loop would never end.
  IdleDeadline(double budgetMs, bool didTimeout);
  double timeRemaining() const;  // max(0, deadline - now), 0 after a timeout
  bool didTimeout() const { return didTimeout_; }

 private:
  double deadlineSeconds_;  // monotonic clock
  bool didTimeout_;
};

class IdleRequestCallback : public RefCounted<IdleRequestCallback> {
 public:
  ~IdleRequestCallback() override = default;
  virtual void call(IdleDeadline& deadline) = 0;
};

struct IdleRequestOptions {
  std::optional<unsigned> timeout;  // ms
};

// The Window's "map of animation frame callbacks" (HTML §8.1.7.3).
class AnimationFrameCallbackList {
 public:
  unsigned add(RefPtr<FrameRequestCallback> callback);  // returns the handle (> 0)
  void cancel(unsigned handle);
  bool empty() const { return callbacks_.empty(); }
  size_t size() const { return callbacks_.size(); }
  // Runs the callbacks registered before this call, in order, with `timestampMs`; callbacks added meanwhile run in
  // the next frame; cancelled ones are skipped.
  void run(double timestampMs);
  void clear() { callbacks_.clear(); }

 private:
  std::vector<std::pair<unsigned, RefPtr<FrameRequestCallback>>> callbacks_;
  unsigned nextHandle_ = 1;
};

// Cooperative Scheduling §5.4 "start an idle period", shared by the windows of a Page (which share one loop). `end` is in
// loop time, so script cannot keep a period going: only the loop's clock ends it.
struct IdlePeriod {
  double end = -1;
  bool contains(double now) const { return now + 1e-9 < end; }  // the slack: `end` can round just past a timer at `end`
};

// requestIdleCallback bookkeeping: idle tasks run when the loop has nothing else to do (EventLoop::postIdleTask);
// a timeout additionally queues a timer task that runs the callback with didTimeout = true. A callback posted during an
// idle period waits for the next one (§5.2), which is what lets the clock advance past a self-rescheduling callback.
class IdleCallbackList {
 public:
  IdleCallbackList();
  ~IdleCallbackList();
  unsigned add(RefPtr<IdleRequestCallback> callback, const IdleRequestOptions& options, EventLoop& loop, TaskGroup& group,
               IdlePeriod& period);
  void cancel(unsigned handle);
  void clear();
  size_t size() const;

 private:
  struct State;
  std::shared_ptr<State> state_;
};

// Prioritized Task Scheduling §5. The priorities map to task order against the page's other tasks as Chrome orders them
// (tests/probes/browser-core/window_values.chrome.json "order": user-blocking ahead of a due timer, user-visible in
// posting order with other tasks, background only when nothing else is runnable).
enum class TaskPriority : uint8_t { UserBlocking, UserVisible, Background };
struct SchedulerPostTaskOptions {
  RefPtr<dom::AbortSignal> signal;
  std::optional<TaskPriority> priority;  // default: user-visible
  uint64_t delay = 0;                    // ms
  SchedulerPostTaskOptions();
  SchedulerPostTaskOptions(const SchedulerPostTaskOptions&);
  SchedulerPostTaskOptions& operator=(const SchedulerPostTaskOptions&);
  ~SchedulerPostTaskOptions();
};
class SchedulerPostTaskCallback : public RefCounted<SchedulerPostTaskCallback> {
 public:
  ~SchedulerPostTaskCallback() override = default;
  virtual js::ScriptValue call() = 0;  // exceptions are reported
  virtual js::ScriptValue call(ExceptionState&) = 0;  // exceptions stay in `es`
};

class Scheduler final : public RefCounted<Scheduler>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit Scheduler(dom::Document& document);
  ~Scheduler() override;
  // §5.3 postTask(): the promise settles with the callback's result (a returned promise is adopted) or its exception;
  // an aborted `signal` rejects with the signal's reason.
  RefPtr<js::ScriptPromiseResolver> postTask(RefPtr<SchedulerPostTaskCallback> callback, const SchedulerPostTaskOptions& options);
  // §5.4 yield(): a continuation of the running task, ahead of tasks of its priority (user-visible outside a task).
  RefPtr<js::ScriptPromiseResolver> yield();
  size_t pendingTaskCount() const;
  void clear();  // the document is gone: nothing runs any more

 private:
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace web::browser
