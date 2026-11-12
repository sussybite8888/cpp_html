#include "paint/hit_test/hit_space.h"

#include <algorithm>
#include <cmath>

namespace web::paint {

std::optional<PlanePoint> unprojectToPlane(const gfx::Transform& m, gfx::DoublePoint p) {
  // M maps (u, v, 0, 1) to (X, Y, Z, W) and the viewport point is (X / W, Y / W), so
  //   (m00 - x m30) u + (m01 - x m31) v = x m33 - m03
  //   (m10 - y m30) u + (m11 - y m31) v = y m33 - m13
  // is a 2x2 system for the plane coordinates. For an affine matrix it is the plain inverse.
  const double a = m.at(0, 0) - p.x * m.at(3, 0), b = m.at(0, 1) - p.x * m.at(3, 1), c = p.x * m.at(3, 3) - m.at(0, 3);
  const double d = m.at(1, 0) - p.y * m.at(3, 0), e = m.at(1, 1) - p.y * m.at(3, 1), f = p.y * m.at(3, 3) - m.at(1, 3);
  const double det = a * e - b * d;
  if (!std::isfinite(det) || std::fabs(det) < 1e-12) return std::nullopt;
  const double u = (c * e - b * f) / det, v = (a * f - c * d) / det;
  if (!std::isfinite(u) || !std::isfinite(v)) return std::nullopt;
  const double w = m.at(3, 0) * u + m.at(3, 1) * v + m.at(3, 3);
  if (!(w > 1e-9)) return std::nullopt;   // behind the eye
  return PlanePoint{{u, v}, (m.at(2, 0) * u + m.at(2, 1) * v + m.at(2, 3)) / w};
}

double snapToLayoutUnit(double v) {
  if (!std::isfinite(v)) return 0;
  return std::round(std::clamp(v, -1.0e9, 1.0e9) * 64.0) / 64.0;
}

namespace {

// One corner of a rounded rectangle with elliptical radii (rx, ry) about the centre (cx, cy); `inCorner` says whether the
// point is in the corner's square quadrant. Corner-shape other than round (CSS Borders 4) goes through the exact path.
bool outsideCorner(gfx::DoublePoint p, double cx, double cy, double rx, double ry, bool left, bool top) {
  if (!(rx > 0) || !(ry > 0)) return false;
  const bool inCorner = (left ? p.x < cx : p.x > cx) && (top ? p.y < cy : p.y > cy);
  if (!inCorner) return false;
  const double dx = (p.x - cx) / rx, dy = (p.y - cy) / ry;
  return dx * dx + dy * dy > 1;
}

}  // namespace

bool roundedRectContains(const gfx::RoundedRect& rr, gfx::DoublePoint p) {
  const gfx::Rect& r = rr.rect;
  if (!(p.x >= r.x && p.y >= r.y && p.x < r.right() && p.y < r.bottom())) return false;
  if (!rr.isRounded()) return true;
  for (float shape : rr.cornerShape)
    if (shape != 1) {
      gfx::RoundedRect copy = rr;
      return copy.toPath().contains(gfx::Point(static_cast<float>(p.x), static_cast<float>(p.y)));
    }
  gfx::RoundedRect c = rr;
  c.constrainRadii();
  return !(outsideCorner(p, c.rect.x + c.topLeft.width, c.rect.y + c.topLeft.height, c.topLeft.width, c.topLeft.height, true, true) ||
           outsideCorner(p, c.rect.right() - c.topRight.width, c.rect.y + c.topRight.height, c.topRight.width, c.topRight.height, false, true) ||
           outsideCorner(p, c.rect.right() - c.bottomRight.width, c.rect.bottom() - c.bottomRight.height, c.bottomRight.width,
                         c.bottomRight.height, false, false) ||
           outsideCorner(p, c.rect.x + c.bottomLeft.width, c.rect.bottom() - c.bottomLeft.height, c.bottomLeft.width, c.bottomLeft.height, true,
                         false));
}

const std::optional<PlanePoint>& HitSpaces::plane(uint32_t transform) {
  auto [it, isNew] = planes_.try_emplace(transform);
  if (isNew) it->second = unprojectToPlane(trees_.transformToAncestor(transform, 0), point_);
  return it->second;
}

bool HitSpaces::clipPasses(uint32_t clip) {
  if (clip == 0 || clip >= trees_.clipCount()) return true;
  auto found = clips_.find(clip);
  if (found != clips_.end()) return found->second;
  const ClipNode& node = trees_.clip(clip);
  bool ok = clipPasses(node.parent);
  if (ok) {
    const std::optional<PlanePoint>& local = plane(node.transform);
    ok = local && roundedRectContains(node.clipRect, local->point);
    if (ok && node.clipPath)
      ok = node.clipPath->contains(gfx::Point(static_cast<float>(local->point.x), static_cast<float>(local->point.y)));
  }
  clips_[clip] = ok;
  return ok;
}

bool HitSpaces::effectPasses(uint32_t effect) {
  if (effect == 0 || effect >= trees_.effectCount()) return true;
  auto found = effects_.find(effect);
  if (found != effects_.end()) return found->second;
  const EffectNode& node = trees_.effect(effect);
  bool ok = effectPasses(node.parent);
  if (ok && node.clipPath) {
    const std::optional<PlanePoint>& local = plane(node.transform);
    ok = local && node.clipPath->contains(gfx::Point(static_cast<float>(local->point.x), static_cast<float>(local->point.y)), node.clipRule);
  }
  effects_[effect] = ok;
  return ok;
}

std::optional<PlanePoint> HitSpaces::localPoint(PropertyTreeState state) {
  const std::optional<PlanePoint>& local = plane(state.transform);
  if (!local || !clipPasses(state.clip) || !effectPasses(state.effect)) return std::nullopt;
  return local;
}

}  // namespace web::paint
