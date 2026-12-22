// Where drawImage paints a bitmap (HTML §4.12.5.1.7, edges and sampling as Chrome does them:
// tests/probes/canvas2d/review2.chrome.json "edges", "mapping", "thinLimit").
//
// Under a transform that keeps rectangles axis-aligned, an image at least one device pixel wide and high is not
// antialiased: a pixel is painted when its centre c lies in the destination (x0 < c <= x1), and it samples where the
// unrounded rectangle would have it sample. Samples are taken from the whole bitmap (a source sub-rectangle bleeds
// into its neighbours under smoothing) and clamp at the bitmap's edges; nearest sampling takes the lower texel on a tie.
// Rotated, skewed and thinner images are antialiased.
#pragma once

#include "base/ref_counted.h"
#include "gfx/bitmap.h"
#include "gfx/canvas_ext.h"

namespace web::canvas2d {

struct ImagePlacement {
  RefPtr<const gfx::Bitmap> bitmap;  // the source, or a copy of a part of it with its edge pixels repeated outwards
  gfx::Rect dest, source;            // for ExtCanvas::drawBitmap, in user space and in `bitmap`'s pixels
  gfx::Rect cover;                   // the painted rectangle, in user space
  bool clip = false;                 // `dest` reaches beyond `cover` (for the neighbouring samples): clip to `cover`
};

// `dest` is in the user space of `transform`, `source` in pixels of `bitmap` (inside it).
ImagePlacement placeImage(const gfx::AffineTransform& transform, const RefPtr<const gfx::Bitmap>& bitmap, const gfx::Rect& dest,
                          const gfx::Rect& source, gfx::ImageSampling sampling);

}  // namespace web::canvas2d
