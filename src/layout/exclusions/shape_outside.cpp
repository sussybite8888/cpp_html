// shape-outside (CSS Shapes 1). Every basic shape becomes a polygon through BasicShape::toPath, flattened finely enough
// that the 1/64 px geometry cannot tell. The excluded interval of a band is the range of what the polygon has in it,
// widened by shape-margin as a Minkowski sum with a circle (Blink's PolygonShape, which is the exact form of what its
// RectangleShape does for circles and ellipses). Images are read per row at the size of the reference box (Blink's
// RasterShape). Owned by layout-block-sizing.
#include "layout/exclusions/shape_outside.h"

#include <algorithm>
#include <cmath>

#include "gfx/bitmap.h"
#include "canvas.h"
#include "gfx/canvas_ext.h"
#include "gfx/image.h"
#include "gfx/path.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"
#include "style/types/shapes.h"

namespace web::layout {

namespace {

constexpr float kNoLeft = std::numeric_limits<float>::max();
constexpr float kNoRight = std::numeric_limits<float>::lowest();
// A shape-outside image costs per pixel row of the reference box: more than this is not going to be seen by a line.
constexpr float kMaxRasterSize = 4096;
constexpr size_t kMaxShapeEdges = 8192;

// Physical position inside the float's border box to line-left and block-start axes of the containing block.
struct LogicalMapper {
  WritingMode mode;
  float width, height;  // of the border box
  float line(float x, float y) const {
    if (gfx::isHorizontal(mode)) return x;
    return mode == WritingMode::SidewaysLr ? height - y : y;
  }
  float block(float x, float y) const {
    if (gfx::isHorizontal(mode)) return y;
    return mode == WritingMode::VerticalRl || mode == WritingMode::SidewaysRl ? width - x : x;
  }
};

struct Point2 {
  float line, block;
};

class PolygonShapeExclusion final : public ShapeExclusion {
 public:
  PolygonShapeExclusion(std::vector<std::pair<Point2, Point2>> edges, float margin)
      : edges_(std::move(edges)), margin_(margin) {}

  std::pair<LayoutUnit, LayoutUnit> lineEdges(LayoutUnit blockStart, LayoutUnit blockEnd) const override {
    const float y1 = blockStart.toFloat(), y2 = blockEnd.toFloat();
    float left = kNoLeft, right = kNoRight;
    const auto unite = [&](float a, float b) {
      left = std::min(left, a);
      right = std::max(right, b);
    };
    // The part of a straight edge inside the band; an edge that only touches the band is not in it (Blink's
    // ClippedEdgeXRange), and a horizontal one has its ends on the edges next to it.
    const auto clippedEdge = [&](Point2 a, Point2 b) {
      if (a.block > b.block) std::swap(a, b);
      if (y2 <= a.block || y1 >= b.block || b.block == a.block) return;
      const auto at = [&](float y) { return a.line + (b.line - a.line) * (y - a.block) / (b.block - a.block); };
      const float from = at(std::max(y1, a.block)), to = at(std::min(y2, b.block));
      unite(std::min(from, to), std::max(from, to));
    };
    // CSS Shapes 1 §6.1: a circle around every point of the shape; its corners do what is not along an edge.
    const auto clippedCircle = [&](Point2 c) {
      if (y1 >= c.block + margin_ || y2 < c.block - margin_) return;
      if (c.block >= y1 && c.block < y2) return unite(c.line - margin_, c.line + margin_);
      const float dy = y2 < c.block ? y2 - c.block : y1 - c.block;
      const float dx = std::sqrt(std::max(0.f, margin_ * margin_ - dy * dy));
      unite(c.line - dx, c.line + dx);
    };
    for (const auto& [a, b] : edges_) {
      if (margin_ <= 0) {
        clippedEdge(a, b);
        continue;
      }
      clippedCircle(a);
      clippedCircle(b);
      const float dx = b.line - a.line, dy = b.block - a.block;
      const float length = std::hypot(dx, dy);
      if (length <= 0) continue;
      const float nx = -dy / length * margin_, ny = dx / length * margin_;
      clippedEdge({a.line + nx, a.block + ny}, {b.line + nx, b.block + ny});
      clippedEdge({a.line - nx, a.block - ny}, {b.line - nx, b.block - ny});
    }
    if (right < left) return {LayoutUnit(1), LayoutUnit()};
    return {LayoutUnit(left), LayoutUnit(right)};
  }

