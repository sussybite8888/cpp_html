// Geometry mapper (docs/design/layout.md §16). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/geometry/geometry_mapper.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

#include "gfx/path.h"
#include "layout/foreign_layout.h"
#include "layout/fragment/fragment_data.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "layout/scroll/scrollable_area.h"
#include "style/types/box.h"
#include "style/types/shapes.h"
#include "style/types/transforms.h"

namespace web::layout {

namespace {

FrameOwnerLookup gFrameOwnerLookup = nullptr;

void mapQuad(gfx::DoubleQuad& q, const gfx::Transform& t) {
  for (gfx::DoublePoint* p : {&q.p1, &q.p2, &q.p3, &q.p4})
    if (auto mapped = t.mapPoint(*p)) *p = *mapped;
}

void moveQuad(gfx::DoubleQuad& q, double dx, double dy) {
  for (gfx::DoublePoint* p : {&q.p1, &q.p2, &q.p3, &q.p4}) { p->x += dx; p->y += dy; }
}

PhysicalRect boxRectFor(const PhysicalBoxFragment& f, uint32_t flags) {
  if (flags & kUseContentBox) return f.contentBoxRect();
  if (flags & kUsePaddingBox) return f.paddingBoxRect();
  return f.borderBoxRect();
}

// CSS Overflow 3 §3: what a box clips of what is inside it, in its own coordinates, per axis.
void clipToBox(gfx::DoubleQuad& quad, const LayoutBox& box) {
  const style::ComputedStyle& s = box.style();
  const bool givenAway = overflowPropagatesToViewport(box);  // §3.3
  const bool clipX = !givenAway && s.overflowX() != style::EOverflow::Visible;
  const bool clipY = !givenAway && s.overflowY() != style::EOverflow::Visible;
  const bool paintContained = style::containFlags(s).paint;
  if (!clipX && !clipY && !paintContained) return;
  const PhysicalBoxFragment* f = box.firstFragment();
  if (!f) return;
  const gfx::DoubleRect padding = f->paddingBoxRect().toDoubleRect();
  gfx::DoubleRect r = quad.boundingBox();
  gfx::DoubleRect clip = r;
  if (clipX || paintContained) { clip.x = padding.x; clip.width = padding.width; }
  if (clipY || paintContained) { clip.y = padding.y; clip.height = padding.height; }
  quad = gfx::DoubleQuad::fromRect(r.intersection(clip));
}

// What is inside a scroll container moves with its scroll offset, unless the scroller is the viewport and the box fixed.
void applyScrollOf(const LayoutBox& container, gfx::DoubleQuad& quad, uint32_t flags) {
  if (!(flags & kIncludeScroll) || !container.scrollableArea()) return;
  const gfx::Point s = container.scrollableArea()->scrollOffset();
  moveQuad(quad, -s.x, -s.y);
}

// CSS Transforms 2 §6.1: whether a box's children are in the same 3D rendering context as it is. Grouping properties (§6.2)
// make the used value of transform-style flat.
bool keeps3D(const LayoutBox& box) {
  const style::ComputedStyle& s = box.style();
  if (s.transformStyle() != style::ETransformStyle::Preserve3d) return false;
  if (s.overflowX() != style::EOverflow::Visible || s.overflowY() != style::EOverflow::Visible || s.opacity() < 1) return false;
  if (!s.filter().empty() || s.clipPath().kind != style::ShapeSource::Kind::None || s.isolation() != style::EIsolation::Auto ||
      s.mixBlendMode() != style::EBlendMode::Normal || style::containFlags(s).paint) {
    return false;
  }
  for (const style::MaskImageList::Item& item : s.maskImage().images)
    if (item.image) return false;
  return true;
}

// Walks from `box` up the fragment-container chain to `ancestor` (null: the viewport), applying each box's
// transform, its offset in the container fragment, sticky and anchor-scroll adjustments and the container's scroll.
// Inside a 3D rendering context the matrices add up, and only its root flattens the result onto its plane.
// With kIncludeChildFrameOffset it goes on in the frame owner's document (content box of the owner, §16).
void climb(const LayoutBox& start, size_t fragmentIndex, gfx::DoubleQuad& quad, const LayoutBox* ancestor, uint32_t flags) {
  size_t index = fragmentIndex;
  const LayoutBox* b = &start;
  gfx::Transform pending;
  for (int depth = 0; b && b != ancestor; ++depth) {
    gfx::Transform t = transformForBox(*b, index);
    t.preConcat(pending);
    pending = gfx::Transform();
    const LayoutBox* container = b->isView() ? nullptr : b->fragmentContainer();
    if (!container) {
      if (!t.isIdentity()) mapQuad(quad, t);
      break;
    }
    PhysicalOffset off = b->offsetInContainerFragment(index);
    if (flags & kIncludeSticky) off += stickyOffsetOf(*b, index);
    if ((flags & kIncludeAnchorScroll) && b->anchorScrollData()) off -= b->anchorScrollData()->accumulatedScrollOffset;
    if (keeps3D(*container)) {
      pending = gfx::Transform::translation(off.left.toDouble(), off.top.toDouble());
      pending.preConcat(t);
    } else {
      if (!t.isIdentity()) mapQuad(quad, t);
      moveQuad(quad, off.left.toDouble(), off.top.toDouble());
      // A fixed box whose container is the viewport does not move with the viewport's scroll (CSS Position 3 §2.1).
      if (!(container->isView() && b->isFixedPositioned())) applyScrollOf(*container, quad, flags);
      if ((flags & kApplyClips) && !container->isView()) clipToBox(quad, *container);
    }
    index = b->containerFragmentIndex(index);
    b = container;
  }
  if (!pending.isIdentity()) mapQuad(quad, pending);
  if (!(flags & kIncludeChildFrameOffset) || (flags & kStopAtFrameRoot) || ancestor || !b || !b->isView()) return;
  // The frame's viewport sits at the owner's content box in the parent frame.
  dom::Element* owner = gFrameOwnerLookup ? gFrameOwnerLookup(*static_cast<const LayoutView*>(b)) : nullptr;
  const LayoutObject* ownerObject = owner ? owner->layoutObject() : nullptr;
  if (!ownerObject || !ownerObject->isBox()) return;
  const auto& ownerBox = static_cast<const LayoutBox&>(*ownerObject);
  if (const PhysicalBoxFragment* f = ownerBox.firstFragment()) {
    const PhysicalRect content = f->contentBoxRect();
    moveQuad(quad, content.x().toDouble(), content.y().toDouble());
    climb(ownerBox, 0, quad, nullptr, flags);
  }
}

// Inline content is in its containing box's coordinates, inside that box's scrolling and clip.
void climbFromInside(const LayoutBox& box, size_t fragmentIndex, gfx::DoubleQuad& quad, const LayoutBox* ancestor, uint32_t flags) {
  applyScrollOf(box, quad, flags);
  if (flags & kApplyClips) clipToBox(quad, box);
  climb(box, fragmentIndex, quad, ancestor, flags);
}

// CSS Box 3 §4: what percentages of padding are of, for the content box a transform can refer to.
LayoutUnit percentageBaseForPadding(const LayoutBox& box) {
  const LayoutBox* parent = box.parentBox();
  const PhysicalBoxFragment* f = parent ? parent->firstFragment() : nullptr;
  if (!f) return LayoutUnit();
  const PhysicalRect content = f->contentBoxRect();
  return parent->style().isHorizontalWritingMode() ? content.width() : content.height();
}

struct PathPoint {
  gfx::DoublePoint point;
  double angle = 0;  // of the path there, radians
};

// A piece of a flattened path, with the directions of the path at its two ends.
struct PathPiece {
  gfx::DoublePoint from, to, startDirection, endDirection;
  double length = 0;
};

gfx::DoublePoint unitOr(double x, double y, gfx::DoublePoint fallback) {
  const double length = std::hypot(x, y);
  return length > 0 ? gfx::DoublePoint{x / length, y / length} : fallback;
}

// Goes through the path flattened, in the order Blink's Path::PointAndNormalAtLength goes through its contours: from one
// subpath to the next nothing is added to the length. A curve is cut in pieces whose directions come from its derivative, so
// that the direction at the ends is exact. `visit` says when it has seen enough. A hostile path costs time here, no memory.
template <typename Visit>
void forEachPathPiece(const gfx::Path& path, bool& closed, const Visit& visit) {
  gfx::DoublePoint start{}, current{};
  bool done = false;
  const auto add = [&](gfx::DoublePoint to, gfx::DoublePoint startDirection, gfx::DoublePoint endDirection) {
    const double dx = to.x - current.x, dy = to.y - current.y, length = std::hypot(dx, dy);
    if (length > 0 && !done) {
      const gfx::DoublePoint chord{dx / length, dy / length};
      done = visit(PathPiece{current, to, unitOr(startDirection.x, startDirection.y, chord),
                             unitOr(endDirection.x, endDirection.y, chord), length});
    }
    current = to;
  };
  constexpr int kPieces = 64;
  // `at` and `derivative` take t in [0, 1].
  const auto curve = [&](const auto& at, const auto& derivative) {
    for (int i = 1; i <= kPieces && !done; ++i) {
      const double t0 = static_cast<double>(i - 1) / kPieces, t1 = static_cast<double>(i) / kPieces;
      add(at(t1), derivative(t0), derivative(t1));
    }
  };
  closed = false;
  for (const gfx::Path::Element& e : path.elements()) {
    if (done) return;
    const auto at = [&](int i) { return gfx::DoublePoint{e.points[i].x, e.points[i].y}; };
    closed = false;
    switch (e.verb) {
      case gfx::Path::Verb::Move: start = current = at(0); break;
      case gfx::Path::Verb::Line: add(at(0), {}, {}); break;
      case gfx::Path::Verb::Quad: {
        const gfx::DoublePoint p0 = current, p1 = at(0), p2 = at(1);
        curve([&](double t) {
                const double u = 1 - t;
                return gfx::DoublePoint{u * u * p0.x + 2 * u * t * p1.x + t * t * p2.x, u * u * p0.y + 2 * u * t * p1.y + t * t * p2.y};
              },
              [&](double t) {
                const double u = 1 - t;
                return gfx::DoublePoint{2 * u * (p1.x - p0.x) + 2 * t * (p2.x - p1.x), 2 * u * (p1.y - p0.y) + 2 * t * (p2.y - p1.y)};
              });
        break;
      }
      case gfx::Path::Verb::Cubic: {
        const gfx::DoublePoint p0 = current, p1 = at(0), p2 = at(1), p3 = at(2);
        curve([&](double t) {
                const double u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
                return gfx::DoublePoint{a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y};
              },
              [&](double t) {
                const double u = 1 - t, a = 3 * u * u, b = 6 * u * t, c = 3 * t * t;
                return gfx::DoublePoint{a * (p1.x - p0.x) + b * (p2.x - p1.x) + c * (p3.x - p2.x),
                                        a * (p1.y - p0.y) + b * (p2.y - p1.y) + c * (p3.y - p2.y)};
              });
        break;
      }
      case gfx::Path::Verb::Close:
        add(start, {}, {});
        closed = true;
        break;
    }
  }
}

// CSS Motion Path 1 §3.2: the point at `distance` along a path, and how the path runs there. A closed path wraps around; a
// distance on an open one clamps at its ends.
PathPoint pointAlongPath(const gfx::Path& path, const style::Length& distance) {
  bool closed = false;
  double total = 0;
  forEachPathPiece(path, closed, [&](const PathPiece& piece) {
    total += piece.length;
    return false;
  });
  if (total <= 0) return {};
  double d = distance.isSpecified() ? static_cast<double>(distance.resolveFloat(static_cast<float>(total))) : 0.0;
  if (closed) {
    d = std::fmod(d, total);
    if (d < 0) d += total;
  } else {
    d = std::clamp(d, 0.0, total);
  }
  PathPoint point;
  bool ignored = false;
  forEachPathPiece(path, ignored, [&](const PathPiece& piece) {
    // Rounding may leave a bit of distance after the last piece: that one goes to its end.
    const double t = std::min(d / piece.length, 1.0), u = 1 - t;
    const gfx::DoublePoint direction = unitOr(piece.startDirection.x * u + piece.endDirection.x * t,
                                              piece.startDirection.y * u + piece.endDirection.y * t, piece.endDirection);
    point = {{piece.from.x * u + piece.to.x * t, piece.from.y * u + piece.to.y * t}, std::atan2(direction.y, direction.x)};
    d -= piece.length;
    return d <= 0;
  });
  return point;
}

// CSS Motion Path 1 §4: the box is moved so that its anchor point is at the point of the path given by offset-distance, and
// rotated by offset-rotate. As measured on Chrome:
//   * path() has its origin at the box's own position, wherever offset-position is.
//   * ray() and the shapes are in the <coord-box> of the containing block (its border box by default). They start from
//     offset-position, which is the center of that box for `normal` and the box's own position for `auto`, as does a circle
//     or ellipse without `at`.
// A deliberate deviation: Chrome computes the reference box when the box is laid out, before its containing block has its
// new size, so a first load sees the size from the pass before (auto widths 15px less, from a pass with a scrollbar, and 0x0
// for a first child that is not laid out again). This uses the size the containing block has.
gfx::Transform offsetPathTransform(const LayoutBox& box, const style::ComputedStyle& s, PhysicalSize borderBox, double w, double h,
                                   const OffsetPathContainer* given) {
  const style::ShapeSource& source = s.offsetPath();
  if (source.kind != style::ShapeSource::Kind::Shape && source.kind != style::ShapeSource::Kind::Box) return gfx::Transform();
  if (source.kind == style::ShapeSource::Kind::Shape && !source.shape) return gfx::Transform();
  OffsetPathContainer container;
  if (given) {
    container = *given;
  } else if (const LayoutBox* cb = box.fragmentContainer()) {
    if (const PhysicalBoxFragment* f = cb->firstFragment()) container = {f->size(), f->borders(), f->padding()};
  }
  // The reference box in the containing block's coordinates.
  PhysicalBoxStrut inset;
  switch (source.box.value_or(style::GeometryBox::BorderBox)) {
    case style::GeometryBox::ContentBox: case style::GeometryBox::FillBox:
      inset = {container.borders.top + container.padding.top, container.borders.right + container.padding.right,
               container.borders.bottom + container.padding.bottom, container.borders.left + container.padding.left};
      break;
    case style::GeometryBox::PaddingBox: inset = container.borders; break;
    default: break;
  }
  const double refX = inset.left.toDouble(), refY = inset.top.toDouble();
  const double refW = std::max(0.0, (container.size.width - inset.horizontalSum()).toDouble());
  const double refH = std::max(0.0, (container.size.height - inset.verticalSum()).toDouble());
  const PhysicalOffset at = box.offsetInContainerFragment(0);
  const double atX = at.left.toDouble(), atY = at.top.toDouble();
  const auto resolve = [](const style::Length& l, double base) {
    return l.isSpecified() ? static_cast<double>(l.resolveFloat(static_cast<float>(base))) : 0.0;
  };
  // Where a ray or a circle without a center starts, in the reference box.
  double startX = refW / 2, startY = refH / 2;
  if (s.offsetPosition().kind == style::OffsetPosition::Kind::Auto) {
    startX = atX - refX;
    startY = atY - refY;
  } else if (s.offsetPosition().kind == style::OffsetPosition::Kind::Position) {
    startX = resolve(s.offsetPosition().position.x, refW);
    startY = resolve(s.offsetPosition().position.y, refH);
  }
  // offset-anchor: `auto` is the transform-origin.
  const style::LengthPoint anchorLengths = s.offsetAnchor() ? *s.offsetAnchor() : style::LengthPoint{s.transformOrigin().x, s.transformOrigin().y};
  const double anchorX = resolve(anchorLengths.x, w), anchorY = resolve(anchorLengths.y, h);
  const style::Length& distance = s.offsetDistance();
  const auto reference = gfx::Rect(0, 0, static_cast<float>(refW), static_cast<float>(refH));
  // The point in the box's own coordinates.
  PathPoint point;
  if (source.kind == style::ShapeSource::Kind::Box) {
    // §3.1 <coord-box>: the outline of the box, with the corners of the containing block.
    style::BasicShape outline;
    for (style::Length& edge : outline.edges) edge = style::Length::fixed(0);
    if (const LayoutBox* cb = box.fragmentContainer()) {
      const style::ComputedStyle& c = cb->style();
      outline.radii[0] = c.borderTopLeftRadius();
      outline.radii[1] = c.borderTopRightRadius();
      outline.radii[2] = c.borderBottomRightRadius();
      outline.radii[3] = c.borderBottomLeftRadius();
    }
    point = pointAlongPath(outline.toPath(reference), distance);
    point.point = {point.point.x + refX - atX, point.point.y + refY - atY};
  } else if (const style::BasicShape& shape = *source.shape; shape.type == style::BasicShape::Type::Ray) {
    // §3.1 ray(): a straight line from where it starts at the given angle; the path length is its size keyword's.
    if (shape.hasCenter) {
      startX = resolve(shape.center.x, refW);
      startY = resolve(shape.center.y, refH);
    }
    const double left = std::abs(startX), right = std::abs(refW - startX), top = std::abs(startY), bottom = std::abs(refH - startY);
    const double radians = shape.angle * std::numbers::pi / 180;
    const double dx = std::sin(radians), dy = -std::cos(radians);
    using RS = style::BasicShape::RaySize;
    double length = 0;
    switch (shape.raySize) {
      case RS::ClosestSide: length = std::min({left, right, top, bottom}); break;
      case RS::FarthestSide: length = std::max({left, right, top, bottom}); break;
      case RS::ClosestCorner: length = std::hypot(std::min(left, right), std::min(top, bottom)); break;
      case RS::FarthestCorner: length = std::hypot(std::max(left, right), std::max(top, bottom)); break;
      case RS::Sides: {
        double best = std::numeric_limits<double>::max();
        if (dx > 0) best = std::min(best, (refW - startX) / dx);
        if (dx < 0) best = std::min(best, -startX / dx);
        if (dy > 0) best = std::min(best, (refH - startY) / dy);
        if (dy < 0) best = std::min(best, -startY / dy);
        length = best == std::numeric_limits<double>::max() ? 0 : std::max(0.0, best);
        break;
      }
    }
    // `contain`: the length is less half the larger side of the border box, so that the box stays in at 100%.
    if (shape.rayContain) length = std::max(0.0, length - std::max(borderBox.width.toDouble(), borderBox.height.toDouble()) / 2);
    const double d = resolve(distance, length);
    point = {{startX + d * dx + refX - atX, startY + d * dy + refY - atY}, radians - std::numbers::pi / 2};
  } else if (shape.type == style::BasicShape::Type::Path) {
    point = pointAlongPath(shape.toPath({0, 0, 0, 0}), distance);
  } else if ((shape.type == style::BasicShape::Type::Circle || shape.type == style::BasicShape::Type::Ellipse) && !shape.hasCenter) {
    style::BasicShape centered = shape;
    centered.center = {style::Length::fixed(static_cast<float>(startX)), style::Length::fixed(static_cast<float>(startY))};
    point = pointAlongPath(centered.toPath(reference), distance);
    point.point = {point.point.x + refX - atX, point.point.y + refY - atY};
  } else {
    point = pointAlongPath(shape.toPath(reference), distance);
    point.point = {point.point.x + refX - atX, point.point.y + refY - atY};
  }
  gfx::Transform m;
  m.translate(point.point.x - anchorX, point.point.y - anchorY);
  const style::OffsetRotate& rotate = s.offsetRotate();
  double radians = rotate.angle * std::numbers::pi / 180;
  if (rotate.autoRotate) radians += point.angle + (rotate.reverse ? std::numbers::pi : 0);
  if (radians != 0) {
    gfx::Transform r = gfx::Transform::rotation(0, 0, 1, radians);
    // About the anchor: transform-origin wraps all of this, and the two are apart when offset-anchor is set.
    r.applyTransformOrigin(anchorX - resolve(s.transformOrigin().x, w), anchorY - resolve(s.transformOrigin().y, h), 0);
    m.preConcat(r);
  }
  return m;
}

const LayoutBox* containingBoxForQuads(const LayoutObject& o) {
  return o.isBox() ? static_cast<const LayoutBox*>(&o) : o.parentBox();
}

}  // namespace

// CSS Transforms 2 §6 with the border box replaced by the `transform-box` reference box, CSS Transforms 1 §5.1 keywords
// resolved by style. The perspective of the containing box applies around its perspective-origin (§6.1): only a box that
// transforms can tell, since the plane z = 0 stays where it is.
void setFrameOwnerLookup(FrameOwnerLookup lookup) { gFrameOwnerLookup = lookup; }

gfx::Transform transformForBoxOfSize(const LayoutBox& box, PhysicalSize size, const OffsetPathContainer* container) {
  const style::ComputedStyle& s = box.style();
  const bool transforms = !s.transform().empty() || s.translate() || s.rotate() || s.scale();
  const bool hasOffset = s.offsetPath().kind != style::ShapeSource::Kind::None;
  if ((!transforms && !hasOffset) || box.isInline()) return gfx::Transform();
  // §2.2 reference box: content-box and fill-box the content box; border-box, stroke-box and view-box the border box.
  double refX = 0, refY = 0, w = size.width.toDouble(), h = size.height.toDouble();
  if (s.transformBox() == style::ETransformBox::ContentBox || s.transformBox() == style::ETransformBox::FillBox) {
    const PhysicalBoxStrut borders = box.borderWidths();
    const PhysicalBoxStrut padding = computePhysicalPadding(s, percentageBaseForPadding(box));
    refX = (borders.left + padding.left).toDouble();
    refY = (borders.top + padding.top).toDouble();
    w = std::max(0.0, w - (borders.horizontalSum() + padding.horizontalSum()).toDouble());
    h = std::max(0.0, h - (borders.verticalSum() + padding.verticalSum()).toDouble());
  }
  gfx::Transform m;
  if (s.translate()) m.preConcat(s.translate()->toMatrix(w, h));
  if (s.rotate()) m.preConcat(s.rotate()->toMatrix(w, h));
  if (s.scale()) m.preConcat(s.scale()->toMatrix(w, h));
  if (hasOffset) m.preConcat(offsetPathTransform(box, s, size, w, h, container));
  m.preConcat(s.transform().toMatrix(w, h));
  if (m.isIdentity()) return m;
  const auto resolve = [](const style::Length& l, double base) {
    return l.isSpecified() ? static_cast<double>(l.resolveFloat(static_cast<float>(base))) : 0.0;
  };
  const style::TransformOrigin& origin = s.transformOrigin();
  m.applyTransformOrigin(refX + resolve(origin.x, w), refY + resolve(origin.y, h), origin.z);
  // CSS Transforms 2 §12: the containing box's perspective.
  if (const LayoutBox* parent = box.parentBox(); parent && parent->style().perspective() && *parent->style().perspective() > 0) {
    const PhysicalBoxFragment* pf = parent->firstFragment();
    const double pw = pf ? pf->size().width.toDouble() : 0, ph = pf ? pf->size().height.toDouble() : 0;
    const style::LengthPoint& po = parent->style().perspectiveOrigin();
    const PhysicalOffset at = box.offsetInContainerFragment(0);
    gfx::Transform p = gfx::Transform::perspective(*parent->style().perspective());
    p.applyTransformOrigin(resolve(po.x, pw) - at.left.toDouble(), resolve(po.y, ph) - at.top.toDouble(), 0);
    p.preConcat(m);
    return p;
  }
  return m;
}

gfx::Transform transformForBox(const LayoutBox& box, size_t fragmentIndex) {
  const style::ComputedStyle& s = box.style();
  if ((s.transform().empty() && !s.translate() && !s.rotate() && !s.scale() &&
       s.offsetPath().kind == style::ShapeSource::Kind::None) || box.isInline()) {
    return gfx::Transform();
  }
  const PhysicalBoxFragment* f = box.fragment(fragmentIndex);
  return transformForBoxOfSize(box, f ? f->size() : PhysicalSize());
}

const PhysicalFragment* resolveInlineFragmentRef(const InlineFragmentRef& ref, PhysicalRect* rect) {
  if (!ref.containingBox) return nullptr;
  const PhysicalBoxFragment* box = ref.containingBox->fragment(ref.fragmentIndex);
  if (!box || ref.lineIndex >= box->children().size()) return nullptr;
  const PhysicalFragmentLink& line = box->children()[ref.lineIndex];
  if (!line.fragment->isLineBox()) return nullptr;
  const auto& children = static_cast<const PhysicalLineBoxFragment&>(*line.fragment).children();
  if (ref.childIndex >= children.size()) return nullptr;
  const PhysicalFragmentLink& child = children[ref.childIndex];
  if (rect) *rect = {line.offset + child.offset, child.fragment->size()};
  return child.fragment.get();
}

gfx::DoubleQuad mapLocalRectToAncestor(const LayoutObject& object, const PhysicalRect& local, const LayoutBox* ancestor,
                                       uint32_t flags) {
  gfx::DoubleQuad quad = gfx::DoubleQuad::fromRect(local.toDoubleRect());
  if (object.isBox()) {
    climb(static_cast<const LayoutBox&>(object), 0, quad, ancestor, flags);
  } else if (const LayoutBox* box = containingBoxForQuads(object)) {
    climbFromInside(*box, 0, quad, ancestor, flags);
  }
  return quad;
}

PhysicalOffset stickyOffsetOf(const LayoutBox& box, size_t fragmentIndex) {
  if (!box.isStickyPositioned()) return {};
  const PhysicalBoxFragment* f = box.fragment(fragmentIndex);
  const auto* data = f ? dynamic_cast<const StickyData*>(f->extensionData()) : nullptr;
  if (!data) return {};
  const LayoutBox* sc = data->constraints.scrollContainer;
  const gfx::Point scroll = sc && sc->scrollableArea() ? sc->scrollableArea()->scrollOffset() : gfx::Point();
  return data->constraints.computeOffset(scroll);
}

std::vector<gfx::DoubleQuad> mapLocalQuadsToViewport(const LayoutObject& object, uint32_t flags) {
  std::vector<gfx::DoubleQuad> quads;
  auto addRefs = [&](std::span<const InlineFragmentRef> refs) {
    for (const InlineFragmentRef& ref : refs) {
      PhysicalRect rect;
      const PhysicalFragment* f = resolveInlineFragmentRef(ref, &rect);
      if (!f || f->layoutObject() != &object) continue;
      gfx::DoubleQuad q = gfx::DoubleQuad::fromRect(rect.toDoubleRect());
      climbFromInside(*ref.containingBox, ref.fragmentIndex, q, nullptr, flags);
      quads.push_back(q);
    }
  };
  if (object.isText()) {
    addRefs(static_cast<const LayoutText&>(object).fragmentRefs());
  } else if (object.isInline()) {
    addRefs(static_cast<const LayoutInline&>(object).fragmentRefs());
    // An empty inline box in a formatting context with nothing on its lines has no line box to be on: it is at the start
    // of the content box, without size (as measured; Blink has an empty line box for it).
    if (quads.empty()) {
      const LayoutBox* box = object.parentBox();
      if (const PhysicalBoxFragment* f = box ? box->firstFragment() : nullptr) {
        const PhysicalRect content = f->contentBoxRect();
        gfx::DoubleQuad q = gfx::DoubleQuad::fromRect({content.x().toDouble(), content.y().toDouble(), 0, 0});
        climbFromInside(*box, 0, q, nullptr, flags);
        quads.push_back(q);
      }
    }
  } else if (object.isForeign()) {
    const ForeignGeometryProvider* provider = foreignGeometryProviderFor(object);
    const LayoutBox* root = object.parentBox();
    if (!provider || !root) return quads;
    for (gfx::DoubleQuad q : provider->absoluteQuads(object)) {
      climb(*root, 0, q, nullptr, flags);
      quads.push_back(q);
    }
  } else {
    const auto& box = static_cast<const LayoutBox&>(object);
    for (size_t i = 0; i < box.layoutResults().size(); ++i) {
      const PhysicalBoxFragment* f = box.fragment(i);
      if (!f) continue;
      gfx::DoubleQuad q = gfx::DoubleQuad::fromRect(boxRectFor(*f, flags).toDoubleRect());
      climb(box, i, q, nullptr, flags);
      quads.push_back(q);
    }
  }
  return quads;
}

PhysicalOffset fragmentOffsetInRoot(const LayoutBox& box, size_t fragmentIndex) {
  PhysicalOffset offset;
  size_t index = fragmentIndex;
  for (const LayoutBox* b = &box; b && !b->isView() && b->fragmentContainer(); b = b->fragmentContainer()) {
    offset += b->offsetInContainerFragment(index);
    index = b->containerFragmentIndex(index);
  }
  return offset;
}

std::vector<gfx::DoubleQuad> textQuads(const LayoutText& text, uint32_t domStart, uint32_t domEnd, uint32_t flags) {
  std::vector<gfx::DoubleQuad> quads;
  for (const InlineFragmentRef& ref : text.fragmentRefs()) {
    PhysicalRect rect;
    const PhysicalFragment* f = resolveInlineFragmentRef(ref, &rect);
    if (!f || !f->isText() || f->layoutObject() != &text) continue;
    const auto& tf = static_cast<const PhysicalTextFragment&>(*f);
    const OffsetMapping* mapping = tf.itemsData() ? tf.itemsData()->offsetMapping.get() : nullptr;
    uint32_t cs = tf.startOffset(), ce = tf.endOffset();
    if (mapping && text.node()) {
      cs = mapping->textContentOffset(*text.node(), domStart).value_or(tf.startOffset());
      ce = mapping->textContentOffset(*text.node(), domEnd).value_or(tf.endOffset());
    }
    uint32_t a = std::max(cs, tf.startOffset()), b = std::min(ce, tf.endOffset());
    if (a > b || (a == b && cs != ce)) continue;
    const ShapeResultView& shape = tf.shape();
    if (shape.result && (a != tf.startOffset() || b != tf.endOffset())) {
      float base = shape.result->positionForOffset(tf.startOffset());
      float x0 = shape.result->positionForOffset(a) - base, x1 = shape.result->positionForOffset(b) - base;
      rect.offset.left += LayoutUnit(x0);
      rect.size.width = LayoutUnit(x1 - x0);
    }
    gfx::DoubleQuad q = gfx::DoubleQuad::fromRect(rect.toDoubleRect());
    climbFromInside(*ref.containingBox, ref.fragmentIndex, q, nullptr, flags);
    quads.push_back(q);
  }
  return quads;
}

}  // namespace web::layout
