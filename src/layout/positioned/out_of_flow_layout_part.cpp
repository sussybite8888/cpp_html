// OutOfFlowLayoutPart (CSS Position 3 §4, CSS Anchor Positioning 1 §2-§7, docs/design/layout.md §11). What a candidate goes
// through, for its base style and, while it overflows, for each of its position-try-fallbacks:
//   1. the style of the attempt: @position-try declarations from style, then the try tactics, then anchor() and
//      anchor-size() turned into lengths, because the algorithms read lengths from the style of the box;
//   2. per physical axis the containing block (position-area: the grid area), the inset-modified containing block
//      (oof_geometry.h), alignment and margins;
//   3. layout of the box in a space that says how an auto size behaves, and its place from the size that came out.
// All geometry is physical and relative to the border box of the fragment being built. Chrome 156's behaviour where the
// spec leaves room is measured in tests/probes/layout-positioned.
#include "layout/positioned/out_of_flow_layout_part.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "dom/element.h"
#include "html/elements/interactive/popover.h"
#include "layout/fragment/box_fragment_builder.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/inline/lines/logical_line_builder.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "layout/positioned/oof_geometry.h"
#include "layout/positioned/position_try.h"
#include "layout/scroll/scrollable_area.h"
#include "style/types/anchor.h"
#include "style/types/box.h"
#include "style/types/flex.h"

namespace web::layout {

// The part needs what the builder has been given so far: the anchors and the inline boxes among its children have no
// other place before toBoxFragment(). BoxFragmentBuilder has no accessor for them and is not this package's (contract change
// request in the report: `children()`, `extensionData()`), so this reads the members the way the language allows an
// explicit instantiation to name them. It goes away with the accessors.
template <auto ChildrenMember, auto ExtensionMember>
struct BuilderInternals {
  friend auto& childrenOf(BoxFragmentBuilder& b) { return b.*ChildrenMember; }
  friend bool hasExtensionData(const BoxFragmentBuilder& b) { return (b.*ExtensionMember) != nullptr; }
};
auto& childrenOf(BoxFragmentBuilder&);
bool hasExtensionData(const BoxFragmentBuilder&);
template struct BuilderInternals<&BoxFragmentBuilder::children_, &BoxFragmentBuilder::extensionData_>;

namespace {

// Every fallback of a box lays it out, with whatever is inside it, again. In boxes nested in boxes with fallbacks of other sizes
// that multiplies per level: past this many attempts in one top-level run of the part a box gets its base style.
constexpr int kMaxAttemptsPerRun = 2000;
thread_local int gAttemptsLeft = 0;
thread_local int gRunDepth = 0;

// Keeps a box that depends on anchors from simplified layout (BlockNode::layout goes through the whole box when its fragment
// has extension data): an out-of-flow anchor that changed moves it too, while it is clean itself.
struct HasAnchoredChildrenData final : FragmentExtensionData {};

enum Axis { kX = 0, kY = 1 };

PhysicalSide lowSide(Axis a) { return a == kX ? PhysicalSide::Left : PhysicalSide::Top; }
PhysicalSide highSide(Axis a) { return a == kX ? PhysicalSide::Right : PhysicalSide::Bottom; }
Axis axisOf(PhysicalSide s) { return isHorizontalSide(s) ? kX : kY; }
bool isLowSide(PhysicalSide s) { return s == PhysicalSide::Left || s == PhysicalSide::Top; }

// Whether a writing mode's inline or block start, whichever lies along this axis, has the low coordinate.
bool startIsLow(WritingDirectionMode wd, Axis a) {
  if (a == kX) return wd.isHorizontal() ? wd.isLtr() : !wd.isFlippedBlocks();
  return wd.isHorizontal() || !wd.isInlineReversedPhysically();
}

bool isBlockAxisOf(WritingDirectionMode wd, Axis a) { return wd.isHorizontal() == (a == kY); }

LayoutUnit edgeOf(const PhysicalRect& r, PhysicalSide s) {
  switch (s) {
    case PhysicalSide::Left: return r.x();
    case PhysicalSide::Right: return r.right();
    case PhysicalSide::Top: return r.y();
    case PhysicalSide::Bottom: return r.bottom();
  }
  return LayoutUnit();
}

const style::Length& insetOf(const style::ComputedStyle& s, PhysicalSide side) {
  switch (side) {
    case PhysicalSide::Left: return s.left();
    case PhysicalSide::Right: return s.right();
    case PhysicalSide::Top: return s.top();
    case PhysicalSide::Bottom: return s.bottom();
  }
  return s.left();
}

const style::Length& marginOf(const style::ComputedStyle& s, PhysicalSide side) {
  switch (side) {
    case PhysicalSide::Left: return s.marginLeft();
    case PhysicalSide::Right: return s.marginRight();
    case PhysicalSide::Top: return s.marginTop();
    case PhysicalSide::Bottom: return s.marginBottom();
  }
  return s.marginLeft();
}

// What LayoutResult caches for a box goes by its space, and with that by the sizes the style gave it.
bool sameSizing(const style::ComputedStyle& a, const style::ComputedStyle& b) {
  return a.width() == b.width() && a.height() == b.height() && a.minWidth() == b.minWidth() &&
         a.minHeight() == b.minHeight() && a.maxWidth() == b.maxWidth() && a.maxHeight() == b.maxHeight() &&
         a.marginLeft() == b.marginLeft() && a.marginRight() == b.marginRight() && a.marginTop() == b.marginTop() &&
         a.marginBottom() == b.marginBottom();
}

// The anchors found so far by one run of the part, for all of its candidates.
struct PartAnchors {
  AnchorQuery query;
  size_t childrenSeen = 0;
  // Walks of fragments the query has no answer from: by what was walked, the name, and what the builder had at the time (a fragment
  // below the builder stays what it is). A map's values stay where they are.
  std::map<std::tuple<const LayoutObject*, AtomicString, size_t>, std::vector<AnchorReference>> walked;
  // A hostile page has boxes in the thousands ask for the anchors of as big a subtree: such an anchor goes unfound.
  int walkBudget = 2000000;
};

class CandidateLayout final : public AnchorLookupHost {
 public:
  CandidateLayout(BoxFragmentBuilder& builder, const ConstraintSpace& space, const OutOfFlowCandidate& c, PartAnchors& anchors)
      : builder_(builder), space_(space), candidate_(c), box_(c.node.box()), anchors_(anchors), query_(anchors.query),
        wd_(builder.writingDirection()), converter_(wd_, builder.physicalSize()), baseStyle_(box_->styleRef()) {}

  void run();

  const std::vector<AnchorReference>* anchorsBeyondQuery(const LayoutObject* scope, const AtomicString& name, bool queryRejected) override;
  const AnchorReference* withTransforms(const AnchorReference&) override;

 private:
  struct Attempt {
    std::shared_ptr<const style::ComputedStyle> style;
    OutOfFlowAxisInput input[2];
    OutOfFlowAxisRange range[2];
    PhysicalRect containingRect;
    RefPtr<const LayoutResult> result;
    PhysicalOffset offset;
    bool overflows = false;
    bool usesAnchorX = false, usesAnchorY = false;
    const AnchorReference* defaultAnchor = nullptr;
  };

