// The `console` namespace functions of the IDL (Console Standard §1) and the value printer behind them: the Formatter
// of §2.2.1 (%s %d %i %f %o %O %c, applied only when the first of several arguments is a string) and an inspector that
// prints values the way Chrome's console does in text form. Owner: webapi-observers-perf.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "dom/execution_context.h"
#include "js/realm.h"
#include "webapi/console/console.h"

#if CPP_HTML_ENABLE_JS
#include "js/quickjs_interop.h"
#endif

namespace web::webapi {

namespace {

constexpr size_t kMaxOutput = 20000;  // a hostile value cannot make one message arbitrarily long
constexpr int kMaxDepth = 2;          // nested objects deeper than this print as [Object] / [Array]
constexpr uint32_t kMaxItems = 100;      // array items
constexpr uint32_t kMaxProperties = 40;  // own properties of an object

#if CPP_HTML_ENABLE_JS

std::string numberToString(double d) {
  if (d == 0 && std::signbit(d)) return "-0";
  if (std::isnan(d)) return "NaN";
  if (std::isinf(d)) return d < 0 ? "-Infinity" : "Infinity";
  if (d == std::floor(d) && std::fabs(d) < 1e21) {
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "%.0f", d);
    return buffer;
  }
  char buffer[40];
  std::snprintf(buffer, sizeof buffer, "%.17g", d);
  // The shortest representation that round-trips.
  for (int precision = 1; precision <= 17; ++precision) {
    char trial[40];
    std::snprintf(trial, sizeof trial, "%.*g", precision, d);
    if (std::strtod(trial, nullptr) == d) return trial;
  }
  return buffer;
}

std::string quoted(const std::string& s) {
  const char quote = s.find('\'') == std::string::npos ? '\'' : s.find('"') == std::string::npos ? '"' : '`';
  std::string out(1, quote);
  for (char c : s) {
    if (c == '\n') out += "\\n";
    else if (c == '\\') out += "\\\\";
    else if (c == quote) out += std::string("\\") + c;
    else out += c;
  }
  return out + quote;
}

// Never throws into the caller: a property read that throws prints as "<error>".
JSValue getProperty(JSContext* ctx, JSValueConst object, const char* name) {
  JSValue v = JS_GetPropertyStr(ctx, object, name);
  if (JS_IsException(v)) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return JS_UNDEFINED;
  }
  return v;
}

std::string stringProperty(JSContext* ctx, JSValueConst object, const char* name) {
  JSValue v = getProperty(ctx, object, name);
  std::string out = JS_IsString(v) ? js::toUtf8ForDisplay(ctx, v) : std::string();
  JS_FreeValue(ctx, v);
  return out;
}

std::string constructorName(JSContext* ctx, JSValueConst object) {
  JSValue ctor = getProperty(ctx, object, "constructor");
  std::string name;
  if (JS_IsFunction(ctx, ctor)) name = stringProperty(ctx, ctor, "name");
  JS_FreeValue(ctx, ctor);
  return name;
}

std::string inspect(JSContext* ctx, JSValueConst v, int depth, std::vector<JSValue>& stack, bool nested);

