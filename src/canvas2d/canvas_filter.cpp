#include "canvas2d/canvas_filter.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>

#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/values/color_value.h"
#include "css/values/css_value.h"

namespace web::canvas2d {
namespace {

using css::CSSValue;

// The value of a math function in canonical units (NaN is 0, CSS Values 4 §10.9).
double calcOf(const CSSValue& v, const css::CalcResolver& lengths) {
  const double value = css::evaluateCalc(v.to<css::CSSCalcValue>().root(), lengths);
  return std::isnan(value) ? 0 : std::clamp(value, -1e7, 1e7);
}

std::optional<double> pxOf(const CSSValue& v, const css::CalcResolver& lengths) {
  if (v.kind() == CSSValue::Kind::Calc) return calcOf(v, lengths);
  if (v.kind() != CSSValue::Kind::Numeric) return std::nullopt;
  const css::CSSNumericValue& n = v.to<css::CSSNumericValue>();
  if (css::categoryOf(n.unit()) == css::UnitCategory::Length) return lengths.lengthToPx(n.value(), n.unit());
  if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) return n.value() == 0 ? std::optional<double>(0) : std::nullopt;
  return std::nullopt;
}

// <number> or <percentage> as a plain factor.
std::optional<double> amountOf(const CSSValue& v, const css::CalcResolver& lengths) {
  if (v.kind() == CSSValue::Kind::Calc) return std::max(calcOf(v, lengths), 0.0);  // clamped to the allowed range
  if (v.kind() != CSSValue::Kind::Numeric) return std::nullopt;
  const css::CSSNumericValue& n = v.to<css::CSSNumericValue>();
  if (n.unit() == css::Unit::Percentage) return n.value() / 100;
  if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) return n.value();
  return std::nullopt;
}

}  // namespace

std::optional<ParsedCanvasFilter> parseCanvasFilter(const String& text, const css::CalcResolver& lengths, gfx::Color currentColor) {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
  css::ParserContext context;
  RefPtr<const CSSValue> value = css::parseLonghandValue(css::PropertyId::Filter, tokens->range(), context);
  if (!value || value->kind() == CSSValue::Kind::CSSWide || value->kind() == CSSValue::Kind::Unparsed) return std::nullopt;
  ParsedCanvasFilter out;
  if (value->isKeyword(css::Keyword::None)) {
    out.serialized = "none";
    return out;
  }
  out.serialized = text;  // Blink keeps the string as assigned and the getter returns it
  std::vector<const CSSValue*> items;
  if (value->kind() == CSSValue::Kind::List) {
    for (const auto& i : value->to<css::CSSValueList>().items())
      if (i) items.push_back(i.get());
  } else {
    items.push_back(value.get());
  }
  using K = gfx::FilterOp::Kind;
  for (const CSSValue* item : items) {
    if (item->kind() != CSSValue::Kind::Function) continue;  // url(#id): not resolved without an SVG filter element
    const css::CSSFunctionValue& f = item->to<css::CSSFunctionValue>();
    gfx::FilterOp op;
    auto arg = [&](size_t i) -> const CSSValue* { return i < f.items().size() && f.items()[i] ? f.items()[i].get() : nullptr; };
    switch (f.name()) {
      case css::FunctionName::Blur: {
        op.kind = K::Blur;
        const CSSValue* a = arg(0);
        std::optional<double> px = a ? pxOf(*a, lengths) : std::optional<double>(0);
        if (!px || *px < 0) return std::nullopt;
        op.amount = static_cast<float>(std::min(*px, 4096.0));  // the standard deviation (Filter Effects 1 §5.2)
        break;
      }
      case css::FunctionName::Brightness: case css::FunctionName::Contrast: case css::FunctionName::Grayscale:
      case css::FunctionName::Invert: case css::FunctionName::Opacity: case css::FunctionName::Saturate:
      case css::FunctionName::Sepia: {
        op.kind = f.name() == css::FunctionName::Brightness ? K::Brightness : f.name() == css::FunctionName::Contrast ? K::Contrast
                  : f.name() == css::FunctionName::Grayscale ? K::Grayscale : f.name() == css::FunctionName::Invert ? K::Invert
                  : f.name() == css::FunctionName::Opacity ? K::Opacity : f.name() == css::FunctionName::Saturate ? K::Saturate : K::Sepia;
        const CSSValue* a = arg(0);
        std::optional<double> amount = a ? amountOf(*a, lengths) : std::optional<double>(1);
        if (!amount || *amount < 0) return std::nullopt;
        // grayscale(), invert(), opacity() and sepia() clamp at 1 (Filter Effects 1 §5).
        if (op.kind == K::Grayscale || op.kind == K::Invert || op.kind == K::Opacity || op.kind == K::Sepia) amount = std::min(*amount, 1.0);
        op.amount = static_cast<float>(*amount);
        break;
      }
      case css::FunctionName::HueRotate: {
        op.kind = K::HueRotate;
        const CSSValue* a = arg(0);
        double radians = 0;
        if (a && a->kind() == CSSValue::Kind::Calc) {
          radians = calcOf(*a, lengths) * std::numbers::pi / 180;  // the canonical angle unit is deg
        } else if (a && a->kind() == CSSValue::Kind::Numeric) {
          const css::CSSNumericValue& n = a->to<css::CSSNumericValue>();
          switch (n.unit()) {
            case css::Unit::Deg: radians = n.value() * std::numbers::pi / 180; break;
            case css::Unit::Grad: radians = n.value() * std::numbers::pi / 200; break;
            case css::Unit::Rad: radians = n.value(); break;
            case css::Unit::Turn: radians = n.value() * 2 * std::numbers::pi; break;
            default: if (n.value() != 0) return std::nullopt; break;
          }
        }
        op.amount = static_cast<float>(radians);
        break;
      }
      case css::FunctionName::DropShadow: {
        op.kind = K::DropShadow;
        op.color = currentColor;
        std::vector<double> offsets;  // x, y and the optional blur
        std::function<void(const CSSValue&)> visit = [&](const CSSValue& a) {
          if (a.kind() == CSSValue::Kind::List) {
            for (const auto& item : a.to<css::CSSValueList>().items())
              if (item) visit(*item);
          } else if (a.kind() == CSSValue::Kind::Color) {
            css::ColorResolveContext rc;
            rc.currentColor = currentColor;
            op.color = css::resolveColor(a.to<css::CSSColorValue>().color(), rc);
          } else if (std::optional<double> px = pxOf(a, lengths)) {
            offsets.push_back(*px);
          }
        };
        for (size_t i = 0; i < f.items().size(); ++i)
          if (const CSSValue* a = arg(i)) visit(*a);
        if (offsets.size() < 2) return std::nullopt;
        op.offset = gfx::Point(static_cast<float>(std::clamp(offsets[0], -4096.0, 4096.0)), static_cast<float>(std::clamp(offsets[1], -4096.0, 4096.0)));
        op.amount = offsets.size() > 2 ? static_cast<float>(std::clamp(offsets[2], 0.0, 4096.0)) : 0.0f;
        break;
      }
      default: return std::nullopt;
    }
    out.chain.push_back(std::move(op));
  }
  return out;
}

}  // namespace web::canvas2d
