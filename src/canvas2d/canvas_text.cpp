// Canvas text: `font` parsing, shaping, measureText and fillText/strokeText (HTML §4.12.5.1.12, §4.12.5.1.13).
#include "canvas2d/canvas_text.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>

#include "base/utf.h"
#include "canvas.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/values/calc.h"
#include "css/values/css_value.h"
#include "dom/element.h"
#include "fonts/opentype/color.h"
#include "fonts/shaper.h"
#include "fonts/shaping/ot_shape.h"
#include "style/font_builder.h"
#include "style/length_resolution.h"
#include "style/types/fonts.h"
#include "unicode/bidi.h"
#include "unicode/properties.h"

namespace web::canvas2d {
namespace {

using css::CSSValue;
using css::Keyword;

constexpr size_t kMaxTextLength = size_t{1} << 22;
constexpr float kMaxFontSize = 10000;  // Blink clamps font sizes the same way (FontSizeFunctions::kMaximumAllowedFontSize)

fonts::FontDescription defaultDescription() {
  fonts::FontDescription d;
  d.families = {String("sans-serif")};
  d.specifiedSize = d.computedSize = 10;
  return d;
}

// --- the `font` shorthand ---------------------------------------------------------------------------------------------

const css::CSSFunctionValue* systemFontMarker(const CSSValue& v) {
  if (v.kind() == CSSValue::Kind::Function && v.to<css::CSSFunctionValue>().customName() == String("-internal-system-font"))
    return &v.to<css::CSSFunctionValue>();
  return nullptr;
}

std::optional<style::SystemFont> systemFontOf(const CSSValue& v) {
  const css::CSSFunctionValue* f = systemFontMarker(v);
  if (f && !f->items().empty() && f->items()[0] && f->items()[0]->kind() == CSSValue::Kind::Keyword)
    return style::systemFontFor(f->items()[0]->to<css::CSSKeywordValue>().keyword());
  return std::nullopt;
}

style::FontFamilyList familyListOf(const CSSValue& v) {
  style::FontFamilyList out;
  if (auto system = systemFontOf(v)) {
    out.entries.push_back({String(system->family), style::FontFamilyEntry::Kind::Ident});
    return out;
  }
  auto add = [&out](const CSSValue& item) {
    switch (item.kind()) {
      case CSSValue::Kind::Keyword:
        out.entries.push_back({String::fromUtf8(css::keywordName(item.to<css::CSSKeywordValue>().keyword())),
                               style::FontFamilyEntry::Kind::Generic});
        break;
      case CSSValue::Kind::String:
        out.entries.push_back({item.to<css::CSSStringValue>().value(), style::FontFamilyEntry::Kind::Quoted});
        break;
      case CSSValue::Kind::CustomIdent:
        out.entries.push_back({item.to<css::CSSCustomIdentValue>().value().string(), style::FontFamilyEntry::Kind::Ident});
        break;
      default: break;
    }
  };
  if (v.kind() == CSSValue::Kind::List) {
    for (const auto& item : v.to<css::CSSValueList>().items())
      if (item) add(*item);
  } else {
    add(v);
  }
  return out;
}

float widthPercent(Keyword k) {
  switch (k) {
    case Keyword::UltraCondensed: return 50;
    case Keyword::ExtraCondensed: return 62.5f;
    case Keyword::Condensed: return 75;
    case Keyword::SemiCondensed: return 87.5f;
    case Keyword::SemiExpanded: return 112.5f;
    case Keyword::Expanded: return 125;
    case Keyword::ExtraExpanded: return 150;
    case Keyword::UltraExpanded: return 200;
    default: return 100;
  }
}

// CSS Fonts 4 §2.2 bolder / lighter relative to the parent weight.
int relativeWeight(bool bolder, int parent) {
  if (bolder) return parent < 350 ? 400 : parent < 550 ? 700 : 900;
  return parent < 550 ? 100 : parent < 750 ? 400 : 700;
}

// The primary font's x-height, "0" advance, ideograph advance and cap height (CSS Values 4 §6.1.1).
void fontUnitsOf(const fonts::FontDescription& d, float& ex, float& ch, float& ic, float& cap) {
  RefPtr<fonts::FontList> list = fonts::FontCache::instance().fontList(d, nullptr);
  if (list && !list->fonts().empty()) style::fontUnitsFromMetrics(list->primaryFont().metrics(), d.computedSize, ex, ch, ic, cap);
}

float lineHeightOf(const style::ComputedStyle* style, const fonts::FontDescription& d) {
  if (style) {
    const style::Length& l = style->lineHeight();
    if (l.isPercent()) return d.computedSize * l.value() / 100;
    if (l.isFixed()) return l.value();
  }
  RefPtr<fonts::FontList> list = fonts::FontCache::instance().fontList(d, nullptr);
  const float spacing = list && !list->fonts().empty() ? list->primaryFont().metrics().lineSpacing : 0;
  return spacing > 0 ? spacing : d.computedSize * 1.2f;
}

// Resolves the lengths of a canvas value (CSS Values 4 §6): relative to `em`, the root font and the viewport as the
// style engine does; percentages against `percent`.
class CanvasLengths final : public css::CalcResolver {
 public:
  CanvasLengths(const style::CSSToLengthConversionData& data, double percent) : data_(data), percent_(percent) {}
  double lengthToPx(double value, css::Unit unit) const override { return data_.lengthToPx(value, unit); }
  std::optional<double> percentageBase() const override { return percent_; }

