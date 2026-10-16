// AtomicString: an interned String. Two AtomicStrings with equal contents
// share one StringImpl, so equality is a pointer compare and hashing is free.
// Used for element/attribute names, namespace URIs, class names, ids, event
// types, CSS identifiers and every other frequently compared name.
//
// The intern table is process-global and single-threaded (main thread only).
// Interned strings live for the lifetime of the process (the table holds a
// reference); the set of distinct names a page uses is small and bounded.
//
// Well-known names are generated into generated/dom/element_names.h and
// attribute_names.h (namespaces web::html_names, web::svg_names, ...) and
// initialised by initWellKnownNames() at startup.
#pragma once

#include "base/string.h"

namespace web {

class AtomicString {
 public:
  AtomicString() = default;  // null
  AtomicString(const String& s);
  AtomicString(StringView s);
  AtomicString(const char* latin1) : AtomicString(String(latin1)) {}
  AtomicString(const char16_t* s) : AtomicString(StringView(s)) {}
  static AtomicString fromUtf8(std::string_view utf8) { return AtomicString(String::fromUtf8(utf8)); }
  // Interns if not already interned; keeps the same impl if it is.
  explicit AtomicString(RefPtr<StringImpl> alreadyInterned, int /*tag*/) : string_(std::move(alreadyInterned)) {}

  const String& string() const { return string_; }
  operator const String&() const { return string_; }
  operator StringView() const { return string_.view(); }
  StringView view() const { return string_.view(); }
  StringImpl* impl() const { return string_.impl(); }
  bool isNull() const { return string_.isNull(); }
  bool isEmpty() const { return string_.isEmpty(); }
  size_t length() const { return string_.length(); }
  uint32_t hash() const { return string_.hash(); }
  std::string toUtf8() const { return string_.toUtf8(); }
  char16_t operator[](size_t i) const { return string_[i]; }

  AtomicString toLowerASCII() const;
  bool equalsIgnoringASCIICase(StringView s) const { return string_.equalsIgnoringASCIICase(s); }

  static const AtomicString& null();
  static const AtomicString& empty();

  friend bool operator==(const AtomicString& a, const AtomicString& b) { return a.impl() == b.impl(); }
  friend bool operator==(const AtomicString& a, const String& b) { return a.string() == b; }
  friend bool operator==(const AtomicString& a, StringView b) { return a.view() == b; }
  friend bool operator==(const AtomicString& a, const char* b) { return a.string() == b; }
  friend bool operator<(const AtomicString& a, const AtomicString& b) { return a.view() < b.view(); }

 private:
  String string_;
};

struct AtomicStringHash {
  size_t operator()(const AtomicString& s) const { return s.hash(); }
};

// Number of live interned strings (for tests).
size_t atomicStringTableSize();

}  // namespace web

namespace std {
template <>
struct hash<web::AtomicString> {
  size_t operator()(const web::AtomicString& s) const { return s.hash(); }
};
}  // namespace std
