// SVG DOM value types (SVG 2 §4.4 SVGNumber, §4.5 SVGLength, §4.6 SVGAngle, §8 SVGTransform, §7.6
// SVGPreserveAspectRatio). SVGRect, SVGPoint and SVGMatrix are aliases of the dom geometry types (svg.md §2).
// Owner after wave 0: svg-dom (resolution of em/ex/% lengths against the viewport and font, live list wrappers).
#pragma once

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_point.h"
#include "dom/geometry/dom_rect.h"
#include "gfx/matrix.h"

namespace web::svg {

using SVGRect = dom::DOMRect;
using SVGPoint = dom::DOMPoint;
using SVGMatrix = dom::DOMMatrix;

// SVGLength unit type constants (SVG 2 §4.5).
enum class SVGLengthType : uint16_t { Unknown = 0, Number, Percentage, Ems, Exs, Px, Cm, Mm, In, Pt, Pc };

// A parsed length: the value in its specified unit (parsing/svg_parsing.h produces these).
struct SVGLengthValue {
  double number = 0;
  SVGLengthType unit = SVGLengthType::Number;
};

class SVGLength final : public RefCounted<SVGLength>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGLength> create(SVGLengthValue v = {}) { return adoptRef(new SVGLength(v)); }
  uint16_t unitType() const { return static_cast<uint16_t>(v_.unit); }
  // `value` is in user units. Wave 0 resolves absolute units only (px=1, in=96, cm, mm, pt, pc); em, ex and
  // percentages report their number (svg-dom resolves them against the font and viewport).
  double value() const;
  void setValue(double userUnits, ExceptionState&);
  double valueInSpecifiedUnits() const { return v_.number; }
  void setValueInSpecifiedUnits(double n) { v_.number = n; }
  String valueAsString() const;
  void setValueAsString(const String&, ExceptionState&);  // SyntaxError on a malformed length
  void newValueSpecifiedUnits(uint16_t unitType, double valueInSpecifiedUnits, ExceptionState&);
  void convertToSpecifiedUnits(uint16_t unitType, ExceptionState&);
  const SVGLengthValue& specified() const { return v_; }

 private:
  explicit SVGLength(SVGLengthValue v) : v_(v) {}
  SVGLengthValue v_;
};

class SVGNumber final : public RefCounted<SVGNumber>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGNumber> create(double v = 0) { return adoptRef(new SVGNumber(v)); }
  double value() const { return value_; }
  void setValue(double v) { value_ = v; }

 private:
  explicit SVGNumber(double v) : value_(v) {}
  double value_;
};

// SVGAngle unit constants: Unspecified (no unit, degrees), Deg, Rad, Grad.
enum class SVGAngleType : uint16_t { Unknown = 0, Unspecified, Deg, Rad, Grad };

class SVGAngle final : public RefCounted<SVGAngle>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAngle> create(double number = 0, SVGAngleType unit = SVGAngleType::Unspecified) {
    return adoptRef(new SVGAngle(number, unit));
  }
  uint16_t unitType() const { return static_cast<uint16_t>(unit_); }
  double value() const;  // degrees
  void setValue(double degrees);
  double valueInSpecifiedUnits() const { return number_; }
  void setValueInSpecifiedUnits(double n) { number_ = n; }
  String valueAsString() const;
  void setValueAsString(const String&, ExceptionState&);
  void newValueSpecifiedUnits(uint16_t unitType, double valueInSpecifiedUnits, ExceptionState&);
  void convertToSpecifiedUnits(uint16_t unitType, ExceptionState&);

 private:
  SVGAngle(double n, SVGAngleType u) : number_(n), unit_(u) {}
  double number_;
  SVGAngleType unit_;
};

// preserveAspectRatio alignment constants (SVG 2 §8.9) and meetOrSlice.
enum class SVGAlign : uint16_t { Unknown = 0, None, XMinYMin, XMidYMin, XMaxYMin, XMinYMid, XMidYMid, XMaxYMid, XMinYMax,
                                 XMidYMax, XMaxYMax };
enum class SVGMeetOrSlice : uint16_t { Unknown = 0, Meet, Slice };
struct SVGPreserveAspectRatioValue {
  SVGAlign align = SVGAlign::XMidYMid;
  SVGMeetOrSlice meetOrSlice = SVGMeetOrSlice::Meet;
};

class SVGPreserveAspectRatio final : public RefCounted<SVGPreserveAspectRatio>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGPreserveAspectRatio> create(SVGPreserveAspectRatioValue v = {}) {
    return adoptRef(new SVGPreserveAspectRatio(v));
  }
  uint16_t align() const { return static_cast<uint16_t>(v_.align); }
  void setAlign(uint16_t a) { v_.align = static_cast<SVGAlign>(a); }
  uint16_t meetOrSlice() const { return static_cast<uint16_t>(v_.meetOrSlice); }
  void setMeetOrSlice(uint16_t m) { v_.meetOrSlice = static_cast<SVGMeetOrSlice>(m); }
  const SVGPreserveAspectRatioValue& value() const { return v_; }

 private:
  explicit SVGPreserveAspectRatio(SVGPreserveAspectRatioValue v) : v_(v) {}
  SVGPreserveAspectRatioValue v_;
};

// SVGTransform types (SVG 2 §8.4).
enum class SVGTransformType : uint16_t { Unknown = 0, Matrix, Translate, Scale, Rotate, SkewX, SkewY };

class SVGTransform final : public RefCounted<SVGTransform>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGTransform> create() { return adoptRef(new SVGTransform()); }
  uint16_t type() const { return static_cast<uint16_t>(type_); }
  RefPtr<SVGMatrix> matrix() const;
  double angle() const { return angle_; }
  void setMatrix(const dom::DOMMatrix2DInit&, ExceptionState&);
  void setTranslate(double tx, double ty);
  void setScale(double sx, double sy);
  void setRotate(double angleDegrees, double cx, double cy);
  void setSkewX(double angleDegrees);
  void setSkewY(double angleDegrees);
  const gfx::AffineTransform& affine() const { return affine_; }

 private:
  SVGTransform() = default;
  SVGTransformType type_ = SVGTransformType::Matrix;
  double angle_ = 0;
  gfx::AffineTransform affine_;
};

}  // namespace web::svg
