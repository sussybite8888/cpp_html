// FontBuilder (CSS Fonts 4 §2-§3, docs/design/style.md §8). Created by w0-style; later owned by props-fonts-text.
#include "style/font_builder.h"

#include <algorithm>

#include "style/computed_style.h"
#include "style/types/font.h"

namespace web::style {

namespace {
enum Bit : uint32_t {
  kLigatures = 1 << 0, kCaps = 1 << 1, kNumeric = 1 << 2, kEastAsian = 1 << 3, kAlternates = 1 << 4,
  kPosition = 1 << 5, kEmoji = 1 << 6, kFeatures = 1 << 7, kVariations = 1 << 8, kKerning = 1 << 9,
  kOptical = 1 << 10, kPalette = 1 << 11, kSizeAdjust = 1 << 12, kSynthesis = 1 << 13, kRendering = 1 << 14,
  kOrientation = 1 << 15, kLocale = 1 << 16,
};

// Blink FontSizeFunctions (font_size_functions.cc): rows are base sizes 9..16 px, columns xx-small..xxx-large.
constexpr int kStrictTable[8][8] = {
    {9, 9, 9, 9, 11, 14, 18, 27},    {9, 9, 9, 10, 12, 15, 20, 30},   {9, 9, 10, 11, 13, 17, 22, 33},
    {9, 9, 10, 12, 14, 18, 24, 36},  {9, 10, 12, 13, 14, 19, 26, 39}, {9, 10, 12, 14, 15, 20, 28, 42},
    {9, 10, 13, 15, 17, 21, 30, 45}, {9, 10, 13, 16, 18, 24, 32, 48},
};
constexpr int kQuirksTable[8][8] = {
    {9, 9, 9, 9, 11, 14, 18, 28},    {9, 9, 9, 10, 12, 15, 20, 31},   {9, 9, 9, 11, 13, 17, 22, 34},
    {9, 9, 10, 12, 14, 18, 24, 37},  {9, 9, 10, 13, 14, 19, 26, 40},  {9, 9, 11, 14, 15, 20, 28, 42},
    {9, 10, 12, 15, 17, 21, 30, 45}, {9, 10, 13, 16, 18, 24, 32, 48},
};
// Scale factors for bases outside the table (CSS Fonts 4 §2.5 suggested ratios, as Blink).
constexpr float kScale[8] = {0.6f, 0.75f, 0.889f, 1.0f, 1.2f, 1.5f, 2.0f, 3.0f};

int keywordIndex(css::Keyword k) {
  switch (k) {
    case css::Keyword::XxSmall: return 0;
    case css::Keyword::XSmall: return 1;
    case css::Keyword::Small: return 2;
    case css::Keyword::Medium: return 3;
    case css::Keyword::Large: return 4;
    case css::Keyword::XLarge: return 5;
    case css::Keyword::XxLarge: return 6;
    case css::Keyword::XxxLarge: return 7;
    default: return 3;
  }
}
}  // namespace

// CSS Fonts 4 §3.1: the initial font-family depends on the UA; Chrome's standard family on macOS is Times
// (ARCHITECTURE.md §15), at medium = 16 px.
fonts::FontDescription initialFontDescription() {
  fonts::FontDescription d;
  d.families = {String("Times")};
  d.specifiedSize = d.computedSize = 16;
  return d;
}

void FontBuilder::setFamilies(std::vector<String> f) { families_ = std::move(f); changed_ = true; }
void FontBuilder::setSize(FontSizeSpec s) { size_ = s; changed_ = true; }
void FontBuilder::setWeight(int w) { weight_ = std::clamp(w, 1, 1000); changed_ = true; }
void FontBuilder::setStyle(fonts::FontStyle s, float angle) { style_ = {s, angle}; changed_ = true; }
void FontBuilder::setWidth(float w) { width_ = w; changed_ = true; }
void FontBuilder::setInitialFamilies() { setFamilies(initialFontDescription().families); }
void FontBuilder::setInitialSize() { setSize({FontSizeSpec::Kind::Keyword, css::Keyword::Medium}); }

#define WEB_FONT_SETTER(Name, Type, field, bit) \
  void FontBuilder::Name(Type v) {              \
    overrides_.field = std::move(v);            \
    setBits_ |= bit;                            \
    changed_ = true;                            \
  }
WEB_FONT_SETTER(setVariantLigatures, fonts::FontVariantLigatures, variantLigatures, kLigatures)
WEB_FONT_SETTER(setVariantCaps, fonts::FontVariantCaps, variantCaps, kCaps)
WEB_FONT_SETTER(setVariantNumeric, fonts::FontVariantNumeric, variantNumeric, kNumeric)
WEB_FONT_SETTER(setVariantEastAsian, fonts::FontVariantEastAsian, variantEastAsian, kEastAsian)
WEB_FONT_SETTER(setVariantAlternates, fonts::FontVariantAlternates, variantAlternates, kAlternates)
WEB_FONT_SETTER(setVariantPosition, fonts::FontVariantPosition, variantPosition, kPosition)
WEB_FONT_SETTER(setVariantEmoji, fonts::FontVariantEmoji, variantEmoji, kEmoji)
WEB_FONT_SETTER(setFeatureSettings, std::vector<fonts::Feature>, featureSettings, kFeatures)
using VariationList = std::vector<std::pair<uint32_t, float>>;
WEB_FONT_SETTER(setVariationSettings, VariationList, variations, kVariations)
WEB_FONT_SETTER(setKerning, fonts::FontKerning, kerning, kKerning)
WEB_FONT_SETTER(setSizeAdjust, std::optional<float>, fontSizeAdjust, kSizeAdjust)
WEB_FONT_SETTER(setTextRendering, fonts::TextRendering, textRendering, kRendering)
WEB_FONT_SETTER(setOrientation, fonts::FontOrientation, orientation, kOrientation)
WEB_FONT_SETTER(setLocale, const String&, locale, kLocale)
#undef WEB_FONT_SETTER

void FontBuilder::setOpticalSizing(bool a) {
  overrides_.opticalSizing = a ? fonts::FontOpticalSizing::Auto : fonts::FontOpticalSizing::None;
  setBits_ |= kOptical;
  changed_ = true;
}

void FontBuilder::setPalette(const AtomicString& name) {
  overrides_.paletteName = name.string();
  setBits_ |= kPalette;
  changed_ = true;
}

void FontBuilder::setSynthesis(bool weight, bool style, bool smallCaps, bool position) {
  overrides_.synthesizeBold = weight;
  overrides_.synthesizeItalic = style;
  overrides_.synthesisSmallCaps = smallCaps;
  overrides_.synthesisPosition = position;
  setBits_ |= kSynthesis;
  changed_ = true;
}

bool FontBuilder::isMonospaceOnly(const std::vector<String>& families) {
  return families.size() == 1 && families[0] == String("monospace");
}

// CSS Fonts 4 §2.5; Blink FontSizeFunctions::FontSizeForKeyword (medium = 16 px, 13 px for monospace-only lists).
float FontBuilder::keywordSize(css::Keyword k, bool fixedPitchBase, dom::DocumentMode mode) {
  const int base = fixedPitchBase ? 13 : 16;
  const int col = keywordIndex(k);
  if (base >= 9 && base <= 16) {
    return static_cast<float>(mode == dom::DocumentMode::Quirks ? kQuirksTable[base - 9][col] : kStrictTable[base - 9][col]);
  }
  return base * kScale[col];
}

fonts::FontDescription FontBuilder::build(const ComputedStyle* parent, const dom::Document& document) const {
  fonts::FontDescription d = parent ? parent->fontDescription() : ComputedStyle::initialStyle()->fontDescription();
  const bool parentMonospace = isMonospaceOnly(d.families);
  if (families_) d.families = *families_;
  const bool monospace = isMonospaceOnly(d.families);
  const float parentSize = d.computedSize;
  if (size_) {
    float px = parentSize;
    switch (size_->kind) {
      case FontSizeSpec::Kind::Keyword: px = keywordSize(size_->keyword, monospace, document.mode()); break;
      case FontSizeSpec::Kind::Length: px = size_->value; break;
      case FontSizeSpec::Kind::Percentage: px = parentSize * size_->value / 100.0f; break;
      // CSS Fonts 4 §2.5 relative-size: Blink scales by 1.2.
      case FontSizeSpec::Kind::Larger: px = parentSize * 1.2f; break;
      case FontSizeSpec::Kind::Smaller: px = parentSize / 1.2f; break;
      case FontSizeSpec::Kind::Math: px = parentSize; break;  // math-depth scaling: props-fonts-text
    }
    d.specifiedSize = d.computedSize = std::max(0.0f, px);
  } else if (families_ && parentMonospace != monospace) {
    // Blink's monospace rule: an inherited keyword-derived size follows the 13 px / 16 px base switch.
    float scale = monospace ? 13.0f / 16.0f : 16.0f / 13.0f;
    d.specifiedSize = d.computedSize = parentSize * scale;
  }
  if (weight_) d.weight = *weight_;
  if (style_) {
    d.style = style_->first;
    d.obliqueAngle = style_->second;
  }
  if (width_) d.width = *width_;
  const fonts::FontDescription& o = overrides_;
  if (setBits_ & kLigatures) d.variantLigatures = o.variantLigatures;
  if (setBits_ & kCaps) d.variantCaps = o.variantCaps;
  if (setBits_ & kNumeric) d.variantNumeric = o.variantNumeric;
  if (setBits_ & kEastAsian) d.variantEastAsian = o.variantEastAsian;
  if (setBits_ & kAlternates) d.variantAlternates = o.variantAlternates;
  if (setBits_ & kPosition) d.variantPosition = o.variantPosition;
  if (setBits_ & kEmoji) d.variantEmoji = o.variantEmoji;
  if (setBits_ & kFeatures) d.featureSettings = o.featureSettings;
  if (setBits_ & kVariations) d.variations = o.variations;
  if (setBits_ & kKerning) d.kerning = o.kerning;
  if (setBits_ & kOptical) d.opticalSizing = o.opticalSizing;
  if (setBits_ & kPalette) d.paletteName = o.paletteName;
  if (setBits_ & kSizeAdjust) d.fontSizeAdjust = o.fontSizeAdjust;
  if (setBits_ & kSynthesis) {
    d.synthesizeBold = o.synthesizeBold;
    d.synthesizeItalic = o.synthesizeItalic;
    d.synthesisSmallCaps = o.synthesisSmallCaps;
    d.synthesisPosition = o.synthesisPosition;
  }
  if (setBits_ & kRendering) d.textRendering = o.textRendering;
  if (setBits_ & kOrientation) d.orientation = o.orientation;
  if (setBits_ & kLocale) d.locale = o.locale;
  return d;
}

}  // namespace web::style
