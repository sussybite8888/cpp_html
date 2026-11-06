#include "paint/box/border_image.h"

#include <algorithm>
#include <cmath>

#include "canvas.h"
#include "paint/raster.h"

namespace web::paint::box {

namespace {

using style::ImageEdge;
using style::ImageRepeat;

constexpr size_t kMaxTilesPerAxis = 2048;
constexpr size_t kMaxDrawsPerRegion = 4096;
constexpr float kMaxMaskPixels = 16.0f * 1024 * 1024;   // a mask larger than this is not rasterized

float finiteOr(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

float resolveSlice(const style::Length& l, float dim) {
  if (!l.isFixed() && !l.isPercent() && !l.isCalculated()) return 0;
  return std::clamp(finiteOr(l.resolveFloat(dim), 0), 0.0f, dim);   // §6.2: values larger than the image are clamped
}

struct Axis {
  std::vector<std::pair<float, float>> tiles;   // start, length
  bool overflows = false;                       // some tile reaches outside [start, start + length)
};

// One axis of the tiling of a region (§6.6): the tile positions for `mode` with natural tile length `tile`.
Axis tileAxis(ImageRepeat mode, float start, float length, float tile) {
  Axis a;
  if (!(length > 0)) return a;
  if (mode == ImageRepeat::Stretch || !(tile > 0) || !std::isfinite(tile)) {
    a.tiles.push_back({start, length});
    return a;
  }
  switch (mode) {
    case ImageRepeat::Repeat: {
      // Tiles are centered: one tile sits in the middle and the rest extend both ways, cut at the region edges.
      float first = start + (length - tile) / 2;
      float before = std::ceil((first - start) / tile - 1e-4f);
      if (before + std::ceil(length / tile) + 2 > static_cast<float>(kMaxTilesPerAxis)) {
        a.tiles.push_back({start, length});
        return a;
      }
      first -= before * tile;
      for (float x = first; x < start + length - 1e-4f; x += tile) a.tiles.push_back({x, tile});
      a.overflows = first < start - 1e-4f || (a.tiles.back().first + tile) > start + length + 1e-4f;
      return a;
    }
    case ImageRepeat::Round: {
      float n = std::max(1.0f, std::round(length / tile));
      if (n > static_cast<float>(kMaxTilesPerAxis)) n = static_cast<float>(kMaxTilesPerAxis);
      float len = length / n;
      for (int i = 0; i < static_cast<int>(n); ++i) a.tiles.push_back({start + i * len, len});
      return a;
    }
    case ImageRepeat::Space: {
      float n = std::floor(length / tile);
      if (n < 1) return a;   // not even one tile fits: nothing is drawn
      if (n > static_cast<float>(kMaxTilesPerAxis)) n = static_cast<float>(kMaxTilesPerAxis);
      float gap = (length - n * tile) / (n + 1);   // Blink distributes the extra space around every tile
      for (int i = 0; i < static_cast<int>(n); ++i) a.tiles.push_back({start + gap + i * (tile + gap), tile});
      return a;
    }
    case ImageRepeat::Stretch: break;
  }
  a.tiles.push_back({start, length});
  return a;
}

void addRegion(NineSliceLayout& out, const gfx::Rect& dest, const gfx::Rect& src, ImageRepeat modeX, ImageRepeat modeY,
               gfx::Size tile) {
  if (dest.width <= 0 || dest.height <= 0 || src.width <= 0 || src.height <= 0) return;
  SliceRegion region;
  region.clip = dest;
  Axis xs = tileAxis(modeX, dest.x, dest.width, tile.width);
  Axis ys = tileAxis(modeY, dest.y, dest.height, tile.height);
  region.needsClip = xs.overflows || ys.overflows;
  for (const auto& ty : ys.tiles) {
    for (const auto& tx : xs.tiles) {
      if (region.draws.size() >= kMaxDrawsPerRegion) break;
      region.draws.push_back({gfx::Rect(tx.first, ty.first, tx.second, ty.second), src});
    }
  }
  if (!region.draws.empty()) out.regions.push_back(std::move(region));
}

float edgeLength(const ImageEdge& e, float borderWidth, float areaDim, float sliceDim) {
  switch (e.type) {
    case ImageEdge::Type::Number: return std::max(0.0f, finiteOr(e.number, 0)) * borderWidth;
    case ImageEdge::Type::Length: return std::max(0.0f, finiteOr(e.length.isSpecified() ? e.length.resolveFloat(areaDim) : 0.0f, 0));
    case ImageEdge::Type::Auto: break;
  }
  // `auto` (-webkit-mask-box-image-width default, border-image-width: auto): the intrinsic size of the slice, or the
  // border width when the slice has none.
  return sliceDim > 0 ? sliceDim : borderWidth;
}

}  // namespace

gfx::Rect borderImageArea(const gfx::Rect& box, const gfx::BoxEdges& border, const style::ImageEdges& outset) {
  auto grow = [](const ImageEdge& e, float bw) {
    if (e.type == ImageEdge::Type::Number) return std::max(0.0f, finiteOr(e.number, 0)) * bw;
    if (e.type == ImageEdge::Type::Length && e.length.isSpecified()) return std::max(0.0f, finiteOr(e.length.resolveFloat(0), 0));
    return 0.0f;
  };
  float t = grow(outset.top, border.top), r = grow(outset.right, border.right), b = grow(outset.bottom, border.bottom),
        l = grow(outset.left, border.left);
  return gfx::Rect::fromEdges(box.x - l, box.y - t, box.right() + r, box.bottom() + b);
}

NineSliceLayout layoutNineSlice(const NineSliceInput& in) {
  NineSliceLayout out;
  out.area = borderImageArea(in.borderBox, in.borderWidths, in.outset);
  float iw = in.imageSize.width, ih = in.imageSize.height;
  if (!(iw > 0) || !(ih > 0) || out.area.isEmpty()) return out;
  // §6.2 image slice: numbers are image px, percentages of the image size; values past the image are clamped.
  out.slices = gfx::BoxEdges(resolveSlice(in.slice.top, ih), resolveSlice(in.slice.right, iw), resolveSlice(in.slice.bottom, ih),
                             resolveSlice(in.slice.left, iw));
  const gfx::BoxEdges& s = out.slices;
  // §6.4 image width: numbers multiply the border width, lengths and percentages are of the area, auto is the slice.
  float aw = out.area.width, ah = out.area.height;
  gfx::BoxEdges w(edgeLength(in.width.top, in.borderWidths.top, ah, s.top), edgeLength(in.width.right, in.borderWidths.right, aw, s.right),
                  edgeLength(in.width.bottom, in.borderWidths.bottom, ah, s.bottom), edgeLength(in.width.left, in.borderWidths.left, aw, s.left));
  // §6.4: if the widths on an axis exceed the area, every width shrinks by the larger overflow ratio.
  float f = 1;
  if (w.left + w.right > aw && w.left + w.right > 0) f = std::min(f, aw / (w.left + w.right));
  if (w.top + w.bottom > ah && w.top + w.bottom > 0) f = std::min(f, ah / (w.top + w.bottom));
  w = gfx::BoxEdges(w.top * f, w.right * f, w.bottom * f, w.left * f);
  out.widths = w;

  const gfx::Rect& a = out.area;
  float midSrcW = std::max(0.0f, iw - s.left - s.right), midSrcH = std::max(0.0f, ih - s.top - s.bottom);
  float midDestW = std::max(0.0f, aw - w.left - w.right), midDestH = std::max(0.0f, ah - w.top - w.bottom);
  const ImageRepeat rx = in.repeat.x, ry = in.repeat.y;
  constexpr ImageRepeat kStretch = ImageRepeat::Stretch;

  // Corners: scaled to the widths, never tiled.
  addRegion(out, gfx::Rect(a.x, a.y, w.left, w.top), gfx::Rect(0, 0, s.left, s.top), kStretch, kStretch, {});
  addRegion(out, gfx::Rect(a.right() - w.right, a.y, w.right, w.top), gfx::Rect(iw - s.right, 0, s.right, s.top), kStretch, kStretch, {});
  addRegion(out, gfx::Rect(a.x, a.bottom() - w.bottom, w.left, w.bottom), gfx::Rect(0, ih - s.bottom, s.left, s.bottom), kStretch, kStretch, {});
  addRegion(out, gfx::Rect(a.right() - w.right, a.bottom() - w.bottom, w.right, w.bottom),
            gfx::Rect(iw - s.right, ih - s.bottom, s.right, s.bottom), kStretch, kStretch, {});
  // Edges: the slice is scaled so its thickness equals the border width, then repeated along the edge.
  float topScale = s.top > 0 ? w.top / s.top : 1, bottomScale = s.bottom > 0 ? w.bottom / s.bottom : 1;
  float leftScale = s.left > 0 ? w.left / s.left : 1, rightScale = s.right > 0 ? w.right / s.right : 1;
  addRegion(out, gfx::Rect(a.x + w.left, a.y, midDestW, w.top), gfx::Rect(s.left, 0, midSrcW, s.top), rx, kStretch,
            gfx::Size(midSrcW * topScale, w.top));
  addRegion(out, gfx::Rect(a.x + w.left, a.bottom() - w.bottom, midDestW, w.bottom), gfx::Rect(s.left, ih - s.bottom, midSrcW, s.bottom), rx,
            kStretch, gfx::Size(midSrcW * bottomScale, w.bottom));
  addRegion(out, gfx::Rect(a.x, a.y + w.top, w.left, midDestH), gfx::Rect(0, s.top, s.left, midSrcH), kStretch, ry,
            gfx::Size(w.left, midSrcH * leftScale));
  addRegion(out, gfx::Rect(a.right() - w.right, a.y + w.top, w.right, midDestH), gfx::Rect(iw - s.right, s.top, s.right, midSrcH), kStretch, ry,
            gfx::Size(w.right, midSrcH * rightScale));
  if (in.slice.fill) {
    // The middle tiles at the scale of the top/bottom edges horizontally and the left/right edges vertically.
    float hScale = s.top > 0 ? topScale : (s.bottom > 0 ? bottomScale : 1);
    float vScale = s.left > 0 ? leftScale : (s.right > 0 ? rightScale : 1);
    addRegion(out, gfx::Rect(a.x + w.left, a.y + w.top, midDestW, midDestH), gfx::Rect(s.left, s.top, midSrcW, midSrcH), rx, ry,
              gfx::Size(midSrcW * hScale, midSrcH * vScale));
  }
  return out;
}

bool hasBorderImage(const style::ComputedStyle& s) {
  const RefPtr<style::StyleImage>& src = s.borderImageSource();
  return src && src->isLoaded() && !src->errorOccurred();
}

namespace {

void emitSlices(DisplayListBuilder& b, const NineSliceLayout& layout, const RefPtr<const gfx::Image>& image, gfx::ImageSampling sampling,
                gfx::Point origin = {}) {
  for (const SliceRegion& region : layout.regions) {
    if (region.needsClip) {
      b.save();
      b.clipRect(region.clip.moved(origin));
    }
    for (const SliceDraw& d : region.draws) {
      DrawImageItem item;
      item.image = image;
      item.dest = d.dest.moved(origin);
      item.src = d.src;
      item.sampling = sampling;
      b.drawImage(std::move(item));
    }
    if (region.needsClip) b.restore();
  }
}

gfx::ImageSampling samplingFor(const style::ComputedStyle& s) {
  style::ImageRenderingMode m = style::imageRenderingMode(s);
  return (m == style::ImageRenderingMode::Pixelated || m == style::ImageRenderingMode::CrispEdges) ? gfx::ImageSampling::Nearest
                                                                                                    : gfx::ImageSampling::HighQuality;
}

// The size of `image` in image px, or `fallback` when it has no intrinsic dimensions.
gfx::Size imagePixels(const gfx::Image& image, gfx::Size fallback) {
  gfx::IntrinsicSize s = image.intrinsicSize();
  return gfx::Size(s.width.value_or(fallback.width), s.height.value_or(fallback.height));
}

}  // namespace

bool paintBorderImage(PaintContext& ctx, const style::ComputedStyle& s, const BoxGeometry& g) {
  if (!hasBorderImage(s)) return false;
  gfx::Rect area = borderImageArea(g.borderBox, g.border, s.borderImageOutset());
  if (area.isEmpty()) return true;
  RefPtr<const gfx::Image> image = s.borderImageSource()->imageForSize(area.size(), s);
  if (!image) return false;
  NineSliceInput in{g.borderBox, g.border, s.borderImageSlice(), s.borderImageWidth(), s.borderImageOutset(), s.borderImageRepeat(),
                    imagePixels(*image, area.size())};
  NineSliceLayout layout = layoutNineSlice(in);
  emitSlices(ctx.builder(), layout, image, samplingFor(s));
  return true;
}

std::optional<MaskBorder> renderMaskBorder(const style::ComputedStyle& s, const gfx::Rect& borderBox, const gfx::BoxEdges& border,
                                           float scale) {
  const RefPtr<style::StyleImage>& src = s.webkitMaskBoxImageSource();
  if (!src || !src->isLoaded() || src->errorOccurred() || !(scale > 0) || !std::isfinite(scale)) return std::nullopt;
  gfx::Rect area = borderImageArea(borderBox, border, s.webkitMaskBoxImageOutset());
  if (area.isEmpty()) return std::nullopt;
  float pw = std::ceil(area.width * scale), ph = std::ceil(area.height * scale);
  if (pw * ph > kMaxMaskPixels) return std::nullopt;
  RefPtr<const gfx::Image> image = src->imageForSize(area.size(), s);
  if (!image) return std::nullopt;
  NineSliceInput in{borderBox, border, s.webkitMaskBoxImageSlice(), s.webkitMaskBoxImageWidth(), s.webkitMaskBoxImageOutset(),
                    s.webkitMaskBoxImageRepeat(), imagePixels(*image, area.size())};
  NineSliceLayout layout = layoutNineSlice(in);
  DisplayListBuilder b;
  emitSlices(b, layout, image, samplingFor(s), gfx::Point(-area.x, -area.y));
  RefPtr<const DisplayList> list = b.finish();
  int w = static_cast<int>(pw), h = static_cast<int>(ph);
  ::Canvas canvas(w, h);
  gfx::ExtCanvas ext(canvas);
  ext.clear(gfx::Color::transparent());
  RasterOptions options;
  options.deviceScaleFactor = scale;
  options.baseBackground = gfx::Color::transparent();
  rasterize(*list, ext, options);
  MaskBorder mask;
  mask.bitmap = ext.readPixels(gfx::IntRect(0, 0, w, h));
  mask.rect = area;
  if (!mask.bitmap) return std::nullopt;
  return mask;
}

}  // namespace web::paint::box
