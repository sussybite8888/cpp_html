// clip-path (CSS Masking 1 §5, CSS Shapes 1 §3.1, CSS Shapes 2 shape()): the reference box and the shape's outline. Chrome
// computes the reference box from the unsnapped box geometry, so a fractional box clips with an anti-aliased edge.
#include <algorithm>

#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "paint/box/box_geometry.h"
#include "paint/effects/effects.h"
#include "paint/foreign_paint.h"
#include "style/computed_style.h"
#include "style/types/shapes.h"

namespace web::paint {

namespace {

using style::GeometryBox;

// The union of an inline's fragments (CSS Masking 1 §5.1 for a box split over lines: Chrome uses the bounding box).
gfx::Rect inlineBounds(const layout::LayoutInline& object, layout::PhysicalOffset paintOffset) {
  gfx::Rect bounds;
  for (const layout::InlineFragmentRef& ref : object.fragmentRefs()) {
    layout::PhysicalRect rect;
    if (!layout::resolveInlineFragmentRef(ref, &rect)) continue;
    gfx::Rect r(paintOffset.left.toFloat() + rect.offset.left.toFloat(), paintOffset.top.toFloat() + rect.offset.top.toFloat(),
                rect.size.width.toFloat(), rect.size.height.toFloat());
    bounds = bounds.isEmpty() ? r : bounds.uniteEvenIfEmpty(r);
  }
  return bounds;
}

const layout::PhysicalBoxFragment* fragmentOf(const layout::LayoutObject& object) {
  return object.isBox() ? static_cast<const layout::LayoutBox&>(object).firstFragment() : nullptr;
}

// <geometry-box> per CSS Masking 1 §5.1: on a CSS box fill-box is the content box, stroke-box and view-box the border box.
GeometryBox cssBoxFor(GeometryBox box) {
  switch (box) {
    case GeometryBox::FillBox: return GeometryBox::ContentBox;
    case GeometryBox::StrokeBox: case GeometryBox::ViewBox: return GeometryBox::BorderBox;
    default: return box;
  }
}

gfx::BoxEdges marginEdges(const layout::LayoutObject& object) {
  if (!object.isBox()) return {};
  const auto& box = static_cast<const layout::LayoutBox&>(object);
  const layout::LayoutBox* cb = box.containingBlock();
  layout::PhysicalBoxStrut m = box.marginsFor(cb ? cb->size().width : layout::LayoutUnit());
  return gfx::BoxEdges(m.top.toFloat(), m.right.toFloat(), m.bottom.toFloat(), m.left.toFloat());
}

gfx::Rect referenceBox(const layout::LayoutObject& object, GeometryBox which, layout::PhysicalOffset paintOffset) {
  gfx::Rect border = borderBoxFor(object, paintOffset);
  const layout::PhysicalBoxFragment* f = fragmentOf(object);
  if (!f) return border;
  const layout::PhysicalBoxStrut& b = f->borders();
  const layout::PhysicalBoxStrut& p = f->padding();
  switch (cssBoxFor(which)) {
    case GeometryBox::MarginBox: {
      gfx::BoxEdges m = marginEdges(object);
      return gfx::Rect::fromEdges(border.x - m.left, border.y - m.top, border.right() + m.right, border.bottom() + m.bottom);
    }
    case GeometryBox::PaddingBox:
      border.inset(b.left.toFloat(), b.top.toFloat(), b.right.toFloat(), b.bottom.toFloat());
      return border;
    case GeometryBox::ContentBox:
      border.inset((b.left + p.left).toFloat(), (b.top + p.top).toFloat(), (b.right + p.right).toFloat(), (b.bottom + p.bottom).toFloat());
      return border;
    default:
      return border;
  }
}

// `clip-path: <geometry-box>` alone: the box's shape with its corners (§5.1 "uses the rounded corners of the box").
gfx::Path boxShape(const layout::LayoutObject& object, GeometryBox which, layout::PhysicalOffset paintOffset) {
  const layout::PhysicalBoxFragment* f = fragmentOf(object);
  gfx::Path path;
  if (!f) {
    path.addRect(referenceBox(object, which, paintOffset));
    return path;
  }
  box::BoxGeometry g = box::computeBoxGeometry(*f, paintOffset, object.style());
  switch (cssBoxFor(which)) {
    case GeometryBox::MarginBox: path.addRoundedRect(box::outsetRoundedRect(g.outer, marginEdges(object))); break;
    case GeometryBox::PaddingBox: path.addRoundedRect(g.paddingBox); break;
    case GeometryBox::ContentBox: path.addRoundedRect(g.contentBox); break;
    default: path.addRoundedRect(g.outer); break;
  }
  return path;
}

}  // namespace

gfx::Rect borderBoxFor(const layout::LayoutObject& object, layout::PhysicalOffset paintOffset) {
  if (object.isInline()) return inlineBounds(static_cast<const layout::LayoutInline&>(object), paintOffset);
  const layout::PhysicalBoxFragment* f = fragmentOf(object);
  if (!f) return {};
  return gfx::Rect(paintOffset.left.toFloat(), paintOffset.top.toFloat(), f->size().width.toFloat(), f->size().height.toFloat());
}

gfx::RoundedRect roundedBorderFor(const layout::LayoutObject& object, layout::PhysicalOffset paintOffset) {
  if (const layout::PhysicalBoxFragment* f = fragmentOf(object)) return box::computeBoxGeometry(*f, paintOffset, object.style()).outer;
  gfx::RoundedRect r;
  r.rect = borderBoxFor(object, paintOffset);
  return r;
}

std::optional<ClipPathShape> clipPathFor(const layout::LayoutObject& object, layout::PhysicalOffset paintOffset) {
  const style::ShapeSource& source = object.style().clipPath();
  ClipPathShape out;
  switch (source.kind) {
    case style::ShapeSource::Kind::None:
    case style::ShapeSource::Kind::Image:
      return std::nullopt;
    case style::ShapeSource::Kind::Box:
      out.path = boxShape(object, source.box.value_or(GeometryBox::BorderBox), paintOffset);
      return out;
    case style::ShapeSource::Kind::Shape: {
      if (!source.shape) return std::nullopt;
      gfx::Rect reference = referenceBox(object, source.box.value_or(GeometryBox::BorderBox), paintOffset);
      out.path = source.shape->toPath(reference);
      out.rule = source.shape->evenOdd ? gfx::FillRule::EvenOdd : gfx::FillRule::NonZero;
      return out;
    }
    case style::ShapeSource::Kind::Reference: {
      // §5.1: a reference to a missing <clipPath> is ignored. svg answers through its ForeignPainter.
      ForeignPainter* svg = foreignPainterFor(svgNamespace());
      gfx::Rect reference = referenceBox(object, GeometryBox::BorderBox, paintOffset);
      std::optional<gfx::Path> path = svg ? svg->clipPathFor(object, source.fragment, reference) : std::nullopt;
      if (!path) return std::nullopt;
      out.path = std::move(*path);
      return out;
    }
  }
  return std::nullopt;
}

}  // namespace web::paint
