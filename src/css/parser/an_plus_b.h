// The An+B microsyntax (CSS Syntax 3 §6).
#pragma once

#include <optional>

#include "base/ref_counted.h"
#include "css/parser/token_range.h"

namespace web::css {

class SelectorList;

// :nth-child(An+B [of S]) and friends. Users include css/selectors/selector.h (SelectorList must be complete).
struct NthData {
  int a = 0, b = 0;
  RefPtr<const SelectorList> of;
  // True when some n >= 0 gives a*n + b == oneBasedIndex.
  bool matchesIndex(int oneBasedIndex) const;
};

// Parses An+B at the cursor (leading whitespace skipped). On success the
// cursor is after the last An+B token; trailing tokens (e.g. "of S") remain.
std::optional<NthData> parseAnPlusB(TokenRange&);

}  // namespace web::css
