// Core computed-value types of the style module (docs/design/style.md §2.3, §13).
// Created by w0-style; owned by style-cascade. Group-specific types live in
// style/types/<group>.h (owned by the property group packages).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "css/conditional/media_query.h"
#include "css/values/css_value.h"
#include "css/values/units.h"
#include "generated/css/keyword_ids.h"
#include "generated/css/property_ids.h"
#include "gfx/color.h"
#include "gfx/geometry.h"
#include "gfx/image.h"
#include "gfx/layout_unit.h"
#include "gfx/writing_mode.h"

namespace web::css {
class CalcNode;
}  // namespace web::css

namespace web::style {

class ComputedStyle;

// A computed calc() (CSS Values 4 §10.12): px and % leaves (plus anchor functions). The common linear form is kept
// as pixels + percent; anything else keeps the simplified expression tree.
class CalculationValue final : public RefCounted<CalculationValue> {
 public:
  static RefPtr<const CalculationValue> create(RefPtr<const css::CalcNode> expression, css::ValueRange clamp);
  static RefPtr<const CalculationValue> pixelsAndPercent(float px, float percent);
  float evaluate(float percentBase) const;
  bool hasPercent() const;
  bool hasAnchor() const;
  bool hasExpression() const { return expression_ != nullptr; }
  const css::CalcNode& expression() const;  // DCHECK hasExpression()
  float pixels() const { return pixels_; }    // pixels-and-percent form
  float percent() const { return percent_; }
  const css::ValueRange& range() const { return range_; }
  bool operator==(const CalculationValue& other) const;

 private:
  CalculationValue() = default;
  RefPtr<const css::CalcNode> expression_;
  css::ValueRange range_;
  float pixels_ = 0, percent_ = 0;
};

class Length {
 public:
  enum class Type : uint8_t { Auto, Fixed, Percent, Calculated, MinContent, MaxContent, FitContent, Stretch,
                              Content, None, MinIntrinsic, CalcSize, Normal };
  Length() = default;  // auto
  static Length autoLength() { return Length(); }
  static Length fixed(float px) { return Length(Type::Fixed, px); }
  static Length percent(float p) { return Length(Type::Percent, p); }
  static Length calculated(RefPtr<const CalculationValue> calc);
  static Length keyword(Type type) { return Length(type, 0); }
  static Length fitContent(Length argument);  // fit-content(<length-percentage>)

  Type type() const { return type_; }
  float value() const { return value_; }
  const CalculationValue& calculation() const;  // DCHECK isCalculated()
  // fit-content() argument, null for the plain fit-content keyword.
  const Length* fitContentArgument() const { return argument_.get(); }
  bool isAuto() const { return type_ == Type::Auto; }
  bool isFixed() const { return type_ == Type::Fixed; }
  bool isPercent() const { return type_ == Type::Percent; }
  bool isCalculated() const { return type_ == Type::Calculated; }
  bool isNone() const { return type_ == Type::None; }
  bool isNormal() const { return type_ == Type::Normal; }
  bool isSpecified() const { return isFixed() || isPercent() || isCalculated(); }
  bool isIntrinsic() const;  // min/max/fit-content, stretch, calc-size, content
  bool hasPercent() const;
  bool isZero() const { return isFixed() && value_ == 0; }
  // Quirky margins (`0__qem` in UA sheets, css::Unit::QuirkyEm): MarginStrut treats them as quirky.
  bool isQuirky() const { return quirky_; }
  Length& setQuirky(bool q) { quirky_ = q; return *this; }
  gfx::LayoutUnit resolve(gfx::LayoutUnit percentBase) const;  // DCHECK isSpecified()
  float resolveFloat(float percentBase) const;
  bool operator==(const Length& other) const;

