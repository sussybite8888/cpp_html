// DOMMatrixReadOnly / DOMMatrix (Geometry Interfaces 1 §6, CSS Transforms 2 §"Mathematical Description of
// Transform Functions"). Matrices are stored column-major as m11, m12, ..., m44 (mIJ is column I, row J), so
// a=m11 b=m12 c=m21 d=m22 e=m41 f=m42 and "post-multiply by B" is this = this x B.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dom/execution_context.h"
#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_point.h"

namespace web::dom {

namespace {
using M = MatrixData;

double radians(double degrees) { return degrees * (M_PI / 180.0); }

// C = A x B for column-vector 4x4 matrices in column-major storage.
void multiply4(const double* a, const double* b, double* out) {
  double r[16];
  for (int col = 0; col < 4; ++col)
    for (int row = 0; row < 4; ++row) {
      double s = 0;
      for (int k = 0; k < 4; ++k) s += a[k * 4 + row] * b[col * 4 + k];
      r[col * 4 + row] = s;
    }
  std::copy(r, r + 16, out);
}

// Post-multiplies (this = this x b). When both operands are 2D only the six 2D entries are computed, so the
// 3D entries stay exactly the identity (no 0 * Infinity = NaN pollution), as Chrome's 2D fast path does.
// `b2D` false makes the result 3D (§6.5 "set is2D to false").
void postMultiply(M& self, const double* b, bool b2D) {
  if (self.is2D && b2D) {
    const double* a = self.m;
    double r[6] = {a[0] * b[0] + a[4] * b[1], a[1] * b[0] + a[5] * b[1], a[0] * b[4] + a[4] * b[5],
                   a[1] * b[4] + a[5] * b[5], a[0] * b[12] + a[4] * b[13] + a[12], a[1] * b[12] + a[5] * b[13] + a[13]};
    self.m[0] = r[0], self.m[1] = r[1], self.m[4] = r[2], self.m[5] = r[3], self.m[12] = r[4], self.m[13] = r[5];
    return;
  }
  multiply4(self.m, b, self.m);
  self.is2D = false;
}

void preMultiply(M& self, const double* b, bool b2D) {
  if (self.is2D && b2D) {
    M o;
    std::copy(b, b + 16, o.m);
    postMultiply(o, self.m, true);
    std::copy(o.m, o.m + 16, self.m);
    return;
  }
  multiply4(b, self.m, self.m);
  self.is2D = false;
}

struct Mat {
  double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

// §6.5 translateSelf(): post-multiply a translation; a non-zero tz makes the matrix 3D.
void translateBy(M& self, double tx, double ty, double tz) {
  Mat t;
  t.m[12] = tx, t.m[13] = ty, t.m[14] = tz;
  postMultiply(self, t.m, tz == 0);
}

void scaleBy(M& self, double sx, double sy, double sz) {
  Mat s;
  s.m[0] = sx, s.m[5] = sy, s.m[10] = sz;
  postMultiply(self, s.m, sz == 1);
}

// Rotation about the axis (x, y, z) by `degrees` (CSS Transforms 2, rotate3d()). The three principal axes use
// cos/sin directly (as Blink does: rotate(90) has a = 6.12323e-17); a zero vector rotates nothing.
void rotateAxis(M& self, double x, double y, double z, double degrees) {
  double len = std::sqrt(x * x + y * y + z * z);
  if (len == 0 || !std::isfinite(len)) return;
  double ax = x / len, ay = y / len, az = z / len;
  double rad = radians(degrees);
  Mat r;
  bool is2D = ax == 0 && ay == 0;
  if (ax == 0 && ay == 0) {
    double s = std::sin(rad) * az, c = std::cos(rad);  // az is +-1
    r.m[0] = c, r.m[1] = s, r.m[4] = -s, r.m[5] = c;
  } else if (ax == 0 && az == 0) {
    double s = std::sin(rad) * ay, c = std::cos(rad);
    r.m[0] = c, r.m[2] = -s, r.m[8] = s, r.m[10] = c;
  } else if (ay == 0 && az == 0) {
    double s = std::sin(rad) * ax, c = std::cos(rad);
    r.m[5] = c, r.m[6] = s, r.m[9] = -s, r.m[10] = c;
  } else {
    double sc = std::sin(rad / 2) * std::cos(rad / 2), sq = std::sin(rad / 2) * std::sin(rad / 2);
    r.m[0] = 1 - 2 * (ay * ay + az * az) * sq;
    r.m[1] = 2 * (ax * ay * sq + az * sc);
    r.m[2] = 2 * (ax * az * sq - ay * sc);
    r.m[4] = 2 * (ax * ay * sq - az * sc);
    r.m[5] = 1 - 2 * (ax * ax + az * az) * sq;
    r.m[6] = 2 * (ay * az * sq + ax * sc);
    r.m[8] = 2 * (ax * az * sq + ay * sc);
    r.m[9] = 2 * (ay * az * sq - ax * sc);
    r.m[10] = 1 - 2 * (ax * ax + ay * ay) * sq;
  }
  postMultiply(self, r.m, is2D);
}

// Returns false (and leaves `m` alone) when the matrix is not invertible.
bool invert(const M& in, M& out) {
  for (double v : in.m)
    if (!std::isfinite(v)) return false;
  out = in;
  if (in.is2D) {
    const double a = in.m[0], b = in.m[1], c = in.m[4], d = in.m[5], e = in.m[12], f = in.m[13];
    double det = a * d - b * c;
    if (det == 0 || !std::isfinite(det)) return false;
    double r[6] = {d / det, -b / det, -c / det, a / det, (c * f - d * e) / det, (b * e - a * f) / det};
    for (double v : r)
      if (!std::isfinite(v)) return false;
    out.m[0] = r[0], out.m[1] = r[1], out.m[4] = r[2], out.m[5] = r[3], out.m[12] = r[4], out.m[13] = r[5];
    return true;
  }
  // General 4x4 inverse by cofactors (the transpose of a column-major layout inverts to the same layout).
  const double* m = in.m;
  double inv[16];
  inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
  inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
  inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
  inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
  inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
  inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
  inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
  inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
  inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
  inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
  inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
  inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
  inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
  inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
  inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
  inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
  double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
  if (det == 0 || !std::isfinite(det)) return false;
  for (int i = 0; i < 16; ++i) {
    out.m[i] = inv[i] / det;
    if (!std::isfinite(out.m[i])) return false;
  }
  return true;
}

// Chrome serializes matrix() numbers with 6 significant digits ("6.12323e-17", "1.23457e+08"); -0 prints "0".
String formatNumber(double v) {
  if (v == 0) return String("0");
  char buf[40];
  std::snprintf(buf, sizeof buf, "%.6g", v);
  return String(buf);
}

TransformListParser g_transformListParser = nullptr;

// §6.1 "create a DOMMatrix from a 2D/3D sequence".
bool dataFromSequence(const std::vector<double>& seq, MatrixData& out, ExceptionState& es) {
  if (seq.size() == 6) {
    out = MatrixData{};
    out.m[0] = seq[0];
    out.m[1] = seq[1];
    out.m[4] = seq[2];
    out.m[5] = seq[3];
    out.m[12] = seq[4];
    out.m[13] = seq[5];
    out.is2D = true;
    return true;
  }
  if (seq.size() == 16) {
    std::copy(seq.begin(), seq.end(), out.m);
    out.is2D = false;
    return true;
  }
  es.throwTypeError("The sequence must contain 6 elements for a 2D matrix or 16 elements for a 3D matrix.");
  return false;
}

// §6.2 "validate and fixup (2D)" plus the 3D fields.
bool dataFromInit(const DOMMatrixInit& init, MatrixData& out, ExceptionState& es) {
  auto pick = [&](const std::optional<double>& alias, const std::optional<double>& full, double fallback, const char* names) -> std::optional<double> {
    if (alias && full && !(*alias == *full || (std::isnan(*alias) && std::isnan(*full)))) {
      es.throwTypeError(String("Property mismatch on matrix initialization: ") + names);
      return std::nullopt;
    }
    return full ? *full : alias ? *alias : fallback;
  };
  auto m11 = pick(init.a, init.m11, 1, "a/m11");
  auto m12 = pick(init.b, init.m12, 0, "b/m12");
  auto m21 = pick(init.c, init.m21, 0, "c/m21");
  auto m22 = pick(init.d, init.m22, 1, "d/m22");
  auto m41 = pick(init.e, init.m41, 0, "e/m41");
  auto m42 = pick(init.f, init.m42, 0, "f/m42");
  if (es.hadException()) return false;
  bool has3D = init.m13 != 0 || init.m14 != 0 || init.m23 != 0 || init.m24 != 0 || init.m31 != 0 || init.m32 != 0 || init.m33 != 1 ||
               init.m34 != 0 || init.m43 != 0 || init.m44 != 1;
  if (init.is2D && *init.is2D && has3D) {
    es.throwTypeError("The is2D member is set to true but the input matrix is a 3d matrix.");
    return false;
  }
  double values[16] = {*m11, *m12, init.m13, init.m14, *m21, *m22, init.m23, init.m24,
                       init.m31, init.m32, init.m33, init.m34, *m41, *m42, init.m43, init.m44};
  std::copy(values, values + 16, out.m);
  out.is2D = init.is2D ? *init.is2D : !has3D;
  return true;
}

bool dataFromValue(const std::optional<DOMMatrixReadOnly::InitValue>& init, MatrixData& out, ExceptionState& es) {
  out = MatrixData{};
  if (!init) return true;
  if (const auto* seq = std::get_if<std::vector<double>>(&*init)) return dataFromSequence(*seq, out, es);
  const String& text = std::get<String>(*init);
  if (!g_transformListParser || !g_transformListParser(text, out)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "Failed to parse '" + text + "'.");
    return false;
  }
  return true;
}

// §6.1 constructor step 2: a string init is only allowed when the current global is a Window.
bool checkStringAllowed(ExecutionContext& context, const std::optional<DOMMatrixReadOnly::InitValue>& init, ExceptionState& es) {
  if (init && std::holds_alternative<String>(*init) && !context.isWindowContext()) {
    es.throwTypeError("Failed to construct 'DOMMatrix': Cannot parse a transform list outside a Window context.");
    return false;
  }
  return true;
}
}  // namespace

void setTransformListParser(TransformListParser parser) { g_transformListParser = parser; }
TransformListParser transformListParser() { return g_transformListParser; }

RefPtr<DOMMatrixReadOnly> DOMMatrixReadOnly::create(ExecutionContext& context, const std::optional<InitValue>& init, ExceptionState& es) {
  MatrixData data;
  if (!checkStringAllowed(context, init, es)) return nullptr;
  if (!dataFromValue(init, data, es)) return nullptr;
  return fromData(data);
}
RefPtr<DOMMatrixReadOnly> DOMMatrixReadOnly::fromMatrix(const DOMMatrixInit& other, ExceptionState& es) {
  MatrixData data;
  if (!dataFromInit(other, data, es)) return nullptr;
  return fromData(data);
}
RefPtr<DOMMatrixReadOnly> DOMMatrixReadOnly::fromFloat32Array(const std::vector<float>& a, ExceptionState& es) {
  MatrixData data;
  if (!dataFromSequence(std::vector<double>(a.begin(), a.end()), data, es)) return nullptr;
  return fromData(data);
}
RefPtr<DOMMatrixReadOnly> DOMMatrixReadOnly::fromFloat64Array(const std::vector<double>& a, ExceptionState& es) {
  MatrixData data;
  if (!dataFromSequence(a, data, es)) return nullptr;
  return fromData(data);
}
RefPtr<DOMMatrixReadOnly> DOMMatrixReadOnly::fromData(const MatrixData& data) { return adoptRef(new DOMMatrixReadOnly(data)); }


bool DOMMatrixReadOnly::isIdentity() const {
  static const MatrixData identity;
  return std::equal(data_.m, data_.m + 16, identity.m);
}

// --- DOMMatrix mutable methods (§6.5) ------------------------------------------------------

DOMMatrix* DOMMatrix::multiplySelf(const DOMMatrixInit& other, ExceptionState& es) {
  MatrixData o;
  if (!dataFromInit(other, o, es)) return nullptr;  // validate and fixup throws TypeError
  postMultiply(data_, o.m, o.is2D);
  return this;
}
DOMMatrix* DOMMatrix::preMultiplySelf(const DOMMatrixInit& other, ExceptionState& es) {
  MatrixData o;
  if (!dataFromInit(other, o, es)) return nullptr;
  preMultiply(data_, o.m, o.is2D);
  return this;
}
DOMMatrix* DOMMatrix::translateSelf(double tx, double ty, double tz) {
  translateBy(data_, tx, ty, tz);
  return this;
}
DOMMatrix* DOMMatrix::scaleSelf(double scaleX, std::optional<double> scaleY, double scaleZ, double originX, double originY, double originZ) {
  // §6.5 scaleSelf(): translate to the origin, scale (scaleY defaults to scaleX), translate back.
  translateBy(data_, originX, originY, originZ);
  scaleBy(data_, scaleX, scaleY ? *scaleY : scaleX, scaleZ);
  translateBy(data_, -originX, -originY, -originZ);
  return this;
}
DOMMatrix* DOMMatrix::scale3dSelf(double scale, double originX, double originY, double originZ) {
  translateBy(data_, originX, originY, originZ);
  scaleBy(data_, scale, scale, scale);
  translateBy(data_, -originX, -originY, -originZ);
  return this;
}
DOMMatrix* DOMMatrix::rotateSelf(double rotX, std::optional<double> rotY, std::optional<double> rotZ) {
  // §6.5 rotateSelf(): a lone angle rotates about Z.
  if (!rotY && !rotZ) {
    rotZ = rotX;
    rotX = 0;
    rotY = 0;
  }
  double y = rotY ? *rotY : 0, z = rotZ ? *rotZ : 0;
  if (z != 0) rotateAxis(data_, 0, 0, 1, z);
  if (y != 0) rotateAxis(data_, 0, 1, 0, y);
  if (rotX != 0) rotateAxis(data_, 1, 0, 0, rotX);
  return this;
}
DOMMatrix* DOMMatrix::rotateFromVectorSelf(double x, double y) {
  // §6.5 rotateFromVectorSelf(): rotZ = atan2(y, x) in degrees, 0 when both are zero.
  double rotZ = (x == 0 && y == 0) ? 0 : std::atan2(y, x) * 180.0 / M_PI;
  if (rotZ != 0) rotateAxis(data_, 0, 0, 1, rotZ);
  return this;
}
DOMMatrix* DOMMatrix::rotateAxisAngleSelf(double x, double y, double z, double angle) {
  rotateAxis(data_, x, y, z, angle);
  return this;
}
DOMMatrix* DOMMatrix::skewXSelf(double sx) {
  Mat k;
  k.m[4] = std::tan(radians(sx));
  postMultiply(data_, k.m, true);
  return this;
}
DOMMatrix* DOMMatrix::skewYSelf(double sy) {
  Mat k;
  k.m[1] = std::tan(radians(sy));
  postMultiply(data_, k.m, true);
  return this;
}
DOMMatrix* DOMMatrix::invertSelf() {
  // §6.5 invertSelf(): a non-invertible matrix becomes all NaN and 3D.
  MatrixData out;
  if (invert(data_, out)) {
    data_ = out;
  } else {
    std::fill(data_.m, data_.m + 16, std::nan(""));
    data_.is2D = false;
  }
  return this;
}
DOMMatrix* DOMMatrix::setMatrixValue(const String& transformList, ExceptionState& es) {
  MatrixData data;
  if (!dataFromValue(DOMMatrixReadOnly::InitValue(transformList), data, es)) return nullptr;
  data_ = data;
  return this;
}

// --- DOMMatrixReadOnly immutable methods (§6.4) ---------------------------------------------

RefPtr<DOMMatrix> DOMMatrixReadOnly::translate(double tx, double ty, double tz) const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  r->translateSelf(tx, ty, tz);
  return r;
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::scale(double sx, std::optional<double> sy, double sz, double ox, double oy, double oz) const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  r->scaleSelf(sx, sy, sz, ox, oy, oz);
  return r;
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::scaleNonUniform(double sx, double sy) const { return scale(sx, sy, 1, 0, 0, 0); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::scale3d(double s, double ox, double oy, double oz) const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  r->scale3dSelf(s, ox, oy, oz);
  return r;
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::rotate(double rx, std::optional<double> ry, std::optional<double> rz) const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  r->rotateSelf(rx, ry, rz);
  return r;
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::rotateFromVector(double x, double y) const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  r->rotateFromVectorSelf(x, y);
  return r;
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::rotateAxisAngle(double x, double y, double z, double angle) const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  r->rotateAxisAngleSelf(x, y, z, angle);
  return r;
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::skewX(double sx) const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  r->skewXSelf(sx);
  return r;
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::skewY(double sy) const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  r->skewYSelf(sy);
  return r;
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::multiply(const DOMMatrixInit& other, ExceptionState& es) const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  return r->multiplySelf(other, es) ? r : nullptr;
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::flipX() const {
  // §6.4 flipX(): post-multiply matrix(-1, 0, 0, 1, 0, 0).
  MatrixData r = data_;
  Mat f;
  f.m[0] = -1;
  postMultiply(r, f.m, true);
  return DOMMatrix::fromData(r);
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::flipY() const {
  MatrixData r = data_;
  Mat f;
  f.m[5] = -1;
  postMultiply(r, f.m, true);
  return DOMMatrix::fromData(r);
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::inverse() const {
  RefPtr<DOMMatrix> r = DOMMatrix::fromData(data_);
  r->invertSelf();
  return r;
}
RefPtr<DOMPoint> DOMMatrixReadOnly::transformPoint(const DOMPointInit& p) const {
  // §6.4 transformPoint(): multiply the column vector (x, y, z, w) by the matrix.
  const double v[4] = {p.x, p.y, p.z, p.w};
  double out[4];
  for (int row = 0; row < 4; ++row) {
    double s = 0;
    for (int col = 0; col < 4; ++col) s += data_.m[col * 4 + row] * v[col];
    out[row] = s;
  }
  return DOMPoint::create(out[0], out[1], out[2], out[3]);
}
std::vector<float> DOMMatrixReadOnly::toFloat32Array() const {
  std::vector<float> r(16);
  for (int i = 0; i < 16; ++i) r[i] = static_cast<float>(data_.m[i]);
  return r;
}
std::vector<double> DOMMatrixReadOnly::toFloat64Array() const { return std::vector<double>(data_.m, data_.m + 16); }
JsonValue DOMMatrixReadOnly::toJSON() const {
  static const char* const kNames[16] = {"m11", "m12", "m13", "m14", "m21", "m22", "m23", "m24",
                                         "m31", "m32", "m33", "m34", "m41", "m42", "m43", "m44"};
  JsonValue::Object o;
  for (auto [k, v] : {std::pair<const char*, double>{"a", a()}, {"b", b()}, {"c", c()}, {"d", d()}, {"e", e()}, {"f", f()}})
    o.emplace_back(k, JsonValue(v));
  for (int i = 0; i < 16; ++i) o.emplace_back(kNames[i], JsonValue(data_.m[i]));
  o.emplace_back("is2D", JsonValue(is2D()));
  o.emplace_back("isIdentity", JsonValue(isIdentity()));
  return JsonValue(std::move(o));
}
String DOMMatrixReadOnly::toString(ExceptionState& es) const {
  // §6.4 stringification: InvalidStateError if any value is non-finite; matrix() for 2D, else matrix3d().
  for (double v : data_.m)
    if (!std::isfinite(v)) {
      es.throwDOMException(DOMExceptionCode::InvalidStateError, "Matrix contains non-finite values.");
      return String();
    }
  StringBuilder sb;
  static const int k2D[6] = {0, 1, 4, 5, 12, 13};
  if (is2D()) {
    sb.append("matrix(");
    for (int i = 0; i < 6; ++i) {
      if (i) sb.append(", ");
      sb.append(formatNumber(data_.m[k2D[i]]));
    }
  } else {
    sb.append("matrix3d(");
    for (int i = 0; i < 16; ++i) {
      if (i) sb.append(", ");
      sb.append(formatNumber(data_.m[i]));
    }
  }
  sb.append(")");
  return sb.releaseString();
}

RefPtr<DOMMatrix> DOMMatrix::create(ExecutionContext& context, const std::optional<InitValue>& init, ExceptionState& es) {
  MatrixData data;
  if (!checkStringAllowed(context, init, es) || !dataFromValue(init, data, es)) return nullptr;
  return fromData(data);
}
RefPtr<DOMMatrix> DOMMatrix::fromMatrix(const DOMMatrixInit& other, ExceptionState& es) {
  MatrixData data;
  if (!dataFromInit(other, data, es)) return nullptr;
  return fromData(data);
}
RefPtr<DOMMatrix> DOMMatrix::fromFloat32Array(const std::vector<float>& a, ExceptionState& es) {
  MatrixData data;
  if (!dataFromSequence(std::vector<double>(a.begin(), a.end()), data, es)) return nullptr;
  return fromData(data);
}
RefPtr<DOMMatrix> DOMMatrix::fromFloat64Array(const std::vector<double>& a, ExceptionState& es) {
  MatrixData data;
  if (!dataFromSequence(a, data, es)) return nullptr;
  return fromData(data);
}
RefPtr<DOMMatrix> DOMMatrix::fromData(const MatrixData& data) { return adoptRef(new DOMMatrix(data)); }

}  // namespace web::dom
