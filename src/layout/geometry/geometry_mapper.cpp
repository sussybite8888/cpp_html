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
  const bool clipX = s.overflowX() != style::EOverflow::Visible, clipY = s.overflowY() != style::EOverflow::Visible;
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

// Walks from `box` up the fragment-container chain to `ancestor` (null: the viewport), applying each box's
// transform, its offset in the container fragment, sticky and anchor-scroll adjustments and the container's scroll.
// With kIncludeChildFrameOffset it goes on in the frame owner's document (content box of the owner, §16).
void climb(const LayoutBox& start, size_t fragmentIndex, gfx::DoubleQuad& quad, const LayoutBox* ancestor, uint32_t flags) {
  size_t index = fragmentIndex;
  const LayoutBox* b = &start;
  for (int depth = 0; b && b != ancestor; ++depth) {
    gfx::Transform t = transformForBox(*b, index);
    if (!t.isIdentity()) mapQuad(quad, t);
    const LayoutBox* container = b->fragmentContainer();
    if (b->isView() || !container) break;
    PhysicalOffset off = b->offsetInContainerFragment(index);
    if ((flags & kIncludeSticky) && b->isStickyPositioned()) {
      const PhysicalBoxFragment* f = b->fragment(index);
      if (const auto* data = f ? dynamic_cast<const StickyData*>(f->extensionData()) : nullptr) {
        const LayoutBox* sc = data->constraints.scrollContainer;
        gfx::Point scroll = sc && sc->scrollableArea() ? sc->scrollableArea()->scrollOffset() : gfx::Point();
        off += data->constraints.computeOffset(scroll);
      }
    }
    if ((flags & kIncludeAnchorScroll) && b->anchorScrollData()) off -= b->anchorScrollData()->accumulatedScrollOffset;
    moveQuad(quad, off.left.toDouble(), off.top.toDouble());
    // A fixed box whose container is the viewport does not move with the viewport's scroll (CSS Position 3 §2.1).
    if (!(container->isView() && b->isFixedPositioned())) applyScrollOf(*container, quad, flags);
    if ((flags & kApplyClips) && !container->isView()) clipToBox(quad, *container);
    index = b->containerFragmentIndex(index);
    b = container;
  }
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

// CSS Motion Path 1 §3.2: the point `distance` along a flattened path, and how the path runs there. A closed path wraps
// around; a distance on an open one clamps at its ends.
PathPoint pointAlongPath(const gfx::Path& path, double distance, bool percentage, double percentValue) {
  std::vector<gfx::DoublePoint> points;
  std::vector<bool> curved;  // the segment ending at this point is part of a curve
  gfx::DoublePoint start{}, current{};
  bool closed = false;
  const auto add = [&](gfx::DoublePoint p, bool isCurve = false) {
    points.push_back(p);
    curved.push_back(isCurve);
    current = p;
  };
  constexpr int kSegments = 32;
  for (const gfx::Path::Element& e : path.elements()) {
    const auto at = [&](int i) { return gfx::DoublePoint{e.points[i].x, e.points[i].y}; };
    switch (e.verb) {
      case gfx::Path::Verb::Move:
        if (!points.empty()) break;  // only the first subpath moves a box
        start = at(0);
        add(start);
        break;
      case gfx::Path::Verb::Line: add(at(0)); break;
      case gfx::Path::Verb::Quad: {
        const gfx::DoublePoint p0 = current;
        for (int i = 1; i <= kSegments; ++i) {
          const double t = static_cast<double>(i) / kSegments, u = 1 - t;
          add({u * u * p0.x + 2 * u * t * at(0).x + t * t * at(1).x, u * u * p0.y + 2 * u * t * at(0).y + t * t * at(1).y}, true);
        }
        break;
      }
      case gfx::Path::Verb::Cubic: {
        const gfx::DoublePoint p0 = current;
        for (int i = 1; i <= kSegments; ++i) {
          const double t = static_cast<double>(i) / kSegments, u = 1 - t;
          const double a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
          add({a * p0.x + b * at(0).x + c * at(1).x + d * at(2).x, a * p0.y + b * at(0).y + c * at(1).y + d * at(2).y}, true);
        }
        break;
      }
      case gfx::Path::Verb::Close:
        add(start);
        closed = true;
        break;
    }
    if (closed) break;
  }
  double total = 0;
  for (size_t i = 1; i < points.size(); ++i) total += std::hypot(points[i].x - points[i - 1].x, points[i].y - points[i - 1].y);
  if (points.empty()) return {};
  double d = percentage ? total * percentValue / 100 : distance;
  if (closed && total > 0) {
    d = std::fmod(d, total);
    if (d < 0) d += total;
  } else {
    d = std::clamp(d, 0.0, total);
  }
  for (size_t i = 1; i < points.size(); ++i) {
    const double dx = points[i].x - points[i - 1].x, dy = points[i].y - points[i - 1].y;
    const double length = std::hypot(dx, dy);
    if (length <= 0) continue;
    if (d <= length || i + 1 == points.size()) {
      const double t = d / length;
      // On a curve the tangent turns along the chord: halfway between the directions of the chords at either end.
      double tx = dx / length, ty = dy / length;
      const size_t other = t < 0.5 ? i - 1 : i + 1;
      if (other >= 1 && other < points.size() && curved[i] && curved[other]) {
        const double ox = points[other].x - points[other - 1].x, oy = points[other].y - points[other - 1].y;
        const double otherLength = std::hypot(ox, oy);
        if (otherLength > 0) {
          const double w = std::abs(t - 0.5);
          tx = tx * (1 - w) + ox / otherLength * w;
          ty = ty * (1 - w) + oy / otherLength * w;
        }
      }
      return {{points[i - 1].x + dx * t, points[i - 1].y + dy * t}, std::atan2(ty, tx)};
    }
    d -= length;
  }
  return {points.front(), 0};
}

// CSS Motion Path 1 §4: the box is moved so that its anchor point is at the point of the path given by offset-distance,
// and rotated by offset-rotate. The path's coordinates are in the containing block, from offset-position or the box's
// static place: the part of it this API can see is its own position there.
gfx::Transform offsetPathTransform(const LayoutBox& box, const style::ComputedStyle& s, double w, double h) {
  const style::ShapeSource& source = s.offsetPath();
  if (source.kind != style::ShapeSource::Kind::Shape || !source.shape) return gfx::Transform();
  const style::BasicShape& shape = *source.shape;
  const LayoutBox* cb = box.parentBox();
  const PhysicalBoxFragment* cbFragment = cb ? cb->firstFragment() : nullptr;
  const double cbW = cbFragment ? cbFragment->size().width.toDouble() : 0, cbH = cbFragment ? cbFragment->size().height.toDouble() : 0;
  const auto resolve = [](const style::Length& l, double base) {
    return l.isSpecified() ? static_cast<double>(l.resolveFloat(static_cast<float>(base))) : 0.0;
  };
  // offset-anchor: `auto` is the transform-origin; the initial offset-position `normal` the box's center for a ray.
  const style::LengthPoint anchorLengths = s.offsetAnchor() ? *s.offsetAnchor() : style::LengthPoint{s.transformOrigin().x, s.transformOrigin().y};
  const double anchorX = resolve(anchorLengths.x, w), anchorY = resolve(anchorLengths.y, h);
  const PhysicalOffset at = box.offsetInContainerFragment(0);
  gfx::Transform m;
  double angle = 0;
  const style::Length& distance = s.offsetDistance();
  if (shape.type == style::BasicShape::Type::Ray) {
    // §3.1 ray(): a straight line from the offset position at the given angle; the path length is its size keyword's.
    double originX = at.left.toDouble() + anchorX, originY = at.top.toDouble() + anchorY;
    if (s.offsetPosition().kind == style::OffsetPosition::Kind::Position) {
      originX = resolve(s.offsetPosition().position.x, cbW);
      originY = resolve(s.offsetPosition().position.y, cbH);
    }
    const double left = originX, right = cbW - originX, top = originY, bottom = cbH - originY;
    using RS = style::BasicShape::RaySize;
    double length = 0;
    const double absLeft = std::abs(left), absRight = std::abs(right), absTop = std::abs(top), absBottom = std::abs(bottom);
    switch (shape.raySize) {
      case RS::ClosestSide: length = std::min({absLeft, absRight, absTop, absBottom}); break;
      case RS::FarthestSide: length = std::max({absLeft, absRight, absTop, absBottom}); break;
      case RS::ClosestCorner: length = std::hypot(std::min(absLeft, absRight), std::min(absTop, absBottom)); break;
      case RS::FarthestCorner: length = std::hypot(std::max(absLeft, absRight), std::max(absTop, absBottom)); break;
      case RS::Sides: {
        const double radians = shape.angle * std::numbers::pi / 180;
        const double dx = std::sin(radians), dy = -std::cos(radians);
        double best = std::numeric_limits<double>::max();
        if (dx > 0) best = std::min(best, right / dx);
        if (dx < 0) best = std::min(best, -left / dx);
        if (dy > 0) best = std::min(best, bottom / dy);
        if (dy < 0) best = std::min(best, -top / dy);
        length = best == std::numeric_limits<double>::max() ? 0 : std::max(0.0, best);
        break;
      }
    }
    const double d = resolve(distance, length);
    const double radians = shape.angle * std::numbers::pi / 180;
    m.translate(originX - at.left.toDouble() - anchorX + d * std::sin(radians), originY - at.top.toDouble() - anchorY - d * std::cos(radians));
    angle = radians - std::numbers::pi / 2;
  } else {
    const gfx::Path path = shape.toPath({0, 0, static_cast<float>(cbW), static_cast<float>(cbH)});
    const PathPoint point = pointAlongPath(path, resolve(distance, 0), distance.hasPercent(), distance.isPercent() ? distance.value() : 0);
    m.translate(point.point.x - at.left.toDouble() - anchorX, point.point.y - at.top.toDouble() - anchorY);
    angle = point.angle;
  }
  const style::OffsetRotate& rotate = s.offsetRotate();
  double radians = rotate.angle * std::numbers::pi / 180;
  if (rotate.autoRotate) radians += angle + (rotate.reverse ? std::numbers::pi : 0);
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

gfx::Transform transformForBoxOfSize(const LayoutBox& box, PhysicalSize size) {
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
  if (hasOffset) m.preConcat(offsetPathTransform(box, s, w, h));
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
