// SVG DOM value types (SVG 2 §4.4 SVGNumber, §4.5 SVGLength, §4.6 SVGAngle, §8 SVGTransform, §7.6
// SVGPreserveAspectRatio). SVGRect, SVGPoint and SVGMatrix are aliases of the dom geometry types (svg.md §2).
//
// Value objects are *live*: one that belongs to an attribute binding (an SVGAnimated* baseVal or an item of an SVG
// list) has an owner, and every mutation through the DOM calls owner->valueChanged(), which serialises the whole
// attribute again (SVG 2 §4.2 "baseVal reflects the attribute"). animVal objects and the items of animVal lists are
// read-only: their owner reports valuesReadOnly() and mutators throw NoModificationAllowedError (SVG 2 §4.2).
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

class SVGElement;

using SVGRect = dom::DOMRect;
using SVGPoint = dom::DOMPoint;
using SVGMatrix = dom::DOMMatrix;

class SVGValue;

// What an attribute binding (SVGAnimatedBase, a list) offers to the values it contains.
class SVGValueOwner {
 public:
  // A contained value was modified through the DOM: serialise the attribute again.
  virtual void valueChanged() = 0;
  virtual bool valuesReadOnly() const { return false; }
  // The element whose font and viewport resolve em, ex and percentage lengths (null for a detached binding).
  virtual SVGElement* contextElement() const { return nullptr; }
  // Lists: remove `item` (it is being inserted into another list) and serialise the attribute again.
  virtual void detachItem(const SVGValue*) {}

 protected:
  ~SVGValueOwner() = default;
};

class SVGValue {
 public:
  void setOwner(SVGValueOwner* owner) { owner_ = owner; }
  SVGValueOwner* owner() const { return owner_; }
  bool isReadOnly() const { return owner_ && owner_->valuesReadOnly(); }

 protected:
  // False (with NoModificationAllowedError set) when the value belongs to an animVal.
  bool writable(ExceptionState& es) const;
  void changed() const {
    if (owner_) owner_->valueChanged();
  }

 private:
  SVGValueOwner* owner_ = nullptr;
};

// SVGLength unit type constants (SVG 2 §4.5).
enum class SVGLengthType : uint16_t { Unknown = 0, Number, Percentage, Ems, Exs, Px, Cm, Mm, In, Pt, Pc };
// Which viewport dimension a percentage refers to (SVG 2 §4.5 "SVGLengthMode"): x-like, y-like or the diagonal.
enum class SVGLengthMode : uint8_t { Width, Height, Other };

// A parsed length: the value in its specified unit (parsing/svg_parsing.h produces these).
struct SVGLengthValue {
  double number = 0;
  SVGLengthType unit = SVGLengthType::Number;
  bool operator==(const SVGLengthValue&) const = default;
};

class SVGLength final : public RefCounted<SVGLength>, public ScriptWrappable, public SVGValue {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGLength> create(SVGLengthValue v = {}, SVGLengthMode mode = SVGLengthMode::Other) {
    return adoptRef(new SVGLength(v, mode));
  }
  uint16_t unitType() const { return static_cast<uint16_t>(v_.unit); }
  // `value` is in user units: absolute units are exact (96 px per inch), em/ex/% resolve against the owning element's
  // font and viewport (dom_types/svg_length_context.h); a length with no owner reports its number.
  double value() const;
  void setValue(double userUnits, ExceptionState&);
  double valueInSpecifiedUnits() const { return v_.number; }
  void setValueInSpecifiedUnits(double n, ExceptionState&);
  String valueAsString() const;
  void setValueAsString(const String&, ExceptionState&);  // SyntaxError on a malformed length
  void newValueSpecifiedUnits(uint16_t unitType, double valueInSpecifiedUnits, ExceptionState&);
  void convertToSpecifiedUnits(uint16_t unitType, ExceptionState&);
  const SVGLengthValue& specified() const { return v_; }
  SVGLengthMode mode() const { return mode_; }
  // Internal: replace the stored value without notifying the owner (attribute resync).
  void assign(const SVGLengthValue& v) { v_ = v; }

 private:
  SVGLength(SVGLengthValue v, SVGLengthMode mode) : v_(v), mode_(mode) {}
  SVGLengthValue v_;
  SVGLengthMode mode_;
};

class SVGNumber final : public RefCounted<SVGNumber>, public ScriptWrappable, public SVGValue {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGNumber> create(double v = 0) { return adoptRef(new SVGNumber(v)); }
  double value() const { return value_; }
  void setValue(double v, ExceptionState&);
  void assign(double v) { value_ = v; }

