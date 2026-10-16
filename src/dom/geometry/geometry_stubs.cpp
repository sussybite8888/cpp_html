// Geometry Interfaces 1 (DOMPoint, DOMRect, DOMQuad, DOMMatrix).
// Owner: dom-geometry. Wave-0 stubs by w0-existing: constructors, accessors,
// DOMRect edges, DOMQuad bounds and the init/array conversions are real; the
// matrix operations return unmodified copies until dom-geometry lands.
#include <algorithm>
#include <cmath>

#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_point.h"
#include "dom/geometry/dom_quad.h"
#include "dom/geometry/dom_rect.h"

namespace web::dom {

// --- DOMPoint ------------------------------------------------------------------------------

RefPtr<DOMPointReadOnly> DOMPointReadOnly::create(double x, double y, double z, double w) {
  return adoptRef(new DOMPointReadOnly(x, y, z, w));
}
RefPtr<DOMPointReadOnly> DOMPointReadOnly::fromPoint(const DOMPointInit& o) { return create(o.x, o.y, o.z, o.w); }
RefPtr<DOMPoint> DOMPointReadOnly::matrixTransform(const DOMMatrixInit&, ExceptionState&) const {
  return DOMPoint::create(x_, y_, z_, w_);
}
JsonValue DOMPointReadOnly::toJSON() const {
  JsonValue::Object o;
  o.emplace_back("x", JsonValue(x_));
  o.emplace_back("y", JsonValue(y_));
  o.emplace_back("z", JsonValue(z_));
  o.emplace_back("w", JsonValue(w_));
  return JsonValue(std::move(o));
}
RefPtr<DOMPoint> DOMPoint::create(double x, double y, double z, double w) { return adoptRef(new DOMPoint(x, y, z, w)); }
RefPtr<DOMPoint> DOMPoint::fromPoint(const DOMPointInit& o) { return create(o.x, o.y, o.z, o.w); }

// --- DOMRect -------------------------------------------------------------------------------

namespace {
// §4: "minimum/maximum" of the two edges; NaN in either argument gives NaN.
double nanSafeMin(double a, double b) { return std::isnan(a) || std::isnan(b) ? NAN : std::min(a, b); }
double nanSafeMax(double a, double b) { return std::isnan(a) || std::isnan(b) ? NAN : std::max(a, b); }
}  // namespace

RefPtr<DOMRectReadOnly> DOMRectReadOnly::create(double x, double y, double w, double h) { return adoptRef(new DOMRectReadOnly(x, y, w, h)); }
RefPtr<DOMRectReadOnly> DOMRectReadOnly::fromRect(const DOMRectInit& o) { return create(o.x, o.y, o.width, o.height); }
double DOMRectReadOnly::top() const { return nanSafeMin(y_, y_ + height_); }
double DOMRectReadOnly::right() const { return nanSafeMax(x_, x_ + width_); }
double DOMRectReadOnly::bottom() const { return nanSafeMax(y_, y_ + height_); }
double DOMRectReadOnly::left() const { return nanSafeMin(x_, x_ + width_); }
JsonValue DOMRectReadOnly::toJSON() const {
  JsonValue::Object o;
  for (auto [k, v] : {std::pair<const char*, double>{"x", x_}, {"y", y_}, {"width", width_}, {"height", height_}, {"top", top()},
                      {"right", right()}, {"bottom", bottom()}, {"left", left()}})
    o.emplace_back(k, JsonValue(v));
  return JsonValue(std::move(o));
}
RefPtr<DOMRect> DOMRect::create(double x, double y, double w, double h) { return adoptRef(new DOMRect(x, y, w, h)); }
RefPtr<DOMRect> DOMRect::fromRect(const DOMRectInit& o) { return create(o.x, o.y, o.width, o.height); }
RefPtr<DOMRectList> DOMRectList::create(std::vector<RefPtr<DOMRect>> rects) { return adoptRef(new DOMRectList(std::move(rects))); }

// --- DOMQuad -------------------------------------------------------------------------------

RefPtr<DOMQuad> DOMQuad::create(const DOMPointInit& p1, const DOMPointInit& p2, const DOMPointInit& p3, const DOMPointInit& p4) {
  return adoptRef(new DOMQuad(DOMPoint::fromPoint(p1), DOMPoint::fromPoint(p2), DOMPoint::fromPoint(p3), DOMPoint::fromPoint(p4)));
}
RefPtr<DOMQuad> DOMQuad::fromRect(const DOMRectInit& r) {
  // §5.1 "create a DOMQuad from a DOMRectInit dictionary".
  return create({r.x, r.y, 0, 1}, {r.x + r.width, r.y, 0, 1}, {r.x + r.width, r.y + r.height, 0, 1}, {r.x, r.y + r.height, 0, 1});
}
RefPtr<DOMQuad> DOMQuad::fromQuad(const DOMQuadInit& q) { return create(q.p1, q.p2, q.p3, q.p4); }
RefPtr<DOMRect> DOMQuad::getBounds() const {
  // §5.2 getBounds(): NaN-propagating min/max over the four points.
  double left = nanSafeMin(nanSafeMin(p1_->x(), p2_->x()), nanSafeMin(p3_->x(), p4_->x()));
  double top = nanSafeMin(nanSafeMin(p1_->y(), p2_->y()), nanSafeMin(p3_->y(), p4_->y()));
  double right = nanSafeMax(nanSafeMax(p1_->x(), p2_->x()), nanSafeMax(p3_->x(), p4_->x()));
  double bottom = nanSafeMax(nanSafeMax(p1_->y(), p2_->y()), nanSafeMax(p3_->y(), p4_->y()));
  return DOMRect::create(left, top, right - left, bottom - top);
}
JsonValue DOMQuad::toJSON() const {
  JsonValue::Object o;
  o.emplace_back("p1", p1_->toJSON());
  o.emplace_back("p2", p2_->toJSON());
  o.emplace_back("p3", p3_->toJSON());
  o.emplace_back("p4", p4_->toJSON());
  return JsonValue(std::move(o));
}

// --- DOMMatrix -----------------------------------------------------------------------------

namespace {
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
}  // namespace

void setTransformListParser(TransformListParser parser) { g_transformListParser = parser; }
TransformListParser transformListParser() { return g_transformListParser; }

RefPtr<DOMMatrixReadOnly> DOMMatrixReadOnly::create(ExecutionContext&, const std::optional<InitValue>& init, ExceptionState& es) {
  MatrixData data;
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

RefPtr<DOMMatrix> DOMMatrixReadOnly::translate(double, double, double) const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::scale(double, std::optional<double>, double, double, double, double) const {
  return DOMMatrix::fromData(data_);
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::scaleNonUniform(double, double) const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::scale3d(double, double, double, double) const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::rotate(double, std::optional<double>, std::optional<double>) const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::rotateFromVector(double, double) const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::rotateAxisAngle(double, double, double, double) const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::skewX(double) const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::skewY(double) const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::multiply(const DOMMatrixInit& other, ExceptionState& es) const {
  MatrixData unused;
  if (!dataFromInit(other, unused, es)) return nullptr;
  return DOMMatrix::fromData(data_);
}
RefPtr<DOMMatrix> DOMMatrixReadOnly::flipX() const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::flipY() const { return DOMMatrix::fromData(data_); }
RefPtr<DOMMatrix> DOMMatrixReadOnly::inverse() const { return DOMMatrix::fromData(data_); }
RefPtr<DOMPoint> DOMMatrixReadOnly::transformPoint(const DOMPointInit& p) const { return DOMPoint::fromPoint(p); }
std::vector<float> DOMMatrixReadOnly::toFloat32Array() const { return std::vector<float>(data_.m, data_.m + 16); }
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
  for (double v : data_.m)
    if (!std::isfinite(v)) {
      es.throwDOMException(DOMExceptionCode::InvalidStateError, "Matrix contains non-finite values.");
      return String();
    }
  StringBuilder sb;
  if (is2D()) {
    sb.append("matrix(");
    const double values[6] = {a(), b(), c(), d(), e(), f()};
    for (int i = 0; i < 6; ++i) {
      if (i) sb.append(", ");
      sb.append(String::number(values[i]));
    }
  } else {
    sb.append("matrix3d(");
    for (int i = 0; i < 16; ++i) {
      if (i) sb.append(", ");
      sb.append(String::number(data_.m[i]));
    }
  }
  sb.append(")");
  return sb.releaseString();
}

RefPtr<DOMMatrix> DOMMatrix::create(ExecutionContext&, const std::optional<InitValue>& init, ExceptionState& es) {
  MatrixData data;
  if (!dataFromValue(init, data, es)) return nullptr;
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

DOMMatrix* DOMMatrix::multiplySelf(const DOMMatrixInit& other, ExceptionState& es) {
  MatrixData unused;
  return dataFromInit(other, unused, es) ? this : nullptr;
}
DOMMatrix* DOMMatrix::preMultiplySelf(const DOMMatrixInit& other, ExceptionState& es) {
  MatrixData unused;
  return dataFromInit(other, unused, es) ? this : nullptr;
}
DOMMatrix* DOMMatrix::translateSelf(double, double, double) { return this; }
DOMMatrix* DOMMatrix::scaleSelf(double, std::optional<double>, double, double, double, double) { return this; }
DOMMatrix* DOMMatrix::scale3dSelf(double, double, double, double) { return this; }
DOMMatrix* DOMMatrix::rotateSelf(double, std::optional<double>, std::optional<double>) { return this; }
DOMMatrix* DOMMatrix::rotateFromVectorSelf(double, double) { return this; }
DOMMatrix* DOMMatrix::rotateAxisAngleSelf(double, double, double, double) { return this; }
DOMMatrix* DOMMatrix::skewXSelf(double) { return this; }
DOMMatrix* DOMMatrix::skewYSelf(double) { return this; }
DOMMatrix* DOMMatrix::invertSelf() { return this; }
DOMMatrix* DOMMatrix::setMatrixValue(const String& transformList, ExceptionState& es) {
  MatrixData data;
  if (!dataFromValue(DOMMatrixReadOnly::InitValue(transformList), data, es)) return nullptr;
  data_ = data;
  return this;
}

}  // namespace web::dom
