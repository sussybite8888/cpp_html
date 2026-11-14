// Fonts, baselines, bidi and shaping of SVG text (SVG 2 §11.8.3 step 3: "the CSS layout" of the characters, which
// for SVG text is one line per anchored chunk without wrapping).
#include <algorithm>
#include <cmath>
#include <map>

#include "css/values/css_value.h"
#include "fonts/shaper.h"
#include "layout/inline/items/text_shaping.h"
#include "svg/elements/svg_element.h"
#include "svg/layout/text/svg_text_internal.h"
#include "unicode/bidi.h"
#include "unicode/segmentation.h"

namespace web::svg {
namespace {

// Blink limits font sizes (FontDescription's maximum); the screen-size font never exceeds it.
constexpr double kMaxFontSize = 10000;

// LayoutUnit::FromFloatRound of a screen-size length, back in user units: Chrome's baseline offsets snap to 1/64 px.
double snap(double userLength, double scale) { return std::round(userLength * scale * 64) / 64 / scale; }

// SVG 2 §11.10.2 / CSS Inline 3 §4 baseline table of a font: how far `baseline` lies above the alphabetic baseline
// (Blink's FontMetrics as Chrome 156 reports them in tests/probes/svg-text/queries.chrome.json: middle half the
// x-height, central the middle of ascent and descent, hanging 0.8 ascent, ideographic the descent line).
enum class Baseline : uint8_t { Alphabetic, Middle, Central, Mathematical, Hanging, Ideographic, TextTop, TextBottom };

double baselineAbove(Baseline b, const SVGTextElementInfo& m) {
  switch (b) {
    case Baseline::Alphabetic: return 0;
    case Baseline::Middle: return m.xHeight / 2;
    case Baseline::Central: return (m.ascent - m.descent) / 2;
    case Baseline::Mathematical: return m.ascent / 2;
    case Baseline::Hanging: return m.ascent * 0.8;
    case Baseline::Ideographic:
    case Baseline::TextBottom: return -m.descent;
    case Baseline::TextTop: return m.ascent;
  }
  return 0;
}

Baseline dominantOf(const style::ComputedStyle& s, bool vertical) {
  using D = style::EDominantBaseline;
  switch (s.dominantBaseline()) {
    case D::Auto: return vertical ? Baseline::Central : Baseline::Alphabetic;
    case D::Alphabetic: return Baseline::Alphabetic;
    case D::Middle: return Baseline::Middle;
    case D::Central: return Baseline::Central;
    case D::Mathematical: return Baseline::Mathematical;
    case D::Ideographic: return Baseline::Ideographic;
    case D::Hanging: return Baseline::Hanging;
    case D::TextBeforeEdge: return Baseline::TextTop;
    case D::TextAfterEdge: return Baseline::TextBottom;
  }
  return Baseline::Alphabetic;
}

std::optional<Baseline> alignmentOf(const style::ComputedStyle& s) {
  using A = style::EAlignmentBaseline;
  switch (s.alignmentBaseline()) {
    case A::Auto:
    case A::Baseline: return std::nullopt;
    case A::Alphabetic: return Baseline::Alphabetic;
    case A::Ideographic: return Baseline::Ideographic;
    case A::Middle:
    case A::WebkitBaselineMiddle: return Baseline::Middle;
    case A::Central: return Baseline::Central;
    case A::Mathematical: return Baseline::Mathematical;
    case A::Hanging: return Baseline::Hanging;
    case A::TextTop:
    case A::BeforeEdge:
    case A::TextBeforeEdge: return Baseline::TextTop;
    case A::TextBottom:
    case A::AfterEdge:
    case A::TextAfterEdge: return Baseline::TextBottom;
  }
  return std::nullopt;
}

// baseline-shift (SVG 2 §11.10.2.4, CSS Inline 3 §4.3): how far the element's baseline moves up from its parent's.
// Chrome 156 shifts sub and super by half the element's own font height (Blink's SVG text baseline rule, probe
// "nested"); a length is up by that many user units, a percentage refers to the font size.
double baselineShiftOf(const SVGTextElementInfo& info) {
  const css::CSSValue* v = info.style->baselineShift().get();
  if (!v) return 0;
  const double height = info.ascent + info.descent;
  if (v->kind() == css::CSSValue::Kind::Keyword) {
    switch (v->to<css::CSSKeywordValue>().keyword()) {
      case css::Keyword::Sub: return -height / 2;
      case css::Keyword::Super: return height / 2;
      default: return 0;
    }
  }
  if (v->is<css::CSSNumericValue>()) {
    const auto& n = v->to<css::CSSNumericValue>();
    if (css::categoryOf(n.unit()) == css::UnitCategory::Percent) return info.fontSize * n.value() / 100;
    if (n.unit() == css::Unit::Em) return info.fontSize * n.value();
    // Fixed lengths are stored unzoomed (style's applyValueBaselineShift).
    return css::isAbsolute(n.unit()) ? css::toCanonical(n.value(), n.unit()) : n.value();
  }
  return 0;
}

// The screen-size font list and metrics of every element, and its baseline offsets.
void prepareElements(SVGTextBuilder& b) {
  SVGTextLayout& L = b.layout;
  for (SVGTextElementInfo& info : L.elements) {
    const style::ComputedStyle& s = *info.style;
    info.fontSize = userFontSize(s);
    double size = info.fontSize * L.scale;
    if (!(size >= 0) || !std::isfinite(size)) size = 0;
    size = std::min(kMaxFontSize, std::round(size * 64) / 64);
    info.fontScale = info.fontSize > 0 && size > 0 ? size / info.fontSize : 1;
    if (std::fabs(size - s.computedFontSize()) < 1e-6) {
      info.fonts = RefPtr<fonts::FontList>(&s.fontList());
    } else {
      fonts::FontDescription d = s.fontDescription();
      const double ratio = s.computedFontSize() > 0 ? size / s.computedFontSize() : 1;
      d.computedSize = static_cast<float>(size);
      d.specifiedSize = static_cast<float>(d.specifiedSize * ratio);
      info.fonts = fonts::FontCache::instance().fontList(d, s.fontData().webFontProvider);
    }
    const fonts::ScaledMetrics& m = info.fonts->primaryFont().metrics();
    const double k = info.fontScale;
    info.ascent = m.ascent / k;
    info.descent = m.descent / k;
    info.xHeight = m.xHeight / k;
    info.lineSpacing = m.lineSpacing / k;
    info.underlinePosition = m.underlinePosition / k;
    info.underlineThickness = m.underlineThickness / k;
  }
  for (uint32_t i = 0; i < L.elements.size(); ++i) {
    SVGTextElementInfo& info = L.elements[i];
    const double k = info.fontScale;
    info.dominant = snap(baselineAbove(dominantOf(*info.style, L.vertical), info), k);
    info.central = snap(baselineAbove(Baseline::Central, info), k);
    double shift = info.parent != kNoIndex ? L.elements[info.parent].shift : 0;
    shift += snap(baselineShiftOf(info), k);
    if (std::optional<Baseline> a = alignmentOf(*info.style)) shift -= snap(baselineAbove(*a, info), k);
    info.shift = std::isfinite(shift) ? shift : 0;
  }
}

// UAX #9 with the embeddings and overrides of unicode-bidi (CSS Writing Modes 3 §2.4.2: the controls an element's
// unicode-bidi and direction stand for) around each element's characters; the <text> element's direction is the
// paragraph direction.
void resolveBidi(SVGTextBuilder& b) {
  SVGTextLayout& L = b.layout;
  const size_t n = L.chars.size();
  std::u16string paragraph;
  std::vector<int64_t> unitOf;   // paragraph index -> text unit, -1 for a control
  paragraph.reserve(b.text.size() + 16);
  unitOf.reserve(b.text.size() + 16);
  auto open = [&](const style::ComputedStyle& s) -> std::u16string {
    const bool rtl = s.direction() == gfx::TextDirection::Rtl;
    using U = style::EUnicodeBidi;
    switch (s.unicodeBidi()) {
      case U::Embed: return std::u16string(1, rtl ? u'‫' : u'‪');
      case U::BidiOverride: return std::u16string(1, rtl ? u'‮' : u'‭');
      case U::Isolate: return std::u16string(1, rtl ? u'⁧' : u'⁦');
      case U::IsolateOverride: return std::u16string{rtl ? u'⁧' : u'⁦', rtl ? u'‮' : u'‭'};
      case U::Plaintext: return std::u16string(1, u'⁨');
      default: return {};
    }
  };
  auto close = [&](const style::ComputedStyle& s) -> std::u16string {
    using U = style::EUnicodeBidi;
    switch (s.unicodeBidi()) {
      case U::Embed:
      case U::BidiOverride: return u"‬";
      case U::Isolate:
      case U::Plaintext: return u"⁩";
      case U::IsolateOverride: return u"‬⁩";
      default: return {};
    }
  };
  auto push = [&](const std::u16string& s) {
    for (char16_t c : s) {
      paragraph.push_back(c);
      unitOf.push_back(-1);
    }
  };
  // Elements open where their first character is and close after their last (pre-order keeps them nested).
  std::vector<uint32_t> stack;
  size_t next = 1;   // element 0 (the text) is the paragraph itself
  const style::ComputedStyle& textStyle = *L.elements[0].style;
  const bool textOverride = textStyle.unicodeBidi() == style::EUnicodeBidi::BidiOverride ||
                            textStyle.unicodeBidi() == style::EUnicodeBidi::IsolateOverride;
  if (textOverride) push(std::u16string(1, textStyle.direction() == gfx::TextDirection::Rtl ? u'‮' : u'‭'));
  for (uint32_t c = 0; c <= n; ++c) {
    while (!stack.empty() && L.elements[stack.back()].end <= c) {
      push(close(*L.elements[stack.back()].style));
      stack.pop_back();
    }
    if (c == n) break;
    while (next < L.elements.size() && L.elements[next].first <= c) {
      const SVGTextElementInfo& e = L.elements[next];
      if (e.first < e.end) {
        push(open(*e.style));
        stack.push_back(static_cast<uint32_t>(next));
      }
      ++next;
    }
    const uint32_t start = b.charStart[c], end = c + 1 < n ? b.charStart[c + 1] : static_cast<uint32_t>(b.text.size());
    for (uint32_t u = start; u < end; ++u) {
      paragraph.push_back(b.text[u]);
      unitOf.push_back(u);
    }
  }
  const unicode::Direction base = textStyle.direction() == gfx::TextDirection::Rtl ? unicode::Direction::Rtl : unicode::Direction::Ltr;
  const bool plaintext = textStyle.unicodeBidi() == style::EUnicodeBidi::Plaintext;
  unicode::BidiParagraph bidi = unicode::resolveLevels(StringView(paragraph), plaintext ? nullptr : &base);
  b.levels.assign(b.text.size(), bidi.baseDirection == unicode::Direction::Rtl ? 1 : 0);
  for (size_t p = 0; p < unitOf.size() && p < bidi.levels.size(); ++p)
    if (unitOf[p] >= 0) b.levels[static_cast<size_t>(unitOf[p])] = bidi.levels[p];
  for (size_t c = 0; c < n; ++c) L.chars[c].rtl = b.levels[b.charStart[c]] & 1;
}

// CSS Text 3 §8: word-separator characters take word-spacing.
bool isWordSeparator(uint32_t c) {
  return c == 0x20 || c == 0xA0 || c == 0x1361 || c == 0x10100 || c == 0x10101 || c == 0x1039F || c == 0x1091F;
}

class Shaper {
 public:
  explicit Shaper(SVGTextBuilder& b) : b_(b), L_(b.layout) {}

