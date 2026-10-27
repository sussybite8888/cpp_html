// Owner: shaping-ot. itemize(): splitting text into runs of uniform font, script, direction and orientation,
// following Blink's RunSegmenter (run_segmenter.cc) and HarfBuzzShaper's font fallback per segment:
//   * ScriptRunIterator (script_run_iterator.cc): UAX #24 Script and Script_Extensions sets intersected along
//     the run; Common and Inherited characters join the surrounding run (leading ones the following script);
//     paired brackets (UAX #9 BD16 pairs) close with the script their opening bracket resolved to;
//   * OrientationIterator: in vertical text with `text-orientation: mixed`, characters whose UAX #50
//     Vertical_Orientation is U, Tu or Tr stay upright, the rest are set sideways; grapheme extenders follow
//     their base (CSS Writing Modes 4 §5.1);
//   * SymbolsIterator: emoji vs. text presentation (emoji.h);
//   * SmallCapsIterator: case runs when small caps are synthesized;
//   * bidi level runs (UAX #9 levels from unicode::resolveLevels).
// Each segment starts a font fallback run (FontList::beginRun) and every grapheme cluster (UAX #29) takes
// FontList::fontForCluster(cluster, script, presentation, locale), so a cluster never spans two fonts.
#include <algorithm>
#include <deque>

#include "base/utf.h"
#include "fonts/shaper.h"
#include "fonts/shaping/emoji.h"
#include "fonts/shaping/script_data.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

namespace web::fonts {

using unicode::Script;

unsigned scriptsOf(uint32_t cp, Script* out, unsigned capacity) {
  if (!capacity) return 0;
  Script primary = unicode::script(cp);
  out[0] = primary;
  unsigned n = 1;
  using namespace shaping_data;
  size_t lo = 0, hi = kScxRangeCount;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (cp < kScxRanges[mid].start) hi = mid;
    else if (cp > kScxRanges[mid].end) lo = mid + 1;
    else {
      uint16_t set = kScxRanges[mid].set;
      for (unsigned k = kScxSetOffsets[set]; k < kScxSetOffsets[set + 1] && n < capacity; ++k) {
        Script s = static_cast<Script>(kScxSetScripts[k]);
        if (s != primary) out[n++] = s;
      }
      break;
    }
  }
  return n;
}

bool isUprightInMixedVertical(uint32_t cp) {
  using namespace shaping_data;
  size_t lo = 0, hi = kUprightRangeCount;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (cp < kUprightRanges[mid][0]) hi = mid;
    else if (cp > kUprightRanges[mid][1]) lo = mid + 1;
    else return true;
  }
  return false;
}

namespace {

bool commonOrInherited(Script s) { return s == Script::Common || s == Script::Inherited; }

// Blink's ScriptRunIterator.
class ScriptRunIterator {
 public:
  explicit ScriptRunIterator(StringView text) : text_(text) {
    if (aheadPos_ < text_.size()) {
      // Priming with Common makes the first merge pick the script of the first character.
      current_ = {Script::Common};
      aheadChar_ = decodeUtf16(text_, aheadPos_);
      scripts(aheadChar_, ahead_);
    }
  }

  bool consume(size_t& limit, Script& script) {
    if (current_.empty()) return false;
    size_t pos;
    uint32_t ch;
    while (fetch(pos, ch)) {
      bool open = false;
      uint32_t pair = unicode::bidiPairedBracket(ch, open);
      if (pair && open) openBracket(ch);
      else if (pair) closeBracket(ch);
      if (!mergeSets()) {
        limit = pos;
        script = resolve();
        // An opening bracket that ends the run belongs to the next one.
        fixupStack(script, pair && open);
        current_ = next_;
        commonPreferred_ = Script::Common;
        return true;
      }
    }
    limit = text_.size();
    script = resolve();
    current_.clear();
    return true;
  }

 private:
  static constexpr size_t kMaxScripts = 32, kMaxBrackets = 32;
  struct Bracket {
    uint32_t ch;
    Script script;
  };

  static void scripts(uint32_t ch, std::vector<Script>& out) {
    Script buf[kMaxScripts];
    unsigned n = scriptsOf(ch, buf, kMaxScripts);
    out.assign(buf, buf + n);
  }

