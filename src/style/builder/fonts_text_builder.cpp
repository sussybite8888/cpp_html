// Custom appliers of the font/text group (CSS Fonts 4 §2-§3, CSS Color 4 §4.4, CSS Inline 3 §4, CSS Text 3/4, CSS
// Text Decoration 3/4, MathML Core §3.1). Created by w0-style with the seed fields; owned by props-fonts-text.
//
// Every font-* longhand fills the FontBuilder (style/font_builder.h), which the cascade turns into the element's
// fonts::FontDescription once all font longhands are applied; the values the description cannot hold (specified
// font-family list, keyword size, palette and alternates names, language override) go into internal fields of the
// font group so getComputedStyle prints what Chrome prints.
#include <algorithm>
#include <cmath>

#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_value.h"
#include "style/builder/converters.h"
#include "style/font_builder.h"
#include "style/style_resolver.h"
#include "style/types/fonts.h"
#include "style/types/text.h"

namespace web::style::builder {

namespace {

using css::CSSValue;
using css::Keyword;

const ComputedStyle& baseStyle(StyleResolverState& s) {
  return s.parentStyle() ? *s.parentStyle() : *ComputedStyle::initialStyle();
}
const fonts::FontDescription& parentFont(StyleResolverState& s) { return baseStyle(s).fontDescription(); }

FontBuilder& fb(StyleResolverState& s) {
  FontBuilder& b = s.fontBuilder();
  b.setZoom(s.style().effectiveZoom());
  return b;
}

bool isNumber(const CSSValue& v) {
  return v.kind() == CSSValue::Kind::Numeric &&
         (v.to<css::CSSNumericValue>().unit() == css::Unit::Number || v.to<css::CSSNumericValue>().unit() == css::Unit::Integer);
}
bool isPercentage(const CSSValue& v) {
  return v.kind() == CSSValue::Kind::Numeric && v.to<css::CSSNumericValue>().unit() == css::Unit::Percentage;
}
const css::CSSValueList* asList(const CSSValue& v) { return v.kind() == CSSValue::Kind::List ? &v.to<css::CSSValueList>() : nullptr; }

// The items of a space list, or the value itself as the only item.
std::vector<const CSSValue*> itemsOf(const CSSValue& v) {
  std::vector<const CSSValue*> out;
  if (const auto* l = asList(v)) {
    for (const auto& i : l->items()) {
      if (i) out.push_back(i.get());
    }
  } else {
    out.push_back(&v);
  }
  return out;
}

RefPtr<const CSSValue> kw(Keyword k) { return css::CSSKeywordValue::get(k); }

// CSS Fonts 4 §2.5: does the length depend on a font size (em, ex, ch, ..., or a percentage)? Blink treats such
// sizes as relative: they follow the generic-family 13px/16px switch.
bool isFontRelative(const CSSValue& v) {
  if (v.kind() == CSSValue::Kind::Numeric) {
    switch (v.to<css::CSSNumericValue>().unit()) {
      case css::Unit::Em: case css::Unit::Rem: case css::Unit::Ex: case css::Unit::Rex: case css::Unit::Cap:
      case css::Unit::Rcap: case css::Unit::Ch: case css::Unit::Rch: case css::Unit::Ic: case css::Unit::Ric:
      case css::Unit::Lh: case css::Unit::Rlh: case css::Unit::QuirkyEm: case css::Unit::Percentage: return true;
      default: return false;
    }
  }
  if (v.kind() == CSSValue::Kind::Calc) {
    struct W {
      static bool rel(const css::CalcNode& n) {
        if (n.op() == css::CalcOp::Leaf) {
          switch (n.unit()) {
            case css::Unit::Em: case css::Unit::Rem: case css::Unit::Ex: case css::Unit::Rex: case css::Unit::Cap:
            case css::Unit::Rcap: case css::Unit::Ch: case css::Unit::Rch: case css::Unit::Ic: case css::Unit::Ric:
            case css::Unit::Lh: case css::Unit::Rlh: case css::Unit::Percentage: return true;
            default: return false;
          }
        }
        for (const auto& c : n.children()) {
          if (c && rel(*c)) return true;
        }
        return false;
      }
    };
    return W::rel(v.to<css::CSSCalcValue>().root());
  }
  return false;
}

}  // namespace

// ===================================================================================================================
// font-family (CSS Fonts 4 §2.1)
// ===================================================================================================================

namespace {

// The `font` shorthand's system fonts reach font-family and font-size as -internal-system-font(<keyword>).
const css::CSSFunctionValue* systemFontMarker(const CSSValue& v) {
  if (v.kind() == CSSValue::Kind::Function && v.to<css::CSSFunctionValue>().customName() == String("-internal-system-font")) {
    return &v.to<css::CSSFunctionValue>();
  }
  return nullptr;
}
std::optional<SystemFont> systemFontOf(const CSSValue& v) {
  if (const auto* f = systemFontMarker(v); f && !f->items().empty() && f->items()[0]) return systemFontFor(keywordOf(*f->items()[0]));
  return std::nullopt;
}

FontFamilyList familyListOf(const CSSValue& v) {
  FontFamilyList out;
  if (auto system = systemFontOf(v)) {
    out.entries.push_back({String(system->family), FontFamilyEntry::Kind::Ident});
    return out;
  }
  auto add = [&out](const CSSValue& item) {
    switch (item.kind()) {
      case CSSValue::Kind::Keyword:
        out.entries.push_back({String::fromUtf8(css::keywordName(item.to<css::CSSKeywordValue>().keyword())),
                               FontFamilyEntry::Kind::Generic});
        break;
      case CSSValue::Kind::String:
        out.entries.push_back({item.to<css::CSSStringValue>().value(), FontFamilyEntry::Kind::Quoted});
        break;
      case CSSValue::Kind::CustomIdent:
        out.entries.push_back({item.to<css::CSSCustomIdentValue>().value().string(), FontFamilyEntry::Kind::Ident});
        break;
      default: break;
    }
  };
  if (const auto* l = asList(v)) {
    for (const auto& item : l->items()) {
      if (item) add(*item);
    }
  } else {
    add(v);
  }
  return out;
}

void setFamilyList(StyleResolverState& s, FontFamilyList list) {
  if (list.entries.empty()) list = initialFontFamilyList();
  s.style().setFontFamilyList(list);
  fb(s).setFamilyList(std::move(list));
}

}  // namespace

void applyValueFontFamily(StyleResolverState& s, const CSSValue& v) { setFamilyList(s, familyListOf(v)); }
void applyInitialFontFamily(StyleResolverState& s) { setFamilyList(s, initialFontFamilyList()); }
void applyInheritFontFamily(StyleResolverState& s) { setFamilyList(s, baseStyle(s).fontFamilyList()); }

// ===================================================================================================================
// font-size (CSS Fonts 4 §2.5)
// ===================================================================================================================

namespace {
void setSizeSpec(StyleResolverState& s, FontSizeSpec spec) {
  spec.zoom = s.style().effectiveZoom();
  s.style().setFontSizeInfo(FontBuilder::sizeInfoFor(spec, baseStyle(s).fontSizeInfo()));
  s.fontBuilder().setSize(spec);
}
}  // namespace

void applyValueFontSize(StyleResolverState& s, const CSSValue& v) {
  FontSizeSpec spec;
  const Keyword k = keywordOf(v);
  if (auto system = systemFontOf(v)) {
    spec.kind = FontSizeSpec::Kind::Length;
    spec.value = system->size * s.style().effectiveZoom();
  } else if (k == Keyword::Larger || k == Keyword::Smaller) {
    spec.kind = k == Keyword::Larger ? FontSizeSpec::Kind::Larger : FontSizeSpec::Kind::Smaller;
  } else if (k == Keyword::Math) {
    // MathML Core §3.1: font-size: math scales by 0.71 per level of math-depth relative to the parent.
    spec.kind = FontSizeSpec::Kind::Math;
    spec.mathDepthDelta = s.style().mathDepth() - baseStyle(s).mathDepth();
  } else if (k == Keyword::XxSmall || k == Keyword::XSmall || k == Keyword::Small || k == Keyword::Medium ||
             k == Keyword::Large || k == Keyword::XLarge || k == Keyword::XxLarge || k == Keyword::XxxLarge) {
    spec.kind = FontSizeSpec::Kind::Keyword;
    spec.keyword = k;
  } else if (isPercentage(v)) {
    spec.kind = FontSizeSpec::Kind::Percentage;
    spec.value = static_cast<float>(v.to<css::CSSNumericValue>().value());
  } else if (v.kind() == CSSValue::Kind::Calc && isFontRelative(v)) {
    // calc() with percentages or font-relative units resolves against the parent's size.
    Length l = convertLength(s, v);
    if (s.takeComputedValueInvalid()) return applyInheritFontSize(s);
    spec.kind = FontSizeSpec::Kind::Length;
    spec.value = std::max(0.0f, l.isSpecified() ? l.resolveFloat(parentFont(s).computedSize) : 0.0f);
    spec.fontRelative = true;
  } else if (auto px = lengthToPx(s, v)) {
    spec.kind = FontSizeSpec::Kind::Length;
    spec.value = static_cast<float>(std::max(0.0, *px));
    spec.fontRelative = isFontRelative(v);
  } else {
    return applyInheritFontSize(s);  // invalid at computed-value time: font-size is inherited (unset)
  }
  setSizeSpec(s, spec);
}
void applyInitialFontSize(StyleResolverState& s) {
  FontSizeSpec spec;
  spec.kind = FontSizeSpec::Kind::Keyword;
  spec.keyword = Keyword::Medium;
  setSizeSpec(s, spec);
}
void applyInheritFontSize(StyleResolverState& s) {
  FontSizeSpec spec;
  spec.kind = FontSizeSpec::Kind::Inherit;
  setSizeSpec(s, spec);
}

// ===================================================================================================================
// font-weight, font-style, font-width (CSS Fonts 4 §2.2-§2.4)
// ===================================================================================================================

namespace {
// Blink stores weights, widths and slopes as FontSelectionValue, quantized down to multiples of 0.25.
float quarter(double v) { return static_cast<float>(std::floor(v * 4) / 4); }

void setWeight(StyleResolverState& s, float w) {
  w = std::clamp(w, 1.0f, 1000.0f);
  s.style().setFontWeightValue(w);
  fb(s).setWeight(static_cast<int>(std::lround(w)));
}
}  // namespace

// CSS Fonts 4 §2.2: bolder/lighter relative to the inherited weight (table in §2.2.1).
void applyValueFontWeight(StyleResolverState& s, const CSSValue& v) {
  const float parent = baseStyle(s).fontWeightValue();
  switch (keywordOf(v)) {
    case Keyword::Normal: return setWeight(s, 400);
    case Keyword::Bold: return setWeight(s, 700);
    case Keyword::Bolder:
      return setWeight(s, parent < 350 ? 400 : parent < 550 ? 700 : std::max(parent, 900.0f));
    case Keyword::Lighter:
      return setWeight(s, parent < 100 ? parent : parent < 350 ? 100 : parent < 550 ? 100 : parent < 750 ? 400 : 700);
    default: break;
  }
  float w = convertNumber(s, v);
  if (s.takeComputedValueInvalid()) return applyInheritFontWeight(s);
  setWeight(s, quarter(w));
}
void applyInitialFontWeight(StyleResolverState& s) { setWeight(s, 400); }
void applyInheritFontWeight(StyleResolverState& s) { setWeight(s, baseStyle(s).fontWeightValue()); }

namespace {
void setStyle(StyleResolverState& s, fonts::FontStyle style, float angle, bool explicitAngle) {
  s.style().setObliqueAngleExplicit(explicitAngle);
  fb(s).setStyle(style, angle);
}
}  // namespace

// CSS Fonts 4 §2.4: normal | italic | oblique <angle [-90deg,90deg]>?; `oblique 0deg` is `normal` (Chrome).
void applyValueFontStyle(StyleResolverState& s, const CSSValue& v) {
  const Keyword k = keywordOf(v);
  if (k == Keyword::Normal) return setStyle(s, fonts::FontStyle::Normal, 0, false);
  if (k == Keyword::Italic) return setStyle(s, fonts::FontStyle::Italic, 14, false);
  if (k == Keyword::Oblique) return setStyle(s, fonts::FontStyle::Oblique, 14, false);
  if (const auto* l = asList(v); l && l->size() == 2 && l->items()[0] && l->items()[1] &&
                                 keywordOf(*l->items()[0]) == Keyword::Oblique) {
    double angle = convertAngle(s, *l->items()[1]);
    if (!s.takeComputedValueInvalid()) {
      float a = quarter(std::clamp(angle, -90.0, 90.0));
      if (a == 0) return setStyle(s, fonts::FontStyle::Normal, 0, false);
      return setStyle(s, fonts::FontStyle::Oblique, a, true);
    }
  }
  applyInheritFontStyle(s);
}
void applyInitialFontStyle(StyleResolverState& s) { setStyle(s, fonts::FontStyle::Normal, 0, false); }
void applyInheritFontStyle(StyleResolverState& s) {
  const fonts::FontDescription& p = parentFont(s);
  setStyle(s, p.style, p.obliqueAngle, baseStyle(s).obliqueAngleExplicit());
}

// CSS Fonts 4 §2.3: normal | <percentage [0,inf]> | width keywords (50% ... 200%).
void applyValueFontWidth(StyleResolverState& s, const CSSValue& v) {
  float width;
  switch (keywordOf(v)) {
    case Keyword::Normal: width = 100; break;
    case Keyword::UltraCondensed: width = 50; break;
    case Keyword::ExtraCondensed: width = 62.5f; break;
    case Keyword::Condensed: width = 75; break;
    case Keyword::SemiCondensed: width = 87.5f; break;
    case Keyword::SemiExpanded: width = 112.5f; break;
    case Keyword::Expanded: width = 125; break;
    case Keyword::ExtraExpanded: width = 150; break;
    case Keyword::UltraExpanded: width = 200; break;
    default: {
      Length l = convertLength(s, v);  // a percentage, or a calc() folded to one
      if (s.takeComputedValueInvalid() || !l.isPercent()) return applyInheritFontWidth(s);
      width = std::max(0.0f, l.value());
    }
  }
  fb(s).setWidth(width);
}
void applyInitialFontWidth(StyleResolverState& s) { fb(s).setWidth(100); }
void applyInheritFontWidth(StyleResolverState& s) { fb(s).setWidth(parentFont(s).width); }

// ===================================================================================================================
// font-variant-* (CSS Fonts 4 §6)
// ===================================================================================================================

namespace {

using Lig = fonts::FontVariantLigatures;
using Num = fonts::FontVariantNumeric;
using EA = fonts::FontVariantEastAsian;

fonts::FontVariantLigatures ligaturesOf(const CSSValue& v) {
  Lig l;
  const Keyword whole = keywordOf(v);
  if (whole == Keyword::Normal) return l;
  if (whole == Keyword::None) {
    l.common = l.discretionary = l.historical = l.contextual = Lig::State::Disabled;
    return l;
  }
  for (const CSSValue* i : itemsOf(v)) {
    switch (keywordOf(*i)) {
      case Keyword::CommonLigatures: l.common = Lig::State::Enabled; break;
      case Keyword::NoCommonLigatures: l.common = Lig::State::Disabled; break;
      case Keyword::DiscretionaryLigatures: l.discretionary = Lig::State::Enabled; break;
      case Keyword::NoDiscretionaryLigatures: l.discretionary = Lig::State::Disabled; break;
      case Keyword::HistoricalLigatures: l.historical = Lig::State::Enabled; break;
      case Keyword::NoHistoricalLigatures: l.historical = Lig::State::Disabled; break;
      case Keyword::Contextual: l.contextual = Lig::State::Enabled; break;
      case Keyword::NoContextual: l.contextual = Lig::State::Disabled; break;
      default: break;
    }
  }
  return l;
}

fonts::FontVariantNumeric numericOf(const CSSValue& v) {
  Num n;
  for (const CSSValue* i : itemsOf(v)) {
    switch (keywordOf(*i)) {
      case Keyword::LiningNums: n.figure = Num::Figure::Lining; break;
      case Keyword::OldstyleNums: n.figure = Num::Figure::Oldstyle; break;
      case Keyword::ProportionalNums: n.spacing = Num::Spacing::Proportional; break;
      case Keyword::TabularNums: n.spacing = Num::Spacing::Tabular; break;
      case Keyword::DiagonalFractions: n.fraction = Num::Fraction::Diagonal; break;
      case Keyword::StackedFractions: n.fraction = Num::Fraction::Stacked; break;
      case Keyword::Ordinal: n.ordinal = true; break;
      case Keyword::SlashedZero: n.slashedZero = true; break;
      default: break;
    }
  }
  return n;
}

fonts::FontVariantEastAsian eastAsianOf(const CSSValue& v) {
  EA e;
  for (const CSSValue* i : itemsOf(v)) {
    switch (keywordOf(*i)) {
      case Keyword::Jis78: e.variant = EA::Variant::Jis78; break;
      case Keyword::Jis83: e.variant = EA::Variant::Jis83; break;
      case Keyword::Jis90: e.variant = EA::Variant::Jis90; break;
      case Keyword::Jis04: e.variant = EA::Variant::Jis04; break;
      case Keyword::Simplified: e.variant = EA::Variant::Simplified; break;
      case Keyword::Traditional: e.variant = EA::Variant::Traditional; break;
      case Keyword::FullWidth: e.width = EA::Width::FullWidth; break;
      case Keyword::ProportionalWidth: e.width = EA::Width::ProportionalWidth; break;
      case Keyword::Ruby: e.ruby = true; break;
      default: break;
    }
  }
  return e;
}

fonts::FontVariantCaps capsOf(const CSSValue& v) {
  using C = fonts::FontVariantCaps;
  switch (keywordOf(v)) {
    case Keyword::SmallCaps: return C::SmallCaps;
    case Keyword::AllSmallCaps: return C::AllSmallCaps;
    case Keyword::PetiteCaps: return C::PetiteCaps;
    case Keyword::AllPetiteCaps: return C::AllPetiteCaps;
    case Keyword::Unicase: return C::Unicase;
    case Keyword::TitlingCaps: return C::TitlingCaps;
    default: return C::Normal;
  }
}

}  // namespace

#define WEB_FONT_VARIANT_APPLIERS(Pid, Setter, Parse, Field)                                         \
  void applyValue##Pid(StyleResolverState& s, const CSSValue& v) { fb(s).Setter(Parse(v)); }        \
  void applyInitial##Pid(StyleResolverState& s) { fb(s).Setter(initialFontDescription().Field); }    \
  void applyInherit##Pid(StyleResolverState& s) { fb(s).Setter(parentFont(s).Field); }

WEB_FONT_VARIANT_APPLIERS(FontVariantLigatures, setVariantLigatures, ligaturesOf, variantLigatures)
WEB_FONT_VARIANT_APPLIERS(FontVariantNumeric, setVariantNumeric, numericOf, variantNumeric)
WEB_FONT_VARIANT_APPLIERS(FontVariantEastAsian, setVariantEastAsian, eastAsianOf, variantEastAsian)
WEB_FONT_VARIANT_APPLIERS(FontVariantCaps, setVariantCaps, capsOf, variantCaps)

void applyValueFontVariantPosition(StyleResolverState& s, const CSSValue& v) {
  const Keyword k = keywordOf(v);
  fb(s).setVariantPosition(k == Keyword::Sub     ? fonts::FontVariantPosition::Sub
                           : k == Keyword::Super ? fonts::FontVariantPosition::Super
                                                 : fonts::FontVariantPosition::Normal);
}
void applyInitialFontVariantPosition(StyleResolverState& s) { fb(s).setVariantPosition(fonts::FontVariantPosition::Normal); }
void applyInheritFontVariantPosition(StyleResolverState& s) { fb(s).setVariantPosition(parentFont(s).variantPosition); }

void applyValueFontVariantEmoji(StyleResolverState& s, const CSSValue& v) {
  const Keyword k = keywordOf(v);
  fb(s).setVariantEmoji(k == Keyword::Text      ? fonts::FontVariantEmoji::Text
                        : k == Keyword::Emoji   ? fonts::FontVariantEmoji::Emoji
                        : k == Keyword::Unicode ? fonts::FontVariantEmoji::Unicode
                                                : fonts::FontVariantEmoji::Normal);
}
void applyInitialFontVariantEmoji(StyleResolverState& s) { fb(s).setVariantEmoji(fonts::FontVariantEmoji::Normal); }
void applyInheritFontVariantEmoji(StyleResolverState& s) { fb(s).setVariantEmoji(parentFont(s).variantEmoji); }

// font-variant-alternates: the specified value (a list of keywords and functions) is kept for serialization; the
// description gets `historical-forms` (hist). The functional values name @font-feature-values entries, which
// resolve to numbers where a font is chosen; the style module has no @font-feature-values lookup yet, so the
// numeric alternates stay empty (the fonts module then applies no stylistic selection).
namespace {
void setAlternates(StyleResolverState& s, RefPtr<const CSSValue> spec, bool historical) {
  s.style().setFontAlternatesSpec(StyleValueRef(spec));
  fonts::FontVariantAlternates a;
  a.historicalForms = historical;
  fb(s).setVariantAlternates(std::move(a));
}
}  // namespace
void applyValueFontVariantAlternates(StyleResolverState& s, const CSSValue& v) {
  bool historical = false;
  for (const CSSValue* i : itemsOf(v)) historical |= keywordOf(*i) == Keyword::HistoricalForms;
  setAlternates(s, keywordOf(v) == Keyword::Normal ? nullptr : RefPtr<const CSSValue>(&v), historical);
}
void applyInitialFontVariantAlternates(StyleResolverState& s) { setAlternates(s, nullptr, false); }
void applyInheritFontVariantAlternates(StyleResolverState& s) {
  setAlternates(s, baseStyle(s).fontAlternatesSpec().ref(), parentFont(s).variantAlternates.historicalForms);
}

// ===================================================================================================================
// font-feature-settings, font-variation-settings (CSS Fonts 4 §7)
// ===================================================================================================================

namespace {

// A four-character tag from a <string> (parsed by the property parser: printable ASCII only).
uint32_t tagOf(const String& t) {
  uint32_t tag = 0;
  for (size_t i = 0; i < 4; ++i) tag = (tag << 8) | (i < t.length() ? static_cast<uint32_t>(t[i] & 0xFF) : ' ');
  return tag;
}

// Items are [<string> <value>?] entries in a comma list (the value is omitted when it is the default 1).
std::vector<std::pair<const CSSValue*, const CSSValue*>> tagPairs(const CSSValue& v) {
  std::vector<std::pair<const CSSValue*, const CSSValue*>> out;
  const auto* list = asList(v);
  if (!list || list->separator() != css::CSSValueList::Separator::Comma) return out;
  for (const auto& item : list->items()) {
    if (!item) continue;
    if (item->kind() == CSSValue::Kind::String) {
      out.push_back({item.get(), nullptr});
    } else if (const auto* pair = asList(*item); pair && pair->size() == 2 && pair->items()[0] && pair->items()[1]) {
      out.push_back({pair->items()[0].get(), pair->items()[1].get()});
    }
  }
  return out;
}

}  // namespace

void applyValueFontFeatureSettings(StyleResolverState& s, const CSSValue& v) {
  std::vector<fonts::Feature> features;
  for (auto [tag, value] : tagPairs(v)) {
    if (tag->kind() != CSSValue::Kind::String) continue;
    int n = value ? convertInteger(s, *value) : 1;
    if (s.takeComputedValueInvalid()) continue;
    features.push_back({tagOf(tag->to<css::CSSStringValue>().value()), static_cast<uint32_t>(n)});
  }
  fb(s).setFeatureSettings(std::move(features));
}
void applyInitialFontFeatureSettings(StyleResolverState& s) { fb(s).setFeatureSettings({}); }
void applyInheritFontFeatureSettings(StyleResolverState& s) { fb(s).setFeatureSettings(parentFont(s).featureSettings); }

void applyValueFontVariationSettings(StyleResolverState& s, const CSSValue& v) {
  std::vector<std::pair<uint32_t, float>> axes;
  for (auto [tag, value] : tagPairs(v)) {
    if (tag->kind() != CSSValue::Kind::String) continue;
    float n = convertNumber(s, *value);
    if (s.takeComputedValueInvalid()) continue;
    axes.push_back({tagOf(tag->to<css::CSSStringValue>().value()), n});
  }
  fb(s).setVariationSettings(std::move(axes));
}
void applyInitialFontVariationSettings(StyleResolverState& s) { fb(s).setVariationSettings({}); }
void applyInheritFontVariationSettings(StyleResolverState& s) { fb(s).setVariationSettings(parentFont(s).variations); }

// ===================================================================================================================
// font-kerning, font-optical-sizing, font-palette, font-size-adjust, font-synthesis-*, font-language-override
// ===================================================================================================================

void applyValueFontKerning(StyleResolverState& s, const CSSValue& v) {
  const Keyword k = keywordOf(v);
  fb(s).setKerning(k == Keyword::Normal ? fonts::FontKerning::Normal
                   : k == Keyword::None ? fonts::FontKerning::None
                                        : fonts::FontKerning::Auto);
}
void applyInitialFontKerning(StyleResolverState& s) { fb(s).setKerning(fonts::FontKerning::Auto); }
void applyInheritFontKerning(StyleResolverState& s) { fb(s).setKerning(parentFont(s).kerning); }

void applyValueFontOpticalSizing(StyleResolverState& s, const CSSValue& v) { fb(s).setOpticalSizing(keywordOf(v) != Keyword::None); }
void applyInitialFontOpticalSizing(StyleResolverState& s) { fb(s).setOpticalSizing(true); }
void applyInheritFontOpticalSizing(StyleResolverState& s) {
  fb(s).setOpticalSizing(parentFont(s).opticalSizing == fonts::FontOpticalSizing::Auto);
}

namespace {
void setPalette(StyleResolverState& s, RefPtr<const CSSValue> spec) {
  s.style().setFontPaletteSpec(StyleValueRef(spec));
  String name;
  if (spec) {
    if (spec->kind() == CSSValue::Kind::Keyword) name = String::fromUtf8(css::keywordName(keywordOf(*spec)));
    else if (spec->kind() == CSSValue::Kind::CustomIdent) name = spec->to<css::CSSCustomIdentValue>().value().string();
    else name = spec->cssText();  // palette-mix(): the fonts module treats an unknown name as `normal`
  }
  fb(s).setPalette(AtomicString(name));
}
}  // namespace
void applyValueFontPalette(StyleResolverState& s, const CSSValue& v) {
  setPalette(s, keywordOf(v) == Keyword::Normal ? nullptr : RefPtr<const CSSValue>(&v));
}
void applyInitialFontPalette(StyleResolverState& s) { setPalette(s, nullptr); }
void applyInheritFontPalette(StyleResolverState& s) { setPalette(s, baseStyle(s).fontPaletteSpec().ref()); }

// font-size-adjust: `none`, a number (the ex-height ratio), `from-font`, or a metric and a number / from-font.
// The computed value keeps the specified metric; the description carries the ex-height number.
namespace {
void setSizeAdjust(StyleResolverState& s, RefPtr<const CSSValue> spec, std::optional<float> number) {
  s.style().setFontSizeAdjustSpec(StyleValueRef(spec));
  fb(s).setSizeAdjust(number);
}
}  // namespace
void applyValueFontSizeAdjust(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::None) return setSizeAdjust(s, nullptr, std::nullopt);
  std::optional<float> number;
  const CSSValue* amount = &v;
  Keyword metric = Keyword::ExHeight;
  if (const auto* l = asList(v); l && l->size() == 2 && l->items()[0] && l->items()[1]) {
    metric = keywordOf(*l->items()[0]);
    amount = l->items()[1].get();
  }
  RefPtr<const CSSValue> computed;
  if (keywordOf(*amount) == Keyword::FromFont) {
    computed = kw(Keyword::FromFont);
  } else {
    float n = convertNumber(s, *amount);
    if (s.takeComputedValueInvalid()) return applyInheritFontSizeAdjust(s);
    computed = css::CSSNumericValue::create(n, css::Unit::Number);
    if (metric == Keyword::ExHeight) number = n;
  }
  if (metric != Keyword::ExHeight) {
    computed = css::CSSValueList::create(css::CSSValueList::Separator::Space, {kw(metric), computed});
  }
  setSizeAdjust(s, computed, number);
}
void applyInitialFontSizeAdjust(StyleResolverState& s) { setSizeAdjust(s, nullptr, std::nullopt); }
void applyInheritFontSizeAdjust(StyleResolverState& s) {
  setSizeAdjust(s, baseStyle(s).fontSizeAdjustSpec().ref(), parentFont(s).fontSizeAdjust);
}

