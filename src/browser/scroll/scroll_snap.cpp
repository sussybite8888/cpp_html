#include "browser/scroll/scroll_snap.h"

#include <algorithm>
#include <cmath>

#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed_style.h"

namespace web::browser {

namespace {

using scroll::Edge;

// CSS Scroll Snap 1 §2.1: the axis keywords of scroll-snap-type in the scroller's writing mode (CSS Writing Modes 4 §6).
void snapAxes(style::ScrollSnapType::Axis axis, bool horizontalFlow, bool& x, bool& y) {
  using A = style::ScrollSnapType::Axis;
  x = y = false;
  switch (axis) {
    case A::None: break;
    case A::X: x = true; break;
    case A::Y: y = true; break;
    case A::Block: (horizontalFlow ? y : x) = true; break;
    case A::Inline: (horizontalFlow ? x : y) = true; break;
    case A::Both: x = y = true; break;
  }
}

// scroll-snap-align's start/end/center as the physical edge it names, for a logical axis whose start is `startHigh`.
Edge physicalEdge(style::ScrollSnapAlign::Value v, bool startHigh) {
  using V = style::ScrollSnapAlign::Value;
  switch (v) {
    case V::None: return Edge::None;
    case V::Center: return Edge::Center;
    case V::Start: return startHigh ? Edge::Max : Edge::Min;
    case V::End: return startHigh ? Edge::Min : Edge::Max;
  }
  return Edge::None;
}

double resolve(const style::Length& l, double base) { return l.isSpecified() ? static_cast<double>(l.resolveFloat(static_cast<float>(base))) : 0.0; }

// The snap areas that scroll with `container`: boxes with a scroll-snap-align whose nearest scroll container it is (§3.1), in
// tree order. A nested scroll container's contents belong to it, but the container's own box is a candidate. In-flow boxes
// reached without crossing a nested scroller belong to `container`; only positioned boxes can have a containing block elsewhere.
void collectAreas(layout::LayoutBox& container, layout::ScrollableArea& area, const style::WritingDirectionMode& mode,
                  std::vector<SnapArea>& out) {
  std::vector<const layout::LayoutObject*> stack;
  auto pushChildren = [&](const layout::LayoutObject& parent) {
    size_t first = stack.size();
    for (const layout::LayoutObject* c = parent.firstChild(); c; c = c->nextSibling()) stack.push_back(c);
    std::reverse(stack.begin() + first, stack.end());  // popped in tree order
  };
  pushChildren(container);
  while (!stack.empty()) {
    const layout::LayoutObject* child = stack.back();
    stack.pop_back();
    if (child->isBox() && child->node() && child->node()->isElementNode()) {
      const auto& box = static_cast<const layout::LayoutBox&>(*child);
      const style::ComputedStyle& cs = scroll::currentStyle(box);
      const style::ScrollSnapAlign align = cs.scrollSnapAlign();
      if ((align.block != style::ScrollSnapAlign::Value::None || align.inlineAxis != style::ScrollSnapAlign::Value::None) &&
          (!box.isOutOfFlowPositioned() || scroll::scrollContainerOf(box) == &container)) {
        if (std::optional<gfx::DoubleRect> r = scroll::boundsInContent(box, area)) {
          SnapArea a;
          // scroll-margin outsets the area (§4); percentages are not allowed there.
          const double mt = resolve(cs.scrollMarginTop(), 0), mr = resolve(cs.scrollMarginRight(), 0),
                       mb = resolve(cs.scrollMarginBottom(), 0), ml = resolve(cs.scrollMarginLeft(), 0);
          a.x0 = r->x - ml;
          a.y0 = r->y - mt;
          a.x1 = r->right() + mr;
          a.y1 = r->bottom() + mb;
          const bool horizontalFlow = mode.isHorizontal();
          const Edge block = physicalEdge(align.block, mode.isFlippedBlocks());
          const Edge inl = physicalEdge(align.inlineAxis, !mode.isLtr());
          a.alignX = horizontalFlow ? inl : block;
          a.alignY = horizontalFlow ? block : inl;
          a.stopAlways = cs.scrollSnapStop() == style::EScrollSnapStop::Always;
          a.node = box.node();
          out.push_back(std::move(a));
        }
      }
      if (box.scrollableArea() && !box.isView()) continue;  // its contents belong to the nested scroller
    }
    pushChildren(*child);
  }
}

// One snap position (or covering range) of one area on one axis.
struct Candidate {
  double lo = 0, hi = 0;
  bool stop = false;
  const SnapArea* area = nullptr;
};

constexpr double kEps = 0.5;  // scroll offsets are whole pixels

// §6.1: the offsets along an axis at which each area (visible in the other axis when the scroller sits at `crossPos`) is
// aligned; an area larger than the snapport covers it over a range of offsets instead (§6.3), every offset of which is a snap
// position as far as the area's alignment is not none.
std::vector<Candidate> candidatesFor(const SnapContainer& c, bool vertical, double crossPos) {
  const double length = vertical ? c.portHeight : c.portWidth, crossLength = vertical ? c.portWidth : c.portHeight;
  const double portStart = vertical ? c.padTop : c.padLeft, portEnd = length - (vertical ? c.padBottom : c.padRight);
  const double crossStart = crossPos + (vertical ? c.padLeft : c.padTop),
               crossEnd = crossPos + crossLength - (vertical ? c.padRight : c.padBottom);
  const double mn = vertical ? c.minOffset.y : c.minOffset.x, mx = vertical ? c.maxOffset.y : c.maxOffset.x;
  std::vector<Candidate> out;
  for (const SnapArea& a : c.areas) {
    const Edge e = vertical ? a.alignY : a.alignX;
    if (e == Edge::None) continue;
    const double a0 = vertical ? a.y0 : a.x0, a1 = vertical ? a.y1 : a.x1;
    const double c0 = vertical ? a.x0 : a.y0, c1 = vertical ? a.x1 : a.y1;
    if (c1 < crossStart - kEps || c0 > crossEnd + kEps) continue;  // not in the snapport along the other axis
    double lo, hi;
    if (a1 - a0 > portEnd - portStart + 1e-6) {
      lo = a0 - portStart;  // the snapport's start edge is at the area's start ...
      hi = a1 - portEnd;    // ... through its end edge at the area's end
    } else if (e == Edge::Min) {
      lo = hi = a0 - portStart;
    } else if (e == Edge::Max) {
      lo = hi = a1 - portEnd;
    } else {
      lo = hi = (a0 + a1) / 2 - (portStart + portEnd) / 2;
    }
    Candidate cand;
    cand.lo = std::clamp(lo, mn, mx);
    cand.hi = std::clamp(hi, mn, mx);
    cand.stop = a.stopAlways;
    cand.area = &a;
    out.push_back(cand);
  }
  return out;
}

struct Pick {
  double offset = 0;
  RefPtr<dom::Node> node;
};

std::optional<Pick> pickOnAxis(const SnapContainer& c, const std::vector<Candidate>& cands, const SnapRequest& r, bool vertical,
                               const RefPtr<dom::Node>& target) {
  using Kind = SnapRequest::Kind;
  const double start = vertical ? r.start.y : r.start.x;
  const double end = vertical ? r.end.y : r.end.x;
  const double length = vertical ? c.portHeight : c.portWidth;
  Kind kind = r.kind;
  if (kind == Kind::Target) {
    if (target) {
      for (const Candidate& k : cands)
        if (k.area->node == target) return Pick{std::clamp(start, k.lo, k.hi), k.area->node};
    }
    kind = Kind::EndPosition;  // the target is gone: the closest to where the scroller is
  }
  const bool directional = kind == Kind::Direction || kind == Kind::EndAndDirection;
  const double dir = end > start ? 1 : end < start ? -1 : 0;
  if (directional && dir == 0) return std::nullopt;
  auto position = [&](const Candidate& k) { return std::clamp(end, k.lo, k.hi); };

  // scroll-snap-stop: always: a directional scroll cannot pass the nearest such position (§6.4).
  double stopLimit = INFINITY;
  if (directional) {
    for (const Candidate& k : cands) {
      if (!k.stop) continue;
      const double d = (position(k) - start) * dir;
      if (d > kEps) stopLimit = std::min(stopLimit, d);
    }
  }
  const Candidate* best = nullptr;
  double bestScore = INFINITY, bestPos = 0;
  for (const Candidate& k : cands) {
    const double p = position(k);
    double score = std::fabs(p - end);
    if (directional) {
      const double d = (p - start) * dir;
      if (d <= kEps || d > stopLimit + kEps) continue;
      if (kind == Kind::Direction) score = d;
    }
    if (kind != Kind::Direction && !c.mandatory && score > length / 3 + 1e-6) continue;  // §6.2 proximity
    if (score < bestScore - 1e-9) {
      best = &k;
      bestScore = score;
      bestPos = p;
    }
  }
  if (!best) return std::nullopt;
  return Pick{bestPos, best->area->node};
}

}  // namespace

SnapContainer buildSnapContainer(layout::ScrollableArea& area) {
  SnapContainer c;
  const style::ComputedStyle* s = scroll::scrollerStyle(area);
  if (!s) return c;
  const style::ScrollSnapType type = s->scrollSnapType();
  const style::WritingDirectionMode mode = s->writingDirection();
  snapAxes(type.axis, mode.isHorizontal(), c.snapX, c.snapY);
  if (!c.snapX && !c.snapY) return c;
  c.mandatory = type.strictness == style::ScrollSnapType::Strictness::Mandatory;
  const layout::PhysicalSize visible = area.visibleSize();
  c.portWidth = visible.width.toDouble();
  c.portHeight = visible.height.toDouble();
  c.padTop = resolve(s->scrollPaddingTop(), c.portHeight);
  c.padBottom = resolve(s->scrollPaddingBottom(), c.portHeight);
  c.padLeft = resolve(s->scrollPaddingLeft(), c.portWidth);
  c.padRight = resolve(s->scrollPaddingRight(), c.portWidth);
  c.minOffset = area.minimumScrollOffset();
  c.maxOffset = area.maximumScrollOffset();
  collectAreas(area.box(), area, mode, c.areas);
  return c;
}

void publishSnapData(layout::ScrollableArea& area, const SnapContainer& c) {
  if (!c.active()) {
    area.setSnapData(nullptr);
    return;
  }
  auto data = std::make_unique<layout::SnapContainerData>();
  if (const style::ComputedStyle* s = scroll::scrollerStyle(area)) data->type = s->scrollSnapType();
  using gfx::LayoutUnit;
  auto unit = [](double v) { return LayoutUnit::fromFloatRound(static_cast<float>(v)); };
  data->scrollPadding = {unit(c.padTop), unit(c.padRight), unit(c.padBottom), unit(c.padLeft)};
  data->snapport = {{unit(c.padLeft), unit(c.padTop)},
                    {unit(std::max(0.0, c.portWidth - c.padLeft - c.padRight)), unit(std::max(0.0, c.portHeight - c.padTop - c.padBottom))}};
  for (const SnapArea& a : c.areas) {
    layout::SnapAreaData d;
    d.rect = {{unit(a.x0), unit(a.y0)}, {unit(a.x1 - a.x0), unit(a.y1 - a.y0)}};
    if (a.node && a.node->layoutObject()) d.align = scroll::currentStyle(*a.node->layoutObject()).scrollSnapAlign();
    d.mustSnap = a.stopAlways;
    data->areas.push_back(d);
  }
  area.setSnapData(std::move(data));
}

std::optional<SnapResult> findSnapPosition(const SnapContainer& c, const SnapRequest& r) {
  if (!c.active()) return std::nullopt;
  SnapResult result;
  double x = r.end.x, y = r.end.y;
  // The block axis first, against the horizontal position being asked for, then the other against the vertical one found:
  // an area only counts for an axis when it is in the snapport along the other (cc::SnapContainerData::FindSnapPosition).
  if (c.snapY && r.snapY) {
    if (std::optional<Pick> p = pickOnAxis(c, candidatesFor(c, true, r.end.x), r, true, r.targetY)) {
      y = p->offset;
      result.snappedY = true;
      result.targetY = p->node;
    }
  }
  if (c.snapX && r.snapX) {
    if (std::optional<Pick> p = pickOnAxis(c, candidatesFor(c, false, y), r, false, r.targetX)) {
      x = p->offset;
      result.snappedX = true;
      result.targetX = p->node;
    }
  }
  if (!result.snappedX && !result.snappedY) return std::nullopt;
  result.offset = {static_cast<float>(x), static_cast<float>(y)};
  return result;
}

}  // namespace web::browser
