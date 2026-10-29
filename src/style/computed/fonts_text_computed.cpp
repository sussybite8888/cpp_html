// Computed-value serializers of the font/text group (CSS Fonts 4, CSS Text 3/4, CSS Text Decoration 3/4, CSSOM §9) in
// the forms Chrome 156 prints. Created by w0-style with the seed fields; owned by props-fonts-text.
#include <algorithm>
#include <cmath>
#include <map>

#include "css/om/serialize.h"
#include "css/values/color_value.h"
#include "style/computed/computed_value.h"
#include "style/types/fonts.h"
#include "style/types/text.h"

namespace web::style {

namespace {

using css::CSSValue;
using css::Keyword;
using Sep = css::CSSValueList::Separator;

RefPtr<const CSSValue> kw(Keyword k) { return css::CSSKeywordValue::get(k); }
RefPtr<const CSSValue> spaceList(css::CSSValueVector items) {
  if (items.size() == 1) return items[0];
  return css::CSSValueList::create(Sep::Space, std::move(items));
}

}  // namespace

// --- fonts ---------------------------------------------------------------------------------------------------------

// CSSOM §6.7.2 as Blink: generic families and names that are one identifier serialize bare, others quoted. A quoted
// generic name stays quoted (it is a family name, not the keyword). Chrome on macOS reports BlinkMacSystemFont as
// the quoted system-ui.
RefPtr<const CSSValue> computedValueFontFamily(const ComputedStyle& style, const ComputedValueContext&) {
  css::CSSValueVector items;
  for (const FontFamilyEntry& f : style.fontFamilyList().entries) {
    if (f.kind == FontFamilyEntry::Kind::Generic) {
      items.push_back(css::CSSCustomIdentValue::create(AtomicString(f.name)));
    } else if (f.name == String("BlinkMacSystemFont")) {
      items.push_back(css::CSSStringValue::create(String("system-ui")));
    } else if (isPlainIdentifier(f.name) && !isGenericFamilyKeyword(f.name)) {
      items.push_back(css::CSSCustomIdentValue::create(AtomicString(f.name)));
    } else {
      items.push_back(css::CSSStringValue::create(f.name));
    }
  }
  return css::CSSValueList::create(Sep::Comma, std::move(items));
}

RefPtr<const CSSValue> computedValueFontSize(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return computedPixels(style.fontDescription().computedSize, ctx);
}

RefPtr<const CSSValue> computedValueFontWeight(const ComputedStyle& style, const ComputedValueContext&) {
  return computedNumber(style.fontWeightValue());
}

// CSS Fonts 4 §2.4: `oblique` alone for the default angle without an explicit one, else `oblique <angle>`.
RefPtr<const CSSValue> computedValueFontStyle(const ComputedStyle& style, const ComputedValueContext&) {
  const fonts::FontDescription& d = style.fontDescription();
  switch (d.style) {
    case fonts::FontStyle::Normal: return kw(Keyword::Normal);
    case fonts::FontStyle::Italic: return kw(Keyword::Italic);
    case fonts::FontStyle::Oblique: break;
  }
  if (!style.obliqueAngleExplicit()) return kw(Keyword::Oblique);
  return css::CSSValueList::create(Sep::Space, {kw(Keyword::Oblique), computedAngle(d.obliqueAngle)});
}

RefPtr<const CSSValue> computedValueFontWidth(const ComputedStyle& style, const ComputedValueContext&) {
  return css::CSSNumericValue::create(style.fontDescription().width, css::Unit::Percentage);
}

RefPtr<const CSSValue> computedValueFontVariantLigatures(const ComputedStyle& style, const ComputedValueContext&) {
  using S = fonts::FontVariantLigatures::State;
  const auto& l = style.fontDescription().variantLigatures;
  if (l.common == S::Normal && l.discretionary == S::Normal && l.historical == S::Normal && l.contextual == S::Normal) {
    return kw(Keyword::Normal);
  }
  if (l.common == S::Disabled && l.discretionary == S::Disabled && l.historical == S::Disabled && l.contextual == S::Disabled) {
    return kw(Keyword::None);
  }
  css::CSSValueVector items;
  auto add = [&](S state, Keyword on, Keyword off) {
    if (state == S::Enabled) items.push_back(kw(on));
    else if (state == S::Disabled) items.push_back(kw(off));
  };
  add(l.common, Keyword::CommonLigatures, Keyword::NoCommonLigatures);
  add(l.discretionary, Keyword::DiscretionaryLigatures, Keyword::NoDiscretionaryLigatures);
  add(l.historical, Keyword::HistoricalLigatures, Keyword::NoHistoricalLigatures);
  add(l.contextual, Keyword::Contextual, Keyword::NoContextual);
  return spaceList(std::move(items));
}

RefPtr<const CSSValue> computedValueFontVariantCaps(const ComputedStyle& style, const ComputedValueContext&) {
  using C = fonts::FontVariantCaps;
  switch (style.fontDescription().variantCaps) {
    case C::SmallCaps: return kw(Keyword::SmallCaps);
    case C::AllSmallCaps: return kw(Keyword::AllSmallCaps);
    case C::PetiteCaps: return kw(Keyword::PetiteCaps);
    case C::AllPetiteCaps: return kw(Keyword::AllPetiteCaps);
    case C::Unicase: return kw(Keyword::Unicase);
    case C::TitlingCaps: return kw(Keyword::TitlingCaps);
    case C::Normal: break;
  }
  return kw(Keyword::Normal);
}

RefPtr<const CSSValue> computedValueFontVariantNumeric(const ComputedStyle& style, const ComputedValueContext&) {
  using N = fonts::FontVariantNumeric;
  const N& n = style.fontDescription().variantNumeric;
  css::CSSValueVector items;
  if (n.figure == N::Figure::Lining) items.push_back(kw(Keyword::LiningNums));
  if (n.figure == N::Figure::Oldstyle) items.push_back(kw(Keyword::OldstyleNums));
  if (n.spacing == N::Spacing::Proportional) items.push_back(kw(Keyword::ProportionalNums));
  if (n.spacing == N::Spacing::Tabular) items.push_back(kw(Keyword::TabularNums));
  if (n.fraction == N::Fraction::Diagonal) items.push_back(kw(Keyword::DiagonalFractions));
  if (n.fraction == N::Fraction::Stacked) items.push_back(kw(Keyword::StackedFractions));
  if (n.ordinal) items.push_back(kw(Keyword::Ordinal));
  if (n.slashedZero) items.push_back(kw(Keyword::SlashedZero));
  if (items.empty()) return kw(Keyword::Normal);
  return spaceList(std::move(items));
}

RefPtr<const CSSValue> computedValueFontVariantEastAsian(const ComputedStyle& style, const ComputedValueContext&) {
  using E = fonts::FontVariantEastAsian;
  const E& e = style.fontDescription().variantEastAsian;
  css::CSSValueVector items;
  switch (e.variant) {
    case E::Variant::Jis78: items.push_back(kw(Keyword::Jis78)); break;
    case E::Variant::Jis83: items.push_back(kw(Keyword::Jis83)); break;
    case E::Variant::Jis90: items.push_back(kw(Keyword::Jis90)); break;
    case E::Variant::Jis04: items.push_back(kw(Keyword::Jis04)); break;
    case E::Variant::Simplified: items.push_back(kw(Keyword::Simplified)); break;
    case E::Variant::Traditional: items.push_back(kw(Keyword::Traditional)); break;
    case E::Variant::Normal: break;
  }
  if (e.width == E::Width::FullWidth) items.push_back(kw(Keyword::FullWidth));
  if (e.width == E::Width::ProportionalWidth) items.push_back(kw(Keyword::ProportionalWidth));
  if (e.ruby) items.push_back(kw(Keyword::Ruby));
  if (items.empty()) return kw(Keyword::Normal);
  return spaceList(std::move(items));
}

RefPtr<const CSSValue> computedValueFontVariantPosition(const ComputedStyle& style, const ComputedValueContext&) {
  switch (style.fontDescription().variantPosition) {
    case fonts::FontVariantPosition::Sub: return kw(Keyword::Sub);
    case fonts::FontVariantPosition::Super: return kw(Keyword::Super);
    default: return kw(Keyword::Normal);
  }
}

RefPtr<const CSSValue> computedValueFontVariantEmoji(const ComputedStyle& style, const ComputedValueContext&) {
  switch (style.fontDescription().variantEmoji) {
    case fonts::FontVariantEmoji::Text: return kw(Keyword::Text);
    case fonts::FontVariantEmoji::Emoji: return kw(Keyword::Emoji);
    case fonts::FontVariantEmoji::Unicode: return kw(Keyword::Unicode);
    default: return kw(Keyword::Normal);
  }
}

// Chrome's computed order: stylistic, historical-forms, swash, ornaments, annotation, styleset, character-variant.
RefPtr<const CSSValue> computedValueFontVariantAlternates(const ComputedStyle& style, const ComputedValueContext&) {
  const CSSValue* spec = style.fontAlternatesSpec().get();
  if (!spec) return kw(Keyword::Normal);
  std::vector<const CSSValue*> parts;
  if (spec->kind() == CSSValue::Kind::List) {
    for (const auto& i : spec->to<css::CSSValueList>().items()) {
      if (i) parts.push_back(i.get());
    }
  } else {
    parts.push_back(spec);
  }
  auto rank = [](const CSSValue* v) {
    if (v->kind() == CSSValue::Kind::Keyword) return 1;  // historical-forms
    switch (v->to<css::CSSFunctionValue>().name()) {
      case css::FunctionName::Stylistic: return 0;
      case css::FunctionName::Swash: return 2;
      case css::FunctionName::Ornaments: return 3;
      case css::FunctionName::Annotation: return 4;
      case css::FunctionName::Styleset: return 5;
      default: return 6;
    }
  };
  std::stable_sort(parts.begin(), parts.end(), [&](const CSSValue* a, const CSSValue* b) { return rank(a) < rank(b); });
  css::CSSValueVector items;
  for (const CSSValue* p : parts) items.push_back(RefPtr<const CSSValue>(p));
  return spaceList(std::move(items));
}

namespace {
String tagString(uint32_t tag) {
  StringBuilder b;
  for (int shift = 24; shift >= 0; shift -= 8) b.append(static_cast<char16_t>((tag >> shift) & 0xFF));
  return b.toString();
}
}  // namespace

// Features sorted by tag, a later setting of the same tag replacing the earlier (Blink keeps a tag-ordered map); the
// value 1 is not printed, and the value prints through a float (so 2147483647 reads 2.14748e+09).
RefPtr<const CSSValue> computedValueFontFeatureSettings(const ComputedStyle& style, const ComputedValueContext&) {
  const auto& features = style.fontDescription().featureSettings;
  if (features.empty()) return kw(Keyword::Normal);
  std::map<uint32_t, uint32_t> sorted;
  for (const auto& f : features) sorted[f.tag] = f.value;
  css::CSSValueVector items;
  for (const auto& [tag, value] : sorted) {
    css::CSSValueVector pair{css::CSSStringValue::create(tagString(tag))};
    if (value != 1) pair.push_back(css::CSSNumericValue::create(static_cast<float>(static_cast<int32_t>(value)), css::Unit::Number));
    items.push_back(spaceList(std::move(pair)));
  }
  return css::CSSValueList::create(Sep::Comma, std::move(items));
}

RefPtr<const CSSValue> computedValueFontVariationSettings(const ComputedStyle& style, const ComputedValueContext&) {
  const auto& axes = style.fontDescription().variations;
  if (axes.empty()) return kw(Keyword::Normal);
  std::map<uint32_t, float> sorted;
  for (const auto& a : axes) sorted[a.first] = a.second;
  css::CSSValueVector items;
  for (const auto& [tag, value] : sorted) {
    items.push_back(css::CSSValueList::create(
        Sep::Space, {css::CSSStringValue::create(tagString(tag)), css::CSSNumericValue::create(value, css::Unit::Number)}));
  }
  return css::CSSValueList::create(Sep::Comma, std::move(items));
}

RefPtr<const CSSValue> computedValueFontKerning(const ComputedStyle& style, const ComputedValueContext&) {
  switch (style.fontDescription().kerning) {
    case fonts::FontKerning::Normal: return kw(Keyword::Normal);
    case fonts::FontKerning::None: return kw(Keyword::None);
    default: return kw(Keyword::Auto);
  }
}

RefPtr<const CSSValue> computedValueFontOpticalSizing(const ComputedStyle& style, const ComputedValueContext&) {
  return kw(style.fontDescription().opticalSizing == fonts::FontOpticalSizing::None ? Keyword::None : Keyword::Auto);
}

RefPtr<const CSSValue> computedValueFontPalette(const ComputedStyle& style, const ComputedValueContext&) {
  const CSSValue* spec = style.fontPaletteSpec().get();
  return spec ? RefPtr<const CSSValue>(spec) : kw(Keyword::Normal);
}

// font-size-adjust: `from-font` computes to the font's own ratio (the primary font's metric over its size).
RefPtr<const CSSValue> computedValueFontSizeAdjust(const ComputedStyle& style, const ComputedValueContext&) {
  const CSSValue* spec = style.fontSizeAdjustSpec().get();
  if (!spec) return kw(Keyword::None);
  auto resolveMetric = [&style](Keyword metric) -> RefPtr<const CSSValue> {
    const fonts::ScaledMetrics& m = style.primaryFontMetrics();
    const float size = style.fontDescription().computedSize;
    float v = 0;
    switch (metric) {
      case Keyword::CapHeight: v = m.capHeight; break;
      case Keyword::ChWidth: v = m.zeroAdvance; break;
      case Keyword::IcWidth: case Keyword::IcHeight: v = m.ideographicAdvance; break;
      default: v = m.xHeight; break;
    }
    return css::CSSNumericValue::create(size > 0 ? v / size : 0, css::Unit::Number);
  };
  if (spec->isKeyword(Keyword::FromFont)) return resolveMetric(Keyword::ExHeight);
  if (spec->kind() == CSSValue::Kind::List) {
    const auto& l = spec->to<css::CSSValueList>();
    if (l.size() == 2 && l.items()[1] && l.items()[1]->isKeyword(Keyword::FromFont)) {
      return css::CSSValueList::create(Sep::Space, {l.items()[0], resolveMetric(l.items()[0]->to<css::CSSKeywordValue>().keyword())});
    }
  }
  return RefPtr<const CSSValue>(spec);
}

#define WEB_SYNTHESIS_COMPUTED(Pid, field) \
  RefPtr<const CSSValue> computedValue##Pid(const ComputedStyle& style, const ComputedValueContext&) { \
    return kw(style.fontDescription().field ? Keyword::Auto : Keyword::None);                          \
  }
