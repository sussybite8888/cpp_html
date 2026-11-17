// Core computed-value types (docs/design/style.md §2.3). Created by w0-style; owned by style-cascade.
#include "style/style_types.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>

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

// --- custom property map (persistent treap) ---------------------------------------------

struct CustomPropertyMap::Node {
  AtomicString name;
  RefPtr<const css::CSSValue> value;
  bool inherited = true;
  uint64_t priority = 0;
  uint32_t size = 1;          // entries in this subtree
  uint32_t nonInherited = 0;  // entries in this subtree with inherited == false
  std::shared_ptr<const Node> left, right;
};

namespace {

using MapNode = CustomPropertyMap::Node;
using NodePtr = std::shared_ptr<const MapNode>;

uint64_t mix64(uint64_t z) {  // splitmix64's finalizer
  z += 0x9E3779B97F4A7C15ull;
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

// Heap priorities: a hash of the name's code units keyed by a per-process random seed, so a page cannot choose names
// that degenerate the treap (its expected depth is O(log n), and so is the recursion of split/merge/insert).
uint64_t treapPriority(const AtomicString& name) {
  static const uint64_t seed = [] {
    std::random_device device;
    return (static_cast<uint64_t>(device()) << 32) ^ device() ^
           static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
  }();
  uint64_t h = seed;
  StringView v = name.view();
  for (size_t i = 0; i < v.size(); ++i) h = mix64(h ^ v[i]);
  return mix64(h ^ v.size());
}

uint32_t sizeOf(const NodePtr& n) { return n ? n->size : 0; }
uint32_t nonInheritedOf(const NodePtr& n) { return n ? n->nonInherited : 0; }

// A copy of `n`'s entry over new children (the path copy).
NodePtr with(const MapNode& n, NodePtr left, NodePtr right) {
  auto out = std::make_shared<MapNode>();
  out->name = n.name;
  out->value = n.value;
  out->inherited = n.inherited;
  out->priority = n.priority;
  out->size = 1 + sizeOf(left) + sizeOf(right);
  out->nonInherited = (n.inherited ? 0 : 1) + nonInheritedOf(left) + nonInheritedOf(right);
  out->left = std::move(left);
  out->right = std::move(right);
  return out;
}

// Splits `t` into the entries before and after `name` (an entry named `name` is dropped).
void split(const NodePtr& t, const AtomicString& name, NodePtr& before, NodePtr& after) {
  if (!t) {
    before = after = nullptr;
    return;
  }
  if (t->name < name) {
    NodePtr rightBefore;
    split(t->right, name, rightBefore, after);
    before = with(*t, t->left, rightBefore);
  } else if (name < t->name) {
    NodePtr leftAfter;
    split(t->left, name, before, leftAfter);
    after = with(*t, leftAfter, t->right);
  } else {
    before = t->left;
    after = t->right;
  }
}

NodePtr merge(const NodePtr& a, const NodePtr& b) {  // every entry of a sorts before every entry of b
  if (!a) return b;
  if (!b) return a;
  if (a->priority >= b->priority) return with(*a, a->left, merge(a->right, b));
  return with(*b, merge(a, b->left), b->right);
}

NodePtr insert(const NodePtr& t, const MapNode& entry) {
  if (!t) return with(entry, nullptr, nullptr);
  if (entry.priority > t->priority) {
    NodePtr before, after;
    split(t, entry.name, before, after);
    return with(entry, before, after);
  }
  if (entry.name < t->name) return with(*t, insert(t->left, entry), t->right);
  if (t->name < entry.name) return with(*t, t->left, insert(t->right, entry));
  return with(entry, t->left, t->right);  // same name, hence same priority: replace in place
}

NodePtr erase(const NodePtr& t, const AtomicString& name) {
  if (!t) return t;
  if (name < t->name) {
    NodePtr left = erase(t->left, name);
    return left == t->left ? t : with(*t, left, t->right);
  }
  if (t->name < name) {
    NodePtr right = erase(t->right, name);
    return right == t->right ? t : with(*t, t->left, right);
  }
  return merge(t->left, t->right);
}

// In-order visit without recursion.
template <class F>
void forEachEntry(const NodePtr& root, F&& f) {
  std::vector<const MapNode*> stack;
  const MapNode* n = root.get();
  while (n || !stack.empty()) {
    while (n) {
      stack.push_back(n);
      n = n->left.get();
    }
    n = stack.back();
    stack.pop_back();
    f(*n);
    n = n->right.get();
  }
}

}  // namespace

const css::CSSValue* CustomPropertyMap::get(const AtomicString& name) const {
  for (const Node* n = root_.get(); n;) {
    if (name == n->name) return n->value.get();
    n = name < n->name ? n->left.get() : n->right.get();
  }
  return nullptr;
}

void CustomPropertyMap::set(const AtomicString& name, RefPtr<const css::CSSValue> value, bool inherited) {
  if (!value) {
    root_ = erase(root_, name);
    return;
  }
  Node entry;
  entry.name = name;
  entry.value = std::move(value);
  entry.inherited = inherited;
  entry.priority = treapPriority(name);
  root_ = insert(root_, entry);
}

std::vector<AtomicString> CustomPropertyMap::names() const {
  std::vector<AtomicString> out;
  out.reserve(size());
  forEachEntry(root_, [&](const Node& n) { out.push_back(n.name); });
  return out;
}

size_t CustomPropertyMap::size() const { return sizeOf(root_); }

bool CustomPropertyMap::hasNonInherited() const { return nonInheritedOf(root_) != 0; }

void CustomPropertyMap::removeNonInherited() {
  if (!hasNonInherited()) return;
  NodePtr kept;
  forEachEntry(root_, [&](const Node& n) {
    if (n.inherited) kept = insert(kept, n);
  });
  root_ = std::move(kept);
}

namespace {

// Two treaps built from the same parent map share the subtrees neither changed (path copying): compared node by node,
// a shared subtree is equal at once. Equal maps of distinct (name, priority) keys have the same shape, so this finds
// equality in time proportional to what differs; a false answer (or a priority tie) falls back to the in-order walk.
bool sameTree(const MapNode* a, const MapNode* b, int depth) {
  if (a == b) return true;
  if (!a || !b || depth > 256 || a->size != b->size) return false;
  if (!(a->name == b->name) || a->inherited != b->inherited || !sameValue(a->value, b->value)) return false;
  return sameTree(a->left.get(), b->left.get(), depth + 1) && sameTree(a->right.get(), b->right.get(), depth + 1);
}

}  // namespace

bool CustomPropertyMap::operator==(const CustomPropertyMap& o) const {
  if (root_ == o.root_) return true;
  if (size() != o.size()) return false;
  if (sameTree(root_.get(), o.root_.get(), 0)) return true;
  std::vector<const Node*> a, b;
  a.reserve(size());
  b.reserve(size());
  forEachEntry(root_, [&](const Node& n) { a.push_back(&n); });
  forEachEntry(o.root_, [&](const Node& n) { b.push_back(&n); });
  for (size_t i = 0; i < a.size(); ++i) {
    if (!(a[i]->name == b[i]->name) || a[i]->inherited != b[i]->inherited || !sameValue(a[i]->value, b[i]->value)) {
      return false;
    }
  }
  return true;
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
