// Computed counter directives (CSS Lists 3 §4.3: counter-reset, counter-increment, counter-set). Owned by
// props-layout; consumed by layout-tree's counter scopes (docs/design/layout.md §2).
#pragma once

#include <vector>

#include "base/atomic_string.h"

namespace web::style {

struct CounterDirective {
  AtomicString name;
  int value = 0;   // the integer, clamped to int32; the default is 0 (counter-increment: 1)
  bool operator==(const CounterDirective&) const = default;
};

// In source order; a name listed twice keeps both entries (Lists 3 §4.3 processes them in order). Empty: `none`.
struct CounterDirectives {
  std::vector<CounterDirective> items;
  bool isNone() const { return items.empty(); }
  // The last directive for `name`, if any.
  const CounterDirective* find(const AtomicString& name) const {
    for (auto it = items.rbegin(); it != items.rend(); ++it)
      if (it->name == name) return &*it;
    return nullptr;
  }
  bool operator==(const CounterDirectives&) const = default;
};

}  // namespace web::style
