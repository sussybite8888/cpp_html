// SVGLength, SVGNumber, SVGAngle, SVGPreserveAspectRatio and SVGTransform (SVG 2 §4.4-§4.6, §8.4, §8.9).
#include "svg/dom_types/svg_values.h"

#include <cmath>

#include "svg/dom_types/svg_length_context.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {
namespace {

constexpr double kPi = 3.14159265358979323846;

double degreesPerUnit(SVGAngleType t) {
  switch (t) {
    case SVGAngleType::Rad: return 180 / kPi;
    case SVGAngleType::Grad: return 0.9;  // 360 degrees = 400 grads
    default: return 1;
  }
}
bool validLengthType(uint16_t t) { return t >= 1 && t <= static_cast<uint16_t>(SVGLengthType::Pc); }
bool validAngleType(uint16_t t) { return t >= 1 && t <= static_cast<uint16_t>(SVGAngleType::Grad); }
dom::MatrixData matrixData(const gfx::AffineTransform& a) {
  dom::MatrixData d;
  d.m[0] = a.a;
  d.m[1] = a.b;
  d.m[4] = a.c;
  d.m[5] = a.d;
  d.m[12] = a.e;
  d.m[13] = a.f;
  return d;
}

}  // namespace

bool SVGValue::writable(ExceptionState& es) const {
  if (!isReadOnly()) return true;
  es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, "The attribute is read-only (animVal).");
  return false;
}

// --- SVGLength ---------------------------------------------------------------------------------------------------

double SVGLength::value() const {
  double out = v_.number;
  if (double k = pixelsPerAbsoluteUnit(v_.unit)) return v_.number * k;
  if (owner()) SVGLengthContext(owner()->contextElement()).resolve(v_, mode_, out);
  return out;
}

void SVGLength::setValue(double userUnits, ExceptionState& es) {
  if (!writable(es)) return;
  if (!std::isfinite(userUnits)) return es.throwTypeError("The provided value is not finite.");
  if (double k = pixelsPerAbsoluteUnit(v_.unit)) {
    v_.number = userUnits / k;
  } else {
    double n = userUnits;
    if (owner() && SVGLengthContext(owner()->contextElement()).convert(userUnits, v_.unit, mode_, n)) v_.number = n;
    else v_.number = userUnits;
  }
  changed();
}

void SVGLength::setValueInSpecifiedUnits(double n, ExceptionState& es) {
  if (!writable(es)) return;
  v_.number = n;
  changed();
}

String SVGLength::valueAsString() const { return serializeLength(v_); }

void SVGLength::setValueAsString(const String& text, ExceptionState& es) {
  if (!writable(es)) return;
  SVGLengthValue parsed;
  if (!parseLength(text.view(), parsed))
    return es.throwDOMException(DOMExceptionCode::SyntaxError, "The value provided ('" + text + "') is invalid.");
  v_ = parsed;
  changed();
}

void SVGLength::newValueSpecifiedUnits(uint16_t unitType, double n, ExceptionState& es) {
  if (!writable(es)) return;
  if (!validLengthType(unitType)) return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot set value with unknown or invalid units (" + String::number(unitType) + ").");
  v_ = {n, static_cast<SVGLengthType>(unitType)};
  changed();
}

// SVG 2 §4.5 convertToSpecifiedUnits: the same user-unit value expressed in another unit. Units that need a context
// (em, ex, %) convert through the owning element's font and viewport; a detached length converts absolute units only.
void SVGLength::convertToSpecifiedUnits(uint16_t unitType, ExceptionState& es) {
  if (!writable(es)) return;
  if (!validLengthType(unitType)) return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot convert to unknown or invalid units (" + String::number(unitType) + ").");
  auto to = static_cast<SVGLengthType>(unitType);
  // A length in em, ex or % has no user-unit value without an element to resolve it against.
  if (!pixelsPerAbsoluteUnit(v_.unit) && (!owner() || !owner()->contextElement()))
    return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot convert units that need a layout context.");
  double user = value(), n = 0;
  if (double k = pixelsPerAbsoluteUnit(to)) {
    n = user / k;
  } else if (!owner() || !owner()->contextElement() || !SVGLengthContext(owner()->contextElement()).convert(user, to, mode_, n)) {
    return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot convert units that need a layout context.");
  }
  v_ = {n, to};
  changed();
}

