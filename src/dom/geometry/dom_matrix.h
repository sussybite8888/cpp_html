// DOMMatrixReadOnly / DOMMatrix (Geometry Interfaces 1 §6), every IDL member.
// Owner after wave 0: dom-geometry (wave-0 stubs in geometry_stubs.cpp: the
// element accessors and identity checks are real, the operations return
// unmodified copies).
//
// DOMMatrix(string) parses a CSS transform list (CSS Transforms 1). dom
// cannot depend on css, so css installs the parser with
// setTransformListParser() at engine initialisation; without it the string
// constructor throws SyntaxError (and in non-Window contexts the spec throws
// TypeError, §6.1 step 2).
#pragma once

#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "base/exception_state.h"
#include "base/json.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"

namespace web::dom {

class DOMPoint;
class ExecutionContext;
struct DOMPointInit;

struct DOMMatrix2DInit {
  std::optional<double> a, b, c, d, e, f;
  std::optional<double> m11, m12, m21, m22, m41, m42;
};

struct DOMMatrixInit : DOMMatrix2DInit {
  double m13 = 0, m14 = 0, m23 = 0, m24 = 0, m31 = 0, m32 = 0, m33 = 1, m34 = 0, m43 = 0, m44 = 1;
  std::optional<bool> is2D;
};

// The 16 values in IDL order m11, m12, m13, m14, m21, ..., m44, plus the
// is-2D flag.
struct MatrixData {
  double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  bool is2D = true;
};

// Parses a CSS <transform-list> (or "none") into a matrix; returns false on a
// syntax error. Installed by css.
using TransformListParser = bool (*)(const String& transformList, MatrixData& out);
void setTransformListParser(TransformListParser parser);
TransformListParser transformListParser();

class DOMMatrix;

class DOMMatrixReadOnly : public RefCounted<DOMMatrixReadOnly>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using InitValue = std::variant<String, std::vector<double>>;
  // constructor(optional (DOMString or sequence<unrestricted double>) init)
  static RefPtr<DOMMatrixReadOnly> create(ExecutionContext& context, const std::optional<InitValue>& init, ExceptionState& es);
  static RefPtr<DOMMatrixReadOnly> fromMatrix(const DOMMatrixInit& other, ExceptionState& es);
  static RefPtr<DOMMatrixReadOnly> fromFloat32Array(const std::vector<float>& array32, ExceptionState& es);
  static RefPtr<DOMMatrixReadOnly> fromFloat64Array(const std::vector<double>& array64, ExceptionState& es);
  static RefPtr<DOMMatrixReadOnly> fromData(const MatrixData& data);

  // 2D aliases.
  double a() const { return data_.m[0]; }
  double b() const { return data_.m[1]; }
  double c() const { return data_.m[4]; }
  double d() const { return data_.m[5]; }
  double e() const { return data_.m[12]; }
  double f() const { return data_.m[13]; }
  double m11() const { return data_.m[0]; }
  double m12() const { return data_.m[1]; }
  double m13() const { return data_.m[2]; }
  double m14() const { return data_.m[3]; }
  double m21() const { return data_.m[4]; }
  double m22() const { return data_.m[5]; }
  double m23() const { return data_.m[6]; }
  double m24() const { return data_.m[7]; }
  double m31() const { return data_.m[8]; }
  double m32() const { return data_.m[9]; }
  double m33() const { return data_.m[10]; }
  double m34() const { return data_.m[11]; }
  double m41() const { return data_.m[12]; }
  double m42() const { return data_.m[13]; }
  double m43() const { return data_.m[14]; }
  double m44() const { return data_.m[15]; }
  bool is2D() const { return data_.is2D; }
  bool isIdentity() const;
  const MatrixData& data() const { return data_; }

