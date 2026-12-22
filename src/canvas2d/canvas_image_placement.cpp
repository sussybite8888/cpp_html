#include "canvas2d/canvas_image_placement.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace web::canvas2d {
namespace {

constexpr float kEpsilon = 1e-3f;
// The painted rectangle is drawn this far inside its pixels: mapped to user space and back, an edge must not land a
// rounding error beyond them (ExtCanvas would then paint one more pixel). Coverage still rounds to full.
constexpr float kInset = 1.0f / 1600;
// Edge pixels are repeated in a copy only for bitmaps up to this many pixels: a frame must not copy a large image, and
// there half a device pixel of the mapping does not show.
constexpr int64_t kMaxReplicatedBitmap = int64_t{1} << 20;
// How far below a texel boundary nearest sampling looks, in source pixels.
constexpr float kNearestTie = 1.0f / 256;

bool isInteger(float v) { return std::fabs(v - std::round(v)) < kEpsilon; }

// The pixels of `region` (which may reach outside `bitmap`), coordinates clamped to the bitmap. Copies are kept for the
// sprites a page draws every frame; a changed bitmap has a new generation or uid.
RefPtr<const gfx::Bitmap> replicatedCopy(const gfx::Bitmap& bitmap, const gfx::IntRect& region) {
  struct Entry {
    uint64_t uid, generation;
    gfx::IntRect region;
    RefPtr<const gfx::Bitmap> copy;
  };
  constexpr size_t kMaxEntries = 64, kMaxBytes = size_t{16} << 20;
  static std::vector<Entry> cache;  // main thread only; most recently used last
  static size_t cachedBytes = 0;
  for (auto it = cache.begin(); it != cache.end(); ++it) {
    if (it->uid != bitmap.uid() || it->generation != bitmap.generation() || !(it->region == region)) continue;
    std::rotate(it, it + 1, cache.end());
    return cache.back().copy;
  }
  RefPtr<gfx::Bitmap> copy = makeRef<gfx::Bitmap>(region.width, region.height);
  const int w = bitmap.width(), h = bitmap.height();
  const int left = std::clamp(-region.x, 0, region.width), right = std::clamp(w - region.x, left, region.width);
  for (int y = 0; y < region.height; ++y) {
    const uint8_t* from = bitmap.row(std::clamp(region.y + y, 0, h - 1));
    uint8_t* to = copy->row(y);
    for (int x = 0; x < left; ++x) std::memcpy(to + x * 4, from, 4);
    if (right > left) std::memcpy(to + left * 4, from + static_cast<size_t>(region.x + left) * 4, static_cast<size_t>(right - left) * 4);
    for (int x = right; x < region.width; ++x) std::memcpy(to + x * 4, from + static_cast<size_t>(w - 1) * 4, 4);
  }
  const size_t bytes = static_cast<size_t>(region.width) * region.height * 4;
  if (bytes <= kMaxBytes) {
    while (!cache.empty() && (cache.size() >= kMaxEntries || cachedBytes + bytes > kMaxBytes)) {
      cachedBytes -= static_cast<size_t>(cache.front().region.width) * cache.front().region.height * 4;
      cache.erase(cache.begin());
    }
    cache.push_back({bitmap.uid(), bitmap.generation(), region, copy});
    cachedBytes += bytes;
  }
  return copy;
}

}  // namespace

