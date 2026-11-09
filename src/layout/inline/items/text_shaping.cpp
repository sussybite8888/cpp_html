#include "layout/inline/items/text_shaping.h"

#include <algorithm>
#include <cmath>
#include <list>
#include <unordered_map>

#include "base/utf.h"
#include "layout/layout_object.h"
#include "style/computed_style.h"
#include "unicode/properties.h"

namespace web::layout {

namespace {

using style::ComputedStyle;

bool isHorizontalMode(const ComputedStyle& s) { return gfx::isHorizontal(s.writingMode()); }

// Blink's Character::TreatAsSpace / TreatAsZeroWidthSpace (character.h).
bool treatAsSpace(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == 0xA0; }
bool treatAsZeroWidthSpace(char16_t c) {
  return c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0xAD || (c >= 0x200B && c <= 0x200F) ||
      (c >= 0x202A && c <= 0x202E) ||
         c == 0xFEFF || c == 0xFFFC;
}

// Far past any line, so that sums over a text stay finite whatever the style says.
float clampSpacing(float v) {
  constexpr float kLimit = 1 << 24;
  return v != v ? 0 : std::clamp(v, -kLimit, kLimit);
}

float resolveAgainstFontSize(const style::Length& l, const ComputedStyle& s) {
  if (l.isFixed()) return l.value();
  if (l.isPercent()) return l.value() * s.computedFontSize() / 100;
  if (l.isCalculated()) return l.calculation().evaluate(s.computedFontSize());
  return 0;
}

// Chrome's initial value of text-autospace is no-autospace (getComputedStyle says so), while style/fields declares
// `normal` (reported as a contract change): as long as they differ, `normal` here is the initial value, not an author's
// choice.
bool usesAutoSpace(const ComputedStyle& s) {
  static const style::ETextAutospace initial = ComputedStyle::initialStyle()->textAutospace();
  return s.textAutospace() == style::ETextAutospace::Normal && initial != style::ETextAutospace::Normal;
}

// CSS Text 4 §4.3 text-autospace: normal, as Blink's InlineTextAutoSpace: 1/8 em between an ideograph (Unified or
// compatibility ideographs, kana are "ideographs" there too) and a letter or digit of a non-ideographic script.
enum class AutoSpaceType : uint8_t { Other, Ideograph, LetterNumeral };
AutoSpaceType autoSpaceType(uint32_t c) {
  if (c < 0x2E80) {
    if (c < 0x41) return c >= '0' && c <= '9' ? AutoSpaceType::LetterNumeral : AutoSpaceType::Other;
    const unicode::GeneralCategory gc = unicode::generalCategory(c);
    using G = unicode::GeneralCategory;
    if (gc == G::Lu || gc == G::Ll || gc == G::Lt || gc == G::Lm || gc == G::Lo || gc == G::Nd) {
      return AutoSpaceType::LetterNumeral;
    }
    return AutoSpaceType::Other;
  }
  const unicode::Script script = unicode::script(c);
  if (script == unicode::Script::Han || script == unicode::Script::Hiragana || script == unicode::Script::Katakana)
    return unicode::isLetter(c) || unicode::generalCategory(c) == unicode::GeneralCategory::Nl
        ? AutoSpaceType::Ideograph
                                                                                                 : AutoSpaceType::Other;
  if (unicode::isLetter(c) || unicode::generalCategory(c) == unicode::GeneralCategory::Nd) {
    return unicode::isWide(c) ? AutoSpaceType::Other : AutoSpaceType::LetterNumeral;
  }
  return AutoSpaceType::Other;
}

// Script of text at `offset` per the whole-text segmentation; the end of that segment comes back in `segmentEnd`.
unicode::Script scriptAt(const InlineItemsData& d, uint32_t offset, uint32_t& segmentEnd) {
  const auto& segments = d.scriptSegments;
  auto it = std::upper_bound(segments.begin(), segments.end(), offset,
                             [](uint32_t v, const InlineItemsData::ScriptSegment& s) { return v < s.end; });
  if (it == segments.end()) {
    segmentEnd = static_cast<uint32_t>(d.textContent.length());
    return unicode::Script::Latin;
  }
  segmentEnd = it->end;
  return it->script;
}

// CSS Text 3 §8.2 and its script categories: no letter-spacing in cursive scripts, where gaps break the joins. Chrome 156
// follows that list exactly (letter-spacing-cursive.chrome.json measures the scripts that join and many that do not), by
// script run: the digits and punctuation of an Arabic run get none, its spaces and no-break spaces do.
bool isCursiveScript(unicode::Script s) {
  using S = unicode::Script;
  return s == S::Arabic || s == S::Hanifi_Rohingya || s == S::Mandaic || s == S::Mongolian || s == S::Nko ||
         s == S::Phags_Pa || s == S::Syriac;
}

// Adds spacing to the last glyph (in glyph order) of every cluster, as Blink's ShapeResult::ApplySpacing: `at` gets the
// spacing of the character at the cluster's logical start. Also text-autospace, inserted before the cluster on its
// side.
void applySpacing(fonts::ShapeResult& r, const InlineItemsData& d, const ComputedStyle& s, uint32_t start,
                  uint32_t end) {
  const StringView text = d.textContent.view();
  const float letter = usedLetterSpacing(s), word = usedWordSpacing(s);
  const bool autoSpace = usesAutoSpace(s) &&
      !(!isHorizontalMode(s) && s.textOrientation() == style::ETextOrientation::Upright);
  const float autoSpaceWidth = autoSpace ? s.computedFontSize() / 8 : 0;
  if (!letter && !word && !autoSpace) return;
  float added = 0;
  // Text-autospace compares a cluster with the character before it in logical order: only text with both kinds.
  bool needAutoSpace = false;
  if (autoSpace) {
    bool ideograph = false, letterNumeral = false;
    for (uint32_t i = start; i < end && !(ideograph && letterNumeral); ++i) {
      if (text[i] < 0x2E80 && text[i] != 0x0020 && !(text[i] >= 0xD800 && text[i] < 0xE000)) {
        letterNumeral = letterNumeral || autoSpaceType(text[i]) == AutoSpaceType::LetterNumeral;
        continue;
      }
      size_t at = i;
      const AutoSpaceType t = autoSpaceType(decodeUtf16(text, at));
      ideograph = ideograph || t == AutoSpaceType::Ideograph;
      letterNumeral = letterNumeral || t == AutoSpaceType::LetterNumeral;
    }
    needAutoSpace = ideograph && letterNumeral;
  }
  for (size_t i = 0; i < r.glyphs.size(); ++i) {
    if (i + 1 < r.glyphs.size() && r.glyphs[i + 1].cluster == r.glyphs[i].cluster) continue;
    fonts::ShapedGlyph& g = r.glyphs[i];
    const uint32_t at = g.cluster;
    if (at >= text.size()) continue;
    char16_t c = text[at];
    const bool space = treatAsSpace(c);
    if (space && c != 0xA0) c = ' ';
    float spacing = 0;
    if (letter && !treatAsZeroWidthSpace(c) && c != 0x200C && c != 0x200D) {
      uint32_t segmentEnd = 0;
      if (space || !isCursiveScript(scriptAt(d, at, segmentEnd))) spacing += letter;
    }
    if (word && space && (at || c == 0xA0)) spacing += word;
    if (needAutoSpace) {
      // Blink adds the space after the character on the left of the boundary (logical order for LTR text).
      size_t next = at;
      const AutoSpaceType here = autoSpaceType(decodeUtf16(text, next));
      if (next < end) {
        size_t after = next;
        const AutoSpaceType other = autoSpaceType(decodeUtf16(text, after));
        const bool boundary = (here == AutoSpaceType::Ideograph && other == AutoSpaceType::LetterNumeral) ||
                              (here == AutoSpaceType::LetterNumeral && other == AutoSpaceType::Ideograph);
        if (boundary) spacing += autoSpaceWidth;
      }
    }
    if (spacing) {
      g.advance += spacing;
      added += spacing;
    }
  }
  r.width += added;
}

// --- Cache ----------------------------------------------------------------------------------------------------------

constexpr size_t kMaxCachedGlyphs = 1 << 18;     // about 10 MB of ShapedGlyph
constexpr size_t kMaxGlyphsPerEntry = 1 << 16;

struct CacheKey {
  RefPtr<fonts::FontList> fonts;
  std::u16string text;           // the range with its context
  uint32_t rangeStart = 0, rangeLength = 0;
  uint32_t segmentHash = 0;
  float letterSpacing = 0, wordSpacing = 0;
  uint16_t flags = 0;
  bool operator==(const CacheKey& o) const {
    return fonts == o.fonts && rangeStart == o.rangeStart && rangeLength == o.rangeLength &&
        segmentHash == o.segmentHash &&
           letterSpacing == o.letterSpacing && wordSpacing == o.wordSpacing && flags == o.flags && text == o.text;
  }
};
struct CacheKeyHash {
  size_t operator()(const CacheKey& k) const {
    size_t h = std::hash<std::u16string_view>()(k.text);
    const auto mix = [&](size_t v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); };
    mix(reinterpret_cast<size_t>(k.fonts.get()));
    mix(k.rangeStart);
    mix(k.rangeLength);
    mix(k.segmentHash);
    mix(std::hash<float>()(k.letterSpacing));
    mix(std::hash<float>()(k.wordSpacing));
    mix(k.flags);
    return h;
  }
};
struct CacheEntry {
  CacheKey key;
  ShapedText value;
  uint32_t textStart = 0;  // where the cached clusters count from
};

class ShapeCache {
 public:
  static ShapeCache& instance() {
    static ShapeCache& cache = *new ShapeCache;  // never destroyed: the fonts it holds may go first at exit
    return cache;
  }
  const CacheEntry* find(const CacheKey& key) {
    auto it = map_.find(key);
    if (it == map_.end()) return nullptr;
    list_.splice(list_.begin(), list_, it->second);
    return &*it->second;
  }
  void insert(CacheKey key, const ShapedText& value, uint32_t textStart) {
    const size_t glyphs = value.result->glyphs.size();
    if (glyphs > kMaxGlyphsPerEntry) return;
    list_.push_front({key, value, textStart});
    map_.emplace(std::move(key), list_.begin());
    total_ += glyphs + 8;  // an empty entry still costs its key
    while (total_ > kMaxCachedGlyphs && !list_.empty()) {
      CacheEntry& last = list_.back();
      total_ -= last.value.result->glyphs.size() + 8;
      map_.erase(last.key);
      list_.pop_back();
    }
  }
  void clear() {
    map_.clear();
    list_.clear();
    total_ = 0;
  }

