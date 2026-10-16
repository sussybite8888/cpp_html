// Console Standard §1-§2 (C++ side). Owner after wave 0: webapi-observers-perf.
#include "webapi/console/console.h"

#include <cstdio>
#include <memory>
#include <unordered_map>

#include "base/event_loop.h"
#include "dom/execution_context.h"

namespace web::webapi {

namespace {
Console::Sink& sink() {
  static auto* s = new Console::Sink();
  return *s;
}
std::vector<ConsoleMessage>* g_capture = nullptr;

String join(const std::vector<String>& args) {
  StringBuilder sb;
  for (size_t i = 0; i < args.size(); ++i) {
    if (i) sb.append(StringView(u" "));
    sb.append(args[i]);
  }
  return sb.releaseString();
}

class ConsoleRegistry final : public dom::ContextDestroyedObserver {
 public:
  std::unordered_map<dom::ExecutionContext*, std::unique_ptr<Console>> map;
  void contextDestroyed(dom::ExecutionContext& context) override { map.erase(&context); }
};
ConsoleRegistry& registry() {
  static auto* r = new ConsoleRegistry();
  return *r;
}
}  // namespace

Console& Console::of(dom::ExecutionContext& context) {
  auto& map = registry().map;
  auto it = map.find(&context);
  if (it != map.end()) return *it->second;
  std::unique_ptr<Console> console(new Console(context));
  Console& result = *console;
  map.emplace(&context, std::move(console));
  context.addContextDestroyedObserver(&registry());
  return result;
}

void Console::setSink(Sink s) { sink() = std::move(s); }
void Console::setCapture(std::vector<ConsoleMessage>* capture) { g_capture = capture; }

// Console §2.2 "Printer": one line, indented by the group stack.
void Console::emit(ConsoleLevel level, const String& text) {
  StringBuilder sb;
  for (size_t i = 0; i < groupDepth_; ++i) sb.append(StringView(u"  "));
  sb.append(text);
  ConsoleMessage message{level, sb.releaseString()};
  if (g_capture) g_capture->push_back(message);
  if (sink())
    sink()(message);
  else
    std::fprintf(stderr, "%s\n", message.text.toUtf8().c_str());
}

void Console::log(ConsoleLevel level, const std::vector<String>& args) { emit(level, join(args)); }

// Console §1.1.1 assert(): "Assertion failed" prefixes the message.
void Console::assertion(bool condition, const std::vector<String>& args) {
  if (condition) return;
  emit(ConsoleLevel::Error, args.empty() ? String("Assertion failed") : String("Assertion failed: ") + join(args));
}

void Console::count(const String& label) {
  uint64_t n = ++counters_[label.toU16()];
  emit(ConsoleLevel::Info, label + ": " + String::number(n));
}

void Console::countReset(const String& label) {
  auto it = counters_.find(label.toU16());
  if (it == counters_.end()) {
    emit(ConsoleLevel::Warn, String("Count for '") + label + "' does not exist");
    return;
  }
  it->second = 0;
}

void Console::group(const std::vector<String>& label) {
  if (!label.empty()) emit(ConsoleLevel::Log, join(label));
  ++groupDepth_;
}

void Console::groupEnd() {
  if (groupDepth_) --groupDepth_;
}

void Console::time(const String& label) {
  if (timers_.count(label.toU16())) {
    emit(ConsoleLevel::Warn, String("Timer '") + label + "' already exists");
    return;
  }
  timers_[label.toU16()] = context_->eventLoop().now();
}

// Console §1.2.7 timeLog(): "<label>: <duration> ms" with the extra data appended.
void Console::timeLog(const String& label, const std::vector<String>& data) {
  auto it = timers_.find(label.toU16());
  if (it == timers_.end()) {
    emit(ConsoleLevel::Warn, String("Timer '") + label + "' does not exist");
    return;
  }
  String line = label + ": " + String::number((context_->eventLoop().now() - it->second) * 1000) + " ms";
  if (!data.empty()) line = line + " " + join(data);
  emit(ConsoleLevel::Info, line);
}

void Console::timeEnd(const String& label) {
  auto it = timers_.find(label.toU16());
  if (it == timers_.end()) {
    emit(ConsoleLevel::Warn, String("Timer '") + label + "' does not exist");
    return;
  }
  double ms = (context_->eventLoop().now() - it->second) * 1000;
  timers_.erase(it);
  emit(ConsoleLevel::Info, label + ": " + String::number(ms) + " ms");
}

}  // namespace web::webapi
