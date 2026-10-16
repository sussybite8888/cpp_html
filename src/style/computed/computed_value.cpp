// Computed-value dispatch (CSSOM §9, docs/design/style.md §5). Created by w0-style; later owned by style-cascade.
#include "style/computed/computed_value.h"

#include <unordered_map>

#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_value.h"

namespace web::style {

namespace {
ResolvedValueProvider* gResolvedValueProvider = nullptr;
}

void setResolvedValueProvider(ResolvedValueProvider* p) { gResolvedValueProvider = p; }
ResolvedValueProvider* resolvedValueProvider() { return gResolvedValueProvider; }

RefPtr<const css::CSSValue> computedKeyword(css::Keyword k) { return css::CSSKeywordValue::get(k); }

RefPtr<const css::CSSValue> computedPixels(float px, const ComputedValueContext& ctx) {
  // CSSOM §9: resolved lengths are in CSS px of the unzoomed style.
  return css::CSSNumericValue::create(px / (ctx.zoom > 0 ? ctx.zoom : 1), css::Unit::Px);
}

RefPtr<const css::CSSValue> computedLength(const Length& l, const ComputedValueContext& ctx) {
  switch (l.type()) {
    case Length::Type::Fixed: return computedPixels(l.value(), ctx);
    case Length::Type::Percent: return css::CSSNumericValue::create(l.value(), css::Unit::Percentage);
    case Length::Type::Calculated: {
      const CalculationValue& c = l.calculation();
      if (c.hasExpression()) return css::CSSCalcValue::create(RefPtr<const css::CalcNode>(&c.expression()), c.range());
      auto sum = css::CalcNode::create(css::CalcOp::Sum, {css::CalcNode::leaf(c.pixels(), css::Unit::Px),
                                                          css::CalcNode::leaf(c.percent(), css::Unit::Percentage)});
      return css::CSSCalcValue::create(std::move(sum), c.range());
    }
    case Length::Type::Auto: return computedKeyword(css::Keyword::Auto);
    case Length::Type::MinContent: return computedKeyword(css::Keyword::MinContent);
    case Length::Type::MaxContent: return computedKeyword(css::Keyword::MaxContent);
    case Length::Type::FitContent: return computedKeyword(css::Keyword::FitContent);
    case Length::Type::Stretch: return computedKeyword(css::Keyword::WebkitFillAvailable);  // Chrome's spelling
    case Length::Type::Content: return computedKeyword(css::Keyword::Content);
    case Length::Type::None: return computedKeyword(css::Keyword::None);
    case Length::Type::Normal: return computedKeyword(css::Keyword::Normal);
    case Length::Type::MinIntrinsic:
    case Length::Type::CalcSize: return computedKeyword(css::Keyword::Auto);  // props-box-display serializes these
  }
  return computedKeyword(css::Keyword::Auto);
}

RefPtr<const css::CSSValue> computedLengthSize(const LengthSize& s, const ComputedValueContext& ctx) {
  return css::CSSPairValue::create(computedLength(s.width, ctx), computedLength(s.height, ctx));
}

RefPtr<const css::CSSValue> computedNumber(float v) { return css::CSSNumericValue::create(v, css::Unit::Number); }
RefPtr<const css::CSSValue> computedInteger(int v) { return css::CSSNumericValue::create(v, css::Unit::Integer); }
RefPtr<const css::CSSValue> computedIntegerOrAuto(std::optional<int> v) {
  return v ? computedInteger(*v) : computedKeyword(css::Keyword::Auto);
}
RefPtr<const css::CSSValue> computedTime(double s) { return css::CSSNumericValue::create(s, css::Unit::S); }
RefPtr<const css::CSSValue> computedAngle(double d) { return css::CSSNumericValue::create(d, css::Unit::Deg); }

// CSSOM §9: the resolved value of a color property is its used value (currentcolor and mixes resolved).
RefPtr<const css::CSSValue> computedColor(const StyleColor& c, const ComputedStyle& style) {
  gfx::Color current = style.color().resolve(gfx::Color::black());
  return css::CSSColorValue::create(css::CSSColor::fromSrgb(c.resolve(current)));
}

RefPtr<const css::CSSValue> computedImage(const StyleImage* image) {
  if (!image) return computedKeyword(css::Keyword::None);
  auto v = image->computedValue();
  return v ? v : computedKeyword(css::Keyword::None);
}

RefPtr<const css::CSSValue> computedCustomIdent(const AtomicString& v) { return css::CSSCustomIdentValue::create(v); }
RefPtr<const css::CSSValue> computedString(const String& v) { return css::CSSStringValue::create(v); }
RefPtr<const css::CSSValue> computedStoredValue(const StyleValueRef& v) {
  return v.get() ? v.ref() : computedKeyword(css::Keyword::None);
}

RefPtr<const css::CSSValue> initialGenericValue(css::PropertyId id) {
  static auto* cache = new std::unordered_map<uint16_t, RefPtr<const css::CSSValue>>();
  auto it = cache->find(static_cast<uint16_t>(id));
  if (it != cache->end()) return it->second;
  RefPtr<const css::CSSValue> value;
  if (const char* initial = css::propertyMeta(id).initial) {
    RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(String::fromUtf8(initial).view());
    css::ParserContext ctx;
    ctx.mode = css::ParserMode::UserAgent;
    value = css::parseLonghandValue(id, tokens->range(), ctx);
  }
  (*cache)[static_cast<uint16_t>(id)] = value;
  return value;
}

#include "generated/style/computed_value_generated.inc"

RefPtr<const css::CSSValue> computedValueForProperty(css::PropertyId id, const ComputedStyle& style,
                                                     const ComputedValueContext& ctx) {
  if (auto v = generatedComputedValue(id, style, ctx)) return v;
  if (const css::CSSValue* v = style.genericValue(id)) return RefPtr<const css::CSSValue>(v);
  return initialGenericValue(id);
}

}  // namespace web::style
