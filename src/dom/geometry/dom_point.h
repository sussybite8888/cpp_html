// DOMPointReadOnly / DOMPoint (Geometry Interfaces 1 §2).
// Owner after wave 0: dom-geometry (wave-0 stubs in geometry_stubs.cpp).
#pragma once

#include "base/json.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"

namespace web::dom {

struct DOMMatrixInit;

struct DOMPointInit {
  double x = 0, y = 0, z = 0, w = 1;
};

class DOMPointReadOnly : public RefCounted<DOMPointReadOnly>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DOMPointReadOnly> create(double x = 0, double y = 0, double z = 0, double w = 1);
  static RefPtr<DOMPointReadOnly> fromPoint(const DOMPointInit& other);
  double x() const { return x_; }
  double y() const { return y_; }
  double z() const { return z_; }
  double w() const { return w_; }
  // Returns a new DOMPoint transformed by the matrix (§2.1).
  RefPtr<class DOMPoint> matrixTransform(const DOMMatrixInit& matrix, ExceptionState& es) const;
  JsonValue toJSON() const;
  DOMPointInit toInit() const { return {x_, y_, z_, w_}; }

 protected:
  DOMPointReadOnly(double x, double y, double z, double w) : x_(x), y_(y), z_(z), w_(w) {}
  double x_, y_, z_, w_;
};

class DOMPoint final : public DOMPointReadOnly {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DOMPoint> create(double x = 0, double y = 0, double z = 0, double w = 1);
  static RefPtr<DOMPoint> fromPoint(const DOMPointInit& other);
  void setX(double v) { x_ = v; }
  void setY(double v) { y_ = v; }
  void setZ(double v) { z_ = v; }
  void setW(double v) { w_ = v; }

 private:
  DOMPoint(double x, double y, double z, double w) : DOMPointReadOnly(x, y, z, w) {}
};

}  // namespace web::dom
