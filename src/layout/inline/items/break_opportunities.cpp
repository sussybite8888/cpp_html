#include "layout/inline/items/break_opportunities.h"

#include <algorithm>

#include "base/utf.h"
#include "unicode/line_break.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

namespace web::layout {

namespace {

constexpr char16_t kNoBreakSpace = 0xA0;

bool contains(const char* set, char16_t c) {
  for (; *set; ++set)
    if (static_cast<char16_t>(*set) == c) return true;
  return false;
}
bool isAsciiPrintable(char16_t c) { return c >= 0x21 && c < 0x7F; }
bool isAsciiDigit(char16_t c) { return c >= '0' && c <= '9'; }
bool isAsciiAlnum(char16_t c) { return isAsciiDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// Chrome's table for a pair of printable ASCII characters, as measured (ascii-pairs.chrome.json): closing and symbol
// characters break before an opening bracket, a hyphen and a question mark before most things, the rest never.
bool asciiBreak(char16_t last, char16_t ch) {
  if (last == '-') return !contains("!$),./:;?]}", ch);
  if (last == '?') return !contains("!\"'),./:;?]}", ch);
  if (contains("!\"#%&)*+,.:;=>\\]|}~", last)) return contains("(<[{", ch);
  return false;
}

// The same with `word-break: break-all` (the rows that differ, grouped by what they do not break before).
bool asciiBreakAll(char16_t last, char16_t ch) {
  if (last == '-' || last == '?' || last == '"') return asciiBreak(last, ch);
  if (last == '\'' || last == '(' || last == '[' || last == '{') return false;
  if (last == '$') return ch == '%';
  if (last == '\\') return contains("%(<[{", ch);
  if (last == '!' || last == '%') return !contains("!\"'),./:;?]}", ch);
  if (contains(",.:;", last)) return !contains("!\"$%'),./:;?\\]}", ch);
  return !contains("!\"%'),./:;?]}", ch);
}

bool isOtherSpaceSeparator(char16_t c) {
  return c != ' ' && c != kNoBreakSpace && unicode::generalCategory(c) == unicode::GeneralCategory::Zs;
}

// Blink's ShouldKeepAfterKeepAll: letters and digits of no complex context stay together.
bool isKeepAllLetter(uint32_t c) {
  if (!unicode::isLetter(c) && !unicode::isNumber(c)) return false;
  return unicode::lineBreakClass(c) != unicode::LineBreakClass::SA;
}

// Only zh and ja have language-dependent opportunities (CSS Text 3 §5.2).
const char* breakLanguage(const String& locale) {
  const StringView v = locale.view();
  const auto starts = [&](const char* tag) {
    size_t n = 0;
    for (; tag[n]; ++n)
      if (n >= v.size() || (v[n] | 0x20) != tag[n]) return false;
    return n == v.size() || v[n] == '-' || v[n] == '_';
  };
  if (starts("ja")) return "ja";
  if (starts("zh") || starts("cmn") || starts("yue")) return "zh";
  return nullptr;
}

}  // namespace

BreakOpportunities::BreakOpportunities(StringView text, LineBreakType type, style::ELineBreak strictness,
                                       bool afterEverySpace,
                                       const char* language) {
  using LB = unicode::LineBreakClass;
  const size_t n = text.size();
  if (!n) return;
  if (type == LineBreakType::BreakCharacter) {
    // As measured, U+3000 stays on the line.
    for (size_t b : unicode::graphemeBoundaries(text))
      if (b && (b == n || !isOtherSpaceSeparator(text[b]))) offsets_.push_back(static_cast<uint32_t>(b));
    return;
  }
  std::vector<uint8_t> marks(n + 1, 0);
  marks[n] = 1;
  const bool breakAll = type == LineBreakType::BreakAll, keepAll = type == LineBreakType::KeepAll;
  const bool loose = strictness == style::ELineBreak::Loose;
  // ICU's answer is only needed around non-ASCII text: skip it for ASCII-only text, the common case.
  const bool ascii = std::all_of(text.begin(), text.end(), [](char16_t c) { return c < 0x80; });
  std::optional<unicode::LineBreaker> icu, looseIcu;
  if (!ascii) {
    unicode::LineBreakOptions options;
    options.wordBreak = breakAll ? unicode::WordBreakMode::BreakAll : unicode::WordBreakMode::Normal;
    // The Chinese and Japanese opportunities need the `normal` or `loose` keyword: `auto` is ICU's default rules there.
    options.lineBreak = strictness == style::ELineBreak::Strict ? unicode::LineBreakMode::Strict
        : unicode::LineBreakMode::Normal;
    options.language = strictness == style::ELineBreak::Auto ? nullptr : language;
    // CSS Text 3 §5.2: except with `strict`, small kana and U+30FC may start a line, in every language as measured:
    // they are class ID (UAX #14 LB1 leaves CJ to the implementation; unicode::LineBreaker takes NS except for
    // `loose`). ICU's `normal` and `loose` rules for ja and zh make U+201C an opening and U+201D a closing bracket.
    std::u16string tailored(text);
    const bool cjkQuotes = options.language && strictness != style::ELineBreak::Strict;
    for (char16_t& c : tailored) {
      // Chrome's ICU is older than the tables here. There U+00AD is class BA, so LB20a keeps no word-initial soft
      // hyphen with its word, while it does keep U+2012 and U+2013, which are BA here; U+2010 has the rule here. U+00B7
      // and U+0387 are class AL there (IS here, what U+00A7 is not), U+FE51 is ID (CL here, what U+3042 is not). A probe
      // of every code point assigned in both finds no other difference (word-initial.chrome.json has the pairs).
      if (c == 0xAD) c = 0x2012;
      else if (c == 0x2012 || c == 0x2013) c = 0x2010;
      else if (c == 0xB7 || c == 0x387) c = 0xA7;
      else if (c == 0xFE51) c = 0x3042;
      else if (cjkQuotes && c == 0x201C) c = 0x3008;
      else if (cjkQuotes && c == 0x201D) c = 0x3009;
      else if (c >= 0x3000 && strictness != style::ELineBreak::Strict && unicode::lineBreakClass(c) == LB::CJ) c =
          0x3042;
    }
    icu.emplace(StringView(tailored), options);
    if (loose) {
      options.lineBreak = unicode::LineBreakMode::Loose;
      looseIcu.emplace(StringView(tailored), options);
    }
  }
  // CSS Text 3 §5.2 `loose` on top of `normal`, as measured: unicode::LineBreaker's table for it also breaks before
  // ellipses and closing punctuation, which Chrome does not.
  const auto looseAllows = [&](size_t i, char16_t last, char16_t ch) {
    if (!looseIcu || looseIcu->at(i) == unicode::BreakOpportunity::None) return false;
    const LB lastClass = unicode::lineBreakClass(last), chClass = unicode::lineBreakClass(ch);
    if (chClass == LB::IN || chClass == LB::CL || chClass == LB::CP || chClass == LB::EX || chClass == LB::IS ||
        chClass == LB::SY)
      return ch == 0xFF01 || ch == 0xFF1F || ch == 0x203C || ch == 0xFF1A || ch == 0xFF1B;
    if (chClass == LB::PO) return lastClass == LB::ID || lastClass == LB::H2 || lastClass == LB::H3;
    return true;
  };
  for (size_t i = 1; i < n; ++i) {
    const char16_t ch = text[i], last = text[i - 1];
    const bool isSpace = isBreakableSpace(ch), lastIsSpace = isBreakableSpace(last);
    if (afterEverySpace) {
      if (lastIsSpace || isOtherSpaceSeparator(last)) {
        marks[i] = 1;
        continue;
      }
      if (isSpace || isOtherSpaceSeparator(ch)) continue;  // the opportunity is after it
    } else {
      if (isSpace) continue;
      if (lastIsSpace) {
        marks[i] = 1;
        continue;
      }
    }
    if (last == '-' && isAsciiDigit(ch)) {
      // Blink's ShouldBreakAfter: a hyphen before a digit may be a minus sign: only after a letter or digit.
      marks[i] = i >= 2 && isAsciiAlnum(text[i - 2]);
      continue;
    }
    if (isAsciiPrintable(last) && isAsciiPrintable(ch)) {
      marks[i] = breakAll ? asciiBreakAll(last, ch) : asciiBreak(last, ch);
      continue;
    }
    if (ch <= 0x7F && last <= 0x7F) continue;
    if (keepAll) {
      size_t at = i;
      const uint32_t next = decodeUtf16(text, at);
      size_t before = i;
      uint32_t previous = decodeUtf16Backward(text, before);
      if (unicode::isMark(previous) && before) previous = decodeUtf16Backward(text, before);
      if (isKeepAllLetter(previous) && isKeepAllLetter(next)) continue;
    }
    const LB lastClass = last == 0xAD ? LB::BA : unicode::lineBreakClass(last), chClass = unicode::lineBreakClass(ch);
    // ICU keeps the older UAX #14 LB12a: a break between BA and GL.
    if (lastClass == LB::BA && chClass == LB::GL) {
      marks[i] = 1;
      continue;
    }
    if (breakAll) {
      // Blink's table for break-all treats `+` like a letter, and a hyphen stays with the letter after it.
      const bool letter = chClass == LB::AL || chClass == LB::HL || chClass == LB::SA;
      if (last == '+' && letter) {
        marks[i] = 1;
        continue;
      }
      if (last == '-' && letter) continue;
      if (ch == '-' &&
          (lastClass == LB::AL || lastClass == LB::HL || lastClass == LB::SA || lastClass == LB::CM ||
           lastClass == LB::PO)) {
        marks[i] = 1;
        continue;
      }
    }
    if (!icu) continue;
    marks[i] = icu->at(i) != unicode::BreakOpportunity::None || looseAllows(i, last, ch);
  }
  for (size_t i = 1; i <= n; ++i) {
    if (!marks[i]) continue;
    offsets_.push_back(static_cast<uint32_t>(i));
    if (breakAll && i < n && unicode::lineBreakClass(text[i - 1]) == LB::CM)
      onlyFromBefore_.push_back(static_cast<uint32_t>(i));
  }
}

uint32_t BreakOpportunities::next(uint32_t offset) const {
  auto it = std::lower_bound(offsets_.begin(), offsets_.end(), offset);
  if (it != offsets_.end() && *it == offset && isOnlyFromBefore(offset)) ++it;
  return it != offsets_.end() ? *it : offsets_.empty() ? 0 : offsets_.back();
}

uint32_t BreakOpportunities::previous(uint32_t offset, uint32_t min) const {
  for (auto it = std::upper_bound(offsets_.begin(), offsets_.end(), offset); it != offsets_.begin() && *(it - 1) > min;
       --it) {
    if (!isOnlyFromBefore(*(it - 1))) return *(it - 1);
  }
  return min;
}

std::shared_ptr<const BreakOpportunities> breakOpportunitiesFor(const InlineItemsData& d, LineBreakType type,
                                                                style::ELineBreak strictness, bool afterEverySpace,
                                                                const style::ComputedStyle& s) {
  // The language only matters for `line-break` values other than auto. Of the block when the style does not say.
  const char* language = breakLanguage(!s.fontDescription().locale.isEmpty() ? s.fontDescription().locale : d.language);
  const uint64_t key = static_cast<uint64_t>(type) | (static_cast<uint64_t>(strictness) << 4) |
                       (static_cast<uint64_t>(afterEverySpace) << 8) |
                           (static_cast<uint64_t>(language ? language[0] : 0) << 9);
  std::shared_ptr<const BreakOpportunities>& slot = d.breakOpportunities[key];
  if (!slot) slot =
      std::make_shared<const BreakOpportunities>(d.textContent.view(), type, strictness, afterEverySpace, language);
  return slot;
}

}  // namespace web::layout