std::string inspectObject(JSContext* ctx, JSValueConst v, int depth, std::vector<JSValue>& stack) {
  if (JS_IsFunction(ctx, v)) {
    const std::string name = stringProperty(ctx, v, "name");
    const std::string source = js::toUtf8ForDisplay(ctx, v);
    if (source.compare(0, 5, "class") == 0) return "[class " + (name.empty() ? std::string("(anonymous)") : name) + "]";
    return "[Function" + (name.empty() ? std::string(" (anonymous)") : ": " + name) + "]";
  }
  if (JS_IsError(v)) {
    const std::string trace = stringProperty(ctx, v, "stack");
    return trace.empty() ? js::toUtf8ForDisplay(ctx, v) : stringProperty(ctx, v, "name") + ": " + stringProperty(ctx, v, "message") + "\n" + trace;
  }
  // DOM nodes print as markup stubs like DevTools' text form.
  JSValue nodeType = getProperty(ctx, v, "nodeType");
  const bool isNode = JS_IsNumber(nodeType);
  JS_FreeValue(ctx, nodeType);
  if (isNode) {
    const std::string name = stringProperty(ctx, v, "nodeName");
    if (name.empty() || name[0] == '#') return name.empty() ? "#node" : name;
    std::string tag = name;
    for (char& c : tag) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string id = stringProperty(ctx, v, "id");
    return "<" + tag + (id.empty() ? "" : " id=\"" + id + "\"") + ">";
  }
  for (JSValue seen : stack)
    if (JS_VALUE_GET_PTR(seen) == JS_VALUE_GET_PTR(v)) return "[Circular]";
  const bool isTyped = JS_GetTypedArrayType(v) >= 0;
  const bool isArray = JS_IsArray(v) || isTyped;
  const std::string ctorName = constructorName(ctx, v);
  std::string prefix;
  if (isArray) prefix = !isTyped && (ctorName == "Array" || ctorName.empty()) ? "" : ctorName;
  else if (!ctorName.empty() && ctorName != "Object") prefix = ctorName;
  if (!isArray && ctorName == "Date") {
    JSValue iso = JS_Invoke(ctx, v, JS_NewAtom(ctx, "toISOString"), 0, nullptr);
    std::string out = JS_IsString(iso) ? js::toUtf8ForDisplay(ctx, iso) : "Invalid Date";
    if (JS_IsException(iso)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, iso);
    return out;
  }
  if (ctorName == "RegExp") return js::toUtf8ForDisplay(ctx, v);
  if (depth >= kMaxDepth) return isArray ? "[Array]" : "[" + (prefix.empty() ? std::string("Object") : prefix) + "]";
  stack.push_back(v);
  std::string out;
  if (isArray) {
    JSValue lengthValue = getProperty(ctx, v, "length");
    uint32_t length = 0;
    JS_ToUint32(ctx, &length, lengthValue);
    JS_FreeValue(ctx, lengthValue);
    out = isTyped || !prefix.empty() ? prefix + "(" + std::to_string(length) + ") [" : "[";
    for (uint32_t i = 0; i < length && i < kMaxItems && out.size() < kMaxOutput; ++i) {
      JSValue item = JS_GetPropertyUint32(ctx, v, i);
      if (JS_IsException(item)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        item = JS_UNDEFINED;
      }
      if (i) out += ", ";
      out += inspect(ctx, item, depth + 1, stack, true);
      JS_FreeValue(ctx, item);
    }
    if (length > kMaxItems) out += ", ... " + std::to_string(length - kMaxItems) + " more items";
    out += "]";
  } else {
    JSPropertyEnum* props = nullptr;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(ctx, &props, &count, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
      JS_FreeValue(ctx, JS_GetException(ctx));
      count = 0;
    }
    out = prefix.empty() ? "{" : prefix + " {";
    for (uint32_t i = 0; i < count && i < kMaxProperties && out.size() < kMaxOutput; ++i) {
      const char* key = JS_AtomToCString(ctx, props[i].atom);
      JSValue item = JS_GetProperty(ctx, v, props[i].atom);
      if (JS_IsException(item)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        item = JS_UNDEFINED;
      }
      if (i) out += ", ";
      out += std::string(key ? key : "") + ": " + inspect(ctx, item, depth + 1, stack, true);
      JS_FreeValue(ctx, item);
      JS_FreeCString(ctx, key);
    }
    for (uint32_t i = 0; i < count; ++i) JS_FreeAtom(ctx, props[i].atom);
    if (props) js_free(ctx, props);
    out += "}";
  }
  stack.pop_back();
  return out;
}