WEB_SYNTHESIS_COMPUTED(FontSynthesisWeight, synthesizeBold)
WEB_SYNTHESIS_COMPUTED(FontSynthesisStyle, synthesizeItalic)
WEB_SYNTHESIS_COMPUTED(FontSynthesisSmallCaps, synthesisSmallCaps)
WEB_SYNTHESIS_COMPUTED(FontSynthesisPosition, synthesisPosition)

RefPtr<const CSSValue> computedValueFontLanguageOverride(const ComputedStyle& style, const ComputedValueContext&) {
  const String& v = style.fontLanguageOverride();
  return v.isNull() ? kw(Keyword::Normal) : RefPtr<const CSSValue>(css::CSSStringValue::create(v));
}

// text-rendering prints its keywords as written in the (lowercased) keyword table, as Chrome 156 does.
RefPtr<const CSSValue> computedValueTextRendering(const ComputedStyle& style, const ComputedValueContext&) {
  switch (style.fontDescription().textRendering) {
    case fonts::TextRendering::OptimizeSpeed: return kw(Keyword::Optimizespeed);
    case fonts::TextRendering::OptimizeLegibility: return kw(Keyword::Optimizelegibility);
    case fonts::TextRendering::GeometricPrecision: return kw(Keyword::Geometricprecision);
    default: return kw(Keyword::Auto);
  }
}

