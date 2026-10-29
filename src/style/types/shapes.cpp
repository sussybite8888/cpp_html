// Basic shape geometry (CSS Shapes 1 §3, Shapes 2 §3.2, Masking 1 §7) and the equality of mask layers.
#include "style/types/shapes.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"

#include <algorithm>
#include <cmath>

namespace web::style {

namespace {

float resolveLen(const Length& l, float base) {
  if (l.isFixed()) return l.value();
  if (l.isPercent()) return base * l.value() / 100;
  if (l.isCalculated()) return l.calculation().evaluate(base);
  return 0;
}

bool imagesEqual(const RefPtr<StyleImage>& a, const RefPtr<StyleImage>& b) {
  if (a.get() == b.get()) return true;
  return a && b && a->equals(*b);
}

}  // namespace

gfx::Path BasicShape::toPath(const gfx::Rect& ref) const {
  gfx::Path path;
  const float w = ref.width, h = ref.height;
  auto px = [&](const Length& l) { return ref.x + resolveLen(l, w); };
  auto py = [&](const Length& l) { return ref.y + resolveLen(l, h); };
  auto point = [&](const LengthPoint& p) { return gfx::Point(px(p.x), py(p.y)); };
  switch (type) {
    case Type::Inset: {   // §3.1 inset(): distances from the reference box edges
      float top = ref.y + resolveLen(edges[0], h), right = ref.x + w - resolveLen(edges[1], w);
      float bottom = ref.y + h - resolveLen(edges[2], h), left = ref.x + resolveLen(edges[3], w);
      if (right < left) right = left = (left + right) / 2;   // §3.1: an inverted rectangle collapses
      if (bottom < top) bottom = top = (top + bottom) / 2;
      gfx::RoundedRect rr;
      rr.rect = gfx::Rect(left, top, right - left, bottom - top);
      auto r = [&](const LengthSize& s) { return gfx::Size(std::max(0.0f, resolveLen(s.width, w)), std::max(0.0f, resolveLen(s.height, h))); };
      rr.topLeft = r(radii[0]), rr.topRight = r(radii[1]), rr.bottomRight = r(radii[2]), rr.bottomLeft = r(radii[3]);
      return rr.toPath();
    }
    case Type::Circle:
    case Type::Ellipse: {
      const float cx = px(center.x), cy = py(center.y);
      const float dl = cx - ref.x, dr = ref.x + w - cx, dt = cy - ref.y, db = ref.y + h - cy;   // distances to the sides
      auto side = [&](const ShapeRadius& sr, float lo, float hi, float basis) {
        if (sr.kind == ShapeRadius::Kind::Length) return std::max(0.0f, resolveLen(sr.length, basis));
        float a = std::fabs(lo), b = std::fabs(hi);
        return sr.kind == ShapeRadius::Kind::ClosestSide ? std::min(a, b) : std::max(a, b);
      };
      float rx, ry;
      if (type == Type::Circle) {
        const ShapeRadius& sr = radius[0];
        // §3.1: a percentage radius refers to sqrt(w^2 + h^2) / sqrt(2).
        float r = sr.kind == ShapeRadius::Kind::Length
                      ? std::max(0.0f, resolveLen(sr.length, std::sqrt((w * w + h * h) / 2)))
                      : sr.kind == ShapeRadius::Kind::ClosestSide ? std::min({std::fabs(dl), std::fabs(dr), std::fabs(dt), std::fabs(db)})
                                                                   : std::max({std::fabs(dl), std::fabs(dr), std::fabs(dt), std::fabs(db)});
        rx = ry = r;
      } else {
        rx = side(radius[0], dl, dr, w);
        ry = side(radius[1], dt, db, h);
      }
      path.addEllipse(gfx::Rect(cx - rx, cy - ry, 2 * rx, 2 * ry));
      return path;
    }
    case Type::Polygon:
      for (size_t i = 0; i < points.size(); ++i) i == 0 ? path.moveTo(point(points[i])) : path.lineTo(point(points[i]));
      if (!points.empty()) path.close();
      return path;
    case Type::Path:
      path.parseSvgPathData(pathData.toUtf8());
      {
        gfx::AffineTransform t = gfx::AffineTransform::translation(ref.x, ref.y);
        path.transform(t);
      }
      return path;
    case Type::Shape: {
      if (points.empty()) return path;
      gfx::Point cur = point(points[0]), start = cur, lastControl = cur;
      path.moveTo(cur);
      bool lastWasCurve = false;
      for (const ShapeCommand& c : commands) {
        auto target = [&](const Length& lx, const Length& ly) {
          float x = resolveLen(lx, w), y = resolveLen(ly, h);
          return c.relative ? gfx::Point(cur.x + x, cur.y + y) : gfx::Point(ref.x + x, ref.y + y);
        };
        auto rel = [&](const Length& lx, const Length& ly, gfx::Point origin) {
          return c.relative ? gfx::Point(origin.x + resolveLen(lx, w), origin.y + resolveLen(ly, h))
                            : gfx::Point(ref.x + resolveLen(lx, w), ref.y + resolveLen(ly, h));
        };
        bool curve = false;
        switch (c.kind) {
          case ShapeCommand::Kind::Move: cur = start = target(c.x, c.y); path.moveTo(cur); break;
          case ShapeCommand::Kind::Line: cur = target(c.x, c.y); path.lineTo(cur); break;
          case ShapeCommand::Kind::HLine:
            cur.x = c.relative ? cur.x + resolveLen(c.x, w) : ref.x + resolveLen(c.x, w), path.lineTo(cur);
            break;
          case ShapeCommand::Kind::VLine:
            cur.y = c.relative ? cur.y + resolveLen(c.y, h) : ref.y + resolveLen(c.y, h), path.lineTo(cur);
            break;
          case ShapeCommand::Kind::Curve: {
            gfx::Point end = target(c.x, c.y), c1 = rel(c.c1x, c.c1y, cur);
            if (c.hasControl2) path.cubicTo(c1, rel(c.c2x, c.c2y, cur), end);
            else path.quadTo(c1, end);
            lastControl = c.hasControl2 ? rel(c.c2x, c.c2y, cur) : c1;
            cur = end, curve = true;
            break;
          }
          case ShapeCommand::Kind::Smooth: {
            gfx::Point end = target(c.x, c.y);
            gfx::Point c1 = lastWasCurve ? gfx::Point(2 * cur.x - lastControl.x, 2 * cur.y - lastControl.y) : cur;
            if (c.hasControl1) {
              gfx::Point c2 = rel(c.c1x, c.c1y, cur);
              path.cubicTo(c1, c2, end);
              lastControl = c2;
            } else {
              path.quadTo(c1, end);
              lastControl = c1;
            }
            cur = end, curve = true;
            break;
          }
          case ShapeCommand::Kind::Arc: {
            gfx::Point end = target(c.x, c.y);
            float rx = std::fabs(resolveLen(c.rx, w)), ry = std::fabs(resolveLen(c.ry, h));
            path.arcTo(gfx::Size(rx, ry), static_cast<float>(c.rotation), c.large, c.clockwise, end);
            cur = end;
            break;
          }
          case ShapeCommand::Kind::Close: path.close(); cur = start; break;
        }
        lastWasCurve = curve;
      }
      return path;
    }
    case Type::Ray: return path;
  }
  return path;
}

bool ShapeSource::operator==(const ShapeSource& o) const {
  if (kind != o.kind || box != o.box || url != o.url || fragment != o.fragment) return false;
  if (!imagesEqual(image, o.image) || !css::valuesEqual(imageValue.get(), o.imageValue.get())) return false;
  return shape == o.shape || (shape && o.shape && *shape == *o.shape);
}

bool MaskImageList::operator==(const MaskImageList& o) const {
  if (images.size() != o.images.size()) return false;
  for (size_t i = 0; i < images.size(); ++i)
    if (!imagesEqual(images[i].image, o.images[i].image) || !css::valuesEqual(images[i].value.get(), o.images[i].value.get())) return false;
  return true;
}

}  // namespace web::style

