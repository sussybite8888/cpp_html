// Geometry primitives. Three numeric flavours are used in the engine:
//   float       paint-time device geometry (gfx::Point/Size/Rect)
//   int         pixel grid (gfx::IntPoint/IntSize/IntRect)
//   LayoutUnit  layout geometry, 1/64 px fixed point (gfx::LayoutPoint...)
// Physical coordinates: x grows right, y grows down. Logical (writing-mode
// relative) geometry lives in layout/geometry/logical.h.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <ostream>

#include "gfx/layout_unit.h"

namespace web::gfx {

template <typename T>
struct PointT {
  T x{}, y{};
  constexpr PointT() = default;
  constexpr PointT(T x_, T y_) : x(x_), y(y_) {}
  constexpr PointT operator+(const PointT& o) const { return {x + o.x, y + o.y}; }
  constexpr PointT operator-(const PointT& o) const { return {x - o.x, y - o.y}; }
  constexpr PointT operator-() const { return {-x, -y}; }
  PointT& operator+=(const PointT& o) {
    x += o.x;
    y += o.y;
    return *this;
  }
  PointT& operator-=(const PointT& o) {
    x -= o.x;
    y -= o.y;
    return *this;
  }
  constexpr bool operator==(const PointT&) const = default;
  template <typename U>
  constexpr PointT<U> to() const {
    return {static_cast<U>(x), static_cast<U>(y)};
  }
};

template <typename T>
struct SizeT {
  T width{}, height{};
  constexpr SizeT() = default;
  constexpr SizeT(T w, T h) : width(w), height(h) {}
  constexpr bool isEmpty() const { return width <= T(0) || height <= T(0); }
  constexpr bool isZero() const { return width == T(0) && height == T(0); }
  constexpr SizeT operator+(const SizeT& o) const { return {width + o.width, height + o.height}; }
  constexpr SizeT operator-(const SizeT& o) const { return {width - o.width, height - o.height}; }
  constexpr bool operator==(const SizeT&) const = default;
  SizeT expandedTo(const SizeT& o) const { return {std::max(width, o.width), std::max(height, o.height)}; }
  SizeT shrunkTo(const SizeT& o) const { return {std::min(width, o.width), std::min(height, o.height)}; }
  void clampNegativeToZero() {
    width = std::max(width, T(0));
    height = std::max(height, T(0));
  }
  template <typename U>
  constexpr SizeT<U> to() const {
    return {static_cast<U>(width), static_cast<U>(height)};
  }
};

template <typename T>
struct RectT {
  T x{}, y{}, width{}, height{};
  constexpr RectT() = default;
  constexpr RectT(T x_, T y_, T w, T h) : x(x_), y(y_), width(w), height(h) {}
  constexpr RectT(PointT<T> origin, SizeT<T> size) : x(origin.x), y(origin.y), width(size.width), height(size.height) {}
  static constexpr RectT fromEdges(T left, T top, T right, T bottom) { return {left, top, right - left, bottom - top}; }

  constexpr PointT<T> origin() const { return {x, y}; }
  constexpr SizeT<T> size() const { return {width, height}; }
  constexpr T left() const { return x; }
  constexpr T top() const { return y; }
  constexpr T right() const { return x + width; }
  constexpr T bottom() const { return y + height; }
  constexpr PointT<T> center() const { return {x + width / 2, y + height / 2}; }
  constexpr bool isEmpty() const { return width <= T(0) || height <= T(0); }
  constexpr bool operator==(const RectT&) const = default;

  void setOrigin(PointT<T> p) {
    x = p.x;
    y = p.y;
  }
  void setSize(SizeT<T> s) {
    width = s.width;
    height = s.height;
  }
  void move(T dx, T dy) {
    x += dx;
    y += dy;
  }
  void move(PointT<T> d) { move(d.x, d.y); }
  RectT moved(PointT<T> d) const { return {x + d.x, y + d.y, width, height}; }
  void inflate(T dx, T dy) {
    x -= dx;
    y -= dy;
    width += dx * 2;
    height += dy * 2;
  }
  RectT inflated(T dx, T dy) const {
    RectT r = *this;
    r.inflate(dx, dy);
    return r;
  }
  // Insets: positive values shrink the rect.
  void inset(T l, T t, T r, T b) {
    x += l;
    y += t;
    width -= l + r;
    height -= t + b;
  }