 private:
  std::vector<std::pair<Point2, Point2>> edges_;
  float margin_;
};

// Circles and ellipses have an exact answer (Blink's RectangleShape): the bounds grow by shape-margin, the radii with
// them, and a band above or below the widest row has the row at its near edge.
class EllipseShapeExclusion final : public ShapeExclusion {
 public:
  EllipseShapeExclusion(float left, float top, float width, float height, float margin)
      : left_(left - margin), top_(top - margin), right_(left + width + margin), bottom_(top + height + margin),
        radiusLine_(width / 2 + margin), radiusBlock_(height / 2 + margin) {}

  std::pair<LayoutUnit, LayoutUnit> lineEdges(LayoutUnit blockStart, LayoutUnit blockEnd) const override {
    const float y1 = blockStart.toFloat(), y2 = blockEnd.toFloat();
    if (right_ <= left_ || bottom_ <= top_ || y2 < top_ || y1 >= bottom_) return {LayoutUnit(1), LayoutUnit()};
    float x1 = left_, x2 = right_;
    const auto intercept = [&](float dy) {
      const float t = dy / radiusBlock_;
      return radiusLine_ * std::sqrt(std::max(0.f, 1 - t * t));
    };
    if (radiusBlock_ > 0) {
      if (y2 < top_ + radiusBlock_) {
        const float xi = intercept(y2 - top_ - radiusBlock_);
        x1 = left_ + radiusLine_ - xi;
        x2 = right_ - radiusLine_ + xi;
      } else if (y1 > bottom_ - radiusBlock_) {
        const float xi = intercept(y1 - (bottom_ - radiusBlock_));
        x1 = left_ + radiusLine_ - xi;
        x2 = right_ - radiusLine_ + xi;
      }
    }
    return {LayoutUnit(x1), LayoutUnit(x2)};
  }

 private:
  float left_, top_, right_, bottom_, radiusLine_, radiusBlock_;
};

// One pixel row per block offset: what the image has above the threshold in it.
class RasterShapeExclusion final : public ShapeExclusion {
 public:
  RasterShapeExclusion(std::vector<std::pair<float, float>> rows, float lineOrigin, float blockOrigin, float margin)
      : rows_(std::move(rows)), lineOrigin_(lineOrigin), blockOrigin_(blockOrigin), margin_(margin) {}

  std::pair<LayoutUnit, LayoutUnit> lineEdges(LayoutUnit blockStart, LayoutUnit blockEnd) const override {
    const float y1 = blockStart.toFloat() - blockOrigin_, y2 = blockEnd.toFloat() - blockOrigin_;
    const int count = static_cast<int>(rows_.size());
    const int first = std::max(0, static_cast<int>(std::floor(y1 - margin_)));
    const int last = std::min(count - 1, static_cast<int>(std::ceil(y2 + margin_)));
    float left = kNoLeft, right = kNoRight;
    for (int row = first; row <= last; ++row) {
      const auto [from, to] = rows_[static_cast<size_t>(row)];
      if (to < from) continue;
      const float dy = row + 1 <= y1 ? y1 - (row + 1) : row >= y2 ? row - y2 : 0;
      if (dy > margin_ || (margin_ == 0 && (row + 1 <= y1 || row >= std::max(y2, y1 + 1)))) continue;
      const float grow = margin_ > 0 ? std::sqrt(std::max(0.f, margin_ * margin_ - dy * dy)) : 0;
      left = std::min(left, from - grow);
      right = std::max(right, to + grow);
    }
    if (right < left) return {LayoutUnit(1), LayoutUnit()};
    return {LayoutUnit(left + lineOrigin_), LayoutUnit(right + lineOrigin_)};
  }