 private:
  std::list<CacheEntry> list_;
  std::unordered_map<CacheKey, std::list<CacheEntry>::iterator, CacheKeyHash> map_;
  size_t total_ = 0;
};

// The same glyphs with their clusters moved: the same text at another place of another text content.
ShapedText rebased(const ShapedText& shaped, uint32_t fromStart, uint32_t toStart) {
  if (fromStart == toStart) return shaped;
  auto copy = std::make_shared<fonts::ShapeResult>(*shaped.result);
  const int64_t delta = static_cast<int64_t>(toStart) - fromStart;
  for (fonts::ShapedGlyph& g : copy->glyphs) g.cluster = static_cast<uint32_t>(g.cluster + delta);
  copy->textStart = static_cast<size_t>(static_cast<int64_t>(copy->textStart) + delta);
  copy->textEnd = static_cast<size_t>(static_cast<int64_t>(copy->textEnd) + delta);
  return {std::move(copy), shaped.fontRuns};
}

ShapedText shapeUncached(const InlineItemsData& d, const ComputedStyle& s, gfx::TextDirection dir, uint32_t start,
                         uint32_t end, bool startsLine) {
  const StringView text = d.textContent.view();
  auto result = std::make_shared<fonts::ShapeResult>();
  result->direction = dir;
  result->textStart = start;
  result->textEnd = end;
  fonts::FontList& fonts = s.fontList();
  const fonts::FontDescription& desc = s.fontDescription();
  if (fonts.fonts().empty()) return {result, nullptr};
  StringView piece = text.substr(start, end - start);
  const std::vector<uint8_t> levels(piece.size(), dir == gfx::TextDirection::Rtl ? 1 : 0);
  fonts::ItemizeOptions itemize;
  itemize.vertical = !isHorizontalMode(s);
  itemize.textOrientation = s.writingMode() == gfx::WritingMode::SidewaysRl ||
      s.writingMode() == gfx::WritingMode::SidewaysLr
                                ? gfx::TextOrientation::Sideways
                                : static_cast<gfx::TextOrientation>(s.textOrientation());
  itemize.smallCaps = fonts::shapeOptionsFor(desc, unicode::Script::Common, dir, fonts::GlyphOrientation{}).smallCaps;
  itemize.emoji = desc.variantEmoji;
  itemize.locale = desc.locale;
  const std::vector<fonts::Run> runs = fonts::itemize(piece, levels, fonts, itemize);
  std::vector<GlyphFontRun> fontRuns;
  const size_t count = runs.size();
  const bool rtl = dir == gfx::TextDirection::Rtl;
  // Visual order: an RTL range is its logical runs backwards, and each run's glyphs are already visual.
  for (size_t k = 0; k < count; ++k) {
    const fonts::Run& run = runs[rtl ? count - 1 - k : k];
    const RefPtr<fonts::Font> font = run.font ? run.font
        : RefPtr<fonts::Font>(const_cast<fonts::Font*>(&fonts.primaryFont()));
    // One shape call per whole-text script segment inside the fallback run.
    std::vector<std::pair<uint32_t, uint32_t>> parts;
    std::vector<unicode::Script> scripts;
    for (uint32_t at = start + static_cast<uint32_t>(run.start), runEnd = start +
         static_cast<uint32_t>(run.end); at < runEnd;) {
      uint32_t segmentEnd = 0;
      const unicode::Script script = scriptAt(d, at, segmentEnd);
      const uint32_t to = std::min(segmentEnd, runEnd);
      parts.push_back({at, to});
      scripts.push_back(script);
      at = to;
    }
    for (size_t p = 0; p < parts.size(); ++p) {
      const size_t index = rtl ? parts.size() - 1 - p : p;
      fonts::ShapeOptions options = fonts::shapeOptionsFor(desc, scripts[index], dir, run.orientation);
      options.letterSpacing = usedLetterSpacing(s) != 0;
      options.textSpacingTrim = s.textSpacingTrim() != style::ETextSpacingTrim::SpaceAll;
      // Nothing before the start of a line takes part in contextual spacing: the shaper does not see it.
      const uint32_t base = startsLine ? start : 0;
      fonts::ShapeResult shaped =
          fonts::shape(*font, text.substr(base), parts[index].first - base, parts[index].second - base, options);
      if (shaped.glyphs.empty()) continue;
      for (fonts::ShapedGlyph& g : shaped.glyphs) g.cluster += base;
      if (!result->font) result->font = font;
      else if (font != result->font &&
               std::find(result->extraFonts.begin(), result->extraFonts.end(), font) == result->extraFonts.end())
        result->extraFonts.push_back(font);
      for (const RefPtr<fonts::Font>& extra : shaped.extraFonts)  // synthesized small caps
        if (extra != result->font &&
            std::find(result->extraFonts.begin(), result->extraFonts.end(), extra) == result->extraFonts.end())
          result->extraFonts.push_back(extra);
      if (fontRuns.empty() || fontRuns.back().font != font)
        fontRuns.push_back({static_cast<uint32_t>(result->glyphs.size()), font});
      result->glyphs.insert(result->glyphs.end(), shaped.glyphs.begin(), shaped.glyphs.end());
      result->width += shaped.width;
    }
  }
  if (!result->font) result->font = RefPtr<fonts::Font>(const_cast<fonts::Font*>(&fonts.primaryFont()));
  applySpacing(*result, d, s, start, end);
  std::shared_ptr<const GlyphFontRuns> runsOut;
  if (fontRuns.size() > 1) runsOut = std::make_shared<const GlyphFontRuns>(std::move(fontRuns));
  return {std::move(result), std::move(runsOut)};
}

bool sameFont(const ComputedStyle& a, const ComputedStyle& b) {
  return &a == &b || (&a.fontList() == &b.fontList() && usedLetterSpacing(a) == usedLetterSpacing(b) &&
                      usedWordSpacing(a) == usedWordSpacing(b) && a.textAutospace() == b.textAutospace() &&
                      a.textSpacingTrim() == b.textSpacingTrim() && a.writingMode() == b.writingMode() &&
                      a.textOrientation() == b.textOrientation());
}

// CSS Text 3 §7.3: shaping is not broken across inline box boundaries unless the box has margin, border or padding
// on that side or a different vertical-align (Blink's ShouldBreakShapingBeforeBox / AfterBox).
bool boxBreaksShaping(const InlineItem& tag, bool open) {
  const auto& o = static_cast<const LayoutBoxModelObject&>(*tag.object);
  const ComputedStyle& s = *tag.style;
  const WritingDirectionMode wd = s.writingDirection();
  const BoxStrut border = o.borderWidths().toLogical(wd);
  const BoxStrut padding = o.paddingFor(LayoutUnit(100)).toLogical(wd);
  const BoxStrut margin = o.marginsFor(LayoutUnit(100)).toLogical(wd);
  const LayoutUnit sum = open ? border.inlineStart + padding.inlineStart + margin.inlineStart
                              : border.inlineEnd + padding.inlineEnd + margin.inlineEnd;
  if (sum != LayoutUnit() || margin.inlineStart < LayoutUnit() || margin.inlineEnd < LayoutUnit()) return true;
  return (s.alignmentBaseline() != style::EAlignmentBaseline::Auto &&
          s.alignmentBaseline() != style::EAlignmentBaseline::Baseline) ||
         !(s.baselineShift() == style::StyleValueRef::px(0));
}

// The glyphs of one item out of a result shaped for several: one ShapeResult per item (layout.md §10).
void assignSlice(InlineItem& item, const ShapedText& shaped) {
  auto slice = std::make_shared<fonts::ShapeResult>();
  slice->direction = shaped.result->direction;
  slice->textStart = item.startOffset;
  slice->textEnd = item.endOffset;
  const auto [from, to] = glyphRangeFor(*shaped.result, item.startOffset, item.endOffset);
  slice->glyphs.assign(shaped.result->glyphs.begin() + from, shaped.result->glyphs.begin() + to);
  for (const fonts::ShapedGlyph& g : slice->glyphs) slice->width += g.advance;
  // Only the runs of this range: measuring it would walk every glyph before it, for every item of the shaped run.
  ShapeResultView range;
  range.result = shaped.result;
  range.fontRuns = shaped.fontRuns;
  range.startGlyph = from;
  range.endGlyph = to;
  std::vector<GlyphFontRun> runs;
  range.forEachFontRun([&](const fonts::Font* font, uint32_t a, uint32_t) {
    runs.push_back({a - from, RefPtr<fonts::Font>(const_cast<fonts::Font*>(font))});
  });
  slice->font = runs.empty() ? shaped.result->font : runs.front().font;
  for (size_t i = 1; i < runs.size(); ++i)
    if (runs[i].font != slice->font &&
        std::find(slice->extraFonts.begin(), slice->extraFonts.end(), runs[i].font) == slice->extraFonts.end())
      slice->extraFonts.push_back(runs[i].font);
  if (!shaped.fontRuns) slice->extraFonts = shaped.result->extraFonts;  // synthesized small caps
  item.shapeResult = std::move(slice);
  if (runs.size() > 1) item.fontRuns = std::make_shared<const GlyphFontRuns>(std::move(runs));
  item.positions = TextPositions::create(*item.shapeResult, item.startOffset, item.endOffset);
}

void assignSymbolMarker(InlineItem& item) {
  // Blink's ShapeResult::CreateForSpaces: a run of one space glyph per code unit, the first with all of the width.
  const ComputedStyle& s = *item.style;
  auto result = std::make_shared<fonts::ShapeResult>();
  result->direction = item.direction();
  result->textStart = item.startOffset;
  result->textEnd = item.endOffset;
  if (!s.fontList().fonts().empty()) {
    const fonts::Font& font = s.fontList().primaryFont();
    result->font = RefPtr<fonts::Font>(const_cast<fonts::Font*>(&font));
    const fonts::GlyphId space = font.data().glyphForCodePoint(' ');
    const float width = symbolMarkerAdvance(s);
    for (uint32_t i = item.startOffset; i < item.endOffset; ++i) {
      fonts::ShapedGlyph g{};
      g.glyph = space;
      g.advance = i == item.startOffset ? width : 0;
      g.cluster = i;
      g.safeToBreakBefore = true;
      result->glyphs.push_back(g);
    }
    if (item.direction() == gfx::TextDirection::Rtl) std::reverse(result->glyphs.begin(), result->glyphs.end());
    result->width = width;
  }
  item.shapeResult = result;
  item.positions = TextPositions::create(*result, item.startOffset, item.endOffset);
}

}  // namespace