  bool contains(PointT<T> p) const { return p.x >= x && p.x < right() && p.y >= y && p.y < bottom(); }
  bool contains(const RectT& o) const { return o.x >= x && o.right() <= right() && o.y >= y && o.bottom() <= bottom(); }
  bool intersects(const RectT& o) const {
    return !isEmpty() && !o.isEmpty() && x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom();
  }
  RectT intersection(const RectT& o) const {
    T l = std::max(x, o.x), t = std::max(y, o.y), r = std::min(right(), o.right()), b = std::min(bottom(), o.bottom());
    if (r <= l || b <= t) return RectT();
    return fromEdges(l, t, r, b);
  }
  void intersect(const RectT& o) { *this = intersection(o); }
  RectT unionRect(const RectT& o) const {
    if (isEmpty()) return o;
    if (o.isEmpty()) return *this;
    return fromEdges(std::min(x, o.x), std::min(y, o.y), std::max(right(), o.right()), std::max(bottom(), o.bottom()));
  }
  // Union that treats empty rects as points (for bounding boxes of zero-size
  // fragments at a location).
  RectT uniteEvenIfEmpty(const RectT& o) const {
    return fromEdges(std::min(x, o.x), std::min(y, o.y), std::max(right(), o.right()), std::max(bottom(), o.bottom()));
  }
  void unite(const RectT& o) { *this = unionRect(o); }
  template <typename U>
  constexpr RectT<U> to() const {
    return {static_cast<U>(x), static_cast<U>(y), static_cast<U>(width), static_cast<U>(height)};
  }
};

using Point = PointT<float>;
using Size = SizeT<float>;
using Rect = RectT<float>;
using IntPoint = PointT<int>;
using IntSize = SizeT<int>;
using IntRect = RectT<int>;
using DoublePoint = PointT<double>;
using DoubleSize = SizeT<double>;
using DoubleRect = RectT<double>;
using LayoutPoint = PointT<LayoutUnit>;
using LayoutSize = SizeT<LayoutUnit>;
using LayoutRect = RectT<LayoutUnit>;

// Smallest integer rect containing r (for dirty regions and clip bounds). Coordinates are clamped to +-2^29 and a
// non-finite rect gives the empty rect, so untrusted geometry never overflows the int conversion.
inline IntRect enclosingIntRect(const Rect& r) {
  if (!std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.width) || !std::isfinite(r.height)) return IntRect();
  constexpr float kLimit = 536870912.0f;
  auto clampInt = [&](float v) { return static_cast<int>(std::clamp(v, -kLimit, kLimit)); };
  int l = clampInt(std::floor(r.x)), t = clampInt(std::floor(r.y));
  int rr = clampInt(std::ceil(r.right())), b = clampInt(std::ceil(r.bottom()));
  return IntRect::fromEdges(l, t, rr, b);
}
inline IntRect enclosingIntRect(const LayoutRect& r) {
  return enclosingIntRect(Rect(r.x.toFloat(), r.y.toFloat(), r.width.toFloat(), r.height.toFloat()));
}
// Blink-style pixel snapping: edges rounded to nearest, size derived so both
// edges land on the grid.
IntRect pixelSnappedIntRect(const LayoutRect& r);
inline Rect toFloatRect(const LayoutRect& r) {
  return {r.x.toFloat(), r.y.toFloat(), r.width.toFloat(), r.height.toFloat()};
}
inline LayoutRect toLayoutRect(const Rect& r) {
  return {LayoutUnit(r.x), LayoutUnit(r.y), LayoutUnit(r.width), LayoutUnit(r.height)};
}

