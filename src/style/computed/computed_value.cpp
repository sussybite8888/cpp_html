// Computed-value dispatch (CSSOM §9, docs/design/style.md §5). Created by w0-style; owned by style-cascade.
#include "style/computed/computed_value.h"

#include <cstring>
#include <unordered_map>

#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_value.h"
#include "css/values/image_value.h"
#include "style/builder/converters.h"

namespace web::style {

namespace {
ResolvedValueProvider* gResolvedValueProvider = nullptr;

#include "generated/style/computed_enumeration.inc"

// The getComputedStyle form of the `color` property itself (the base of currentcolor).
css::CSSColor colorOf(const ComputedStyle& style) {
  const StyleColor& c = style.color();
  if (const css::CSSValue* form = c.computedForm(); form && form->kind() == css::CSSValue::Kind::Color) {
    return form->to<css::CSSColorValue>().color();
  }
  return css::CSSColor::fromSrgb(c.resolve(gfx::Color::black()));
}

}  // namespace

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
      RefPtr<const css::CalcNode> root;
      if (c.hasExpression()) {
        root = RefPtr<const css::CalcNode>(&c.expression());
      } else {
        root = css::CalcNode::create(css::CalcOp::Sum, {css::CalcNode::leaf(c.pixels(), css::Unit::Px),
                                                        css::CalcNode::leaf(c.percent(), css::Unit::Percentage)});
      }
      if (ctx.zoom != 1 && ctx.zoom > 0) {
        RefPtr<const css::CSSValue> unzoomed = resolvedGenericValue(*css::CSSCalcValue::create(root, c.range()),
                                                                    *ComputedStyle::initialStyle(), ctx.zoom);
        if (unzoomed) return unzoomed;
      }
      return css::CSSCalcValue::create(std::move(root), c.range());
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

RefPtr<const css::CSSValue> computedColor(const StyleColor& c, const ComputedStyle& style) {
  if (c.isAbsolute()) {
    if (const css::CSSValue* form = c.computedForm()) return RefPtr<const css::CSSValue>(form);
    return css::CSSColorValue::create(css::CSSColor::fromSrgb(c.absoluteColor()));
  }
  if (c.isCurrentColor()) return css::CSSColorValue::create(colorOf(style));
  // CSS Color 5 §3: a mix with currentcolor resolves against the element's color, in the mix's space.
  const UnresolvedColor* mix = c.unresolved();
  if (!mix || mix->value().kind() != css::CSSValue::Kind::Color) return css::CSSColorValue::create(colorOf(style));
  css::ColorResolveContext ctx;
  ctx.currentColor = style.color().resolve(gfx::Color::black());
  return css::CSSColorValue::create(css::computeColor(mix->value().to<css::CSSColorValue>().color(), ctx));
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

namespace {

// CSS Color 4 §4.4: an initial value's colors compute like any other (named colors become rgb()); currentcolor and
// the colors that depend on it stay for serialization time.
RefPtr<const css::CSSValue> computeInitialColors(const RefPtr<const css::CSSValue>& v, int depth = 0) {
  if (!v || depth > 8) return v;
  if (v->kind() == css::CSSValue::Kind::Color) {
    const css::CSSColor& c = v->to<css::CSSColorValue>().color();
    if (css::colorDependsOnContext(c) && c.form != css::CSSColor::Form::System) return v;
    return css::CSSColorValue::create(css::computeColor(c, css::ColorResolveContext()));
  }
  if (v->kind() == css::CSSValue::Kind::List) {
    const auto& list = v->to<css::CSSValueList>();
    css::CSSValueVector items;
    bool changed = false;
    for (const auto& item : list.items()) {
      items.push_back(computeInitialColors(item, depth + 1));
      changed |= items.back() != item;
    }
    return changed ? css::CSSValueList::create(list.separator(), std::move(items)) : v;
  }
  return v;
}

}  // namespace

RefPtr<const css::CSSValue> initialGenericValue(css::PropertyId id) {
  static auto* cache = new std::unordered_map<uint16_t, RefPtr<const css::CSSValue>>();
  auto it = cache->find(static_cast<uint16_t>(id));
  if (it != cache->end()) return it->second;
  css::ParserContext ctx;
  ctx.mode = css::ParserMode::UserAgent;
  auto parse = [&](const char* text) -> RefPtr<const css::CSSValue> {
    if (!text || !*text) return nullptr;
    RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(String::fromUtf8(text).view());
    RefPtr<const css::CSSValue> v = css::parseLonghandValue(id, tokens->range(), ctx);
    if (v && (v->kind() == css::CSSValue::Kind::Unparsed || v->kind() == css::CSSValue::Kind::CSSWide)) return nullptr;
    return v;
  };
  RefPtr<const css::CSSValue> value = parse(css::propertyMeta(id).initial);
  if (!value) {
    // The registry's initial text is prose ("depends on user agent"): Chrome's computed initial value.
    std::string_view name = css::propertyName(id);
    for (size_t i = 0; i < kComputedEnumerationCount; ++i) {
      if (name != kComputedEnumeration[i]) continue;
      value = parse(kChromeInitialValues[i]);
      if (!value && kChromeInitialValues[i][0]) {
        RefPtr<const css::TokenizedText> t = css::TokenizedText::tokenize(String::fromUtf8(kChromeInitialValues[i]).view());
        value = css::CSSUnparsedValue::create(t, t->range(), false, url::URL());
      }
      break;
    }
  }
  value = computeInitialColors(builder::computeLineWidthKeywords(id, value, 1));
  (*cache)[static_cast<uint16_t>(id)] = value;
  return value;
}

namespace {

RefPtr<const css::CalcNode> unzoomCalc(const css::CalcNode& n, float zoom, bool& changed) {
  if (n.op() == css::CalcOp::Leaf) {
    if (n.unit() == css::Unit::Px) {
      changed = true;
      return css::CalcNode::leaf(n.value() / zoom, css::Unit::Px);
    }
    return RefPtr<const css::CalcNode>(&n);
  }
  std::vector<RefPtr<const css::CalcNode>> children;
  for (const auto& c : n.children()) children.push_back(c ? unzoomCalc(*c, zoom, changed) : nullptr);
  return css::CalcNode::create(n.op(), std::move(children), n.rounding(), n.extra());
}

bool colorNeedsResolution(const css::CSSColor& c) {
  return c.form != css::CSSColor::Form::Absolute;
}

}  // namespace

RefPtr<const css::CSSValue> resolvedGenericValue(const css::CSSValue& v, const ComputedStyle& style, float zoom) {
  switch (v.kind()) {
    case css::CSSValue::Kind::Keyword:
      if (v.isKeyword(css::Keyword::Currentcolor)) return css::CSSColorValue::create(colorOf(style));
      return RefPtr<const css::CSSValue>(&v);
    case css::CSSValue::Kind::Color: {
      const css::CSSColor& c = v.to<css::CSSColorValue>().color();
      if (!colorNeedsResolution(c)) return RefPtr<const css::CSSValue>(&v);
      css::ColorResolveContext ctx;
      ctx.currentColor = style.color().resolve(gfx::Color::black());
      return css::CSSColorValue::create(css::computeColor(c, ctx));
    }
    case css::CSSValue::Kind::Numeric: {
      const auto& n = v.to<css::CSSNumericValue>();
      if (zoom != 1 && zoom > 0 && n.unit() == css::Unit::Px) return css::CSSNumericValue::create(n.value() / zoom, css::Unit::Px);
      return RefPtr<const css::CSSValue>(&v);
    }
    case css::CSSValue::Kind::Calc: {
      if (zoom == 1 || !(zoom > 0)) return RefPtr<const css::CSSValue>(&v);
      const auto& calc = v.to<css::CSSCalcValue>();
      bool changed = false;
      RefPtr<const css::CalcNode> root = unzoomCalc(calc.root(), zoom, changed);
      return changed ? css::CSSCalcValue::create(root, calc.range()) : RefPtr<const css::CSSValue>(&v);
    }
    case css::CSSValue::Kind::List: {
      const auto& list = v.to<css::CSSValueList>();
      css::CSSValueVector items;
      bool changed = false;
      for (const auto& item : list.items()) {
        items.push_back(item ? resolvedGenericValue(*item, style, zoom) : nullptr);
        changed |= items.back().get() != item.get();
      }
      return changed ? css::CSSValueList::create(list.separator(), std::move(items)) : RefPtr<const css::CSSValue>(&v);
    }
    case css::CSSValue::Kind::Function: {
      const auto& fn = v.to<css::CSSFunctionValue>();
      css::CSSValueVector items;
      bool changed = false;
      for (const auto& item : fn.items()) {
        items.push_back(item ? resolvedGenericValue(*item, style, zoom) : nullptr);
        changed |= items.back().get() != item.get();
      }
      if (!changed) return RefPtr<const css::CSSValue>(&v);
      if (fn.name() == css::FunctionName::Unknown) {
        return css::CSSFunctionValue::createNamed(fn.customName(), std::move(items), fn.separator());
      }
      return css::CSSFunctionValue::create(fn.name(), std::move(items), fn.separator());
    }
    case css::CSSValue::Kind::Pair: {
      const auto& p = v.to<css::CSSPairValue>();
      auto a = resolvedGenericValue(p.first(), style, zoom);
      auto b = resolvedGenericValue(p.second(), style, zoom);
      if (a.get() == &p.first() && b.get() == &p.second()) return RefPtr<const css::CSSValue>(&v);
      return css::CSSPairValue::create(std::move(a), std::move(b));
    }
    default:
      return RefPtr<const css::CSSValue>(&v);
  }
}

#include "generated/style/computed_value_generated.inc"

// Blink's -webkit-text-decorations-in-effect: the lines of the decorations propagated to the box (StyleAdjuster), in
// the order underline, overline, line-through, blink; declarations of the property are ignored.
RefPtr<const css::CSSValue> decorationsInEffect(const ComputedStyle& style) {
  const uint8_t lines = style.appliedTextDecorations().linesInEffect();
  css::CSSValueVector items;
  const std::pair<uint8_t, css::Keyword> order[] = {{AppliedTextDecoration::kUnderline, css::Keyword::Underline},
                                                    {AppliedTextDecoration::kOverline, css::Keyword::Overline},
                                                    {AppliedTextDecoration::kLineThrough, css::Keyword::LineThrough},
                                                    {AppliedTextDecoration::kBlink, css::Keyword::Blink}};
  for (const auto& [bit, keyword] : order) {
    if (lines & bit) items.push_back(css::CSSKeywordValue::get(keyword));
  }
  if (items.empty()) return css::CSSKeywordValue::get(css::Keyword::None);
  if (items.size() == 1) return items[0];
  return css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(items));
}

RefPtr<const css::CSSValue> computedValueForProperty(css::PropertyId id, const ComputedStyle& style,
                                                     const ComputedValueContext& ctx) {
  if (id == css::PropertyId::WebkitTextDecorationsInEffect) return decorationsInEffect(style);
  if (auto v = generatedComputedValue(id, style, ctx)) return v;
  const css::CSSValue* stored = style.genericValue(id);
  RefPtr<const css::CSSValue> value = stored ? RefPtr<const css::CSSValue>(stored) : initialGenericValue(id);
  if (!value || !ctx.forResolvedValue) return value;
  return resolvedGenericValue(*value, style, stored ? ctx.zoom : 1);
}

}  // namespace web::style
