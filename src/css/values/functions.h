// Names of the CSS functional notations kept as CSSFunctionValue (transform,
// filter, basic shape, easing, counter, ... functions). Math functions are
// CalcOp, colors and images have their own value classes.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "base/string.h"

namespace web::css {

#define WEB_CSS_FUNCTION_NAMES(X)                                                                          \
  /* CSS Transforms 1/2 */                                                                                 \
  X(Matrix, "matrix") X(Matrix3d, "matrix3d") X(Translate, "translate") X(TranslateX, "translateX")        \
  X(TranslateY, "translateY") X(TranslateZ, "translateZ") X(Translate3d, "translate3d") X(Scale, "scale")  \
  X(ScaleX, "scaleX") X(ScaleY, "scaleY") X(ScaleZ, "scaleZ") X(Scale3d, "scale3d") X(Rotate, "rotate")    \
  X(RotateX, "rotateX") X(RotateY, "rotateY") X(RotateZ, "rotateZ") X(Rotate3d, "rotate3d")                \
  X(Skew, "skew") X(SkewX, "skewX") X(SkewY, "skewY") X(Perspective, "perspective")                        \
  /* Filter Effects 1 */                                                                                   \
  X(Blur, "blur") X(Brightness, "brightness") X(Contrast, "contrast") X(DropShadow, "drop-shadow")         \
  X(Grayscale, "grayscale") X(HueRotate, "hue-rotate") X(Invert, "invert") X(Opacity, "opacity")           \
  X(Saturate, "saturate") X(Sepia, "sepia")                                                                \
  /* CSS Shapes 1/2 */                                                                                     \
  X(Inset, "inset") X(Circle, "circle") X(Ellipse, "ellipse") X(Polygon, "polygon") X(Path, "path")        \
  X(Shape, "shape") X(Rect, "rect") X(Xywh, "xywh") X(Ray, "ray")                                          \
  /* CSS Easing 2 */                                                                                       \
  X(CubicBezier, "cubic-bezier") X(Steps, "steps") X(Linear, "linear")                                     \
  /* CSS Lists, Content, generated content */                                                              \
  X(Counter, "counter") X(Counters, "counters") X(Symbols, "symbols") X(Attr, "attr") X(Leader, "leader")  \
  X(TargetCounter, "target-counter") X(TargetCounters, "target-counters") X(TargetText, "target-text")     \
  X(Content, "content") X(String, "string")                                                                \
  /* Grid, sizing */                                                                                       \
  X(FitContent, "fit-content") X(Minmax, "minmax") X(Repeat, "repeat")                                     \
  /* Variables and environment (kept only when unresolved in UA sheets) */                                 \
  X(Var, "var") X(Env, "env") X(If, "if") X(InternalAutoBase, "-internal-auto-base")                       \
  /* Fonts */                                                                                              \
  X(Local, "local") X(Format, "format") X(Tech, "tech") X(Stylistic, "stylistic") X(Styleset, "styleset")  \
  X(CharacterVariant, "character-variant") X(Swash, "swash") X(Ornaments, "ornaments")                     \
  X(Annotation, "annotation")                                                                              \
  /* Scroll-driven animations, anchors, misc */                                                            \
  X(Scroll, "scroll") X(View, "view") X(Element, "element") X(Paint, "paint") X(Image, "image")            \
  X(Snapshot, "snapshot") X(Superellipse, "superellipse") X(Type, "type")                                \
  /* css-values: images and functions met by the generic grammar */                                      \
  X(LightDark, "light-dark") X(Stretch, "stretch") X(Src, "src") X(Fade, "fade")

enum class FunctionName : uint8_t {
#define WEB_CSS_FUNCTION_ENUM(id, name) id,
  WEB_CSS_FUNCTION_NAMES(WEB_CSS_FUNCTION_ENUM)
#undef WEB_CSS_FUNCTION_ENUM
  Unknown
};

std::optional<FunctionName> functionNameFromString(StringView);   // ASCII case-insensitive
std::string_view functionNameString(FunctionName);                 // canonical spelling ("translateX", "drop-shadow")

}  // namespace web::css