RefPtr<const CSSValue> computedValueWebkitLocale(const ComputedStyle& style, const ComputedValueContext&) {
  const String& v = style.webkitLocale();
  return v.isNull() ? kw(Keyword::Auto) : RefPtr<const CSSValue>(css::CSSStringValue::create(v));
}

// --- color, line-height, spacing -------------------------------------------------------------------------------------

RefPtr<const CSSValue> computedValueColor(const ComputedStyle& style, const ComputedValueContext&) {
  return computedColor(style.color(), style);
}

// CSSOM §9: line-height resolves to px for numbers and lengths (Chrome), `normal` stays.
RefPtr<const CSSValue> computedValueLineHeight(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const Length& l = style.lineHeight();
  if (l.isPercent()) return computedPixels(style.fontDescription().computedSize * l.value() / 100, ctx);
  if (l.isFixed()) return computedPixels(l.value(), ctx);
  return kw(Keyword::Normal);
}

// letter-spacing prints `normal` for 0; word-spacing always prints a length.
RefPtr<const CSSValue> computedValueLetterSpacing(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const Length& l = style.letterSpacing();
  if (l.isFixed() && l.value() == 0) return kw(Keyword::Normal);
  return computedLength(l, ctx);
}
RefPtr<const CSSValue> computedValueWordSpacing(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return computedLength(style.wordSpacing(), ctx);
}

