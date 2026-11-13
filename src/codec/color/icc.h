// ICC profile reader (ICC.1:2010-12 "v4.3" and ICC.1:2001-04 "v2.4" profile format specifications) for image color
// management. Reads the subset skcms (Chrome's color engine) consumes, written from the specifications:
//   - matrix/TRC RGB profiles (rXYZ/gXYZ/bXYZ + rTRC/gTRC/bTRC) and Gray TRC profiles;
//   - A2B0 / A2B1 lookup-table profiles (lut8 'mft1', lut16 'mft2', lutAToB 'mAB ') for RGB, Gray and CMYK sources,
//     with PCS XYZ or Lab;
//   - tone curves: 'curv' (identity, gamma, sampled) and 'para' (parametric function types 0-4).
// A profile is untrusted input: every size and offset is bounds-checked, table sizes are capped, and anything
// malformed or unsupported makes parseIcc return nullopt (the image is then decoded as if untagged, like Chrome).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "base/bytes.h"

namespace web::codec::color {

// ICC parametric curve in skcms' seven-parameter form:
//   y = c*x + f                 for x <  d
//   y = (a*x + b)^g + e         for x >= d
struct TransferFunction {
  float g = 1, a = 1, b = 0, c = 0, d = 0, e = 0, f = 0;
};

// A one-dimensional tone curve on [0, 1].
struct Curve {
  enum class Kind : uint8_t { Identity, Parametric, Table };
  Kind kind = Kind::Identity;
  TransferFunction tf;
  std::vector<float> table;  // Kind::Table: at least two samples in [0, 1], evenly spaced

  static Curve gamma(float g);
  static Curve parametric(const TransferFunction& tf);
  float eval(float x) const;  // x is clamped to [0, 1]; the result is clamped to [0, 1]
};

enum class Space : uint8_t { Gray, Rgb, Cmyk, Other };

// Device -> PCS lookup (A2B tag). Stage order follows lutAToBType: A curves, CLUT, M curves, matrix, B curves.
struct A2B {
  enum class Pcs : uint8_t { Xyz, LabLegacy16, LabV4 };  // LabLegacy16: lut16Type's 16-bit Lab encoding (ICC.1 10.10)
  int inChannels = 0;  // 1..4; outputs are always 3 PCS channels
  Pcs pcs = Pcs::Xyz;
  std::vector<Curve> a;  // inChannels curves or none
  std::array<int, 4> grid{};
  std::vector<float> clut;  // product(grid) * 3 values in [0, 1], first input channel varying slowest; empty = no CLUT
  std::vector<Curve> m;  // 3 curves or none
  bool hasMatrix = false;
  std::array<double, 12> matrix{};  // 3x3 row-major, then 3 offsets
  std::vector<Curve> b;  // 3 curves or none
};

struct Profile {
  Space space = Space::Other;
  // Matrix/TRC model (RGB: rXYZ, gXYZ, bXYZ columns; Gray: kTRC only, trc[0]). toXYZ maps linear device values to PCS XYZ D50.
  bool hasTrc = false;
  std::array<Curve, 3> trc;
  std::array<double, 9> toXYZ{};  // row-major
  std::optional<A2B> a2b;
};

// Limits applied to every profile (they are untrusted).
constexpr size_t kMaxProfileBytes = size_t{16} << 20;
constexpr size_t kMaxClutValues = size_t{8} << 20;
constexpr size_t kMaxCurveEntries = 1 << 16;

// Parses `icc`. Returns nullopt for a malformed profile or one with no usable model (no matrix/TRC and no A2B0/A2B1).
std::optional<Profile> parseIcc(ByteSpan icc);

// 3x3 helpers shared with the transform (row-major).
using Mat3 = std::array<double, 9>;
Mat3 multiply(const Mat3& a, const Mat3& b);
std::optional<Mat3> invert(const Mat3& m);

}  // namespace web::codec::color
