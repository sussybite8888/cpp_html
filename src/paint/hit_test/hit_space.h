// The spaces a hit test maps its point into (docs/design/paint.md §7): the viewport point is carried through the inverse of a
// transform node's matrix, tested against the clip chain and the clip-paths of the effects above a fragment, and finally
// against the fragment's own (rounded) border shape. Everything is cached per transform, clip and effect id, because one hit
// test asks the same few questions of thousands of fragments.
#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>

#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "paint/display_list.h"
#include "paint/property_trees.h"

namespace web::paint {

// A viewport point on the z = 0 plane of a transform space, with the depth at which the sight line meets that plane.
struct PlanePoint {
  gfx::DoublePoint point;
  double depth = 0;   // larger is nearer the viewer (CSS Transforms 2, as paint's depth sort)
};

// CSS Transforms 2 §"3D rendering": the z = 0 point of the space whose matrix to the viewport is `toViewport` that projects
// onto `viewportPoint` (the sight line meets the plane there). Nothing when the matrix is singular, the plane is seen
// edge-on, or the point lies behind the eye (w <= 0).
std::optional<PlanePoint> unprojectToPlane(const gfx::Transform& toViewport, gfx::DoublePoint viewportPoint);

// CSS Backgrounds 3 §5.5: point containment in a rounded rectangle (half-open on the right and bottom edges).
bool roundedRectContains(const gfx::RoundedRect&, gfx::DoublePoint);

// Rounds to the 1/64 px grid of LayoutUnit, as Blink converts the point of a hit test.
double snapToLayoutUnit(double v);

class HitSpaces {
 public:
  HitSpaces(const PropertyTrees& trees, gfx::DoublePoint viewportPoint) : trees_(trees), point_(viewportPoint) {}

  const PropertyTrees& trees() const { return trees_; }
  gfx::DoublePoint viewportPoint() const { return point_; }

  // The point on `transform`'s plane; cached.
  const std::optional<PlanePoint>& plane(uint32_t transform);
  // The point in `state.transform`'s space when the clip chain and the clip-paths of `state` let it through.
  std::optional<PlanePoint> localPoint(PropertyTreeState state);
  // CSS Overflow 3 §3 / CSS 2.1 §11.1.2: the point passes every clip from `clip` up (exact for rounded rects and clip paths).
  bool clipPasses(uint32_t clip);
  // CSS Masking 1 §5: the point passes the clip-path of every effect from `effect` up. Opacity, filters and masks do not
  // change what is hit.
  bool effectPasses(uint32_t effect);

 private:
  const PropertyTrees& trees_;
  gfx::DoublePoint point_;
  std::unordered_map<uint32_t, std::optional<PlanePoint>> planes_;
  std::unordered_map<uint32_t, bool> clips_, effects_;
};

}  // namespace web::paint
