// Owner: shaping-ot. fonts::shape(): AAT / OpenType dispatch (HarfBuzz's planner, see shaper.h), synthesized
// small caps (Blink OpenTypeCapsSupport + SmallCapsIterator), and the ShapeResult accessors (Blink
// ShapeResult::CaretPositionForOffset / OffsetForPosition with ligature advances split per grapheme).
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

#include "base/utf.h"
#include "fonts/shaper.h"
#include "fonts/shaping/aat/aat_shaper.h"
#include "fonts/shaping/ot_shape.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

namespace web::fonts {

namespace {

constexpr uint32_t tagOf(const char (&t)[5]) { return makeTag(t[0], t[1], t[2], t[3]); }

// One glyph cluster of a result in visual order: glyphs [first, last), its logical code-unit range and x span.
struct ClusterSpan {
  size_t first, last;
  uint32_t start, end;
  float x0, x1;
  uint32_t graphemeStarts;
};

std::vector<ClusterSpan> clusterSpans(const ShapeResult& r) {
  std::vector<ClusterSpan> spans;
  float x = 0;
  for (size_t i = 0; i < r.glyphs.size();) {
    size_t j = i;
    float adv = 0;
    uint32_t bits = 0;
    while (j < r.glyphs.size() && r.glyphs[j].cluster == r.glyphs[i].cluster) {
      adv += r.glyphs[j].advance;
      bits |= r.glyphs[j].graphemeStarts;
      ++j;
    }
    spans.push_back({i, j, r.glyphs[i].cluster, 0, x, x + adv, bits});
    x += adv;
    i = j;
  }
  // A cluster ends where the logically next one starts (the following span for LTR, the preceding for RTL).
  bool rtl = r.direction == gfx::TextDirection::Rtl;
  for (size_t k = 0; k < spans.size(); ++k) {
    uint32_t end = static_cast<uint32_t>(std::max(r.textEnd, static_cast<size_t>(spans[k].start) + 1));
    if (rtl ? k > 0 : k + 1 < spans.size()) end = spans[rtl ? k - 1 : k + 1].start;
    spans[k].end = std::max(end, spans[k].start + 1);
  }
  return spans;
}

// Grapheme starts inside a span: the span start, then cluster + k for each set bit.
unsigned graphemeCount(const ClusterSpan& s) {
  uint32_t len = s.end - s.start;
  uint32_t bits = len < 32 ? s.graphemeStarts & ((1u << len) - 1) : s.graphemeStarts;
  return 1 + static_cast<unsigned>(__builtin_popcount(bits & ~1u));
}
// Graphemes of the span that start before or at `offset` (offset mid-grapheme snaps to that grapheme's start).
unsigned graphemesBefore(const ClusterSpan& s, size_t offset) {
  uint32_t k = static_cast<uint32_t>(std::min<size_t>(offset - s.start, 31));
  uint32_t bits = s.graphemeStarts & ((k >= 31 ? 0xFFFFFFFFu : (2u << k) - 1)) & ~1u;
  return static_cast<unsigned>(__builtin_popcount(bits));
}
size_t graphemeStartAt(const ClusterSpan& s, unsigned index) {
  if (index == 0) return s.start;
  unsigned seen = 0;
  for (uint32_t k = 1; k < 32 && s.start + k < s.end; ++k)
    if ((s.graphemeStarts >> k) & 1u)
      if (++seen == index) return s.start + k;
  return s.end;
}

// Marks grapheme boundaries inside multi-code-unit clusters (for the ligature caret split).
void setGraphemeStarts(ShapeResult& r, StringView text) {
  std::vector<ClusterSpan> spans = clusterSpans(r);
  for (const ClusterSpan& s : spans) {
    if (s.end - s.start < 2 || s.end > text.size()) continue;
    uint32_t bits = 0;
    for (size_t b : unicode::graphemeBoundaries(text.substr(s.start, s.end - s.start)))
      if (b > 0 && b < 32 && b < s.end - s.start) bits |= 1u << b;
    for (size_t g = s.first; g < s.last; ++g) r.glyphs[g].graphemeStarts = bits;
  }
}

// --- Synthesized small caps (Blink OpenTypeCapsSupport) -------------------------------------------------------

enum class CapsSupport { Full, Fallback, None };
enum class CapsSynthesis { None, LowerToSmallCaps, UpperToSmallCaps, BothToSmallCaps };

struct CapsDecision {
  CapsSupport support = CapsSupport::Full;
  CapsSynthesis synthesis = CapsSynthesis::None;
};

CapsDecision decideCaps(const Font& font, const ShapeOptions& o) {
  CapsDecision d;
  auto has = [&](const char (&t)[5]) { return ot::fontSupportsCapsFeature(font.data(), o.script, tagOf(t)); };
  switch (o.caps) {
    case FontVariantCaps::Normal: break;
    case FontVariantCaps::SmallCaps:
      if (!has("smcp")) d = {CapsSupport::None, CapsSynthesis::LowerToSmallCaps};
      break;
    case FontVariantCaps::AllSmallCaps:
      if (!(has("smcp") && has("c2sc"))) d = {CapsSupport::None, CapsSynthesis::BothToSmallCaps};
      break;
    case FontVariantCaps::PetiteCaps:
      if (!has("pcap")) d = {has("smcp") ? CapsSupport::Fallback : CapsSupport::None, CapsSynthesis::LowerToSmallCaps};
      break;
    case FontVariantCaps::AllPetiteCaps:
      if (!(has("pcap") && has("c2pc")))
        d = {has("smcp") && has("c2sc") ? CapsSupport::Fallback : CapsSupport::None, CapsSynthesis::BothToSmallCaps};
      break;
    case FontVariantCaps::Unicase:
      if (!has("unic")) d = {has("smcp") ? CapsSupport::Fallback : CapsSupport::None, CapsSynthesis::UpperToSmallCaps};
      break;
    case FontVariantCaps::TitlingCaps:
      if (!has("titl")) d.support = CapsSupport::None;  // titling caps are never synthesized
      break;
  }
  return d;
}

// The variant caps features (not the author's) become the ones Blink's FontFeatureToUse picks for a case run:
// with the smcp fallback, petite caps use smcp (all-petite-caps smcp + c2sc), unicase smcp on the lowercased
// uppercase runs; without support, none.
ShapeOptions capsFeatures(const ShapeOptions& o, CapsDecision d, bool sameCaseRun) {
  ShapeOptions out = o;
  out.features.clear();
  if (d.support == CapsSupport::Fallback) {
    if (o.caps == FontVariantCaps::AllPetiteCaps) {
      out.features.push_back({tagOf("smcp"), 1});
      out.features.push_back({tagOf("c2sc"), 1});
    } else if (o.caps == FontVariantCaps::PetiteCaps || (o.caps == FontVariantCaps::Unicase && sameCaseRun)) {
      out.features.push_back({tagOf("smcp"), 1});
    }
  }
  size_t author = std::min<size_t>(o.authorFeatureCount, o.features.size());
  size_t variants = o.features.size() - author;
  for (size_t i = 0; i < o.features.size(); ++i) {
    uint32_t t = o.features[i].tag;
    bool capsTag = t == tagOf("smcp") || t == tagOf("c2sc") || t == tagOf("pcap") || t == tagOf("c2pc") ||
                   t == tagOf("unic") || t == tagOf("titl");
    if (i < variants && capsTag) continue;
    out.features.push_back(o.features[i]);
  }
  return out;
}

// Blink takes glyph advances from Skia, which asks CoreText on macOS; for every font but Apple Color Emoji they
// equal hmtx. CoreText draws that font larger at small sizes and reports whole-pixel advances. Measured in Chrome
// (tests/probes/shaping-ot/widths.chrome.json and a size sweep): one em advances 1.25 x size up to 16 px,
// (size + 24) / 2 up to 24 px, and the size beyond, rounded to an integer.
void applyCoreTextAdvances(const Font& font, ShapeResult& r) {
  const String& ps = font.data().styleInfo().postScriptName;
  if (ps != String("AppleColorEmoji") && ps != String(".AppleColorEmojiUI")) return;
  float size = font.size();
  if (size <= 0) return;
  float em = size <= 16 ? size * 1.25f : size < 24 ? (size + 24) / 2 : size;
  r.width = 0;
  for (ShapedGlyph& g : r.glyphs) {
    if (g.advance != 0) g.advance = std::floor(g.advance * em / size + 0.5f);
    r.width += g.advance;
  }
}

bool changesWhenUppercased(uint32_t cp) {
  if (unicode::toUpperSimple(cp) != cp) return true;
  if (cp < 0xDF) return false;
  std::u16string s;
  appendUtf16(s, cp);
  return unicode::toUpper(String(StringView(s))) != String(StringView(s));
}

void shapeRun(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& o, ShapeResult& r);

// Shapes text[start, end) mapped by `caseMap` (uppercase / lowercase per character, Blink's
// CaseMappingHarfBuzzBufferFiller) with `font`, clusters pointing back into `text`.
void shapeMapped(const Font& font, StringView text, size_t start, size_t end, int caseMap, const ShapeOptions& o,
                 const String& language, ShapeResult& r) {
  if (!caseMap) return shapeRun(font, text, start, end, o, r);
  std::u16string mapped;
  std::vector<uint32_t> origin;
  for (size_t i = start; i < end;) {
    size_t at = i;
    uint32_t cp = decodeUtf16(text, i);
    std::u16string one;
    appendUtf16(one, cp);
    String m = caseMap > 0 ? unicode::toUpper(String(StringView(one)), language.view())
                           : unicode::toLower(String(StringView(one)), language.view());
    for (char16_t c : m.view()) {
      mapped.push_back(c);
      origin.push_back(static_cast<uint32_t>(at));
    }
  }
  shapeRun(font, mapped, 0, mapped.size(), o, r);
  for (ShapedGlyph& g : r.glyphs) g.cluster = g.cluster < origin.size() ? origin[g.cluster] : static_cast<uint32_t>(end);
}

void shapeSmallCaps(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& o, CapsDecision d,
                    ShapeResult& result) {
  bool allowed = o.smallCaps;  // font-synthesis-small-caps: auto
  // Blink SimpleFontData::SmallCapsFontData: the same face at lroundf(size * 0.7). The platform font is made
  // anew at that size, so an automatic optical size (opsz = the font size) follows it.
  float smallSize = static_cast<float>(std::lround(font.size() * 0.7f));
  RefPtr<FontData> data = font.dataRef();
  std::vector<std::pair<uint32_t, float>> coords = data->coordinates();
  for (auto& [tag, value] : coords) {
    if (tag != tagOf("opsz")) continue;
    for (const VariationAxis& axis : data->variationAxes())
      if (axis.tag == tag && std::fabs(value - std::clamp(font.size(), axis.minValue, axis.maxValue)) < 0.01f) {
        value = std::clamp(smallSize, axis.minValue, axis.maxValue);
        static std::mutex mutex;
        static std::map<std::pair<uint64_t, float>, RefPtr<FontData>> instances;  // FontData is immutable
        std::lock_guard<std::mutex> lock(mutex);
        RefPtr<FontData>& cached = instances[{data->uniqueId(), value}];
        if (!cached) cached = data->instance(coords);
        if (cached) data = cached;
        if (instances.size() > 32) instances.clear();
        break;
      }
    break;
  }
  RefPtr<Font> small = FontCache::instance().font(data, smallSize, font.synthesis(), font.metricsOverride());
  bool rtl = o.direction == gfx::TextDirection::Rtl;
  size_t i = start;
  while (i < end) {
    // SmallCapsIterator: runs of characters that change when uppercased vs. those that do not; combining marks
    // (non-zero combining class) take the case of their base.
    size_t runStart = i;
    int behavior = -1;
    while (i < end) {
      size_t at = i;
      uint32_t cp = decodeUtf16(text, i);
      int b = behavior;
      if (!unicode::combiningClass(cp)) b = changesWhenUppercased(cp) ? 1 : 0;
      if (behavior >= 0 && b != behavior) {
        i = at;
        break;
      }
      behavior = b < 0 ? 0 : b;
    }
    bool upperNeeded = behavior == 1;
    bool synthetic = allowed && d.support == CapsSupport::None &&
                     (upperNeeded ? (d.synthesis == CapsSynthesis::LowerToSmallCaps || d.synthesis == CapsSynthesis::BothToSmallCaps)
                                  : (d.synthesis == CapsSynthesis::UpperToSmallCaps || d.synthesis == CapsSynthesis::BothToSmallCaps));
    int caseMap = 0;
    if (allowed && !upperNeeded && d.support == CapsSupport::Fallback &&
        (d.synthesis == CapsSynthesis::BothToSmallCaps || d.synthesis == CapsSynthesis::UpperToSmallCaps))
      caseMap = -1;
    if (allowed && upperNeeded && d.support != CapsSupport::Fallback &&
        (d.synthesis == CapsSynthesis::LowerToSmallCaps || d.synthesis == CapsSynthesis::BothToSmallCaps))
      caseMap = 1;
    const Font& f = synthetic && small ? *small : font;
    ShapeOptions opts = capsFeatures(o, d, !upperNeeded);
    ShapeResult piece;
    shapeMapped(f, text, runStart, i, caseMap, opts, o.language, piece);
    applyCoreTextAdvances(f, piece);
    if (&f != &font && small) {
      if (std::find(result.extraFonts.begin(), result.extraFonts.end(), small) == result.extraFonts.end())
        result.extraFonts.push_back(small);
    }
    result.glyphs.insert(rtl ? result.glyphs.begin() : result.glyphs.end(), piece.glyphs.begin(), piece.glyphs.end());
    result.width += piece.width;
  }
}

// Builds the HarfBuzz input for text[start, end) (five code points of context each side) and shapes it with
// the AAT path when HarfBuzz's planner takes the font, else with the OpenType pipeline.
void shapeRun(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& o, ShapeResult& r) {
  // The AAT entry point applies options' features itself: hand it Blink's final feature list.
  ShapeOptions aatOptions = o;
  aatOptions.features = ot::userFeaturesFor(o);
  aatOptions.kerning = true;
  aatOptions.ligatures = true;
  aatOptions.letterSpacing = false;
  aatOptions.authorFeatureCount = 0;
  if (shapeWithAAT(font, text, start, end, aatOptions, r)) {
    // The AAT buffer always produces unsafe-to-concat; Blink's HarfBuzz buffers do not request it, so the flag
    // only accompanies unsafe-to-break there (every glyph of a cluster carries the cluster's flags).
    bool rtl = o.direction == gfx::TextDirection::Rtl;
    for (size_t i = 0; i < r.glyphs.size();) {
      size_t j = i;
      while (j < r.glyphs.size() && r.glyphs[j].cluster == r.glyphs[i].cluster) ++j;
      bool unsafe = !r.glyphs[rtl ? j - 1 : i].safeToBreakBefore;  // the logically first glyph carries the flag
      for (size_t k = i; k < j; ++k) r.glyphs[k].unsafeToConcat = unsafe;
      i = j;
    }
    return;
  }
  ot::ShapeInput in;
  for (size_t i = start; i < end;) {
    in.clusters.push_back(static_cast<uint32_t>(i));
    in.codepoints.push_back(decodeUtf16(text, i));
  }
  for (size_t i = start; i > 0 && in.preContext.size() < 5;) in.preContext.push_back(decodeUtf16Backward(text, i));
  for (size_t i = end; i < text.size() && in.postContext.size() < 5;) in.postContext.push_back(decodeUtf16(text, i));
  // Explicit proportional or half-width alternates already set the punctuation (Chrome measures `palt` text
  // without the trim).
  bool spacingFeature = std::any_of(o.features.begin(), o.features.end(), [](const Feature& f) {
    return f.value && (f.tag == tagOf("palt") || f.tag == tagOf("vpal") || f.tag == tagOf("halt") ||
                       f.tag == tagOf("vhal") || f.tag == tagOf("chws") || f.tag == tagOf("vchw"));
  });
  if (o.textSpacingTrim && !spacingFeature)
    in.rangeFeatures = ot::hanKerningFeatures(font, text, start, end, o.orientation == GlyphOrientation::VerticalUpright);
  ot::shapeOpenType(font, in, o, r);
}

}  // namespace

ShapeResult shape(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& options) {
  ShapeResult result;
  result.font = RefPtr<Font>(const_cast<Font*>(&font));
  end = std::min(end, text.size());
  start = std::min(start, end);
  result.textStart = start;
  result.textEnd = end;
  result.direction = options.direction;
  if (start >= end) return result;
  // Blink's TextRun space normalization: a tab is shaped as a space (layout positions tab stops itself).
  std::u16string normalized;
  if (text.substr(start, end - start).find(u'\t') != StringView::npos) {
    normalized.assign(text);
    std::replace(normalized.begin(), normalized.end(), u'\t', u' ');
    text = normalized;
  }
  CapsDecision caps = decideCaps(font, options);
  // Blink splits the run by case unless the font supports the feature or titling caps are asked for (never
  // synthesized: the run is shaped whole without the feature).
  if (caps.support != CapsSupport::Full && caps.synthesis != CapsSynthesis::None) {
    shapeSmallCaps(font, text, start, end, options, caps, result);
  } else {
    ShapeResult r;
    shapeRun(font, text, start, end, caps.support == CapsSupport::Full ? options : capsFeatures(options, caps, false), r);
    applyCoreTextAdvances(font, r);
    result.glyphs = std::move(r.glyphs);
    result.width = r.width;
  }
  setGraphemeStarts(result, text);
  return result;
}

// --- ShapeResult accessors ------------------------------------------------------------------------------------

std::vector<RefPtr<Font>> ShapeResult::usedFonts() const {
  std::vector<RefPtr<Font>> out;
  if (font) out.push_back(font);
  for (const RefPtr<Font>& f : extraFonts)
    if (f && std::find(out.begin(), out.end(), f) == out.end()) out.push_back(f);
  return out;
}

float ShapeResult::positionForOffset(size_t offset) const {
  bool rtl = direction == gfx::TextDirection::Rtl;
  float x = 0;
  for (const ClusterSpan& s : clusterSpans(*this)) {
    float adv = s.x1 - s.x0;
    if (!rtl) {
      if (offset <= s.start) return s.x0;
      if (offset < s.end) return s.x0 + adv * static_cast<float>(graphemesBefore(s, offset)) / static_cast<float>(graphemeCount(s));
    } else {
      if (offset >= s.end) return s.x0;
      if (offset > s.start) {
        unsigned total = graphemeCount(s);
        return s.x0 + adv * static_cast<float>(total - graphemesBefore(s, offset)) / static_cast<float>(total);
      }
    }
    x = s.x1;
  }
  return x;
}

size_t ShapeResult::offsetForPosition(float x) const {
  bool rtl = direction == gfx::TextDirection::Rtl;
  std::vector<ClusterSpan> spans = clusterSpans(*this);
  if (spans.empty()) return textStart;
  if (x < spans.front().x0) return rtl ? textEnd : spans.front().start;
  for (const ClusterSpan& s : spans) {
    if (x >= s.x1) continue;
    // The cluster's advance is split evenly over its graphemes; the nearer edge of the grapheme under `x` wins.
    unsigned total = graphemeCount(s);
    float part = (s.x1 - s.x0) / static_cast<float>(total);
    unsigned k = part > 0 ? std::min(total - 1, static_cast<unsigned>((x - s.x0) / part)) : 0;
    bool rightHalf = x - (s.x0 + part * static_cast<float>(k)) >= part / 2;
    unsigned index = rtl ? total - 1 - k : k;  // grapheme index in logical order
    if (rightHalf != rtl) ++index;
    return graphemeStartAt(s, index);
  }
  return rtl ? spans.back().start : textEnd;
}

std::vector<size_t> ShapeResult::safeBreakOffsets() const {
  std::vector<size_t> out;
  for (const ShapedGlyph& g : glyphs)
    if (g.safeToBreakBefore) out.push_back(g.cluster);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

}  // namespace web::fonts