// CSS Fonts 4 §5.5 font-synthesis-*: each longhand edits one bit of the (otherwise inherited) synthesis set.
#define WEB_SYNTHESIS_APPLIERS(Pid, Setter, field)                                                           \
  void applyValue##Pid(StyleResolverState& s, const CSSValue& v) { fb(s).Setter(keywordOf(v) != Keyword::None); } \
  void applyInitial##Pid(StyleResolverState& s) { fb(s).Setter(true); }                                       \
  void applyInherit##Pid(StyleResolverState& s) { fb(s).Setter(parentFont(s).field); }

WEB_SYNTHESIS_APPLIERS(FontSynthesisWeight, setSynthesisWeight, synthesizeBold)
WEB_SYNTHESIS_APPLIERS(FontSynthesisStyle, setSynthesisStyle, synthesizeItalic)
WEB_SYNTHESIS_APPLIERS(FontSynthesisSmallCaps, setSynthesisSmallCaps, synthesisSmallCaps)
WEB_SYNTHESIS_APPLIERS(FontSynthesisPosition, setSynthesisPosition, synthesisPosition)

// font-language-override: normal | <string>; the tag selects the OpenType language system (CSS Fonts 4 §6.? ).
namespace {
void setLanguageOverride(StyleResolverState& s, const String& v) { s.style().setFontLanguageOverride(v); }
}  // namespace
void applyValueFontLanguageOverride(StyleResolverState& s, const CSSValue& v) {
  if (v.kind() == CSSValue::Kind::String) return setLanguageOverride(s, v.to<css::CSSStringValue>().value());
  setLanguageOverride(s, String());
}
void applyInitialFontLanguageOverride(StyleResolverState& s) { setLanguageOverride(s, String()); }
void applyInheritFontLanguageOverride(StyleResolverState& s) { setLanguageOverride(s, baseStyle(s).fontLanguageOverride()); }

