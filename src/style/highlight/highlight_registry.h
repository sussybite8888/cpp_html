// CSS Custom Highlight API 1 (§3 Highlight, §4 HighlightRegistry = CSS.highlights). Declared by w0-style as plain
// containers; owned by css-typed-om-highlight (setlike/maplike bindings, per-document registry, ::highlight()
// painting data for paint-text).
#pragma once

#include <utility>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"

namespace web::dom {
class AbstractRange;
}

namespace web::style {

class Highlight final : public RefCounted<Highlight>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class Type : uint8_t { Highlight, SpellingError, GrammarError };
  int priority = 0;
  Type type = Type::Highlight;
  std::vector<RefPtr<dom::AbstractRange>> ranges;  // setlike entries in insertion order
};

class HighlightRegistry final : public RefCounted<HighlightRegistry>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  Highlight* get(const AtomicString& name) const {
    size_t i = indexOf(name);
    return i < entries.size() ? entries[i].second.get() : nullptr;
  }
  void set(const AtomicString& name, Highlight& h) {
    size_t i = indexOf(name);
    if (i < entries.size()) entries[i].second = &h;
    else entries.emplace_back(name, &h);
  }
  size_t indexOf(const AtomicString& name) const {
    size_t i = 0;
    while (i < entries.size() && !(entries[i].first == name)) ++i;
    return i;
  }
  std::vector<std::pair<AtomicString, RefPtr<Highlight>>> entries;  // maplike entries in insertion order
};

}  // namespace web::style
