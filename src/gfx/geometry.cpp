#include "gfx/geometry.h"

#include "gfx/path.h"

namespace web::gfx {

IntRect pixelSnappedIntRect(const LayoutRect& r) {
  int x = r.x.round();
  int y = r.y.round();
  return IntRect(x, y, snapSizeToPixel(r.width, r.x), snapSizeToPixel(r.height, r.y));
}

void RoundedRect::constrainRadii() {
  // CSS Backgrounds 3 §5.5: f = min(Li/Si) over all sides; scale all radii by f < 1.
  for (Size* s : {&topLeft, &topRight, &bottomRight, &bottomLeft}) {
    if (!(s->width > 0) || !(s->height > 0)) *s = Size();  // negative, zero or NaN radii draw a square corner
  }
  float factor = 1;
  auto consider = [&](float sum, float length) {
    if (sum > 0 && length > 0 && length / sum < factor) factor = length / sum;
  };
  consider(topLeft.width + topRight.width, rect.width);
  consider(bottomLeft.width + bottomRight.width, rect.width);
  consider(topLeft.height + bottomLeft.height, rect.height);
  consider(topRight.height + bottomRight.height, rect.height);
  if (factor < 1) {
    for (Size* s : {&topLeft, &topRight, &bottomRight, &bottomLeft}) {
      s->width *= factor;
      s->height *= factor;
    }
  }
}

RoundedRect RoundedRect::inset(const BoxEdges& edges) const {
  RoundedRect out = *this;
  out.rect.inset(edges.left, edges.top, edges.right, edges.bottom);
  auto shrink = [](Size s, float dx, float dy) {
    Size r{std::max(0.0f, s.width - dx), std::max(0.0f, s.height - dy)};
    if (r.width <= 0 || r.height <= 0) return Size();
    return r;
  };
  out.topLeft = shrink(topLeft, edges.left, edges.top);
  out.topRight = shrink(topRight, edges.right, edges.top);
  out.bottomRight = shrink(bottomRight, edges.right, edges.bottom);
  out.bottomLeft = shrink(bottomLeft, edges.left, edges.bottom);
  if (out.rect.width < 0) out.rect.width = 0;
  if (out.rect.height < 0) out.rect.height = 0;
  return out;
}

Path RoundedRect::toPath() const {
  // CSS Backgrounds 3 §5.5: scale radii down so adjacent corners never overlap.
  RoundedRect adjusted = *this;
  adjusted.constrainRadii();
  Path path;
  path.addRoundedRect(adjusted);
  return path;
}

}  // namespace web::gfx