// text-rendering (SVG 2 / CSS Fonts): auto | optimizeSpeed | optimizeLegibility | geometricPrecision.
void applyValueTextRendering(StyleResolverState& s, const CSSValue& v) {
  switch (keywordOf(v)) {
    case Keyword::Optimizespeed: fb(s).setTextRendering(fonts::TextRendering::OptimizeSpeed); break;
    case Keyword::Optimizelegibility: fb(s).setTextRendering(fonts::TextRendering::OptimizeLegibility); break;
    case Keyword::Geometricprecision: fb(s).setTextRendering(fonts::TextRendering::GeometricPrecision); break;
    default: fb(s).setTextRendering(fonts::TextRendering::Auto); break;
  }
}
void applyInitialTextRendering(StyleResolverState& s) { fb(s).setTextRendering(fonts::TextRendering::Auto); }
void applyInheritTextRendering(StyleResolverState& s) { fb(s).setTextRendering(parentFont(s).textRendering); }

// -webkit-locale: auto | <string>; lang attributes reach it through presentational hints.
void applyValueWebkitLocale(StyleResolverState& s, const CSSValue& v) {
  String locale = v.kind() == CSSValue::Kind::String ? v.to<css::CSSStringValue>().value() : String();
  s.style().setWebkitLocale(locale);
  fb(s).setLocale(locale);
}
void applyInitialWebkitLocale(StyleResolverState& s) {
  s.style().setWebkitLocale(String());
  fb(s).setLocale(String());
}
void applyInheritWebkitLocale(StyleResolverState& s) {
  s.style().setWebkitLocale(baseStyle(s).webkitLocale());
  fb(s).setLocale(parentFont(s).locale);
}

