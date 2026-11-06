#include "paint/text/glyph_run.h"

#include <algorithm>
#include <cmath>
#include <deque>

#include "base/utf.h"
#include "fonts/shaping/ot_shape.h"
#include "fonts/shaping/script_data.h"
#include "layout/inline/inline_item.h"
#include "style/computed_style.h"
#include "unicode/properties.h"

namespace web::paint::text {

namespace {

using fonts::Font;

// CSS Fonts 4 §6.3 synthesized small caps. fonts::shape() draws the case-changed runs with a second font, the same face
// at lround(0.7 * size), but fonts::ShapedGlyph does not record that and layout's font runs only list the fallback fonts.
// So the shaper's rule (shaper.cpp decideCaps, Blink OpenTypeCapsSupport + SmallCapsIterator) is applied again per cluster.
class SmallCapsFonts {
 public:
  SmallCapsFonts(const layout::PhysicalTextFragment& f, const fonts::ShapeResult& result) : result_(result) {
    const fonts::FontDescription& desc = f.style().fontDescription();
    caps_ = desc.variantCaps;
    if (!f.itemsData() || !desc.synthesisSmallCaps || caps_ == Caps::Normal || caps_ == Caps::TitlingCaps) return;
    text_ = f.itemsData()->textContent.view();
    active_ = true;
  }

  // The font a glyph of `cluster` was shaped with, given the fallback font of its run.
  const Font* fontFor(const Font* base, uint32_t cluster) {
    if (!active_ || cluster >= text_.size()) return base;
    size_t at = cluster;
    const uint32_t cp = decodeUtf16(text_, at);
    const unicode::Script script = unicode::script(cp);
    if (script != unicode::Script::Common && script != unicode::Script::Inherited) script_ = script;
    // A combining mark takes the case of its base.
    if (!unicode::combiningClass(cp) || lowercase_ < 0) lowercase_ = changesWhenUppercased(cp) ? 1 : 0;
    const Entry& e = entryFor(*base);
    return (lowercase_ ? e.lower : e.upper) && e.small ? e.small.get() : base;
  }

 private:
  using Caps = fonts::FontVariantCaps;
  struct Entry {
    const Font* base;
    unicode::Script script;
    bool lower, upper;
    RefPtr<Font> small;
  };

  static bool changesWhenUppercased(uint32_t cp) {
    if (unicode::toUpperSimple(cp) != cp) return true;
    if (cp < 0xDF) return false;
    std::u16string s;
    appendUtf16(s, cp);
    return unicode::toUpper(String(StringView(s))) != String(StringView(s));
  }

  const Entry& entryFor(const Font& base) {
    for (const Entry& e : entries_)
      if (e.base == &base && e.script == script_) return e;
    const fonts::FontData& data = base.data();
    auto has = [&](const char (&t)[5]) { return fonts::ot::fontSupportsCapsFeature(data, script_, fonts::makeTag(t[0], t[1], t[2], t[3])); };
    Entry e{&base, script_, false, false, nullptr};
    switch (caps_) {
      case Caps::SmallCaps: e.lower = !has("smcp"); break;
      case Caps::AllSmallCaps: e.lower = e.upper = !(has("smcp") && has("c2sc")); break;
      case Caps::PetiteCaps: e.lower = !has("pcap") && !has("smcp"); break;
      case Caps::AllPetiteCaps: e.lower = e.upper = !(has("pcap") && has("c2pc")) && !(has("smcp") && has("c2sc")); break;
      case Caps::Unicase: e.upper = !has("unic") && !has("smcp"); break;
      default: break;
    }
    if (e.lower || e.upper) {
      const float size = static_cast<float>(std::lround(base.size() * 0.7f));
      // The shaper's own font when the result still lists it (an automatic optical size makes it another instance of the
      // face); lines that were cut or shaped again keep only the fallback fonts, so the cache gives the same font back.
      for (const RefPtr<Font>& extra : result_.extraFonts)
        if (extra->size() == size && extra->data().styleInfo().postScriptName == data.styleInfo().postScriptName) e.small = extra;
      if (!e.small) e.small = fonts::FontCache::instance().font(base.dataRef(), size, base.synthesis(), base.metricsOverride());
    }
    entries_.push_back(std::move(e));
    return entries_.back();
  }

