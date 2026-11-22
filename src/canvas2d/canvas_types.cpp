#include "canvas2d/canvas_types.h"

#include <cmath>

namespace web::canvas2d {

const char* toString(PredefinedColorSpace v) {
  switch (v) {
    case PredefinedColorSpace::Srgb: return "srgb";
    case PredefinedColorSpace::SrgbLinear: return "srgb-linear";
    case PredefinedColorSpace::DisplayP3: return "display-p3";
    case PredefinedColorSpace::DisplayP3Linear: return "display-p3-linear";
  }
  return "srgb";
}
const char* toString(CanvasColorType v) { return v == CanvasColorType::Float16 ? "float16" : "unorm8"; }
const char* toString(ImageSmoothingQuality v) {
  return v == ImageSmoothingQuality::High ? "high" : v == ImageSmoothingQuality::Medium ? "medium" : "low";
}
const char* toString(CanvasLineCap v) { return v == CanvasLineCap::Round ? "round" : v == CanvasLineCap::Square ? "square" : "butt"; }
const char* toString(CanvasLineJoin v) { return v == CanvasLineJoin::Round ? "round" : v == CanvasLineJoin::Bevel ? "bevel" : "miter"; }
const char* toString(CanvasTextAlign v) {
  switch (v) {
    case CanvasTextAlign::Start: return "start";
    case CanvasTextAlign::End: return "end";
    case CanvasTextAlign::Left: return "left";
    case CanvasTextAlign::Right: return "right";
    case CanvasTextAlign::Center: return "center";
  }
  return "start";
}
const char* toString(CanvasTextBaseline v) {
  switch (v) {
    case CanvasTextBaseline::Top: return "top";
    case CanvasTextBaseline::Hanging: return "hanging";
    case CanvasTextBaseline::Middle: return "middle";
    case CanvasTextBaseline::Alphabetic: return "alphabetic";
    case CanvasTextBaseline::Ideographic: return "ideographic";
    case CanvasTextBaseline::Bottom: return "bottom";
  }
  return "alphabetic";
}
const char* toString(CanvasDirection v) { return v == CanvasDirection::Ltr ? "ltr" : v == CanvasDirection::Rtl ? "rtl" : "inherit"; }
const char* toString(CanvasFontKerning v) { return v == CanvasFontKerning::Normal ? "normal" : v == CanvasFontKerning::None ? "none" : "auto"; }
const char* toString(CanvasFontStretch v) {
  static const char* const kNames[] = {"ultra-condensed", "extra-condensed", "condensed",      "semi-condensed", "normal",
                                       "semi-expanded",   "expanded",        "extra-expanded", "ultra-expanded"};
  return kNames[static_cast<size_t>(v)];
}
const char* toString(CanvasFontVariantCaps v) {
  static const char* const kNames[] = {"normal", "small-caps", "all-small-caps", "petite-caps", "all-petite-caps", "unicase", "titling-caps"};
  return kNames[static_cast<size_t>(v)];
}
const char* toString(CanvasTextRendering v) {
  static const char* const kNames[] = {"auto", "optimizeSpeed", "optimizeLegibility", "geometricPrecision"};
  return kNames[static_cast<size_t>(v)];
}
const char* toString(ImageDataPixelFormat v) { return v == ImageDataPixelFormat::RgbaFloat16 ? "rgba-float16" : "rgba-unorm8"; }

std::optional<gfx::AffineTransform> toAffineTransform(const dom::DOMMatrix2DInit& m) {
  auto pick = [](const std::optional<double>& primary, const std::optional<double>& alias, double dflt) {
    return primary ? *primary : alias ? *alias : dflt;
  };
  double v[6] = {pick(m.a, m.m11, 1), pick(m.b, m.m12, 0), pick(m.c, m.m21, 0), pick(m.d, m.m22, 1), pick(m.e, m.m41, 0), pick(m.f, m.m42, 0)};
  for (double d : v)
    if (!std::isfinite(d)) return std::nullopt;
  return gfx::AffineTransform(v[0], v[1], v[2], v[3], v[4], v[5]);
}

bool matrix2DInitConflicts(const dom::DOMMatrix2DInit& m) {
  auto differs = [](const std::optional<double>& x, const std::optional<double>& y) {
    return x && y && !(*x == *y || (std::isnan(*x) && std::isnan(*y)));
  };
  return differs(m.a, m.m11) || differs(m.b, m.m12) || differs(m.c, m.m21) || differs(m.d, m.m22) || differs(m.e, m.m41) || differs(m.f, m.m42);
}

}  // namespace web::canvas2d
