#include "style/perf_stats.h"

#include <chrono>

namespace web::style {

PerfStats& perfStats() {
  thread_local PerfStats stats;  // one per engine thread: engines on other threads neither race nor mix in
  return stats;
}

double perfNowMs() {
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace web::style
