// Wave-0 `console` namespace (Console Standard §1-§2; Chrome's extra
// profile/profileEnd/timeStamp methods). Every method writes one formatted
// line to the console sink (stderr by default). Owner after wave 0:
// js-runtime-gc, superseded by webapi-observers-perf's console binding.
#if CPP_HTML_ENABLE_JS

#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <unordered_map>

#include "base/event_loop.h"
#include "js/bootstrap/bootstrap.h"
#include "js/console.h"
#include "js/realm.h"
#include "js/runtime.h"

namespace web::js::bootstrap {

namespace {

ConsoleSink g_sink = nullptr;
void* g_sinkData = nullptr;

struct ConsoleState {
  std::map<std::string, uint64_t> counts;
  std::map<std::string, double> timers;  // label -> start (ms, loop time)
  int groupDepth = 0;
};

std::unordered_map<const Realm*, ConsoleState>& states() {
  static auto* map = new std::unordered_map<const Realm*, ConsoleState>();
  return *map;
}

enum Method {
  kLog, kInfo, kDebug, kWarn, kError, kDir, kDirxml, kTable, kTrace, kAssert, kClear, kCount, kCountReset,
  kGroup, kGroupCollapsed, kGroupEnd, kTime, kTimeLog, kTimeEnd, kProfile, kProfileEnd, kTimeStamp,
};

struct MethodInfo {
  const char* name;
  Method method;
  int level;  // ConsoleSink level
};

const MethodInfo kMethods[] = {
    {"log", kLog, 0}, {"info", kInfo, 0}, {"debug", kDebug, 0}, {"warn", kWarn, 1}, {"error", kError, 2},
    {"dir", kDir, 0}, {"dirxml", kDirxml, 0}, {"table", kTable, 0}, {"trace", kTrace, 0},
    {"assert", kAssert, 2}, {"clear", kClear, 0}, {"count", kCount, 0}, {"countReset", kCountReset, 1},
    {"group", kGroup, 0}, {"groupCollapsed", kGroupCollapsed, 0}, {"groupEnd", kGroupEnd, 0},
    {"time", kTime, 1}, {"timeLog", kTimeLog, 0}, {"timeEnd", kTimeEnd, 0}, {"profile", kProfile, 0},
    {"profileEnd", kProfileEnd, 0}, {"timeStamp", kTimeStamp, 0},
};

void emit(Realm* realm, int level, const std::string& text) {
  std::string line(realm ? static_cast<size_t>(2 * states()[realm].groupDepth) : 0, ' ');
  line += text;
  if (g_sink) {
    g_sink(level, line, g_sinkData);
    return;
  }
  std::fprintf(stderr, "%s\n", line.c_str());
}

// Console §2.3 Printer: strings print as themselves; other values in a
// readable form (JSON for plain data, ToString otherwise, the stack for
// errors).
std::string display(JSContext* ctx, JSValueConst v) {
  if (JS_IsString(v)) return toUtf8ForDisplay(ctx, v);
  if (JS_IsSymbol(v) || JS_IsFunction(ctx, v)) return toUtf8ForDisplay(ctx, v);
  if (JS_IsObject(v)) {
    if (JS_IsError(v)) {
      std::string text = toUtf8ForDisplay(ctx, v);
      JSValue stack = JS_GetPropertyStr(ctx, v, "stack");
      if (JS_IsString(stack)) text += "\n" + toUtf8ForDisplay(ctx, stack);
      if (JS_IsException(stack)) JS_FreeValue(ctx, JS_GetException(ctx));
      JS_FreeValue(ctx, stack);
      return text;
    }
    JSValue json = JS_JSONStringify(ctx, v, JS_UNDEFINED, JS_UNDEFINED);
    if (JS_IsString(json)) {
      std::string text = toUtf8ForDisplay(ctx, json);
      JS_FreeValue(ctx, json);
      return text;
    }
    if (JS_IsException(json)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, json);
  }
  if (JS_IsBigInt(v)) return toUtf8ForDisplay(ctx, v) + "n";
  return toUtf8ForDisplay(ctx, v);
}

// Console §2.2.1 Formatter (%s %d %i %f %o %O %c %%) followed by the
// remaining arguments separated by spaces (§2.2 Logger step 4).
std::string format(JSContext* ctx, int argc, JSValueConst* argv) {
  std::string out;
  int next = 0;
  if (argc > 0 && JS_IsString(argv[0])) {
    std::string f = toUtf8ForDisplay(ctx, argv[0]);
    next = 1;
    for (size_t i = 0; i < f.size(); ++i) {
      if (f[i] != '%' || i + 1 >= f.size()) {
        out += f[i];
        continue;
      }
      char spec = f[i + 1];
      if (spec == '%') {
        out += '%';
        ++i;
        continue;
      }
      if (std::string("sdifoOc").find(spec) == std::string::npos || next >= argc) {
        out += f[i];
        continue;
      }
      JSValueConst arg = argv[next++];
      ++i;
      if (spec == 's') {
        out += JS_IsString(arg) ? toUtf8ForDisplay(ctx, arg) : display(ctx, arg);
      } else if (spec == 'd' || spec == 'i' || spec == 'f') {
        double x = NAN;
        if (JS_IsNumber(arg)) {
          JS_ToFloat64(ctx, &x, arg);
        } else if (!JS_IsSymbol(arg) && JS_ToFloat64(ctx, &x, arg) < 0) {
          JS_FreeValue(ctx, JS_GetException(ctx));
          x = NAN;
        }
        if (spec != 'f' && std::isfinite(x)) x = std::trunc(x);
        JSValue n = JS_NewFloat64(ctx, x);
        out += toUtf8ForDisplay(ctx, n);
        JS_FreeValue(ctx, n);
      } else if (spec == 'o' || spec == 'O') {
        out += display(ctx, arg);
      }  // %c: CSS, consumed and ignored
    }
  }
  for (int i = next; i < argc; ++i) {
    if (!out.empty() || i > next) out += ' ';
    out += display(ctx, argv[i]);
  }
  return out;
}

std::string labelOf(JSContext* ctx, int argc, JSValueConst* argv) {
  if (argc < 1 || JS_IsUndefined(argv[0])) return "default";
  return toUtf8ForDisplay(ctx, argv[0]);
}

std::string formatMs(double ms) {
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.3f ms", ms);
  return buf;
}

JSValue consoleMethod(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int magic) {
  const MethodInfo& info = kMethods[magic];
  Realm* realm = realmFor(ctx);
  if (realm && !realm->isAlive()) realm = nullptr;
  ConsoleState* st = realm ? &states()[realm] : nullptr;
  double nowMs = realm ? realm->runtime().eventLoop().now() * 1000.0 : 0;
  switch (info.method) {
    case kAssert: {  // Console §1.1.1: only when the condition is falsy
      if (argc > 0 && JS_ToBool(ctx, argv[0]) > 0) break;
      std::string rest = format(ctx, argc > 1 ? argc - 1 : 0, argv + 1);
      emit(realm, info.level, rest.empty() ? "Assertion failed" : "Assertion failed: " + rest);
      break;
    }
    case kClear: break;  // nothing to clear on a stream
    case kCount:
    case kCountReset: {  // Console §1.2.1-§1.2.2
      if (!st) break;
      std::string label = labelOf(ctx, argc, argv);
      if (info.method == kCount) {
        emit(realm, info.level, label + ": " + std::to_string(++st->counts[label]));
      } else if (st->counts.count(label)) {
        st->counts[label] = 0;
      } else {
        emit(realm, info.level, "Count for '" + label + "' does not exist");
      }
      break;
    }
    case kGroup:
    case kGroupCollapsed: {  // Console §1.3.1-§1.3.2
      if (argc > 0) emit(realm, info.level, format(ctx, argc, argv));
      if (st) ++st->groupDepth;
      break;
    }
    case kGroupEnd:
      if (st && st->groupDepth > 0) --st->groupDepth;
      break;
    case kTime:
    case kTimeLog:
    case kTimeEnd: {  // Console §1.4.1-§1.4.3 (loop time: virtual in headless)
      if (!st) break;
      std::string label = labelOf(ctx, argc, argv);
      auto it = st->timers.find(label);
      if (info.method == kTime) {
        if (it != st->timers.end())
          emit(realm, 1, "Timer '" + label + "' already exists");
        else
          st->timers[label] = nowMs;
      } else if (it == st->timers.end()) {
        emit(realm, 1, "Timer '" + label + "' does not exist");
      } else {
        std::string line = label + ": " + formatMs(nowMs - it->second);
        if (info.method == kTimeLog && argc > 1) line += " " + format(ctx, argc - 1, argv + 1);
        if (info.method == kTimeEnd) st->timers.erase(it);
        emit(realm, info.level, line);
      }
      break;
    }
    case kTrace:  // Console §1.1.9
      emit(realm, info.level, argc > 0 ? "console.trace " + format(ctx, argc, argv) : "console.trace");
      break;
    case kProfile:
    case kProfileEnd:
    case kTimeStamp: break;  // Chrome devtools-only: no output
    default: emit(realm, info.level, format(ctx, argc, argv)); break;
  }
  return JS_UNDEFINED;
}

}  // namespace

void setConsoleSink(ConsoleSink sink, void* data) {
  g_sink = sink;
  g_sinkData = data;
}

// Console Standard: `console` is a namespace object (WebIDL §3.13) whose
// [[Prototype]] is an empty object inheriting from %Object.prototype%.
void installConsole(Realm&, JSContext* ctx, JSValueConst global) {
  if (isDefined(ctx, global, "console")) return;
  JSValue proto = JS_NewObject(ctx);
  JSValue console = JS_NewObjectProto(ctx, proto);
  JS_FreeValue(ctx, proto);
  for (size_t i = 0; i < sizeof kMethods / sizeof kMethods[0]; ++i) {
    JSValue fn = JS_NewCFunctionMagic(ctx, consoleMethod, kMethods[i].name, 0, JS_CFUNC_generic_magic,
                                      static_cast<int>(i));
    JS_DefinePropertyValueStr(ctx, console, kMethods[i].name, fn, JS_PROP_C_W_E);
  }
  defineToStringTag(ctx, console, "console");
  // WebIDL §3.13: the namespace property is writable and configurable, not enumerable.
  JS_DefinePropertyValueStr(ctx, global, "console", console, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

void releaseConsoleState(const Realm& realm) { states().erase(&realm); }

}  // namespace web::js::bootstrap

namespace web::js {
void releaseBootstrapState(Realm& realm) { bootstrap::releaseConsoleState(realm); }
void setConsoleSink(ConsoleSink sink, void* data) { bootstrap::setConsoleSink(sink, data); }
}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