// Per-side values (margins, paddings, borders) in physical terms.
template <typename T>
struct BoxEdgesT {
  T top{}, right{}, bottom{}, left{};
  constexpr BoxEdgesT() = default;
  constexpr BoxEdgesT(T t, T r, T b, T l) : top(t), right(r), bottom(b), left(l) {}
  constexpr explicit BoxEdgesT(T all) : top(all), right(all), bottom(all), left(all) {}
  constexpr T horizontal() const { return left + right; }
  constexpr T vertical() const { return top + bottom; }
  constexpr bool isZero() const { return top == T(0) && right == T(0) && bottom == T(0) && left == T(0); }
  constexpr bool operator==(const BoxEdgesT&) const = default;
  template <typename U>
  constexpr BoxEdgesT<U> to() const {
    return {static_cast<U>(top), static_cast<U>(right), static_cast<U>(bottom), static_cast<U>(left)};
  }
};
using BoxEdges = BoxEdgesT<float>;
using LayoutBoxEdges = BoxEdgesT<LayoutUnit>;
using IntBoxEdges = BoxEdgesT<int>;

// Four double-precision points in order (p1 top-left, p2 top-right, p3
// bottom-right, p4 bottom-left of the source rect before transformation): the
// result of mapping a rect through a transform, as DOMQuad (Geometry
// Interfaces §4) and the geometry mapper need. Added by w0-lower-modules
// (ARCHITECTURE.md §3.5).
struct DoubleQuad {
  DoublePoint p1, p2, p3, p4;
  DoubleQuad() = default;
  DoubleQuad(DoublePoint a, DoublePoint b, DoublePoint c, DoublePoint d) : p1(a), p2(b), p3(c), p4(d) {}
  static DoubleQuad fromRect(const DoubleRect& r) {
    return {{r.x, r.y}, {r.right(), r.y}, {r.right(), r.bottom()}, {r.x, r.bottom()}};
  }
  // Smallest axis-aligned rect containing the four points.
  DoubleRect boundingBox() const {
    double l = std::min({p1.x, p2.x, p3.x, p4.x}), r = std::max({p1.x, p2.x, p3.x, p4.x});
    double t = std::min({p1.y, p2.y, p3.y, p4.y}), b = std::max({p1.y, p2.y, p3.y, p4.y});
    return DoubleRect::fromEdges(l, t, r, b);
  }
  bool operator==(const DoubleQuad&) const = default;
};

class Path;

// Elliptical corner radii for border-radius (x and y radius per corner).
struct RoundedRect {
  Rect rect;
  Size topLeft, topRight, bottomRight, bottomLeft;
  // CSS Borders 4 `corner-shape` as the `superellipse(K)` parameter per corner
  // in the order top-left, top-right, bottom-right, bottom-left: 1 = round
  // (default), 0 = bevel, 2 = squircle, +infinity = square, -1 = scoop,
  // -infinity = notch.
  std::array<float, 4> cornerShape{1, 1, 1, 1};
  bool isRounded() const {
    return !topLeft.isZero() || !topRight.isZero() || !bottomRight.isZero() || !bottomLeft.isZero();
  }
  // CSS Backgrounds §5.5: scales radii down so adjacent ones never overlap.
  void constrainRadii();
  // Rect inset by the given edges with radii reduced accordingly (for padding
  // and content edge rounding, and for inset box-shadows).
  RoundedRect inset(const BoxEdges& edges) const;
  // Outline path of the shape after the CSS Backgrounds 3 §5.5 radius adjustment (a copy is constrained; `*this` is
  // unchanged). Corners with elliptical radii are exact cubics; `cornerShape` other than 1 follows CSS Borders 4
  // §corner-shape (superellipse curves, bevels, scoops, notches, square corners).
  Path toPath() const;
  bool operator==(const RoundedRect&) const = default;
};

template <typename T>
std::ostream& operator<<(std::ostream& os, const PointT<T>& p) {
  return os << "(" << p.x << "," << p.y << ")";
}
template <typename T>
std::ostream& operator<<(std::ostream& os, const SizeT<T>& s) {
  return os << s.width << "x" << s.height;
}
template <typename T>
std::ostream& operator<<(std::ostream& os, const RectT<T>& r) {
  return os << "[" << r.x << "," << r.y << " " << r.width << "x" << r.height << "]";
}

}  // namespace web::gfx