 private:
  const style::CSSToLengthConversionData& data_;
  double percent_;
};

// The bases of the `font` size (Chrome: review2.chrome.json "fontSizes", "offscreenFonts"): the parent font and the
// root element of the canvas's document with its viewport. An OffscreenCanvas has no document: rem is the default font
// size, and viewport units, percentages and lh are 0.
style::CSSToLengthConversionData fontSizeLengths(const CanvasTextHost& host, const style::ComputedStyle* elementStyle,
                                                 const fonts::FontDescription& parent) {
  const dom::Document* document = host.hostDocument();
  const dom::Element* root = document ? document->documentElement() : nullptr;
  std::shared_ptr<const style::ComputedStyle> rootStyle = root ? root->computedStyle() : nullptr;
  fonts::FontDescription rootFont = rootStyle ? rootStyle->fontDescription() : defaultDescription();
  if (!rootStyle && document) rootFont.computedSize = rootFont.specifiedSize = 16;
  style::CSSToLengthConversionData::FontSizes f;
  f.em = f.quirkyEm = parent.computedSize;
  f.rem = rootFont.computedSize;
  f.ex = f.ch = f.em / 2;
  f.ic = f.em;
  f.cap = f.em * 0.7f;
  f.rex = f.rch = f.rem / 2;
  f.ric = f.rem;
  f.rcap = f.rem * 0.7f;
  fontUnitsOf(parent, f.ex, f.ch, f.ic, f.cap);
  fontUnitsOf(rootFont, f.rex, f.rch, f.ric, f.rcap);
  f.lh = document ? lineHeightOf(elementStyle, parent) : 0;
  f.rlh = document ? lineHeightOf(rootStyle.get(), rootFont) : 0;
  gfx::SizeT<double> viewport{0, 0};
  if (document && document->host()) {
    const gfx::IntSize size = document->host()->viewportSize();
    viewport = {static_cast<double>(size.width), static_cast<double>(size.height)};
  }
  return style::CSSToLengthConversionData(f, viewport, nullptr, 1);
}

class OwnedCanvasLengths final : public css::CalcResolver {
 public:
  OwnedCanvasLengths(style::CSSToLengthConversionData data, double percent) : data_(std::move(data)), percent_(percent) {}
  double lengthToPx(double value, css::Unit unit) const override { return data_.lengthToPx(value, unit); }
  std::optional<double> percentageBase() const override { return percent_; }

