// Unicode Bidirectional Algorithm (UAX #9) for inline layout.
//
// Usage by the inline formatting context (layout/inline/):
//   1. Build the paragraph's text (UTF-16) with bidi controls inserted for
//      `unicode-bidi: embed/isolate/bidi-override/plaintext` and `dir`
//      attributes (CSS Writing Modes 3 §2.2 maps these to LRE/RLE/LRI/RLI/
//      FSI/LRO/RLO/PDF/PDI pairs around the element's content).
//   2. resolveLevels() gives one embedding level per code unit (P2-P3, X1-X10,
//      W1-W7, N0-N2, I1-I2).
//   3. After line breaking, reorderLine() returns visual run order for the
//      code-unit range of each line (L1-L4; L1 trailing whitespace reset is
//      applied by the caller with resetTrailingWhitespaceLevels()).
//   4. Mirrored glyphs: isBidiMirrored()/bidiMirror() in properties.h.
#pragma once

#include <cstdint>
#include <vector>

#include "base/string.h"

namespace web::unicode {

enum class Direction : uint8_t { Ltr, Rtl };

struct BidiParagraph {
  Direction baseDirection;       // resolved (P2/P3 or forced)
  std::vector<uint8_t> levels;   // one per UTF-16 code unit (trail surrogates copy the lead's level)
};

// `forcedDirection` null -> P2/P3 auto detection (unicode-bidi: plaintext or dir=auto).
BidiParagraph resolveLevels(StringView paragraph, const Direction* forcedDirection);
// Rule P2/P3 only: first strong character's direction, or Ltr.
Direction detectBaseDirection(StringView text, bool* foundStrong = nullptr);

struct VisualRun {
  size_t start, end;  // code unit range [start, end) in logical order
  uint8_t level;
};
// Applies L1 to the given line range: trailing whitespace and isolate/segment
// separators reset to the paragraph level. Modifies `levels` for [start,end).
void resetTrailingWhitespaceLevels(StringView text, std::vector<uint8_t>& levels, size_t start, size_t end,
                                   uint8_t paragraphLevel);
// L2: returns runs of [start,end) in visual order (left to right).
std::vector<VisualRun> reorderLine(const std::vector<uint8_t>& levels, size_t start, size_t end);

}  // namespace web::unicode