// Console Standard §2.3 Printer for one value. Top-level strings print raw, nested ones quoted.
std::string inspect(JSContext* ctx, JSValueConst v, int depth, std::vector<JSValue>& stack, bool nested) {
  if (JS_IsString(v)) return nested ? quoted(js::toUtf8ForDisplay(ctx, v)) : js::toUtf8ForDisplay(ctx, v);
  if (JS_IsSymbol(v)) {
    JSValue description = getProperty(ctx, v, "description");
    std::string d = JS_IsString(description) ? js::toUtf8ForDisplay(ctx, description) : std::string();
    JS_FreeValue(ctx, description);
    return "Symbol(" + d + ")";
  }
  if (JS_IsNumber(v)) {
    double d = 0;
    JS_ToFloat64(ctx, &d, v);
    return numberToString(d);
  }
  if (JS_IsBigInt(v)) return js::toUtf8ForDisplay(ctx, v) + "n";
  if (JS_IsObject(v)) return inspectObject(ctx, v, depth, stack);
  return js::toUtf8ForDisplay(ctx, v);  // undefined, null, booleans
}

// §2.2.1 Formatter: %s %d %i %f %o %O %c, then the remaining arguments separated by spaces (§2.2 Logger step 4).
std::string formatArguments(JSContext* ctx, const std::vector<js::ScriptValue>& data) {
  std::vector<JSValue> stack;
  auto show = [&](const js::ScriptValue& value, bool nested) { return inspect(ctx, js::raw(value), 0, stack, nested); };
  std::string out;
  size_t next = 0;
  if (data.size() > 1 && data[0].isString()) {
    const std::string f = show(data[0], false);
    next = 1;
    for (size_t i = 0; i < f.size(); ++i) {
      if (f[i] != '%' || i + 1 >= f.size()) {
        out += f[i];
        continue;
      }
      const char spec = f[i + 1];
      if (spec == '%') {
        out += '%';
        ++i;
        continue;
      }
      if (std::string("sdifoOc").find(spec) == std::string::npos || next >= data.size()) {
        out += f[i];
        continue;
      }
      const js::ScriptValue& arg = data[next++];
      ++i;
      switch (spec) {
        case 's': out += arg.isString() ? show(arg, false) : arg.isObject() ? show(arg, true) : show(arg, false); break;
        case 'd':
        case 'i': {
          double d = std::nan("");
          if (arg.isNumber()) d = *arg.asNumber();
          else if (arg.isString()) d = std::strtod(show(arg, false).c_str(), nullptr);
          else if (arg.isBigInt()) out += show(arg, false);
          if (!arg.isBigInt()) out += std::isnan(d) ? "NaN" : numberToString(spec == 'i' || spec == 'd' ? std::trunc(d) : d);
          break;
        }
        case 'f': {
          double d = std::nan("");
          if (arg.isNumber()) d = *arg.asNumber();
          else if (arg.isString()) d = std::strtod(show(arg, false).c_str(), nullptr);
          out += numberToString(d);
          break;
        }
        case 'o':
        case 'O': out += show(arg, true); break;
        default: break;  // %c: the CSS is consumed and not printed
      }
    }
  } else if (!data.empty()) {
    out = show(data[0], false);
    next = 1;
  }
  for (; next < data.size() && out.size() < kMaxOutput; ++next) out += " " + show(data[next], false);
  if (out.size() > kMaxOutput) out.resize(kMaxOutput);
  return out;
}

String formatData(const std::vector<js::ScriptValue>& data) {
  js::Realm* realm = js::Realm::current();
  if (!realm || !realm->isAlive()) return String();
  return String::fromUtf8(formatArguments(js::context(*realm), data));
}