 private:
  style::CSSToLengthConversionData data_;
  double percent_;
};

String serializeFamily(const style::FontFamilyEntry& e) {
  if (e.kind == style::FontFamilyEntry::Kind::Generic) return e.name;
  if (e.kind == style::FontFamilyEntry::Kind::Ident || style::isPlainIdentifier(e.name)) {
    if (style::isPlainIdentifier(e.name) && !style::isGenericFamilyKeyword(e.name.toLowerASCII())) return e.name;
  }
  StringBuilder b;
  b.append(u'"');
  for (char16_t c : e.name.view()) {
    if (c == u'"' || c == u'\\') b.append(u'\\');
    b.append(c);
  }
  b.append(u'"');
  return b.toString();
}

}  // namespace

std::unique_ptr<css::CalcResolver> canvasLengthResolver(const CanvasTextHost& host, const fonts::FontDescription& font, double percent) {
  return std::make_unique<OwnedCanvasLengths>(fontSizeLengths(host, host.elementStyle(), font), percent);
}

ParsedCanvasFont defaultCanvasFont() {
  ParsedCanvasFont out;
  out.description = defaultDescription();
  out.serialized = "10px sans-serif";
  return out;
}

std::optional<ParsedCanvasFont> parseCanvasFont(const String& text, const CanvasTextHost& host) {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
  css::TokenRange range = tokens->range();
  css::ParserContext context;
  std::vector<css::CSSPropertyValue> longhands;
  if (!css::parseDeclarationValue(css::PropertyId::Font, AtomicString(), range, false, context, longhands)) return std::nullopt;
  // parseDeclarationValue consumed the whole value or failed: `!important`, `;` and a second declaration are rejected.

  // The parent font: the canvas element's when it is connected and styled, else the default 10px sans-serif.
  const style::ComputedStyle* elementStyle = host.elementStyle();
  const fonts::FontDescription parent = elementStyle ? elementStyle->fontDescription() : defaultDescription();
  fonts::FontDescription d = parent;
  // The `font` shorthand resets the other font properties (CSS Fonts 4 §2.7).
  d.variantLigatures = {};
  d.variantNumeric = {};
  d.variantEastAsian = {};
  d.variantAlternates = {};
  d.variantPosition = fonts::FontVariantPosition::Normal;
  d.variantEmoji = fonts::FontVariantEmoji::Normal;
  d.variantCaps = fonts::FontVariantCaps::Normal;
  d.featureSettings.clear();
  d.variations.clear();
  d.kerning = fonts::FontKerning::Auto;
  d.opticalSizing = fonts::FontOpticalSizing::Auto;
  d.fontSizeAdjust.reset();
  d.style = fonts::FontStyle::Normal;
  d.weight = 400;
  d.width = 100;
  const bool offscreen = !host.hostDocument();

  style::FontFamilyList families;
  const CSSValue* sizeValue = nullptr;
  for (const css::CSSPropertyValue& lh : longhands) {
    if (!lh.value) continue;
    if (lh.value->kind() == CSSValue::Kind::CSSWide && !lh.implicit) return std::nullopt;  // `inherit`, `initial`, ... are not fonts
    const CSSValue& v = *lh.value;
    const bool wide = v.kind() == CSSValue::Kind::CSSWide;
    switch (lh.id) {
      case css::PropertyId::FontStyle:
        if (wide) break;
        if (v.isKeyword(Keyword::Italic)) {
          d.style = fonts::FontStyle::Italic;
        } else if (v.isKeyword(Keyword::Oblique)) {
          d.style = fonts::FontStyle::Oblique;
          d.obliqueAngle = 14;
        } else if (v.kind() == CSSValue::Kind::List) {  // oblique <angle>
          d.style = fonts::FontStyle::Oblique;
          for (const auto& item : v.to<css::CSSValueList>().items())
            if (item && item->kind() == CSSValue::Kind::Numeric) d.obliqueAngle = static_cast<float>(item->to<css::CSSNumericValue>().value());
        }
        break;
      case css::PropertyId::FontVariantCaps:
        if (!wide && v.isKeyword(Keyword::SmallCaps)) d.variantCaps = fonts::FontVariantCaps::SmallCaps;
        break;
      case css::PropertyId::FontWeight:
        if (wide) break;
        if (v.isKeyword(Keyword::Bold)) d.weight = 700;
        else if (v.isKeyword(Keyword::Bolder)) d.weight = relativeWeight(true, parent.weight);
        else if (v.isKeyword(Keyword::Lighter)) d.weight = relativeWeight(false, parent.weight);
        else if (v.kind() == CSSValue::Kind::Numeric) d.weight = std::clamp(static_cast<int>(std::lround(v.to<css::CSSNumericValue>().value())), 1, 1000);
        else if (v.kind() == CSSValue::Kind::Calc) {
          if (std::optional<double> w = css::evaluateContextFree(v.to<css::CSSCalcValue>().root()); w && std::isfinite(*w))
            d.weight = std::clamp(static_cast<int>(std::lround(std::clamp(*w, 1.0, 1000.0))), 1, 1000);
        }
        break;
      case css::PropertyId::FontWidth:
        if (!wide && v.kind() == CSSValue::Kind::Keyword) d.width = widthPercent(v.to<css::CSSKeywordValue>().keyword());
        break;
      case css::PropertyId::FontSize: sizeValue = wide ? nullptr : &v; break;
      case css::PropertyId::FontFamily: families = wide ? style::initialFontFamilyList() : familyListOf(v); break;
      default: break;
    }
  }
  if (families.entries.empty()) return std::nullopt;
  d.families = families.names();

  // font-size (CSS Fonts 4 §2.5) against the parent description.
  float size = parent.computedSize;
  if (sizeValue) {
    if (auto system = systemFontOf(*sizeValue)) {
      size = system->size;
      d.weight = system->weight;
    } else if (sizeValue->kind() == CSSValue::Kind::Keyword) {
      const Keyword k = sizeValue->to<css::CSSKeywordValue>().keyword();
      if (k == Keyword::Larger) size = parent.computedSize * 1.2f;
      else if (k == Keyword::Smaller) size = parent.computedSize / 1.2f;
      else size = style::FontBuilder::keywordSize(k, families.isMonospaceOnly(), dom::DocumentMode::NoQuirks);
    } else if (sizeValue->kind() == CSSValue::Kind::Numeric || sizeValue->kind() == CSSValue::Kind::Calc) {
      const style::CSSToLengthConversionData data = fontSizeLengths(host, elementStyle, parent);
      const double percent = offscreen ? 0 : parent.computedSize;
      double px = 0;
      if (sizeValue->kind() == CSSValue::Kind::Calc) {
        px = css::evaluateCalc(sizeValue->to<css::CSSCalcValue>().root(), CanvasLengths(data, percent));
        px = std::isnan(px) ? 0 : std::max(px, 0.0);  // CSS Values 4 §10.12: clamped to the allowed range
      } else {
        const auto& n = sizeValue->to<css::CSSNumericValue>();
        px = n.unit() == css::Unit::Percentage ? percent * n.value() / 100 : data.lengthToPx(n.value(), n.unit());
        if (!(px >= 0)) return std::nullopt;
      }
      size = static_cast<float>(std::min<double>(px, kMaxFontSize));
    } else {
      return std::nullopt;
    }
  }
  d.specifiedSize = d.computedSize = std::clamp(size, 0.0f, kMaxFontSize);

  ParsedCanvasFont out;
  out.description = d;
  // The getter serializes the resolved font (Blink): italic, weight (bold or the number), small-caps, size in px, families.
  StringBuilder b;
  if (d.style == fonts::FontStyle::Italic) b.append(String("italic "));
  if (d.weight == 700) b.append(String("bold "));
  else if (d.weight != 400) b.append(String::number(d.weight) + " ");
  if (d.variantCaps == fonts::FontVariantCaps::SmallCaps) b.append(String("small-caps "));
  b.append(css::CSSNumericValue::create(d.computedSize, css::Unit::Px)->cssText());  // six significant digits (Chrome)
  b.append(String(" "));
  for (size_t i = 0; i < families.entries.size(); ++i) {
    if (i) b.append(String(", "));
    b.append(serializeFamily(families.entries[i]));
  }
  out.serialized = b.toString();
  return out;
}

std::optional<CanvasSpacing> parseCanvasSpacing(const String& text) {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
  css::TokenRange range = tokens->range();
  if (range.size() != 1 || range.peek().type != css::TokenType::Dimension) return std::nullopt;
  const css::Token& token = range.peek();
  std::optional<css::Unit> unit = css::unitFromName(std::string_view(String(token.unit).toUtf8()));
  if (!unit || css::categoryOf(*unit) != css::UnitCategory::Length || !std::isfinite(token.number)) return std::nullopt;
  // The token must be all there is (a comment would hide what Blink's parser rejects only for whitespace).
  if (token.offset != 0 || token.length != text.length()) return std::nullopt;
  CanvasSpacing out;
  out.value = token.number;
  out.unit = *unit;
  out.text = css::CSSNumericValue::create(out.value, out.unit)->cssText();
  return out;
}

float canvasSpacingPx(const CanvasSpacing& spacing, const fonts::FontDescription& font) {
  if (spacing.unit == css::Unit::Px) return static_cast<float>(std::clamp(spacing.value, -1e7, 1e7));
  style::CSSToLengthConversionData::FontSizes f;
  f.em = f.quirkyEm = f.rem = f.ic = f.ric = font.computedSize;
  f.ex = f.ch = f.rex = f.rch = f.em / 2;
  f.cap = f.rcap = f.em * 0.7f;
  fontUnitsOf(font, f.ex, f.ch, f.ic, f.cap);
  f.rex = f.ex;
  f.rch = f.ch;
  f.ric = f.ic;
  f.rcap = f.cap;
  f.lh = f.rlh = 0;
  const double px = style::CSSToLengthConversionData(f, {0, 0}, nullptr, 1).lengthToPx(spacing.value, spacing.unit);
  return std::isfinite(px) ? static_cast<float>(std::clamp(px, -1e7, 1e7)) : 0.0f;
}

// --- layout ----------------------------------------------------------------------------------------------------------

namespace {

float emAscentFraction(const fonts::Font& font) {
  // Blink's NormalizedTypoAscent: the OS/2 typographic metrics scaled so that ascent + descent is the font size (the em
  // box); hhea when the font has no typographic metrics. Verified against tests/probes/canvas2d/baselines.chrome.json.
  const fonts::FontMetrics& m = font.data().metrics();
  float a = static_cast<float>(m.typoAscent), d = static_cast<float>(-m.typoDescent);
  if (!(a > 0) || !(d >= 0) || a + d <= 0) {
    a = static_cast<float>(m.ascent);
    d = static_cast<float>(m.descent);
  }
  return a + d > 0 ? a / (a + d) : 0.8f;
}

// The distance of the textBaseline from the alphabetic baseline, positive upwards (Blink TextMetrics::GetFontBaseline).
float baselineOffset(CanvasTextBaseline b, const fonts::Font& font) {
  const float size = font.size();
  const float emAscent = size * emAscentFraction(font), emDescent = size - emAscent;
  const fonts::ScaledMetrics& m = font.metrics();
  switch (b) {
    case CanvasTextBaseline::Top: return emAscent;
    case CanvasTextBaseline::Hanging: return m.hangingBaseline;
    case CanvasTextBaseline::Middle: return (emAscent - emDescent) / 2;
    case CanvasTextBaseline::Alphabetic: return 0;
    case CanvasTextBaseline::Ideographic: return m.ideographicBaseline;
    case CanvasTextBaseline::Bottom: return -emDescent;
  }
  return 0;
}

float alignOffset(CanvasTextAlign a, bool rtl, float width) {
  switch (a) {
    case CanvasTextAlign::Left: return 0;
    case CanvasTextAlign::Right: return -width;
    case CanvasTextAlign::Center: return -width / 2;
    case CanvasTextAlign::Start: return rtl ? -width : 0;
    case CanvasTextAlign::End: return rtl ? 0 : -width;
  }
  return 0;
}

bool isWordSeparator(char16_t c) { return c == 0x20 || c == 0xA0; }

// §4.12.5.1.12: text is not drawn when maxWidth is given and is not a positive finite number (Chrome: also Infinity).
bool validMaxWidth(std::optional<double> maxWidth) { return !maxWidth || (std::isfinite(*maxWidth) && *maxWidth > 0); }

// CSS Fonts 4 §6.3 synthesized small caps: fonts::shape() draws the case-changed runs with a second font, the same face at
// lround(0.7 * size), but does not record which glyphs; the shaper's rule (Blink OpenTypeCapsSupport + SmallCapsIterator) is
// applied again per cluster, as paint-text does.
class SmallCapsFonts {
 public:
  SmallCapsFonts(const fonts::FontDescription& desc, StringView text, const fonts::ShapeResult& result)
      : caps_(desc.variantCaps), text_(text), result_(result) {
    active_ = desc.synthesisSmallCaps && caps_ != fonts::FontVariantCaps::Normal && caps_ != fonts::FontVariantCaps::TitlingCaps;
  }