float usedLetterSpacing(const ComputedStyle& s) { return clampSpacing(resolveAgainstFontSize(s.letterSpacing(), s)); }
float usedWordSpacing(const ComputedStyle& s) { return clampSpacing(resolveAgainstFontSize(s.wordSpacing(), s)); }

void computeScriptSegments(InlineItemsData& d, fonts::FontList& blockFonts) {
  const StringView text = d.textContent.view();
  d.scriptSegments.clear();
  if (std::all_of(text.begin(), text.end(), [](char16_t c) { return c < 0x100; })) return;
  const std::vector<uint8_t> levels(text.size(), 0);
  for (const fonts::Run& run : fonts::itemize(text, levels, blockFonts, {})) {
    if (!d.scriptSegments.empty() && d.scriptSegments.back().script == run.script)
      d.scriptSegments.back().end = static_cast<uint32_t>(run.end);
    else
      d.scriptSegments.push_back({static_cast<uint32_t>(run.end), run.script});
  }
}

ShapedText shapeTextRange(const InlineItemsData& d, const ComputedStyle& s, gfx::TextDirection dir, uint32_t start,
                          uint32_t end, bool startsLine) {
  const StringView text = d.textContent.view();
  end = std::min<uint32_t>(end, static_cast<uint32_t>(text.size()));
  start = std::min(start, end);
  // Five code points of context each side reach HarfBuzz (shaper.cpp): ten code units cover surrogate pairs.
  const uint32_t contextStart = start > 10 ? start - 10 : 0;
  const uint32_t contextEnd = std::min<uint32_t>(end + 10, static_cast<uint32_t>(text.size()));
  CacheKey key;
  key.fonts = RefPtr<fonts::FontList>(&s.fontList());
  key.text.assign(text.substr(contextStart, contextEnd - contextStart));
  key.rangeStart = start - contextStart;
  key.rangeLength = end - start;
  uint32_t segmentHash = 0;
  for (uint32_t at = start; at < end;) {
    uint32_t segmentEnd = 0;
    const unicode::Script script = scriptAt(d, at, segmentEnd);
    const uint32_t to = std::min(segmentEnd, end);
    segmentHash = segmentHash * 31 + (to - start) * 131 + static_cast<uint32_t>(script);
    at = to;
  }
  key.segmentHash = segmentHash;
  key.letterSpacing = usedLetterSpacing(s);
  key.wordSpacing = usedWordSpacing(s);
  key.flags =
      static_cast<uint16_t>((dir == gfx::TextDirection::Rtl ? 1 : 0) |
                            (s.textAutospace() == style::ETextAutospace::Normal ? 2 : 0) |
                                    (s.textSpacingTrim() == style::ETextSpacingTrim::SpaceAll ? 4 : 0) |
                                        (startsLine ? 512 : 0) |
                                    (static_cast<uint8_t>(s.writingMode()) << 3) |
                                        (static_cast<uint8_t>(s.textOrientation()) << 6));
  ShapeCache& cache = ShapeCache::instance();
  if (const CacheEntry* hit = cache.find(key)) return rebased(hit->value, hit->textStart, start);
  ShapedText shaped = shapeUncached(d, s, dir, start, end, startsLine);
  cache.insert(std::move(key), shaped, start);
  return shaped;
}

