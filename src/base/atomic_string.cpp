#include "base/atomic_string.h"

#include <unordered_set>

namespace web {

namespace {

struct ImplViewHash {
  using is_transparent = void;
  size_t operator()(StringImpl* impl) const { return impl->hash(); }
  size_t operator()(StringView v) const { return stringHash(v); }
};
struct ImplViewEq {
  using is_transparent = void;
  bool operator()(StringImpl* a, StringImpl* b) const { return a == b || a->view() == b->view(); }
  bool operator()(StringImpl* a, StringView b) const { return a->view() == b; }
  bool operator()(StringView a, StringImpl* b) const { return a == b->view(); }
};

// Entries hold a raw pointer; StringImpl::~StringImpl removes itself when the
// atomic flag is set (see remove below), so the table never dangles.
using Table = std::unordered_set<StringImpl*, ImplViewHash, ImplViewEq>;
Table& table() {
  static Table* t = new Table();
  return *t;
}

RefPtr<StringImpl> intern(StringView v) {
  if (v.empty()) {
    StringImpl& e = StringImpl::empty();
    e.setAtomic(true);
    return &e;
  }
  Table& t = table();
  auto it = t.find(v);
  if (it != t.end()) return *it;
  RefPtr<StringImpl> impl = StringImpl::create(v);
  impl->setAtomic(true);
  // The table holds one reference so that lookups by view stay valid; the
  // entry is dropped when only the table references it (see sweep).
  impl->ref();
  t.insert(impl.get());
  return impl;
}

}  // namespace

AtomicString::AtomicString(const String& s) {
  if (s.isNull()) return;
  if (s.impl()->isAtomic()) {
    string_ = s;
    return;
  }
  string_ = String(intern(s.view()));
}

AtomicString::AtomicString(StringView s) : string_(String(intern(s))) {}

AtomicString AtomicString::toLowerASCII() const {
  if (isNull()) return *this;
  String lower = string_.toLowerASCII();
  if (lower.impl() == string_.impl()) return *this;
  return AtomicString(lower);
}

const AtomicString& AtomicString::null() {
  static const AtomicString s;
  return s;
}

const AtomicString& AtomicString::empty() {
  static const AtomicString s{StringView()};
  return s;
}

size_t atomicStringTableSize() { return table().size(); }

}  // namespace web
