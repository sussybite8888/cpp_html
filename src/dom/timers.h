// DOMTimerManager: setTimeout/setInterval for one ExecutionContext (HTML §8.6
// "Timers"), shared by Window (browser::Window) and worker globals.
// Owner after wave 0: dom-observers-traversal.
//
// Timer initialization steps (HTML §8.6), with Chrome's behaviour where the
// spec leaves room:
//   * ids are positive integers, unique per context, shared by timeouts and
//     intervals (clearTimeout can clear an interval);
//   * a negative timeout becomes 0; there is no 1 ms minimum (Chrome);
//   * "If nesting level is greater than 5, and timeout is less than 4, set
//     timeout to 4": the nesting level is that of the currently running
//     timer task (0 outside timer tasks); each timer task runs at its
//     initiator's level + 1, and every repetition of an interval goes one
//     level deeper;
//   * tasks run as TaskSource::Timer tasks in the context's TaskGroup, so
//     cancelling the group (navigation, detach) drops them.
// String handlers are compiled through ScriptHost by the js-side
// TimerHandler; the handler (function plus arguments, or the string) is a
// realm root held by js (ARCHITECTURE.md §6.3), never reported by traceJS.
#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>

#include "base/event_loop.h"
#include "base/ref_counted.h"

namespace web::dom {

class ExecutionContext;

// The callback of one timer (an IDL TimerHandler: a Function plus its
// arguments, or a string of code). js implements the JS-backed subclass.
class TimerHandler : public RefCounted<TimerHandler> {
 public:
  ~TimerHandler() override = default;
  // Runs the callback. Exceptions are reported by the implementation
  // ("report the exception"), never propagated.
  virtual void invoke(ExecutionContext& context) = 0;
};

// A TimerHandler running a C++ function (engine-internal timers, tests).
class NativeTimerHandler final : public TimerHandler {
 public:
  explicit NativeTimerHandler(std::function<void()> fn) : fn_(std::move(fn)) {}
  static RefPtr<NativeTimerHandler> create(std::function<void()> fn) { return makeRef<NativeTimerHandler>(std::move(fn)); }
  void invoke(ExecutionContext&) override {
    if (fn_) fn_();
  }

 private:
  std::function<void()> fn_;
};

class DOMTimerManager {
 public:
  static constexpr int kMaxTimerNestingLevel = 5;     // HTML §8.6 step 11
  static constexpr double kMinimumNestedTimeoutMs = 4;

  explicit DOMTimerManager(ExecutionContext& context);
  ~DOMTimerManager();
  DOMTimerManager(const DOMTimerManager&) = delete;
  DOMTimerManager& operator=(const DOMTimerManager&) = delete;

  // Returns the timer id (> 0), or 0 if the context is destroyed.
  int setTimeout(RefPtr<TimerHandler> handler, int timeoutMs);
  int setInterval(RefPtr<TimerHandler> handler, int timeoutMs);
  // clearTimeout and clearInterval (one id space). Safe from inside the
  // timer's own callback.
  void clearTimer(int id);
  void clearTimeout(int id) { clearTimer(id); }
  void clearInterval(int id) { clearTimer(id); }
  // Clears every timer (context destroyed).
  void clearAll();

  size_t activeTimerCount() const { return timers_.size(); }
  // Nesting level of the timer task that is running now (0 outside).
  int currentNestingLevel() const { return currentNestingLevel_; }
  // The timeout after clamping of the most recently (re)scheduled timer, in
  // milliseconds (for tests and devtools-style introspection).
  double lastScheduledTimeoutMs() const { return lastScheduledTimeoutMs_; }

 private:
  struct Timer {
    RefPtr<TimerHandler> handler;
    int timeoutMs = 0;
    bool repeat = false;
    int nestingLevel = 0;      // level its task runs at
    TimerId loopTimer = 0;
  };
  int initializeTimer(RefPtr<TimerHandler> handler, int timeoutMs, bool repeat, int previousId);
  void schedule(int id, Timer& timer, int initiatorNestingLevel);
  void runTimer(int id);

  ExecutionContext& context_;
  std::unordered_map<int, Timer> timers_;
  int nextId_ = 1;
  int currentNestingLevel_ = 0;
  double lastScheduledTimeoutMs_ = 0;
};

}  // namespace web::dom
