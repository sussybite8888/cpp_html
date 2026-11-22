// Shared IDL-level types of the canvas2d module (HTML §4.12.5 dictionaries, enumerations, unions and typedefs).
//
// The enumerations are the C++ side of the IDL enums: the bindings manifest (manifests/canvas2d.json) maps each one by
// name, and the generator derives the value names from the IDL strings ("display-p3" -> DisplayP3). The toString /
// fromString helpers serve the attribute getters that return strings and the tests.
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

// --- IDL enumerations (HTML §4.12.5) ------------------------------------------------------------------------------

enum class PredefinedColorSpace : uint8_t { Srgb, SrgbLinear, DisplayP3, DisplayP3Linear };
enum class CanvasColorType : uint8_t { Unorm8, Float16 };
enum class CanvasFillRule : uint8_t { Nonzero, Evenodd };
enum class ImageSmoothingQuality : uint8_t { Low, Medium, High };
enum class CanvasLineCap : uint8_t { Butt, Round, Square };
enum class CanvasLineJoin : uint8_t { Round, Bevel, Miter };
enum class CanvasTextAlign : uint8_t { Start, End, Left, Right, Center };
enum class CanvasTextBaseline : uint8_t { Top, Hanging, Middle, Alphabetic, Ideographic, Bottom };
enum class CanvasDirection : uint8_t { Ltr, Rtl, Inherit };
enum class CanvasFontKerning : uint8_t { Auto, Normal, None };
enum class CanvasFontStretch : uint8_t {
  UltraCondensed, ExtraCondensed, Condensed, SemiCondensed, Normal, SemiExpanded, Expanded, ExtraExpanded, UltraExpanded
};
enum class CanvasFontVariantCaps : uint8_t { Normal, SmallCaps, AllSmallCaps, PetiteCaps, AllPetiteCaps, Unicase, TitlingCaps };
enum class CanvasTextRendering : uint8_t { Auto, OptimizeSpeed, OptimizeLegibility, GeometricPrecision };
enum class ImageDataPixelFormat : uint8_t { RgbaUnorm8, RgbaFloat16 };
enum class ImageOrientation : uint8_t { FromImage, FlipY };
enum class PremultiplyAlpha : uint8_t { None, Premultiply, Default };
enum class ColorSpaceConversion : uint8_t { None, Default };
enum class ResizeQuality : uint8_t { Pixelated, Low, Medium, High };
enum class OffscreenRenderingContextId : uint8_t { N2d, Bitmaprenderer, Webgl, Webgl2, Webgpu };

const char* toString(PredefinedColorSpace);
const char* toString(CanvasColorType);
const char* toString(ImageSmoothingQuality);
const char* toString(CanvasLineCap);
const char* toString(CanvasLineJoin);
const char* toString(CanvasTextAlign);
const char* toString(CanvasTextBaseline);
const char* toString(CanvasDirection);
const char* toString(CanvasFontKerning);
const char* toString(CanvasFontStretch);
const char* toString(CanvasFontVariantCaps);
const char* toString(CanvasTextRendering);
const char* toString(ImageDataPixelFormat);

// --- dictionaries -------------------------------------------------------------------------------------------------

// CanvasRenderingContext2DSettings (HTML §4.12.5.1.2).
struct CanvasRenderingContext2DSettings {
  bool alpha = true;
  bool desynchronized = false;
  PredefinedColorSpace colorSpace = PredefinedColorSpace::Srgb;
  CanvasColorType colorType = CanvasColorType::Unorm8;
  bool willReadFrequently = false;
};

// ImageDataSettings (HTML §4.12.5.1.14): `colorSpace` has no IDL default (it follows the canvas or "srgb").
struct ImageDataSettings {
  std::optional<PredefinedColorSpace> colorSpace;
  ImageDataPixelFormat pixelFormat = ImageDataPixelFormat::RgbaUnorm8;
};

// ImageBitmapRenderingContextSettings (HTML §4.12.5.1.16).
struct ImageBitmapRenderingContextSettings {
  bool alpha = true;
};

// ImageEncodeOptions (HTML §4.12.5.2): `quality` is absent unless given.
struct ImageEncodeOptions {
  String type = "image/png";
  std::optional<double> quality;
};

// ImageBitmapOptions (HTML §8.9.1).
struct ImageBitmapOptions {
  ImageOrientation imageOrientation = ImageOrientation::FromImage;
  PremultiplyAlpha premultiplyAlpha = PremultiplyAlpha::Default;
  ColorSpaceConversion colorSpaceConversion = ColorSpaceConversion::Default;
  std::optional<uint32_t> resizeWidth, resizeHeight;
  ResizeQuality resizeQuality = ResizeQuality::Low;
};

// (DOMString or CanvasGradient or CanvasPattern): fillStyle / strokeStyle.
using FillStrokeStyle = std::variant<String, RefPtr<CanvasGradient>, RefPtr<CanvasPattern>>;

// roundRect radii: (unrestricted double or DOMPointInit) or a sequence of up to four of them.
using RoundRectRadius = std::variant<double, dom::DOMPointInit>;
using RoundRectRadii = std::vector<RoundRectRadius>;

// DOMMatrix2DInit -> affine matrix (a..f, with the m11..m42 aliases, HTML "create a DOMMatrix from a 2D init"); nullopt
// when a member is not finite (the callers then do nothing, as the spec says).
std::optional<gfx::AffineTransform> toAffineTransform(const dom::DOMMatrix2DInit& init);
// Geometry Interfaces 1 §4 "validate and fixup (2D)": true when an alias (m11..) is given beside its primary member (a..)
// with another value; the callers then throw TypeError.
bool matrix2DInitConflicts(const dom::DOMMatrix2DInit& init);

// beginLayer(options) (Canvas 2D layers proposal): the filter applied when the layer is composited.
struct CanvasLayerOptions {
  String filter = "none";
};

}  // namespace web::canvas2d
