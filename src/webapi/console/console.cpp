// Console Standard. Wave-0 stubs (w0-webapi-browser): every method writes its joined arguments as one line to the
// sink (stderr by default) and the capture buffer; counters, timers and groups are webapi-observers-perf's.
#include "webapi/console/console.h"

#include <cstdio>
#include <memory>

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
}  // namespace

// One console per process in wave 0 (the owner keys the state by ExecutionContext).
Console& Console::of(dom::ExecutionContext& context) {
  static auto* console = new Console(context);
  return *console;
}
void Console::setSink(Sink s) { sink() = std::move(s); }
void Console::setCapture(std::vector<ConsoleMessage>* capture) { g_capture = capture; }

void Console::emit(ConsoleLevel level, const String& text) {
  ConsoleMessage message{level, text};
  if (g_capture) g_capture->push_back(message);
  if (sink())
    sink()(message);
  else
    std::fprintf(stderr, "%s\n", text.toUtf8().c_str());
}
void Console::log(ConsoleLevel level, const std::vector<String>& args) { emit(level, join(args)); }
void Console::assertion(bool condition, const std::vector<String>& args) {
  if (!condition) emit(ConsoleLevel::Error, String("Assertion failed: ") + join(args));
}
void Console::count(const String& label) { emit(ConsoleLevel::Info, label); }
void Console::countReset(const String&) {}
void Console::group(const std::vector<String>& label) { emit(ConsoleLevel::Log, join(label)); }
void Console::groupEnd() {}
void Console::time(const String&) {}
void Console::timeLog(const String& label, const std::vector<String>&) { emit(ConsoleLevel::Info, label); }
void Console::timeEnd(const String& label) { emit(ConsoleLevel::Info, label); }

}  // namespace web::webapi