 private:
  explicit SVGNumber(double v) : value_(v) {}
  double value_;
};

// SVGAngle unit constants: Unspecified (no unit, degrees), Deg, Rad, Grad.
enum class SVGAngleType : uint16_t { Unknown = 0, Unspecified, Deg, Rad, Grad };

class SVGAngle final : public RefCounted<SVGAngle>, public ScriptWrappable, public SVGValue {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGAngle> create(double number = 0, SVGAngleType unit = SVGAngleType::Unspecified) {
    return adoptRef(new SVGAngle(number, unit));
  }
  uint16_t unitType() const { return static_cast<uint16_t>(unit_); }
  double value() const;  // degrees
  void setValue(double degrees, ExceptionState&);
  double valueInSpecifiedUnits() const { return number_; }
  void setValueInSpecifiedUnits(double n, ExceptionState&);
  String valueAsString() const;
  void setValueAsString(const String&, ExceptionState&);
  void newValueSpecifiedUnits(uint16_t unitType, double valueInSpecifiedUnits, ExceptionState&);
  void convertToSpecifiedUnits(uint16_t unitType, ExceptionState&);
  void assign(double n, SVGAngleType u) {
    number_ = n;
    unit_ = u;
  }
  SVGAngleType unit() const { return unit_; }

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
  bool operator==(const SVGPreserveAspectRatioValue&) const = default;
};

class SVGPreserveAspectRatio final : public RefCounted<SVGPreserveAspectRatio>, public ScriptWrappable, public SVGValue {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGPreserveAspectRatio> create(SVGPreserveAspectRatioValue v = {}) {
    return adoptRef(new SVGPreserveAspectRatio(v));
  }
  uint16_t align() const { return static_cast<uint16_t>(v_.align); }
  void setAlign(uint16_t a, ExceptionState&);  // TypeError outside 1..10 (WebIDL enumeration-like constants)
  uint16_t meetOrSlice() const { return static_cast<uint16_t>(v_.meetOrSlice); }
  void setMeetOrSlice(uint16_t m, ExceptionState&);
  const SVGPreserveAspectRatioValue& value() const { return v_; }
  void assign(const SVGPreserveAspectRatioValue& v) { v_ = v; }

 private:
  explicit SVGPreserveAspectRatio(SVGPreserveAspectRatioValue v) : v_(v) {}
  SVGPreserveAspectRatioValue v_;
};

// SVGTransform types (SVG 2 §8.4).
enum class SVGTransformType : uint16_t { Unknown = 0, Matrix, Translate, Scale, Rotate, SkewX, SkewY };

class SVGTransform final : public RefCounted<SVGTransform>, public ScriptWrappable, public SVGValue {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<SVGTransform> create() { return adoptRef(new SVGTransform()); }
  uint16_t type() const { return static_cast<uint16_t>(type_); }
  // [SameObject]: updated in place whenever the transform changes (writes to it do not reach the transform).
  RefPtr<SVGMatrix> matrix() const { return matrix_; }
  double angle() const { return angle_; }
  void setMatrix(const dom::DOMMatrix2DInit&, ExceptionState&);
  void setTranslate(double tx, double ty, ExceptionState&);
  void setScale(double sx, double sy, ExceptionState&);
  void setRotate(double angleDegrees, double cx, double cy, ExceptionState&);
  void setSkewX(double angleDegrees, ExceptionState&);
  void setSkewY(double angleDegrees, ExceptionState&);
  const gfx::AffineTransform& affine() const { return affine_; }
  double rotateCenterX() const { return cx_; }
  double rotateCenterY() const { return cy_; }
  String valueAsString() const;  // "translate(10 20)", "rotate(45 5 5)", ...
  // Internal setters that do not notify the owner (parsing, list consolidation).
  void assignMatrix(const gfx::AffineTransform& m);
  void assignTranslate(double tx, double ty);
  void assignScale(double sx, double sy);
  void assignRotate(double degrees, double cx, double cy);
  void assignSkewX(double degrees);
  void assignSkewY(double degrees);

 private:
  SVGTransform();
  void update(SVGTransformType type, double angle, const gfx::AffineTransform& m);
  SVGTransformType type_ = SVGTransformType::Matrix;
  double angle_ = 0, cx_ = 0, cy_ = 0;
  gfx::AffineTransform affine_;
  RefPtr<SVGMatrix> matrix_;
};

// SVGUnitTypes (SVG 2 §4.8 / `gradientUnits`, `clipPathUnits`, ...): only constants; the interface has no instances.
class SVGUnitTypes final : public RefCounted<SVGUnitTypes>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 private:
  SVGUnitTypes() = default;
};

}  // namespace web::svg