  const fonts::ShapeResult& result_;
  Caps caps_ = Caps::Normal;
  StringView text_;
  bool active_ = false;
  int lowercase_ = -1;
  unicode::Script script_ = unicode::Script::Common;
  std::deque<Entry> entries_;
};

// CSS Text 4 §6.3 hyphenate-character: auto is U+2010 when the font has it, else U+002D (Blink's HyphenString).
String hyphenString(const style::ComputedStyle& s, const Font& font) {
  const AtomicString& custom = s.hyphenateCharacter();
  if (!custom.isEmpty()) return custom.string();
  return font.data().hasGlyphFor(0x2010) ? String::fromCodePoint(0x2010) : String::fromCodePoint(0x2D);
}

}  // namespace

bool uprightInVerticalLine(const style::ComputedStyle& s, uint32_t cp) {
  if (s.isHorizontalWritingMode()) return false;
  const gfx::WritingMode mode = s.writingMode();
  const auto orientation = static_cast<gfx::TextOrientation>(s.textOrientation());
  if (mode == gfx::WritingMode::SidewaysRl || mode == gfx::WritingMode::SidewaysLr || orientation == gfx::TextOrientation::Sideways) return false;
  return orientation == gfx::TextOrientation::Upright || fonts::isUprightInMixedVertical(cp);
}

GlyphRun buildGlyphRun(const layout::PhysicalTextFragment& f, float x, float baseline) {
  GlyphRun run;
  run.x = x;
  run.baseline = baseline;
  const layout::ShapeResultView& view = f.shape();
  float pen = x;
  if (!view.isEmpty() && view.result->font) {
    const fonts::ShapeResult& result = *view.result;
    run.result = &result;
    run.startOffsetX = view.startOffsetX;
    run.fonts.push_back(result.font);
    auto indexOf = [&](const Font* font) -> uint32_t {
      for (size_t i = 0; i < run.fonts.size(); ++i)
        if (run.fonts[i].get() == font) return static_cast<uint32_t>(i);
      run.fonts.push_back(RefPtr<Font>(const_cast<Font*>(font)));
      return static_cast<uint32_t>(run.fonts.size() - 1);
    };
    SmallCapsFonts smallCaps(f, result);
    const bool vertical = !f.style().isHorizontalWritingMode() && f.itemsData();
    const StringView text = vertical ? f.itemsData()->textContent.view() : StringView();
    bool upright = false, haveBase = false;   // a grapheme extender follows its base
    auto isUpright = [&](uint32_t cluster) {
      if (!vertical || cluster >= text.size()) return false;
      size_t at = cluster;
      const uint32_t cp = decodeUtf16(text, at);
      if (haveBase && unicode::graphemeBreak(cp) == unicode::GraphemeBreak::Extend && !unicode::isEmojiModifier(cp)) return upright;
      haveBase = true;
      return upright = uprightInVerticalLine(f.style(), cp);
    };
    // A vertical line's upright glyphs hang from the line's central baseline, midway across the box.
    const float center = baseline + (f.metrics().descent.toFloat() - f.metrics().ascent.toFloat()) / 2;
    run.glyphs.reserve(view.endGlyph > view.startGlyph ? view.endGlyph - view.startGlyph : 0);
    view.forEachFontRun([&](const Font* base, uint32_t first, uint32_t last) {
      last = std::min<uint32_t>(last, static_cast<uint32_t>(result.glyphs.size()));
      for (uint32_t i = first; i < last; ++i) {
        const fonts::ShapedGlyph& g = result.glyphs[i];
        PositionedGlyph out;
        out.fontIndex = indexOf(smallCaps.fontFor(base ? base : result.font.get(), g.cluster));
        out.id = g.glyph;
        out.pen = gfx::Point(pen, baseline);
        out.upright = isUpright(g.cluster);
        // shaper.h: the glyph's vertical origin is `verticalOrigin` right of and below (y down) its horizontal origin, and
        // sits on the line's center at the pen. Across the line, line space's y runs against the page's x.
        out.pos = out.upright ? gfx::Point(pen + g.offset.y + g.verticalOrigin.y, center - g.offset.x + g.verticalOrigin.x)
                              : gfx::Point(pen + g.offset.x, baseline + g.offset.y);
        out.advance = g.advance;
        out.cluster = g.cluster;
        run.glyphs.push_back(out);
        pen += g.advance;
      }
    });
  }
  if (f.isHyphenated()) {
    const style::ComputedStyle& s = f.style();
    fonts::FontList& list = s.fontList();
    RefPtr<Font> font = run.fonts.empty() ? RefPtr<Font>(const_cast<Font&>(list.primaryFont())) : run.fonts.front();
    String hyphen = hyphenString(s, *font);
    if (!hyphen.isEmpty()) {
      fonts::ShapeOptions options =
          fonts::shapeOptionsFor(s.fontDescription(), unicode::Script::Common, s.direction(), fonts::GlyphOrientation::Horizontal);
      fonts::ShapeResult shaped = fonts::shape(*font, hyphen.view(), 0, hyphen.length(), options);
      uint32_t fontIndex = 0;
      if (run.fonts.empty()) run.fonts.push_back(font);
      uint32_t lastCluster = run.glyphs.empty() ? f.endOffset() : run.glyphs.back().cluster;
      for (const fonts::ShapedGlyph& g : shaped.glyphs) {
        PositionedGlyph out;
        out.fontIndex = fontIndex;
        out.id = g.glyph;
        out.pen = gfx::Point(pen, baseline);
        out.pos = gfx::Point(pen + g.offset.x, baseline + g.offset.y);
        out.advance = g.advance;
        out.cluster = std::max(lastCluster, f.endOffset());
        out.isHyphen = true;
        run.glyphs.push_back(out);
        pen += g.advance;
      }
    }
  }
  run.width = pen - x;
  return run;
}

float caretXForOffset(const GlyphRun& run, uint32_t offset) {
  if (!run.result) return 0;
  return run.result->positionForOffset(offset) - run.startOffsetX;
}

}  // namespace web::paint::text
