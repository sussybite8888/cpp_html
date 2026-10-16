// Shared IDL-level types of the canvas2d module (HTML §4.12.5 dictionaries, unions and typedefs).
#pragma once

#include <optional>
#include <variant>
#include <vector>

#include "base/ref_counted.h"
#include "base/string.h"
#include "dom/element.h"
#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_point.h"
#include "gfx/matrix.h"

namespace web::canvas2d {

class CanvasGradient;
class CanvasPattern;
class ImageBitmap;
class ImageData;
class OffscreenCanvas;
class Path2D;
class TextMetrics;

// CanvasRenderingContext2DSettings (HTML §4.12.5.1.2).
struct CanvasRenderingContext2DSettings {
  bool alpha = true;
  bool desynchronized = false;
  String colorSpace = "srgb";  // PredefinedColorSpace: "srgb" | "display-p3"
  String colorType = "unorm8";  // CanvasColorType: "unorm8" | "float16"
  bool willReadFrequently = false;
};

// ImageDataSettings (HTML §4.12.5.1.14).
struct ImageDataSettings {
  String colorSpace = "srgb";
  String pixelFormat = "rgba-unorm8";  // ImageDataPixelFormat
};

// (DOMString or CanvasGradient or CanvasPattern): fillStyle / strokeStyle.
using FillStrokeStyle = std::variant<String, RefPtr<CanvasGradient>, RefPtr<CanvasPattern>>;

// CanvasImageSource: elements (img, canvas, video, SVG image) are resolved by canvas_image_source.cpp.
using CanvasImageSource = std::variant<std::monostate, RefPtr<dom::Element>, RefPtr<ImageBitmap>, RefPtr<OffscreenCanvas>>;

// roundRect radii: (unrestricted double or DOMPointInit) or a sequence of up to four of them.
using RoundRectRadius = std::variant<double, dom::DOMPointInit>;
using RoundRectRadii = std::vector<RoundRectRadius>;

// DOMMatrix2DInit -> affine matrix (a..f, with the m11..m42 aliases, HTML "create a DOMMatrix from a 2D init"); nullopt
// when a member is not finite (the callers then do nothing, as the spec says).
std::optional<gfx::AffineTransform> toAffineTransform(const dom::DOMMatrix2DInit& init);

// beginLayer(options) (Canvas 2D layers proposal): the filter applied when the layer is composited.
struct CanvasLayerOptions {
  String filter = "none";
};

}  // namespace web::canvas2d
