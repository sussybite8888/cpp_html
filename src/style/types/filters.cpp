#include "style/types/filters.h"
#include "css/values/color_value.h"
#include "style/computed/computed_value.h"

#include <algorithm>
#include <cmath>

namespace web::style {

bool FilterOperation::operator==(const FilterOperation& o) const {
  return type == o.type && amount == o.amount && dx == o.dx && dy == o.dy && blur == o.blur && color == o.color &&
         url == o.url && fragment == o.fragment;
}

FilterOperations::FilterOperations(std::vector<FilterOperation> ops)
    : ops_(ops.empty() ? nullptr : std::make_shared<const std::vector<FilterOperation>>(std::move(ops))) {}

const std::vector<FilterOperation>& FilterOperations::operations() const {
  static const std::vector<FilterOperation> kEmpty;
  return ops_ ? *ops_ : kEmpty;
}

bool FilterOperations::hasReference() const {
  for (const auto& op : operations())
    if (op.type == FilterOperation::Type::Reference) return true;
  return false;
}

bool FilterOperations::hasFilterThatMovesPixels() const {
  for (const auto& op : operations())
    if (op.type == FilterOperation::Type::Blur || op.type == FilterOperation::Type::DropShadow) return true;
  return false;
}

void FilterOperations::outsets(float& top, float& right, float& bottom, float& left) const {
  top = right = bottom = left = 0;
  for (const auto& op : operations()) {
    if (op.type == FilterOperation::Type::Blur) {
      float e = static_cast<float>(3 * std::max(0.0, op.amount));
      top += e, right += e, bottom += e, left += e;
    } else if (op.type == FilterOperation::Type::DropShadow) {
      float e = 3 * std::max(0.0f, op.blur);
      top += std::max(0.0f, e - op.dy), bottom += std::max(0.0f, e + op.dy);
      left += std::max(0.0f, e - op.dx), right += std::max(0.0f, e + op.dx);
    }
  }
}

bool FilterOperations::operator==(const FilterOperations& o) const {
  return ops_ == o.ops_ || operations() == o.operations();
}

}  // namespace web::style

// ---- computed-value serialization (Filter Effects 1 §5: Chrome's getComputedStyle form) -------------------------


namespace web::style {

RefPtr<const css::CSSValue> FilterOperations::toCSSValue(const ComputedValueContext& ctx, const ComputedStyle& style) const {
  using T = FilterOperation::Type;
  using FN = css::FunctionName;
  if (empty()) return computedKeyword(css::Keyword::None);
  css::CSSValueVector items;
  for (const auto& op : operations()) {
    switch (op.type) {
      case T::Blur: items.push_back(css::CSSFunctionValue::create(FN::Blur, {computedPixels(static_cast<float>(op.amount), ctx)})); break;
      case T::HueRotate: items.push_back(css::CSSFunctionValue::create(FN::HueRotate, {computedAngle(op.amount)})); break;
      case T::Brightness: items.push_back(css::CSSFunctionValue::create(FN::Brightness, {computedNumber(static_cast<float>(op.amount))})); break;
      case T::Contrast: items.push_back(css::CSSFunctionValue::create(FN::Contrast, {computedNumber(static_cast<float>(op.amount))})); break;
      case T::Grayscale: items.push_back(css::CSSFunctionValue::create(FN::Grayscale, {computedNumber(static_cast<float>(op.amount))})); break;
      case T::Invert: items.push_back(css::CSSFunctionValue::create(FN::Invert, {computedNumber(static_cast<float>(op.amount))})); break;
      case T::Opacity: items.push_back(css::CSSFunctionValue::create(FN::Opacity, {computedNumber(static_cast<float>(op.amount))})); break;
      case T::Saturate: items.push_back(css::CSSFunctionValue::create(FN::Saturate, {computedNumber(static_cast<float>(op.amount))})); break;
      case T::Sepia: items.push_back(css::CSSFunctionValue::create(FN::Sepia, {computedNumber(static_cast<float>(op.amount))})); break;
      case T::DropShadow:
        items.push_back(css::CSSFunctionValue::create(
            FN::DropShadow,
            {computedColor(op.color, style), computedPixels(op.dx, ctx), computedPixels(op.dy, ctx), computedPixels(op.blur, ctx)},
            css::CSSValueList::Separator::Space));
        break;
      case T::Reference: items.push_back(css::CSSURLValue::create(op.url, url::URL())); break;
    }
  }
  return css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(items));
}

}  // namespace web::style
