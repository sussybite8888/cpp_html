// style::ResolvedValueProvider (CSSOM §9 "resolved value"): the properties whose resolved value is the used value of a
// rendered box: width and height (the content box, or the border box with box-sizing: border-box), the margins and
// paddings that are not fixed lengths, the insets of positioned boxes, the transform matrix, the origins, and the grid
// track lists. Chrome's ComputedStyleUtils rules, with the layout facts taken from the first fragment of the box.
// A property with nothing to add (no box, a fixed margin) falls through to the computed value.
#include <algorithm>
#include <cmath>
#include <vector>

#include "css/om/serialize.h"
#include "dom/document.h"
#include "layout/cssom_view.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/grid/grid_resolved_value.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "layout/scroll/cssom_internal.h"
#include "style/computed/computed_value.h"
#include "style/types/transforms.h"

namespace web::layout {

namespace {

using P = css::PropertyId;
using cssom::asBox;

String px(double v, double zoom) {
  const double u = zoom > 0 ? v / zoom : v;
  return String::fromUtf8(css::serializeNumber(std::abs(u) < 1e-9 ? 0 : u).toUtf8() + "px");
}
String px(LayoutUnit v, double zoom) { return px(v.toDouble(), zoom); }

// The matrix() / matrix3d() serialization of CSSOM §9 (Blink prints the exact 0 and ±1 of quarter turns, where the
// trigonometry leaves 1.2e-16: values that small are zero).
String matrixText(const gfx::Transform& t) {
  auto num = [](double v) { return css::serializeNumber(std::abs(v) < 1e-12 ? 0.0 : v); };
  String out;
  const bool affine = t.isAffine();
  std::vector<double> v;
  if (affine) {
    const gfx::AffineTransform a = t.toAffine();
    v = {a.a, a.b, a.c, a.d, a.e, a.f};
  } else {
    for (double d : t.columnMajor()) v.push_back(d);
  }
  out = String(affine ? "matrix(" : "matrix3d(");
  for (size_t i = 0; i < v.size(); ++i) out = out + (i ? String(", ") : String()) + num(v[i]);
  return out + String(")");
}

// The box whose size percentages of `box` resolve against: its containing block (the viewport for the root), with the
// padding box for out-of-flow boxes and the content box otherwise (CSS 2.1 §10.1).
struct ContainingInfo {
  const LayoutBox* block = nullptr;
  PhysicalRect rectInRoot;  // the reference area (content or padding box) in root coordinates
};
ContainingInfo containingInfoOf(const LayoutBox& box) {
  ContainingInfo info;
  info.block = box.containingBlock();
  if (!info.block) return info;
  if (info.block->isView()) {
    const auto& view = static_cast<const LayoutView&>(*info.block);
    info.rectInRoot = {{}, {view.viewportSize().width, view.viewportSize().height}};
    return info;
  }
  const PhysicalBoxFragment* f = info.block->firstFragment();
  if (!f) return info;
  const PhysicalRect area = box.isOutOfFlowPositioned() ? f->paddingBoxRect() : f->contentBoxRect();
  info.rectInRoot = area.moved(fragmentOffsetInRoot(*info.block, 0));
  return info;
}

// The inline size percentage margins and paddings resolve against.
LayoutUnit percentBaseOf(const LayoutBox& box, const ContainingInfo& cb) {
  if (!cb.block) return LayoutUnit();
  return cb.block->style().isHorizontalWritingMode() ? cb.rectInRoot.width() : cb.rectInRoot.height();
}

// CSS Flexbox 1 §8.1: the free space of the line along the main axis is shared equally by the auto margins of its items.
// Returns the share, or nothing when the box is not a flex item of a laid out container.
std::optional<LayoutUnit> flexAutoMarginShare(const LayoutBox& box, const ContainingInfo& cb) {
  const LayoutBox& container = *cb.block;
  const style::ComputedStyle& cs = container.style();
  const bool reverse = cs.flexDirection() == style::EFlexDirection::RowReverse ||
                       cs.flexDirection() == style::EFlexDirection::ColumnReverse;
  const bool row = cs.flexDirection() == style::EFlexDirection::Row || cs.flexDirection() == style::EFlexDirection::RowReverse;
  const bool horizontalMain = row == cs.isHorizontalWritingMode();
  struct Item {
    const LayoutBox* box;
    LayoutUnit start, size, fixedMargins;
    int autos;
  };
  std::vector<Item> line;
  bool inLine = false;
  LayoutUnit lastStart;
  bool first = true;
  const LayoutUnit base = percentBaseOf(box, cb);
  for (const LayoutObject* c = container.firstChild(); c; c = c->nextSibling()) {
    const LayoutBox* item = asBox(c);
    if (!item || item->isOutOfFlowPositioned() || !item->firstFragment()) continue;
    const PhysicalRect r{fragmentOffsetInRoot(*item, 0), item->firstFragment()->size()};
    const LayoutUnit start = horizontalMain ? r.x() : r.y();
    // A new line starts where the main position goes back (or, reversed, forward).
    if (!first && (reverse ? start > lastStart : start < lastStart)) {
      if (inLine) break;
      line.clear();
    }
    first = false;
    lastStart = start;
    const style::ComputedStyle& is = item->style();
    const PhysicalBoxStrut m = computePhysicalMargins(is, base);
    const style::Length &a = horizontalMain ? is.marginLeft() : is.marginTop(), &b = horizontalMain ? is.marginRight() : is.marginBottom();
    line.push_back({item, start, horizontalMain ? r.width() : r.height(),
                    horizontalMain ? m.horizontalSum() : m.verticalSum(), (a.isAuto() ? 1 : 0) + (b.isAuto() ? 1 : 0)});
    if (item == &box) inLine = true;
  }
  if (!inLine) return std::nullopt;
  LayoutUnit used;
  int autos = 0;
  for (const Item& i : line) {
    used += i.size + i.fixedMargins;
    autos += i.autos;
  }
  if (!autos) return LayoutUnit();
  const LayoutUnit free = (horizontalMain ? cb.rectInRoot.width() : cb.rectInRoot.height()) - used;
  return free > LayoutUnit() ? LayoutUnit::fromFloatRound(free.toFloat() / static_cast<float>(autos)) : LayoutUnit();
}

// Used margins: fixed and percentage margins from the style, an auto margin as the gap between the box and the
// container's edge on that side (CSS 2.1 §10.3.3 centring, flex and grid auto margins), or for the main axis of a flex
// container its share of the line's free space. Block-flow children only get auto margins in their inline axis (§10.6.3:
// a vertical auto margin is 0).
PhysicalBoxStrut usedMargins(const LayoutBox& box) {
  const style::ComputedStyle& s = box.style();
  const ContainingInfo cb = containingInfoOf(box);
  PhysicalBoxStrut m = computePhysicalMargins(s, percentBaseOf(box, cb));
  const bool autoTop = s.marginTop().isAuto(), autoRight = s.marginRight().isAuto(), autoBottom = s.marginBottom().isAuto(),
             autoLeft = s.marginLeft().isAuto();
  if (!(autoTop || autoRight || autoBottom || autoLeft) || !box.firstFragment() || !cb.block) return m;
  const PhysicalBoxFragment* f = box.firstFragment();
  const PhysicalRect self{box.isView() ? PhysicalOffset{} : fragmentOffsetInRoot(box, 0), f->size()};
  const PhysicalRect& c = cb.rectInRoot;
  if (box.isOutOfFlowPositioned()) {
    // CSS 2.1 §10.3.7 / §10.6.4: auto margins of an absolutely positioned box share the room left between its two insets,
    // and are 0 when an inset is auto (the box sits at its static position).
    auto axis = [&](const style::Length& before, const style::Length& after, bool autoBefore, bool autoAfter, LayoutUnit available,
                    LayoutUnit size, LayoutUnit fixedBefore, LayoutUnit fixedAfter, LayoutUnit& outBefore, LayoutUnit& outAfter) {
      if (!autoBefore && !autoAfter) return;
      outBefore = autoBefore ? LayoutUnit() : outBefore;
      outAfter = autoAfter ? LayoutUnit() : outAfter;
      if (!before.isSpecified() || !after.isSpecified()) return;
      const LayoutUnit free = available - before.resolve(available) - after.resolve(available) - size -
                              (autoBefore ? LayoutUnit() : fixedBefore) - (autoAfter ? LayoutUnit() : fixedAfter);
      if (autoBefore && autoAfter) {
        if (free >= LayoutUnit()) outBefore = outAfter = LayoutUnit::fromFloatRound(free.toFloat() / 2);
        else outAfter = free;  // over-constrained: the start margin is 0 (LTR), the end margin takes the difference
      } else if (autoBefore) {
        outBefore = free;
      } else {
        outAfter = free;
      }
    };
    axis(s.left(), s.right(), autoLeft, autoRight, c.width(), self.width(), m.left, m.right, m.left, m.right);
    axis(s.top(), s.bottom(), autoTop, autoBottom, c.height(), self.height(), m.top, m.bottom, m.top, m.bottom);
    return m;
  }
  const FormattingContextKind kind = cb.block->formattingContextKind();
  const bool flex = kind == FormattingContextKind::Flex;
  const bool flexOrGrid = flex || kind == FormattingContextKind::Grid;
  const bool horizontalInline = cb.block->style().isHorizontalWritingMode();
  const bool allowHorizontal = flexOrGrid || horizontalInline;
  const bool allowVertical = flexOrGrid || !horizontalInline;
  auto gap = [](LayoutUnit v) { return gfx::layoutMax(v, LayoutUnit()); };
  if (autoLeft && allowHorizontal) m.left = gap(self.x() - c.x());
  if (autoRight && allowHorizontal) m.right = gap(c.right() - self.right());
  if (autoTop && allowVertical) m.top = gap(self.y() - c.y());
  if (autoBottom && allowVertical) m.bottom = gap(c.bottom() - self.bottom());
  if (flexOrGrid) {
    // Both sides auto: the free space is shared (equal parts), not the whole gap on each side.
    if (allowHorizontal && autoLeft && autoRight) m.left = m.right = LayoutUnit::fromFloatRound(gap(c.width() - self.width()).toFloat() / 2);
    if (allowVertical && autoTop && autoBottom) m.top = m.bottom = LayoutUnit::fromFloatRound(gap(c.height() - self.height()).toFloat() / 2);
  }
  if (flex) {
    const style::ComputedStyle& cs = cb.block->style();
    const bool row = cs.flexDirection() == style::EFlexDirection::Row || cs.flexDirection() == style::EFlexDirection::RowReverse;
    const bool horizontalMain = row == cs.isHorizontalWritingMode();
    if (std::optional<LayoutUnit> share = flexAutoMarginShare(box, cb)) {
      if (horizontalMain) {
        if (autoLeft) m.left = *share;
        if (autoRight) m.right = *share;
      } else {
        if (autoTop) m.top = *share;
        if (autoBottom) m.bottom = *share;
      }
    }
  }
  return m;
}

// Blink's ComputedStyleUtils::ValueForPositionOffset for top/right/bottom/left.
std::optional<String> resolvedInset(const LayoutObject& o, const style::ComputedStyle& s, P id, double zoom) {
  const style::Length *offset = nullptr, *opposite = nullptr;
  switch (id) {
    case P::Left: offset = &s.left(); opposite = &s.right(); break;
    case P::Right: offset = &s.right(); opposite = &s.left(); break;
    case P::Top: offset = &s.top(); opposite = &s.bottom(); break;
    default: offset = &s.bottom(); opposite = &s.top(); break;
  }
  const bool horizontal = id == P::Left || id == P::Right;
  const LayoutBox* box = asBox(&o);
  if (!box || !box->firstFragment()) return std::nullopt;
  const ContainingInfo cb = containingInfoOf(*box);
  const bool positioned = s.position() != style::EPosition::Static;
  auto cbSize = [&]() { return horizontal ? cb.rectInRoot.width() : cb.rectInRoot.height(); };
  if ((offset->isPercent() || offset->isCalculated()) && positioned && cb.block)
    return px(offset->resolve(cbSize()), zoom);
  if (!offset->isAuto()) return std::nullopt;
  if (s.position() == style::EPosition::Relative) {
    // The auto side of a relatively positioned box is the negative of the opposite side.
    if (opposite->isAuto()) return px(0.0, zoom);
    if (opposite->isFixed()) return px(-static_cast<double>(opposite->value()), zoom);
    if (opposite->isSpecified() && cb.block) return px(-opposite->resolve(cbSize()).toDouble(), zoom);
    return std::nullopt;
  }
  if (box->isOutOfFlowPositioned() && cb.block) {
    // The distance of the margin edge to the matching edge of the containing block's padding box.
    const PhysicalBoxFragment* f = box->firstFragment();
    const PhysicalOffset origin = fragmentOffsetInRoot(*box, 0);
    const PhysicalRect self{origin, f->size()};
    const PhysicalRect& area = cb.rectInRoot;  // padding box for out-of-flow boxes
    const PhysicalBoxStrut m = usedMargins(*box);
    switch (id) {
      case P::Left: return px(self.x() - area.x() - m.left, zoom);
      case P::Top: return px(self.y() - area.y() - m.top, zoom);
      case P::Right: return px(area.right() - self.right() - m.right, zoom);
      default: return px(area.bottom() - self.bottom() - m.bottom, zoom);
    }
  }
  return std::nullopt;
}

class LayoutResolvedValueProvider final : public style::ResolvedValueProvider {
 public:
  std::optional<String> resolvedValue(dom::Element& e, dom::Element::PseudoId pseudo, css::PropertyId id,
                                      const style::ComputedStyle& style) override {
    switch (id) {
      case P::Width: case P::Height:
      case P::MarginTop: case P::MarginRight: case P::MarginBottom: case P::MarginLeft:
      case P::PaddingTop: case P::PaddingRight: case P::PaddingBottom: case P::PaddingLeft:
      case P::Top: case P::Right: case P::Bottom: case P::Left:
      case P::Transform: case P::TransformOrigin: case P::PerspectiveOrigin:
      case P::GridTemplateColumns: case P::GridTemplateRows:
        break;
      default: return std::nullopt;
    }
    if (!e.isConnected()) return std::nullopt;
    e.document().updateStyleAndLayoutIfNeeded();
    const LayoutObject* o = pseudo == dom::PseudoId::None ? e.layoutObject() : e.pseudoElementLayoutObject(dom::PseudoKey(pseudo));
    const LayoutBox* box = asBox(o);
    if (!o) return std::nullopt;
    const double zoom = style.effectiveZoom();
    const PhysicalBoxFragment* f = box ? box->firstFragment() : nullptr;
    switch (id) {
      case P::Width: case P::Height: {
        if (!box && o->isForeign() && !(o->parent() && o->parent()->isForeign())) {
          // The root of an SVG or MathML subtree is a replaced box in Blink: its used size, from the foreign geometry.
          const std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(*o);
          if (quads.empty()) return std::nullopt;
          const gfx::DoubleRect r = quads.front().boundingBox();
          return px(id == P::Width ? r.width : r.height, zoom);
        }
        if (!f || box->isView()) return std::nullopt;
        // CSSOM §9: the used value; Blink's SizingBox: the border box with border-box sizing, else the content box.
        const bool borderBox = style.boxSizing() == style::EBoxSizing::BorderBox;
        const PhysicalSize size = borderBox ? f->size() : f->contentBoxRect().size;
        return px(gfx::layoutMax(id == P::Width ? size.width : size.height, LayoutUnit()), zoom);
      }
      case P::MarginTop: case P::MarginRight: case P::MarginBottom: case P::MarginLeft: {
        if (!f) return std::nullopt;
        const style::Length& l = id == P::MarginTop ? style.marginTop() : id == P::MarginRight ? style.marginRight()
                                 : id == P::MarginBottom ? style.marginBottom() : style.marginLeft();
        if (l.isFixed()) return std::nullopt;  // Blink reports a fixed margin as computed
        const PhysicalBoxStrut m = usedMargins(*box);
        return px(id == P::MarginTop ? m.top : id == P::MarginRight ? m.right : id == P::MarginBottom ? m.bottom : m.left, zoom);
      }
      case P::PaddingTop: case P::PaddingRight: case P::PaddingBottom: case P::PaddingLeft: {
        if (!f) return std::nullopt;
        const style::Length& l = id == P::PaddingTop ? style.paddingTop() : id == P::PaddingRight ? style.paddingRight()
                                 : id == P::PaddingBottom ? style.paddingBottom() : style.paddingLeft();
        if (l.isFixed()) return std::nullopt;
        const PhysicalBoxStrut& p = f->padding();
        return px(id == P::PaddingTop ? p.top : id == P::PaddingRight ? p.right : id == P::PaddingBottom ? p.bottom : p.left, zoom);
      }
      case P::Top: case P::Right: case P::Bottom: case P::Left:
        return resolvedInset(*o, style, id, zoom);
      case P::Transform: {
        if (!f || style.transform().empty()) return std::nullopt;
        return matrixText(style.transform().toMatrix(f->size().width.toDouble(), f->size().height.toDouble()));
      }
      case P::TransformOrigin: {
        // Blink resolves the origin against the border box, or against an empty one for an inline box.
        const PhysicalSize ref = f ? f->size() : PhysicalSize{};
        const style::TransformOrigin& t = style.transformOrigin();
        String out = px(t.x.resolveFloat(ref.width.toFloat()), zoom) + String(" ") +
                     px(t.y.resolveFloat(ref.height.toFloat()), zoom);
        if (t.z != 0) out = out + String(" ") + px(static_cast<double>(t.z), zoom);
        return out;
      }
      case P::PerspectiveOrigin: {
        const PhysicalSize ref = f ? f->size() : PhysicalSize{};
        const style::LengthPoint& p = style.perspectiveOrigin();
        return px(p.x.resolveFloat(ref.width.toFloat()), zoom) + String(" ") + px(p.y.resolveFloat(ref.height.toFloat()), zoom);
      }
      default:
        return box ? resolvedGridTrackList(*box, id == P::GridTemplateColumns) : std::nullopt;
    }
  }
};

}  // namespace

void installInnerTextProvider();  // scroll/rendered_text.cpp

void installResolvedValueProvider() {
  static LayoutResolvedValueProvider provider;
  style::setResolvedValueProvider(&provider);
  installInnerTextProvider();  // the other layout-aware CSSOM hook html asks for
}

}  // namespace web::layout
