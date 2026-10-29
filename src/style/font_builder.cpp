// FontBuilder (CSS Fonts 4 §2-§3, docs/design/style.md §8). Created by w0-style; owned by props-fonts-text.
#include "style/font_builder.h"

#include <algorithm>
#include <cmath>

#include "style/computed_style.h"
#include "style/types/font.h"
#include "style/types/fonts.h"

namespace web::style {

namespace {
enum Bit : uint32_t {
  kLigatures = 1 << 0, kCaps = 1 << 1, kNumeric = 1 << 2, kEastAsian = 1 << 3, kAlternates = 1 << 4,
  kPosition = 1 << 5, kEmoji = 1 << 6, kFeatures = 1 << 7, kVariations = 1 << 8, kKerning = 1 << 9,
  kOptical = 1 << 10, kPalette = 1 << 11, kSizeAdjust = 1 << 12, kRendering = 1 << 14,
  kOrientation = 1 << 15, kLocale = 1 << 16,
};

// Blink FontSizeFunctions (font_size_functions.cc): rows are the medium sizes 9..16 px, columns xx-small ...
// xxx-large. The 13 px (fixed font) and 16 px (default font) rows are checked against Chrome 156
// (tests/probes/props-fonts-text); the others are the table's remaining rows.
constexpr int kStrictTable[8][8] = {
    {9, 9, 9, 9, 11, 14, 18, 27},   {9, 9, 9, 10, 12, 15, 20, 30},   {9, 9, 10, 11, 13, 17, 22, 33},
    {9, 9, 10, 12, 14, 18, 24, 36}, {9, 10, 12, 13, 16, 20, 26, 39}, {9, 10, 12, 14, 17, 21, 28, 42},
    {9, 10, 13, 15, 18, 23, 30, 45}, {9, 10, 13, 16, 18, 24, 32, 48},
};
constexpr int kQuirksTable[8][8] = {
    {9, 9, 9, 9, 11, 14, 18, 28},   {9, 9, 9, 10, 12, 15, 20, 31},   {9, 9, 9, 11, 13, 17, 22, 34},
    {9, 9, 10, 12, 14, 18, 24, 37}, {9, 9, 10, 13, 16, 20, 26, 40},  {9, 9, 11, 14, 17, 21, 28, 42},
    {9, 10, 12, 15, 17, 23, 30, 45}, {9, 10, 13, 16, 18, 24, 32, 48},
};
// Scale factors for medium sizes outside the table (CSS Fonts 4 §2.5 suggested ratios, as Blink).
constexpr float kScale[8] = {0.6f, 0.75f, 0.89f, 1.0f, 1.2f, 1.5f, 2.0f, 3.0f};

// 1..8 for xx-small .. xxx-large, 0 for anything else.
int keywordNumber(css::Keyword k) {
  switch (k) {
    case css::Keyword::XxSmall: return 1;
    case css::Keyword::XSmall: return 2;
    case css::Keyword::Small: return 3;
    case css::Keyword::Medium: return 4;
    case css::Keyword::Large: return 5;
    case css::Keyword::XLarge: return 6;
    case css::Keyword::XxLarge: return 7;
    case css::Keyword::XxxLarge: return 8;
    default: return 0;
  }
}

constexpr float kMaxFontSize = 10000.0f;     // Blink FontSizeFunctions::kMaximumAllowedFontSize
constexpr float kFixedScale = 13.0f / 16.0f;  // Blink: default fixed font size 13 / default font size 16

float keywordSizeByNumber(int number, bool fixedPitch, dom::DocumentMode mode) {
  const int base = fixedPitch ? 13 : 16;
  const int col = std::clamp(number, 1, 8) - 1;
  if (base >= 9 && base <= 16) {
    return static_cast<float>(mode == dom::DocumentMode::Quirks ? kQuirksTable[base - 9][col] : kStrictTable[base - 9][col]);
  }
  return std::max(1.0f, base * kScale[col]);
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

// CSS Fonts 4 §2.7: the system font keywords of the `font` shorthand.
std::optional<SystemFont> systemFontFor(css::Keyword k) {
  switch (k) {
    case css::Keyword::Caption: case css::Keyword::Icon: case css::Keyword::Menu: case css::Keyword::MessageBox:
    case css::Keyword::SmallCaption: case css::Keyword::StatusBar:
      return SystemFont{"Arial", 16.0f, 400};
    case css::Keyword::WebkitSmallControl: case css::Keyword::WebkitMiniControl: case css::Keyword::WebkitControl:
      return SystemFont{"Arial", 40.0f / 3.0f, 400};
    default: return std::nullopt;
  }
}

void FontBuilder::setFamilies(std::vector<String> names) {
  FontFamilyList list;
  for (String& n : names) {
    const bool generic = isGenericFamilyKeyword(n);
    list.entries.push_back({std::move(n), generic ? FontFamilyEntry::Kind::Generic : FontFamilyEntry::Kind::Ident});
  }
  setFamilyList(std::move(list));
}
void FontBuilder::setFamilyList(FontFamilyList l) { familyList_ = std::move(l); changed_ = true; }
void FontBuilder::setSize(FontSizeSpec s) { size_ = s; changed_ = true; }
void FontBuilder::setWeight(int w) { weight_ = std::clamp(w, 1, 1000); changed_ = true; }
void FontBuilder::setStyle(fonts::FontStyle s, float angle) { style_ = {s, angle}; changed_ = true; }
void FontBuilder::setWidth(float w) { width_ = w; changed_ = true; }
void FontBuilder::setInitialFamilies() { setFamilyList(initialFontFamilyList()); }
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
  synthWeight_ = weight;
  synthStyle_ = style;
  synthSmallCaps_ = smallCaps;
  synthPosition_ = position;
  changed_ = true;
}
void FontBuilder::setSynthesisWeight(bool v) { synthWeight_ = v; changed_ = true; }
void FontBuilder::setSynthesisStyle(bool v) { synthStyle_ = v; changed_ = true; }
void FontBuilder::setSynthesisSmallCaps(bool v) { synthSmallCaps_ = v; changed_ = true; }
void FontBuilder::setSynthesisPosition(bool v) { synthPosition_ = v; changed_ = true; }

bool FontBuilder::isMonospaceOnly(const std::vector<String>& families) {
  return families.size() == 1 && families[0] == String("monospace");
}

// CSS Fonts 4 §2.5; Blink FontSizeFunctions::FontSizeForKeyword (medium = 16 px, 13 px for monospace-only lists).
float FontBuilder::keywordSize(css::Keyword k, bool fixedPitchBase, dom::DocumentMode mode) {
  return keywordSizeByNumber(std::max(1, keywordNumber(k)), fixedPitchBase, mode);
}

FontSizeInfo FontBuilder::sizeInfoFor(const FontSizeSpec& spec, const FontSizeInfo& parent) {
  FontSizeInfo info;
  switch (spec.kind) {
    case FontSizeSpec::Kind::Keyword: info.keyword = static_cast<uint8_t>(keywordNumber(spec.keyword)); break;
    case FontSizeSpec::Kind::Length:
      info.keyword = 0;
      info.isAbsolute = parent.isAbsolute || !spec.fontRelative;
      break;
    case FontSizeSpec::Kind::Percentage: case FontSizeSpec::Kind::Larger: case FontSizeSpec::Kind::Smaller:
    case FontSizeSpec::Kind::Math:
      info.keyword = 0;
      info.isAbsolute = parent.isAbsolute;
      break;
    case FontSizeSpec::Kind::Inherit: info = parent; break;
  }
  return info;
}

fonts::FontDescription FontBuilder::build(const ComputedStyle* parent, const dom::Document& document) const {
  const ComputedStyle& base = parent ? *parent : *ComputedStyle::initialStyle();
  fonts::FontDescription d = base.fontDescription();
  const FontFamilyList& parentList = base.fontFamilyList();
  const FontSizeInfo parentInfo = base.fontSizeInfo();
  const FontFamilyList& list = familyList_ ? *familyList_ : parentList;
  if (familyList_) d.families = list.names();

  FontSizeInfo info = parentInfo;
  float size = d.computedSize;
  const float parentSize = size;
  if (size_) {
    const FontSizeSpec& spec = *size_;
    info = sizeInfoFor(spec, parentInfo);
    switch (spec.kind) {
      case FontSizeSpec::Kind::Keyword:
        size = keywordSize(spec.keyword, list.isMonospaceOnly(), document.mode()) * spec.zoom;
        break;
      case FontSizeSpec::Kind::Length: size = spec.value; break;
      case FontSizeSpec::Kind::Percentage: size = parentSize * spec.value / 100.0f; break;
      // CSS Fonts 4 §2.5 relative-size: Blink's FontDescription::LargerSize / SmallerSize scale by 1.2.
      case FontSizeSpec::Kind::Larger: size = parentSize * 1.2f; break;
      case FontSizeSpec::Kind::Smaller: size = parentSize / 1.2f; break;
      // MathML Core §3.1.2: font-size: math scales by 0.71 for each level of math-depth difference.
      case FontSizeSpec::Kind::Math:
        size = parentSize * static_cast<float>(std::pow(0.71, static_cast<double>(spec.mathDepthDelta)));
        break;
      case FontSizeSpec::Kind::Inherit: size = parentSize; break;
    }
    size = std::clamp(size, 0.0f, kMaxFontSize);
  }
  // Blink FontBuilder::CheckForGenericFamilyChange: a size that is not absolute follows the base size of the
  // family, 13 px for the generic `monospace` and 16 px otherwise: a keyword size is looked up again, any other
  // relative size is scaled by 13/16.
  const bool oldMono = parentList.isMonospaceOnly(), newMono = list.isMonospaceOnly();
  if (!info.isAbsolute && oldMono != newMono) {
    if (info.keyword != 0) size = keywordSizeByNumber(info.keyword, newMono, document.mode()) * zoom_;
    else size = oldMono ? size / kFixedScale : size * kFixedScale;
  }
  size = std::min(size, kMaxFontSize);
  d.specifiedSize = d.computedSize = size;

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
  if (synthWeight_) d.synthesizeBold = *synthWeight_;
  if (synthStyle_) d.synthesizeItalic = *synthStyle_;
  if (synthSmallCaps_) d.synthesisSmallCaps = *synthSmallCaps_;
  if (synthPosition_) d.synthesisPosition = *synthPosition_;
  if (setBits_ & kRendering) d.textRendering = o.textRendering;
  if (setBits_ & kOrientation) d.orientation = o.orientation;
  if (setBits_ & kLocale) d.locale = o.locale;
  return d;
}

}  // namespace web::style
