// Color conversion of decoded 8-bit pixels to sRGB, the way Chrome (Skia/skcms with --force-color-profile=srgb) shows
// them: device values -> linear -> PCS XYZ D50 -> linear sRGB -> sRGB transfer function, 8-bit in and out, alpha untouched.
//   - matrix/TRC profiles: per-channel curve table (256 entries), a 3x3 matrix, and a 16384-entry sRGB encode table;
//     profiles whose primaries are sRGB's skip the matrix and become three 256-entry tables;
//   - Gray profiles: one 256-entry table;
//   - A2B lookup profiles (RGB, Gray, CMYK): curves, multilinear CLUT interpolation, PCS XYZ/Lab; CMYK as Chrome feeds it.
// Profiles equivalent to sRGB (max error 1/255 on a ramp and a color lattice) give no transform at all.
// Out of scope: rendering intents, black point compensation, chromatic adaptation tags (skcms ignores them too).
#pragma once

#include <memory>
#include <optional>

#include "base/bytes.h"
#include "codec/color/icc.h"

namespace web::codec::color {

class Transform {
 public:
  // Builds the converter for a parsed profile; nullptr when the profile has no usable model.
  static std::unique_ptr<Transform> create(const Profile& profile);

  Space space() const { return space_; }
  // True when converting would change no pixel by more than one level (Gray/RGB sources only).
  bool isSrgbEquivalent() const { return equivalent_; }

  // Gray or RGB source in an RGBA8 buffer, converted in place: a Gray source reads the red channel. Alpha is untouched.
  void convertRgba(uint8_t* rgba, size_t pixels) const;
  // CMYK source: `cmyk` holds 4 bytes per pixel in the Adobe JPEG convention (255 = no ink). `rgba` may alias `cmyk`.
  // Writes opaque RGBA.
  void convertCmyk(const uint8_t* cmyk, size_t pixels, uint8_t* rgba) const;

 private:
  enum class Mode : uint8_t { Tables, Matrix, Lut };
  Transform() = default;
  void convertPixel(const uint8_t* in, uint8_t* out) const;
  void lutToLinear(const float* in, float out[3]) const;
  void interpolate(const float* in, float out[3]) const;
  void measureEquivalence();

  Space space_ = Space::Rgb;
  Mode mode_ = Mode::Tables;
  bool equivalent_ = false;
  uint8_t table_[3][256] = {};          // Tables: final sRGB value per channel
  float lin_[3][256] = {};              // Matrix: linear value per channel
  float matrix_[9] = {};                // Matrix / Lut: PCS or device-linear -> linear sRGB
  std::optional<A2B> a2b_;              // Lut
  std::vector<std::array<float, 256>> aTables_;  // Lut: input curve per channel sampled at every 8-bit value
};

struct Chromaticities {
  double wx, wy, rx, ry, gx, gy, bx, by;
};
// True when the chromaticities describe a valid, non-degenerate RGB space (libpng png_check_cHRM rules).
bool chromaticitiesValid(const Chromaticities& c);
// Matrix/TRC profile with one curve for all channels and the given primaries (nullptr: sRGB primaries), adapted to
// D50 with the Bradford transform as skcms_PrimariesToXYZD50 does. nullopt for degenerate input.
std::optional<Profile> makeRgbProfile(const Curve& trc, const Chromaticities* chrm);
// "linear = encoded^(1/gamma)", the PNG gAMA model.
std::optional<Profile> profileFromGamma(double gamma, const Chromaticities* chrm);
// ITU-T H.273 color primaries and transfer characteristics code points (PNG cICP, full-range RGB), mapped the way
// Chrome maps them: BT.709-family transfers (1, 6, 11, 14, 15) are a pure 2.4 power, 4 is 2.2, 5 is 2.8, 17 is 2.6,
// 8 is linear, 13 is sRGB, 7 is SMPTE 240M. nullopt for code points Chrome ignores (reserved, unspecified, HDR).
std::optional<Profile> profileFromCicp(int primaries, int transfer);

}  // namespace web::codec::color
