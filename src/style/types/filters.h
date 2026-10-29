// Computed filter lists (Filter Effects 1 §5-§7): FilterOperations for `filter` and `backdrop-filter`. Owned by
// props-effects-animation.
#pragma once

#include <memory>
#include <vector>

#include "style/style_types.h"

namespace web::style {

class ComputedStyle;
struct ComputedValueContext;

struct FilterOperation {
  enum class Type : uint8_t { Blur, Brightness, Contrast, Grayscale, HueRotate, Invert, Opacity, Saturate, Sepia,
                              DropShadow, Reference };
  Type type = Type::Blur;
  // Blur: the standard deviation in px; HueRotate: degrees; the other amount functions: the number (grayscale,
  // invert, opacity and sepia clamped to [0, 1], §5.x "values over 100% are clamped"); defaults are the
  // function's identity-like default (blur 0, hue-rotate 0, others 1).
  double amount = 0;
  float dx = 0, dy = 0, blur = 0;   // DropShadow: offsets and blur radius (px)
  StyleColor color;                 // DropShadow: currentcolor by default
  String url;                       // Reference: the URL as specified (resolved: absolute)
  AtomicString fragment;            // Reference: the target id (text after '#'), empty for external documents
  bool operator==(const FilterOperation&) const;
};

class FilterOperations {
 public:
  FilterOperations() = default;
  explicit FilterOperations(std::vector<FilterOperation> ops);
  bool empty() const { return !ops_ || ops_->empty(); }
  const std::vector<FilterOperation>& operations() const;
  bool hasReference() const;
  bool hasFilterThatMovesPixels() const;   // blur and drop-shadow (they change the visual overflow)
  // Filter Effects 1 §8 "filter region": the outsets (px) the filters add around the border box. A blur extends
  // 3 sigma (the box-blur kernel Chrome uses), a drop shadow its offset plus 3 sigma.
  void outsets(float& top, float& right, float& bottom, float& left) const;
  bool operator==(const FilterOperations& o) const;
  // Computed value: `none` or the function list; drop-shadow colors resolve against `style`'s color.
  RefPtr<const css::CSSValue> toCSSValue(const ComputedValueContext&, const ComputedStyle& style) const;

 private:
  std::shared_ptr<const std::vector<FilterOperation>> ops_;
};

}  // namespace web::style
