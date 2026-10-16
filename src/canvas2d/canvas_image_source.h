// Resolution of a CanvasImageSource to pixels (HTML §4.12.5.1.7 "drawImage" source handling).
#pragma once

#include "canvas2d/canvas_types.h"
#include "gfx/bitmap.h"

namespace web::canvas2d {

struct ResolvedImageSource {
  RefPtr<const gfx::Bitmap> bitmap;  // null: nothing to draw (not yet loaded, closed, zero-sized)
  bool originClean = true;           // false taints the destination canvas (cross-origin sources)
  bool broken = false;               // a broken image or a closed ImageBitmap: drawImage throws InvalidStateError
};

// ImageBitmap and OffscreenCanvas sources resolve here. Element sources (img, canvas, video, SVG images) resolve
// through html's element classes, which html-elements-embedded creates after wave 0: until then an element yields no
// bitmap and is not reported broken.
ResolvedImageSource resolveCanvasImageSource(const CanvasImageSource& source);

}  // namespace web::canvas2d
