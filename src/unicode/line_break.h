// Line breaking (UAX #14) and CSS Text 3 tailoring.
//
// LineBreaker reports break opportunities for a UTF-16 text run. CSS options
// alter the UAX #14 result as the spec requires:
//   word-break: normal | break-all | keep-all | break-word(legacy)
//   line-break: auto | loose | normal | strict | anywhere
//   overflow-wrap handled by the caller (emergency breaks when nothing fits)
//   white-space collapse and the "soft wrap opportunity" rules of
//   CSS Text 3 §5.2 (e.g. breaks around preserved spaces, ZWSP, hyphens).
// Hyphenation (hyphens: auto) is a separate dictionary-based pass provided by
// Hyphenator; `hyphens: manual` honours U+00AD here.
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
  bool preserveSpaces = false;   // white-space: pre / pre-wrap / break-spaces
  bool breakSpaces = false;      // white-space: break-spaces
  bool allowSoftHyphen = true;   // hyphens != none
  const char* language = nullptr;  // BCP 47, for CJ tailoring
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

// Dictionary hyphenation (hyphens: auto). Patterns are embedded for en-US and
// a handful of European languages; returns candidate positions (code unit
// indices) inside a word.
std::vector<size_t> hyphenationPoints(StringView word, const char* language);

}  // namespace web::unicode
