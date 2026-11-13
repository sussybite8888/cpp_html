// Console Standard (https://console.spec.whatwg.org/): the `console` namespace. Counters, timers and the group stack are
// kept per ExecutionContext (§1.1 "Logging", §1.2 "Counting", §1.3 "Timing", §1.4 "Grouping"); the printer writes one line
// per message to a sink (browser::Page forwards to PageClient::consoleMessage; stderr, filtered by the log threshold,
// when no sink is installed) and to a capture buffer for tests. The namespace functions (consolens) format JS values
// like Chrome's console (console_js.cpp). Replaces the wave-0 bootstrap console of src/js/bootstrap. Owner:
// webapi-observers-perf.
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
class Console : public RefCounted<Console> {
 public:
  static Console& of(dom::ExecutionContext&);
  // Process-wide sink; null restores stderr.
  using Sink = std::function<void(const ConsoleMessage&)>;
  static void setSink(Sink sink);
  static bool hasSink();
  // Test capture: every message is also appended while capturing.
  static void setCapture(std::vector<ConsoleMessage>* capture);

  // §2.3 Printer: writes `text` (which may span lines; each gets the group indentation).
  void print(ConsoleLevel, const String& text);
  void log(ConsoleLevel, const std::vector<String>& args);  // the strings joined by spaces
  void assertion(bool condition, const String& message);   // §1.1.1 assert(): prints "Assertion failed[: message]" at error level
  void count(const String& label);                         // §1.2.1
  void countReset(const String& label);                    // §1.2.2
  void group(const String& label);                         // §1.4.1 (an empty label prints nothing)
  void groupEnd();                                         // §1.4.3
  void time(const String& label);                          // §1.3.1
  void timeLog(const String& label, const String& data);   // §1.3.2
  void timeEnd(const String& label);                       // §1.3.3
  size_t groupDepth() const { return groupDepth_; }

 private:
  explicit Console(dom::ExecutionContext& context) : context_(&context) {}
  double nowMs() const;
  dom::ExecutionContext* context_;
  size_t groupDepth_ = 0;
  std::map<String, uint64_t> counts_;
  std::map<String, double> timers_;  // label -> start (ms on the loop clock)
};

// The IDL `console` namespace (docs/design/js.md §6 "freeFunctions"): bound by src/webapi/manifests/console.json.
namespace consolens {
void log(dom::ExecutionContext&, const std::vector<js::ScriptValue>& data);
void info(dom::ExecutionContext&, const std::vector<js::ScriptValue>& data);
void debug(dom::ExecutionContext&, const std::vector<js::ScriptValue>& data);
void warn(dom::ExecutionContext&, const std::vector<js::ScriptValue>& data);
void error(dom::ExecutionContext&, const std::vector<js::ScriptValue>& data);
void trace(dom::ExecutionContext&, const std::vector<js::ScriptValue>& data);
void dirxml(dom::ExecutionContext&, const std::vector<js::ScriptValue>& data);
void dir(dom::ExecutionContext&, const js::ScriptValue& item, const js::ScriptValue& options);
void table(dom::ExecutionContext&, const js::ScriptValue& data, const std::optional<std::vector<String>>& columns);
void assertion(dom::ExecutionContext&, bool condition, const std::vector<js::ScriptValue>& data);
void clear(dom::ExecutionContext&);
void count(dom::ExecutionContext&, const String& label);
void countReset(dom::ExecutionContext&, const String& label);
void group(dom::ExecutionContext&, const std::vector<js::ScriptValue>& data);
void groupCollapsed(dom::ExecutionContext&, const std::vector<js::ScriptValue>& data);
void groupEnd(dom::ExecutionContext&);
void time(dom::ExecutionContext&, const String& label);
void timeLog(dom::ExecutionContext&, const String& label, const std::vector<js::ScriptValue>& data);
void timeEnd(dom::ExecutionContext&, const String& label);
}  // namespace consolens

}  // namespace web::webapi
