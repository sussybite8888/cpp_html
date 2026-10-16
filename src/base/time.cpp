#include "base/time.h"

namespace web {

double monotonicNow() {
  static const TimePoint origin = Clock::now();
  return std::chrono::duration<double>(Clock::now() - origin).count();
}

double wallClockNow() {
  using namespace std::chrono;
  return static_cast<double>(duration_cast<microseconds>(system_clock::now().time_since_epoch()).count()) / 1000.0;
}

}  // namespace web
