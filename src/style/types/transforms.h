// Computed transform values (CSS Transforms 1/2): TransformOperations (computed function lists with percentage
// translations kept), the individual translate / rotate / scale operations, transform-origin, and the matrix
// composition `T(origin) * translate * rotate * scale * transform * T(-origin)` (Transforms 2 §6). Owned by
// props-effects-animation; docs/design/style.md §2.2 (group types).
#pragma once

#include <array>
#include <memory>
#include <optional>
#include <vector>

#include "gfx/matrix.h"
#include "style/style_types.h"

namespace web::style {

struct ComputedValueContext;

// One transform function in canonical (primitive) form: translateX/Y/Z/3d are Translate, scaleX/Y/Z/3d Scale,
// rotateX/Y/Z/3d Rotate, skewX/Y Skew (Transforms 1 §13: skewY(b) is skew(0, b)), matrix() Matrix.
struct TransformOperation {
  enum class Type : uint8_t { Translate, Scale, Rotate, Skew, Matrix, Perspective };
  Type type = Type::Translate;
  Length x, y;                                  // Translate: the x and y offsets (px, %, calc)
  double v[4] = {0, 0, 0, 0};                   // Translate: z px in v[0]; Scale: sx sy sz; Rotate: axis xyz + angle
                                                // (degrees) in v[3]; Skew: ax ay degrees; Perspective: depth px (0 = none)
  std::shared_ptr<const std::array<double, 16>> matrix;   // Matrix: column-major 4x4 (matrix() is its 2D embedding)
  bool is3D = false;                            // matrix3d(), a 3D translate/scale/rotate, perspective()
  bool operator==(const TransformOperation&) const;
  // The computed function as Chrome lists it (translate(), scale(), rotate()/rotate3d(), skew(), matrix(), perspective()).
  RefPtr<const css::CSSValue> toCSSValue(const ComputedValueContext&) const;

  static TransformOperation translate(Length x, Length y, double z = 0);
  static TransformOperation scale(double sx, double sy, double sz = 1);
  static TransformOperation rotate(double ax, double ay, double az, double degrees);
  static TransformOperation skew(double ax, double ay);
  static TransformOperation perspective(double depthPx);
  static TransformOperation matrix4(const std::array<double, 16>&, bool is3D);
  bool hasPercent() const { return type == Type::Translate && (x.hasPercent() || y.hasPercent()); }
  // The matrix of this operation for a reference box of the given size (percentages of translations resolve here).
  gfx::Transform toMatrix(double boxWidth, double boxHeight) const;
};

// A shared immutable list; copies are O(1). `none` is the empty list.
class TransformOperations {
 public:
  TransformOperations() = default;
  explicit TransformOperations(std::vector<TransformOperation> ops, RefPtr<const css::CSSValue> computed = nullptr);
  // The wave-0 spelling of this field was a StyleValueRef holding the computed function list (layout's
  // geometry_mapper.cpp and the layout / paint tests still build and read it that way): construct from one, and read
  // it back with get() / isKeyword(). Contract change request: layout and paint read the typed operations instead.
  TransformOperations(const StyleValueRef& computed);   // implicit, see above
  // Typed operations of a computed `transform` value (lengths in px, angles in degrees, calc() already simplified).
  static TransformOperations fromComputedValue(const css::CSSValue&, bool& ok);
  bool empty() const { return !ops_ || ops_->empty(); }
  size_t size() const { return ops_ ? ops_->size() : 0; }
  const std::vector<TransformOperation>& operations() const;
  const css::CSSValue* get() const;   // the computed function list; null for `none`
  bool isKeyword(css::Keyword k) const { return k == css::Keyword::None && empty(); }
  bool has3D() const;
  bool hasPercent() const;
  gfx::Transform toMatrix(double boxWidth, double boxHeight) const;   // the product, first function outermost
  bool operator==(const TransformOperations& o) const;
  RefPtr<const css::CSSValue> toCSSValue(const ComputedValueContext&) const;   // `none` or the space-separated list

 private:
  std::shared_ptr<const std::vector<TransformOperation>> ops_;
  mutable RefPtr<const css::CSSValue> value_;   // the computed list, built on demand
};

struct TransformOrigin {
  Length x = Length::percent(50), y = Length::percent(50);
  float z = 0;
  bool operator==(const TransformOrigin&) const = default;
};

// CSS Transforms 2 §6: the full transform of a box with the individual transform properties (`translate`, `rotate`,
// `scale`, then `transform`) applied about `origin` (resolved against the reference box). Identity when nothing
// transforms.
gfx::Transform computeTransform(const TransformOperations& transform, const std::optional<TransformOperation>& translate,
                                const std::optional<TransformOperation>& rotate,
                                const std::optional<TransformOperation>& scale, const TransformOrigin& origin,
                                double boxWidth, double boxHeight);

// CSSOM §9 resolved value of `transform`: `matrix(a, b, c, d, e, f)` for a 2D matrix, `matrix3d(...)` otherwise, with
// numbers in Chrome's 6 significant digits.
RefPtr<const css::CSSValue> matrixCSSValue(const gfx::Transform&);

}  // namespace web::style

namespace web::dom {
struct MatrixData;
}

namespace web::style {

// Geometry Interfaces 1 "parse a string into an abstract matrix" (§6, DOMMatrix), the parser behind DOMMatrix(string),
// WebKitCSSMatrix(string) and setMatrixValue(): false (the caller throws SyntaxError) on a value that is not a
// <transform-list> or `none`, or that has a length needing context (relative units, translate percentages).
bool parseTransformListToMatrix(const String& transformList, dom::MatrixData& out);
// Installs it into dom (dom::setTransformListParser); called by browser::initializeEngine().
void installTransformListParser();

}  // namespace web::style
