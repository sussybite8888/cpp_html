// web::String: the engine's text type.
//
// Semantics (see ARCHITECTURE.md, "String model"):
//  * Immutable, reference-counted sequence of UTF-16 code units. Length,
//    indexing, substring and search are in code units, exactly as DOMString,
//    Range offsets, Text.data and JS strings require. Lone surrogates are
//    preserved.
//  * A String may be *null* (distinct from empty): default-constructed Strings
//    are null, which maps to IDL `DOMString?` null and to "attribute absent".
//  * Hash is cached in the shared buffer; equality is content-based.
//  * Copies are O(1). Build strings with StringBuilder; do not concatenate in
//    loops with operator+.
//  * UTF-8 enters and leaves through fromUtf8()/toUtf8(); ASCII literals use
//    String("literal") (Latin-1 widening, bytes >= 0x80 are *not* UTF-8
//    decoded; use fromUtf8 for those) or the u"" literal constructor.
//
// StringView is std::u16string_view and is the parameter type for read-only
// text. Functions that accept both String and literals take StringView.
#pragma once

#include <compare>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/hash.h"
#include "base/ref_counted.h"
#include "base/utf.h"

namespace web {

using StringView = std::u16string_view;

class StringImpl : public RefCounted<StringImpl> {
 public:
  static RefPtr<StringImpl> create(StringView s);
  static RefPtr<StringImpl> createUninitialized(size_t length, char16_t*& data);
  static StringImpl& empty();

  size_t length() const { return length_; }
  const char16_t* data() const { return data_; }
  StringView view() const { return StringView(data_, length_); }
  uint32_t hash() const {
    if (!hash_) hash_ = stringHash(view());
    return hash_;
  }
  bool isAtomic() const { return atomic_; }
  void setAtomic(bool v) { atomic_ = v; }

  ~StringImpl() override;
  // The object and its characters share one allocation made with the unsized
  // ::operator new; force the matching unsized delete.
  static void operator delete(void* p) { ::operator delete(p); }

 private:
  StringImpl(char16_t* data, size_t length) : data_(data), length_(length) {}
  char16_t* data_;
  size_t length_;
  mutable uint32_t hash_ = 0;
  bool atomic_ = false;
};

class String {
 public:
  String() = default;  // null
  String(const String&) = default;
  String(String&&) noexcept = default;
  String& operator=(const String&) = default;
  String& operator=(String&&) noexcept = default;

  String(StringView s);
  String(const std::u16string& s) : String(StringView(s)) {}
  String(const char16_t* s) : String(StringView(s)) {}
  // Latin-1 widening (each byte becomes one code unit). For ASCII literals.
  String(const char* latin1);
  String(std::string_view latin1, int /*latin1 tag*/);
  explicit String(RefPtr<StringImpl> impl) : impl_(std::move(impl)) {}

  static String fromUtf8(std::string_view utf8);
  static String fromLatin1(std::string_view latin1);
  static String fromCodePoint(CodePoint c);
  static const String& emptyString();
  // ECMAScript Number::toString (shortest round-trip), as used by attribute
  // reflection and CSSOM serialization of numbers.
  static String number(double v);
  static String number(int v);
  static String number(unsigned v);
  static String number(int64_t v);
  static String number(uint64_t v);

  bool isNull() const { return !impl_; }
  bool isEmpty() const { return !impl_ || impl_->length() == 0; }
  size_t length() const { return impl_ ? impl_->length() : 0; }
  const char16_t* data() const { return impl_ ? impl_->data() : nullptr; }
  StringView view() const { return impl_ ? impl_->view() : StringView(); }
  operator StringView() const { return view(); }
  char16_t operator[](size_t i) const { return impl_->data()[i]; }
  uint32_t hash() const { return impl_ ? impl_->hash() : 0; }
  StringImpl* impl() const { return impl_.get(); }

  // Returns null for a null string.
  std::string toUtf8() const { return impl_ ? utf16ToUtf8(view()) : std::string(); }
  std::u16string toU16() const { return std::u16string(view()); }

  String substring(size_t pos, size_t len = std::u16string_view::npos) const;
  String left(size_t n) const { return substring(0, n); }
  String right(size_t n) const { return substring(length() - std::min(n, length())); }
  size_t find(char16_t c, size_t from = 0) const { return view().find(c, from); }
  size_t find(StringView s, size_t from = 0) const { return view().find(s, from); }
  size_t reverseFind(char16_t c) const { return view().rfind(c); }
  bool contains(StringView s) const { return find(s) != StringView::npos; }
  bool contains(char16_t c) const { return find(c) != StringView::npos; }
  bool startsWith(StringView s) const { return view().substr(0, s.size()) == s; }
  bool endsWith(StringView s) const { return s.size() <= length() && view().substr(length() - s.size()) == s; }
  bool startsWithIgnoringASCIICase(StringView s) const;
  bool equalsIgnoringASCIICase(StringView s) const;

