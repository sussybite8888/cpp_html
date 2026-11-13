// Console Standard: the per-context state and the printer (docs/design/webapi.md §1). Owner: webapi-observers-perf.
#include "webapi/console/console.h"

#include <cstdio>
#include <unordered_map>

#include "base/event_loop.h"
#include "base/log.h"
#include "dom/document.h"

namespace web::webapi {

namespace {
Console::Sink& sink() {
  static auto* s = new Console::Sink();
  return *s;
}
std::vector<ConsoleMessage>* g_capture = nullptr;

const char kConsoleKey = 0;

// The state of a context that is not a document (a worker) lives here until the context is destroyed.
class WorkerConsoles final : public dom::ContextDestroyedObserver {
 public:
  void contextDestroyed(dom::ExecutionContext& context) override { map.erase(&context); }
  std::unordered_map<dom::ExecutionContext*, RefPtr<Console>> map;
};
WorkerConsoles& workerConsoles() {
  static auto* consoles = new WorkerConsoles();
  return *consoles;
}

// The label of §1.2.1 / §1.3: the default is "default".
String labelOrDefault(const String& label) { return label.isNull() ? String("default") : label; }

// Chrome's formatting of an elapsed time: milliseconds below a second, seconds above.
String formatDuration(double ms) {
  char buffer[64];
  if (ms >= 1000) std::snprintf(buffer, sizeof buffer, "%.3f s", ms / 1000.0);
  else std::snprintf(buffer, sizeof buffer, "%.2f ms", ms);
  return String(buffer);
}
}  // namespace

Console& Console::of(dom::ExecutionContext& context) {
  if (dom::Document* document = context.responsibleDocument()) {
    if (RefCountedBase* data = document->supplement(&kConsoleKey)) return static_cast<Console&>(*data);
    RefPtr<Console> console = adoptRef(new Console(context));
    Console& result = *console;
    document->setSupplement(&kConsoleKey, std::move(console));
    return result;
  }
  WorkerConsoles& consoles = workerConsoles();
  auto it = consoles.map.find(&context);
  if (it != consoles.map.end()) return *it->second;
  RefPtr<Console> console = adoptRef(new Console(context));
  Console& result = *console;
  consoles.map.emplace(&context, std::move(console));
  context.addContextDestroyedObserver(&consoles);
  return result;
}

void Console::setSink(Sink s) { sink() = std::move(s); }
bool Console::hasSink() { return static_cast<bool>(sink()); }
void Console::setCapture(std::vector<ConsoleMessage>* capture) { g_capture = capture; }

double Console::nowMs() const { return context_->eventLoop().now() * 1000.0; }

// §2.3 Printer: every line of the text is indented by two spaces per open group.
void Console::print(ConsoleLevel level, const String& text) {
  std::string indent(groupDepth_ * 2, ' ');
  std::string out;
  const std::string raw = text.toUtf8();
  size_t start = 0;
  while (true) {
    size_t end = raw.find('\n', start);
    out += indent;
    out += raw.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (end == std::string::npos) break;
    out += '\n';
    start = end + 1;
  }
  ConsoleMessage message{level, String::fromUtf8(out)};
  if (g_capture) g_capture->push_back(message);
  if (sink()) {
    sink()(message);
    return;
  }
  // No embedder sink: stderr, filtered like html_render --log-level (log/info/debug < warn < error).
  const LogLevel wanted = level == ConsoleLevel::Error ? LogLevel::Error : level == ConsoleLevel::Warn ? LogLevel::Warning : LogLevel::Info;
  if (wanted >= logThreshold()) std::fprintf(stderr, "%s\n", out.c_str());
}

void Console::log(ConsoleLevel level, const std::vector<String>& args) {
  StringBuilder sb;
  for (size_t i = 0; i < args.size(); ++i) {
    if (i) sb.append(StringView(u" "));
    sb.append(args[i]);
  }
  print(level, sb.releaseString());
}

void Console::assertion(bool condition, const String& message) {
  if (condition) return;
  print(ConsoleLevel::Error, message.isEmpty() ? String("Assertion failed") : String("Assertion failed: ") + message);
}

void Console::count(const String& label) {
  const String key = labelOrDefault(label);
  const uint64_t n = ++counts_[key];
  print(ConsoleLevel::Info, key + ": " + String::number(n));
}

void Console::countReset(const String& label) {
  const String key = labelOrDefault(label);
  auto it = counts_.find(key);
  if (it == counts_.end()) {
    print(ConsoleLevel::Warn, String("Count for '") + key + "' does not exist");
    return;
  }
  it->second = 0;
}

void Console::group(const String& label) {
  if (!label.isEmpty()) print(ConsoleLevel::Log, label);
  ++groupDepth_;
}

void Console::groupEnd() {
  if (groupDepth_ > 0) --groupDepth_;
}

void Console::time(const String& label) {
  const String key = labelOrDefault(label);
  if (timers_.count(key)) {
    print(ConsoleLevel::Warn, String("Timer '") + key + "' already exists");
    return;
  }
  timers_[key] = nowMs();
}

void Console::timeLog(const String& label, const String& data) {
  const String key = labelOrDefault(label);
  auto it = timers_.find(key);
  if (it == timers_.end()) {
    print(ConsoleLevel::Warn, String("Timer '") + key + "' does not exist");
    return;
  }
  String text = key + ": " + formatDuration(nowMs() - it->second);
  if (!data.isEmpty()) text = text + " " + data;
  print(ConsoleLevel::Info, text);
}

void Console::timeEnd(const String& label) {
  const String key = labelOrDefault(label);
  auto it = timers_.find(key);
  if (it == timers_.end()) {
    print(ConsoleLevel::Warn, String("Timer '") + key + "' does not exist");
    return;
  }
  const double elapsed = nowMs() - it->second;
  timers_.erase(it);
  print(ConsoleLevel::Info, key + ": " + formatDuration(elapsed));
}

}  // namespace web::webapi