std::pair<uint32_t, uint32_t> glyphRangeFor(const fonts::ShapeResult& r, uint32_t start, uint32_t end) {
  const auto begin = r.glyphs.begin(), last = r.glyphs.end();
  if (r.direction == gfx::TextDirection::Rtl) {
    // Clusters fall left to right: the range starts after the clusters at or past `end`.
    const auto from =
        std::lower_bound(begin, last, end, [](const fonts::ShapedGlyph& g, uint32_t v) { return g.cluster >= v; });
    const auto to =
        std::lower_bound(from, last, start, [](const fonts::ShapedGlyph& g, uint32_t v) { return g.cluster >= v; });
    return {static_cast<uint32_t>(from - begin), static_cast<uint32_t>(to - begin)};
  }
  const auto from =
      std::lower_bound(begin, last, start, [](const fonts::ShapedGlyph& g, uint32_t v) { return g.cluster < v; });
  const auto to =
      std::lower_bound(from, last, end, [](const fonts::ShapedGlyph& g, uint32_t v) { return g.cluster < v; });
  return {static_cast<uint32_t>(from - begin), static_cast<uint32_t>(to - begin)};
}

ShapeResultView viewOf(const ShapedText& shaped, uint32_t startGlyph, uint32_t endGlyph) {
  ShapeResultView view;
  view.result = shaped.result;
  view.fontRuns = shaped.fontRuns;
  view.startGlyph = startGlyph;
  view.endGlyph = endGlyph;
  if (startGlyph == 0 && endGlyph == shaped.result->glyphs.size()) {
    view.width = shaped.result->width;
    return view;
  }
  float x = 0, w = 0;
  for (uint32_t i = 0; i < startGlyph; ++i) x += shaped.result->glyphs[i].advance;
  for (uint32_t i = startGlyph; i < endGlyph; ++i) w += shaped.result->glyphs[i].advance;
  view.startOffsetX = x;
  view.width = w;
  return view;
}

