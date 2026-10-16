// Animation frame callbacks (HTML §8.1.7.3 "run the animation frame callbacks") and idle callbacks
// (requestIdleCallback, W3C Cooperative Scheduling of Background Tasks). The callbacks are IDL callback functions:
// the generated JS-backed subclasses hold the function as a realm root (js::Realm), so these lists report nothing
// to traceJS (ARCHITECTURE.md §6.4). Owner after wave 0: browser-core.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "base/event_loop.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"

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
  IdleDeadline(std::function<double()> now, double deadlineMs, bool didTimeout)
      : now_(std::move(now)), deadlineMs_(deadlineMs), didTimeout_(didTimeout) {}
  double timeRemaining() const;  // max(0, deadline - now), 0 after a timeout
  bool didTimeout() const { return didTimeout_; }

 private:
  std::function<double()> now_;
  double deadlineMs_;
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

// requestIdleCallback bookkeeping: idle tasks run when the loop has nothing else to do (EventLoop::postIdleTask);
// a timeout additionally queues a timer task that runs the callback with didTimeout = true.
class IdleCallbackList {
 public:
  IdleCallbackList();
  ~IdleCallbackList();
  unsigned add(RefPtr<IdleRequestCallback> callback, const IdleRequestOptions& options, EventLoop& loop,
               TaskGroup& group, std::function<double()> nowMs);
  void cancel(unsigned handle);
  void clear();
  size_t size() const;

 private:
  struct State;
  std::shared_ptr<State> state_;
};

}  // namespace web::browser