  RefPtr<fonts::Font> fontFor(const RefPtr<fonts::Font>& base, uint32_t cluster) {
    if (!active_ || cluster >= text_.size()) return base;
    size_t at = cluster;
    const uint32_t cp = decodeUtf16(text_, at);
    const unicode::Script script = unicode::script(cp);
    if (script != unicode::Script::Common && script != unicode::Script::Inherited) script_ = script;
    if (!unicode::combiningClass(cp) || lowercase_ < 0) lowercase_ = changesWhenUppercased(cp) ? 1 : 0;  // a mark takes its base's case
    const Entry& e = entryFor(base);
    return (lowercase_ ? e.lower : e.upper) && e.small ? e.small : base;
  }

 private:
  using Caps = fonts::FontVariantCaps;
  struct Entry {
    const fonts::Font* base;
    unicode::Script script;
    bool lower, upper;
    RefPtr<fonts::Font> small;
  };

  static bool changesWhenUppercased(uint32_t cp) {
    if (unicode::toUpperSimple(cp) != cp) return true;
    if (cp < 0xDF) return false;
    std::u16string s;
    appendUtf16(s, cp);
    return unicode::toUpper(String(StringView(s))) != String(StringView(s));
  }

  const Entry& entryFor(const RefPtr<fonts::Font>& base) {
    for (const Entry& e : entries_)
      if (e.base == base.get() && e.script == script_) return e;
    const fonts::FontData& data = base->data();
    auto has = [&](const char (&t)[5]) { return fonts::ot::fontSupportsCapsFeature(data, script_, fonts::makeTag(t[0], t[1], t[2], t[3])); };
    Entry e{base.get(), script_, false, false, nullptr};
    switch (caps_) {
      case Caps::SmallCaps: e.lower = !has("smcp"); break;
      case Caps::AllSmallCaps: e.lower = e.upper = !(has("smcp") && has("c2sc")); break;
      case Caps::PetiteCaps: e.lower = !has("pcap") && !has("smcp"); break;
      case Caps::AllPetiteCaps: e.lower = e.upper = !(has("pcap") && has("c2pc")) && !(has("smcp") && has("c2sc")); break;
      case Caps::Unicase: e.upper = !has("unic") && !has("smcp"); break;
      default: break;
    }
    if (e.lower || e.upper) {
      const float size = static_cast<float>(std::lround(base->size() * 0.7f));
      for (const RefPtr<fonts::Font>& extra : result_.extraFonts)
        if (extra->size() == size && extra->data().styleInfo().postScriptName == data.styleInfo().postScriptName) e.small = extra;
      if (!e.small) e.small = fonts::FontCache::instance().font(base->dataRef(), size, base->synthesis(), base->metricsOverride());
    }
    entries_.push_back(std::move(e));
    return entries_.back();
  }

