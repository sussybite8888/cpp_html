// IndexedDB 3 keys, key ranges and key paths as plain C++ values (no JS): the comparison of §2.8 "Key", the key range
// of §2.9, the key path syntax of §2.10. The JS conversions (value to key, key to value, evaluating a key path on an
// object) are in idb_script.h. Owner: webapi-storage-idb.
#pragma once

#include <optional>
#include <vector>

#include "base/bytes.h"
#include "base/string.h"

namespace web::webapi::idb {

// §2.8: a key is a number, a date, a string, a binary value or an array of keys. Min and Max are not keys: they sort
// before and after every key and serve as seek sentinels in the entry maps (idb_store.h).
struct Key {
  enum class Type : uint8_t { Min, Number, Date, String, Binary, Array, Max };
  Type type = Type::Min;
  double number = 0;  // Number and Date (the time value)
  String string;
  Bytes binary;
  std::vector<Key> array;

  bool isValid() const { return type != Type::Min && type != Type::Max; }
  static Key makeNumber(double v) { Key k; k.type = Type::Number; k.number = v; return k; }
  static Key makeDate(double v) { Key k; k.type = Type::Date; k.number = v; return k; }
  static Key makeString(String s) { Key k; k.type = Type::String; k.string = std::move(s); return k; }
  static Key makeBinary(Bytes b) { Key k; k.type = Type::Binary; k.binary = std::move(b); return k; }
  static Key makeArray(std::vector<Key> a) { Key k; k.type = Type::Array; k.array = std::move(a); return k; }
  static Key min() { return Key(); }
  static Key max() { Key k; k.type = Type::Max; return k; }
};

// §2.8 "compare two keys": -1, 0 or 1. Types order number < date < string < binary < array; strings by UTF-16 code
// unit, binary by byte, arrays element by element with the shorter prefix first. -0 equals 0. Arrays nested deeper than
// kMaxKeyDepth never exist (the conversions reject them), so the recursion is bounded.
int compare(const Key& a, const Key& b);
inline bool operator==(const Key& a, const Key& b) { return compare(a, b) == 0; }
struct KeyLess {
  bool operator()(const Key& a, const Key& b) const { return compare(a, b) < 0; }
};
constexpr int kMaxKeyDepth = 512;
// Number of leaf values plus arrays, a bound on the work a key costs (conversions refuse more than kMaxKeyNodes).
constexpr size_t kMaxKeyNodes = 1 << 20;

// §2.9 a key range: either bound may be absent (unbounded).
struct KeyRange {
  std::optional<Key> lower, upper;
  bool lowerOpen = false, upperOpen = false;
  // "is a key in a key range".
  bool contains(const Key& key) const;
  static KeyRange only(Key k) {
    KeyRange r;
    r.lower = k;
    r.upper = std::move(k);
    return r;
  }
};

// §2.10 a key path: null, a string (an identifier path such as "a.b.c", or "" for the value itself) or a non-empty
// list of such strings.
struct KeyPath {
  enum class Kind : uint8_t { Null, String, Array };
  Kind kind = Kind::Null;
  String string;
  std::vector<String> array;
  bool isNull() const { return kind == Kind::Null; }
  bool isEmptyString() const { return kind == Kind::String && string.isEmpty(); }
  static KeyPath ofString(String s) { KeyPath p; p.kind = Kind::String; p.string = std::move(s); return p; }
  static KeyPath ofArray(std::vector<String> a) { KeyPath p; p.kind = Kind::Array; p.array = std::move(a); return p; }
};

// "is a valid key path": "" or identifiers (ECMAScript IdentifierName, approximated by ASCII word characters, `$`, and
// every non-ASCII code unit) separated by single dots; an array needs at least one element and every element valid.
bool isValidKeyPathString(StringView path);
bool isValidKeyPath(const KeyPath& path);
// The identifiers of a valid string path ("" gives none).
std::vector<String> splitKeyPath(const String& path);

}  // namespace web::webapi::idb
