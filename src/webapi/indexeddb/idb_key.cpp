// IndexedDB 3 §2.8-§2.10: key comparison, key ranges and key path syntax. Owner: webapi-storage-idb.
#include "webapi/indexeddb/idb_key.h"

#include <algorithm>
#include <cstring>

namespace web::webapi::idb {

namespace {
// The order of the types (§2.8 "compare two keys" step 3). Min < every key < Max.
int rank(Key::Type t) { return static_cast<int>(t); }
}  // namespace

int compare(const Key& a, const Key& b) {
  if (a.type != b.type) return rank(a.type) < rank(b.type) ? -1 : 1;
  switch (a.type) {
    case Key::Type::Min:
    case Key::Type::Max:
      return 0;
    case Key::Type::Number:
    case Key::Type::Date:
      return a.number < b.number ? -1 : a.number > b.number ? 1 : 0;
    case Key::Type::String: {
      int c = a.string.view().compare(b.string.view());  // code unit order, as the specification demands
      return c < 0 ? -1 : c > 0 ? 1 : 0;
    }
    case Key::Type::Binary: {
      size_t n = std::min(a.binary.size(), b.binary.size());
      int c = n ? std::memcmp(a.binary.data(), b.binary.data(), n) : 0;
      if (c) return c < 0 ? -1 : 1;
      return a.binary.size() < b.binary.size() ? -1 : a.binary.size() > b.binary.size() ? 1 : 0;
    }
    case Key::Type::Array: {
      size_t n = std::min(a.array.size(), b.array.size());
      for (size_t i = 0; i < n; ++i)
        if (int c = compare(a.array[i], b.array[i])) return c;
      return a.array.size() < b.array.size() ? -1 : a.array.size() > b.array.size() ? 1 : 0;
    }
  }
  return 0;
}

// §2.9 "is a key in a key range".
bool KeyRange::contains(const Key& key) const {
  if (lower) {
    int c = compare(*lower, key);
    if (c > 0 || (c == 0 && lowerOpen)) return false;
  }
  if (upper) {
    int c = compare(key, *upper);
    if (c > 0 || (c == 0 && upperOpen)) return false;
  }
  return true;
}

namespace {
bool isIdentifierStart(char16_t c) { return c == '$' || c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80; }
bool isIdentifierPart(char16_t c) { return isIdentifierStart(c) || (c >= '0' && c <= '9'); }
}  // namespace

// §2.10 "valid key path": a DOMString that is the empty string, an identifier, or identifiers separated by U+002E.
bool isValidKeyPathString(StringView path) {
  if (path.empty()) return true;
  bool start = true;
  for (char16_t c : path) {
    if (c == '.') {
      if (start) return false;
      start = true;
    } else if (start ? !isIdentifierStart(c) : !isIdentifierPart(c)) {
      return false;
    } else {
      start = false;
    }
  }
  return !start;
}

bool isValidKeyPath(const KeyPath& path) {
  switch (path.kind) {
    case KeyPath::Kind::Null:
      return true;
    case KeyPath::Kind::String:
      return isValidKeyPathString(path.string.view());
    case KeyPath::Kind::Array:
      if (path.array.empty()) return false;
      for (const String& s : path.array)
        if (!isValidKeyPathString(s.view())) return false;
      return true;
  }
  return false;
}

std::vector<String> splitKeyPath(const String& path) {
  std::vector<String> parts;
  if (path.isEmpty()) return parts;
  StringView v = path.view();
  size_t from = 0;
  while (true) {
    size_t dot = v.find(u'.', from);
    parts.push_back(String(v.substr(from, dot == StringView::npos ? StringView::npos : dot - from)));
    if (dot == StringView::npos) break;
    from = dot + 1;
  }
  return parts;
}

}  // namespace web::webapi::idb