  Caps caps_;
  StringView text_;
  const fonts::ShapeResult& result_;
  bool active_ = false;
  int lowercase_ = -1;
  unicode::Script script_ = unicode::Script::Common;
  std::deque<Entry> entries_;
};

// --- colour glyphs (emoji: sbix / CBDT strikes and COLR layers) ----------------------------------------------------

bool isColorGlyph(const fonts::Font& font, fonts::GlyphId id) {
  return (font.data().colorGlyphs() || font.data().bitmapGlyphs()) && font.data().hasColorGlyph(id);
}

// What paint/text/text_glyphs.cpp measured of Chrome on macOS (canvas2d does not depend on paint): CoreText draws Apple
// Color Emoji larger than the em at small sizes, by the rounded advance of one em over the em, at device size.
float appleEmojiStretch(float ppem) {
  const float em = ppem <= 16 ? ppem * 1.25f : ppem < 24 ? (ppem + 24) / 2 : ppem;
  return ppem > 0 ? std::floor(em + 0.5f) / ppem : 1.0f;
}

// The strike of a bitmap glyph and the user-space rectangle it covers relative to the glyph origin on the baseline, at
// `deviceScale` device px per unit (the placement rules of emitColorGlyph in paint/text/text_glyphs.cpp). `snap` adds the
// sub-pixel drop Chrome's rendering has but its metrics do not.
RefPtr<gfx::Bitmap> bitmapGlyph(const fonts::Font& font, fonts::GlyphId id, float deviceScale, bool snap, gfx::Rect& rect) {
  const float ppem = font.size() * deviceScale;
  float scale = 0;
  gfx::Point offset;
  RefPtr<gfx::Bitmap> bitmap = font.data().colorBitmap(id, ppem, &scale, &offset);
  if (!bitmap || !(scale > 0)) return nullptr;
  const String& name = font.data().styleInfo().postScriptName;
  const bool apple = name == String("AppleColorEmoji") || name == String(".AppleColorEmojiUI");
  const float stretch = apple ? std::clamp(appleEmojiStretch(ppem), 1.0f, 1.5f) : 1.0f;
  const float unit = scale / deviceScale;
  const float w = static_cast<float>(bitmap->width()) * unit * stretch, h = static_cast<float>(bitmap->height()) * unit * stretch;
  float below = 0;
  if (apple) below = ppem * (0.11f + 0.56f * (stretch - 1)) + (snap ? 0.8f * std::clamp((ppem - 16) / 8, 0.0f, 1.0f) : 0.0f);
  const float bottom = (offset.y + static_cast<float>(bitmap->height())) * unit + below / deviceScale;
  rect = gfx::Rect(offset.x * unit, bottom - h, w, h);
  return bitmap;
}

// The ink of a colour glyph for measureText, y down relative to the origin. Bitmap glyphs: Skia's glyph bounds, whole
// pixels around the image with one more on each side.
gfx::Rect colorGlyphBounds(const fonts::Font& font, fonts::GlyphId id) {
  gfx::Rect r;
  if (bitmapGlyph(font, id, 1, false, r)) {
    const float x0 = std::floor(r.x) - 1, y0 = std::floor(r.y) - 1, x1 = std::ceil(r.right()) + 1, y1 = std::ceil(r.bottom()) + 1;
    return gfx::Rect(x0, y0, x1 - x0, y1 - y0);
  }
  const fonts::opentype::ColorGlyphs* colors = font.data().colorGlyphs();
  if (!colors) return r;
  if (std::optional<gfx::Rect> box = colors->clipBox(id)) {  // font units, y up
    const float k = font.size() / static_cast<float>(font.data().unitsPerEm());
    return gfx::Rect(box->x * k, -box->bottom() * k, box->width * k, box->height * k);
  }
  bool first = true;
  for (const fonts::ColorGlyphLayer& layer : colors->layersV0(id)) {
    const gfx::Rect b = font.glyphBoundsPx(layer.glyph);
    if (b.isEmpty()) continue;
    r = first ? b : r.unionRect(b);
    first = false;
  }
  if (first) r = gfx::Rect(0, -font.size(), std::max(font.advance(id), 0.0f), font.size() * 1.25f);
  return r;
}

// Colour glyphs keep their own colours; only the paint's alpha applies to them (the alpha of a gradient or pattern
// does not reach them).
void drawColorGlyph(gfx::ExtCanvas& canvas, const fonts::Font& font, fonts::GlyphId id, gfx::Point origin, float deviceScale,
                    const gfx::Paint& paint) {
  const float alpha = paint.kind == gfx::Paint::Kind::Solid ? paint.color.a : 1.0f;
  if (!(alpha > 0)) return;
  canvas.save();
  canvas.setGlobalAlpha(canvas.globalAlpha() * alpha);
  gfx::Rect r;
  if (RefPtr<gfx::Bitmap> bitmap = bitmapGlyph(font, id, deviceScale, true, r)) {
    canvas.drawBitmap(*bitmap, gfx::Rect(origin.x + r.x, origin.y + r.y, r.width, r.height),
                      gfx::Rect(0, 0, static_cast<float>(bitmap->width()), static_cast<float>(bitmap->height())), gfx::ImageSampling::HighQuality);
  } else if (const fonts::opentype::ColorGlyphs* colors = font.data().colorGlyphs()) {
    gfx::Color foreground = paint.kind == gfx::Paint::Kind::Solid ? paint.color : gfx::Color::black();
    foreground.a = 1;
    canvas.concatTransform(gfx::AffineTransform::translation(origin.x, origin.y));
    colors->paint(id, canvas, font.size(), foreground);
  }
  canvas.restore();
}

}  // namespace

fonts::FontDescription effectiveCanvasFont(const CanvasState::Entry& s) {
  fonts::FontDescription d = s.fontDescription;
  switch (s.fontStretch) {
    case CanvasFontStretch::Normal: break;
    case CanvasFontStretch::UltraCondensed: d.width = 50; break;
    case CanvasFontStretch::ExtraCondensed: d.width = 62.5f; break;
    case CanvasFontStretch::Condensed: d.width = 75; break;
    case CanvasFontStretch::SemiCondensed: d.width = 87.5f; break;
    case CanvasFontStretch::SemiExpanded: d.width = 112.5f; break;
    case CanvasFontStretch::Expanded: d.width = 125; break;
    case CanvasFontStretch::ExtraExpanded: d.width = 150; break;
    case CanvasFontStretch::UltraExpanded: d.width = 200; break;
  }
  if (s.fontVariantCaps != CanvasFontVariantCaps::Normal) d.variantCaps = static_cast<fonts::FontVariantCaps>(s.fontVariantCaps);
  d.kerning = static_cast<fonts::FontKerning>(s.fontKerning);
  d.textRendering = static_cast<fonts::TextRendering>(s.textRendering);
  if (s.lang != "inherit") d.locale = s.lang;
  return d;
}

CanvasTextLine layoutCanvasText(const CanvasState::Entry& state, const CanvasTextHost& host, const String& text) {
  CanvasTextLine line;
  const fonts::FontDescription desc = effectiveCanvasFont(state);
  RefPtr<fonts::FontList> list = fonts::FontCache::instance().fontList(desc, host.webFontProvider());
  if (!list || list->fonts().empty()) return line;
  line.primary = RefPtr<fonts::Font>(const_cast<fonts::Font*>(&list->primaryFont()));

  if (text.length() > kMaxTextLength) return line;  // a runaway string draws nothing rather than exhausting memory
  // HTML: replace every ASCII whitespace character with U+0020.
  StringBuilder prepared;
  for (char16_t c : text.view()) prepared.append(c == 0x09 || c == 0x0A || c == 0x0C || c == 0x0D ? u' ' : c);
  const String t = prepared.toString();
  if (t.isEmpty()) return line;

  // The paragraph direction: `direction`, with `inherit` taking the element's (ltr without one).
  bool rtl = state.direction == CanvasDirection::Rtl;
  if (state.direction == CanvasDirection::Inherit) {
    const style::ComputedStyle* style = host.elementStyle();
    rtl = style && style->direction() == gfx::TextDirection::Rtl;
  }
  line.rtl = rtl;
  const unicode::Direction forced = rtl ? unicode::Direction::Rtl : unicode::Direction::Ltr;
  const unicode::BidiParagraph paragraph = unicode::resolveLevels(t.view(), &forced);

  fonts::ShapeOptions probeOptions = fonts::shapeOptionsFor(desc, unicode::Script::Common, rtl ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr,
                                                            fonts::GlyphOrientation::Horizontal);
  fonts::ItemizeOptions itemize;
  itemize.smallCaps = probeOptions.smallCaps;
  itemize.emoji = desc.variantEmoji;
  itemize.locale = desc.locale;
  const std::vector<fonts::Run> runs = fonts::itemize(t.view(), paragraph.levels, *list, itemize);
  // Blink shapes the whole run instead when the description asks for typesetting features (font-kerning: normal,
  // text-rendering, ligatures) AND the primary font kerns or ligates the space glyph (Font::CanShapeWordByWord); the
  // probes (text.chrome.json: Helvetica, Times, Times New Roman) show word-by-word shaping for explicit features too, so only a
  // font with space in its kern or ligature lookups would differ, which is not modelled.
  const std::vector<std::pair<size_t, size_t>> words =
      fonts::wordShapingRanges(t.view());  // Blink's CachingWordShapeIterator: kerning and ligatures never cross a space

  const float letterSpacing = canvasSpacingPx(parseCanvasSpacing(state.letterSpacing).value_or(CanvasSpacing{}), desc);
  const float wordSpacing = canvasSpacingPx(parseCanvasSpacing(state.wordSpacing).value_or(CanvasSpacing{}), desc);

  struct Piece {
    size_t start, end;
    uint8_t level;
    RefPtr<fonts::Font> font;
    std::vector<fonts::ShapedGlyph> glyphs;
    std::vector<RefPtr<fonts::Font>> glyphFonts;  // the font each glyph is drawn with (small caps use another size)
  };
  std::vector<Piece> pieces;
  for (const fonts::Run& run : runs) {
    RefPtr<fonts::Font> font = run.font ? run.font : line.primary;
    const uint8_t level = run.start < paragraph.levels.size() ? paragraph.levels[run.start] : 0;
    const gfx::TextDirection dir = (level & 1) ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr;
    fonts::ShapeOptions options = fonts::shapeOptionsFor(desc, run.script, dir, fonts::GlyphOrientation::Horizontal);
    options.letterSpacing = letterSpacing != 0;
    // The words of the run, in logical order.
    for (const auto& [ws, we] : words) {
      const size_t a = std::max(ws, run.start), b = std::min(we, run.end);
      if (a >= b) continue;
      Piece piece{a, b, level, font, {}, {}};
      fonts::ShapeResult shaped = fonts::shape(*font, t.view(), a, b, options);
      SmallCapsFonts smallCaps(desc, t.view(), shaped);
      for (const fonts::ShapedGlyph& g : shaped.glyphs) piece.glyphFonts.push_back(smallCaps.fontFor(font, g.cluster));
      piece.glyphs = std::move(shaped.glyphs);
      pieces.push_back(std::move(piece));
    }
  }

  // UAX #9 L2: the visual order of the runs; pieces of a right-to-left run follow each other backwards.
  std::vector<size_t> visual;
  for (const unicode::VisualRun& vr : unicode::reorderLine(paragraph.levels, 0, t.length())) {
    std::vector<size_t> inRun;
    for (size_t i = 0; i < pieces.size(); ++i)
      if (pieces[i].start >= vr.start && pieces[i].start < vr.end) inRun.push_back(i);
    if (vr.level & 1) std::reverse(inRun.begin(), inRun.end());
    visual.insert(visual.end(), inRun.begin(), inRun.end());
  }

  float pen = 0;
  bool haveInk = false;
  gfx::Rect ink;
  for (size_t pi : visual) {
    Piece& piece = pieces[pi];
    for (size_t gi = 0; gi < piece.glyphs.size(); ++gi) {
      fonts::ShapedGlyph& g = piece.glyphs[gi];
      const RefPtr<fonts::Font>& glyphFont = piece.glyphFonts[gi];
      // letter-spacing follows every typographic character (not combining marks), word-spacing every space (CSS Text 3
      // §8.1, §8.2); both are added after shaping.
      float advance = g.advance;
      if (advance > 0) advance += letterSpacing;
      if (g.cluster < t.length() && isWordSeparator(t.view()[g.cluster])) advance += wordSpacing;
      CanvasTextLine::Glyph out;
      out.font = glyphFont;
      out.id = g.glyph;
      out.origin = gfx::Point(pen + g.offset.x, g.offset.y);
      out.color = isColorGlyph(*glyphFont, g.glyph);
      gfx::Rect bounds = out.color ? colorGlyphBounds(*glyphFont, g.glyph) : glyphFont->glyphBoundsPx(g.glyph);
      if (!bounds.isEmpty()) {
        bounds.x += out.origin.x;
        bounds.y += out.origin.y;
        if (!haveInk) ink = bounds;
        else {
          const float x0 = std::min(ink.x, bounds.x), y0 = std::min(ink.y, bounds.y);
          const float x1 = std::max(ink.x + ink.width, bounds.x + bounds.width), y1 = std::max(ink.y + ink.height, bounds.y + bounds.height);
          ink = gfx::Rect(x0, y0, x1 - x0, y1 - y0);
        }
        haveInk = true;
      }
      line.glyphs.push_back(std::move(out));
      pen += advance;
    }
  }
  line.width = pen;
  if (haveInk) line.ink = ink;
  return line;
}

RefPtr<TextMetrics> measureCanvasText(const CanvasState::Entry& state, const CanvasTextHost& host, const String& text) {
  CanvasTextLine line = layoutCanvasText(state, host, text);
  TextMetricsValues v;
  if (!line.primary) return TextMetrics::create(v);
  const fonts::Font& primary = *line.primary;
  const fonts::ScaledMetrics& m = primary.metrics();
  const float base = baselineOffset(state.textBaseline, primary);
  const float align = alignOffset(state.textAlign, line.rtl, line.width);
  const float emAscent = primary.size() * emAscentFraction(primary), emDescent = primary.size() - emAscent;
  v.width = line.width;
  if (!line.ink.isEmpty()) {
    v.actualBoundingBoxLeft = -(line.ink.x + align);
    v.actualBoundingBoxRight = line.ink.x + line.ink.width + align;
    v.actualBoundingBoxAscent = -line.ink.y - base;
    v.actualBoundingBoxDescent = line.ink.y + line.ink.height + base;
  } else {  // Blink: an empty ink box sits on the alphabetic baseline
    v.actualBoundingBoxAscent = -base;
    v.actualBoundingBoxDescent = base;
  }
  v.fontBoundingBoxAscent = m.ascent - base;
  v.fontBoundingBoxDescent = m.descent + base;
  v.emHeightAscent = emAscent - base;
  v.emHeightDescent = emDescent + base;
  v.hangingBaseline = m.hangingBaseline - base;
  v.alphabeticBaseline = -base;
  v.ideographicBaseline = m.ideographicBaseline - base;
  return TextMetrics::create(v);
}

gfx::Rect canvasTextInkBounds(const CanvasTextLine& line, const CanvasState::Entry& state, double x, double y,
                              std::optional<double> maxWidth) {
  if (line.glyphs.empty() || line.ink.isEmpty() || !line.primary || !validMaxWidth(maxWidth)) return gfx::Rect();
  float scale = 1;
  if (maxWidth && line.width > *maxWidth) scale = static_cast<float>(*maxWidth / line.width);
  const float align = alignOffset(state.textAlign, line.rtl, line.width);
  const float base = baselineOffset(state.textBaseline, *line.primary);
  const float left = static_cast<float>(x) + (align + line.ink.x) * scale;
  return gfx::Rect(left, static_cast<float>(y) + base + line.ink.y, line.ink.width * scale, line.ink.height);
}

namespace {

// Chrome macOS text is heavier than the exact outline coverage; the same luminance-keyed fit paint-text uses
// (paint/text/text_contrast.cpp), reproduced here because canvas2d does not depend on paint.
struct Knot {
  float luminance, gamma, emboldenPerEm;
};
constexpr Knot kKnots[] = {{0.0f, 1.0f, 0.010f}, {0.4f, 1.3f, 0.007f}, {0.6f, 1.7f, 0.003f}, {0.87f, 2.6f, 0.0f}, {1.0f, 2.8f, 0.0f}};

void contrastFor(gfx::Color fill, float& gamma, float& emboldenPerEm) {
  const float l = std::clamp(0.2126f * fill.r + 0.7152f * fill.g + 0.0722f * fill.b, 0.0f, 1.0f);
  size_t i = 0;
  while (i + 2 < std::size(kKnots) && l > kKnots[i + 1].luminance) ++i;
  const Knot &a = kKnots[i], &b = kKnots[i + 1];
  const float t = std::clamp((l - a.luminance) / (b.luminance - a.luminance), 0.0f, 1.0f);
  gamma = a.gamma + (b.gamma - a.gamma) * t;
  emboldenPerEm = a.emboldenPerEm + (b.emboldenPerEm - a.emboldenPerEm) * t;
}

// Chrome draws stroked glyphs as coverage masks too, and there a luminance-keyed mask gamma thins dark text: coverage c
// becomes k c + (1 - k) c^5 (fitted to Chrome's ink at 12 to 100 px; glyphs over 256 px are drawn as paths, without it).
// Skia quantizes the luminance to four levels, so red strokes as heavy as black and yellow as light as white
// (tests/probes/canvas2d/review3.chrome.json "textWeight").
constexpr float kMaxMaskFontSize = 256;
float strokeLinearShare(gfx::Color color) {
  constexpr float kShares[] = {0.5f, 0.63f, 0.8f, 1.0f};
  const float l = std::clamp(0.2126f * color.r + 0.7152f * color.g + 0.0722f * color.b, 0.0f, 1.0f);
  return kShares[std::min(3, static_cast<int>(l * 4))];
}

// The colour Skia keys its glyph mask gamma on: a solid paint's own, a gradient's average stop (asLuminanceColor), and
// a middle gray for a pattern.
gfx::Color luminanceColorOf(const gfx::Paint& paint) {
  if (paint.kind == gfx::Paint::Kind::Solid) return paint.color;
  const gfx::Color gray = gfx::Color::fromRGBA8(153, 153, 153, 255);
  if (paint.kind != gfx::Paint::Kind::Gradient || !paint.gradient || paint.gradient->stops.empty()) return gray;
  float r = 0, g = 0, b = 0;
  for (const gfx::ColorStop& stop : paint.gradient->stops) {
    r += stop.color.r;
    g += stop.color.g;
    b += stop.color.b;
  }
  const float n = static_cast<float>(paint.gradient->stops.size());
  return gfx::Color(r / n, g / n, b / n, 1);
}

// Strokes `draws` with the coverage adjusted by `k` (strokeLinearShare); false (nothing drawn) when the area is too
// large for offscreen bitmaps.
bool strokeGlyphsAdjusted(gfx::ExtCanvas& canvas, const std::vector<gfx::ExtCanvas::GlyphDraw>& draws, const gfx::Paint& paint,
                          const gfx::StrokeStyle& stroke, float k) {
  gfx::Rect bounds;
  bool first = true;
  for (const gfx::ExtCanvas::GlyphDraw& g : draws) {
    gfx::Rect b = g.outline->bounds();
    b.x += g.position.x;
    b.y += g.position.y;
    bounds = first ? b : bounds.unionRect(b);
    first = false;
  }
  const float reach = stroke.width / 2 * std::max(1.5f, stroke.join == gfx::LineJoin::Miter ? stroke.miterLimit : 1.0f);
  bounds = gfx::Rect(bounds.x - reach, bounds.y - reach, bounds.width + 2 * reach, bounds.height + 2 * reach);
  const gfx::AffineTransform t = canvas.transform();
  const gfx::Rect device = t.mapRect(bounds);
  if (!(std::fabs(device.x) < 1e7f && std::fabs(device.y) < 1e7f && device.width < 1e7f && device.height < 1e7f)) return false;
  const gfx::IntRect r = gfx::enclosingIntRect(device).inflated(1, 1).intersection(canvas.clipBounds());
  if (r.isEmpty()) return true;
  if (static_cast<int64_t>(r.width) * r.height > (int64_t{1} << 22)) return false;
  ::Canvas surface = ::Canvas::createVirtual(r.width, r.height);
  surface.clear(::Color{0, 0, 0, 0});
  gfx::ExtCanvas mask(surface);
  mask.setTransform(gfx::AffineTransform::translation(-r.x, -r.y) * t);
  mask.strokeGlyphs(draws, gfx::Paint::solid(gfx::Color::white()), stroke);
  RefPtr<gfx::Bitmap> pixels = mask.readPixels(gfx::IntRect(0, 0, r.width, r.height));
  uint8_t table[256];
  for (int i = 0; i < 256; ++i) {
    const float c = i / 255.0f;
    table[i] = static_cast<uint8_t>(std::lround(255 * (k * c + (1 - k) * c * c * c * c * c)));
  }
  // The paint over the same pixels (its gradient and pattern coordinates are in the target's device space); the adjusted
  // coverage then scales its alpha.
  gfx::Paint shifted = paint;
  const gfx::AffineTransform toSurface = gfx::AffineTransform::translation(-r.x, -r.y);
  if (paint.kind == gfx::Paint::Kind::Gradient && paint.gradient) {
    gfx::Gradient gradient = *paint.gradient;
    gradient.transform = toSurface * gradient.transform;
    shifted.gradient = std::make_shared<const gfx::Gradient>(std::move(gradient));
  }
  shifted.imageTransform = toSurface * paint.imageTransform;
  ::Canvas colors = ::Canvas::createVirtual(r.width, r.height);
  colors.clear(::Color{0, 0, 0, 0});
  gfx::ExtCanvas fill(colors);
  fill.fillRect(gfx::Rect(0, 0, static_cast<float>(r.width), static_cast<float>(r.height)), shifted);
  RefPtr<gfx::Bitmap> painted = fill.readPixels(gfx::IntRect(0, 0, r.width, r.height));
  const uint8_t* p = pixels->data();
  uint8_t* q = painted->data();
  for (size_t i = 0, n = static_cast<size_t>(pixels->width()) * pixels->height(); i < n; ++i, p += 4, q += 4)
    q[3] = static_cast<uint8_t>((q[3] * table[p[3]] + 127) / 255);
  canvas.save();
  canvas.setTransform(gfx::AffineTransform());
  canvas.drawBitmap(*painted, gfx::Rect(static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.width), static_cast<float>(r.height)),
                    gfx::Rect(0, 0, static_cast<float>(r.width), static_cast<float>(r.height)), gfx::ImageSampling::Nearest);
  canvas.restore();
  return true;
}

}  // namespace