// ===================================================================================================================
// color (CSS Color 4 §4.4)
// ===================================================================================================================

// currentcolor as the value of `color` means the inherited color; computed colors are absolute (a color-mix() or
// relative color over currentcolor resolves against the inherited color, keeping its computed form).
void applyValueColor(StyleResolverState& s, const CSSValue& v) {
  const StyleColor inherited = baseStyle(s).color();
  const gfx::Color inheritedPaint = inherited.resolve(gfx::Color::black());
  StyleColor c = convertColor(s, v);
  if (s.takeComputedValueInvalid()) return s.style().setColor(inherited);  // unset: color is inherited
  if (c.isCurrentColor()) return s.style().setColor(inherited);
  if (c.isUnresolved()) {
    css::ColorResolveContext ctx;
    ctx.currentColor = inheritedPaint;
    const CSSValue& mix = c.unresolved()->value();
    if (mix.kind() == CSSValue::Kind::Color) {
      css::CSSColor computed = css::computeColor(mix.to<css::CSSColorValue>().color(), ctx);
      gfx::Color paint = css::resolveColor(computed, ctx);
      if (computed.space == gfx::CssColorSpace::Srgb && computed.legacySyntax && !computed.noneMask) {
        return s.style().setColor(StyleColor::absolute(paint));
      }
      return s.style().setColor(StyleColor::absolute(paint, css::CSSColorValue::create(computed)));
    }
    return s.style().setColor(StyleColor::absolute(c.resolve(inheritedPaint)));
  }
  s.style().setColor(c);
}