  uint32_t fontIndex(const RefPtr<fonts::Font>& font) {
    auto it = fontIndex_.find(font.get());
    if (it != fontIndex_.end()) return it->second;
    const uint32_t index = static_cast<uint32_t>(L_.fonts.size());
    L_.fonts.push_back(font);
    fontIndex_.emplace(font.get(), index);
    return index;
  }

  // Shapes characters [first, end) (one font description, one bidi level, no positioning inside) and records each
  // character's advance and glyphs.
  void segment(uint32_t first, uint32_t end) {
    const SVGTextElementInfo& owner = L_.elements[L_.chars[first].owner];
    const style::ComputedStyle& s = *owner.style;
    const uint32_t us = b_.charStart[first];
    const uint32_t ue = end < L_.chars.size() ? b_.charStart[end] : static_cast<uint32_t>(b_.text.size());
    const StringView text = StringView(b_.text).substr(us, ue - us);
    start_ = us;
    const uint8_t level = b_.levels[us];
    const std::vector<uint8_t> levels(text.size(), level);
    fonts::ItemizeOptions io;
    io.vertical = L_.vertical;
    io.textOrientation = static_cast<gfx::TextOrientation>(s.textOrientation());
    io.emoji = s.fontDescription().variantEmoji;
    io.locale = s.fontDescription().locale;
    const double k = owner.fontScale;
    const double letter = layout::usedLetterSpacing(s) / std::max(0.01f, s.effectiveZoom());
    const double word = layout::usedWordSpacing(s) / std::max(0.01f, s.effectiveZoom());
    // Character index of each unit of the segment.
    std::vector<uint32_t> charOfUnit(text.size(), kNoIndex);
    for (uint32_t c = first; c < end; ++c) charOfUnit[b_.charStart[c] - us] = c;
    for (const fonts::Run& run : fonts::itemize(text, levels, *owner.fonts, io)) {
      if (!run.font || run.start >= run.end) continue;
      fonts::ShapeOptions options = fonts::shapeOptionsFor(s.fontDescription(), run.script, run.direction, run.orientation);
      options.letterSpacing = letter != 0;
      const fonts::ShapeResult shaped = fonts::shape(*run.font, text, run.start, run.end, options);
      const bool upright = run.orientation == fonts::GlyphOrientation::VerticalUpright;
      // Glyphs in visual order grouped by cluster; each cluster's characters split its advance evenly over their
      // grapheme clusters (Blink's ligature caret rule, which Chrome's SVG character positions follow: probe "lig").
      std::vector<uint32_t> starts;
      starts.reserve(shaped.glyphs.size());
      for (const fonts::ShapedGlyph& o : shaped.glyphs) starts.push_back(o.cluster);
      std::sort(starts.begin(), starts.end());
      starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
      size_t g = 0;
      while (g < shaped.glyphs.size()) {
        const uint32_t cluster = shaped.glyphs[g].cluster;
        size_t h = g;
        double width = 0;
        while (h < shaped.glyphs.size() && shaped.glyphs[h].cluster == cluster) width += shaped.glyphs[h++].advance;
        // The cluster's units: up to the next cluster start of the run.
        auto next = std::upper_bound(starts.begin(), starts.end(), cluster);
        const uint32_t clusterEnd = next == starts.end() ? static_cast<uint32_t>(run.end) : *next;
        place(text, charOfUnit, cluster, clusterEnd, shaped, g, h, width, k, upright, letter, word, run.font);
        g = h;
      }
      // Characters the shaper produced no glyph for (default ignorables removed entirely) keep zero advances.
    }
  }