void shapeItems(InlineItemsData& d) {
  const uint32_t count = static_cast<uint32_t>(d.items.size());
  const StringView text = d.textContent.view();
  for (uint32_t index = 0; index < count;) {
    InlineItem& first = d.items[index];
    if (first.type != InlineItem::Type::Text || !first.length() || !first.style) {
      ++index;
      continue;
    }
    if (first.isSymbolMarker) {
      assignSymbolMarker(first);
      ++index;
      continue;
    }
    // Scan forward to what stops shaping (Blink's InlineNode::ShapeText).
    uint32_t endIndex = index + 1, endOffset = first.endOffset, textItems = 1;
    const gfx::TextDirection direction = first.direction();
    for (; endIndex < count; ++endIndex) {
      const InlineItem& item = d.items[endIndex];
      if (item.type == InlineItem::Type::Text) {
        if (!item.length()) continue;
        if (item.isSymbolMarker || !sameFont(*first.style, *item.style) || item.direction() != direction) break;
        if (text[item.startOffset] == 0x200C) break;  // a ZWNJ starts an item so that it stops kerning
        endOffset = item.endOffset;
        ++textItems;
      } else if (item.type == InlineItem::Type::OpenTag || item.type == InlineItem::Type::CloseTag) {
        if (boxBreaksShaping(item, item.type == InlineItem::Type::OpenTag)) break;
      } else {
        break;  // control characters, atomic inlines, floats, bidi controls...
      }
    }
    const ShapedText shaped = shapeTextRange(d, *first.style, direction, first.startOffset, endOffset);
    if (textItems == 1) {
      first.shapeResult = shaped.result;
      first.fontRuns = shaped.fontRuns;
      first.positions = TextPositions::create(*shaped.result, first.startOffset, first.endOffset);
      ++index;
      continue;
    }
    for (; index < endIndex; ++index) {
      InlineItem& item = d.items[index];
      if (item.type == InlineItem::Type::Text && item.length()) assignSlice(item, shaped);
    }
  }
  // The script of an item: of the run it starts with (the shape result knows the rest).
  for (InlineItem& item : d.items) {
    if (item.type != InlineItem::Type::Text || !item.length()) continue;
    uint32_t segmentEnd = 0;
    item.script = scriptAt(d, item.startOffset, segmentEnd);
  }
}