// --- SVGNumber ---------------------------------------------------------------------------------------------------

void SVGNumber::setValue(double v, ExceptionState& es) {
  if (!writable(es)) return;
  value_ = v;
  changed();
}

// --- SVGAngle ----------------------------------------------------------------------------------------------------

double SVGAngle::value() const { return number_ * degreesPerUnit(unit_); }

void SVGAngle::setValue(double degrees, ExceptionState& es) {
  if (!writable(es)) return;
  if (!std::isfinite(degrees)) return es.throwTypeError("The provided value is not finite.");
  number_ = degrees / degreesPerUnit(unit_);
  if (unit_ == SVGAngleType::Unknown) unit_ = SVGAngleType::Unspecified;
  changed();
}

void SVGAngle::setValueInSpecifiedUnits(double n, ExceptionState& es) {
  if (!writable(es)) return;
  number_ = n;
  changed();
}

String SVGAngle::valueAsString() const {
  static const char* kNames[] = {"", "", "deg", "rad", "grad"};
  return formatSVGNumber(number_) + kNames[static_cast<size_t>(unit_)];
}

void SVGAngle::setValueAsString(const String& text, ExceptionState& es) {
  if (!writable(es)) return;
  double n;
  SVGAngleType u;
  if (!parseAngle(text.view(), n, u))
    return es.throwDOMException(DOMExceptionCode::SyntaxError, "The value provided ('" + text + "') is invalid.");
  number_ = n;
  unit_ = u;
  changed();
}

void SVGAngle::newValueSpecifiedUnits(uint16_t unitType, double n, ExceptionState& es) {
  if (!writable(es)) return;
  if (!validAngleType(unitType)) return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot set value with unknown or invalid units (" + String::number(unitType) + ").");
  number_ = n;
  unit_ = static_cast<SVGAngleType>(unitType);
  changed();
}

void SVGAngle::convertToSpecifiedUnits(uint16_t unitType, ExceptionState& es) {
  if (!writable(es)) return;
  if (!validAngleType(unitType)) return es.throwDOMException(DOMExceptionCode::NotSupportedError, "Cannot convert to unknown or invalid units (" + String::number(unitType) + ").");
  double degrees = value();
  unit_ = static_cast<SVGAngleType>(unitType);
  number_ = degrees / degreesPerUnit(unit_);
  changed();
}

// --- SVGPreserveAspectRatio ----------------------------------------------------------------------------------------

void SVGPreserveAspectRatio::setAlign(uint16_t a, ExceptionState& es) {
  if (!writable(es)) return;
  if (a < 1 || a > static_cast<uint16_t>(SVGAlign::XMaxYMax)) return es.throwTypeError("The alignment provided (" + String::number(a) + ") is invalid.");
  v_.align = static_cast<SVGAlign>(a);
  changed();
}

void SVGPreserveAspectRatio::setMeetOrSlice(uint16_t m, ExceptionState& es) {
  if (!writable(es)) return;
  if (m < 1 || m > static_cast<uint16_t>(SVGMeetOrSlice::Slice)) return es.throwTypeError("The value provided (" + String::number(m) + ") is invalid.");
  v_.meetOrSlice = static_cast<SVGMeetOrSlice>(m);
  changed();
}

// --- SVGTransform ------------------------------------------------------------------------------------------------

SVGTransform::SVGTransform() : matrix_(dom::DOMMatrix::fromData(dom::MatrixData())) {}

void SVGTransform::update(SVGTransformType type, double angle, const gfx::AffineTransform& m) {
  type_ = type;
  angle_ = angle;
  affine_ = m;
  if (type != SVGTransformType::Rotate) cx_ = cy_ = 0;
  matrix_->setA(m.a);
  matrix_->setB(m.b);
  matrix_->setC(m.c);
  matrix_->setD(m.d);
  matrix_->setE(m.e);
  matrix_->setF(m.f);
}