 private:
  void place(StringView text, const std::vector<uint32_t>& charOfUnit, uint32_t cluster, uint32_t clusterEnd,
             const fonts::ShapeResult& shaped, size_t g, size_t h, double width, double k, bool upright, double letter, double word,
             const RefPtr<fonts::Font>& font) {
    std::vector<uint32_t> parts;   // characters starting a grapheme cluster, in logical order
    std::vector<uint32_t> all;
    for (uint32_t u = cluster; u < clusterEnd && u < text.size(); ++u) {
      const uint32_t c = charOfUnit[u];
      if (c == kNoIndex) continue;
      all.push_back(c);
      // A character inside a grapheme cluster (SVG 2 "middle": a combining mark, an emoji modifier) has no position
      // of its own, even when the shaper gave it a cluster (a mark the base's font lacks).
      if (start_ + u > 0 && !unicode::isGraphemeBoundary(StringView(b_.text), start_ + u)) L_.chars[c].middle = true;
      else parts.push_back(c);
    }
    if (all.empty()) return;
    if (parts.empty()) parts.push_back(all[0]);
    const bool rtl = shaped.direction == gfx::TextDirection::Rtl;
    const double share = width / k / static_cast<double>(parts.size());
    // Horizontal fragments grow with their fallback fonts' metrics; vertical ones keep the primary font's width
    // (probes "emoji" and "vert").
    const fonts::ScaledMetrics& fm = font->metrics();
    for (uint32_t c : all) {
      L_.chars[c].upright = upright;
      if (L_.vertical) continue;
      L_.chars[c].boxAscent = std::max(L_.chars[c].boxAscent, fm.ascent / k);
      L_.chars[c].boxDescent = std::max(L_.chars[c].boxDescent, fm.descent / k);
    }
    double ownSpacing = 0;
    for (size_t p = 0; p < parts.size(); ++p) {
      SVGTextCharacter& ch = L_.chars[parts[p]];
      double spacing = letter + (isWordSeparator(ch.code) ? word : 0);
      ch.advance = std::max(0.0, share + spacing);
      if (p == 0) ownSpacing = spacing;
    }
    // Glyph positions relative to the first part's left edge: the cluster's parts sit left to right in logical order,
    // right to left in an RTL run; letter-spacing follows each part in its direction (on the left for RTL).
    double ownerLeft = 0;
    if (rtl) {
      for (size_t p = 1; p < parts.size(); ++p) ownerLeft += L_.chars[parts[p]].advance;
    }
    SVGTextCharacter& owner = L_.chars[parts[0]];
    owner.firstGlyph = static_cast<uint32_t>(L_.glyphs.size());
    const uint32_t fontId = fontIndex(font);
    double pen = rtl ? ownSpacing : 0;   // in user units from the owner's left edge
    for (size_t i = g; i < h; ++i) {
      const fonts::ShapedGlyph& sg = shaped.glyphs[i];
      SVGTextGlyph out;
      out.font = fontId;
      out.id = sg.glyph;
      out.upright = upright;
      if (upright) {
        // shaper.h: the vertical origin sits `verticalOrigin` right of and below the horizontal origin; the glyph hangs
        // from the central baseline at the pen (paint-text's glyph_run.cpp places them the same way).
        out.x = static_cast<float>(pen - ownerLeft + (sg.offset.y + sg.verticalOrigin.y) / k);
        out.y = static_cast<float>((-sg.offset.x + sg.verticalOrigin.x) / k);
      } else {
        out.x = static_cast<float>(pen - ownerLeft + sg.offset.x / k);
        out.y = static_cast<float>(sg.offset.y / k);
      }
      L_.glyphs.push_back(out);
      pen += sg.advance / k;
    }
    owner.glyphCount = static_cast<uint32_t>(L_.glyphs.size()) - owner.firstGlyph;
  }