// ===================================================================================================================
// line-height, spacing, indentation, alignment
// ===================================================================================================================

// CSS Inline 3 §4.3 line-height: normal | <number> | <length-percentage>. Following Blink, a <number> is stored as a
// Percent-typed Length (number x 100, inherited as the number) and percentages compute to px against font-size.
void applyValueLineHeight(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::Normal) return s.style().setLineHeight(Length::keyword(Length::Type::Normal));
  if (v.kind() == CSSValue::Kind::Numeric && isNumber(v)) {
    const double n = v.to<css::CSSNumericValue>().value();
    return s.style().setLineHeight(Length::percent(static_cast<float>(std::max(0.0, n) * 100)));
  }
  if (v.kind() == CSSValue::Kind::Calc && v.to<css::CSSCalcValue>().type().isNumber()) {
    float n = convertNumber(s, v);
    return s.style().setLineHeight(Length::percent(std::max(0.0f, n) * 100));
  }
  Length l = convertLength(s, v);
  if (s.takeComputedValueInvalid() || !l.isSpecified()) {
    return s.style().setLineHeight(baseStyle(s).lineHeight());
  }
  s.style().setLineHeight(Length::fixed(std::max(0.0f, l.resolveFloat(s.style().fontDescription().computedSize))));
}

// CSS Text 4 §6.3: letter-spacing: normal | <length-percentage>; `normal` and 0 are the same computed value.
void applyValueLetterSpacing(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::Normal) return s.style().setLetterSpacing(Length::fixed(0));
  Length l = convertLength(s, v);
  if (s.takeComputedValueInvalid()) return s.style().setLetterSpacing(baseStyle(s).letterSpacing());
  s.style().setLetterSpacing(l);
}
void applyValueWordSpacing(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::Normal) return s.style().setWordSpacing(Length::fixed(0));
  Length l = convertLength(s, v);
  if (s.takeComputedValueInvalid()) return s.style().setWordSpacing(baseStyle(s).wordSpacing());
  s.style().setWordSpacing(l);
}

