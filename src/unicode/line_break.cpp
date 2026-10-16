// Owner: unicode-segmentation. UAX #14 line breaking stub. Moved verbatim from unicode_stubs.cpp by w0-lower-modules;
// the owning package replaces this file with the real algorithm (breaks at spaces until then).
#include <algorithm>
#include "base/string_utils.h"
#include "unicode/line_break.h"
#include "unicode/properties.h"

namespace web::unicode {

LineBreaker::LineBreaker(StringView text, const LineBreakOptions& options) {
  marks_.assign(text.size() + 1, static_cast<uint8_t>(BreakOpportunity::None));
  for (size_t i = 1; i <= text.size(); ++i) {
    char16_t prev = text[i - 1];
    if (prev == '\n') marks_[i] = static_cast<uint8_t>(BreakOpportunity::Mandatory);
    else if (prev == ' ' || prev == '\t' || prev == 0x200B) {
      if (i < text.size() && (text[i] == ' ' || text[i] == '\t') && !options.breakSpaces) continue;
      marks_[i] = static_cast<uint8_t>(BreakOpportunity::Allowed);
    } else if (prev == 0x00AD && options.allowSoftHyphen) {
      marks_[i] = static_cast<uint8_t>(BreakOpportunity::SoftHyphen);
    } else if (prev == '-' && i < text.size() && isASCIIAlpha(text[i])) {
      marks_[i] = static_cast<uint8_t>(BreakOpportunity::Allowed);
    } else if (options.wordBreak == WordBreakMode::BreakAll || options.lineBreak == LineBreakMode::Anywhere) {
      if (i < text.size() && !isTrailSurrogate(text[i])) marks_[i] = static_cast<uint8_t>(BreakOpportunity::Allowed);
    } else if (i < text.size()) {
      // CJK ideographs break anywhere in UAX #14 (ID class).
      size_t k = i;
      uint32_t next = decodeUtf16(text, k);
      size_t p = i;
      uint32_t prevCp = decodeUtf16Backward(text, p);
      if (lineBreakClass(prevCp) == LineBreakClass::ID || lineBreakClass(next) == LineBreakClass::ID)
        if (!isTrailSurrogate(text[i])) marks_[i] = static_cast<uint8_t>(BreakOpportunity::Allowed);
    }
  }
  if (!text.empty()) marks_[text.size()] = static_cast<uint8_t>(BreakOpportunity::Allowed);
}

size_t LineBreaker::next(size_t i) const {
  for (size_t j = i + 1; j < marks_.size(); ++j)
    if (marks_[j]) return j;
  return marks_.empty() ? 0 : marks_.size() - 1;
}

size_t LineBreaker::previous(size_t i) const {
  for (size_t j = std::min(i, marks_.size() - 1) + 1; j-- > 1;)
    if (marks_[j]) return j;
  return 0;
}

std::vector<size_t> hyphenationPoints(StringView, const char*) { return {}; }

}  // namespace web::unicode