  // Immutable transformation methods (§6.4); each returns a new DOMMatrix.
  RefPtr<DOMMatrix> translate(double tx = 0, double ty = 0, double tz = 0) const;
  RefPtr<DOMMatrix> scale(double scaleX = 1, std::optional<double> scaleY = std::nullopt, double scaleZ = 1, double originX = 0,
                          double originY = 0, double originZ = 0) const;
  RefPtr<DOMMatrix> scaleNonUniform(double scaleX = 1, double scaleY = 1) const;
  RefPtr<DOMMatrix> scale3d(double scale = 1, double originX = 0, double originY = 0, double originZ = 0) const;
  RefPtr<DOMMatrix> rotate(double rotX = 0, std::optional<double> rotY = std::nullopt, std::optional<double> rotZ = std::nullopt) const;
  RefPtr<DOMMatrix> rotateFromVector(double x = 0, double y = 0) const;
  RefPtr<DOMMatrix> rotateAxisAngle(double x = 0, double y = 0, double z = 0, double angle = 0) const;
  RefPtr<DOMMatrix> skewX(double sx = 0) const;
  RefPtr<DOMMatrix> skewY(double sy = 0) const;
  RefPtr<DOMMatrix> multiply(const DOMMatrixInit& other, ExceptionState& es) const;
  RefPtr<DOMMatrix> flipX() const;
  RefPtr<DOMMatrix> flipY() const;
  RefPtr<DOMMatrix> inverse() const;
  RefPtr<DOMPoint> transformPoint(const DOMPointInit& point) const;
  std::vector<float> toFloat32Array() const;
  std::vector<double> toFloat64Array() const;
  JsonValue toJSON() const;
  // Stringifier (§6.4): "matrix(...)" / "matrix3d(...)"; InvalidStateError
  // for non-finite values.
  String toString(ExceptionState& es) const;

 protected:
  explicit DOMMatrixReadOnly(const MatrixData& data) : data_(data) {}
  MatrixData data_;
};

class DOMMatrix final : public DOMMatrixReadOnly {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DOMMatrix> create(ExecutionContext& context, const std::optional<InitValue>& init, ExceptionState& es);
  static RefPtr<DOMMatrix> fromMatrix(const DOMMatrixInit& other, ExceptionState& es);
  static RefPtr<DOMMatrix> fromFloat32Array(const std::vector<float>& array32, ExceptionState& es);
  static RefPtr<DOMMatrix> fromFloat64Array(const std::vector<double>& array64, ExceptionState& es);
  static RefPtr<DOMMatrix> fromData(const MatrixData& data);

  void setA(double v) { data_.m[0] = v; }
  void setB(double v) { data_.m[1] = v; }
  void setC(double v) { data_.m[4] = v; }
  void setD(double v) { data_.m[5] = v; }
  void setE(double v) { data_.m[12] = v; }
  void setF(double v) { data_.m[13] = v; }
  void setM11(double v) { data_.m[0] = v; }
  void setM12(double v) { data_.m[1] = v; }
  void setM13(double v) { set3D(2, v); }
  void setM14(double v) { set3D(3, v); }
  void setM21(double v) { data_.m[4] = v; }
  void setM22(double v) { data_.m[5] = v; }
  void setM23(double v) { set3D(6, v); }
  void setM24(double v) { set3D(7, v); }
  void setM31(double v) { set3D(8, v); }
  void setM32(double v) { set3D(9, v); }
  void setM33(double v) { set3D(10, v, 1); }
  void setM34(double v) { set3D(11, v); }
  void setM41(double v) { data_.m[12] = v; }
  void setM42(double v) { data_.m[13] = v; }
  void setM43(double v) { set3D(14, v); }
  void setM44(double v) { set3D(15, v, 1); }

  // Mutable transformation methods (§6.5); each returns this.
  DOMMatrix* multiplySelf(const DOMMatrixInit& other, ExceptionState& es);
  DOMMatrix* preMultiplySelf(const DOMMatrixInit& other, ExceptionState& es);
  DOMMatrix* translateSelf(double tx = 0, double ty = 0, double tz = 0);
  DOMMatrix* scaleSelf(double scaleX = 1, std::optional<double> scaleY = std::nullopt, double scaleZ = 1, double originX = 0,
                       double originY = 0, double originZ = 0);
  DOMMatrix* scale3dSelf(double scale = 1, double originX = 0, double originY = 0, double originZ = 0);
  DOMMatrix* rotateSelf(double rotX = 0, std::optional<double> rotY = std::nullopt, std::optional<double> rotZ = std::nullopt);
  DOMMatrix* rotateFromVectorSelf(double x = 0, double y = 0);
  DOMMatrix* rotateAxisAngleSelf(double x = 0, double y = 0, double z = 0, double angle = 0);
  DOMMatrix* skewXSelf(double sx = 0);
  DOMMatrix* skewYSelf(double sy = 0);
  DOMMatrix* invertSelf();
  // [Exposed=Window] setMatrixValue(DOMString transformList).
  DOMMatrix* setMatrixValue(const String& transformList, ExceptionState& es);

 private:
  explicit DOMMatrix(const MatrixData& data) : DOMMatrixReadOnly(data) {}
  // Setting a 3D component to a non-default value clears is2D (§6.5).
  void set3D(int index, double v, double identityValue = 0) {
    data_.m[index] = v;
    if (v != identityValue) data_.is2D = false;
  }
};

}  // namespace web::dom
