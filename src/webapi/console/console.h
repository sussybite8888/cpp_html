// Console Standard: the `console` namespace (log/info/warn/error/debug/trace/assert/count/countReset/group/
// groupCollapsed/groupEnd/table/time/timeLog/timeEnd/dir/dirxml with %s %d %i %f %o %O %c format specifiers).
// Output goes to a sink (stderr filtered by html_render --log-level, or PageClient::consoleMessage) and to a
// capture buffer for tests. Replaces the wave-0 bootstrap console of src/js/bootstrap/ when its manifest lands.
// Owner after wave 0: webapi-observers-perf. Wave 0: the C++ side (levels, counters, timers, groups, sink,
// capture) is real; the arguments arrive pre-formatted as strings.
#pragma once

#include <functional>
#include <map>

#include "webapi/webapi_types.h"

namespace web::webapi {

enum class ConsoleLevel : uint8_t { Log, Info, Warn, Error, Debug };

struct ConsoleMessage {
  ConsoleLevel level;
  String text;  // one formatted line, with the group indentation
};

// One console state per ExecutionContext (counters, timers, group depth).
class Console {
 public:
  static Console& of(dom::ExecutionContext&);
  // Process-wide sink; null restores stderr.
  using Sink = std::function<void(const ConsoleMessage&)>;
  static void setSink(Sink sink);
  // Test capture: every message is also appended while capturing.
  static void setCapture(std::vector<ConsoleMessage>* capture);

  void log(ConsoleLevel, const std::vector<String>& args);
  void assertion(bool condition, const std::vector<String>& args);  // IDL assert()
  void count(const String& label);
  void countReset(const String& label);
  void group(const std::vector<String>& label);
  void groupEnd();
  void time(const String& label);
  void timeLog(const String& label, const std::vector<String>& data);
  void timeEnd(const String& label);
  size_t groupDepth() const { return groupDepth_; }

 private:
  explicit Console(dom::ExecutionContext& context) : context_(&context) {}
  void emit(ConsoleLevel level, const String& text);
  dom::ExecutionContext* context_;
  std::map<std::u16string, uint64_t> counters_;
  std::map<std::u16string, double> timers_;
  size_t groupDepth_ = 0;
};

}  // namespace web::webapi