  PhysicalRect containingBlockRect() const;
  std::optional<PhysicalRect> inlineContainingBlockRect(const LayoutInline&) const;
  const LayoutObject* implicitAnchor() const;
  void updateAnchorQuery();
  std::optional<PhysicalRect> rectOfDescendant(const LayoutObject&) const;
  std::optional<PhysicalOffset> offsetInBuilder(const LayoutBox&) const;
  const AnchorReference* defaultAnchor(const style::ComputedStyle&, const AnchorEvaluator&, bool hasPositionArea);

  bool prepare(const TryOption&, Attempt&);
  void substituteAnchorFunctions(Attempt&, AnchorEvaluator&);
  void fillAxis(Attempt&, Axis, const TryOption&, std::optional<std::pair<int, int>> areaRange);
  void layoutAndPlace(Attempt&, bool hideBox);
  bool isHiddenByPositionVisibility(const Attempt&) const;
  bool containerScrolls() const {
    const LayoutBox* c = builder_.node().box();
    return !box_->isFixedPositioned() && (c->isView() || isScrollContainerAfterPropagation(*c));
  }
  void setStaticRect(OutOfFlowAxisInput&, Axis) const;
  void commit(const Attempt&, int chosenOption);
  PhysicalRect scrollableContents() const;

  BoxFragmentBuilder& builder_;
  const ConstraintSpace& space_;
  const OutOfFlowCandidate& candidate_;
  LayoutBox* box_;
  PartAnchors& anchors_;
  AnchorQuery& query_;
  WritingDirectionMode wd_;
  WritingModeConverter converter_;
  std::shared_ptr<const style::ComputedStyle> baseStyle_;
  PhysicalRect originalContainingRect_;
  AnchorReference implicitReference_;
  std::map<const LayoutObject*, AnchorReference> transformed_;
  std::shared_ptr<const style::ComputedStyle> lastLaidOut_;
  bool needsOverflowCheck_ = false;
};

// --- The containing block -----------------------------------------------------------------------------------------------

// CSS 2.1 §10.1 item 4: the padding box of the nearest positioned ancestor, or an inline box's (below).
PhysicalRect CandidateLayout::containingBlockRect() const {
  const LayoutObject* p = box_->parent();
  const bool fixed = box_->isFixedPositioned();
  while (p && !(fixed ? p->canContainFixedPositionObjects() : p->canContainAbsolutePositionObjects())) p = p->parent();
  if (p && p->isInline() && !builder_.node().box()->isView()) {
    if (auto rect = inlineContainingBlockRect(static_cast<const LayoutInline&>(*p))) return *rect;
  }
  const PhysicalSize size = builder_.physicalSize();
  const PhysicalBoxStrut b = builder_.borders().toPhysical(wd_);
  const PhysicalBoxStrut sb = builder_.scrollbars().toPhysical(wd_);
  PhysicalRect r;
  r.offset = {b.left + sb.left, b.top + sb.top};
  r.size = {(size.width - b.horizontalSum() - sb.horizontalSum()).clampNegativeToZero(),
            (size.height - b.verticalSum() - sb.verticalSum()).clampNegativeToZero()};
  return r;
}

// CSS 2.1 §10.1 item 4 (and undefined there for an inline split over lines): from the inline start and the block start of
// its padding boxes on the first line to the inline end and the block end of those on the last line, and no size where
// that turns out inverted (Blink's ComputeInlineContainerGeometry, as measured).
std::optional<PhysicalRect> CandidateLayout::inlineContainingBlockRect(const LayoutInline& container) const {
  std::optional<PhysicalRect> first, last;
  const auto collect = [&](const PhysicalFragment& line, PhysicalOffset lineOffset) {
    std::optional<PhysicalRect> rect;
    std::vector<std::pair<const PhysicalFragment*, PhysicalOffset>> pending{{&line, lineOffset}};
    while (!pending.empty()) {
      auto [fragment, offset] = pending.back();
      pending.pop_back();
      const std::vector<PhysicalFragmentLink>* children = nullptr;
      if (fragment->isLineBox()) {
        children = &static_cast<const PhysicalLineBoxFragment*>(fragment)->children();
      } else if (fragment->isBox()) {
        const auto* b = static_cast<const PhysicalBoxFragment*>(fragment);
        if (!b->isInlineBox()) continue;
        if (b->layoutObject() == &container) {
          const PhysicalRect padding = b->paddingBoxRect().moved(offset);
          if (rect) rect->uniteEvenIfEmpty(padding);
          else rect = padding;
          continue;
        }
        children = &b->children();
      }
      if (!children) continue;
      for (const PhysicalFragmentLink& link : *children) pending.emplace_back(link.fragment.get(), offset + link.offset);
    }
    if (!rect) return;
    if (!first) first = rect;
    last = rect;
  };
  for (const auto& child : childrenOf(builder_)) {
    if (!child.fragment->isLineBox()) continue;
    collect(*child.fragment, converter_.toPhysical(child.offset, child.fragment->size()));
  }
  if (!first) return std::nullopt;
  const bool xStartIsFirst = startIsLow(wd_, kX), yStartIsFirst = startIsLow(wd_, kY);
  const PhysicalRect& xLow = xStartIsFirst ? *first : *last;
  const PhysicalRect& xHigh = xStartIsFirst ? *last : *first;
  const PhysicalRect& yLow = yStartIsFirst ? *first : *last;
  const PhysicalRect& yHigh = yStartIsFirst ? *last : *first;
  return PhysicalRect{{xLow.x(), yLow.y()},
                      {(xHigh.right() - xLow.x()).clampNegativeToZero(), (yHigh.bottom() - yLow.y()).clampNegativeToZero()}};
}

// --- Anchors --------------------------------------------------------------------------------------------------------------

// CSS Anchor Positioning 1 §2: the anchors of what the builder has so far, as BoxFragmentBuilder::propagateAnchorQuery will
// have them at the end. The list grows as candidates are laid out, so each child is looked at once.
void CandidateLayout::updateAnchorQuery() {
  auto& children = childrenOf(builder_);
  for (size_t& seen = anchors_.childrenSeen; seen < children.size(); ++seen) {
    const auto& child = children[seen];
    AnchorQuery* q = &query_;
    const PhysicalOffset offset = converter_.toPhysical(child.offset, child.fragment->size());
    std::vector<std::pair<const PhysicalFragment*, PhysicalOffset>> pending{{child.fragment.get(), offset}};
    while (!pending.empty()) {
      auto [fragment, at] = pending.back();
      pending.pop_back();
      if (fragment->isLineBox()) {
        const auto& links = static_cast<const PhysicalLineBoxFragment*>(fragment)->children();
        for (auto it = links.rbegin(); it != links.rend(); ++it) pending.emplace_back(it->fragment.get(), at + it->offset);
        continue;
      }
      if (!fragment->isBox()) continue;
      const auto& b = *static_cast<const PhysicalBoxFragment*>(fragment);
      const LayoutObject* object = b.layoutObject();
      const style::AnchorScope* scope = object ? &object->style().anchorScope() : nullptr;
      if (b.anchorQuery() && !b.anchorQuery()->isEmpty()) q->merge(*b.anchorQuery(), at, scope);
      if (!object) continue;
      for (const AtomicString& name : object->style().anchorName()) {
        const bool scoped = scope->mode == style::AnchorScope::Mode::All ||
                            (scope->mode == style::AnchorScope::Mode::Names &&
                             std::find(scope->names.begin(), scope->names.end(), name) != scope->names.end());
        if (scoped) continue;
        q->set(name, {object, {at, b.size()}, 0, object->isOutOfFlowPositioned() && !object->isListMarker()}, nullptr);
      }
    }
  }
}

// §2.3: a query stops at the scope of a name, so a box inside that scope with its containing block outside finds what is there in the
// fragments below the scope. So does a lookup whose query entries may have hidden others of its scope or tree.
const std::vector<AnchorReference>* CandidateLayout::anchorsBeyondQuery(const LayoutObject* scope, const AtomicString& name, bool queryRejected) {
  const LayoutBox* container = builder_.node().box();
  const LayoutObject* below = scope && scope != container ? scope->parent() : nullptr;
  while (below && below != container) below = below->parent();
  if (!below && !queryRejected) return nullptr;  // The query has everything from below the containing block.
  const LayoutObject* start = below ? scope : container;
  while (start && !start->isBox()) start = start->parent();
  if (!start) return nullptr;
  const auto& startBox = static_cast<const LayoutBox&>(*start);
  auto& children = childrenOf(builder_);
  const bool fromBuilder = &startBox == container;
  auto [entry, isNew] = anchors_.walked.try_emplace({start, name, fromBuilder ? children.size() : 0});
  std::vector<AnchorReference>& found = entry->second;
  if (!isNew) return &found;

  std::vector<std::pair<const PhysicalFragment*, PhysicalOffset>> pending;
  if (fromBuilder) {
    for (auto it = children.rbegin(); it != children.rend(); ++it)
      pending.emplace_back(it->fragment.get(), converter_.toPhysical(it->offset, it->fragment->size()));
  } else {
    const PhysicalBoxFragment* fragment = startBox.firstFragment();
    const std::optional<PhysicalOffset> offset = offsetInBuilder(startBox);
    if (!fragment || !offset) return &found;
    pending.emplace_back(fragment, *offset);
  }
  std::unordered_map<const LayoutObject*, size_t> at;
  while (!pending.empty() && anchors_.walkBudget-- > 0) {
    auto [fragment, offset] = pending.back();
    pending.pop_back();
    const std::vector<PhysicalFragmentLink>* links = nullptr;
    if (fragment->isLineBox()) {
      links = &static_cast<const PhysicalLineBoxFragment*>(fragment)->children();
    } else if (fragment->isBox()) {
      const auto& b = *static_cast<const PhysicalBoxFragment*>(fragment);
      links = &b.children();
      const LayoutObject* object = b.layoutObject();
      const std::vector<AtomicString>* names = object ? &object->style().anchorName() : nullptr;
      if (names && std::find(names->begin(), names->end(), name) != names->end()) {
        const PhysicalRect rect{offset, b.size()};
        const auto [known, added] = at.try_emplace(object, found.size());
        if (added) found.push_back({object, rect, 0, object->isOutOfFlowPositioned() && !object->isListMarker()});
        else found[known->second].rect.uniteEvenIfEmpty(rect);
      }
    }
    if (!links) continue;
    for (auto it = links->rbegin(); it != links->rend(); ++it) pending.emplace_back(it->fragment.get(), offset + it->offset);
  }
  return &found;
}

// §2.4 and as measured: the rectangle of an anchor is its bounding box after the transforms of the anchor and of what is around it, up
// to the containing block, whose own transform moves the box with it. The box's own offset was all that the fragments had.
const AnchorReference* CandidateLayout::withTransforms(const AnchorReference& reference) {
  const LayoutBox* container = builder_.node().box();
  const LayoutObject* first = reference.anchor;
  while (first && !first->isBox()) first = first->parent();
  if (!first) return &reference;
  const auto hasTransform = [](const LayoutBox& b) {
    const style::ComputedStyle& s = b.style();
    return !s.transform().empty() || s.translate() || s.rotate() || s.scale() || s.offsetPath().kind != style::ShapeSource::Kind::None;
  };
  // The boxes below the fragment being built know where they are; what is in it so far, offsetInBuilder() finds.
  bool any = false;
  const LayoutBox* top = nullptr;
  for (const LayoutBox* b = static_cast<const LayoutBox*>(first); b && b != container; b = b->fragmentContainer()) {
    any = any || hasTransform(*b);
    top = b;
  }
  if (!any) return &reference;
  const auto known = transformed_.find(reference.anchor);
  if (known != transformed_.end()) return &known->second;
  const std::optional<PhysicalOffset> topOffset = offsetInBuilder(*top);
  if (!topOffset) return &reference;
  // For a box its own space, for an inline that of the box it is in.
  PhysicalRect local = reference.rect;
  if (reference.anchor->isBox()) {
    local.offset = {};
  } else {
    const std::optional<PhysicalOffset> offset = offsetInBuilder(*static_cast<const LayoutBox*>(first));
    if (!offset) return &reference;
    local.offset -= *offset;
  }
  gfx::DoubleQuad quad = mapLocalRectToAncestor(*reference.anchor, local, top, 0);
  const gfx::Transform topTransform = transformForBox(*top);
  for (gfx::DoublePoint* point : {&quad.p1, &quad.p2, &quad.p3, &quad.p4}) {
    if (const auto moved = topTransform.mapPoint(*point)) *point = *moved;
    point->x += topOffset->left.toDouble();
    point->y += topOffset->top.toDouble();
  }
  const gfx::DoubleRect mapped = quad.boundingBox();
  AnchorReference result = reference;
  // In Blink too the rectangle encloses the quad.
  const LayoutUnit x = LayoutUnit::fromFloatFloor(static_cast<float>(mapped.x)), y = LayoutUnit::fromFloatFloor(static_cast<float>(mapped.y));
  result.rect = {{x, y}, {LayoutUnit::fromFloatCeil(static_cast<float>(mapped.right())) - x, LayoutUnit::fromFloatCeil(static_cast<float>(mapped.bottom())) - y}};
  return &transformed_.emplace(reference.anchor, result).first->second;
}

// CSS Anchor Positioning 1 §3.3: the element the box has as its implicit anchor: for a pseudo-element its originating
// element, for a popover what showed it.
const LayoutObject* CandidateLayout::implicitAnchor() const {
  dom::Node* node = box_->node();
  if (!node || !node->isElementNode()) return nullptr;
  auto& element = static_cast<dom::Element&>(*node);
  if (box_->isPseudoElement()) return element.layoutObject();
  if (dom::Element* invoker = html::popoverInvoker(element)) return invoker->layoutObject();
  return nullptr;
}

// The united border boxes of a box or inline in the fragments the builder has.
std::optional<PhysicalRect> CandidateLayout::rectOfDescendant(const LayoutObject& object) const {
  std::optional<PhysicalRect> rect;
  std::vector<std::pair<const PhysicalFragment*, PhysicalOffset>> pending;
  for (const auto& child : childrenOf(builder_))
    pending.emplace_back(child.fragment.get(), converter_.toPhysical(child.offset, child.fragment->size()));
  size_t budget = 200000;  // A hostile tree stays out of quadratic time; such an anchor goes unfound.
  while (!pending.empty() && budget-- > 0) {
    auto [fragment, at] = pending.back();
    pending.pop_back();
    if (fragment->isBox() && fragment->layoutObject() == &object) {
      const PhysicalRect r{at, fragment->size()};
      if (rect) rect->uniteEvenIfEmpty(r);
      else rect = r;
      continue;
    }
    const std::vector<PhysicalFragmentLink>* links = nullptr;
    if (fragment->isBox()) links = &static_cast<const PhysicalBoxFragment*>(fragment)->children();
    else if (fragment->isLineBox()) links = &static_cast<const PhysicalLineBoxFragment*>(fragment)->children();
    if (!links) continue;
    for (const PhysicalFragmentLink& link : *links) pending.emplace_back(link.fragment.get(), at + link.offset);
  }
  return rect;
}

const AnchorReference* CandidateLayout::defaultAnchor(const style::ComputedStyle& s, const AnchorEvaluator& evaluator,
                                                      bool hasPositionArea) {
  const style::PositionAnchor& pa = s.positionAnchor();
  switch (pa.kind) {
    case style::PositionAnchor::Kind::None: return nullptr;
    case style::PositionAnchor::Kind::Named: return evaluator.findAnchor(pa.name);
    case style::PositionAnchor::Kind::Normal:
      // §3.1: `normal` is auto with a position-area, and none without.
      if (!hasPositionArea) return nullptr;
      [[fallthrough]];
    case style::PositionAnchor::Kind::Auto: {
      const LayoutObject* anchor = implicitAnchor();
      if (!anchor) return nullptr;
      std::optional<PhysicalRect> rect = rectOfDescendant(*anchor);
      if (!rect) return nullptr;
      implicitReference_ = {anchor, *rect, 0, anchor->isOutOfFlowPositioned()};
      return withTransforms(implicitReference_);
    }
  }
  return nullptr;
}

// The offset of a box in the fragment being built, once it has one.
std::optional<PhysicalOffset> CandidateLayout::offsetInBuilder(const LayoutBox& target) const {
  const LayoutBox* container = builder_.node().box();
  PhysicalOffset offset;
  const LayoutBox* b = &target;
  for (int depth = 0; depth < 100000 && b && b != container; ++depth) {
    const LayoutBox* next = b->fragmentContainer();
    if (next == container || !next) {
      for (const auto& child : childrenOf(builder_)) {
        if (child.fragment->isBox() && child.fragment->layoutObject() == b)
          return offset + converter_.toPhysical(child.offset, child.fragment->size());
      }
      return std::nullopt;
    }
    offset += b->offsetInContainerFragment(0);
    b = next;
  }
  return b == container ? std::optional<PhysicalOffset>(offset) : std::nullopt;
}

// --- One attempt ----------------------------------------------------------------------------------------------------------

void CandidateLayout::setStaticRect(OutOfFlowAxisInput& in, Axis axis) const {
  // Position 3 §4.3.1: for a block-level box the content box of its block container in that one's inline axis and nothing in
  // its block axis; for an inline-level one where the line has it. Only an explicit alignment gets to see this.
  in.staticRectStart = in.staticRectEnd = in.staticPosition;
  const LayoutObject* p = box_->parent();
  while (p && !p->isBox()) p = p->parent();
  if (!p) return;
  const auto& parent = static_cast<const LayoutBox&>(*p);
  const WritingDirectionMode parentWd = parent.style().writingDirection();
  if (isOriginallyInlineLevel(*box_)) {
    if (isBlockAxisOf(parentWd, axis)) {
      const LayoutUnit line = computedLineHeight(parent.style());
      in.staticRectEnd = in.staticPosition + (startIsLow(parentWd, axis) ? line : LayoutUnit());
      in.staticRectStart = in.staticPosition - (startIsLow(parentWd, axis) ? LayoutUnit() : line);
    }
    return;
  }
  // CSS Grid 1 §9.2: in a grid container it is the content box in both axes, as for the sole item of a grid area there.
  if (isBlockAxisOf(parentWd, axis) && parent.formattingContextKind() != FormattingContextKind::Grid) return;
  PhysicalBoxStrut borders, padding;
  PhysicalSize size;
  PhysicalOffset at;
  if (&parent == builder_.node().box()) {
    borders = builder_.borders().toPhysical(wd_);
    padding = builder_.padding().toPhysical(wd_);
    size = builder_.physicalSize();
  } else {
    const PhysicalBoxFragment* f = parent.firstFragment();
    const std::optional<PhysicalOffset> offset = offsetInBuilder(parent);
    if (!f || !offset) return;
    borders = f->borders();
    padding = f->padding();
    size = f->size();
    at = *offset;
  }
  if (axis == kX) {
    in.staticRectStart = at.left + borders.left + padding.left;
    in.staticRectEnd = at.left + size.width - borders.right - padding.right;
  } else {
    in.staticRectStart = at.top + borders.top + padding.top;
    in.staticRectEnd = at.top + size.height - borders.bottom - padding.bottom;
  }
}

// Position 3 §4.4 and CSS Align 3 §6: the alignment properties along the containing block's axes, resolved to this physical
// axis. With a transform the values come from the axis and the end that end up here (Anchor Positioning 1 §5.1).
void CandidateLayout::fillAxis(Attempt& a, Axis axis, const TryOption& option, std::optional<std::pair<int, int>> areaRange) {
  const style::ComputedStyle& s = *a.style;
  OutOfFlowAxisInput& in = a.input[axis];
  const PhysicalSide low = lowSide(axis), high = highSide(axis);
  in.containingStart = edgeOf(a.containingRect, low);
  in.containingEnd = edgeOf(a.containingRect, high);
  const LayoutUnit base = in.containingEnd - in.containingStart;
  const auto resolve = [&](const style::Length& l) -> std::optional<LayoutUnit> {
    if (!l.isSpecified()) return std::nullopt;
    return l.resolve(base);
  };
  in.insetStart = resolve(insetOf(s, low));
  in.insetEnd = resolve(insetOf(s, high));
  // CSS Box 3 §4: against the inline size of the containing block.
  const LayoutUnit marginBase = wd_.isHorizontal() ? a.containingRect.width() : a.containingRect.height();
  const auto margin = [&](const style::Length& l) -> std::optional<LayoutUnit> {
    if (l.isAuto()) return std::nullopt;
    return l.isSpecified() ? l.resolve(marginBase) : LayoutUnit();
  };
  in.marginStart = margin(marginOf(s, low));
  in.marginEnd = margin(marginOf(s, high));
  in.startDominant = startIsLow(wd_, axis);
  in.isSelfBlockAxis = isBlockAxisOf(WritingDirectionMode(s.writingDirection()), axis);
  in.hasPositionArea = areaRange.has_value();
  in.outerStart = in.containingStart;
  in.outerEnd = in.containingEnd;

  // Where the alignment of this axis comes from under a transform.
  const PhysicalSide sourceLow = option.anchorTransform.inverse(low);
  const Axis sourceAxis = axisOf(sourceLow);
  const bool flipped = !isLowSide(sourceLow);
  const bool bothAuto = !in.insetStart && !in.insetEnd && !areaRange;

  // Both insets auto: the box goes by its static parent's start and end, not the containing block's (as measured).
  WritingDirectionMode logicalWd = wd_;
  const LayoutBox* staticParent = nullptr;
  if (bothAuto) {
    const LayoutObject* p = box_->parent();
    while (p && !p->isBox()) p = p->parent();
    if (p) logicalWd = p->style().writingDirection();
    staticParent = static_cast<const LayoutBox*>(p);
  }
  // CSS Flexbox 1 §4.1: the static position of a child of a flex container is where flex layout puts it as the sole item, with
  // align-self in its edges already; justify-self and align-self do nothing more there (as measured).
  const bool alignedByFlex = staticParent && staticParent->formattingContextKind() == FormattingContextKind::Flex;
  const bool isInlineAxis = wd_.isHorizontal() == (sourceAxis == kX);
  const style::SelfAlignment& self = isInlineAxis ? s.justifySelf() : s.alignSelf();
  const WritingDirectionMode selfWd(s.writingDirection());
  AxisAlignment alignment = AxisAlignment::Normal;
  const auto logical = [&](bool isStart, WritingDirectionMode w) {
    return (isStart == startIsLow(w, sourceAxis)) ? AxisAlignment::Start : AxisAlignment::End;
  };
  switch (alignedByFlex ? style::ItemPosition::Normal : self.position) {
    case style::ItemPosition::Legacy: case style::ItemPosition::Auto: case style::ItemPosition::Normal: break;
    case style::ItemPosition::Stretch: alignment = bothAuto ? logical(true, logicalWd) : AxisAlignment::Stretch; break;
    case style::ItemPosition::Baseline: case style::ItemPosition::Start: case style::ItemPosition::FlexStart:
      alignment = logical(true, logicalWd);
      break;
    case style::ItemPosition::LastBaseline: case style::ItemPosition::End: case style::ItemPosition::FlexEnd:
      alignment = logical(false, logicalWd);
      break;
    case style::ItemPosition::Center: alignment = AxisAlignment::Center; break;
    case style::ItemPosition::SelfStart: alignment = logical(true, selfWd); break;
    case style::ItemPosition::SelfEnd: alignment = logical(false, selfWd); break;
    case style::ItemPosition::Left:
      alignment = sourceAxis == kX ? AxisAlignment::Start : logical(true, logicalWd);
      break;
    case style::ItemPosition::Right:
      alignment = sourceAxis == kX ? AxisAlignment::End : logical(true, logicalWd);
      break;
    case style::ItemPosition::AnchorCenter: alignment = AxisAlignment::AnchorCenter; break;
  }
  if (flipped) {
    if (alignment == AxisAlignment::Start) alignment = AxisAlignment::End;
    else if (alignment == AxisAlignment::End) alignment = AxisAlignment::Start;
  }
  // Anchor Positioning 1 §3.1.3: `normal` in a position-area goes toward the anchor, and anchor-center is nothing else there
  // (as measured). With one auto inset the box goes against the other one in any case.
  if (areaRange && (alignment == AxisAlignment::Normal || alignment == AxisAlignment::AnchorCenter)) {
    const auto [begin, end] = *areaRange;
    alignment = AxisAlignment::Normal;
    if (begin == 0 && end == 2) alignment = in.insetStart.has_value() != in.insetEnd.has_value() ? AxisAlignment::Normal : AxisAlignment::AnchorCenter;
    else if (end <= 1 && begin == 0) alignment = AxisAlignment::End;
    else if (begin == 1 && end == 1) alignment = AxisAlignment::Center;
    else alignment = AxisAlignment::Start;
  }
  in.alignment = alignment;
  in.overflow = self.overflow == style::OverflowAlignment::Safe ? AxisOverflow::Safe
                : self.overflow == style::OverflowAlignment::Unsafe ? AxisOverflow::Unsafe : AxisOverflow::Default;

  if (a.defaultAnchor) {
    const PhysicalRect& anchor = a.defaultAnchor->rect;
    in.anchorCenter = axis == kX ? anchor.x() + anchor.width() / 2 : anchor.y() + anchor.height() / 2;
  }

  // The static position, with its edge from the writing mode it was given in.
  const PhysicalOffset staticOffset = converter_.toPhysical(candidate_.staticPosition.offset, {});
  in.staticPosition = axis == kX ? staticOffset.left : staticOffset.top;
  if (bothAuto) {
    const LayoutObject* p = box_->parent();
    while (p && !p->isBox()) p = p->parent();
    const WritingDirectionMode origin = p ? WritingDirectionMode(p->style().writingDirection()) : wd_;
    const bool inlineAxis = !isBlockAxisOf(origin, axis);
    const StaticPositionEdges& edges = candidate_.staticPosition.edges;
    const bool center = inlineAxis ? edges.inlineEdge == StaticPositionEdges::Inline::Center
                                   : edges.blockEdge == StaticPositionEdges::Block::Center;
    const bool end = inlineAxis ? edges.inlineEdge == StaticPositionEdges::Inline::End
                                : edges.blockEdge == StaticPositionEdges::Block::End;
    if (center) in.staticEdge = StaticEdge::Center;
    else in.staticEdge = end == startIsLow(origin, axis) ? StaticEdge::End : StaticEdge::Start;
    if (in.alignment != AxisAlignment::Normal) setStaticRect(in, axis);
  }
}

// CSS Anchor Positioning 1 §3: lengths for everything that had an anchor function in it, for the algorithms to read.
void CandidateLayout::substituteAnchorFunctions(Attempt& a, AnchorEvaluator& evaluator) {
  const style::ComputedStyle& s = *a.style;
  std::optional<style::ComputedStyleBuilder> builder;
  const auto compute = [&](const style::Length& l, AnchorEvaluator::PropertyKind kind, PhysicalSide side, LayoutUnit base,
                           const style::Length& invalidValue) -> std::optional<style::Length> {
    if (!l.isCalculated() || !l.calculation().hasExpression() || !l.calculation().hasAnchor()) return std::nullopt;
    evaluator.setProperty(kind, side, base);
    evaluator.clearInvalidFunction();
    evaluator.clearUsedAnchor();
    double v = css::evaluateCalc(l.calculation().expression(), evaluator);
    if (evaluator.usedAnchor() && kind == AnchorEvaluator::PropertyKind::Inset) {
      (isHorizontalSide(side) ? a.usesAnchorX : a.usesAnchorY) = true;
    }
    if (evaluator.sawInvalidFunction()) return invalidValue;  // §3.2: invalid at computed-value time
    if (std::isnan(v)) v = 0;  // CSS Values 4 §10.9
    v = std::clamp(v, l.calculation().range().min, l.calculation().range().max);
    return style::Length::fixed(static_cast<float>(v));
  };
  const auto ensure = [&]() -> style::ComputedStyleBuilder& {
    if (!builder) builder.emplace(s);
    return *builder;
  };
  using Kind = AnchorEvaluator::PropertyKind;
  const style::Length autoLength, noneLength = style::Length::keyword(style::Length::Type::None), zero = style::Length::fixed(0);
  const PhysicalRect& cb = a.containingRect;
  if (auto v = compute(s.left(), Kind::Inset, PhysicalSide::Left, cb.width(), autoLength)) ensure().setLeft(*v);
  if (auto v = compute(s.right(), Kind::Inset, PhysicalSide::Right, cb.width(), autoLength)) ensure().setRight(*v);
  if (auto v = compute(s.top(), Kind::Inset, PhysicalSide::Top, cb.height(), autoLength)) ensure().setTop(*v);
  if (auto v = compute(s.bottom(), Kind::Inset, PhysicalSide::Bottom, cb.height(), autoLength)) ensure().setBottom(*v);
  if (auto v = compute(s.width(), Kind::Size, PhysicalSide::Left, cb.width(), autoLength)) ensure().setWidth(*v);
  if (auto v = compute(s.height(), Kind::Size, PhysicalSide::Top, cb.height(), autoLength)) ensure().setHeight(*v);
  if (auto v = compute(s.minWidth(), Kind::Size, PhysicalSide::Left, cb.width(), autoLength)) ensure().setMinWidth(*v);
  if (auto v = compute(s.minHeight(), Kind::Size, PhysicalSide::Top, cb.height(), autoLength)) ensure().setMinHeight(*v);
  if (auto v = compute(s.maxWidth(), Kind::Size, PhysicalSide::Left, cb.width(), noneLength)) ensure().setMaxWidth(*v);
  if (auto v = compute(s.maxHeight(), Kind::Size, PhysicalSide::Top, cb.height(), noneLength)) ensure().setMaxHeight(*v);
  const LayoutUnit marginBase = wd_.isHorizontal() ? cb.width() : cb.height();
  if (auto v = compute(s.marginLeft(), Kind::Margin, PhysicalSide::Left, marginBase, zero)) ensure().setMarginLeft(*v);
  if (auto v = compute(s.marginRight(), Kind::Margin, PhysicalSide::Right, marginBase, zero)) ensure().setMarginRight(*v);
  if (auto v = compute(s.marginTop(), Kind::Margin, PhysicalSide::Top, marginBase, zero)) ensure().setMarginTop(*v);
  if (auto v = compute(s.marginBottom(), Kind::Margin, PhysicalSide::Bottom, marginBase, zero)) ensure().setMarginBottom(*v);
  if (builder) a.style = builder->build();
}

bool CandidateLayout::prepare(const TryOption& option, Attempt& a) {
  a.style = positionTryStyle(*box_, baseStyle_, option);
  if (!a.style) return false;
  const style::ComputedStyle& s = *a.style;
  AnchorEvaluator evaluator(query_, *box_, *builder_.node().box(), originalContainingRect_, wd_, *this);
  evaluator.setSelfWritingDirection(s.writingDirection());
  evaluator.setTransforms(option.transform, option.anchorTransform);
  const style::PositionArea area = option.area.isNone() ? s.positionArea() : option.area;
  a.defaultAnchor = defaultAnchor(s, evaluator, !area.isNone());
  evaluator.setDefaultAnchor(a.defaultAnchor);
  a.containingRect = originalContainingRect_;

  // Anchor Positioning 1 §3.1: the containing block becomes the grid area around the default anchor.
  std::optional<std::pair<int, int>> ranges[2];
  if (!area.isNone() && a.defaultAnchor) {
    style::PositionArea::AxisRange x, y;
    area.resolve(style::WritingDirectionMode{wd_.mode, wd_.direction}, s.writingDirection(), &x, &y);
    const std::pair<int, int> sourceRanges[2] = {{x.begin, x.end}, {y.begin, y.end}};
    const PhysicalRect outer = originalContainingRect_;
    PhysicalRect rect;
    for (const Axis axis : {kX, kY}) {
      const PhysicalSide sourceLow = option.anchorTransform.inverse(lowSide(axis));
      std::pair<int, int> range = sourceRanges[axisOf(sourceLow)];
      if (!isLowSide(sourceLow)) range = {2 - range.second, 2 - range.first};
      ranges[axis] = range;
      // As measured: the lines of the grid stay in order, with the outer ones moved out around an anchor that is outside.
      const LayoutUnit anchorLow = edgeOf(a.defaultAnchor->rect, lowSide(axis));
      const LayoutUnit anchorHigh = edgeOf(a.defaultAnchor->rect, highSide(axis));
      const LayoutUnit lines[4] = {gfx::layoutMin(edgeOf(outer, lowSide(axis)), anchorLow), anchorLow, anchorHigh,
                                   gfx::layoutMax(edgeOf(outer, highSide(axis)), anchorHigh)};
      const LayoutUnit start = lines[range.first], end = lines[range.second + 1];
      if (axis == kX) {
        rect.offset.left = start;
        rect.size.width = end - start;
      } else {
        rect.offset.top = start;
        rect.size.height = end - start;
      }
    }
    a.containingRect = rect;
    evaluator.setContainingBlockRect(rect);
    a.usesAnchorX = a.usesAnchorY = true;
  }
  substituteAnchorFunctions(a, evaluator);
  for (const Axis axis : {kX, kY}) {
    fillAxis(a, axis, option, ranges[axis]);
    OutOfFlowAxisInput& in = a.input[axis];
    in.outerStart = edgeOf(originalContainingRect_, lowSide(axis));
    in.outerEnd = edgeOf(originalContainingRect_, highSide(axis));
    if (ranges[axis]) {
      in.outerStart = gfx::layoutMin(in.outerStart, edgeOf(a.defaultAnchor->rect, lowSide(axis)));
      in.outerEnd = gfx::layoutMax(in.outerEnd, edgeOf(a.defaultAnchor->rect, highSide(axis)));
    }
    // A containing block that scrolls has room past its scrollport toward where it scrolls (as measured).
    if (containerScrolls()) {
      if (startIsLow(wd_, axis)) in.outerEnd = LayoutUnit::max();
      else in.outerStart = LayoutUnit::min();
    }
    a.range[axis] = computeOutOfFlowAxisRange(in);
    if (in.alignment == AxisAlignment::AnchorCenter && in.anchorCenter) (axis == kX ? a.usesAnchorX : a.usesAnchorY) = true;
  }
  return true;
}

// CSS Anchor Positioning 1 §6 position-visibility.
bool CandidateLayout::isHiddenByPositionVisibility(const Attempt& a) const {
  const uint8_t flags = a.style->positionVisibility();
  if ((flags & style::kPositionVisibilityNoOverflow) && a.overflows) return true;
  if (!(flags & style::kPositionVisibilityAnchorsVisible) || !a.defaultAnchor || !a.defaultAnchor->anchor->isBox() ||
      !(a.usesAnchorX || a.usesAnchorY)) {
    return false;
  }
  return isAnchorClippedAway(static_cast<const LayoutBox&>(*a.defaultAnchor->anchor), *builder_.node().box());
}

void CandidateLayout::layoutAndPlace(Attempt& a, bool hideBox) {
  const style::ComputedStyle& s = *a.style;
  const bool selfHorizontal = s.isHorizontalWritingMode();
  const OutOfFlowAxisRange& inlineRange = a.range[selfHorizontal ? kX : kY];
  const OutOfFlowAxisRange& blockRange = a.range[selfHorizontal ? kY : kX];

  // CSS Sizing 3 §3.1: only a box that can have its size from outside stretches. A table or a replaced box keeps its size,
  // and so do the form controls layout treats as replaced.
  const bool canStretch = !box_->isReplaced() && box_->formattingContextKind() != FormattingContextKind::Table;
  bool stretchInline = canStretch && inlineRange.stretchesAutoSize;
  bool stretchBlock = canStretch && blockRange.stretchesAutoSize;
  std::shared_ptr<const style::ComputedStyle> layoutStyle = a.style;

  // CSS Sizing 4 §4.1 with Blink's order (as measured): a preferred aspect ratio gets the size from the other axis where that
  // has one, or stretches, or the inline size stretches first.
  if (canStretch && style::aspectRatioOf(s).hasRatio) {
    const style::Length& inlineLength = logicalWidthLength(s, LengthKind::Main);
    const style::Length& blockLength = logicalHeightLength(s, LengthKind::Main);
    if (!inlineLength.isAuto()) {
      stretchBlock = false;
    } else if (!blockLength.isAuto()) {
      stretchInline = false;
    } else if (stretchInline) {
      stretchBlock = false;
    } else if (stretchBlock) {
      // The stretched block size, as a length, is what the sizing helpers take a ratio from.
      const PhysicalBoxStrut margins = computePhysicalMargins(s, wd_.isHorizontal() ? a.containingRect.width() : a.containingRect.height());
      const LayoutUnit marginSum = selfHorizontal ? margins.verticalSum() : margins.horizontalSum();
      LayoutUnit blockSize = (blockRange.size() - marginSum).clampNegativeToZero();
      if (s.boxSizing() == style::EBoxSizing::ContentBox) {
        // The length is of the content box then.
        const PhysicalBoxStrut padding = computePhysicalPadding(s, wd_.isHorizontal() ? a.containingRect.width() : a.containingRect.height());
        const PhysicalBoxStrut borders = box_->borderWidths();
        const LayoutUnit bp = selfHorizontal ? padding.verticalSum() + borders.verticalSum() : padding.horizontalSum() + borders.horizontalSum();
        blockSize = (blockSize - bp).clampNegativeToZero();
      }
      style::ComputedStyleBuilder b(s);
      if (selfHorizontal) b.setHeight(style::Length::fixed(blockSize.toFloat()));
      else b.setWidth(style::Length::fixed(blockSize.toFloat()));
      layoutStyle = b.build();
      stretchBlock = false;
    }
  }

  // A replaced box does not stretch for `normal`, but it does for `stretch` (as measured), the other axis following its ratio.
  if (box_->isReplaced() && (inlineRange.alignment == AxisAlignment::Stretch || blockRange.alignment == AxisAlignment::Stretch) &&
      (inlineRange.stretchesAutoSize || blockRange.stretchesAutoSize)) {
    style::ComputedStyleBuilder b(s);
    const style::Length stretch = style::Length::keyword(style::Length::Type::Stretch);
    if (inlineRange.stretchesAutoSize && inlineRange.alignment == AxisAlignment::Stretch && logicalWidthLength(s, LengthKind::Main).isAuto()) {
      if (selfHorizontal) b.setWidth(stretch);
      else b.setHeight(stretch);
    }
    if (blockRange.stretchesAutoSize && blockRange.alignment == AxisAlignment::Stretch && logicalHeightLength(s, LengthKind::Main).isAuto()) {
      if (selfHorizontal) b.setHeight(stretch);
      else b.setWidth(stretch);
    }
    layoutStyle = b.build();
  }

  ConstraintSpaceBuilder sb(space_, WritingDirectionMode(s.writingDirection()), true);
  const auto containerLogical = [&](LayoutUnit x, LayoutUnit y) {
    return wd_.isHorizontal() ? LogicalSize{x, y} : LogicalSize{y, x};
  };
  sb.setAvailableSize(containerLogical(a.range[kX].size(), a.range[kY].size()));
  sb.setPercentageResolutionSize(containerLogical(a.containingRect.width().clampNegativeToZero(),
                                                  a.containingRect.height().clampNegativeToZero()));
  sb.setInlineAutoBehavior(stretchInline ? AutoSizeBehavior::StretchImplicit : AutoSizeBehavior::FitContent);
  sb.setBlockAutoBehavior(stretchBlock ? AutoSizeBehavior::StretchImplicit : AutoSizeBehavior::FitContent);
  sb.setIsHiddenForPaint(space_.isHiddenForPaint() || hideBox);
  const ConstraintSpace space = sb.toConstraintSpace();

  // Layout reads the style of the box: it has the one of this attempt for as long as it takes.
  if (layoutStyle.get() != &box_->style()) box_->setStyle(layoutStyle, style::StyleDifference());
  if (space_.cacheSlot() == CacheSlot::Layout) {
    const AnchorScrollData* last = box_->anchorScrollData();
    const style::ComputedStyle& previous = last && last->lastLayoutStyle ? *last->lastLayoutStyle : *baseStyle_;
    const style::ComputedStyle& before = lastLaidOut_ ? *lastLaidOut_ : previous;
    if (!sameSizing(before, *layoutStyle)) box_->clearLayoutResults();
    lastLaidOut_ = layoutStyle;
  }
  a.result = candidate_.node.layout(space);
  if (layoutStyle != baseStyle_) box_->setStyle(baseStyle_, style::StyleDifference());
  a.style = layoutStyle;

  const PhysicalSize size = a.result->fragment().size();
  const OutOfFlowAxisPlacement x = placeOutOfFlowAxis(a.input[kX], a.range[kX], size.width);
  const OutOfFlowAxisPlacement y = placeOutOfFlowAxis(a.input[kY], a.range[kY], size.height);
  a.offset = {x.borderBoxStart, y.borderBoxStart};
  // Nothing asks unless the box has a choice or a condition.
  if (!needsOverflowCheck_) return;
  // §5: the inset-modified containing block of a containing block that scrolls reaches as far as its scrollable overflow.
  OutOfFlowAxisRange rangeX = a.range[kX], rangeY = a.range[kY];
  if (containerScrolls()) {
    const PhysicalRect area = scrollableContents();
    rangeX.start = gfx::layoutMin(rangeX.start, area.x());
    rangeX.end = gfx::layoutMax(rangeX.end, area.right());
    rangeY.start = gfx::layoutMin(rangeY.start, area.y());
    rangeY.end = gfx::layoutMax(rangeY.end, area.bottom());
  }
  a.overflows = overflowsOutOfFlowAxis(rangeX, x, size.width) || overflowsOutOfFlowAxis(rangeY, y, size.height);
}

// CSS Overflow 3 §2.2, for what the builder has so far: the box does not count itself.
PhysicalRect CandidateLayout::scrollableContents() const {
  PhysicalRect area = originalContainingRect_;
  for (const auto& child : childrenOf(builder_)) {
    const PhysicalOffset at = converter_.toPhysical(child.offset, child.fragment->size());
    area.uniteEvenIfEmpty({at, child.fragment->size()});
    if (child.fragment->isBox() && static_cast<const PhysicalBoxFragment&>(*child.fragment).layoutObject() &&
        !isScrollContainerAfterPropagation(static_cast<const LayoutBox&>(*child.fragment->layoutObject()))) {
      area.uniteEvenIfEmpty(static_cast<const PhysicalBoxFragment&>(*child.fragment).scrollableOverflow().moved(at));
    }
  }
  return area;
}

void CandidateLayout::commit(const Attempt& a, int chosenOption) {
  const bool layoutSlot = space_.cacheSlot() == CacheSlot::Layout;
  box_->setStaticPosition(candidate_.staticPosition);
  builder_.addResult(*a.result, converter_.toLogical(a.offset, a.result->fragment().size()));
  if (!layoutSlot) return;

  // CSS Anchor Positioning 1 §3.5: the scroll of what is around the anchor, in the axes the box follows it in.
  const bool anchored = (a.usesAnchorX || a.usesAnchorY) && a.defaultAnchor && a.defaultAnchor->anchor->isBox();
  const bool changedStyle = a.style != baseStyle_;
  const bool hiddenByOverflow = (a.style->positionVisibility() & style::kPositionVisibilityNoOverflow) && a.overflows;
  const AnchorScrollData* previous = box_->anchorScrollData();
  if (!anchored && !changedStyle && !hiddenByOverflow && !previous && chosenOption == 0) return;
  auto data = std::make_unique<AnchorScrollData>();
  data->chosenOption = chosenOption;
  if (previous) {
    data->rememberedOption = previous->rememberedOption;
    data->rememberedFallbacks = previous->rememberedFallbacks;
  }
  data->container = builder_.node().box();
  data->hiddenByOverflow = (a.style->positionVisibility() & style::kPositionVisibilityNoOverflow) && a.overflows;
  data->watchesAnchorVisibility = (a.style->positionVisibility() & style::kPositionVisibilityAnchorsVisible) != 0;
  if (changedStyle) data->lastLayoutStyle = a.style;
  if (anchored) {
    data->anchor = static_cast<const LayoutBox*>(a.defaultAnchor->anchor);
    data->needsScrollAdjustmentX = a.usesAnchorX;
    data->needsScrollAdjustmentY = a.usesAnchorY;
    data->accumulatedScrollOffset = accumulatedAnchorScroll(*data, box_->isFixedPositioned());
  }
  box_->setAnchorScrollData(std::move(data));
}

void CandidateLayout::run() {
  originalContainingRect_ = containingBlockRect();
  const style::ComputedStyle& base = *baseStyle_;
  const std::vector<style::PositionTryFallback>& fallbacks = base.positionTryFallbacks();
  const bool mayUseAnchors = hasAnchorFunctions(base) || !fallbacks.empty() || !base.positionArea().isNone() ||
                             base.positionAnchor().kind == style::PositionAnchor::Kind::Named ||
                             base.justifySelf().position == style::ItemPosition::AnchorCenter ||
                             base.alignSelf().position == style::ItemPosition::AnchorCenter ||
                             base.positionAnchor().kind == style::PositionAnchor::Kind::Auto || box_->anchorScrollData();
  if (mayUseAnchors) updateAnchorQuery();

  // §5: what is tried. Measuring needs no choice: all it wants of an out-of-flow box is that it exists.
  std::vector<TryOption> options = positionTryOptions(*box_, baseStyle_, wd_, space_.cacheSlot() == CacheSlot::Measure || gAttemptsLeft <= 0);
  gAttemptsLeft -= static_cast<int>(options.size()) - 1;
  needsOverflowCheck_ = options.size() > 1 || (base.positionVisibility() & style::kPositionVisibilityNoOverflow);
  std::vector<Attempt> prepared(options.size());
  std::vector<size_t> order;
  for (size_t i = 0; i < options.size(); ++i) {
    if (prepare(options[i], prepared[i])) order.push_back(i);
  }
  if (order.empty()) return;
  // §5.3 position-try-order: the most room in that axis first, ties as written.
  if (base.positionTryOrder() != style::PositionTryOrder::Normal && order.size() > 1) {
    const auto sizeOf = [&](size_t i) {
      const Attempt& a = prepared[i];
      switch (base.positionTryOrder()) {
        case style::PositionTryOrder::MostWidth: return a.range[kX].size();
        case style::PositionTryOrder::MostHeight: return a.range[kY].size();
        case style::PositionTryOrder::MostBlockSize:
          return a.range[wd_.isHorizontal() ? kY : kX].size();
        case style::PositionTryOrder::MostInlineSize:
          return a.range[wd_.isHorizontal() ? kX : kY].size();
        default: return LayoutUnit();
      }
    };
    std::stable_sort(order.begin(), order.end(), [&](size_t l, size_t r) { return sizeOf(l) > sizeOf(r); });
  }
  // §5: the last successful option goes first, and stays if nothing fits. Otherwise the first that does not overflow; if all do,
  // the base style.
  std::optional<size_t> remembered;
  if (const AnchorScrollData* data = box_->anchorScrollData()) {
    if (data->rememberedOption > 0 && data->rememberedFallbacks == fallbacks) {
      const auto at = std::find(order.begin(), order.end(), static_cast<size_t>(data->rememberedOption));
      if (at != order.end()) {
        std::rotate(order.begin(), at, at + 1);
        remembered = *order.begin();
      }
    }
  }
  std::optional<size_t> chosen;
  size_t lastDone = order.front();
  for (const size_t i : order) {
    layoutAndPlace(prepared[i], false);
    lastDone = i;
    if (!prepared[i].overflows) {
      chosen = i;
      break;
    }
  }
  const size_t selected = chosen ? *chosen : remembered.value_or(0);
  Attempt& a = prepared[selected];
  if (!a.result) layoutAndPlace(a, false);
  const bool hidden = space_.cacheSlot() == CacheSlot::Layout && isHiddenByPositionVisibility(a);
  // The last layout of the box has to be the one that counts: its children have their places from that.
  if (hidden || lastDone != selected) layoutAndPlace(a, hidden);
  commit(a, static_cast<int>(selected));
  if (mayUseAnchors && !hasExtensionData(builder_) && builder_.node().box()->formattingContextKind() == FormattingContextKind::Block)
    builder_.setExtensionData(std::make_unique<HasAnchoredChildrenData>());
}

}  // namespace

OutOfFlowLayoutPart::OutOfFlowLayoutPart(BoxFragmentBuilder& builder, const ConstraintSpace& space)
    : builder_(builder), space_(space) {}

void OutOfFlowLayoutPart::run() {
  const LayoutBox* container = builder_.node().box();
  std::vector<OutOfFlowCandidate> remaining;
  // Layout of a candidate comes back here for what is inside it.
  struct RunScope {
    RunScope() { if (gRunDepth++ == 0) gAttemptsLeft = kMaxAttemptsPerRun; }
    ~RunScope() { --gRunDepth; }
  } scope;
  PartAnchors anchors;
  // Laying a candidate out may adopt its own out-of-flow descendants into the builder, so loop until drained.
  while (!builder_.outOfFlowCandidates().empty()) {
    std::vector<OutOfFlowCandidate> batch = std::move(builder_.outOfFlowCandidates());
    builder_.outOfFlowCandidates().clear();
    for (const OutOfFlowCandidate& c : batch) {
      // The view takes every candidate that reached it (its containing block may have been skipped).
      if (container && (container->isView() || c.node.box()->containingBlock() == container))
        CandidateLayout(builder_, space_, c, anchors).run();
      else
        remaining.push_back(c);
    }
  }
  builder_.outOfFlowCandidates() = std::move(remaining);
}

}  // namespace web::layout