void SVGTransform::assignMatrix(const gfx::AffineTransform& m) { update(SVGTransformType::Matrix, 0, m); }
void SVGTransform::assignTranslate(double tx, double ty) { update(SVGTransformType::Translate, 0, gfx::AffineTransform::translation(tx, ty)); }
void SVGTransform::assignScale(double sx, double sy) { update(SVGTransformType::Scale, 0, gfx::AffineTransform::scaling(sx, sy)); }
void SVGTransform::assignRotate(double degrees, double cx, double cy) {
  update(SVGTransformType::Rotate, degrees,
         gfx::AffineTransform::translation(cx, cy) * gfx::AffineTransform::rotation(degrees * kPi / 180) * gfx::AffineTransform::translation(-cx, -cy));
  cx_ = cx;
  cy_ = cy;
}
void SVGTransform::assignSkewX(double degrees) { update(SVGTransformType::SkewX, degrees, gfx::AffineTransform(1, 0, std::tan(degrees * kPi / 180), 1, 0, 0)); }
void SVGTransform::assignSkewY(double degrees) { update(SVGTransformType::SkewY, degrees, gfx::AffineTransform(1, std::tan(degrees * kPi / 180), 0, 1, 0, 0)); }

// SVGTransform.setMatrix(DOMMatrix2DInit): the init's `a`..`f` or their m11..m42 aliases (Geometry 1 §5 "validate and
// fixup"); a conflict or a non-finite member is a TypeError, as the dictionary conversion of Chrome reports.
void SVGTransform::setMatrix(const dom::DOMMatrix2DInit& m, ExceptionState& es) {
  if (!writable(es)) return;
  auto pick = [&es](const std::optional<double>& primary, const std::optional<double>& alias, double dflt) {
    if (primary && alias && !(*primary == *alias || (std::isnan(*primary) && std::isnan(*alias)))) {
      es.throwTypeError("The matrix members a and m11 (and their pairs) disagree.");
      return dflt;
    }
    return primary ? *primary : alias ? *alias : dflt;
  };
  double a = pick(m.a, m.m11, 1), b = pick(m.b, m.m12, 0), c = pick(m.c, m.m21, 0), d = pick(m.d, m.m22, 1),
         e = pick(m.e, m.m41, 0), f = pick(m.f, m.m42, 0);
  if (es.hadException()) return;
  if (!std::isfinite(a + b + c + d + e + f)) return es.throwTypeError("The matrix has a non-finite member.");
  assignMatrix(gfx::AffineTransform(a, b, c, d, e, f));
  changed();
}

void SVGTransform::setTranslate(double tx, double ty, ExceptionState& es) {
  if (!writable(es)) return;
  assignTranslate(tx, ty);
  changed();
}
void SVGTransform::setScale(double sx, double sy, ExceptionState& es) {
  if (!writable(es)) return;
  assignScale(sx, sy);
  changed();
}
void SVGTransform::setRotate(double degrees, double cx, double cy, ExceptionState& es) {
  if (!writable(es)) return;
  assignRotate(degrees, cx, cy);
  changed();
}
void SVGTransform::setSkewX(double degrees, ExceptionState& es) {
  if (!writable(es)) return;
  assignSkewX(degrees);
  changed();
}
void SVGTransform::setSkewY(double degrees, ExceptionState& es) {
  if (!writable(es)) return;
  assignSkewY(degrees);
  changed();
}

// SVG 2 §8.4 "transform list" serialisation (the form Blink's SVGTransform::ValueAsString writes).
String SVGTransform::valueAsString() const {
  auto n = [](double v) { return formatSVGNumber(v); };
  const gfx::AffineTransform& m = affine_;
  switch (type_) {
    case SVGTransformType::Translate: return "translate(" + n(m.e) + " " + n(m.f) + ")";
    case SVGTransformType::Scale: return "scale(" + n(m.a) + " " + n(m.d) + ")";
    case SVGTransformType::Rotate:
      return cx_ == 0 && cy_ == 0 ? "rotate(" + n(angle_) + ")" : "rotate(" + n(angle_) + " " + n(cx_) + " " + n(cy_) + ")";
    case SVGTransformType::SkewX: return "skewX(" + n(angle_) + ")";
    case SVGTransformType::SkewY: return "skewY(" + n(angle_) + ")";
    default: return "matrix(" + n(m.a) + " " + n(m.b) + " " + n(m.c) + " " + n(m.d) + " " + n(m.e) + " " + n(m.f) + ")";
  }
}

}  // namespace web::svg
