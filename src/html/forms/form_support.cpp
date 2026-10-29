#include "html/forms/form_support.h"

#include <cmath>

#include "base/string_utils.h"
#include "dom/events/ui_events.h"

namespace web::html::forms {

String stripNewlines(const String& s) {
  StringBuilder b;
  for (char16_t c : s.view())
    if (c != '\n' && c != '\r') b.append(c);
  return b.releaseString();
}

String stripLeadingAndTrailingWhitespace(const String& s) {
  StringView v = s.view();
  size_t a = 0, e = v.size();
  while (a < e && isASCIIWhitespace(v[a])) ++a;
  while (e > a && isASCIIWhitespace(v[e - 1])) --e;
  return a == 0 && e == v.size() ? s : String(v.substr(a, e - a));
}

String normalizeNewlines(const String& s) {
  StringView v = s.view();
  if (v.find_first_of(u"\r\n") == StringView::npos) return s;
  StringBuilder b;
  for (size_t i = 0; i < v.size(); ++i) {
    if (v[i] == '\r') {
      if (i + 1 < v.size() && v[i + 1] == '\n') ++i;
      b.append(StringView(u"\r\n"));
    } else if (v[i] == '\n') {
      b.append(StringView(u"\r\n"));
    } else {
      b.append(v[i]);
    }
  }
  return b.releaseString();
}

String convertToLF(const String& s) {
  StringView v = s.view();
  if (v.find(u'\r') == StringView::npos) return s;
  StringBuilder b;
  for (size_t i = 0; i < v.size(); ++i) {
    if (v[i] == '\r') {
      if (i + 1 < v.size() && v[i + 1] == '\n') ++i;
      b.append(u'\n');
    } else {
      b.append(v[i]);
    }
  }
  return b.releaseString();
}

std::optional<double> parseValidFloat(const String& s) {
  // HTML §2.3.4.3: -? (digits (. digits)? | . digits) ([eE] [-+]? digits)?
  StringView v = s.view();
  size_t i = 0, n = v.size();
  if (i < n && v[i] == '-') ++i;
  size_t digits = 0;
  while (i < n && isASCIIDigit(v[i])) ++i, ++digits;
  if (i < n && v[i] == '.') {
    ++i;
    size_t frac = 0;
    while (i < n && isASCIIDigit(v[i])) ++i, ++frac;
    if (frac == 0) return std::nullopt;
    digits += frac;
  }
  if (digits == 0) return std::nullopt;
  if (i < n && (v[i] == 'e' || v[i] == 'E')) {
    ++i;
    if (i < n && (v[i] == '-' || v[i] == '+')) ++i;
    size_t exp = 0;
    while (i < n && isASCIIDigit(v[i])) ++i, ++exp;
    if (exp == 0) return std::nullopt;
  }
  if (i != n) return std::nullopt;
  std::string ascii;
  for (char16_t c : v) ascii.push_back(static_cast<char>(c));
  auto d = parseDouble(ascii);
  if (!d || !std::isfinite(*d)) return std::nullopt;
  return *d == 0 ? 0.0 : *d;  // "-0" is the number zero
}

String floatToString(double v) { return String(ecmaScriptNumberToString(v).c_str()); }

std::optional<int64_t> parseInteger(const String& s) {
  // HTML §2.3.4.2: skip whitespace, optional sign, digits (anything may follow).
  StringView v = s.view();
  size_t i = 0;
  while (i < v.size() && isASCIIWhitespace(v[i])) ++i;
  bool neg = false;
  if (i < v.size() && (v[i] == '-' || v[i] == '+')) neg = v[i++] == '-';
  if (i >= v.size() || !isASCIIDigit(v[i])) return std::nullopt;
  int64_t value = 0;
  for (; i < v.size() && isASCIIDigit(v[i]); ++i) {
    if (value > (INT64_MAX - 9) / 10) return std::nullopt;
    value = value * 10 + (v[i] - '0');
  }
  return neg ? -value : value;
}

long limitedNonNegative(const dom::Element& e, const AtomicString& name, long fallback) {
  const AtomicString& v = e.getAttribute(qa(name));
  if (v.isNull()) return fallback;
  auto n = parseInteger(v.string());
  return n && *n >= 0 && *n <= 2147483647 ? static_cast<long>(*n) : fallback;
}

String actionURLReflection(const dom::Element& e, const AtomicString& attribute) {
  const AtomicString& v = e.getAttribute(qa(attribute));
  if (v.isEmpty()) return e.document().url().serialize() == "about:blank" ? String::emptyString() : e.document().url().toString();
  url::URL u = url::URL::parse(stripLeadingAndTrailingWhitespace(v.string()).view(), &e.document().baseURL());
  return u.isValid() ? u.toString() : v.string();
}

const char* matchKeyword(const AtomicString& v, std::initializer_list<const char*> keywords) {
  if (v.isNull()) return nullptr;
  for (const char* k : keywords)
    if (v.equalsIgnoringASCIICase(String(k).view())) return k;
  return nullptr;
}

bool fireEvent(dom::EventTarget& target, const char* type, bool bubbles, bool cancelable) {
  RefPtr<dom::Event> event = dom::Event::create(AtomicString(type), bubbles, cancelable);
  return target.dispatchEvent(*event);
}

void fireInputEvent(dom::Element& target) {
  dom::InputEvent::Init init;
  init.bubbles = true;
  init.composed = true;
  init.inputType = "insertReplacementText";  // overridden by the editing layer when it fires its own
  RefPtr<dom::InputEvent> event = dom::InputEvent::create(AtomicString("input"), init);
  target.dispatchEvent(*event);
}

void fireChangeEvent(dom::Element& target) { fireEvent(target, "change", true, false); }

void pseudoChanged(dom::Element& e, dom::PseudoState state) {
  if (dom::RenderingHost* host = e.document().renderingHost()) host->pseudoStateChanged(e, state);
}

}  // namespace web::html::forms