  Script resolve() const {
    Script s = current_.empty() ? Script::Common : current_[0];
    return s == Script::Common ? commonPreferred_ : s;
  }

  void openBracket(uint32_t ch) {
    if (brackets_.size() == kMaxBrackets) {
      brackets_.pop_front();
      if (fixupDepth_ == kMaxBrackets) --fixupDepth_;
    }
    fixupStack(resolve(), false);
    brackets_.push_back({ch, Script::Common});
    ++fixupDepth_;
  }

  void closeBracket(uint32_t ch) {
    bool open = false;
    uint32_t target = unicode::bidiPairedBracket(ch, open);
    for (size_t k = brackets_.size(); k-- > 0;) {
      if (brackets_[k].ch != target) continue;
      // Matched: the closing bracket takes the opening one's resolved script. Blink pops the brackets above
      // the match and leaves the matched one on the stack.
      if (brackets_[k].script != Script::Common) next_ = {brackets_[k].script};
      size_t popped = brackets_.size() - 1 - k;
      brackets_.resize(k + 1);
      fixupDepth_ = fixupDepth_ > popped ? fixupDepth_ - popped : 0;
      return;
    }
  }

  void fixupStack(Script resolved, bool excludeLast) {
    size_t count = std::min(fixupDepth_, brackets_.size());
    if (!count) return;
    size_t k = brackets_.size();
    if (excludeLast) {
      --k;
      --count;
      fixupDepth_ = 1;
    } else {
      fixupDepth_ = 0;
    }
    for (; count; --count) brackets_[--k].script = resolved;
  }

  // Intersects the current script set with the next character's; false ends the run.
  bool mergeSets() {
    if (next_.empty() || current_.empty()) return false;
    Script priority = current_[0];
    // A Common/Inherited next character is compatible with anything.
    if (commonOrInherited(next_[0])) {
      if (next_.size() == 2 && commonOrInherited(priority) && commonPreferred_ == Script::Common)
        commonPreferred_ = next_[1];
      return true;
    }
    // A Common/Inherited current set takes the next character's set.
    if (commonOrInherited(priority)) {
      current_ = next_;
      return true;
    }
    bool havePriority = std::find(next_.begin(), next_.end(), priority) != next_.end();
    if (current_.size() == 1) return havePriority;
    size_t nextFrom = 0;
    if (!havePriority) {
      priority = next_[0];
      nextFrom = 1;
      havePriority = std::find(current_.begin() + 1, current_.end(), priority) != current_.end();
    }
    // Keep the priority script, then the other current scripts the next set also has.
    std::vector<Script> merged;
    if (havePriority) merged.push_back(priority);
    if (nextFrom < next_.size())
      for (size_t k = 1; k < current_.size(); ++k)
        if (std::find(next_.begin() + static_cast<long>(nextFrom), next_.end(), current_[k]) != next_.end())
          merged.push_back(current_[k]);
    if (merged.empty()) return false;
    current_ = merged;
    return true;
  }

  bool fetch(size_t& pos, uint32_t& ch) {
    if (aheadPos_ > text_.size()) return false;
    pos = aheadPos_ - (aheadChar_ >= 0x10000 ? 2 : 1);
    ch = aheadChar_;
    std::swap(next_, ahead_);
    if (aheadPos_ == text_.size()) {
      ++aheadPos_;  // the last character still has to be processed
      return true;
    }
    aheadChar_ = decodeUtf16(text_, aheadPos_);
    scripts(aheadChar_, ahead_);
    if (ahead_.empty()) return false;
    if (ahead_[0] == Script::Inherited && ahead_.size() > 1) {
      if (next_[0] == Script::Common) {
        // An inherited character with extensions after a Common one decides the Common character's scripts.
        next_.assign(ahead_.begin() + 1, ahead_.end());
        ahead_.resize(1);
      } else {
        ahead_.resize(1);
      }
    }
    return true;
  }