// console.table (Console Standard §1.1.7): rows of the data's own enumerable properties, one column per distinct key of
// the rows (or the requested columns), as a text grid.
String formatTable(const js::ScriptValue& data, const std::optional<std::vector<String>>& requested) {
  js::Realm* realm = js::Realm::current();
  if (!realm || !realm->isAlive() || !data.isObject()) return formatData({data});
  JSContext* ctx = js::context(*realm);
  JSValueConst table = js::raw(data);
  JSPropertyEnum* rowKeys = nullptr;
  uint32_t rowCount = 0;
  if (JS_GetOwnPropertyNames(ctx, &rowKeys, &rowCount, table, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return formatData({data});
  }
  if (rowCount > kMaxItems) rowCount = kMaxItems;
  std::vector<std::string> columns;
  std::vector<std::string> indexColumn;
  std::vector<std::vector<std::pair<std::string, std::string>>> rows;
  std::vector<std::string> primitiveValues;
  bool anyPrimitive = false;
  std::vector<JSValue> stack;
  for (uint32_t r = 0; r < rowCount; ++r) {
    const char* key = JS_AtomToCString(ctx, rowKeys[r].atom);
    indexColumn.push_back(key ? key : "");
    JS_FreeCString(ctx, key);
    JSValue row = JS_GetProperty(ctx, table, rowKeys[r].atom);
    rows.emplace_back();
    primitiveValues.emplace_back();
    if (JS_IsObject(row) && !JS_IsFunction(ctx, row)) {
      JSPropertyEnum* cellKeys = nullptr;
      uint32_t cellCount = 0;
      if (JS_GetOwnPropertyNames(ctx, &cellKeys, &cellCount, row, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
        for (uint32_t c = 0; c < cellCount && c < kMaxItems; ++c) {
          const char* ckey = JS_AtomToCString(ctx, cellKeys[c].atom);
          JSValue cell = JS_GetProperty(ctx, row, cellKeys[c].atom);
          if (JS_IsException(cell)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            cell = JS_UNDEFINED;
          }
          std::string name = ckey ? ckey : "";
          if (!requested || std::find(requested->begin(), requested->end(), String::fromUtf8(name)) != requested->end()) {
            if (std::find(columns.begin(), columns.end(), name) == columns.end()) columns.push_back(name);
            rows.back().push_back({name, inspect(ctx, cell, kMaxDepth, stack, true)});
          }
          JS_FreeValue(ctx, cell);
          JS_FreeCString(ctx, ckey);
          JS_FreeAtom(ctx, cellKeys[c].atom);
        }
        if (cellKeys) js_free(ctx, cellKeys);
      } else {
        JS_FreeValue(ctx, JS_GetException(ctx));
      }
    } else {
      anyPrimitive = true;
      primitiveValues.back() = inspect(ctx, row, kMaxDepth, stack, true);
    }
    JS_FreeValue(ctx, row);
  }
  for (uint32_t r = 0; r < rowCount; ++r) JS_FreeAtom(ctx, rowKeys[r].atom);
  if (rowKeys) js_free(ctx, rowKeys);
  if (requested) {
    columns.clear();
    for (const String& c : *requested) columns.push_back(c.toUtf8());
  }
  std::vector<std::string> header{"(index)"};
  header.insert(header.end(), columns.begin(), columns.end());
  if (anyPrimitive) header.push_back("Values");
  std::vector<std::vector<std::string>> grid;
  for (size_t r = 0; r < rows.size(); ++r) {
    std::vector<std::string> line{indexColumn[r]};
    for (const std::string& c : columns) {
      std::string cell;
      for (const auto& pair : rows[r])
        if (pair.first == c) cell = pair.second;
      line.push_back(cell);
    }
    if (anyPrimitive) line.push_back(primitiveValues[r]);
    grid.push_back(std::move(line));
  }
  std::vector<size_t> width(header.size());
  for (size_t c = 0; c < header.size(); ++c) {
    width[c] = header[c].size();
    for (const auto& line : grid) width[c] = std::max(width[c], line[c].size());
  }
  auto cellText = [&](const std::string& text, size_t w) {
    const size_t pad = w - text.size(), left = pad / 2;
    return std::string(left + 1, ' ') + text + std::string(pad - left + 1, ' ');
  };
  auto line = [&](const std::vector<std::string>& cells) {
    std::string s = "|";
    for (size_t c = 0; c < cells.size(); ++c) s += cellText(cells[c], width[c]) + "|";
    return s;
  };
  std::string separator = "+";
  for (size_t w : width) separator += std::string(w + 2, '-') + "+";
  std::string out = separator + "\n" + line(header) + "\n" + separator;
  for (const auto& cells : grid) out += "\n" + line(cells);
  out += "\n" + separator;
  return String::fromUtf8(out);
}

String stackTrace() {
  js::Realm* realm = js::Realm::current();
  if (!realm || !realm->isAlive()) return String();
  JSContext* ctx = js::context(*realm);
  JSValue error = JS_NewError(ctx);
  std::string stack = stringProperty(ctx, error, "stack");
  JS_FreeValue(ctx, error);
  return String::fromUtf8(stack);
}

#else  // JavaScript compiled out: values cannot be inspected

String formatData(const std::vector<js::ScriptValue>& data) {
  std::string out;
  for (const js::ScriptValue& value : data) {
    if (!out.empty()) out += " ";
    if (std::optional<String> s = value.asString()) out += s->toUtf8();
  }
  return String::fromUtf8(out);
}
String formatTable(const js::ScriptValue& data, const std::optional<std::vector<String>>&) { return formatData({data}); }
String stackTrace() { return String(); }

#endif

}  // namespace

namespace consolens {

// §1.1: each logging method runs Logger(name, args): the formatted text at the method's level.
void log(dom::ExecutionContext& c, const std::vector<js::ScriptValue>& data) { Console::of(c).print(ConsoleLevel::Log, formatData(data)); }
void info(dom::ExecutionContext& c, const std::vector<js::ScriptValue>& data) { Console::of(c).print(ConsoleLevel::Info, formatData(data)); }
void debug(dom::ExecutionContext& c, const std::vector<js::ScriptValue>& data) { Console::of(c).print(ConsoleLevel::Debug, formatData(data)); }
void warn(dom::ExecutionContext& c, const std::vector<js::ScriptValue>& data) { Console::of(c).print(ConsoleLevel::Warn, formatData(data)); }
void error(dom::ExecutionContext& c, const std::vector<js::ScriptValue>& data) { Console::of(c).print(ConsoleLevel::Error, formatData(data)); }
void dirxml(dom::ExecutionContext& c, const std::vector<js::ScriptValue>& data) { Console::of(c).print(ConsoleLevel::Log, formatData(data)); }

// §1.1.6 dir(item, options): the item printed as an object (strings quoted).
void dir(dom::ExecutionContext& c, const js::ScriptValue& item, const js::ScriptValue&) {
  Console::of(c).print(ConsoleLevel::Log, item.isString() ? formatData({js::ScriptValue(item)}) : formatData({item}));
}

void table(dom::ExecutionContext& c, const js::ScriptValue& data, const std::optional<std::vector<String>>& columns) {
  Console::of(c).print(ConsoleLevel::Log, formatTable(data, columns));
}

// §1.1.1 trace(): the formatted data under "console.trace" and the stack.
void trace(dom::ExecutionContext& c, const std::vector<js::ScriptValue>& data) {
  String text = String("console.trace");
  const String message = formatData(data);
  if (!message.isEmpty()) text = text + ": " + message;
  const String stack = stackTrace();
  if (!stack.isEmpty()) text = text + "\n" + stack;
  Console::of(c).print(ConsoleLevel::Log, text);
}

// §1.1.1 assert(condition, ...data).
void assertion(dom::ExecutionContext& c, bool condition, const std::vector<js::ScriptValue>& data) {
  if (condition) return;
  Console::of(c).assertion(false, formatData(data));
}

void clear(dom::ExecutionContext&) {}  // §1.1.2: nothing to clear for a text console (the group stack is emptied by Chrome too)
void count(dom::ExecutionContext& c, const String& label) { Console::of(c).count(label); }
void countReset(dom::ExecutionContext& c, const String& label) { Console::of(c).countReset(label); }
void group(dom::ExecutionContext& c, const std::vector<js::ScriptValue>& data) { Console::of(c).group(formatData(data)); }
void groupCollapsed(dom::ExecutionContext& c, const std::vector<js::ScriptValue>& data) { Console::of(c).group(formatData(data)); }
void groupEnd(dom::ExecutionContext& c) { Console::of(c).groupEnd(); }
void time(dom::ExecutionContext& c, const String& label) { Console::of(c).time(label); }
void timeLog(dom::ExecutionContext& c, const String& label, const std::vector<js::ScriptValue>& data) {
  Console::of(c).timeLog(label, formatData(data));
}
void timeEnd(dom::ExecutionContext& c, const String& label) { Console::of(c).timeEnd(label); }

}  // namespace consolens

}  // namespace web::webapi
