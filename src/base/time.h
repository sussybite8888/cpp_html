// Clocks. monotonicNow() is the time origin for performance.now(), rAF
// timestamps and animations; wallClockNow() backs Date and HTTP dates.
// Tests and headless rendering may install a virtual clock so timers and
// animations advance deterministically (see EventLoop::setVirtualTime).
#pragma once

#include <chrono>
#include <cstdint>

namespace web {

// Seconds since an arbitrary epoch, monotonic.
double monotonicNow();
// Milliseconds since the Unix epoch.
double wallClockNow();

using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;
using Duration = std::chrono::duration<double>;

}  // namespace web