 private:
  Length(Type t, float v) : type_(t), value_(v) {}
  Type type_ = Type::Auto;
  bool quirky_ = false;
  float value_ = 0;
  RefPtr<const CalculationValue> calc_;
  std::shared_ptr<const Length> argument_;
};

struct LengthSize {
  Length width, height;
  bool operator==(const LengthSize&) const = default;
};
struct LengthBox {
  Length top, right, bottom, left;
  bool operator==(const LengthBox&) const = default;
};
struct LengthPoint {
  Length x, y;
  bool operator==(const LengthPoint&) const = default;
};

// Writing mode + inline direction of a style (CSS Writing Modes 4 §2-§3).
struct WritingDirectionMode {
  gfx::WritingMode writingMode = gfx::WritingMode::HorizontalTb;
  gfx::TextDirection direction = gfx::TextDirection::Ltr;
  bool isHorizontal() const { return gfx::isHorizontal(writingMode); }
  bool isLtr() const { return direction == gfx::TextDirection::Ltr; }
  // Block flow toward the left (vertical-rl, sideways-rl).
  bool isFlippedBlocks() const {
    return writingMode == gfx::WritingMode::VerticalRl || writingMode == gfx::WritingMode::SidewaysRl;
  }
  bool operator==(const WritingDirectionMode&) const = default;
};

// color-mix()/relative color containing currentcolor (or light-dark() with system colors): kept unresolved until
// used-value time, as Chrome does.
class UnresolvedColor final : public RefCounted<UnresolvedColor> {
 public:
  static RefPtr<const UnresolvedColor> create(RefPtr<const css::CSSValue> colorValue);  // the computed CSSColor tree
  gfx::Color resolve(gfx::Color currentColor, css::MediaEnvironment::ColorScheme) const;
  String serialize() const;  // getComputedStyle form (currentcolor kept inside the function)
  const css::CSSValue& value() const { return *value_; }
  bool operator==(const UnresolvedColor& other) const;

 private:
  RefPtr<const css::CSSValue> value_;
};

// Computed <color>: absolute, currentcolor (kept for inheritance), or an unresolved mix (CSS Color 4 §14).
class StyleColor {
 public:
  StyleColor() = default;  // currentcolor
  static StyleColor currentColor() { return StyleColor(); }
  static StyleColor absolute(gfx::Color c) { StyleColor s; s.kind_ = Kind::Absolute; s.color_ = c; return s; }
  // An absolute color whose computed value serializes in a non-legacy form (lab(), oklch(), color(display-p3 ...),
  // CSS Color 4 §15): the computed css::CSSColorValue is kept for getComputedStyle, the gfx::Color for painting.
  static StyleColor absolute(gfx::Color c, RefPtr<const css::CSSValue> computedForm) {
    StyleColor s = absolute(c);
    s.form_ = std::move(computedForm);
    return s;
  }
  const css::CSSValue* computedForm() const { return form_.get(); }
  static StyleColor unresolvedMix(RefPtr<const UnresolvedColor> mix);
  bool isCurrentColor() const { return kind_ == Kind::CurrentColor; }
  bool isUnresolved() const { return kind_ == Kind::Unresolved; }
  bool isAbsolute() const { return kind_ == Kind::Absolute; }
  gfx::Color absoluteColor() const { return color_; }  // DCHECK isAbsolute()
  const UnresolvedColor* unresolved() const { return mix_.get(); }
  gfx::Color resolve(gfx::Color currentColor) const;
  bool operator==(const StyleColor& other) const;

 private:
  enum class Kind : uint8_t { CurrentColor, Absolute, Unresolved };
  Kind kind_ = Kind::CurrentColor;
  gfx::Color color_;
  RefPtr<const UnresolvedColor> mix_;
  RefPtr<const css::CSSValue> form_;
};

class StyleImage;
class StyleImageObserver {
 public:
  virtual ~StyleImageObserver() = default;
  virtual void styleImageChanged(const StyleImage&) = 0;
  virtual void styleImageFinished(const StyleImage&) = 0;
};

// Computed <image> (CSS Images 3/4); subclasses in style/types/image.h.
class StyleImage : public RefCounted<StyleImage> {
 public:
  enum class Kind : uint8_t { Fetched, Gradient, ImageSet, CrossFade, Paint, Invalid };
  ~StyleImage() override = default;
  virtual Kind kind() const = 0;
  virtual gfx::IntrinsicSize intrinsicSize(float zoom) const = 0;
  virtual RefPtr<const gfx::Image> imageForSize(gfx::Size concreteSize, const ComputedStyle&) const = 0;
  virtual bool isLoaded() const = 0;
  virtual bool errorOccurred() const = 0;
  virtual RefPtr<const css::CSSValue> computedValue() const = 0;
  virtual bool equals(const StyleImage& other) const { return this == &other; }
  void addObserver(StyleImageObserver*);
  void removeObserver(StyleImageObserver*);

 protected:
  void notifyChanged() const;
  void notifyFinished() const;
  std::vector<StyleImageObserver*> observers_;
};

// A computed value kept as a css::CSSValue (fields with converter "value"; equality by CSSValue::equals).
class StyleValueRef {
 public:
  StyleValueRef() = default;
  explicit StyleValueRef(RefPtr<const css::CSSValue> v) : value_(std::move(v)) {}
  static StyleValueRef keyword(css::Keyword k);
  static StyleValueRef px(float v);  // a computed <length> in px
  const css::CSSValue* get() const { return value_.get(); }
  const RefPtr<const css::CSSValue>& ref() const { return value_; }
  bool isKeyword(css::Keyword k) const;
  bool operator==(const StyleValueRef& other) const;

