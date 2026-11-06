// AnchorEvaluator: anchor() and anchor-size() (CSS Anchor Positioning 1 §3.2-§4.1) for one out-of-flow box.
#include <algorithm>
#include <cmath>
#include <vector>

#include "css/values/css_value.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "layout/fragment/fragment_data.h"
#include "layout/layout_object.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "style/computed_style.h"

namespace web::layout {

namespace {

bool startIsLowOnAxis(WritingDirectionMode wd, bool horizontalAxis) {
  if (horizontalAxis) return wd.isHorizontal() ? wd.isLtr() : !wd.isFlippedBlocks();
  return wd.isHorizontal() || !wd.isInlineReversedPhysically();
}

PhysicalSide lowOf(bool horizontalAxis) { return horizontalAxis ? PhysicalSide::Left : PhysicalSide::Top; }

LayoutUnit edge(const PhysicalRect& r, PhysicalSide s) {
  switch (s) {
    case PhysicalSide::Left: return r.x();
    case PhysicalSide::Right: return r.right();
    case PhysicalSide::Top: return r.y();
    case PhysicalSide::Bottom: return r.bottom();
  }
  return LayoutUnit();
}

// A percentage inside calc() in the side of anchor(): only percentages can be there.
class PercentOnly final : public css::CalcResolver {
 public:
  double lengthToPx(double v, css::Unit) const override { return v; }
  std::optional<double> percentageBase() const override { return 100.0; }
};

// §2.4: of two boxes of one tree, whether `a` comes first in tree order.
bool isBefore(const LayoutObject* a, const LayoutObject* b) {
  if (a == b) return false;
  std::vector<const LayoutObject*> chainA, chainB;
  for (const LayoutObject* o = a; o; o = o->parent()) chainA.push_back(o);
  for (const LayoutObject* o = b; o; o = o->parent()) chainB.push_back(o);
  size_t i = chainA.size(), j = chainB.size();
  while (i > 0 && j > 0 && chainA[i - 1] == chainB[j - 1]) { --i; --j; }
  if (i == 0) return true;   // a is an ancestor of b
  if (j == 0) return false;
  for (const LayoutObject* o = chainA[i - 1]->nextSibling(); o; o = o->nextSibling())
    if (o == chainB[j - 1]) return true;
  return false;
}

// §2.3 anchor-scope: the nearest box around (or at) this one that scopes the name; both sides of a lookup have to have the same
// one (Blink's AnchorScopedName). `display:contents` has no box to go by here.
const LayoutObject* anchorScopeRoot(const LayoutObject& object, const AtomicString& name) {
  for (const LayoutObject* o = &object; o; o = o->parent()) {
    const style::AnchorScope& scope = o->style().anchorScope();
    if (scope.mode == style::AnchorScope::Mode::All) return o;
    if (scope.mode == style::AnchorScope::Mode::Names && std::find(scope.names.begin(), scope.names.end(), name) != scope.names.end()) return o;
  }
  return nullptr;
}

const dom::Node* nodeOf(const LayoutObject& object) {
  for (const LayoutObject* o = &object; o; o = o->parent())
    if (o->node()) return o->node();
  return nullptr;
}

// §2.1 tree-scoped names, as measured: a reference finds a name of its own tree only, not of the trees around it either. The computed
// value does not say what tree a name came from (a contract change request), so it goes by the anchor's own tree, or by the tree inside
// it for a shadow host (`:host{anchor-name}`, which is what a host's name mostly is), or around it for an element with a `part`
// (`::part(x){anchor-name}`). A host's or part's name from its own tree is thus seen from one tree too many.
bool isNameVisibleFrom(const LayoutObject& anchor, const dom::TreeScope& boxTree) {
  const dom::Node* node = nodeOf(anchor);
  if (!node || &node->treeScope() == &boxTree) return true;
  if (!node->isElementNode()) return false;
  const auto& element = *static_cast<const dom::Element*>(node);
  if (const dom::ShadowRoot* root = element.authorShadowRoot(); root && &root->treeScope() == &boxTree) return true;
  if (element.getAttribute(AtomicString("part")).isNull()) return false;
  for (const dom::TreeScope* t = node->treeScope().parentTreeScope(); t; t = t->parentTreeScope())
    if (t == &boxTree) return true;
  return false;
}

}  // namespace

AnchorEvaluator::AnchorEvaluator(const AnchorQuery& query, const LayoutBox& box, const LayoutBox& cb, PhysicalRect cbRect,
                                 WritingDirectionMode wd, AnchorLookupHost& host)
    : query_(query), host_(host), box_(box), containingBlock_(cb), containingBlockRect_(cbRect), writingDirection_(wd),
      selfWritingDirection_(box.style().writingDirection()) {}

void AnchorEvaluator::setProperty(PropertyKind kind, PhysicalSide side, LayoutUnit percentBase) {
  kind_ = kind;
  side_ = side;
  percentBase_ = percentBase;
}

double AnchorEvaluator::lengthToPx(double value, css::Unit unit) const {
  if (unit == css::Unit::Em) return value * box_.style().computedFontSize();
  return css::isAbsolute(unit) ? css::toCanonical(value, unit) : value;
}

std::optional<double> AnchorEvaluator::percentageBase() const { return percentBase_.toDouble(); }

// §2.4: the last in tree order of the anchors of that name that the box can have. That goes by the last containing block
// on the anchor's way up to the box's: if that one is out of flow as well, it has to come before the box (it is not laid out
// yet otherwise, Blink's AnchorQuery says the same with is_out_of_flow). In flow it is laid out by now in any case.
const AnchorReference* AnchorEvaluator::findAnchor(const AtomicString& name) const {
  // §2.3: inside the box itself there is nothing it can have.
  const LayoutObject* scope = anchorScopeRoot(box_, name);
  if (scope == &box_) return nullptr;
  const dom::Node* boxNode = nodeOf(box_);
  const auto inScope = [&](const AnchorReference& r) {
    return anchorScopeRoot(*r.anchor, name) == scope && (!boxNode || isNameVisibleFrom(*r.anchor, boxNode->treeScope()));
  };
  const auto acceptable = [&](const AnchorReference& r) {
    const LayoutObject* last = r.anchor;
    int depth = 0;
    while (last && last != &box_ && last->containingBlock() != &containingBlock_ && ++depth < 100000) last = last->containingBlock();
    if (!last || last == &box_) return false;
    return !(last->isOutOfFlowPositioned() && !last->isListMarker()) || isBefore(last, &box_);
  };
  const AnchorReference* best = nullptr;
  bool rejected = false;
  if (const std::vector<AnchorReference>* list = query_.candidates(name)) {
    for (auto it = list->rbegin(); it != list->rend(); ++it) {
      if (!inScope(*it)) {
        rejected = true;
      } else if (acceptable(*it)) {
        best = &*it;
        break;
      }
    }
  }
  if (const std::vector<AnchorReference>* more = host_.anchorsBeyondQuery(scope, name, rejected)) {
    // In the order of the fragments, which have what is out of flow last.
    for (const AnchorReference& r : *more) {
      if (inScope(r) && acceptable(r) && (!best || isBefore(best->anchor, r.anchor))) best = &r;
    }
  }
  return best ? host_.withTransforms(*best) : nullptr;
}

const AnchorReference* AnchorEvaluator::referenceFor(const css::CalcNode& n) const {
  if (n.extra()) {
    for (const auto& item : n.extra()->to<css::CSSValueList>().items())
      if (item->is<css::CSSCustomIdentValue>()) return findAnchor(item->to<css::CSSCustomIdentValue>().value());
  }
  return defaultAnchor_;
}

std::optional<double> AnchorEvaluator::anchor(const css::CalcNode& n) const {
  usedAnchor_ = true;
  std::optional<double> v = n.op() == css::CalcOp::Anchor ? anchorPosition(n) : anchorSize(n);
  if (!v && n.children().empty()) invalid_ = true;
  return v;
}

// §3.2 anchor(): the position of a side of the anchor, as the value of the inset it is on. Under a try tactic the side changes
// with the inset, so that a value means the same relative to the box: the keyword is resolved for the inset as written, and
// where that side went is what counts (§5.1).
std::optional<double> AnchorEvaluator::anchorPosition(const css::CalcNode& n) const {
  if (kind_ != PropertyKind::Inset) return std::nullopt;
  const AnchorReference* reference = referenceFor(n);
  if (!reference) return std::nullopt;
  const PhysicalSide written = transform_.inverse(side_);
  const bool writtenHorizontal = isHorizontalSide(written);
  const css::CSSValue* sideValue = nullptr;
  if (n.extra()) {
    for (const auto& item : n.extra()->to<css::CSSValueList>().items())
      if (!item->is<css::CSSCustomIdentValue>()) sideValue = item.get();
  }
  if (!sideValue) return std::nullopt;
  const PhysicalSide lowWritten = lowOf(writtenHorizontal);
  const PhysicalSide highWritten = oppositeSide(lowWritten);
  const auto startSide = [&](WritingDirectionMode wd) { return startIsLowOnAxis(wd, writtenHorizontal) ? lowWritten : highWritten; };
  std::optional<PhysicalSide> sideOfAnchor;
  double percent = 0;
  if (sideValue->is<css::CSSKeywordValue>()) {
    switch (sideValue->to<css::CSSKeywordValue>().keyword()) {
      case css::Keyword::Left: if (!writtenHorizontal) return std::nullopt; sideOfAnchor = PhysicalSide::Left; break;
      case css::Keyword::Right: if (!writtenHorizontal) return std::nullopt; sideOfAnchor = PhysicalSide::Right; break;
      case css::Keyword::Top: if (writtenHorizontal) return std::nullopt; sideOfAnchor = PhysicalSide::Top; break;
      case css::Keyword::Bottom: if (writtenHorizontal) return std::nullopt; sideOfAnchor = PhysicalSide::Bottom; break;
      case css::Keyword::Inside: sideOfAnchor = written; break;
      case css::Keyword::Outside: sideOfAnchor = oppositeSide(written); break;
      case css::Keyword::Start: sideOfAnchor = startSide(writingDirection_); break;
      case css::Keyword::End: sideOfAnchor = oppositeSide(startSide(writingDirection_)); break;
      case css::Keyword::SelfStart: sideOfAnchor = startSide(selfWritingDirection_); break;
      case css::Keyword::SelfEnd: sideOfAnchor = oppositeSide(startSide(selfWritingDirection_)); break;
      case css::Keyword::Center: percent = 50; break;
      default: return std::nullopt;
    }
  } else if (sideValue->is<css::CSSNumericValue>()) {
    percent = sideValue->to<css::CSSNumericValue>().value();
  } else if (sideValue->is<css::CSSCalcValue>()) {
    percent = css::evaluateCalc(sideValue->to<css::CSSCalcValue>().root(), PercentOnly());
    if (std::isnan(percent)) return std::nullopt;
  } else {
    return std::nullopt;
  }
  // As measured: a value that stays on its inset keeps its side, whatever the tactic does to others.
  const TryTransform sides = written == side_ ? TryTransform() : sideTransform_;
  double position;
  if (sideOfAnchor) {
    position = edge(reference->rect, sides.apply(*sideOfAnchor)).toDouble();
  } else {
    // A percentage goes from the start of the containing block's writing mode along the axis.
    const PhysicalSide from = sides.apply(startSide(writingDirection_));
    const double a = edge(reference->rect, from).toDouble(), b = edge(reference->rect, oppositeSide(from)).toDouble();
    position = a + (b - a) * percent / 100.0;
  }
  // The value of the inset: from the side of the containing block it is on.
  const double containing = edge(containingBlockRect_, side_).toDouble();
  return side_ == PhysicalSide::Left || side_ == PhysicalSide::Top ? position - containing : containing - position;
}

// §4.1 anchor-size(): a size of the anchor. Without a keyword, along the axis of the property it is on.
std::optional<double> AnchorEvaluator::anchorSize(const css::CalcNode& n) const {
  const AnchorReference* reference = referenceFor(n);
  if (!reference) return std::nullopt;
  bool horizontal = isHorizontalSide(side_);
  if (n.extra()) {
    for (const auto& item : n.extra()->to<css::CSSValueList>().items()) {
      if (!item->is<css::CSSKeywordValue>()) continue;
      bool written = horizontal;
      switch (item->to<css::CSSKeywordValue>().keyword()) {
        case css::Keyword::Width: written = true; break;
        case css::Keyword::Height: written = false; break;
        case css::Keyword::Block: written = !writingDirection_.isHorizontal(); break;
        case css::Keyword::Inline: written = writingDirection_.isHorizontal(); break;
        case css::Keyword::SelfBlock: written = !selfWritingDirection_.isHorizontal(); break;
        case css::Keyword::SelfInline: written = selfWritingDirection_.isHorizontal(); break;
        default: return std::nullopt;
      }
      horizontal = transform_.swapsAxes() ? !written : written;
    }
  }
  return (horizontal ? reference->rect.width() : reference->rect.height()).toDouble();
}

}  // namespace web::layout
