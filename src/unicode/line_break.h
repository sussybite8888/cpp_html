// Line breaking (UAX #14) and CSS Text 3 tailoring.
//
// LineBreaker reports break opportunities for a UTF-16 text run. CSS options
// alter the UAX #14 result as the spec requires:
//   word-break: normal | break-all | keep-all | break-word(legacy)
//   line-break: auto | loose | normal | strict | anywhere
//   overflow-wrap handled by the caller (emergency breaks when nothing fits)
//   white-space collapse and the "soft wrap opportunity" rules of
//   CSS Text 3 §5.2 (e.g. breaks around preserved spaces, ZWSP, hyphens).
// With default options the result equals UAX #14 (Unicode 18) LB1-LB31, which LineBreakTest.txt verifies.
// Hyphenation (hyphens: auto) has no dictionaries here; `hyphens: manual` honours U+00AD, reported as
// BreakOpportunity::SoftHyphen so layout can add the hyphen glyph.
#pragma once

#include <cstdint>
#include <vector>

#include "base/string.h"

namespace web::unicode {

enum class WordBreakMode : uint8_t { Normal, BreakAll, KeepAll, BreakWord };
enum class LineBreakMode : uint8_t { Auto, Loose, Normal, Strict, Anywhere };

struct LineBreakOptions {
  WordBreakMode wordBreak = WordBreakMode::Normal;
  LineBreakMode lineBreak = LineBreakMode::Auto;
  bool preserveSpaces = false;   // white-space: pre / pre-wrap / break-spaces (no effect here: layout hangs the spaces)
  bool breakSpaces = false;      // white-space: break-spaces: an opportunity after every preserved space or tab
  bool allowSoftHyphen = true;   // hyphens != none
  const char* language = nullptr;  // BCP 47; "zh"/"ja" enable the Chinese/Japanese-only loose/normal opportunities
};

enum class BreakOpportunity : uint8_t { None, Allowed, Mandatory, SoftHyphen };

class LineBreaker {
 public:
  LineBreaker(StringView text, const LineBreakOptions& options);
  // Opportunity *before* code unit index `i` (0 < i <= length).
  BreakOpportunity at(size_t i) const { return i < marks_.size() ? static_cast<BreakOpportunity>(marks_[i]) : BreakOpportunity::None; }
  // Next opportunity strictly after `i`, or text length if none.
  size_t next(size_t i) const;
  // Previous opportunity at or before `i`, or 0.
  size_t previous(size_t i) const;

 private:
  std::vector<uint8_t> marks_;
};

// Hyphenation candidates inside a word (code unit indices). Without pattern dictionaries these are the soft hyphen
// positions only: the index just after each U+00AD that follows a non-soft-hyphen and precedes more text.
std::vector<size_t> hyphenationPoints(StringView word, const char* language);

}  // namespace web::unicode
