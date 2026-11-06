// border-image and mask-border / -webkit-mask-box-image painting (CSS Backgrounds 3 §6, CSS Masking 1 §7): the nine
// slice geometry with stretch, repeat, round and space, as pure functions, and the painters built on it.
#pragma once

#include <optional>
#include <vector>

#include "gfx/geometry.h"
#include "gfx/image.h"
#include "paint/box/box_geometry.h"
#include "paint/paint_context.h"
#include "style/types/backgrounds.h"

namespace web::paint::box {

// One image draw: `src` in image px, `dest` in CSS px.
struct SliceDraw {
  gfx::Rect dest, src;
};
// One of the nine regions. Draws may stick out of `clip` (repeat centers tiles, so the outer ones are cut).
struct SliceRegion {
  gfx::Rect clip;
  bool needsClip = false;
  std::vector<SliceDraw> draws;
};
struct NineSliceLayout {
  gfx::Rect area;          // the border image area: the border box grown by border-image-outset
  gfx::BoxEdges widths;    // border-image-width resolved and scaled down to fit (CSS px)
  gfx::BoxEdges slices;    // border-image-slice resolved (image px)
  std::vector<SliceRegion> regions;
};

struct NineSliceInput {
  gfx::Rect borderBox;          // snapped border box
  gfx::BoxEdges borderWidths;   // used border widths
  style::ImageSlice slice;
  style::ImageEdges width, outset;
  style::ImageRepeatXY repeat;
  gfx::Size imageSize;          // the image's size in image px (the area size for images without intrinsic size)
};

// Backgrounds 3 §6.1-§6.6. Draws per region are capped, so a hostile tile size never produces unbounded output.
NineSliceLayout layoutNineSlice(const NineSliceInput&);

// The outset border image area (§6.5) without laying anything out: used to size ink overflow and masks.
gfx::Rect borderImageArea(const gfx::Rect& borderBox, const gfx::BoxEdges& borderWidths, const style::ImageEdges& outset);

// True when `style` has a usable border-image-source (an image that finished loading without error).
bool hasBorderImage(const style::ComputedStyle&);

// Paints the border image of a box; false when there is none to paint (the caller paints the border-style instead).
bool paintBorderImage(PaintContext&, const style::ComputedStyle&, const BoxGeometry&);

// -webkit-mask-box-image (the mask-border of Blink): the mask rasterized for the border image area. `rect` is that
// area in the box's space, `bitmap` its alpha (and color) at `scale` device pixels per CSS px.
struct MaskBorder {
  RefPtr<gfx::Bitmap> bitmap;
  gfx::Rect rect;
};
std::optional<MaskBorder> renderMaskBorder(const style::ComputedStyle&, const gfx::Rect& borderBox, const gfx::BoxEdges& borderWidths,
                                           float scale = 1);

}  // namespace web::paint::box