// ---- computed-value serialization (Chrome's getComputedStyle forms) ---------------------------------------------


namespace web::style {

namespace {

using css::CSSValueList;
using Ref = RefPtr<const css::CSSValue>;
using Vec = css::CSSValueVector;

Ref spaceList(Vec items) { return CSSValueList::create(CSSValueList::Separator::Space, std::move(items)); }
Ref kw(css::Keyword k) { return computedKeyword(k); }

// Box 4 §3 compression of top / right / bottom / left (and corner) lists: drop repeated trailing values.
template <class T, class Eq>
std::vector<T> compress4(std::array<T, 4> v, Eq eq) {
  std::vector<T> out(v.begin(), v.end());
  if (eq(out[3], out[1])) out.pop_back();
  if (out.size() == 3 && eq(out[2], out[0])) out.pop_back();
  if (out.size() == 2 && eq(out[1], out[0])) out.pop_back();
  return out;
}

Ref position(const LengthPoint& p, const ComputedValueContext& ctx) {
  return spaceList({computedLength(p.x, ctx), computedLength(p.y, ctx)});
}

Ref radiusValue(const ShapeRadius& r, const ComputedValueContext& ctx) {
  switch (r.kind) {
    case ShapeRadius::Kind::ClosestSide: return kw(css::Keyword::ClosestSide);
    case ShapeRadius::Kind::FarthestSide: return kw(css::Keyword::FarthestSide);
    case ShapeRadius::Kind::Length: return computedLength(r.length, ctx);
  }
  return kw(css::Keyword::ClosestSide);
}

Ref commandValue(const ShapeCommand& c, const ComputedValueContext& ctx) {
  using K = ShapeCommand::Kind;
  Vec items;
  auto toBy = [&] { items.push_back(kw(c.relative ? css::Keyword::By : css::Keyword::To)); };
  auto point = [&](const Length& x, const Length& y) { items.push_back(computedLength(x, ctx)), items.push_back(computedLength(y, ctx)); };
  switch (c.kind) {
    case K::Close: return kw(css::Keyword::Close);
    case K::Move: case K::Line:
      items.push_back(kw(c.kind == K::Move ? css::Keyword::Move : css::Keyword::Line));
      toBy(), point(c.x, c.y);
      break;
    case K::HLine: items.push_back(kw(css::Keyword::Hline)), toBy(), items.push_back(computedLength(c.x, ctx)); break;
    case K::VLine: items.push_back(kw(css::Keyword::Vline)), toBy(), items.push_back(computedLength(c.y, ctx)); break;
    case K::Curve: case K::Smooth:
      items.push_back(kw(c.kind == K::Curve ? css::Keyword::Curve : css::Keyword::Smooth));
      toBy(), point(c.x, c.y);
      if (c.hasControl1) {
        items.push_back(kw(css::Keyword::With));
        Ref c1 = spaceList({computedLength(c.c1x, ctx), computedLength(c.c1y, ctx)});
        if (c.hasControl2)
          items.push_back(CSSValueList::create(CSSValueList::Separator::Slash, {c1, spaceList({computedLength(c.c2x, ctx), computedLength(c.c2y, ctx)})}));
        else
          items.push_back(c1);
      }
      break;
    case K::Arc:
      items.push_back(kw(css::Keyword::Arc));
      toBy(), point(c.x, c.y);
      items.push_back(kw(css::Keyword::Of));
      items.push_back(computedLength(c.rx, ctx));
      if (!(c.ry == c.rx)) items.push_back(computedLength(c.ry, ctx));
      if (c.clockwise) items.push_back(kw(css::Keyword::Cw));
      if (c.large) items.push_back(kw(css::Keyword::Large));
      if (c.rotation != 0) items.push_back(kw(css::Keyword::Rotate)), items.push_back(computedAngle(c.rotation));
      break;
  }
  return spaceList(std::move(items));
}

}  // namespace

Ref BasicShape::toCSSValue(const ComputedValueContext& ctx) const {
  using FN = css::FunctionName;
  const auto sepSpace = CSSValueList::Separator::Space;
  const auto sepComma = CSSValueList::Separator::Comma;
  switch (type) {
    case Type::Inset: {
      Vec items;
      for (const Length& l : compress4<Length>({edges[0], edges[1], edges[2], edges[3]}, [](const Length& a, const Length& b) { return a == b; }))
        items.push_back(computedLength(l, ctx));
      bool rounded = false;
      for (const auto& r : radii) rounded |= !(r.width.isZero() && r.height.isZero());
      if (rounded) {
        auto lens = [&](bool horizontal) {
          Vec out;
          for (const Length& l : compress4<Length>({horizontal ? radii[0].width : radii[0].height, horizontal ? radii[1].width : radii[1].height,
                                                    horizontal ? radii[2].width : radii[2].height, horizontal ? radii[3].width : radii[3].height},
                                                   [](const Length& a, const Length& b) { return a == b; }))
            out.push_back(computedLength(l, ctx));
          return out;
        };
        Ref h = spaceList(lens(true)), v = spaceList(lens(false));
        items.push_back(kw(css::Keyword::Round));
        items.push_back(h->cssText() == v->cssText() ? h : CSSValueList::create(CSSValueList::Separator::Slash, {h, v}));
      }
      return css::CSSFunctionValue::create(FN::Inset, std::move(items), sepSpace);
    }
    case Type::Circle: case Type::Ellipse: {
      Vec items;
      const bool circle = type == Type::Circle;
      const bool closest = radius[0].kind == ShapeRadius::Kind::ClosestSide && (circle || radius[1].kind == ShapeRadius::Kind::ClosestSide);
      if (!closest) {
        items.push_back(radiusValue(radius[0], ctx));
        if (!circle) items.push_back(radiusValue(radius[1], ctx));
      }
      if (hasCenter) {
        items.push_back(kw(css::Keyword::At));
        items.push_back(computedLength(center.x, ctx));
        items.push_back(computedLength(center.y, ctx));
      }
      return css::CSSFunctionValue::create(circle ? FN::Circle : FN::Ellipse, std::move(items), sepSpace);
    }
    case Type::Polygon: {
      Vec items;
      if (evenOdd) items.push_back(kw(css::Keyword::Evenodd));
      for (const auto& p : points) items.push_back(position(p, ctx));
      return css::CSSFunctionValue::create(FN::Polygon, std::move(items), sepComma);
    }
    case Type::Path: {
      Vec items;
      if (evenOdd) items.push_back(kw(css::Keyword::Evenodd));
      items.push_back(css::CSSStringValue::create(pathData));
      return css::CSSFunctionValue::create(FN::Path, std::move(items), sepComma);
    }
    case Type::Shape: {
      Vec items;
      Vec head;
      if (evenOdd) head.push_back(kw(css::Keyword::Evenodd));
      head.push_back(kw(css::Keyword::From));
      if (!points.empty()) head.push_back(computedLength(points[0].x, ctx)), head.push_back(computedLength(points[0].y, ctx));
      items.push_back(spaceList(std::move(head)));
      for (const auto& c : commands) items.push_back(commandValue(c, ctx));
      return css::CSSFunctionValue::create(FN::Shape, std::move(items), sepComma);
    }
    case Type::Ray: {
      Vec items{computedAngle(angle)};
      switch (raySize) {
        case RaySize::ClosestSide: break;
        case RaySize::ClosestCorner: items.push_back(kw(css::Keyword::ClosestCorner)); break;
        case RaySize::FarthestSide: items.push_back(kw(css::Keyword::FarthestSide)); break;
        case RaySize::FarthestCorner: items.push_back(kw(css::Keyword::FarthestCorner)); break;
        case RaySize::Sides: items.push_back(kw(css::Keyword::Sides)); break;
      }
      if (rayContain) items.push_back(kw(css::Keyword::Contain));
      if (hasCenter) {
        items.push_back(kw(css::Keyword::At));
        items.push_back(computedLength(center.x, ctx));
        items.push_back(computedLength(center.y, ctx));
      }
      return css::CSSFunctionValue::create(FN::Ray, std::move(items), sepSpace);
    }
  }
  return kw(css::Keyword::None);
}

Ref ShapeSource::toCSSValue(const ComputedValueContext& ctx) const {
  auto boxKeyword = [](GeometryBox b) {
    switch (b) {
      case GeometryBox::BorderBox: return css::Keyword::BorderBox;
      case GeometryBox::PaddingBox: return css::Keyword::PaddingBox;
      case GeometryBox::ContentBox: return css::Keyword::ContentBox;
      case GeometryBox::MarginBox: return css::Keyword::MarginBox;
      case GeometryBox::FillBox: return css::Keyword::FillBox;
      case GeometryBox::StrokeBox: return css::Keyword::StrokeBox;
      case GeometryBox::ViewBox: return css::Keyword::ViewBox;
    }
    return css::Keyword::BorderBox;
  };
  switch (kind) {
    case Kind::None: return kw(css::Keyword::None);
    case Kind::Reference: return css::CSSURLValue::create(url, url::URL());
    case Kind::Image: return imageValue ? imageValue : image ? computedImage(image.get()) : kw(css::Keyword::None);
    case Kind::Box: return kw(boxKeyword(*box));
    case Kind::Shape: {
      Ref shapeValue = shape->toCSSValue(ctx);
      if (!box) return shapeValue;
      return spaceList({shapeValue, kw(boxKeyword(*box))});
    }
  }
  return kw(css::Keyword::None);
}

}  // namespace web::style

namespace web::style {

// Backgrounds 3 §2.9 (layers): the layer count is the number of mask-image entries and the other lists repeat.
std::vector<MaskLayer> maskLayersOf(const ComputedStyle& s) {
  std::vector<MaskLayer> layers;
  const auto& images = s.maskImage().images;
  const size_t count = std::max<size_t>(1, images.size());
  auto at = [](const auto& list, size_t i) -> const auto& { return list[i % list.size()]; };
  for (size_t i = 0; i < count; ++i) {
    MaskLayer l;
    if (!images.empty()) l.image = images[i].image;
    l.mode = at(s.maskMode(), i);
    l.repeat = at(s.maskRepeat(), i);
    l.positionX = at(s.maskPositionX(), i);
    l.positionY = at(s.maskPositionY(), i);
    l.size = at(s.maskSize(), i);
    l.clip = at(s.maskClip(), i);
    l.origin = at(s.maskOrigin(), i);
    l.composite = at(s.maskComposite(), i);
    layers.push_back(std::move(l));
  }
  return layers;
}

}  // namespace web::style