// CSS Text 3 §9.1: the parser gives [length, hanging?, each-line?] (or the bare length).
void applyValueTextIndent(StyleResolverState& s, const CSSValue& v) {
  TextIndent t;
  bool haveLength = false;
  for (const CSSValue* i : itemsOf(v)) {
    const Keyword k = keywordOf(*i);
    if (k == Keyword::Hanging) t.hanging = true;
    else if (k == Keyword::EachLine) t.eachLine = true;
    else {
      t.length = convertLength(s, *i);
      haveLength = true;
    }
  }
  if (!haveLength || s.takeComputedValueInvalid()) t = baseStyle(s).textIndent();
  s.style().setTextIndent(t);
}

// CSS Text 3 §6.2 tab-size.
void applyValueTabSize(StyleResolverState& s, const CSSValue& v) {
  TabSize t;
  if (isNumber(v) || (v.kind() == CSSValue::Kind::Calc && v.to<css::CSSCalcValue>().type().isNumber())) {
    t.value = std::max(0.0f, convertNumber(s, v));
  } else if (auto px = lengthToPx(s, v)) {
    t.value = static_cast<float>(std::max(0.0, *px));
    t.isLength = true;
  } else {
    return s.style().setTabSize(baseStyle(s).tabSize());
  }
  s.style().setTabSize(t);
}