  StringView text_;
  std::vector<Script> current_, next_, ahead_;
  std::deque<Bracket> brackets_;
  size_t fixupDepth_ = 0;
  size_t aheadPos_ = 0;
  uint32_t aheadChar_ = 0;
  Script commonPreferred_ = Script::Common;
};

bool isGraphemeExtend(uint32_t cp) {
  return unicode::graphemeBreak(cp) == unicode::GraphemeBreak::Extend && !unicode::isEmojiModifier(cp);
}

bool changesWhenUppercased(uint32_t cp) {
  if (unicode::toUpperSimple(cp) != cp) return true;
  if (cp < 0xDF) return false;
  std::u16string s;
  appendUtf16(s, cp);
  return unicode::toUpper(String(StringView(s))) != String(StringView(s));
}

struct Boundaries {
  std::vector<size_t> ends;
  size_t at = 0;
  size_t current(size_t textSize) const { return at < ends.size() ? ends[at] : textSize; }
  void advancePast(size_t pos) {
    while (at < ends.size() && ends[at] <= pos) ++at;
  }
};

}  // namespace

std::vector<Run> itemize(StringView text, const std::vector<uint8_t>& levels, FontList& fonts, const ItemizeOptions& options) {
  std::vector<Run> runs;
  if (text.empty()) return runs;
  const size_t n = text.size();
  auto levelAt = [&](size_t i) -> uint8_t { return i < levels.size() ? levels[i] : 0; };

  // Script runs.
  std::vector<std::pair<size_t, Script>> scriptRuns;
  {
    ScriptRunIterator it(text);
    size_t limit;
    Script s;
    while (it.consume(limit, s)) scriptRuns.push_back({limit, s});
  }
  // Orientation runs (vertical-mixed only), emoji presentation, small-caps case runs, bidi levels.
  std::vector<std::pair<size_t, GlyphOrientation>> orientationRuns;
  GlyphOrientation fixed = !options.vertical ? GlyphOrientation::Horizontal
                           : options.textOrientation == gfx::TextOrientation::Upright ? GlyphOrientation::VerticalUpright
                           : options.textOrientation == gfx::TextOrientation::Sideways ? GlyphOrientation::VerticalRotated
                                                                                        : GlyphOrientation::Horizontal;
  bool mixed = options.vertical && options.textOrientation == gfx::TextOrientation::Mixed;
  if (mixed) {
    bool have = false;
    GlyphOrientation cur = GlyphOrientation::VerticalUpright;
    for (size_t i = 0; i < n;) {
      size_t at = i;
      uint32_t cp = decodeUtf16(text, i);
      if (have && isGraphemeExtend(cp)) continue;
      GlyphOrientation o = isUprightInMixedVertical(cp) ? GlyphOrientation::VerticalUpright : GlyphOrientation::VerticalRotated;
      if (have && o != cur) orientationRuns.push_back({at, cur});
      cur = o;
      have = true;
    }
    orientationRuns.push_back({n, cur});
  }
  std::vector<EmojiSegment> emoji = emojiSegments(text, options.emoji);
  Boundaries caps, bidi, scriptB, orientB, emojiB;
  if (options.smallCaps) {
    int behavior = -1;
    for (size_t i = 0; i < n;) {
      size_t at = i;
      uint32_t cp = decodeUtf16(text, i);
      if (unicode::combiningClass(cp) && behavior >= 0) continue;
      int b = changesWhenUppercased(cp) ? 1 : 0;
      if (behavior >= 0 && b != behavior) caps.ends.push_back(at);
      behavior = b;
    }
  }
  for (size_t i = 1; i < n; ++i)
    if (levelAt(i) != levelAt(i - 1) && !isTrailSurrogate(text[i])) bidi.ends.push_back(i);
  for (const auto& r : scriptRuns) scriptB.ends.push_back(r.first);
  for (const auto& r : orientationRuns) orientB.ends.push_back(r.first);
  for (const EmojiSegment& e : emoji) emojiB.ends.push_back(e.end);

  std::vector<size_t> graphemes = unicode::graphemeBoundaries(text);
  size_t g = 0;
  size_t scriptIndex = 0, orientIndex = 0, emojiIndex = 0;
  for (size_t start = 0; start < n;) {
    size_t end = std::min({scriptB.current(n), orientB.current(n), emojiB.current(n), caps.current(n), bidi.current(n)});
    if (end <= start) end = n;
    while (scriptIndex + 1 < scriptRuns.size() && scriptRuns[scriptIndex].first <= start) ++scriptIndex;
    while (orientIndex + 1 < orientationRuns.size() && orientationRuns[orientIndex].first <= start) ++orientIndex;
    while (emojiIndex + 1 < emoji.size() && emoji[emojiIndex].end <= start) ++emojiIndex;
    Script script = scriptRuns.empty() ? Script::Common : scriptRuns[scriptIndex].second;
    GlyphOrientation orientation = mixed && !orientationRuns.empty() ? orientationRuns[orientIndex].second : fixed;
    bool emojiPresentation = !emoji.empty() && emoji[emojiIndex].emoji;
    EmojiPresentation presentation = emojiPresentation ? EmojiPresentation::Emoji
                                     : options.emoji == FontVariantEmoji::Text ? EmojiPresentation::Text
                                                                                : EmojiPresentation::Default;
    gfx::TextDirection direction = (levelAt(start) & 1) ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr;
    fonts.beginRun();
    // Grapheme clusters of the segment, each in one font.
    while (g < graphemes.size() && graphemes[g] <= start) ++g;
    size_t clusterStart = start;
    while (clusterStart < end) {
      size_t clusterEnd = g < graphemes.size() ? std::min(graphemes[g], end) : end;
      if (clusterEnd <= clusterStart) clusterEnd = end;
      StringView cluster = text.substr(clusterStart, clusterEnd - clusterStart);
      RefPtr<Font> font = fonts.fontForCluster(cluster, script, presentation, options.locale);
      // HarfBuzz shapes a space character the font lacks with its U+0020 glyph (and U+2011 with U+2010), so
      // Blink's fallback, which only replaces .notdef glyphs, keeps the first font with a space.
      size_t at = 0;
      uint32_t first = decodeUtf16(cluster, at);
      if (at == cluster.size() && first != 0x20 &&
          (first == 0x2011 || (unicode::generalCategory(first) == unicode::GeneralCategory::Zs && first != 0x1680))) {
        RefPtr<Font> spaceFont = fonts.fontForCluster(StringView(u" "), script, presentation, options.locale);
        if (spaceFont && spaceFont->data().hasGlyphFor(first == 0x2011 ? 0x2010 : 0x20)) font = spaceFont;
      }
      if (!runs.empty() && runs.back().end == clusterStart && runs.back().font == font && runs.back().script == script &&
          runs.back().direction == direction && runs.back().orientation == orientation && clusterStart != start)
        runs.back().end = clusterEnd;
      else
        runs.push_back({clusterStart, clusterEnd, script, direction, orientation, font});
      clusterStart = clusterEnd;
      if (g < graphemes.size() && graphemes[g] <= clusterStart) ++g;
    }
    for (Boundaries* b : {&scriptB, &orientB, &emojiB, &caps, &bidi}) b->advancePast(end);
    start = end;
  }
  return runs;
}