ShapedText shapeTabs(const ComputedStyle& s, const ComputedStyle& lineStyle, gfx::TextDirection dir, uint32_t start,
                     uint32_t length, float position) {
  auto result = std::make_shared<fonts::ShapeResult>();
  result->direction = dir;
  result->textStart = start;
  result->textEnd = start + length;
  if (s.fontList().fonts().empty()) return {result, nullptr};
  const fonts::Font& font = s.fontList().primaryFont();
  result->font = RefPtr<fonts::Font>(const_cast<fonts::Font*>(&font));
  // As measured, the spaces tab-size counts are those of the block's font, also for a tab inside an inline of another
  // size.
  const float space = lineStyle.fontList().fonts().empty() ? font.metrics().spaceAdvance
      : lineStyle.fontList().primaryFont().metrics().spaceAdvance;
  const float letter = usedLetterSpacing(s);
  const style::TabSize& tab = s.tabSize();
  // CSS Text 3 §4.2: a tab stop every tab-size; a number counts spaces with their letter-spacing and word-spacing.
  const float base = clampSpacing(tab.isLength ? tab.value : tab.value * (space + letter + usedWordSpacing(s)));
  const fonts::GlyphId glyph = font.data().glyphForCodePoint(' ');
  float at = position;
  for (uint32_t i = 0; i < length; ++i) {
    float advance;
    if (base <= 0) {
      advance = letter;
    } else {
      advance = base - std::fmod(at, base);
      if (advance < 0) advance += base;
      // Blink: the minimum width of a tab is half a space, so that it can be seen; else on to the next stop.
      if (advance < space / 2) advance += base;
    }
    fonts::ShapedGlyph g{};
    g.glyph = glyph;
    g.advance = advance;
    g.cluster = start + i;
    g.safeToBreakBefore = true;
    result->glyphs.push_back(g);
    at += advance;
  }
  if (dir == gfx::TextDirection::Rtl) std::reverse(result->glyphs.begin(), result->glyphs.end());
  result->width = at - position;
  return {std::move(result), nullptr};
}

