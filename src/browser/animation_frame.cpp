// Animation frame and idle callbacks. Owner after wave 0: browser-core.
#include "browser/animation_frame.h"

#include <algorithm>

namespace web::browser {

double IdleDeadline::timeRemaining() const {
  if (didTimeout_) return 0;
  return std::max(0.0, deadlineMs_ - (now_ ? now_() : deadlineMs_));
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

}  // namespace

unsigned IdleCallbackList::add(RefPtr<IdleRequestCallback> callback, const IdleRequestOptions& options, EventLoop& loop,
                               TaskGroup& group, std::function<double()> nowMs) {
  unsigned handle = state_->nextHandle++;
  state_->callbacks[handle] = std::move(callback);
  state_->loop = &loop;
  std::weak_ptr<State> weak = state_;
  auto run = [weak, handle, nowMs](bool didTimeout) {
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
    double now = nowMs ? nowMs() : 0;
    RefPtr<IdleDeadline> deadline = makeRef<IdleDeadline>(nowMs, now + kIdlePeriodMs, didTimeout);
    cb->call(*deadline);
  };
  // Idle tasks carry no TaskGroup: the weak state makes a cleared list (detached document) drop them.
  loop.postIdleTask([run] { run(false); });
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

}  // namespace web::browser