// CSS Text 3 §6.1 text-align, with Blink's -webkit-match-parent / -webkit-auto (legacy, parsed as idents).
void applyValueTextAlignAll(StyleResolverState& s, const CSSValue& v) {
  const ComputedStyle& parent = baseStyle(s);
  if (v.kind() == CSSValue::Kind::CustomIdent) {  // -webkit-match-parent
    ETextAlign p = parent.textAlign();
    if (p == ETextAlign::Start) p = parent.writingDirection().isLtr() ? ETextAlign::Left : ETextAlign::Right;
    else if (p == ETextAlign::End) p = parent.writingDirection().isLtr() ? ETextAlign::Right : ETextAlign::Left;
    return s.style().setTextAlign(p);
  }
  const Keyword k = keywordOf(v);
  if (k == Keyword::WebkitAuto) return s.style().setTextAlign(ETextAlign::Start);
  if (auto e = enumFromKeyword<ETextAlign>(k)) {
    if (*e == ETextAlign::MatchParent) {
      ETextAlign p = parent.textAlign();
      if (p == ETextAlign::Start) p = parent.writingDirection().isLtr() ? ETextAlign::Left : ETextAlign::Right;
      else if (p == ETextAlign::End) p = parent.writingDirection().isLtr() ? ETextAlign::Right : ETextAlign::Left;
      return s.style().setTextAlign(p);
    }
    return s.style().setTextAlign(*e);
  }
  s.style().setTextAlign(parent.textAlign());
}

// CSS Text 4 §7.1 hyphenate-character: auto | <string>; auto is the null atom.
void applyValueHyphenateCharacter(StyleResolverState& s, const CSSValue& v) {
  if (v.kind() == CSSValue::Kind::String) return s.style().setHyphenateCharacter(AtomicString(v.to<css::CSSStringValue>().value()));
  s.style().setHyphenateCharacter(AtomicString());
}

// CSS Text 4 §7.2: [auto | <integer [1,inf]>]{1,3} -> total, before, after (0 = auto).
void applyValueHyphenateLimitChars(StyleResolverState& s, const CSSValue& v) {
  HyphenateLimitChars h;
  int* slots[3] = {&h.total, &h.before, &h.after};
  size_t n = 0;
  for (const CSSValue* i : itemsOf(v)) {
    if (n >= 3) break;
    if (keywordOf(*i) == Keyword::Auto) *slots[n] = 0;
    else *slots[n] = std::max(1, convertInteger(s, *i));
    ++n;
  }
  s.style().setHyphenateLimitChars(h);
}

// CSS Size Adjust 1 §2: auto | none | <percentage>; `none` computes to 100%.
void applyValueTextSizeAdjust(StyleResolverState& s, const CSSValue& v) {
  const Keyword k = keywordOf(v);
  if (k == Keyword::Auto) return s.style().setTextSizeAdjust(Length::autoLength());
  if (k == Keyword::None) return s.style().setTextSizeAdjust(Length::percent(100));
  Length l = convertLength(s, v);
  if (s.takeComputedValueInvalid() || !l.isPercent()) {
    return s.style().setTextSizeAdjust(l.isSpecified() ? Length::percent(l.resolveFloat(100)) : Length::autoLength());
  }
  s.style().setTextSizeAdjust(Length::percent(std::max(0.0f, l.value())));
}

// ===================================================================================================================
// Text decoration and emphasis (CSS Text Decoration 3/4)
// ===================================================================================================================

void applyValueTextDecorationLine(StyleResolverState& s, const CSSValue& v) {
  uint8_t bits = 0;
  for (const CSSValue* i : itemsOf(v)) {
    switch (keywordOf(*i)) {
      case Keyword::Underline: bits |= AppliedTextDecoration::kUnderline; break;
      case Keyword::Overline: bits |= AppliedTextDecoration::kOverline; break;
      case Keyword::LineThrough: bits |= AppliedTextDecoration::kLineThrough; break;
      case Keyword::Blink: bits |= AppliedTextDecoration::kBlink; break;
      case Keyword::SpellingError: bits |= AppliedTextDecoration::kSpellingError; break;
      case Keyword::GrammarError: bits |= AppliedTextDecoration::kGrammarError; break;
      default: break;
    }
  }
  s.style().setTextDecorationLine(bits);
}

void applyValueTextDecorationThickness(StyleResolverState& s, const CSSValue& v) {
  TextDecorationThickness t;
  const Keyword k = keywordOf(v);
  if (k == Keyword::FromFont) {
    t.kind = TextDecorationThickness::Kind::FromFont;
  } else if (k != Keyword::Auto) {
    t.kind = TextDecorationThickness::Kind::Length;
    t.length = convertLength(s, v);
    if (s.takeComputedValueInvalid()) t = TextDecorationThickness();
  }
  s.style().setTextDecorationThickness(t);
}

void applyValueTextUnderlinePosition(StyleResolverState& s, const CSSValue& v) {
  TextUnderlinePosition p;
  for (const CSSValue* i : itemsOf(v)) {
    switch (keywordOf(*i)) {
      case Keyword::FromFont: p.fromFont = true; break;
      case Keyword::Under: p.under = true; break;
      case Keyword::Left: p.left = true; break;
      case Keyword::Right: p.right = true; break;
      default: break;
    }
  }
  s.style().setTextUnderlinePosition(p);
}

void applyValueTextShadow(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::None) return s.style().setTextShadow(TextShadowList());
  std::vector<TextShadow> shadows;
  const auto* list = asList(v);
  if (!list) return s.style().setTextShadow(baseStyle(s).textShadow());
  for (const auto& entry : list->items()) {
    if (!entry) continue;
    TextShadow sh;
    int lengths = 0;
    float vals[3] = {0, 0, 0};
    for (const CSSValue* part : itemsOf(*entry)) {
      if (part->kind() == CSSValue::Kind::Color || keywordOf(*part) == Keyword::Currentcolor || part->kind() == CSSValue::Kind::Keyword) {
        sh.color = convertColor(s, *part);
      } else if (lengths < 3) {
        auto px = lengthToPx(s, *part);
        vals[lengths++] = px ? static_cast<float>(*px) : 0.0f;
      }
    }
    sh.x = vals[0];
    sh.y = vals[1];
    sh.blur = std::max(0.0f, vals[2]);
    shadows.push_back(sh);
  }
  if (s.takeComputedValueInvalid()) shadows.clear();
  s.style().setTextShadow(TextShadowList(std::move(shadows)));
}

