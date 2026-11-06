#include "paint/box/box_geometry.h"

#include <algorithm>
#include <cmath>

#include "layout/layout_object.h"

namespace web::paint::box {

namespace {

constexpr size_t kMaxSliceFragments = 4096;   // a pathological fragmentation never makes painting quadratic

float finiteOr(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

const layout::PhysicalBoxFragment* inlineBoxFragment(const layout::InlineFragmentRef& r) {
  if (!r.containingBox) return nullptr;
  const layout::PhysicalBoxFragment* host = r.containingBox->fragment(r.fragmentIndex);
  if (!host || r.lineIndex >= host->children().size()) return nullptr;
  const layout::PhysicalFragment* line = host->children()[r.lineIndex].fragment.get();
  if (!line || !line->isLineBox()) return nullptr;
  const auto& kids = static_cast<const layout::PhysicalLineBoxFragment*>(line)->children();
  if (r.childIndex >= kids.size()) return nullptr;
  const layout::PhysicalFragment* child = kids[r.childIndex].fragment.get();
  return child && child->isBox() ? static_cast<const layout::PhysicalBoxFragment*>(child) : nullptr;
}

}  // namespace

float resolveRadius(const style::Length& l, float base) {
  if (!l.isSpecified()) return 0;
  float v = l.resolveFloat(base);
  return std::isfinite(v) && v > 0 ? v : 0;
}

gfx::Rect snappedRect(layout::PhysicalOffset offset, layout::PhysicalSize size) {
  return gfx::pixelSnappedIntRect(gfx::LayoutRect(offset.left, offset.top, size.width, size.height)).to<float>();
}

gfx::RoundedRect borderRoundedRect(const style::ComputedStyle& s, const gfx::Rect& box, const SideFlags& sides) {
  gfx::RoundedRect r;
  r.rect = box;
  auto corner = [&](const style::LengthSize& l, bool a, bool b) {
    if (!a || !b) return gfx::Size();   // a corner touching a cut side is square (CSS Break 3 §5.3.1)
    return gfx::Size(resolveRadius(l.width, box.width), resolveRadius(l.height, box.height));
  };
  r.topLeft = corner(s.borderTopLeftRadius(), sides.top, sides.left);
  r.topRight = corner(s.borderTopRightRadius(), sides.top, sides.right);
  r.bottomRight = corner(s.borderBottomRightRadius(), sides.bottom, sides.right);
  r.bottomLeft = corner(s.borderBottomLeftRadius(), sides.bottom, sides.left);
  // Corner shapes only matter for corners that are rounded at all.
  r.cornerShape = {s.cornerTopLeftShape(), s.cornerTopRightShape(), s.cornerBottomRightShape(), s.cornerBottomLeftShape()};
  for (float& k : r.cornerShape)
    if (std::isnan(k)) k = 1;
  r.constrainRadii();   // CSS Backgrounds 3 §5.5
  return r;
}

gfx::RoundedRect outsetRoundedRect(const gfx::RoundedRect& r, const gfx::BoxEdges& d) {
  gfx::RoundedRect out = r;
  out.rect = gfx::Rect::fromEdges(r.rect.x - d.left, r.rect.y - d.top, r.rect.right() + d.right, r.rect.bottom() + d.bottom);
  if (out.rect.width < 0) { out.rect.x += out.rect.width / 2; out.rect.width = 0; }
  if (out.rect.height < 0) { out.rect.y += out.rect.height / 2; out.rect.height = 0; }
  auto grow = [&](gfx::Size s, float dx, float dy) {
    if (s.isZero()) return s;
    gfx::Size g(std::max(0.0f, s.width + dx), std::max(0.0f, s.height + dy));
    return g.isEmpty() ? gfx::Size() : g;
  };
  out.topLeft = grow(r.topLeft, d.left, d.top);
  out.topRight = grow(r.topRight, d.right, d.top);
  out.bottomRight = grow(r.bottomRight, d.right, d.bottom);
  out.bottomLeft = grow(r.bottomLeft, d.left, d.bottom);
  return out;
}

gfx::RoundedRect outsetRoundedRect(const gfx::RoundedRect& r, float d) { return outsetRoundedRect(r, gfx::BoxEdges(d)); }

SideFlags fragmentSides(const layout::PhysicalBoxFragment& f, const style::ComputedStyle& s) {
  SideFlags sides;
  if (s.boxDecorationBreak() == style::EBoxDecorationBreak::Clone) return sides;
  bool first = f.isFirstForNode(), last = f.isLastForNode();
  if (first && last) return sides;
  const layout::LayoutObject* o = f.layoutObject();
  gfx::WritingMode wm = s.writingMode();
  bool rtl = s.direction() == gfx::TextDirection::Rtl;
  bool horizontal = gfx::isHorizontal(wm);
  bool inlineSplit = f.isInlineBox() || (o && o->isInline());
  if (inlineSplit) {
    // The inline axis: left to right (right to left for RTL) in horizontal text, top to bottom in vertical text.
    if (horizontal) {
      (rtl ? sides.right : sides.left) = first;
      (rtl ? sides.left : sides.right) = last;
    } else {
      (rtl ? sides.bottom : sides.top) = first;
      (rtl ? sides.top : sides.bottom) = last;
    }
  } else if (horizontal) {
    sides.top = first;
    sides.bottom = last;
  } else {
    bool flipped = wm == gfx::WritingMode::VerticalRl || wm == gfx::WritingMode::SidewaysRl;
    (flipped ? sides.right : sides.left) = first;
    (flipped ? sides.left : sides.right) = last;
  }
  return sides;
}

SliceExtent sliceExtent(const layout::PhysicalBoxFragment& f, const style::ComputedStyle& s) {
  SliceExtent e;
  const layout::LayoutObject* o = f.layoutObject();
  if (!o || (f.isFirstForNode() && f.isLastForNode())) return e;
  bool horizontal = gfx::isHorizontal(s.writingMode());
  bool rtl = s.direction() == gfx::TextDirection::Rtl;
  auto along = [&](const layout::PhysicalBoxFragment& g, bool x) { return (x ? g.size().width : g.size().height).toFloat(); };
  if (f.isInlineBox() && o->isInline()) {
    e.alongX = horizontal;
    e.reversed = rtl;
    const auto& li = static_cast<const layout::LayoutInline&>(*o);
    bool seen = false;
    size_t n = 0;
    for (const layout::InlineFragmentRef& ref : li.fragmentRefs()) {
      if (++n > kMaxSliceFragments) break;
      const layout::PhysicalBoxFragment* g = inlineBoxFragment(ref);
      if (!g) continue;
      float len = along(*g, e.alongX);
      if (g == &f) seen = true;
      else if (!seen) e.before += len;
      e.total += len;
    }
    if (!seen) return SliceExtent{};
    return e;
  }
  if (!o->isBox()) return e;
  const auto& box = static_cast<const layout::LayoutBox&>(*o);
  e.alongX = !horizontal;
  e.reversed = s.writingMode() == gfx::WritingMode::VerticalRl || s.writingMode() == gfx::WritingMode::SidewaysRl;
  bool seen = false;
  size_t count = std::min(box.layoutResults().size(), kMaxSliceFragments);
  for (size_t i = 0; i < count; ++i) {
    const layout::PhysicalBoxFragment* g = box.fragment(i);
    if (!g) continue;
    float len = along(*g, e.alongX);
    if (g == &f) seen = true;
    else if (!seen) e.before += len;
    e.total += len;
  }
  if (!seen) return SliceExtent{};
  return e;
}

BoxGeometry computeBoxGeometry(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, const style::ComputedStyle& s) {
  BoxGeometry g;
  g.borderBox = snappedRect(offset, f.size());
  g.sides = fragmentSides(f, s);
  g.sliced = !g.sides.all();
  const layout::PhysicalBoxStrut& b = f.borders();
  g.border = gfx::BoxEdges(b.top.toFloat(), b.right.toFloat(), b.bottom.toFloat(), b.left.toFloat());
  const layout::PhysicalBoxStrut& p = f.padding();
  g.padding = gfx::BoxEdges(p.top.toFloat(), p.right.toFloat(), p.bottom.toFloat(), p.left.toFloat());
  if (s.boxDecorationBreak() == style::EBoxDecorationBreak::Clone && !(f.isFirstForNode() && f.isLastForNode())) {
    // CSS Break 3 §5.3.2: every fragment is drawn as if the box were not split, with its full borders.
    g.border = gfx::BoxEdges(s.borderTopWidth(), s.borderRightWidth(), s.borderBottomWidth(), s.borderLeftWidth());
  }
  for (float* w : {&g.border.top, &g.border.right, &g.border.bottom, &g.border.left}) *w = std::max(0.0f, finiteOr(*w, 0));
  // The two borders on an axis never exceed the box (a smaller box drops what does not fit, as Blink does).
  g.border.left = std::min(g.border.left, g.borderBox.width);
  g.border.right = std::min(g.border.right, g.borderBox.width - g.border.left);
  g.border.top = std::min(g.border.top, g.borderBox.height);
  g.border.bottom = std::min(g.border.bottom, g.borderBox.height - g.border.top);
  g.outer = borderRoundedRect(s, g.borderBox, g.sides);
  g.paddingBox = g.outer.inset(g.border);
  g.contentBox = g.paddingBox.inset(g.padding);
  // The unsliced box (CSS Backgrounds 3 §3.? + CSS Break 3 §5.3.1): the fragments laid end to end form one box.
  g.positioningBox = g.borderBox;
  if (g.sliced) {
    SliceExtent e = sliceExtent(f, s);
    if (e.total > 0) {
      float after = e.total - e.before - (e.alongX ? g.borderBox.width : g.borderBox.height);
      float lead = e.reversed ? after : e.before;
      if (e.alongX) {
        g.positioningBox.x -= lead;
        g.positioningBox.width = e.total;
      } else {
        g.positioningBox.y -= lead;
        g.positioningBox.height = e.total;
      }
    }
  }
  return g;
}

}  // namespace web::paint::box