  SVGTextBuilder& b_;
  SVGTextLayout& L_;
  std::map<const fonts::Font*, uint32_t> fontIndex_;
  uint32_t start_ = 0;   // the segment's first unit in the whole text
};

bool sameFont(const SVGTextElementInfo& a, const SVGTextElementInfo& b) {
  return &a == &b || (a.fontScale == b.fontScale && a.style->fontDescription() == b.style->fontDescription() &&
                      layout::usedLetterSpacing(*a.style) == layout::usedLetterSpacing(*b.style) &&
                      a.style->textOrientation() == b.style->textOrientation());
}

}  // namespace

void shapeSVGText(SVGTextBuilder& b) {
  SVGTextLayout& L = b.layout;
  prepareElements(b);
  const size_t n = L.chars.size();
  if (!n) return;
  resolveBidi(b);
  // Anchored chunk starts (SVG 2 §11.8.3: an absolute position on the inline axis; the start of the text and of every
  // textPath).
  std::vector<bool> chunkStart(n, false);
  for (size_t i = 0; i < n; ++i) {
    const SVGTextCharAttributes& a = b.attrs[i];
    const bool pathStart = L.chars[i].textPath != kNoIndex && (i == 0 || L.chars[i - 1].textPath != L.chars[i].textPath);
    chunkStart[i] = i == 0 || pathStart || (L.vertical ? a.y.has_value() : a.x.has_value());
  }
  // Shaping segments: one font, one bidi level, broken before every positioned character and chunk start (Blink
  // segments SVG text items at characters with x, y, dx, dy or rotate), never inside a grapheme cluster.
  Shaper shaper(b);
  size_t start = 0;
  for (size_t i = 1; i <= n; ++i) {
    bool cut = i == n;
    if (!cut) {
      const bool graphemeContinues = !unicode::isGraphemeBoundary(StringView(b.text), b.charStart[i]);
      cut = !graphemeContinues && (chunkStart[i] || b.attrs[i].positioned() || b.levels[b.charStart[i]] != b.levels[b.charStart[start]] ||
                                   L.chars[i].textPath != L.chars[start].textPath ||
                                   !sameFont(L.elements[L.chars[i].owner], L.elements[L.chars[start].owner]));
    }
    if (!cut) continue;
    shaper.segment(static_cast<uint32_t>(start), static_cast<uint32_t>(i));
    start = i;
  }
  // Inline items (Blink's NG items of SVG text): broken at element and text node boundaries, bidi levels, chunk
  // starts and positioned characters; every character in a textPath or in an element whose textLength spaces its
  // characters is an item of its own (Chrome 156 reports one text fragment per character there).
  std::vector<bool> ownItem(n, false);
  for (const SVGTextLengthRequest& r : b.textLengths)
    if (!r.glyphs)
      for (uint32_t i = L.elements[r.element].first; i < L.elements[r.element].end; ++i) ownItem[i] = true;
  uint32_t item = 0;
  for (size_t i = 0; i < n; ++i) {
    SVGTextCharacter& c = L.chars[i];
    if (c.textPath != kNoIndex) ownItem[i] = true;
    const bool starts = i == 0 || ownItem[i] || ownItem[i - 1] || chunkStart[i] || (!c.middle && b.attrs[i].positioned()) ||
                        c.owner != L.chars[i - 1].owner || c.node != L.chars[i - 1].node ||
                        b.levels[b.charStart[i]] != b.levels[b.charStart[i - 1]];
    if (starts && i) ++item;
    c.item = item;
  }
  // CSS positions: each anchored chunk is a line of its own (UAX #9 L1-L2 reordering within it), continuing where the
  // previous chunk ended; a character's position is its start edge (the right edge in RTL runs). Like Chrome's inline
  // layout the positions are LayoutUnits at the screen size: an item starts where the previous one's (ceiled) width
  // ends, a character inside it at the floor of its offset, and its cell reaches the ceiling of its end.
  b.css.assign(n, 0);
  std::vector<uint32_t> charOfUnit(b.text.size(), kNoIndex);
  for (size_t c = 0; c < n; ++c) charOfUnit[b.charStart[c]] = static_cast<uint32_t>(c);
  const uint8_t paragraphLevel = L.elements[0].style->direction() == gfx::TextDirection::Rtl ? 1 : 0;
  auto floorGrid = [](double v, double k) { return std::floor(v * k * 64 + 1e-6) / 64 / k; };
  auto ceilGrid = [](double v, double k) { return std::ceil(v * k * 64 - 1e-6) / 64 / k; };
  double pen = 0;
  for (size_t cs = 0; cs < n;) {
    size_t ce = cs + 1;
    while (ce < n && !chunkStart[ce]) ++ce;
    const size_t us = b.charStart[cs], ue = ce < n ? b.charStart[ce] : b.text.size();
    unicode::resetTrailingWhitespaceLevels(StringView(b.text), b.levels, us, ue, paragraphLevel);
    for (size_t c = cs; c < ce; ++c) L.chars[c].rtl = b.levels[b.charStart[c]] & 1;
    uint32_t current = kNoIndex;
    double itemLeft = pen, offset = 0, k = 1;
    for (const unicode::VisualRun& run : unicode::reorderLine(b.levels, us, ue)) {
      const bool reversed = run.level & 1;
      for (size_t j = 0; j < run.end - run.start; ++j) {
        const size_t u = reversed ? run.end - 1 - j : run.start + j;
        const uint32_t c = charOfUnit[u];
        if (c == kNoIndex) continue;
        SVGTextCharacter& ch = L.chars[c];
        if (ch.item != current) {
          if (current != kNoIndex) pen = itemLeft + ceilGrid(offset, k);
          current = ch.item;
          itemLeft = pen;
          offset = 0;
          k = L.elements[ch.owner].fontScale;
        }
        const double left = itemLeft + floorGrid(offset, k);
        const double right = ch.advance > 0 ? itemLeft + ceilGrid(offset + ch.advance, k) : left;
        // The glyphs stay at their unsnapped place.
        const double shift = itemLeft + offset - left;
        for (uint32_t g = 0; g < ch.glyphCount; ++g) L.glyphs[ch.firstGlyph + g].x += static_cast<float>(shift);
        offset += ch.advance;
        ch.advance = right - left;
        ch.cssLeft = left;
        b.css[c] = ch.rtl ? right : left;
      }
    }
    if (current != kNoIndex) pen = itemLeft + ceilGrid(offset, k);
    cs = ce;
  }
}

}  // namespace web::svg