void drawCanvasText(gfx::ExtCanvas& canvas, const CanvasTextLine& line, const CanvasState::Entry& state, double x, double y,
                    std::optional<double> maxWidth, const gfx::Paint& paint, const gfx::StrokeStyle* stroke) {
  if (line.glyphs.empty() || !line.primary) return;
  if (!validMaxWidth(maxWidth)) return;
  float scale = 1;
  if (maxWidth && line.width > *maxWidth) scale = static_cast<float>(*maxWidth / line.width);
  const float align = alignOffset(state.textAlign, line.rtl, line.width);
  const float base = baselineOffset(state.textBaseline, *line.primary);

  // One batch per font keeps the glyph mask cache effective; fonts are few.
  std::vector<RefPtr<fonts::Font>> fontsUsed;
  for (const CanvasTextLine::Glyph& g : line.glyphs)
    if (std::find(fontsUsed.begin(), fontsUsed.end(), g.font) == fontsUsed.end()) fontsUsed.push_back(g.font);

  canvas.save();
  if (scale != 1) {  // squeeze about the alignment point
    canvas.concatTransform(gfx::AffineTransform::translation(x, 0) * gfx::AffineTransform::scaling(scale, 1) * gfx::AffineTransform::translation(-x, 0));
  }
  const float deviceScale = static_cast<float>(std::sqrt(std::abs(canvas.transform().a * canvas.transform().d - canvas.transform().b * canvas.transform().c)));
  for (const RefPtr<fonts::Font>& font : fontsUsed) {
    std::vector<gfx::ExtCanvas::GlyphDraw> draws;
    for (const CanvasTextLine::Glyph& g : line.glyphs) {
      if (g.font != font) continue;
      const gfx::Point origin(static_cast<float>(x) + align + g.origin.x, static_cast<float>(y) + base + g.origin.y);
      if (g.color) {  // filled and stroked text alike show the glyph's own image
        drawColorGlyph(canvas, *font, g.id, origin, std::isfinite(deviceScale) && deviceScale > 0 ? deviceScale : 1, paint);
        continue;
      }
      const gfx::Path& outline = font->glyphPath(g.id);
      if (outline.isEmpty()) continue;
      draws.push_back({&outline, origin, font->uniqueId(), g.id});
    }
    if (draws.empty()) continue;
    if (stroke) {
      const float k = strokeLinearShare(luminanceColorOf(paint));
      if (k < 0.99f && font->size() * deviceScale <= kMaxMaskFontSize && strokeGlyphsAdjusted(canvas, draws, paint, *stroke, k))
        continue;
      canvas.strokeGlyphs(draws, paint, *stroke);
      continue;
    }
    float gamma = 1, embolden = 0;
    contrastFor(luminanceColorOf(paint), gamma, embolden);
    canvas.setTextContrast(gamma);
    canvas.setTextEmbolden(embolden * font->size() * (std::isfinite(deviceScale) && deviceScale > 0 ? deviceScale : 1));
    canvas.drawGlyphs(draws, paint);
    canvas.setTextContrast(1);
    canvas.setTextEmbolden(0);
    if (font->syntheticBold()) {  // Skia's fake bold: the outline grows by syntheticBoldExtra() (less 0.43 px, as paint-text measured)
      const float extra = font->syntheticBoldExtra() - 0.43f;
      if (extra > 0) {
        gfx::StrokeStyle bold;
        bold.width = extra;
        bold.join = gfx::LineJoin::Miter;
        bold.miterLimit = 4;
        canvas.strokeGlyphs(draws, paint, bold);
      }
    }
  }
  canvas.restore();
}

}  // namespace web::canvas2d
