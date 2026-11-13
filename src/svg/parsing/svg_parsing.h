// SVG attribute micro-syntaxes (SVG 2 §4.3 basic data types, §7.6 viewBox/preserveAspectRatio, §8.5 transform
// lists, §9.3 path data). Every parser returns false on a syntax error and leaves partial results in `out` only where
// the spec says "render up to the error" (path data, via gfx::Path::parseSvgPathData). Owner after wave 0: svg-dom.
#pragma once

#include <vector>

#include "base/string.h"
#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "gfx/path.h"
#include "svg/dom_types/svg_values.h"

namespace web::svg {

// One transform function of a `transform` attribute, already reduced to its matrix. `args` are the arguments as
// written (after the defaults of SVG 2 §8.5 are applied), which the DOM needs to keep the transform's type and centre.
struct ParsedTransform {
  SVGTransformType type = SVGTransformType::Matrix;
  double angle = 0;
  gfx::AffineTransform matrix;
  double cx = 0, cy = 0;  // rotate(angle cx cy)
};

// SVG 2 §4.3.1: <number> with optional exponent, comma/whitespace separated lists.
bool parseNumber(StringView text, double& out);
bool parseNumberList(StringView text, std::vector<double>& out);
// SVG 2 §4.3.2 <length>: number plus unit (px, em, ex, %, cm, mm, in, pt, pc) or unitless.
bool parseLength(StringView text, SVGLengthValue& out);
bool parseLengthList(StringView text, std::vector<SVGLengthValue>& out);
// SVG 2 §4.3.4 <angle>: number plus optional deg/rad/grad.
bool parseAngle(StringView text, double& number, SVGAngleType& unit);
// `points` of polyline/polygon (SVG 2 §9.8): an even number of numbers; an odd trailing number is dropped
// and the list up to it is kept, as the spec's error handling says.
bool parsePoints(StringView text, std::vector<gfx::DoublePoint>& out);
// SVG 2 §8.2 viewBox: four numbers, width and height not negative.
bool parseViewBox(StringView text, gfx::DoubleRect& out);
// SVG 2 §8.9 preserveAspectRatio: [defer] align [meet|slice].
bool parsePreserveAspectRatio(StringView text, SVGPreserveAspectRatioValue& out);
// SVG 2 §8.5 transform list (matrix, translate, scale, rotate, skewX, skewY).
bool parseTransformList(StringView text, std::vector<ParsedTransform>& out);
// SVG 2 §9.3 path data; delegates to gfx::Path::parseSvgPathData.
bool parsePathData(StringView text, gfx::Path& out);
// SVG 1.1 §"number-optional-number" (stdDeviation, kernelUnitLength, baseFrequency, radius, order): one or two
// numbers; `b` equals `a` when only one is given.
bool parseNumberOptionalNumber(StringView text, double& a, double& b);
// SVG 2 §4.3.5 <number> with an optional percentage ("50%" is 0.5), the stop `offset` grammar.
bool parseNumberOrPercentage(StringView text, double& out);
// Whitespace- or comma-separated tokens (SVGStringList: systemLanguage, requiredExtensions).
std::vector<String> splitTokens(StringView text, bool commaSeparated);

// --- serialisation (the forms Blink writes back when script changes an SVG DOM value) ---------------------------
// A number the way Blink serialises a float: the shortest decimal that reads back as the same 32-bit float.
String formatSVGNumber(double v);
String serializeLength(const SVGLengthValue& v);
String serializeNumberList(const std::vector<double>& numbers);
String serializePoints(const std::vector<gfx::DoublePoint>& points);
String serializeViewBox(const gfx::DoubleRect& box);
String serializePreserveAspectRatio(const SVGPreserveAspectRatioValue& v);

}  // namespace web::svg
