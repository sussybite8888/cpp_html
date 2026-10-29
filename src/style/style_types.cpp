// Core computed-value types (docs/design/style.md §2.3). Created by w0-style; owned by style-cascade.
#include "style/style_types.h"

#include <algorithm>
#include <cmath>

#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_value.h"
#include "css/values/css_value.h"

namespace web::style {

namespace {

// Evaluates a computed calc() tree whose leaves are px and % (CSS Values 4 §10.12): only the percentage base is
// needed; any remaining absolute unit is converted canonically.
class PercentResolver final : public css::CalcResolver {
 public:
  explicit PercentResolver(float base) : base_(base) {}
  double lengthToPx(double value, css::Unit unit) const override { return css::toCanonical(value, unit); }
  std::optional<double> percentageBase() const override { return base_; }

 private:
  float base_;
};

bool treeHas(const css::CalcNode& node, bool (*pred)(const css::CalcNode&)) {
  if (pred(node)) return true;
  for (const auto& child : node.children()) {
    if (child && treeHas(*child, pred)) return true;
  }
  return false;
}

}  // namespace

// --- CalculationValue --------------------------------------------------------------

RefPtr<const CalculationValue> CalculationValue::create(RefPtr<const css::CalcNode> expression, css::ValueRange clamp) {
  RefPtr<CalculationValue> v = adoptRef(new CalculationValue());
  v->expression_ = std::move(expression);
  v->range_ = clamp;
  return v;
}

RefPtr<const CalculationValue> CalculationValue::pixelsAndPercent(float px, float percent) {
  RefPtr<CalculationValue> v = adoptRef(new CalculationValue());
  v->pixels_ = px;
  v->percent_ = percent;
  return v;
}

// CSS Values 4 §10.12: the used value is the evaluated tree, clamped to the property's range.
float CalculationValue::evaluate(float percentBase) const {
  double result;
  if (expression_) {
    result = css::evaluateCalc(*expression_, PercentResolver(percentBase));
  } else {
    result = pixels_ + percent_ * percentBase / 100.0;
  }
  if (std::isnan(result)) result = 0;  // §10.9: NaN in a top-level calculation censors to 0
  return static_cast<float>(std::clamp(result, range_.min, range_.max));
}

bool CalculationValue::hasPercent() const {
  if (!expression_) return percent_ != 0;
  return treeHas(*expression_, [](const css::CalcNode& n) {
    return n.op() == css::CalcOp::Leaf && n.unit() == css::Unit::Percentage;
  });
}

bool CalculationValue::hasAnchor() const {
  if (!expression_) return false;
  return treeHas(*expression_, [](const css::CalcNode& n) {
    return n.op() == css::CalcOp::Anchor || n.op() == css::CalcOp::AnchorSize;
  });
}

const css::CalcNode& CalculationValue::expression() const {
  DCHECK(expression_);
  return *expression_;
}

bool CalculationValue::operator==(const CalculationValue& o) const {
  return expression_ == o.expression_ && pixels_ == o.pixels_ && percent_ == o.percent_ &&
         range_.min == o.range_.min && range_.max == o.range_.max;
}

// --- Length --------------------------------------------------------------------------

Length Length::calculated(RefPtr<const CalculationValue> calc) {
  Length l(Type::Calculated, 0);
  l.calc_ = std::move(calc);
  return l;
}

Length Length::fitContent(Length argument) {
  Length l(Type::FitContent, 0);
  l.argument_ = std::make_shared<const Length>(std::move(argument));
  return l;
}

const CalculationValue& Length::calculation() const {
  DCHECK(isCalculated() && calc_);
  return *calc_;
}

bool Length::isIntrinsic() const {
  switch (type_) {
    case Type::MinContent: case Type::MaxContent: case Type::FitContent: case Type::Stretch:
    case Type::CalcSize: case Type::Content: case Type::MinIntrinsic:
      return true;
    default:
      return false;
  }
}

bool Length::hasPercent() const {
  if (isPercent()) return true;
  if (isCalculated()) return calc_->hasPercent();
  if (argument_) return argument_->hasPercent();
  return false;
}

float Length::resolveFloat(float percentBase) const {
  switch (type_) {
    case Type::Fixed: return value_;
    case Type::Percent: return percentBase * value_ / 100.0f;
    case Type::Calculated: return calc_->evaluate(percentBase);
    default: return 0;
  }
}

gfx::LayoutUnit Length::resolve(gfx::LayoutUnit percentBase) const {
  DCHECK(isSpecified());
  // Blink's MinimumValueForLength: percentages of a LayoutUnit base are computed in float and truncated.
  return gfx::LayoutUnit(resolveFloat(percentBase.toFloat()));
}

bool Length::operator==(const Length& o) const {
  if (type_ != o.type_ || quirky_ != o.quirky_) return false;
  if (type_ == Type::Calculated) return calc_ == o.calc_ || (calc_ && o.calc_ && *calc_ == *o.calc_);
  if (type_ == Type::FitContent) {
    if (!argument_ || !o.argument_) return argument_ == o.argument_;
    return *argument_ == *o.argument_;
  }
  return value_ == o.value_;
}

// --- colors ---------------------------------------------------------------------------

RefPtr<const UnresolvedColor> UnresolvedColor::create(RefPtr<const css::CSSValue> colorValue) {
  RefPtr<UnresolvedColor> c = adoptRef(new UnresolvedColor());
  c->value_ = std::move(colorValue);
  return c;
}

// CSS Color 5 §3 (color-mix) / §4 (relative colors): resolved at used-value time against the element's
// currentcolor and the used color scheme (css-color implements css::resolveColor).
gfx::Color UnresolvedColor::resolve(gfx::Color currentColor, css::MediaEnvironment::ColorScheme scheme) const {
  if (!value_ || value_->kind() != css::CSSValue::Kind::Color) return currentColor;
  css::ColorResolveContext ctx;
  ctx.currentColor = currentColor;
  ctx.darkColorScheme = scheme == css::MediaEnvironment::ColorScheme::Dark;
  return css::resolveColor(value_->to<css::CSSColorValue>().color(), ctx);
}

String UnresolvedColor::serialize() const { return value_ ? value_->cssText() : String(""); }

bool UnresolvedColor::operator==(const UnresolvedColor& o) const {
  if (value_ == o.value_) return true;
  return value_ && o.value_ && value_->equals(*o.value_);
}

StyleColor StyleColor::unresolvedMix(RefPtr<const UnresolvedColor> mix) {
  StyleColor s;
  s.kind_ = Kind::Unresolved;
  s.mix_ = std::move(mix);
  return s;
}

gfx::Color StyleColor::resolve(gfx::Color currentColor) const {
  switch (kind_) {
    case Kind::Absolute: return color_;
    case Kind::CurrentColor: return currentColor;
    case Kind::Unresolved: return mix_->resolve(currentColor, css::MediaEnvironment::ColorScheme::Light);
  }
  return currentColor;
}

bool StyleColor::operator==(const StyleColor& o) const {
  if (kind_ != o.kind_) return false;
  switch (kind_) {
    case Kind::Absolute:
      return color_ == o.color_ && (form_ == o.form_ || (form_ && o.form_ && form_->equals(*o.form_)));
    case Kind::CurrentColor: return true;
    case Kind::Unresolved: return mix_ == o.mix_ || (mix_ && o.mix_ && *mix_ == *o.mix_);
  }
  return false;
}

// --- applied text decorations -----------------------------------------------------------

const std::vector<AppliedTextDecoration>& AppliedTextDecorations::list() const {
  static const std::vector<AppliedTextDecoration> kEmpty;
  return list_ ? *list_ : kEmpty;
}

uint8_t AppliedTextDecorations::linesInEffect() const {
  uint8_t lines = 0;
  for (const AppliedTextDecoration& d : list()) lines |= d.lines;
  return lines;
}

void AppliedTextDecorations::add(const AppliedTextDecoration& d) {
  auto next = std::make_shared<std::vector<AppliedTextDecoration>>(list());
  // Each decorating ancestor adds an entry, so script-built trees of nested decorated boxes would grow the lists
  // quadratically: past the cap the innermost entry absorbs further decorations (their lines stay in effect).
  constexpr size_t kMaxEntries = 64;
  if (next->size() >= kMaxEntries) {
    AppliedTextDecoration& last = next->back();
    const uint8_t lines = static_cast<uint8_t>(last.lines | d.lines);
    last = d;
    last.lines = lines;
  } else {
    next->push_back(d);
  }
  list_ = std::move(next);
}

void AppliedTextDecorations::overrideColors(gfx::Color c) {
  if (empty()) return;
  auto next = std::make_shared<std::vector<AppliedTextDecoration>>(*list_);
  for (AppliedTextDecoration& d : *next) d.color = c;
  list_ = std::move(next);
}

bool AppliedTextDecorations::operator==(const AppliedTextDecorations& o) const {
  return list_ == o.list_ || list() == o.list();
}

// --- images ---------------------------------------------------------------------------

void StyleImage::addObserver(StyleImageObserver* o) {
  if (o && std::find(observers_.begin(), observers_.end(), o) == observers_.end()) observers_.push_back(o);
}

void StyleImage::removeObserver(StyleImageObserver* o) {
  observers_.erase(std::remove(observers_.begin(), observers_.end(), o), observers_.end());
}

void StyleImage::notifyChanged() const {
  auto copy = observers_;
  for (auto* o : copy) o->styleImageChanged(*this);
}

void StyleImage::notifyFinished() const {
  auto copy = observers_;
  for (auto* o : copy) o->styleImageFinished(*this);
}

// --- StyleValueRef / maps -------------------------------------------------------------

static bool sameValue(const RefPtr<const css::CSSValue>& a, const RefPtr<const css::CSSValue>& b) {
  if (a == b) return true;
  return a && b && a->equals(*b);
}

StyleValueRef StyleValueRef::keyword(css::Keyword k) { return StyleValueRef(css::CSSKeywordValue::get(k)); }

StyleValueRef StyleValueRef::px(float v) { return StyleValueRef(css::CSSNumericValue::create(v, css::Unit::Px)); }

bool StyleValueRef::isKeyword(css::Keyword k) const { return value_ && value_->isKeyword(k); }

bool StyleValueRef::operator==(const StyleValueRef& o) const { return sameValue(value_, o.value_); }

const css::CSSValue* GenericValueMap::get(css::PropertyId id) const {
  auto it = entries_.find(id);
  return it == entries_.end() ? nullptr : it->second.get();
}

void GenericValueMap::set(css::PropertyId id, RefPtr<const css::CSSValue> value) {
  if (value) entries_[id] = std::move(value);
  else entries_.erase(id);
}

bool GenericValueMap::hasNonInherited() const {
  return std::any_of(entries_.begin(), entries_.end(), [](const auto& e) { return !css::isInherited(e.first); });
}

void GenericValueMap::removeNonInherited() {
  std::erase_if(entries_, [](const auto& e) { return !css::isInherited(e.first); });
}

bool GenericValueMap::operator==(const GenericValueMap& o) const {
  return std::equal(entries_.begin(), entries_.end(), o.entries_.begin(), o.entries_.end(),
                    [](const auto& a, const auto& b) { return a.first == b.first && sameValue(a.second, b.second); });
}

const css::CSSValue* CustomPropertyMap::get(const AtomicString& name) const {
  auto it = entries_.find(name);
  return it == entries_.end() ? nullptr : it->second.first.get();
}

void CustomPropertyMap::set(const AtomicString& name, RefPtr<const css::CSSValue> value, bool inherited) {
  if (value) entries_[name] = {std::move(value), inherited};
  else entries_.erase(name);
}

std::vector<AtomicString> CustomPropertyMap::names() const {
  std::vector<AtomicString> out;
  for (const auto& e : entries_) out.push_back(e.first);
  return out;
}

bool CustomPropertyMap::hasNonInherited() const {
  return std::any_of(entries_.begin(), entries_.end(), [](const auto& e) { return !e.second.second; });
}

void CustomPropertyMap::removeNonInherited() {
  std::erase_if(entries_, [](const auto& e) { return !e.second.second; });
}

bool CustomPropertyMap::operator==(const CustomPropertyMap& o) const {
  return std::equal(entries_.begin(), entries_.end(), o.entries_.begin(), o.entries_.end(), [](const auto& a, const auto& b) {
    return a.first == b.first && a.second.second == b.second.second && sameValue(a.second.first, b.second.first);
  });
}

void StyleDifference::merge(const StyleDifference& o) {
  reattach |= o.reattach;
  layout |= o.layout;
  positionedMovementOnly |= o.positionedMovementOnly;
  paint |= o.paint;
  composite |= o.composite;
  visualOverflow |= o.visualOverflow;
  textOrColor |= o.textOrColor;
  zIndex |= o.zIndex;
}

}  // namespace web::style