 private:
  RefPtr<const css::CSSValue> value_;
};

// Computed values of properties without a typed field (style.md §2.1). Lives in the inherited generic group;
// non-inherited entries are dropped when a child inherits (ComputedStyleBuilder::inheriting).
class GenericValueMap {
 public:
  const css::CSSValue* get(css::PropertyId id) const;
  void set(css::PropertyId id, RefPtr<const css::CSSValue> value);  // null removes
  void removeNonInherited();
  bool hasNonInherited() const;
  const std::map<css::PropertyId, RefPtr<const css::CSSValue>>& entries() const { return entries_; }
  bool operator==(const GenericValueMap& other) const;

 private:
  std::map<css::PropertyId, RefPtr<const css::CSSValue>> entries_;
};

// Computed --* values, inherited and non-inherited (registered with inherits: false) (style.md §13). A persistent
// (path-copying) treap: copying is O(1) and a child that sets a few properties shares the rest with its parent (as
// Blink's StyleInheritedVariables share the root's), so pages with hundreds of :root variables and script-built trees
// of nested declarations stay linear.
class CustomPropertyMap {
 public:
  const css::CSSValue* get(const AtomicString& name) const;
  void set(const AtomicString& name, RefPtr<const css::CSSValue> value) { set(name, std::move(value), true); }
  void set(const AtomicString& name, RefPtr<const css::CSSValue> value, bool inherited);  // null removes
  std::vector<AtomicString> names() const;  // sorted by name (Chrome's own order is its hash-map order)
  size_t size() const;
  void removeNonInherited();
  bool hasNonInherited() const;
  bool operator==(const CustomPropertyMap& other) const;
  bool sameObject(const CustomPropertyMap& other) const { return root_ == other.root_; }

  struct Node;  // style_types.cpp

 private:
  std::shared_ptr<const Node> root_;
};

// CSS Text Decoration 3 §2.1 propagation (Blink AppliedTextDecoration): a decoration a decorating box applies to all
// of its in-flow content. StyleAdjuster appends the element's own text-decoration to its parent's list; atomic
// inlines, floats, out-of-flow boxes, ruby text, inline math and outermost <svg> start an empty one. Paint draws the
// list of a text's parent box (Text Decoration 4 §2.6: each decoration with its decorating box's style and color).
struct AppliedTextDecoration {
  enum Line : uint8_t { kUnderline = 1, kOverline = 2, kLineThrough = 4, kBlink = 8, kSpellingError = 16,
                        kGrammarError = 32 };
  uint8_t lines = 0;
  css::Keyword style = css::Keyword::Solid;  // text-decoration-style: solid | double | dotted | dashed | wavy
  gfx::Color color;                          // text-decoration-color, currentcolor resolved
  // text-decoration-thickness (auto | from-font | <length-percentage>; a percentage is of 1em) and
  // text-underline-offset (auto | <length-percentage>) as the decorating box computed them.
  Length thickness;
  bool thicknessFromFont = false;
  Length underlineOffset;
  bool operator==(const AppliedTextDecoration&) const = default;
};

// The decorations in effect on a box, outermost first; shared copy-on-write, compared by value.
class AppliedTextDecorations {
 public:
  bool empty() const { return !list_ || list_->empty(); }
  const std::vector<AppliedTextDecoration>& list() const;
  uint8_t linesInEffect() const;  // the union of the lines (-webkit-text-decorations-in-effect)
  void add(const AppliedTextDecoration&);
  void overrideColors(gfx::Color);  // quirks mode <font color> (Blink OverridesTextDecorationColors)
  bool operator==(const AppliedTextDecorations& other) const;

 private:
  std::shared_ptr<const std::vector<AppliedTextDecoration>> list_;
};

// What changed between two styles (ARCHITECTURE.md §8.2); computed by the generated diffFields.
struct StyleDifference {
  bool reattach = false, layout = false, positionedMovementOnly = false, paint = false, composite = false,
       visualOverflow = false, textOrColor = false, zIndex = false;
  bool isEmpty() const {
    return !reattach && !layout && !positionedMovementOnly && !paint && !composite && !visualOverflow &&
           !textOrColor && !zIndex;
  }
  void merge(const StyleDifference& o);
};

// Anchor positioning fallback tactics (CSS Anchor Positioning §5.1, style.md §13).
struct TryTactics {
  bool flipBlock = false, flipInline = false, flipStart = false;
  bool operator==(const TryTactics&) const = default;
};

// Sizes of the nearest query containers per axis, for cq* units (style.md §9, §13).
struct ContainerSizes {
  std::optional<double> width, height, inlineSize, blockSize;
};

}  // namespace web::style