RefPtr<const CSSValue> computedValueTextIndent(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const TextIndent& t = style.textIndent();
  css::CSSValueVector items{computedLength(t.length, ctx)};
  if (t.hanging) items.push_back(kw(Keyword::Hanging));
  if (t.eachLine) items.push_back(kw(Keyword::EachLine));
  return spaceList(std::move(items));
}

RefPtr<const CSSValue> computedValueTabSize(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const TabSize& t = style.tabSize();
  return t.isLength ? computedPixels(t.value, ctx) : computedNumber(t.value);
}

RefPtr<const CSSValue> computedValueTextAlignAll(const ComputedStyle& style, const ComputedValueContext&) {
  return kw(keywordFor(style.textAlign()));
}

RefPtr<const CSSValue> computedValueHyphenateCharacter(const ComputedStyle& style, const ComputedValueContext&) {
  const AtomicString& c = style.hyphenateCharacter();
  return c.isNull() ? kw(Keyword::Auto) : RefPtr<const CSSValue>(css::CSSStringValue::create(c.string()));
}

// total [before [after]]: trailing `auto`s are dropped (`5 auto` reads `5`), all auto is `auto`.
RefPtr<const CSSValue> computedValueHyphenateLimitChars(const ComputedStyle& style, const ComputedValueContext&) {
  const HyphenateLimitChars& h = style.hyphenateLimitChars();
  const int v[3] = {h.total, h.before, h.after};
  int count = 3;
  while (count > 0 && v[count - 1] == 0) --count;
  if (count == 0) return kw(Keyword::Auto);
  css::CSSValueVector items;
  for (int i = 0; i < count; ++i) {
    items.push_back(v[i] == 0 ? kw(Keyword::Auto) : RefPtr<const CSSValue>(css::CSSNumericValue::create(v[i], css::Unit::Integer)));
  }
  return spaceList(std::move(items));
}