// text-emphasis-style: [filled | open]? shape? | none | <string>; a bare fill gets the default mark (dot, or sesame in
// vertical writing modes), as Blink picks at computed-value time.
void applyValueTextEmphasisStyle(StyleResolverState& s, const CSSValue& v) {
  TextEmphasisStyle t;
  if (v.kind() == CSSValue::Kind::String) {
    t.mark = TextEmphasisStyle::Mark::Custom;
    t.custom = v.to<css::CSSStringValue>().value();
    return s.style().setTextEmphasisStyle(t);
  }
  using M = TextEmphasisStyle::Mark;
  bool haveShape = false;
  for (const CSSValue* i : itemsOf(v)) {
    switch (keywordOf(*i)) {
      case Keyword::Open: t.open = true; break;
      case Keyword::Filled: t.open = false; break;
      case Keyword::Dot: t.mark = M::Dot; haveShape = true; break;
      case Keyword::Circle: t.mark = M::Circle; haveShape = true; break;
      case Keyword::DoubleCircle: t.mark = M::DoubleCircle; haveShape = true; break;
      case Keyword::Triangle: t.mark = M::Triangle; haveShape = true; break;
      case Keyword::Sesame: t.mark = M::Sesame; haveShape = true; break;
      default: break;
    }
  }
  const bool anyFill = itemsOf(v).size() >= 1 && (keywordOf(*itemsOf(v)[0]) == Keyword::Open || keywordOf(*itemsOf(v)[0]) == Keyword::Filled);
  if (!haveShape && anyFill) t.mark = s.style().style().isHorizontalWritingMode() ? M::Dot : M::Sesame;
  s.style().setTextEmphasisStyle(t);
}

void applyValueTextEmphasisPosition(StyleResolverState& s, const CSSValue& v) {
  TextEmphasisPosition p;
  for (const CSSValue* i : itemsOf(v)) {
    switch (keywordOf(*i)) {
      case Keyword::Under: p.under = true; break;
      case Keyword::Left: p.left = true; break;
      default: break;
    }
  }
  s.style().setTextEmphasisPosition(p);
}

// -webkit-text-stroke-width: <line-width>; the keywords are 1/3/5 of Chrome's 2.4px divisor (thin 0.416667px).
void applyValueWebkitTextStrokeWidth(StyleResolverState& s, const CSSValue& v) {
  const double zoom = s.lengthConversion().zoom();
  switch (keywordOf(v)) {
    case Keyword::Thin: return s.style().setWebkitTextStrokeWidth(static_cast<float>(5.0 / 12 * 1 * zoom));
    case Keyword::Medium: return s.style().setWebkitTextStrokeWidth(static_cast<float>(5.0 / 12 * 3 * zoom));
    case Keyword::Thick: return s.style().setWebkitTextStrokeWidth(static_cast<float>(5.0 / 12 * 5 * zoom));
    default: break;
  }
  if (auto px = lengthToPx(s, v)) return s.style().setWebkitTextStrokeWidth(static_cast<float>(std::max(0.0, *px)));
  s.style().setWebkitTextStrokeWidth(baseStyle(s).webkitTextStrokeWidth());
}

// ===================================================================================================================
// Inline layout properties: baseline-shift, text-box-edge, -webkit-line-clamp, initial-letter, math-depth
// ===================================================================================================================

// baseline-shift: sub | super | <length-percentage> (`baseline` is 0px); stored as the computed value.
void applyValueBaselineShift(StyleResolverState& s, const CSSValue& v) {
  const Keyword k = keywordOf(v);
  if (k == Keyword::Sub || k == Keyword::Super || k == Keyword::Top || k == Keyword::Bottom || k == Keyword::Center) {
    return s.style().setBaselineShift(StyleValueRef::keyword(k));
  }
  if (k == Keyword::Baseline) return s.style().setBaselineShift(StyleValueRef::px(0));
  Length l = convertLength(s, v);
  if (s.takeComputedValueInvalid()) return s.style().setBaselineShift(StyleValueRef::px(0));
  if (l.isFixed()) return s.style().setBaselineShift(StyleValueRef::px(l.value() / std::max(1.0f, s.style().effectiveZoom())));
  s.style().setBaselineShift(StyleValueRef(computeGenericValue(s, v)));
}

void applyValueTextBoxEdge(StyleResolverState& s, const CSSValue& v) {
  using E = TextBoxEdge::Edge;
  TextBoxEdge t;
  if (keywordOf(v) != Keyword::Auto) {
    auto edge = [](Keyword k) {
      switch (k) {
        case Keyword::Text: return E::Text;
        case Keyword::Cap: return E::Cap;
        case Keyword::Ex: return E::Ex;
        case Keyword::Alphabetic: return E::Alphabetic;
        default: return E::Auto;
      }
    };
    auto items = itemsOf(v);
    t.over = edge(keywordOf(*items[0]));
    t.under = items.size() > 1 ? edge(keywordOf(*items[1])) : (t.over == E::Text ? E::Text : E::Alphabetic);
  }
  s.style().setTextBoxEdge(t);
}

void applyValueWebkitLineClamp(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::None) return s.style().setLineClamp(0);
  int n = convertInteger(s, v);
  s.style().setLineClamp(s.takeComputedValueInvalid() ? 0 : std::max(1, n));
}

void applyValueInitialLetter(StyleResolverState& s, const CSSValue& v) {
  InitialLetter t;
  if (keywordOf(v) != Keyword::Normal) {
    auto items = itemsOf(v);
    t.size = std::max(1.0f, convertNumber(s, *items[0]));
    if (items.size() > 1) {
      const Keyword k = keywordOf(*items[1]);
      if (k == Keyword::Drop) t.mode = InitialLetter::Mode::Drop;
      else if (k == Keyword::Raise) t.mode = InitialLetter::Mode::Raise;
      else t.sink = std::max(1, convertInteger(s, *items[1]));
    }
    if (s.takeComputedValueInvalid()) t = InitialLetter();
  }
  s.style().setInitialLetter(t);
}

// MathML Core §3.1.1 math-depth: <integer> | add(<integer>) | auto-add, clamped to Blink's 16-bit range.
void applyValueMathDepth(StyleResolverState& s, const CSSValue& v) {
  const ComputedStyle& parent = baseStyle(s);
  int depth;
  if (keywordOf(v) == Keyword::AutoAdd) {
    depth = parent.mathDepth() + (parent.mathStyle() == EMathStyle::Compact ? 1 : 0);
  } else if (v.kind() == CSSValue::Kind::Function) {
    const auto& fn = v.to<css::CSSFunctionValue>();
    int n = fn.items().empty() || !fn.items()[0] ? 0 : convertInteger(s, *fn.items()[0]);
    depth = parent.mathDepth() + n;
  } else {
    depth = convertInteger(s, v);
  }
  if (s.takeComputedValueInvalid()) depth = parent.mathDepth();
  s.style().setMathDepth(std::clamp(depth, -32768, 32767));
}

}  // namespace web::style::builder