namespace {

// Blink's Character::IsCJKIdeographOrSymbol (character.cc): CJK ideographs, kana, bopomofo, CJK symbols and
// punctuation, fullwidth forms, enclosed and compatibility forms, emoji and a few isolated symbols.
bool isCjkIdeographOrSymbol(uint32_t c) {
  if (c < 0x2C7) return false;
  static constexpr uint32_t kIsolated[] = {
      0x2C7,  0x2CA,  0x2CB,  0x2D9,  0x2020, 0x2021, 0x2030, 0x203B, 0x203C, 0x2042, 0x2047, 0x2048, 0x2049, 0x2051,
      0x20DD, 0x20DE, 0x2100, 0x2103, 0x2105, 0x2109, 0x210A, 0x2113, 0x2116, 0x2121, 0x212B, 0x213B, 0x2150, 0x2151,
      0x2152, 0x217F, 0x2189, 0x2307, 0x2312, 0x23CE, 0x2423, 0x25A0, 0x25A1, 0x25A2, 0x25AA, 0x25AB, 0x25B1, 0x25B2,
      0x25B3, 0x25B6, 0x25B7, 0x25BC, 0x25BD, 0x25C0, 0x25C1, 0x25C6, 0x25C7, 0x25C9, 0x25CB, 0x25CC, 0x25EF, 0x2605,
      0x2606, 0x260E, 0x2616, 0x2617, 0x2640, 0x2642, 0x26A0, 0x26BD, 0x26BE, 0x2713, 0x271A, 0x273F, 0x2740, 0x2756,
      0x2763, 0x2B1A, 0xFE10, 0xFE11, 0xFE12, 0xFE19, 0xFF1D};
  if (std::binary_search(std::begin(kIsolated), std::end(kIsolated), c)) return true;
  static constexpr uint32_t kRanges[][2] = {
      // Ideographs: radicals, Kangxi, strokes, extension A, unified, compatibility and the supplementary planes.
      {0x2E80, 0x2FDF}, {0x31C0, 0x31EF}, {0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xF900, 0xFAFF}, {0x20000, 0x3134F},
      // Symbols: number forms, technical, enclosed alphanumerics, shapes, miscellaneous symbols, dingbats.
      {0x2156, 0x215A}, {0x2160, 0x216B}, {0x2170, 0x217B}, {0x23BE, 0x23CC}, {0x2460, 0x2492}, {0x249C, 0x24FF},
      {0x25CE, 0x25D3}, {0x25E2, 0x25E6}, {0x2600, 0x2603}, {0x2660, 0x266F}, {0x2672, 0x267D}, {0x2776, 0x277F},
      // Ideographic description characters, CJK symbols and punctuation (but U+3030), kana, bopomofo.
      {0x2FF0, 0x302F}, {0x3031, 0x312F}, {0x3190, 0x31BF}, {0x31F0, 0x31FF}, {0x3200, 0x33FF},
      // CJK compatibility forms, small form variants, halfwidth and fullwidth forms.
      {0xFE30, 0xFE6F}, {0xFF00, 0xFF0C}, {0xFF0E, 0xFF1A}, {0xFF1F, 0xFFEF},
      // Emoji (enclosed alphanumeric supplement, pictographs) and the skin-tone modifiers.
      {0x1F110, 0x1F129}, {0x1F130, 0x1F149}, {0x1F150, 0x1F169}, {0x1F170, 0x1F189}, {0x1F200, 0x1F6FF}};
  for (const auto& r : kRanges)
    if (c >= r[0] && c <= r[1]) return true;
  return false;
}

}  // namespace

