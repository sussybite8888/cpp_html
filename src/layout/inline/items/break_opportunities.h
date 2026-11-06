// Soft wrap opportunities of a text content (CSS Text 3 §5), computed once per set of options, as Blink's
// LazyLineBreakIterator answers them: preserved or not, spaces break after their run; ASCII pairs follow a table
// measured from Chrome 156 (tests/probes/layout-inline-breaking/ascii-pairs.chrome.json); everything else follows UAX
// #14 (unicode::LineBreaker, which stands in for ICU's rules) with the keep-all and break-all rules on top.
#pragma once

#include <algorithm>
#include <memory>
#include <vector>

#include "base/string.h"
#include "layout/inline/inline_item.h"
#include "style/computed_style.h"

namespace web::layout {

enum class LineBreakType : uint8_t { Normal, BreakAll, KeepAll, BreakCharacter };

class BreakOpportunities {
 public:
  BreakOpportunities(StringView text, LineBreakType, style::ELineBreak strictness, bool afterEverySpace,
                     const char* language);
  bool isBreakable(uint32_t offset) const {
    return std::binary_search(offsets_.begin(), offsets_.end(), offset) && !isOnlyFromBefore(offset);
  }
  // First opportunity at or after `offset`; the end of the text when none.
  uint32_t next(uint32_t offset) const;
  // Last opportunity at or before `offset` and after `min`; `min` when none.
  uint32_t previous(uint32_t offset, uint32_t min) const;

 private:
  bool isOnlyFromBefore(uint32_t offset) const {
    return std::binary_search(onlyFromBefore_.begin(), onlyFromBefore_.end(), offset);
  }
  // Sorted: a word cut into many items, or that fills many lines, is not walked to its end for each of them.
  std::vector<uint32_t> offsets_;
  // `word-break: break-all`, as Blink's iterator: after a combining mark there is an opportunity for a scan that comes
  // from before the mark, whose class it takes, but not for one that starts there, where the class is the mark's.
  std::vector<uint32_t> onlyFromBefore_;
};

// The memoized table for these options.
std::shared_ptr<const BreakOpportunities> breakOpportunitiesFor(const InlineItemsData&, LineBreakType,
                                                                style::ELineBreak strictness, bool afterEverySpace,
                                                                const style::ComputedStyle&);

// Spaces that hang and break after their run (Blink's IsBreakableSpace).
inline bool isBreakableSpace(char16_t c) { return c == ' ' || c == '\t' || c == '\n'; }
// As measured in Chrome 156, U+3000 hangs at the end of a line too, whatever white-space says, unlike other spaces.
inline bool isHangingSpace(char16_t c) { return isBreakableSpace(c) || c == 0x3000; }

}  // namespace web::layout
