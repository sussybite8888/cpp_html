// Geometry mapper (docs/design/layout.md §16). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/geometry/geometry_mapper.h"

#include <cmath>
#include <numbers>

#include "css/values/css_value.h"
#include "layout/foreign_layout.h"
#include "layout/fragment/fragment_data.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "layout/scroll/scrollable_area.h"

namespace web::layout {

namespace {

// A computed <length-percentage>, <number> or <angle> (radians for angles); percentages against `ref`.
double numeric(const css::CSSValue* v, double ref, double fontSize) {
  if (!v || !v->is<css::CSSNumericValue>()) return 0;
  const auto& n = v->to<css::CSSNumericValue>();
  switch (n.unit()) {
    case css::Unit::Number: case css::Unit::Integer: case css::Unit::Px: return n.value();
    case css::Unit::Percentage: return n.value() * ref / 100;
    case css::Unit::Em: return n.value() * fontSize;
    case css::Unit::Deg: return n.value() * std::numbers::pi / 180;
    case css::Unit::Grad: return n.value() * std::numbers::pi / 200;
    case css::Unit::Turn: return n.value() * 2 * std::numbers::pi;
    case css::Unit::Rad: return n.value();
    default: return css::isAbsolute(n.unit()) ? css::toCanonical(n.value(), n.unit()) : n.value();
  }
}

const css::CSSValueVector* listItems(const css::CSSValue* v) {
  return v && v->is<css::CSSValueList>() ? &v->to<css::CSSValueList>().items() : nullptr;
}

// CSS Transforms 1 §9: the matrix of one 2D transform function (matrix3d is kept as given; other 3D functions and
// perspective() come with the transforms package).
gfx::Transform transformFunction(const css::CSSFunctionValue& f, double w, double h, double em) {
  const css::CSSValueVector& a = f.items();
  auto arg = [&](size_t i, double ref = 0) { return i < a.size() ? numeric(a[i].get(), ref, em) : 0.0; };
  using F = css::FunctionName;
  switch (f.name()) {
    case F::Matrix:
      return gfx::Transform::fromAffine({arg(0), arg(1), arg(2), arg(3), arg(4), arg(5)});
    case F::Matrix3d: {
      std::array<double, 16> m{};
      for (size_t i = 0; i < 16; ++i) m[i] = arg(i);
      return gfx::Transform::fromColumnMajor(m);
    }
    case F::Translate: return gfx::Transform::translation(arg(0, w), a.size() > 1 ? arg(1, h) : 0);
    case F::TranslateX: return gfx::Transform::translation(arg(0, w), 0);
    case F::TranslateY: return gfx::Transform::translation(0, arg(0, h));
    case F::Scale: return gfx::Transform::scaling(arg(0, 1), a.size() > 1 ? arg(1, 1) : arg(0, 1));
    case F::ScaleX: return gfx::Transform::scaling(arg(0, 1), 1);
    case F::ScaleY: return gfx::Transform::scaling(1, arg(0, 1));
    case F::Rotate: case F::RotateZ: return gfx::Transform::rotation(0, 0, 1, arg(0));
    case F::Skew: return gfx::Transform::skew(arg(0), arg(1));
    case F::SkewX: return gfx::Transform::skew(arg(0), 0);
    case F::SkewY: return gfx::Transform::skew(0, arg(0));
    default: return gfx::Transform();
  }
}

// One value of transform-origin (CSS Transforms 1 §5.1): keywords, lengths and percentages.
double originComponent(const css::CSSValue* v, double ref, double em, double fallback) {
  if (!v) return fallback;
  if (v->isKeyword(css::Keyword::Left) || v->isKeyword(css::Keyword::Top)) return 0;
  if (v->isKeyword(css::Keyword::Center)) return ref / 2;
  if (v->isKeyword(css::Keyword::Right) || v->isKeyword(css::Keyword::Bottom)) return ref;
  return numeric(v, ref, em);
}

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

// Walks from `box` up the fragment-container chain to `ancestor` (null: the viewport), applying each box's
// transform, its offset in the container fragment, sticky and anchor-scroll adjustments and the container's scroll.
void climb(const LayoutBox& start, gfx::DoubleQuad& quad, const LayoutBox* ancestor, uint32_t flags) {
  for (const LayoutBox* b = &start; b && b != ancestor;) {
    gfx::Transform t = transformForBox(*b);
    if (!t.isIdentity()) mapQuad(quad, t);
    const LayoutBox* container = b->fragmentContainer();
    if (b->isView() || !container) break;
    PhysicalOffset off = b->offsetInContainerFragment(0);
    if ((flags & kIncludeSticky) && b->isStickyPositioned()) {
      const PhysicalBoxFragment* f = b->firstFragment();
      if (const auto* data = f ? dynamic_cast<const StickyData*>(f->extensionData()) : nullptr) {
        const LayoutBox* sc = data->constraints.scrollContainer;
        gfx::Point scroll = sc && sc->scrollableArea() ? sc->scrollableArea()->scrollOffset() : gfx::Point();
        off += data->constraints.computeOffset(scroll);
      }
    }
    if ((flags & kIncludeAnchorScroll) && b->anchorScrollData()) off -= b->anchorScrollData()->accumulatedScrollOffset;
    moveQuad(quad, off.left.toDouble(), off.top.toDouble());
    // A fixed box whose container is the viewport does not move with the viewport's scroll (CSS Position 3 §2.1).
    if ((flags & kIncludeScroll) && container->scrollableArea() && !(container->isView() && b->isFixedPositioned())) {
      gfx::Point s = container->scrollableArea()->scrollOffset();
      moveQuad(quad, -s.x, -s.y);
    }
    if ((flags & kApplyClips) && container->isScrollContainer()) {
      if (const PhysicalBoxFragment* cf = container->firstFragment()) {
        gfx::DoubleRect clip = cf->paddingBoxRect().toDoubleRect();
        gfx::DoubleRect r = quad.boundingBox().intersection(clip);
        quad = gfx::DoubleQuad::fromRect(r);
      }
    }
    b = container;
  }
}

const LayoutBox* containingBoxForQuads(const LayoutObject& o) {
  return o.isBox() ? static_cast<const LayoutBox*>(&o) : o.parentBox();
}

}  // namespace

// CSS Transforms 1 §6: T(origin) * transform functions * T(-origin), the border box as reference box.
gfx::Transform transformForBox(const LayoutBox& box, size_t fragmentIndex) {
  const style::ComputedStyle& s = box.style();
  const css::CSSValue* transform = s.transform().get();
  if (!transform || transform->isKeyword(css::Keyword::None) || box.isInline()) return gfx::Transform();
  const PhysicalBoxFragment* f = box.fragment(fragmentIndex);
  const double w = f ? f->size().width.toDouble() : 0, h = f ? f->size().height.toDouble() : 0;
  const double em = s.computedFontSize();
  gfx::Transform m;
  if (transform->is<css::CSSFunctionValue>()) {
    m = transformFunction(transform->to<css::CSSFunctionValue>(), w, h, em);
  } else if (const css::CSSValueVector* items = listItems(transform)) {
    for (const auto& item : *items)
      if (item->is<css::CSSFunctionValue>())
        m.preConcat(transformFunction(item->to<css::CSSFunctionValue>(), w, h, em));
  }
  const css::CSSValueVector* o = listItems(s.genericValue(css::PropertyId::TransformOrigin));
  const double ox = originComponent(o && o->size() > 0 ? (*o)[0].get() : nullptr, w, em, w / 2);
  const double oy = originComponent(o && o->size() > 1 ? (*o)[1].get() : nullptr, h, em, h / 2);
  m.applyTransformOrigin(ox, oy, o && o->size() > 2 ? numeric((*o)[2].get(), 0, em) : 0);
  return m;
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
  if (const LayoutBox* box = containingBoxForQuads(object)) climb(*box, quad, ancestor, flags);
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
      climb(*ref.containingBox, q, nullptr, flags);
      quads.push_back(q);
    }
  };
  if (object.isText()) {
    addRefs(static_cast<const LayoutText&>(object).fragmentRefs());
  } else if (object.isInline()) {
    addRefs(static_cast<const LayoutInline&>(object).fragmentRefs());
  } else if (object.isForeign()) {
    const ForeignGeometryProvider* provider = foreignGeometryProviderFor(object);
    const LayoutBox* root = object.parentBox();
    if (!provider || !root) return quads;
    for (gfx::DoubleQuad q : provider->absoluteQuads(object)) {
      climb(*root, q, nullptr, flags);
      quads.push_back(q);
    }
  } else {
    const auto& box = static_cast<const LayoutBox&>(object);
    for (size_t i = 0; i < box.layoutResults().size(); ++i) {
      const PhysicalBoxFragment* f = box.fragment(i);
      if (!f) continue;
      gfx::DoubleQuad q = gfx::DoubleQuad::fromRect(boxRectFor(*f, flags).toDoubleRect());
      climb(box, q, nullptr, flags);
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
    climb(*ref.containingBox, q, nullptr, flags);
    quads.push_back(q);
  }
  return quads;
}

}  // namespace web::layout