std::vector<std::pair<size_t, size_t>> wordShapingRanges(StringView t) {
  std::vector<std::pair<size_t, size_t>> words;
  bool is8Bit = std::all_of(t.begin(), t.end(), [](char16_t c) { return c < 0x100; });
  for (size_t start = 0; start < t.size();) {
    size_t end;
    if (start + 1 == t.size() || t[start] == ' ' || t[start] == '\t') {
      end = start + 1;
    } else if (is8Bit) {
      end = start + 1;
      while (end < t.size() && t[end] != ' ' && t[end] != '\t') ++end;
    } else {
      size_t i = start;
      uint32_t ch = decodeUtf16(t, i);
      end = i;
      if (isCjkIdeographOrSymbol(ch)) {
        bool anyScript = !(unicode::script(ch) == unicode::Script::Common || unicode::script(ch) == unicode::Script::Inherited);
        bool delimited = false;
        for (; i < t.size(); end = i) {
          ch = decodeUtf16(t, i);
          if (unicode::isMark(ch) || unicode::generalCategory(ch) == unicode::GeneralCategory::Lm ||
              unicode::generalCategory(ch) == unicode::GeneralCategory::Sk || ch == 0x200D || unicode::isEmojiModifier(ch) ||
              unicode::isVariationSelector(ch))
            continue;
          if (isCjkIdeographOrSymbol(ch)) {
            bool common = unicode::script(ch) == unicode::Script::Common || unicode::script(ch) == unicode::Script::Inherited;
            if (common) continue;
            if (!anyScript) {
              anyScript = true;
              continue;
            }
          }
          delimited = true;
          break;
        }
        if (!delimited) end = t.size();
      } else {
        for (; end < t.size();) {
          if (t[end] == ' ' || t[end] == '\t') break;
          size_t j = end;
          if (isCjkIdeographOrSymbol(decodeUtf16(t, j))) break;
          end = j;
        }
      }
    }
    words.push_back({start, end});
    start = end;
  }
  return words;
}

}  // namespace web::fonts