RefPtr<const CSSValue> computedValueTextSizeAdjust(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return computedLength(style.textSizeAdjust(), ctx);
}

// --- decoration, emphasis, shadow, stroke --------------------------------------------------------------------------

RefPtr<const CSSValue> computedValueTextDecorationLine(const ComputedStyle& style, const ComputedValueContext&) {
  const uint8_t bits = style.textDecorationLine();
  if (!bits) return kw(Keyword::None);
  css::CSSValueVector items;
  const std::pair<uint8_t, Keyword> order[] = {{AppliedTextDecoration::kUnderline, Keyword::Underline},
                                                {AppliedTextDecoration::kOverline, Keyword::Overline},
                                                {AppliedTextDecoration::kLineThrough, Keyword::LineThrough},
                                                {AppliedTextDecoration::kBlink, Keyword::Blink},
                                                {AppliedTextDecoration::kSpellingError, Keyword::SpellingError},
                                                {AppliedTextDecoration::kGrammarError, Keyword::GrammarError}};
  for (const auto& [bit, keyword] : order) {
    if (bits & bit) items.push_back(kw(keyword));
  }
  return spaceList(std::move(items));
}

RefPtr<const CSSValue> computedValueTextDecorationThickness(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const TextDecorationThickness& t = style.textDecorationThickness();
  switch (t.kind) {
    case TextDecorationThickness::Kind::FromFont: return kw(Keyword::FromFont);
    case TextDecorationThickness::Kind::Length: return computedLength(t.length, ctx);
    default: return kw(Keyword::Auto);
  }
}

RefPtr<const CSSValue> computedValueTextUnderlinePosition(const ComputedStyle& style, const ComputedValueContext&) {
  const TextUnderlinePosition& p = style.textUnderlinePosition();
  css::CSSValueVector items;
  if (p.fromFont) items.push_back(kw(Keyword::FromFont));
  if (p.under) items.push_back(kw(Keyword::Under));
  if (p.left) items.push_back(kw(Keyword::Left));
  if (p.right) items.push_back(kw(Keyword::Right));
  if (items.empty()) return kw(Keyword::Auto);
  return spaceList(std::move(items));
}