ImagePlacement placeImage(const gfx::AffineTransform& t, const RefPtr<const gfx::Bitmap>& bitmap, const gfx::Rect& dest,
                          const gfx::Rect& source, gfx::ImageSampling sampling) {
  const ImagePlacement plain{bitmap, dest, source, dest, false};
  const bool straight = t.b == 0 && t.c == 0, quarter = t.a == 0 && t.d == 0;
  if ((!straight && !quarter) || !t.isInvertible() || !(dest.width > 0) || !(dest.height > 0)) return plain;
  const gfx::Rect device = t.mapRect(dest);
  if (!std::isfinite(device.x) || !std::isfinite(device.y) || std::fabs(device.x) > 1e7f || std::fabs(device.y) > 1e7f ||
      !(device.width >= 1 - kEpsilon) || !(device.height >= 1 - kEpsilon) || !(device.width < 1e7f) || !(device.height < 1e7f))
    return plain;
  const float x0 = std::floor(device.x + 0.5f), y0 = std::floor(device.y + 0.5f);
  const float x1 = std::floor(device.x + device.width + 0.5f), y1 = std::floor(device.y + device.height + 0.5f);
  if (!(x1 > x0) || !(y1 > y0)) return plain;
  const bool aligned = std::fabs(device.x - x0) < kEpsilon && std::fabs(device.y - y0) < kEpsilon &&
                       std::fabs(device.x + device.width - x1) < kEpsilon && std::fabs(device.y + device.height - y1) < kEpsilon;
  // Device pixels per source pixel along the source axes (a quarter turn swaps them).
  const float zoomX = (quarter ? device.height : device.width) / source.width;
  const float zoomY = (quarter ? device.width : device.height) / source.height;
  const bool wholeSource = source.x == 0 && source.y == 0 && source.width == bitmap->width() && source.height == bitmap->height();
  const bool nearest = sampling == gfx::ImageSampling::Nearest;
  const bool sourceAligned = isInteger(source.x) && isInteger(source.y) && isInteger(source.width) && isInteger(source.height);
  // Whole-pixel placements that sample no tie and no neighbour are drawn as they are.
  const bool bleeds = !nearest && !wholeSource && !(aligned && sourceAligned && std::fabs(zoomX - 1) < kEpsilon && std::fabs(zoomY - 1) < kEpsilon);
  const bool ties = nearest && !(aligned && sourceAligned && isInteger(zoomX) && isInteger(zoomY) && zoomX >= 1 - kEpsilon && zoomY >= 1 - kEpsilon);
  if (aligned && !bleeds && !ties) return plain;

  const gfx::Rect snapped(x0 + kInset, y0 + kInset, x1 - x0 - 2 * kInset, y1 - y0 - 2 * kInset);
  const gfx::Rect cover = t.inverse()->mapRect(snapped);
  const float kx = source.width / dest.width, ky = source.height / dest.height;  // source pixels per user unit
  gfx::Rect from(source.x + (cover.x - dest.x) * kx, source.y + (cover.y - dest.y) * ky, cover.width * kx, cover.height * ky);
  if (nearest) {
    from.x -= kNearestTie;
    from.y -= kNearestTie;
  }
  if (!std::isfinite(from.x) || !std::isfinite(from.y) || !(std::fabs(from.x) < 1e7f) || !(std::fabs(from.y) < 1e7f) ||
      !(from.width < 1e7f) || !(from.height < 1e7f))
    return plain;
  // The texels the samples can read.
  gfx::IntRect region = gfx::enclosingIntRect(from);
  if (bleeds) region = region.inflated(1, 1);
  const gfx::IntRect bounds(0, 0, bitmap->width(), bitmap->height());
  ImagePlacement out{bitmap, cover, from, cover, false};
  if (bleeds) {  // draw the whole region and clip: ExtCanvas clamps its samples to the source rectangle it is given
    out.source = gfx::Rect(static_cast<float>(region.x), static_cast<float>(region.y), static_cast<float>(region.width), static_cast<float>(region.height));
    out.dest = gfx::Rect(cover.x + (out.source.x - from.x) / kx, cover.y + (out.source.y - from.y) / ky, out.source.width / kx, out.source.height / ky);
    out.clip = true;
  }
  if (region.intersection(bounds) == region) return out;
  const int64_t pixels = static_cast<int64_t>(bounds.width) * bounds.height;
  const int64_t area = static_cast<int64_t>(region.width) * region.height;
  if (pixels > kMaxReplicatedBitmap || area > 4 * kMaxReplicatedBitmap) {
    const gfx::Rect whole(0, 0, static_cast<float>(bounds.width), static_cast<float>(bounds.height));
    return {bitmap, cover, from.intersection(whole), cover, false};
  }
  out.bitmap = replicatedCopy(*bitmap, region);
  out.source.x -= region.x;
  out.source.y -= region.y;
  return out;
}

}  // namespace web::canvas2d
