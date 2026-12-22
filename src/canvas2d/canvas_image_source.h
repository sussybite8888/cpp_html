// Resolution of a CanvasImageSource to pixels (HTML §4.12.5.1.7 "drawImage" source handling, §4.12.5.1.11 createPattern).
//
// CanvasImageSource is the union (HTMLImageElement or SVGImageElement or HTMLVideoElement or HTMLCanvasElement or
// ImageBitmap or OffscreenCanvas or VideoFrame); the bindings generator turns it into a std::variant of RefPtrs, so the
// context members that take one are templates over the variant and resolve it here. SVGImageElement and VideoFrame
// have no pixels to offer yet (svg-layout-paint, media) and resolve to nothing.
#pragma once

#include <variant>

#include "canvas2d/canvas_types.h"
#include "gfx/bitmap.h"
#include "gfx/image.h"

namespace web::html {
class HTMLImageElement;
class HTMLVideoElement;
class HTMLCanvasElement;
}  // namespace web::html

namespace web::canvas2d {

struct ResolvedImageSource {
  RefPtr<const gfx::Bitmap> bitmap;  // device pixels; null when there is nothing to draw (not loaded yet, no context, ...)
  RefPtr<gfx::Image> vector;         // an image with no fixed raster (SVG document): drawn at the destination size
  float width = 0, height = 0;       // the size in CSS px that source rectangles are given in (density-corrected for <img>)
  bool originClean = true;           // false taints the destination canvas (cross-origin sources without CORS)
  bool broken = false;               // a broken image, a closed ImageBitmap or a zero-sized canvas: InvalidStateError
  // A vector <img> without both natural dimensions; `sizeless` when it has neither (the destination canvas then provides
  // the default object size for `width` x `height`, fitted to `aspectRatio` when that is not 0).
  bool naturalSizeMissing = false, sizeless = false;
  float aspectRatio = 0;
  // A raster of the source at its natural size (vector images are rasterized); null when there is nothing.
  RefPtr<const gfx::Bitmap> rasterize() const;
};

ResolvedImageSource resolveImageSourceObject(const html::HTMLImageElement*);
ResolvedImageSource resolveImageSourceObject(const html::HTMLVideoElement*);
ResolvedImageSource resolveImageSourceObject(const html::HTMLCanvasElement*);
ResolvedImageSource resolveImageSourceObject(const ImageBitmap*);
ResolvedImageSource resolveImageSourceObject(const OffscreenCanvas*);
// Interfaces without pixels here (SVGImageElement, VideoFrame): drawing them does nothing.
template <class T>
ResolvedImageSource resolveImageSourceObject(const T*) {
  return {};
}

// The CanvasImageSource union as C++ code that is not generated spells it (the bindings use their own std::variant of the
// same alternatives).
using CanvasImageSource = std::variant<RefPtr<html::HTMLImageElement>, RefPtr<html::HTMLVideoElement>, RefPtr<html::HTMLCanvasElement>,
                                       RefPtr<ImageBitmap>, RefPtr<OffscreenCanvas>>;

ResolvedImageSource resolveCanvasImageSource(const ResolvedImageSource& source);  // identity, for the tests
template <class... Ts>
ResolvedImageSource resolveCanvasImageSource(const std::variant<Ts...>& source) {
  return std::visit(
      [](const auto& alternative) -> ResolvedImageSource {
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(alternative)>, std::monostate>) {
          return {};
        } else {
          if (!alternative) {
            ResolvedImageSource out;
            out.broken = true;
            return out;
          }
          return resolveImageSourceObject(alternative.get());
        }
      },
      source);
}

}  // namespace web::canvas2d