ShapedText shapeGeneratedText(const ComputedStyle& s, gfx::TextDirection dir, StringView text) {
  InlineItemsData d;
  d.textContent = String(text);
  computeScriptSegments(d, s.fontList());
  return shapeTextRange(d, s, dir, 0, static_cast<uint32_t>(text.size()));
}

namespace {
bool isDisclosureMarker(const ComputedStyle& s) {
  const style::ListStyleType& type = s.listStyleType();
  return type.kind == style::ListStyleType::Kind::CounterStyle &&
      (type.name == "disclosure-open" || type.name == "disclosure-closed");
}
float floorToLayoutUnit(float v) { return std::floor(v * 64) / 64; }
}  // namespace

float symbolMarkerWidth(const ComputedStyle& s) {
  if (s.fontList().fonts().empty()) return 0;
  const float size = s.computedFontSize();
  if (!size) return 0.3f;
  if (isDisclosureMarker(s)) return floorToLayoutUnit(size * 0.66f);
  const int ascent = static_cast<int>(std::lround(s.fontList().primaryFont().metrics().ascent));
  return static_cast<float>((ascent * 2 / 3 + 1) / 2 + 2);
}

float symbolMarkerAdvance(const ComputedStyle& s) {
  const float width = symbolMarkerWidth(s), size = s.computedFontSize();
  if (s.fontList().fonts().empty() || !size) return width;
  return isDisclosureMarker(s) ? width + floorToLayoutUnit(size * 0.4f) : width - 1 + size;
}

void clearInlineShapeCache() { ShapeCache::instance().clear(); }

// --- ShapeResultView, TextPositions -------------------------------------------------------------------------------

const fonts::Font* ShapeResultView::fontForGlyph(uint32_t glyphIndex) const {
  if (!result) return nullptr;
  if (!fontRuns || fontRuns->empty()) return result->font.get();
  auto it = std::upper_bound(fontRuns->begin(), fontRuns->end(), glyphIndex,
                             [](uint32_t v, const GlyphFontRun& r) { return v < r.startGlyph; });
  return it == fontRuns->begin() ? result->font.get() : (it - 1)->font.get();
}

std::vector<RefPtr<fonts::Font>> ShapeResultView::usedFonts() const {
  std::vector<RefPtr<fonts::Font>> out;
  if (!result) return out;
  if (!fontRuns || fontRuns->empty()) return result->usedFonts();
  forEachFontRun([&](const fonts::Font* font, uint32_t, uint32_t) {
    RefPtr<fonts::Font> f(const_cast<fonts::Font*>(font));
    if (std::find(out.begin(), out.end(), f) == out.end()) out.push_back(std::move(f));
  });
  return out;
}