  String toLowerASCII() const;  // ASCII lowercase (HTML/CSS case-insensitivity)
  String toUpperASCII() const;
  String toLowerUnicode() const;  // full Unicode simple lowercase (text-transform)
  String toUpperUnicode() const;
  // Strips leading and trailing ASCII whitespace (HTML "strip leading and
  // trailing ASCII whitespace": TAB LF FF CR SPACE).
  String stripWhitespace() const;
  // Splits on ASCII whitespace, dropping empty tokens (HTML "split a string on
  // ASCII whitespace").
  std::vector<String> splitOnWhitespace() const;
  std::vector<String> split(char16_t separator, bool keepEmpty = false) const;
  String replace(char16_t from, char16_t to) const;
  String replace(StringView from, StringView to) const;
  // Replaces lone surrogates with U+FFFD (IDL USVString conversion).
  String toWellFormed() const;
  bool isAllASCII() const;

  // Parsing helpers used by attribute reflection and CSS; see string_utils.h
  // for the HTML "rules for parsing integers" / floats.
  std::optional<int> toInt() const;
  std::optional<double> toDouble() const;

  friend bool operator==(const String& a, const String& b) {
    if (a.impl_ == b.impl_) return true;
    if (!a.impl_ || !b.impl_) return false;
    return a.view() == b.view();
  }
  friend bool operator==(const String& a, StringView b) { return a.view() == b; }
  friend bool operator==(const String& a, const char16_t* b) { return a.view() == StringView(b); }
  friend bool operator==(const String& a, const char* latin1) { return a == String(latin1); }
  friend std::strong_ordering operator<=>(const String& a, const String& b) { return a.view() <=> b.view(); }
  friend bool operator<(const String& a, const String& b) { return a.view() < b.view(); }

 private:
  RefPtr<StringImpl> impl_;
};

// Concatenation. Prefer StringBuilder for more than two pieces.
String operator+(const String& a, const String& b);
String operator+(const String& a, StringView b);
String operator+(StringView a, const String& b);
String operator+(const String& a, const char* b);
String operator+(const char* a, const String& b);

std::ostream& operator<<(std::ostream& os, const String& s);  // writes UTF-8

// Mutable accumulator producing a String. Appending code points handles
// surrogate pairs.
class StringBuilder {
 public:
  StringBuilder() = default;
  void reserve(size_t n) { buffer_.reserve(n); }
  void append(char16_t c) { buffer_.push_back(c); }
  void append(StringView s) { buffer_.append(s); }
  void append(const String& s) { buffer_.append(s.view()); }
  void append(const char* latin1);
  void appendLatin1(std::string_view s);
  void appendUtf8(std::string_view s);
  void appendCodePoint(CodePoint c) { appendUtf16(buffer_, c); }
  void appendNumber(double v) { append(String::number(v)); }
  void appendNumber(int v) { append(String::number(v)); }
  void appendNumber(unsigned v) { append(String::number(v)); }
  void appendNumber(int64_t v) { append(String::number(v)); }
  void appendNumber(uint64_t v) { append(String::number(v)); }
  size_t length() const { return buffer_.size(); }
  bool isEmpty() const { return buffer_.empty(); }
  void clear() { buffer_.clear(); }
  void resize(size_t n) { buffer_.resize(n); }
  char16_t operator[](size_t i) const { return buffer_[i]; }
  char16_t& operator[](size_t i) { return buffer_[i]; }
  StringView view() const { return buffer_; }
  String toString() const { return String(StringView(buffer_)); }
  // Moves the buffer out; the builder is empty afterwards.
  String releaseString();

 private:
  std::u16string buffer_;
};

struct StringHash {
  size_t operator()(const String& s) const { return s.hash(); }
};

// Installed by the unicode module so String::toLowerUnicode/toUpperUnicode
// perform full Unicode case mapping (base itself only knows ASCII).
void setUnicodeCaseMappers(String (*lower)(const String&), String (*upper)(const String&));

}  // namespace web

namespace std {
template <>
struct hash<web::String> {
  size_t operator()(const web::String& s) const { return s.hash(); }
};
}  // namespace std
