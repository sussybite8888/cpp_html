// A small JSON value type with a strict RFC 8259 parser and a serializer.
// Used by test runners (html5lib, css-parsing-tests, URL tests), the layout
// JSON dump, tools, and JSON.parse-independent engine code (import maps,
// speculation rules, manifests). Not used for the JS JSON global: QuickJS
// has its own.
//
// Strings are UTF-8 std::string; numbers are double. Object keys keep
// insertion order (so dumps are stable and diffable).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace web {

class JsonValue {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };
  using Array = std::vector<JsonValue>;
  using Object = std::vector<std::pair<std::string, JsonValue>>;

  JsonValue() : type_(Type::Null) {}
  JsonValue(std::nullptr_t) : type_(Type::Null) {}
  JsonValue(bool b) : type_(Type::Bool), bool_(b) {}
  JsonValue(int v) : type_(Type::Number), number_(v) {}
  JsonValue(unsigned v) : type_(Type::Number), number_(v) {}
  JsonValue(int64_t v) : type_(Type::Number), number_(static_cast<double>(v)) {}
  JsonValue(double v) : type_(Type::Number), number_(v) {}
  JsonValue(const char* s) : type_(Type::String), string_(s) {}
  JsonValue(std::string s) : type_(Type::String), string_(std::move(s)) {}
  JsonValue(std::string_view s) : type_(Type::String), string_(s) {}
  JsonValue(Array a) : type_(Type::Array), array_(std::move(a)) {}
  JsonValue(Object o) : type_(Type::Object), object_(std::move(o)) {}
  static JsonValue array() { return JsonValue(Array()); }
  static JsonValue object() { return JsonValue(Object()); }

  Type type() const { return type_; }
  bool isNull() const { return type_ == Type::Null; }
  bool isBool() const { return type_ == Type::Bool; }
  bool isNumber() const { return type_ == Type::Number; }
  bool isString() const { return type_ == Type::String; }
  bool isArray() const { return type_ == Type::Array; }
  bool isObject() const { return type_ == Type::Object; }

  bool asBool(bool fallback = false) const { return isBool() ? bool_ : fallback; }
  double asNumber(double fallback = 0) const { return isNumber() ? number_ : fallback; }
  // The number as an int, `fallback` for a non-number, NaN or a value outside the int range (the conversion is undefined
  // there); fractions truncate toward zero.
  int asInt(int fallback = 0) const {
    return isNumber() && number_ >= -2147483648.0 && number_ <= 2147483647.0 ? static_cast<int>(number_) : fallback;
  }
  const std::string& asString() const { return string_; }
  std::string asString(const std::string& fallback) const { return isString() ? string_ : fallback; }
  const Array& asArray() const { return array_; }
  Array& asArray() { return array_; }
  const Object& asObject() const { return object_; }
  Object& asObject() { return object_; }

  // Object access. get() returns a shared null for missing keys.
  const JsonValue& get(std::string_view key) const;
  bool has(std::string_view key) const;
  JsonValue& set(std::string key, JsonValue v);  // replaces or appends
  const JsonValue& operator[](std::string_view key) const { return get(key); }
  const JsonValue& operator[](size_t i) const;
  size_t size() const { return isArray() ? array_.size() : isObject() ? object_.size() : 0; }
  void push(JsonValue v) { array_.push_back(std::move(v)); }

  // Serialization. `indent` 0 produces a compact single line. Doubles that are
  // integral print without a fraction; non-finite numbers print as null.
  std::string serialize(int indent = 0) const;

  // Parsing. Returns nullopt and sets *error (with a 1-based line:col) on
  // malformed input. Accepts the full RFC 8259 grammar, including \u escapes
  // with surrogate pairs; a BOM is skipped.
  static std::optional<JsonValue> parse(std::string_view text, std::string* error = nullptr);

  friend bool operator==(const JsonValue& a, const JsonValue& b);

 private:
  Type type_;
  bool bool_ = false;
  double number_ = 0;
  std::string string_;
  Array array_;
  Object object_;
};

// Quotes a UTF-8 string as a JSON string literal (with the surrounding quotes).
std::string jsonQuote(std::string_view s);

}  // namespace web
