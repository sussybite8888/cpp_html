#include "style/perf_stats.h"

#include <chrono>

namespace web::style {

PerfStats& perfStats() {
  static PerfStats stats;
  return stats;
}

double perfNowMs() {
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace web::style
