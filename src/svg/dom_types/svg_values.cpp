// SVGLength, SVGAngle and SVGTransform (SVG 2 §4.5, §4.6, §8.4). Owner after wave 0: svg-dom.
#include "svg/dom_types/svg_values.h"

#include <cmath>

#include "svg/parsing/svg_parsing.h"

namespace web::svg {
namespace {

constexpr double kPi = 3.14159265358979323846;

// User units per specified unit for the absolute units (CSS Values 3 §5.2: 96 px per inch); 0 when the unit needs
// layout context (em, ex, %).
double pixelsPerUnit(SVGLengthType t) {
  switch (t) {
    case SVGLengthType::Number: case SVGLengthType::Px: return 1;
    case SVGLengthType::Cm: return 96 / 2.54;
    case SVGLengthType::Mm: return 96 / 25.4;
    case SVGLengthType::In: return 96;
    case SVGLengthType::Pt: return 96.0 / 72;
    case SVGLengthType::Pc: return 16;
    default: return 0;
  }
}
const char* lengthSuffix(SVGLengthType t) {
  static const char* kNames[] = {"", "", "%", "em", "ex", "px", "cm", "mm", "in", "pt", "pc"};
  return kNames[static_cast<size_t>(t)];
}
double degreesPerUnit(SVGAngleType t) {
  switch (t) {
    case SVGAngleType::Rad: return 180 / kPi;
    case SVGAngleType::Grad: return 0.9;
    default: return 1;
  }
}
bool validLengthType(uint16_t t) { return t >= 1 && t <= static_cast<uint16_t>(SVGLengthType::Pc); }

}  // namespace

double SVGLength::value() const {
  double k = pixelsPerUnit(v_.unit);
  return k ? v_.number * k : v_.number;
}

void SVGLength::setValue(double userUnits, ExceptionState& es) {
  double k = pixelsPerUnit(v_.unit);
  if (!std::isfinite(userUnits)) return es.throwTypeError("The provided value is not finite.");
  v_.number = k ? userUnits / k : userUnits;
}

String SVGLength::valueAsString() const { return String::number(v_.number) + lengthSuffix(v_.unit); }

void SVGLength::setValueAsString(const String& text, ExceptionState& es) {
  SVGLengthValue parsed;
  if (!parseLength(text.view(), parsed)) return es.throwDOMException(DOMExceptionCode::SyntaxError, "The value provided ('" + text + "') is invalid.");
  v_ = parsed;
}

void SVGLength::newValueSpecifiedUnits(uint16_t unitType, double n, ExceptionState& es) {
  if (!validLengthType(unitType)) return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot set value with unknown or invalid units.");
  v_ = {n, static_cast<SVGLengthType>(unitType)};
}

void SVGLength::convertToSpecifiedUnits(uint16_t unitType, ExceptionState& es) {
  if (!validLengthType(unitType)) return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot convert to unknown or invalid units.");
  auto to = static_cast<SVGLengthType>(unitType);
  double from = pixelsPerUnit(v_.unit), target = pixelsPerUnit(to);
  if (!from || !target) return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot convert units that need a layout context.");
  v_ = {v_.number * from / target, to};
}

double SVGAngle::value() const { return number_ * degreesPerUnit(unit_); }

void SVGAngle::setValue(double degrees) { number_ = degrees / degreesPerUnit(unit_); }

String SVGAngle::valueAsString() const {
  static const char* kNames[] = {"", "", "deg", "rad", "grad"};
  return String::number(number_) + kNames[static_cast<size_t>(unit_)];
}

void SVGAngle::setValueAsString(const String& text, ExceptionState& es) {
  double n;
  SVGAngleType u;
  if (!parseAngle(text.view(), n, u)) return es.throwDOMException(DOMExceptionCode::SyntaxError, "The value provided ('" + text + "') is invalid.");
  number_ = n;
  unit_ = u;
}

void SVGAngle::newValueSpecifiedUnits(uint16_t unitType, double n, ExceptionState& es) {
  if (unitType < 1 || unitType > 4) return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot set value with unknown or invalid units.");
  number_ = n;
  unit_ = static_cast<SVGAngleType>(unitType);
}

void SVGAngle::convertToSpecifiedUnits(uint16_t unitType, ExceptionState& es) {
  if (unitType < 1 || unitType > 4) return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot convert to unknown or invalid units.");
  double degrees = value();
  unit_ = static_cast<SVGAngleType>(unitType);
  setValue(degrees);
}

RefPtr<SVGMatrix> SVGTransform::matrix() const {
  dom::MatrixData d;
  d.m[0] = affine_.a;
  d.m[1] = affine_.b;
  d.m[4] = affine_.c;
  d.m[5] = affine_.d;
  d.m[12] = affine_.e;
  d.m[13] = affine_.f;
  return dom::DOMMatrix::fromData(d);
}

void SVGTransform::setMatrix(const dom::DOMMatrix2DInit& m, ExceptionState& es) {
  auto pick = [](const std::optional<double>& primary, const std::optional<double>& alias, double dflt) {
    return primary ? *primary : alias ? *alias : dflt;
  };
  double a = pick(m.a, m.m11, 1), b = pick(m.b, m.m12, 0), c = pick(m.c, m.m21, 0), d = pick(m.d, m.m22, 1),
         e = pick(m.e, m.m41, 0), f = pick(m.f, m.m42, 0);
  if (!std::isfinite(a + b + c + d + e + f)) return es.throwTypeError("The matrix has a non-finite member.");
  type_ = SVGTransformType::Matrix;
  angle_ = 0;
  affine_ = gfx::AffineTransform(a, b, c, d, e, f);
}

void SVGTransform::setTranslate(double tx, double ty) {
  type_ = SVGTransformType::Translate;
  angle_ = 0;
  affine_ = gfx::AffineTransform::translation(tx, ty);
}

void SVGTransform::setScale(double sx, double sy) {
  type_ = SVGTransformType::Scale;
  angle_ = 0;
  affine_ = gfx::AffineTransform::scaling(sx, sy);
}

void SVGTransform::setRotate(double degrees, double cx, double cy) {
  type_ = SVGTransformType::Rotate;
  angle_ = degrees;
  affine_ = gfx::AffineTransform::translation(cx, cy) * gfx::AffineTransform::rotation(degrees * kPi / 180) *
            gfx::AffineTransform::translation(-cx, -cy);
}

void SVGTransform::setSkewX(double degrees) {
  type_ = SVGTransformType::SkewX;
  angle_ = degrees;
  affine_ = gfx::AffineTransform(1, 0, std::tan(degrees * kPi / 180), 1, 0, 0);
}

void SVGTransform::setSkewY(double degrees) {
  type_ = SVGTransformType::SkewY;
  angle_ = degrees;
  affine_ = gfx::AffineTransform(1, std::tan(degrees * kPi / 180), 0, 1, 0, 0);
}

}  // namespace web::svg