std::shared_ptr<const TextPositions> TextPositions::create(const fonts::ShapeResult& r, uint32_t start, uint32_t end) {
  auto out = std::make_shared<TextPositions>();
  TextPositions& p = *out;
  p.start_ = start;
  p.end_ = end;
  const uint32_t length = end - start;
  p.positions_.assign(length + 1, 0);
  p.flags_.assign(length + 1, 0);
  const size_t count = r.glyphs.size();
  // Glyphs of a right-to-left run are in visual order (clusters falling); a vertical run whose direction says RTL (a bidi-override
  // in vertical-rl) comes from the shaper in logical order, so the order is read from the clusters, not from the direction.
  const bool rtl = r.direction == gfx::TextDirection::Rtl && (count < 2 || r.glyphs.front().cluster >= r.glyphs.back().cluster);
  float x = 0;
  uint32_t at = 0;  // next offset (relative) without a position
  // Clusters in logical order.
  for (size_t done = 0; done < count;) {
    const size_t i = rtl ? count - 1 - done : done;
    const uint32_t cluster = r.glyphs[i].cluster;
    size_t n = 0;
    float advance = 0;
    uint32_t bits = 0;
    while (done + n < count) {
      const fonts::ShapedGlyph& g = r.glyphs[rtl ? count - 1 - (done + n) : done + n];
      if (g.cluster != cluster) break;
      advance += g.advance;
      bits |= g.graphemeStarts;
      ++n;
    }
    const uint32_t next = done + n < count ? r.glyphs[rtl ? count - 1 - (done + n) : done + n].cluster : end;
    const uint32_t relative = cluster > start ? std::min(cluster, end) - start : 0;
    while (at < relative) p.positions_[at++] = x;  // code units no glyph claims
    const uint32_t clusterEnd = std::min(std::max(next, cluster + 1), end);
    const uint32_t relativeEnd = clusterEnd > start ? clusterEnd - start : 0;
    const uint32_t units = relativeEnd > relative ? relativeEnd - relative : 0;
    if (units <= 1 || !bits) {
      // One grapheme: offsets inside it snap to its start.
      for (; at < relativeEnd; ++at) p.positions_[at] = x;
    } else {
      // shaper.h: a ligature's advance is split evenly over the grapheme clusters it covers.
      uint32_t graphemes = 1;
      for (uint32_t k = 1; k < units && k < 32; ++k) graphemes += (bits >> k) & 1u;
      uint32_t seen = 0;
      for (uint32_t k = 0; k < units && at <= length; ++k, ++at) {  // `at` is bounded: arrays hold length + 1 entries
        if (k && k < 32 && ((bits >> k) & 1u)) {
          ++seen;
          p.flags_[at] |= kCaret;
        }
        p.positions_[at] = x + advance * static_cast<float>(seen) / static_cast<float>(graphemes);
      }
    }
    if (relative <= length) {
      p.flags_[relative] |= kCaret;
      const fonts::ShapedGlyph& logicalFirst = r.glyphs[i];
      if (logicalFirst.safeToBreakBefore) p.flags_[relative] |= kSafe;
    }
    if (advance < 0) p.monotonic_ = false;
    x += advance;
    done += n;
  }
  while (at <= length) p.positions_[at++] = x;
  p.flags_[0] |= kSafe | kCaret;
  p.flags_[length] |= kSafe | kCaret;
  return out;
}

uint32_t TextPositions::previousSafe(uint32_t offset) const {
  size_t i = index(offset);
  while (i && !(flags_[i] & kSafe)) --i;
  return start_ + static_cast<uint32_t>(i);
}

uint32_t TextPositions::nextSafe(uint32_t offset) const {
  size_t i = index(offset);
  while (i + 1 < flags_.size() && !(flags_[i] & kSafe)) ++i;
  return start_ + static_cast<uint32_t>(i);
}

uint32_t TextPositions::offsetForDistance(uint32_t from, float distance) const {
  const size_t first = index(from);
  const float limit = positions_[first] + distance;
  size_t i;
  if (monotonic_) {
    i = static_cast<size_t>(std::upper_bound(positions_.begin() + static_cast<long>(first), positions_.end(), limit) -
                            positions_.begin());
    i = i > first ? i - 1 : first;
  } else {
    i = first;
    for (size_t k = first; k < positions_.size(); ++k)
      if (positions_[k] <= limit) i = k;
  }
  while (i > first && !(flags_[i] & kCaret)) --i;
  return start_ + static_cast<uint32_t>(i);
}

}  // namespace web::layout