 private:
  std::vector<std::pair<float, float>> rows_;
  float lineOrigin_, blockOrigin_, margin_;
};

// A box value as a shape: its rectangle and the rounded corners of the border edge, grown or shrunk to that edge
// (CSS Backgrounds 3 §5.3, as CSS Shapes 1 §4 asks).
gfx::Path roundedBoxPath(const style::ComputedStyle& s, gfx::Rect rect, PhysicalSize borderBox, float offsetTop,
                         float offsetRight, float offsetBottom, float offsetLeft) {
  const float w = borderBox.width.toFloat(), h = borderBox.height.toFloat();
  const auto radius = [&](const style::LengthSize& r, float growX, float growY) {
    float rx = r.width.isSpecified() ? r.width.resolveFloat(w) : 0;
    float ry = r.height.isSpecified() ? r.height.resolveFloat(h) : 0;
    if (rx > 0 && ry > 0) {
      rx = std::max(0.f, rx + growX);
      ry = std::max(0.f, ry + growY);
    } else {
      rx = ry = 0;
    }
    return gfx::Size{rx, ry};
  };
  gfx::RoundedRect rr;
  rr.rect = rect;
  rr.topLeft = radius(s.borderTopLeftRadius(), offsetLeft, offsetTop);
  rr.topRight = radius(s.borderTopRightRadius(), offsetRight, offsetTop);
  rr.bottomRight = radius(s.borderBottomRightRadius(), offsetRight, offsetBottom);
  rr.bottomLeft = radius(s.borderBottomLeftRadius(), offsetLeft, offsetBottom);
  rr.constrainRadii();
  gfx::Path path;
  if (rr.isRounded()) path.addRoundedRect(rr);
  else path.addRect(rect);
  return path;
}

std::vector<std::pair<gfx::Point, gfx::Point>> flatten(const gfx::Path& path) {
  std::vector<std::pair<gfx::Point, gfx::Point>> edges;
  gfx::Point start{}, current{};
  bool open = false;
  const auto lineTo = [&](gfx::Point p) {
    edges.emplace_back(current, p);
    current = p;
    open = true;
  };
  constexpr int kCurveSegments = 24;
  for (const gfx::Path::Element& e : path.elements()) {
    switch (e.verb) {
      case gfx::Path::Verb::Move:
        if (open) lineTo(start);
        start = current = e.points[0];
        open = false;
        break;
      case gfx::Path::Verb::Line:
        lineTo(e.points[0]);
        break;
      case gfx::Path::Verb::Quad: {
        const gfx::Point p0 = current;
        for (int i = 1; i <= kCurveSegments; ++i) {
          const float t = static_cast<float>(i) / kCurveSegments, u = 1 - t;
          lineTo({u * u * p0.x + 2 * u * t * e.points[0].x + t * t * e.points[1].x,
                  u * u * p0.y + 2 * u * t * e.points[0].y + t * t * e.points[1].y});
        }
        break;
      }
      case gfx::Path::Verb::Cubic: {
        const gfx::Point p0 = current;
        for (int i = 1; i <= kCurveSegments; ++i) {
          const float t = static_cast<float>(i) / kCurveSegments, u = 1 - t;
          const float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
          lineTo({a * p0.x + b * e.points[0].x + c * e.points[1].x + d * e.points[2].x,
                  a * p0.y + b * e.points[0].y + c * e.points[1].y + d * e.points[2].y});
        }
        break;
      }
      case gfx::Path::Verb::Close:
        if (open) lineTo(start);
        open = false;
        break;
    }
  }
  if (open) lineTo(start);
  return edges;
}

// CSS Shapes 1 §5.1 shape-image-threshold over the image at the size of the reference box.
RefPtr<ShapeExclusion> rasterExclusion(const style::ComputedStyle& s, const style::ShapeSource& source, gfx::Rect reference,
                                       const LogicalMapper& map, BfcOffset origin, float margin) {
  if (!source.image || !source.image->isLoaded() || source.image->errorOccurred()) return nullptr;
  if (!(reference.width > 0 && reference.height > 0) || reference.width > kMaxRasterSize || reference.height > kMaxRasterSize)
    return nullptr;
  const RefPtr<const gfx::Image> image = source.image->imageForSize({reference.width, reference.height}, s);
  RefPtr<const gfx::Bitmap> bitmap = image ? RefPtr<const gfx::Bitmap>(image->frameAt(0)) : nullptr;
  if (image && !bitmap) {
    // A generated image (a gradient) has no frames: its pixels at this size.
    ::Canvas canvas = ::Canvas::createVirtual(static_cast<int>(reference.width), static_cast<int>(reference.height));
    gfx::ExtCanvas target(canvas);
    image->draw(target, {0, 0, reference.width, reference.height}, {0, 0, reference.width, reference.height}, false, 0);
    bitmap = target.readPixels({0, 0, static_cast<int>(reference.width), static_cast<int>(reference.height)});
  }
  if (!bitmap || bitmap->width() <= 0 || bitmap->height() <= 0) return nullptr;
  const int threshold = static_cast<int>(std::clamp(s.shapeImageThreshold(), 0.f, 1.f) * 255);
  const bool horizontal = gfx::isHorizontal(map.mode);
  const int width = static_cast<int>(reference.width), height = static_cast<int>(reference.height);
  const int blockCount = horizontal ? height : width, lineCount = horizontal ? width : height;
  const auto alphaAt = [&](int x, int y) {
    const int bx = std::min(bitmap->width() - 1, x * bitmap->width() / width);
    const int by = std::min(bitmap->height() - 1, y * bitmap->height() / height);
    return static_cast<int>(bitmap->row(by)[bx * 4 + 3]);
  };
  const bool flipBlock = map.mode == WritingMode::VerticalRl || map.mode == WritingMode::SidewaysRl;
  const bool flipLine = map.mode == WritingMode::SidewaysLr;
  std::vector<std::pair<float, float>> rows(static_cast<size_t>(blockCount), {kNoLeft, kNoRight});
  for (int b = 0; b < blockCount; ++b) {
    auto& row = rows[static_cast<size_t>(b)];
    for (int l = 0; l < lineCount; ++l) {
      const int along = flipLine ? lineCount - 1 - l : l, across = flipBlock ? blockCount - 1 - b : b;
      const int a = horizontal ? alphaAt(along, across) : alphaAt(across, along);
      if (a <= threshold) continue;
      row.first = std::min(row.first, static_cast<float>(l));
      row.second = std::max(row.second, static_cast<float>(l + 1));
    }
  }
  const float x0 = reference.x, x1 = reference.x + reference.width, y0 = reference.y, y1 = reference.y + reference.height;
  const float lineOrigin = origin.lineOffset.toFloat() + std::min(map.line(x0, y0), map.line(x1, y1));
  const float blockOrigin = origin.blockOffset.toFloat() + std::min(map.block(x0, y0), map.block(x1, y1));
  return adoptRef(new RasterShapeExclusion(std::move(rows), lineOrigin, blockOrigin, margin));
}

}  // namespace

RefPtr<ShapeExclusion> createShapeExclusion(const LayoutBox& box, PhysicalSize borderBox, BfcOffset origin,
                                            WritingDirectionMode container, LayoutUnit percentageBase) {
  const style::ComputedStyle& s = box.style();
  const style::ShapeSource& source = s.shapeOutside();
  using Kind = style::ShapeSource::Kind;
  if (source.kind == Kind::None || source.kind == Kind::Reference) return nullptr;
  const PhysicalBoxStrut margins = computePhysicalMargins(s, percentageBase);
  const PhysicalBoxStrut borders = box.borderWidths();
  const PhysicalBoxStrut padding = computePhysicalPadding(s, percentageBase);
  // CSS Shapes 1 §4: the reference box, margin-box when none is named.
  using GB = style::GeometryBox;
  GB which = source.box.value_or(GB::MarginBox);
  if (source.kind == Kind::Image) which = GB::ContentBox;
  float top = 0, right = 0, bottom = 0, left = 0;  // how far out of the border box the reference box is; negative inside
  switch (which) {
    case GB::MarginBox:
      top = margins.top.toFloat(); right = margins.right.toFloat();
      bottom = margins.bottom.toFloat(); left = margins.left.toFloat();
      break;
    case GB::PaddingBox:
      top = -borders.top.toFloat(); right = -borders.right.toFloat();
      bottom = -borders.bottom.toFloat(); left = -borders.left.toFloat();
      break;
    case GB::ContentBox:
      top = -(borders.top + padding.top).toFloat(); right = -(borders.right + padding.right).toFloat();
      bottom = -(borders.bottom + padding.bottom).toFloat(); left = -(borders.left + padding.left).toFloat();
      break;
    default: break;
  }
  const gfx::Rect reference{-left, -top, std::max(0.f, borderBox.width.toFloat() + left + right),
                            std::max(0.f, borderBox.height.toFloat() + top + bottom)};
  const float margin = s.shapeMargin().isSpecified() ? std::max(0.f, s.shapeMargin().resolveFloat(percentageBase.toFloat())) : 0;
  const LogicalMapper map{container.mode, borderBox.width.toFloat(), borderBox.height.toFloat()};
  if (source.kind == Kind::Image) return rasterExclusion(s, source, reference, map, origin, margin);

  gfx::Path path;
  if (source.kind == Kind::Shape && source.shape) {
    if (source.shape->type == style::BasicShape::Type::Ray) return nullptr;
    path.addPath(source.shape->toPath({0, 0, reference.width, reference.height}),
                 gfx::AffineTransform::translation(reference.x, reference.y));
  } else {
    path = roundedBoxPath(s, reference, borderBox, top, right, bottom, left);
  }
  const float lineOrigin = origin.lineOffset.toFloat(), blockOrigin = origin.blockOffset.toFloat();
  if (source.kind == Kind::Shape && source.shape &&
      (source.shape->type == style::BasicShape::Type::Circle || source.shape->type == style::BasicShape::Type::Ellipse)) {
    const gfx::Rect bounds = path.bounds();
    const float a = map.line(bounds.x, bounds.y), b = map.line(bounds.x + bounds.width, bounds.y + bounds.height);
    const float c = map.block(bounds.x, bounds.y), d = map.block(bounds.x + bounds.width, bounds.y + bounds.height);
    return adoptRef(new EllipseShapeExclusion(lineOrigin + std::min(a, b), blockOrigin + std::min(c, d), std::abs(b - a),
                                              std::abs(d - c), margin));
  }
  std::vector<std::pair<Point2, Point2>> edges;
  const auto toLogical = [&](gfx::Point p) {
    return Point2{lineOrigin + map.line(p.x, p.y), blockOrigin + map.block(p.x, p.y)};
  };
  std::vector<std::pair<gfx::Point, gfx::Point>> flat = flatten(path);
  // Every line next to the float goes through all edges, maybe many times over. More than this many is no real shape:
  // its bounding box will do.
  if (flat.size() > kMaxShapeEdges) {
    flat.clear();
    gfx::Path bounds;
    bounds.addRect(path.bounds());
    flat = flatten(bounds);
  }
  for (const auto& [a, b] : flat) edges.emplace_back(toLogical(a), toLogical(b));
  return adoptRef(new PolygonShapeExclusion(std::move(edges), margin));
}

}  // namespace web::layout