RefPtr<const CSSValue> computedValueTextShadow(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const TextShadowList& list = style.textShadow();
  if (list.empty()) return kw(Keyword::None);
  css::CSSValueVector items;
  for (const TextShadow& s : list.shadows()) {
    items.push_back(css::CSSValueList::create(Sep::Space, {computedColor(s.color, style), computedPixels(s.x, ctx),
                                                           computedPixels(s.y, ctx), computedPixels(s.blur, ctx)}));
  }
  return css::CSSValueList::create(Sep::Comma, std::move(items));
}

RefPtr<const CSSValue> computedValueTextEmphasisStyle(const ComputedStyle& style, const ComputedValueContext&) {
  using M = TextEmphasisStyle::Mark;
  const TextEmphasisStyle& t = style.textEmphasisStyle();
  if (t.mark == M::None) return kw(Keyword::None);
  if (t.mark == M::Custom) return css::CSSStringValue::create(t.custom);
  css::CSSValueVector items;
  if (t.open) items.push_back(kw(Keyword::Open));
  switch (t.mark) {
    case M::Dot: items.push_back(kw(Keyword::Dot)); break;
    case M::Circle: items.push_back(kw(Keyword::Circle)); break;
    case M::DoubleCircle: items.push_back(kw(Keyword::DoubleCircle)); break;
    case M::Triangle: items.push_back(kw(Keyword::Triangle)); break;
    default: items.push_back(kw(Keyword::Sesame)); break;
  }
  return spaceList(std::move(items));
}

// text-emphasis-position: `right` is the default side and is not printed.
RefPtr<const CSSValue> computedValueTextEmphasisPosition(const ComputedStyle& style, const ComputedValueContext&) {
  const TextEmphasisPosition& p = style.textEmphasisPosition();
  css::CSSValueVector items{kw(p.under ? Keyword::Under : Keyword::Over)};
  if (p.left) items.push_back(kw(Keyword::Left));
  return spaceList(std::move(items));
}

RefPtr<const CSSValue> computedValueWebkitTextStrokeWidth(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return computedPixels(style.webkitTextStrokeWidth(), ctx);
}

// --- inline layout ---------------------------------------------------------------------------------------------------

RefPtr<const CSSValue> computedValueBaselineShift(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const CSSValue* v = style.baselineShift().get();
  if (!v) return computedPixels(0, ctx);
  return RefPtr<const CSSValue>(v);
}

RefPtr<const CSSValue> computedValueTextBoxEdge(const ComputedStyle& style, const ComputedValueContext&) {
  using E = TextBoxEdge::Edge;
  const TextBoxEdge& t = style.textBoxEdge();
  if (t.over == E::Auto) return kw(Keyword::Auto);
  auto word = [](E e) {
    switch (e) {
      case E::Cap: return Keyword::Cap;
      case E::Ex: return Keyword::Ex;
      case E::Alphabetic: return Keyword::Alphabetic;
      default: return Keyword::Text;
    }
  };
  if (t.over == E::Text && t.under == E::Text) return kw(Keyword::Text);
  return css::CSSValueList::create(Sep::Space, {kw(word(t.over)), kw(word(t.under))});
}

RefPtr<const CSSValue> computedValueWebkitLineClamp(const ComputedStyle& style, const ComputedValueContext&) {
  return style.lineClamp() > 0 ? computedInteger(style.lineClamp()) : kw(Keyword::None);
}

RefPtr<const CSSValue> computedValueInitialLetter(const ComputedStyle& style, const ComputedValueContext&) {
  const InitialLetter& t = style.initialLetter();
  if (t.size == 0) return kw(Keyword::Normal);
  css::CSSValueVector items{computedNumber(t.size)};
  if (t.mode == InitialLetter::Mode::Drop) items.push_back(kw(Keyword::Drop));
  else if (t.mode == InitialLetter::Mode::Raise) items.push_back(kw(Keyword::Raise));
  else if (t.sink > 0) items.push_back(computedInteger(t.sink));
  return spaceList(std::move(items));
}

RefPtr<const CSSValue> computedValueMathDepth(const ComputedStyle& style, const ComputedValueContext&) {
  return computedInteger(style.mathDepth());
}

}  // namespace web::style
