// Value types of the box property group (CSS Display 3, Box 4, Sizing 3/4, Position 3, Overflow 3/4, Contain 2,
// Writing Modes 4, Viewport `zoom`). Created by props-box-display; the typed fields of src/style/fields/box.json
// use them, and layout reads them through the helpers below.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "style/style_types.h"

namespace web::style {

class ComputedStyle;

// A specified <integer> that prints in full (`2147483647`): css::CSSNumericValue prints numbers with six significant
// digits, which Chrome does not do for integers (z-index, reading-order). Kind::Other.
class CSSIntegerValue final : public css::CSSValue {
 public:
  static RefPtr<const CSSIntegerValue> create(int64_t v) { return makeRef<CSSIntegerValue>(v); }
  int64_t value() const { return value_; }
  String cssText() const override { return String(std::to_string(value_).c_str()); }
  bool equals(const css::CSSValue& o) const override { return o.kind() == Kind::Other && o.cssText() == cssText(); }
  explicit CSSIntegerValue(int64_t v) : css::CSSValue(Kind::Other), value_(v) {}

 private:
  int64_t value_;
};
// The integer a specified/computed <integer> value stands for (numbers, math functions evaluated without context,
// CSSIntegerValue); nullopt for anything else.
std::optional<int64_t> integerValueOf(const css::CSSValue&);

// The largest length Chrome keeps (LayoutUnit range, `kMaxValueForCssLength` = INT_MAX / 64 - 2): bigger and
// infinite lengths clamp to it, and it is what getComputedStyle reports for them.
inline constexpr double kMaxLengthPx = 2147483647.0 / 64.0 - 2.0;
double clampLengthPx(double px);  // NaN -> 0, +-infinity and overflow -> +-kMaxLengthPx

// CSS Display 3 §2.5 and Ruby/MathML display types that EDisplay has no enumerator for. `EDisplay` keeps the nearest
// legacy value (layout reads it); the form records the exact keyword combination so getComputedStyle serializes
// what Chrome does (`block ruby`, `inline list-item`, `flow-root list-item`, ...). See computedValueDisplay.
enum class EDisplayForm : uint8_t {
  Canonical,             // the EDisplay keyword says it all
  BlockRuby,             // `block ruby`  (EDisplay::Block)
  BlockMath,             // `block math`  (EDisplay::Block)
  InlineListItem,        // `inline list-item`  (EDisplay::Inline, a list item with an inline outer type)
  FlowRootListItem,      // `flow-root list-item`  (EDisplay::ListItem)
  InlineFlowRootListItem // `inline flow-root list-item`  (EDisplay::InlineBlock)
};

// `contain-intrinsic-width/height` (CSS Sizing 4 §5.2): `auto? [none | <length [0,inf]>]`.
struct ContainIntrinsicSize {
  bool hasAuto = false;                                    // `auto` prefix: the last remembered size wins
  Length length = Length::keyword(Length::Type::None);     // None, or Fixed (px, zoom applied)
  bool operator==(const ContainIntrinsicSize&) const = default;
};

// `overflow-clip-margin` (CSS Overflow 4 §3.4): `<visual-box> || <length>`; the box defaults to padding-box.
enum class EVisualBox : uint8_t { ContentBox, PaddingBox, BorderBox };
struct OverflowClipMargin {
  EVisualBox box = EVisualBox::PaddingBox;
  float length = 0;  // px, zoom applied, may be negative
  bool operator==(const OverflowClipMargin&) const = default;
};

// `margin-trim` (CSS Box 4 §3.2): the trimmed sides, as flow-relative bits.
namespace MarginTrim {
inline constexpr uint8_t kBlockStart = 1, kBlockEnd = 2, kInlineStart = 4, kInlineEnd = 8;
}

// `contain` (CSS Containment 2 §3), kept generically in the style (layout and ComputedStyle read the specified list);
// decoded here. content-visibility: auto | hidden add their implied containment (Contain 2 §4.1).
struct ContainFlags {
  bool size = false, inlineSize = false, layout = false, style = false, paint = false;
  bool operator==(const ContainFlags&) const = default;
};
ContainFlags containFlags(const ComputedStyle&);  // `contain` plus the content-visibility implications
ContainFlags containFlagsFromValue(const css::CSSValue*);  // `contain` alone

// `aspect-ratio` (CSS Sizing 4 §4): `auto || <ratio>`; kept generically in the style, decoded here.
struct AspectRatio {
  bool hasAuto = false;       // `auto` keyword present (replaced elements use their natural ratio first)
  bool hasRatio = false;      // a usable <ratio> (both terms finite and non-zero)
  double width = 0, height = 0;
  double ratio() const { return hasRatio && height > 0 ? width / height : 0; }
};
AspectRatio aspectRatioOf(const ComputedStyle&);

// CSS Display 3 §2.4: the element generates a list item box (a `::marker`), whatever its outer display type.
bool isListItemDisplay(const ComputedStyle&);

}  // namespace web::style
