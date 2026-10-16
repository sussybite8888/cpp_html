#include "base/string.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ostream>

#include "base/string_utils.h"

namespace web {

// --- StringImpl -------------------------------------------------------------

RefPtr<StringImpl> StringImpl::create(StringView s) {
  char16_t* data;
  RefPtr<StringImpl> impl = createUninitialized(s.size(), data);
  if (!s.empty()) std::memcpy(data, s.data(), s.size() * sizeof(char16_t));
  return impl;
}

RefPtr<StringImpl> StringImpl::createUninitialized(size_t length, char16_t*& data) {
  // One allocation: the header followed by the characters.
  size_t bytes = sizeof(StringImpl) + (length + 1) * sizeof(char16_t);
  void* mem = ::operator new(bytes);
  data = reinterpret_cast<char16_t*>(static_cast<char*>(mem) + sizeof(StringImpl));
  data[length] = 0;
  StringImpl* impl = new (mem) StringImpl(data, length);
  return adoptRef(impl);
}

StringImpl::~StringImpl() = default;

StringImpl& StringImpl::empty() {
  static StringImpl* instance = [] {
    char16_t* d;
    RefPtr<StringImpl> p = createUninitialized(0, d);
    return p.release();
  }();
  return *instance;
}

// --- String -----------------------------------------------------------------

String::String(StringView s) : impl_(s.empty() ? RefPtr<StringImpl>(&StringImpl::empty()) : StringImpl::create(s)) {}

String::String(const char* latin1) : String(std::string_view(latin1), 0) {}

String::String(std::string_view latin1, int) {
  char16_t* data;
  impl_ = latin1.empty() ? RefPtr<StringImpl>(&StringImpl::empty()) : StringImpl::createUninitialized(latin1.size(), data);
  if (!latin1.empty())
    for (size_t i = 0; i < latin1.size(); ++i) data[i] = static_cast<char16_t>(static_cast<uint8_t>(latin1[i]));
}

String String::fromUtf8(std::string_view utf8) { return String(StringView(utf8ToUtf16(utf8))); }
String String::fromLatin1(std::string_view latin1) { return String(latin1, 0); }
String String::fromCodePoint(CodePoint c) {
  std::u16string s;
  appendUtf16(s, c);
  return String(StringView(s));
}

const String& String::emptyString() {
  static const String empty{StringView()};
  return empty;
}

String String::number(int v) { return number(static_cast<int64_t>(v)); }
String String::number(unsigned v) { return number(static_cast<uint64_t>(v)); }
String String::number(int64_t v) {
  char buf[32];
  auto r = std::to_chars(buf, buf + sizeof buf, v);
  return String(std::string_view(buf, r.ptr - buf), 0);
}
String String::number(uint64_t v) {
  char buf[32];
  auto r = std::to_chars(buf, buf + sizeof buf, v);
  return String(std::string_view(buf, r.ptr - buf), 0);
}

String String::number(double v) { return String(ecmaScriptNumberToString(v), 0); }

String String::substring(size_t pos, size_t len) const {
  if (!impl_) return String();
  if (pos >= length()) return emptyString();
  if (pos == 0 && len >= length()) return *this;
  return String(view().substr(pos, len));
}

bool String::startsWithIgnoringASCIICase(StringView s) const {
  if (s.size() > length()) return false;
  return equalIgnoringASCIICase(view().substr(0, s.size()), s);
}

bool String::equalsIgnoringASCIICase(StringView s) const { return equalIgnoringASCIICase(view(), s); }

String String::toLowerASCII() const {
  if (!impl_) return String();
  bool changed = false;
  for (char16_t c : view())
    if (c >= 'A' && c <= 'Z') {
      changed = true;
      break;
    }
  if (!changed) return *this;
  std::u16string out(view());
  for (char16_t& c : out)
    if (c >= 'A' && c <= 'Z') c = static_cast<char16_t>(c + 32);
  return String(StringView(out));
}

String String::toUpperASCII() const {
  if (!impl_) return String();
  std::u16string out(view());
  for (char16_t& c : out)
    if (c >= 'a' && c <= 'z') c = static_cast<char16_t>(c - 32);
  return String(StringView(out));
}

// Full Unicode case mapping lives in the unicode module; base only knows
// ASCII and a Latin-1 fast path. unicode::toLower/toUpper override these via
// setUnicodeCaseMapper() so that text-transform works once that module links.
namespace {
String (*g_unicodeLower)(const String&) = nullptr;
String (*g_unicodeUpper)(const String&) = nullptr;
}  // namespace

void setUnicodeCaseMappers(String (*lower)(const String&), String (*upper)(const String&)) {
  g_unicodeLower = lower;
  g_unicodeUpper = upper;
}

String String::toLowerUnicode() const {
  if (g_unicodeLower && !isAllASCII()) return g_unicodeLower(*this);
  return toLowerASCII();
}
String String::toUpperUnicode() const {
  if (g_unicodeUpper && !isAllASCII()) return g_unicodeUpper(*this);
  return toUpperASCII();
}

String String::stripWhitespace() const {
  if (!impl_) return String();
  StringView v = view();
  size_t b = 0, e = v.size();
  while (b < e && isASCIIWhitespace(v[b])) ++b;
  while (e > b && isASCIIWhitespace(v[e - 1])) --e;
  if (b == 0 && e == v.size()) return *this;
  return String(v.substr(b, e - b));
}

std::vector<String> String::splitOnWhitespace() const {
  std::vector<String> out;
  StringView v = view();
  size_t i = 0;
  while (i < v.size()) {
    while (i < v.size() && isASCIIWhitespace(v[i])) ++i;
    size_t start = i;
    while (i < v.size() && !isASCIIWhitespace(v[i])) ++i;
    if (i > start) out.emplace_back(v.substr(start, i - start));
  }
  return out;
}

std::vector<String> String::split(char16_t sep, bool keepEmpty) const {
  std::vector<String> out;
  StringView v = view();
  size_t start = 0;
  for (size_t i = 0; i <= v.size(); ++i) {
    if (i == v.size() || v[i] == sep) {
      if (i > start || keepEmpty) out.emplace_back(v.substr(start, i - start));
      start = i + 1;
    }
  }
  return out;
}

String String::replace(char16_t from, char16_t to) const {
  if (!impl_ || find(from) == StringView::npos) return *this;
  std::u16string out(view());
  for (char16_t& c : out)
    if (c == from) c = to;
  return String(StringView(out));
}

String String::replace(StringView from, StringView to) const {
  if (!impl_ || from.empty() || find(from) == StringView::npos) return *this;
  std::u16string out;
  StringView v = view();
  size_t i = 0;
  while (i < v.size()) {
    size_t j = v.find(from, i);
    if (j == StringView::npos) {
      out.append(v.substr(i));
      break;
    }
    out.append(v.substr(i, j - i));
    out.append(to);
    i = j + from.size();
  }
  return String(StringView(out));
}

String String::toWellFormed() const {
  if (!impl_) return String();
  StringView v = view();
  bool bad = false;
  for (size_t i = 0; i < v.size() && !bad; ++i)
    if (isSurrogate(v[i])) {
      if (isLeadSurrogate(v[i]) && i + 1 < v.size() && isTrailSurrogate(v[i + 1]))
        ++i;
      else
        bad = true;
    }
  if (!bad) return *this;
  std::u16string out;
  out.reserve(v.size());
  for (size_t i = 0; i < v.size();) {
    CodePoint c = decodeUtf16(v, i);
    appendUtf16(out, isSurrogate(c) ? kReplacementCharacter : c);
  }
  return String(StringView(out));
}

bool String::isAllASCII() const {
  for (char16_t c : view())
    if (c >= 0x80) return false;
  return true;
}

std::optional<int> String::toInt() const { return parseHTMLInteger(view()); }
std::optional<double> String::toDouble() const { return parseHTMLFloatingPointNumber(view()); }

String operator+(const String& a, const String& b) {
  StringBuilder sb;
  sb.reserve(a.length() + b.length());
  sb.append(a);
  sb.append(b);
  return sb.releaseString();
}
String operator+(const String& a, StringView b) {
  StringBuilder sb;
  sb.append(a);
  sb.append(b);
  return sb.releaseString();
}
String operator+(StringView a, const String& b) {
  StringBuilder sb;
  sb.append(a);
  sb.append(b);
  return sb.releaseString();
}
String operator+(const String& a, const char* b) { return a + String(b); }
String operator+(const char* a, const String& b) { return String(a) + b; }

std::ostream& operator<<(std::ostream& os, const String& s) { return os << s.toUtf8(); }

// --- StringBuilder ----------------------------------------------------------

void StringBuilder::append(const char* latin1) { appendLatin1(latin1); }
void StringBuilder::appendLatin1(std::string_view s) {
  for (unsigned char c : s) buffer_.push_back(static_cast<char16_t>(c));
}
void StringBuilder::appendUtf8(std::string_view s) {
  for (size_t i = 0; i < s.size();) appendUtf16(buffer_, decodeUtf8(s, i));
}
String StringBuilder::releaseString() {
  String s{StringView(buffer_)};
  buffer_.clear();
  return s;
}

}  // namespace web
