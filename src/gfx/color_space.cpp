// Color space math: CSS Color 4 §10 (conversions), §12 (interpolation), §13 (gamut mapping) and CSS Color 5 §3.
// The matrices are the exact rational forms of the specification's sample code (conversions.js), with the Bradford
// D50<->D65 adaptation and the updated Oklab matrices. Everything is computed in double; the float wave-0 API wraps it.
#include "gfx/color_space.h"

#include <algorithm>
#include <cmath>

#include "base/string_utils.h"

namespace web::gfx {

namespace {

using M3 = std::array<Vec3, 3>;

// CSS Color 4 §10.4 (sRGB), §10.6 (P3), §10.7 (A98), §10.8 (ProPhoto), §10.9 (Rec. 2020): linear RGB -> XYZ.
constexpr M3 kLinSrgbToXyz = {{{506752.0 / 1228815, 87881.0 / 245763, 12673.0 / 70218},
                               {87098.0 / 409605, 175762.0 / 245763, 12673.0 / 175545},
                               {7918.0 / 409605, 87881.0 / 737289, 1001167.0 / 1053270}}};
constexpr M3 kXyzToLinSrgb = {{{12831.0 / 3959, -329.0 / 214, -1974.0 / 3959},
                               {-851781.0 / 878810, 1648619.0 / 878810, 36519.0 / 878810},
                               {705.0 / 12673, -2585.0 / 12673, 705.0 / 667}}};
constexpr M3 kLinP3ToXyz = {{{608311.0 / 1250200, 189793.0 / 714400, 198249.0 / 1000160},
                             {35783.0 / 156275, 247089.0 / 357200, 198249.0 / 2500400},
                             {0.0, 32229.0 / 714400, 5220557.0 / 5000800}}};
constexpr M3 kXyzToLinP3 = {{{446124.0 / 178915, -333277.0 / 357830, -72051.0 / 178915},
                             {-14852.0 / 17905, 63121.0 / 35810, 423.0 / 17905},
                             {11844.0 / 330415, -50337.0 / 660830, 316169.0 / 330415}}};
constexpr M3 kLinA98ToXyz = {{{573536.0 / 994567, 263643.0 / 1420810, 187206.0 / 994567},
                              {591459.0 / 1989134, 6239551.0 / 9945670, 374412.0 / 4972835},
                              {53769.0 / 1989134, 351524.0 / 4972835, 4929758.0 / 4972835}}};
constexpr M3 kXyzToLinA98 = {{{1829569.0 / 896150, -506331.0 / 896150, -308931.0 / 896150},
                              {-851781.0 / 878810, 1648619.0 / 878810, 36519.0 / 878810},
                              {16779.0 / 1248040, -147721.0 / 1248040, 1266979.0 / 1248040}}};
// ProPhoto's native white is D50, so these two go to/from XYZ D50.
constexpr M3 kLinProphotoToXyzD50 = {{{0.79776664490064230, 0.13518129740053308, 0.03134773412839220},
                                      {0.28807482881940130, 0.71183523424187300, 0.00008993693872564},
                                      {0.0, 0.0, 0.82510460251046020}}};
constexpr M3 kXyzD50ToLinProphoto = {{{1.34578688164715830, -0.25557208737979464, -0.05110186497554526},
                                      {-0.54463070512490190, 1.50824774284514680, 0.02052744743642139},
                                      {0.0, 0.0, 1.21196754563894520}}};
constexpr M3 kLin2020ToXyz = {{{63426534.0 / 99577255, 20160776.0 / 139408157, 47086771.0 / 278816314},
                               {26158966.0 / 99577255, 472592308.0 / 697040785, 8267143.0 / 139408157},
                               {0.0, 19567812.0 / 697040785, 295819943.0 / 278816314}}};
constexpr M3 kXyzToLin2020 = {{{30757411.0 / 17917100, -6372589.0 / 17917100, -4539589.0 / 17917100},
                               {-19765991.0 / 29648200, 47925759.0 / 29648200, 467509.0 / 29648200},
                               {792561.0 / 44930125, -1921689.0 / 44930125, 42328811.0 / 44930125}}};
// CSS Color 4 §10.11: Bradford chromatic adaptation between D65 and D50.
constexpr M3 kD65ToD50 = {{{1.0479297925449969, 0.022946870601609652, -0.05019226628920524},
                           {0.02962780877005599, 0.9904344267538799, -0.017073799063418826},
                           {-0.009243040646204504, 0.015055191490298152, 0.7518742814281371}}};
constexpr M3 kD50ToD65 = {{{0.955473421488075, -0.02309845494876471, 0.06325924320057072},
                           {-0.0283697093338637, 1.0099953980813041, 0.021041441191917323},
                           {0.012314014864481998, -0.020507649298898964, 1.330365926242124}}};
// CSS Color 4 §9.4: Oklab. XYZ D65 -> LMS -> (cube root) -> Oklab, and back.
constexpr M3 kXyzToLms = {{{0.8190224379967030, 0.3619062600528904, -0.1288737815209879},
                           {0.0329836539323885, 0.9292868615863434, 0.0361446663506424},
                           {0.0481771893596242, 0.2642395317527308, 0.6335478284694309}}};
constexpr M3 kLmsToOklab = {{{0.2104542683093140, 0.7936177747023054, -0.0040720430116193},
                             {1.9779985324311684, -2.4285922420485799, 0.4505937096174110},
                             {0.0259040424655478, 0.7827717124575296, -0.8086757549230774}}};
constexpr M3 kLmsToXyz = {{{1.2268798758459243, -0.5578149944602171, 0.2813910456659647},
                           {-0.0405757452148008, 1.1122868032803170, -0.0717110580655164},
                           {-0.0763729366746601, -0.4214933324022432, 1.5869240198367816}}};
constexpr M3 kOklabToLms = {{{1.0, 0.3963377773761749, 0.2158037573099136},
                             {1.0, -0.1055613458156586, -0.0638541728258133},
                             {1.0, -0.0894841775298119, -1.2914855480194092}}};

Vec3 mul(const M3& m, const Vec3& v) {
  return {m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2], m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
          m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2]};
}

double signOf(double v) { return v < 0 ? -1.0 : 1.0; }

// Transfer functions (mirrored about zero so out-of-gamut values survive a round trip), CSS Color 4 §10.
double srgbDecode(double v) {
  double a = std::fabs(v);
  return signOf(v) * (a <= 0.04045 ? a / 12.92 : std::pow((a + 0.055) / 1.055, 2.4));
}
double srgbEncode(double v) {
  double a = std::fabs(v);
  return signOf(v) * (a > 0.0031308 ? 1.055 * std::pow(a, 1 / 2.4) - 0.055 : 12.92 * a);
}
double a98Decode(double v) { return signOf(v) * std::pow(std::fabs(v), 563.0 / 256); }
double a98Encode(double v) { return signOf(v) * std::pow(std::fabs(v), 256.0 / 563); }
double prophotoDecode(double v) {
  double a = std::fabs(v);
  return a <= 16.0 / 512 ? v / 16 : signOf(v) * std::pow(a, 1.8);
}
double prophotoEncode(double v) {
  double a = std::fabs(v);
  return a >= 1.0 / 512 ? signOf(v) * std::pow(a, 1 / 1.8) : 16 * v;
}
constexpr double kRecAlpha = 1.09929682680944, kRecBeta = 0.018053968510807;
double rec2020Decode(double v) {
  double a = std::fabs(v);
  return a < kRecBeta * 4.5 ? v / 4.5 : signOf(v) * std::pow((a + kRecAlpha - 1) / kRecAlpha, 1 / 0.45);
}
double rec2020Encode(double v) {
  double a = std::fabs(v);
  return a >= kRecBeta ? signOf(v) * (kRecAlpha * std::pow(a, 0.45) - (kRecAlpha - 1)) : 4.5 * v;
}

template <class F>
Vec3 map3(const Vec3& v, F f) {
  return {f(v[0]), f(v[1]), f(v[2])};
}

// CSS Color 4 §8.1 / §8.2: HSL and HWB (hue in degrees, s/l/w/b as 0..1) <-> sRGB.
Vec3 hslToSrgb(const Vec3& v) {
  double h = std::fmod(v[0], 360.0);
  if (h < 0) h += 360;
  double s = std::max(v[1], 0.0), l = v[2];
  double a = s * std::min(l, 1 - l);
  auto f = [&](double n) {
    double k = std::fmod(n + h / 30, 12.0);
    return l - a * std::max(-1.0, std::min({k - 3, 9 - k, 1.0}));
  };
  return {f(0), f(8), f(4)};
}
Vec3 srgbToHsl(const Vec3& rgb, bool& powerlessHue) {
  double mx = std::max({rgb[0], rgb[1], rgb[2]}), mn = std::min({rgb[0], rgb[1], rgb[2]});
  double l = (mn + mx) / 2, d = mx - mn, h = 0, s = 0;
  powerlessHue = std::fabs(d) < 1e-9;
  if (!powerlessHue) {
    s = (l == 0 || l == 1) ? 0 : (mx - l) / std::min(l, 1 - l);
    if (mx == rgb[0]) h = (rgb[1] - rgb[2]) / d + (rgb[1] < rgb[2] ? 6 : 0);
    else if (mx == rgb[1]) h = (rgb[2] - rgb[0]) / d + 2;
    else h = (rgb[0] - rgb[1]) / d + 4;
    h *= 60;
  }
  if (s < 0) {  // out-of-gamut input: negative saturation flips the hue (spec sample code)
    h += 180;
    s = -s;
  }
  return {std::fmod(h + 360, 360.0), s, l};
}
Vec3 hwbToSrgb(const Vec3& v) {
  double w = v[1], b = v[2];
  if (w + b >= 1) {
    double gray = w / (w + b);
    return {gray, gray, gray};
  }
  Vec3 rgb = hslToSrgb({v[0], 1, 0.5});
  for (double& c : rgb) c = c * (1 - w - b) + w;
  return rgb;
}
Vec3 srgbToHwb(const Vec3& rgb, bool& powerlessHue) {
  bool pl = false;
  Vec3 hsl = srgbToHsl(rgb, pl);
  double w = std::min({rgb[0], rgb[1], rgb[2]}), b = 1 - std::max({rgb[0], rgb[1], rgb[2]});
  powerlessHue = pl || w + b >= 1 - 1e-9;
  return {hsl[0], w, b};
}

// CSS Color 4 §9.3: Lab (D50). §9.2/§9.4: LCH/OKLCH are the polar forms.
constexpr double kKappa = 24389.0 / 27, kEpsilon = 216.0 / 24389;
constexpr Vec3 kD50White = {0.3457 / 0.3585, 1.0, (1.0 - 0.3457 - 0.3585) / 0.3585};
Vec3 labToXyzD50(const Vec3& lab) {
  double f1 = (lab[0] + 16) / 116, f0 = lab[1] / 500 + f1, f2 = f1 - lab[2] / 200;
  auto inv = [](double f) { double c = f * f * f; return c > kEpsilon ? c : (116 * f - 16) / kKappa; };
  double x = inv(f0), z = inv(f2);
  double y = lab[0] > kKappa * kEpsilon ? std::pow((lab[0] + 16) / 116, 3.0) : lab[0] / kKappa;
  return {x * kD50White[0], y * kD50White[1], z * kD50White[2]};
}
Vec3 xyzD50ToLab(const Vec3& xyz) {
  auto f = [](double v) { return v > kEpsilon ? std::cbrt(v) : (kKappa * v + 16) / 116; };
  double f0 = f(xyz[0] / kD50White[0]), f1 = f(xyz[1] / kD50White[1]), f2 = f(xyz[2] / kD50White[2]);
  return {116 * f1 - 16, 500 * (f0 - f1), 200 * (f1 - f2)};
}
Vec3 xyzD65ToOklab(const Vec3& xyz) {
  Vec3 lms = map3(mul(kXyzToLms, xyz), [](double v) { return std::cbrt(v); });
  return mul(kLmsToOklab, lms);
}
Vec3 oklabToXyzD65(const Vec3& lab) {
  Vec3 lms = map3(mul(kOklabToLms, lab), [](double v) { return v * v * v; });
  return mul(kLmsToXyz, lms);
}

constexpr double kPi = 3.14159265358979323846;
Vec3 rectToPolar(const Vec3& v) {  // (L, a, b) -> (L, C, H)
  double h = std::atan2(v[2], v[1]) * 180 / kPi;
  if (h < 0) h += 360;
  return {v[0], std::hypot(v[1], v[2]), h};
}
Vec3 polarToRect(const Vec3& v) {  // (L, C, H) -> (L, a, b)
  double h = v[2] * kPi / 180;
  return {v[0], v[1] * std::cos(h), v[1] * std::sin(h)};
}

// Space -> XYZ D65 and back; the hub of every conversion.
Vec3 toXyzD65(const Vec3& v, CssColorSpace s) {
  switch (s) {
    case CssColorSpace::Srgb: return mul(kLinSrgbToXyz, map3(v, srgbDecode));
    case CssColorSpace::SrgbLinear: return mul(kLinSrgbToXyz, v);
    case CssColorSpace::DisplayP3: return mul(kLinP3ToXyz, map3(v, srgbDecode));
    case CssColorSpace::A98Rgb: return mul(kLinA98ToXyz, map3(v, a98Decode));
    case CssColorSpace::ProphotoRgb: return mul(kD50ToD65, mul(kLinProphotoToXyzD50, map3(v, prophotoDecode)));
    case CssColorSpace::Rec2020: return mul(kLin2020ToXyz, map3(v, rec2020Decode));
    case CssColorSpace::XyzD50: return mul(kD50ToD65, v);
    case CssColorSpace::XyzD65: return v;
    case CssColorSpace::Lab: return mul(kD50ToD65, labToXyzD50(v));
    case CssColorSpace::Lch: return mul(kD50ToD65, labToXyzD50(polarToRect(v)));
    case CssColorSpace::Oklab: return oklabToXyzD65(v);
    case CssColorSpace::Oklch: return oklabToXyzD65(polarToRect(v));
    case CssColorSpace::Hsl: return toXyzD65(hslToSrgb(v), CssColorSpace::Srgb);
    case CssColorSpace::Hwb: return toXyzD65(hwbToSrgb(v), CssColorSpace::Srgb);
  }
  return v;
}
Vec3 fromXyzD65(const Vec3& x, CssColorSpace s) {
  bool pl = false;
  switch (s) {
    case CssColorSpace::Srgb: return map3(mul(kXyzToLinSrgb, x), srgbEncode);
    case CssColorSpace::SrgbLinear: return mul(kXyzToLinSrgb, x);
    case CssColorSpace::DisplayP3: return map3(mul(kXyzToLinP3, x), srgbEncode);
    case CssColorSpace::A98Rgb: return map3(mul(kXyzToLinA98, x), a98Encode);
    case CssColorSpace::ProphotoRgb: return map3(mul(kXyzD50ToLinProphoto, mul(kD65ToD50, x)), prophotoEncode);
    case CssColorSpace::Rec2020: return map3(mul(kXyzToLin2020, x), rec2020Encode);
    case CssColorSpace::XyzD50: return mul(kD65ToD50, x);
    case CssColorSpace::XyzD65: return x;
    case CssColorSpace::Lab: return xyzD50ToLab(mul(kD65ToD50, x));
    case CssColorSpace::Lch: return rectToPolar(xyzD50ToLab(mul(kD65ToD50, x)));
    case CssColorSpace::Oklab: return xyzD65ToOklab(x);
    case CssColorSpace::Oklch: return rectToPolar(xyzD65ToOklab(x));
    case CssColorSpace::Hsl: return srgbToHsl(fromXyzD65(x, CssColorSpace::Srgb), pl);
    case CssColorSpace::Hwb: return srgbToHwb(fromXyzD65(x, CssColorSpace::Srgb), pl);
  }
  return x;
}

// Direct hops that avoid the XYZ round trip (and its rounding noise) where the spec's math is closed-form.
bool directConvert(const Vec3& v, CssColorSpace from, CssColorSpace to, Vec3& out) {
  using S = CssColorSpace;
  bool pl = false;
  if (from == S::Hsl && to == S::Srgb) return out = hslToSrgb(v), true;
  if (from == S::Hwb && to == S::Srgb) return out = hwbToSrgb(v), true;
  if (from == S::Srgb && to == S::Hsl) return out = srgbToHsl(v, pl), true;
  if (from == S::Srgb && to == S::Hwb) return out = srgbToHwb(v, pl), true;
  if (from == S::Lch && to == S::Lab) return out = polarToRect(v), true;
  if (from == S::Lab && to == S::Lch) return out = rectToPolar(v), true;
  if (from == S::Oklch && to == S::Oklab) return out = polarToRect(v), true;
  if (from == S::Oklab && to == S::Oklch) return out = rectToPolar(v), true;
  if (from == S::Srgb && to == S::SrgbLinear) return out = map3(v, srgbDecode), true;
  if (from == S::SrgbLinear && to == S::Srgb) return out = map3(v, srgbEncode), true;
  return false;
}

Vec3 sanitize(Vec3 v) {
  for (double& c : v)
    if (!std::isfinite(c)) c = 0;
  return v;
}

// Component categories for CSS Color 4 §12.2 "analogous components".
enum Cat : uint8_t { kRed, kGreen, kBlue, kLight, kA, kB, kChroma, kHue, kWhite, kBlack };
std::array<Cat, 3> categories(CssColorSpace s) {
  switch (s) {
    case CssColorSpace::Lab:
    case CssColorSpace::Oklab: return {kLight, kA, kB};
    case CssColorSpace::Lch:
    case CssColorSpace::Oklch: return {kLight, kChroma, kHue};
    case CssColorSpace::Hsl: return {kHue, kChroma, kLight};
    case CssColorSpace::Hwb: return {kHue, kWhite, kBlack};
    default: return {kRed, kGreen, kBlue};  // the RGB family and XYZ (x, y, z ~ r, g, b)
  }
}

}  // namespace

std::string_view colorSpaceName(CssColorSpace s) {
  switch (s) {
    case CssColorSpace::Srgb: return "srgb";
    case CssColorSpace::SrgbLinear: return "srgb-linear";
    case CssColorSpace::DisplayP3: return "display-p3";
    case CssColorSpace::A98Rgb: return "a98-rgb";
    case CssColorSpace::ProphotoRgb: return "prophoto-rgb";
    case CssColorSpace::Rec2020: return "rec2020";
    case CssColorSpace::XyzD50: return "xyz-d50";
    case CssColorSpace::XyzD65: return "xyz-d65";
    case CssColorSpace::Lab: return "lab";
    case CssColorSpace::Lch: return "lch";
    case CssColorSpace::Oklab: return "oklab";
    case CssColorSpace::Oklch: return "oklch";
    case CssColorSpace::Hsl: return "hsl";
    case CssColorSpace::Hwb: return "hwb";
  }
  return "srgb";
}

std::optional<CssColorSpace> predefinedColorSpaceFromName(std::string_view name) {
  std::string n = toASCIILowerString(name);
  static const std::pair<const char*, CssColorSpace> kTable[] = {
      {"srgb", CssColorSpace::Srgb},         {"srgb-linear", CssColorSpace::SrgbLinear},
      {"display-p3", CssColorSpace::DisplayP3}, {"a98-rgb", CssColorSpace::A98Rgb},
      {"prophoto-rgb", CssColorSpace::ProphotoRgb}, {"rec2020", CssColorSpace::Rec2020},
      {"xyz", CssColorSpace::XyzD65},        {"xyz-d50", CssColorSpace::XyzD50},
      {"xyz-d65", CssColorSpace::XyzD65}};
  for (const auto& e : kTable)
    if (n == e.first) return e.second;
  return std::nullopt;
}

std::optional<CssColorSpace> interpolationSpaceFromName(std::string_view name) {
  if (auto s = predefinedColorSpaceFromName(name)) return s;
  std::string n = toASCIILowerString(name);
  static const std::pair<const char*, CssColorSpace> kTable[] = {
      {"lab", CssColorSpace::Lab},     {"lch", CssColorSpace::Lch}, {"oklab", CssColorSpace::Oklab},
      {"oklch", CssColorSpace::Oklch}, {"hsl", CssColorSpace::Hsl}, {"hwb", CssColorSpace::Hwb}};
  for (const auto& e : kTable)
    if (n == e.first) return e.second;
  return std::nullopt;
}

int hueComponentIndex(CssColorSpace s) {
  switch (s) {
    case CssColorSpace::Hsl:
    case CssColorSpace::Hwb: return 0;
    case CssColorSpace::Lch:
    case CssColorSpace::Oklch: return 2;
    default: return -1;
  }
}

bool isRgbFamily(CssColorSpace s) {
  switch (s) {
    case CssColorSpace::Srgb:
    case CssColorSpace::SrgbLinear:
    case CssColorSpace::DisplayP3:
    case CssColorSpace::A98Rgb:
    case CssColorSpace::ProphotoRgb:
    case CssColorSpace::Rec2020: return true;
    default: return false;
  }
}

std::optional<ColorSpace> toGradientSpace(CssColorSpace s) {
  switch (s) {
    case CssColorSpace::Srgb: return ColorSpace::Srgb;
    case CssColorSpace::SrgbLinear: return ColorSpace::SrgbLinear;
    case CssColorSpace::DisplayP3: return ColorSpace::DisplayP3;
    case CssColorSpace::XyzD65: return ColorSpace::XyzD65;
    case CssColorSpace::Lab: return ColorSpace::Lab;
    case CssColorSpace::Lch: return ColorSpace::Lch;
    case CssColorSpace::Oklab: return ColorSpace::Oklab;
    case CssColorSpace::Oklch: return ColorSpace::Oklch;
    case CssColorSpace::Hsl: return ColorSpace::Hsl;
    case CssColorSpace::Hwb: return ColorSpace::Hwb;
    default: return std::nullopt;
  }
}

CssColorSpace fromGradientSpace(ColorSpace s) {
  switch (s) {
    case ColorSpace::Srgb: return CssColorSpace::Srgb;
    case ColorSpace::SrgbLinear: return CssColorSpace::SrgbLinear;
    case ColorSpace::Lab: return CssColorSpace::Lab;
    case ColorSpace::Oklab: return CssColorSpace::Oklab;
    case ColorSpace::Lch: return CssColorSpace::Lch;
    case ColorSpace::Oklch: return CssColorSpace::Oklch;
    case ColorSpace::Hsl: return CssColorSpace::Hsl;
    case ColorSpace::Hwb: return CssColorSpace::Hwb;
    case ColorSpace::DisplayP3: return CssColorSpace::DisplayP3;
    case ColorSpace::XyzD65: return CssColorSpace::XyzD65;
  }
  return CssColorSpace::Srgb;
}

Vec3 convert(const Vec3& v, CssColorSpace from, CssColorSpace to) {
  Vec3 in = sanitize(v), out;
  if (from == to) return in;
  if (directConvert(in, from, to, out)) return out;
  return fromXyzD65(toXyzD65(in, from), to);
}

SpaceColor convertSpace(const SpaceColor& in, CssColorSpace to) {
  if (in.space == to) return in;
  SpaceColor out;
  out.space = to;
  out.alpha = in.alpha;
  out.noneMask = in.noneMask & 8;
  Vec3 src = in.c;
  for (int i = 0; i < 3; ++i)
    if (in.noneMask & (1 << i)) src[i] = 0;  // missing components are 0 for the math (CSS Color 4 §4.4)
  out.c = convert(src, in.space, to);
  // §12.2: a missing component carries forward to the analogous component of the target.
  auto from = categories(in.space), dest = categories(to);
  for (int i = 0; i < 3; ++i)
    if (in.noneMask & (1 << i))
      for (int j = 0; j < 3; ++j)
        if (from[i] == dest[j]) out.noneMask |= static_cast<uint8_t>(1 << j);
  // §12.3 / §4.4: a hue that is powerless in the target (no chroma / no saturation) is missing.
  bool powerless = false;
  switch (to) {
    case CssColorSpace::Lch: powerless = out.c[1] < 0.0015; break;
    case CssColorSpace::Oklch: powerless = out.c[1] < 0.000004; break;
    case CssColorSpace::Hsl: powerless = out.c[1] < 1e-9; break;
    case CssColorSpace::Hwb: powerless = out.c[1] + out.c[2] >= 1 - 1e-9; break;
    default: break;
  }
  if (powerless && !(in.noneMask & 7 && false)) out.noneMask |= static_cast<uint8_t>(1 << hueComponentIndex(to));
  return out;
}

SpaceColor mixColors(const SpaceColor& a0, const SpaceColor& b0, double t, CssColorSpace space, HueMethod method) {
  SpaceColor a = convertSpace(a0, space), b = convertSpace(b0, space);
  SpaceColor out;
  out.space = space;
  t = std::isfinite(t) ? std::clamp(t, 0.0, 1.0) : 0.5;
  // Missing alpha takes the other color's alpha; both missing leaves the result missing.
  bool aNoneAlpha = a.noneMask & 8, bNoneAlpha = b.noneMask & 8;
  if (aNoneAlpha && !bNoneAlpha) a.alpha = b.alpha;
  if (bNoneAlpha && !aNoneAlpha) b.alpha = a.alpha;
  if (aNoneAlpha && bNoneAlpha) {
    a.alpha = b.alpha = 0;
    out.noneMask |= 8;
  }
  int hue = hueComponentIndex(space);
  for (int i = 0; i < 3; ++i) {
    bool an = a.noneMask & (1 << i), bn = b.noneMask & (1 << i);
    if (an && bn) {
      out.noneMask |= static_cast<uint8_t>(1 << i);
      a.c[i] = b.c[i] = 0;
    } else if (an) {
      a.c[i] = b.c[i];
    } else if (bn) {
      b.c[i] = a.c[i];
    }
  }
  // §12.4 hue fix-up on [0, 360) hues.
  if (hue >= 0) {
    double h1 = std::fmod(a.c[hue], 360.0), h2 = std::fmod(b.c[hue], 360.0);
    if (h1 < 0) h1 += 360;
    if (h2 < 0) h2 += 360;
    double d = h2 - h1;
    switch (method) {
      case HueMethod::Shorter:
        if (d > 180) h1 += 360;
        else if (d < -180) h2 += 360;
        break;
      case HueMethod::Longer:
        if (d > 0 && d < 180) h1 += 360;
        else if (d > -180 && d <= 0) h2 += 360;
        break;
      case HueMethod::Increasing:
        if (h2 < h1) h2 += 360;
        break;
      case HueMethod::Decreasing:
        if (h1 < h2) h1 += 360;
        break;
    }
    a.c[hue] = h1;
    b.c[hue] = h2;
  }
  // §12.3: premultiplied interpolation (hue is not premultiplied).
  for (int i = 0; i < 3; ++i) {
    if (i == hue) continue;
    a.c[i] *= a.alpha;
    b.c[i] *= b.alpha;
  }
  out.alpha = a.alpha + (b.alpha - a.alpha) * t;
  for (int i = 0; i < 3; ++i) {
    out.c[i] = a.c[i] + (b.c[i] - a.c[i]) * t;
    if (i != hue && out.alpha != 0) out.c[i] /= out.alpha;
  }
  if (hue >= 0) {
    out.c[hue] = std::fmod(out.c[hue], 360.0);
    if (out.c[hue] < 0) out.c[hue] += 360;
  }
  return out;
}

bool isInSrgbGamut(const Vec3& srgb) {
  constexpr double kEps = 0.000075;  // CSS Color 4 §13.2 "inGamut" tolerance
  for (double c : srgb)
    if (!(c >= -kEps && c <= 1 + kEps)) return false;
  return true;
}

double deltaEOK(const Vec3& a, const Vec3& b) {
  return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

Color gamutMapToSrgb(const Vec3& v, double alpha, CssColorSpace space) {
  float a = std::isfinite(alpha) ? static_cast<float>(std::clamp(alpha, 0.0, 1.0)) : 0.0f;
  auto clip = [](const Vec3& c) {
    return Vec3{std::clamp(c[0], 0.0, 1.0), std::clamp(c[1], 0.0, 1.0), std::clamp(c[2], 0.0, 1.0)};
  };
  auto make = [&](const Vec3& c) {
    return Color(static_cast<float>(c[0]), static_cast<float>(c[1]), static_cast<float>(c[2]), a);
  };
  Vec3 srgb = convert(v, space, CssColorSpace::Srgb);
  if (space == CssColorSpace::Srgb || space == CssColorSpace::Hsl || space == CssColorSpace::Hwb || isInSrgbGamut(srgb))
    return make(clip(srgb));
  // §13.2.1: the OKLCH chroma binary search.
  constexpr double kJnd = 0.02, kEps = 0.0001;
  Vec3 origin = convert(v, space, CssColorSpace::Oklch);
  if (origin[0] >= 1) return make({1, 1, 1});
  if (origin[0] <= 0) return make({0, 0, 0});
  Vec3 current = origin;
  Vec3 clipped = clip(srgb);
  auto errorOf = [&](const Vec3& candidate, const Vec3& cur) {
    return deltaEOK(convert(candidate, CssColorSpace::Srgb, CssColorSpace::Oklab),
                    convert(cur, CssColorSpace::Oklch, CssColorSpace::Oklab));
  };
  if (errorOf(clipped, current) < kJnd) return make(clipped);
  double lo = 0, hi = origin[1];
  bool loInGamut = true;
  while (hi - lo > kEps) {
    double chroma = (lo + hi) / 2;
    current[1] = chroma;
    Vec3 mapped = convert(current, CssColorSpace::Oklch, CssColorSpace::Srgb);
    if (loInGamut && isInSrgbGamut(mapped)) {
      lo = chroma;
      continue;
    }
    clipped = clip(mapped);
    double e = errorOf(clipped, current);
    if (e < kJnd) {
      if (kJnd - e < kEps) return make(clipped);
      loInGamut = false;
      lo = chroma;
    } else {
      hi = chroma;
    }
  }
  return make(clipped);
}

// ---- Wave-0 contract wrappers ------------------------------------------------------------------------------------

Components fromSrgb(const Color& c, ColorSpace space) {
  Vec3 v = convert(Vec3{c.r, c.g, c.b}, CssColorSpace::Srgb, fromGradientSpace(space));
  return {static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2]), c.a};
}

Color toSrgb(const Components& v, ColorSpace space) {
  Vec3 s = convert(Vec3{v[0], v[1], v[2]}, fromGradientSpace(space), CssColorSpace::Srgb);
  return Color(static_cast<float>(s[0]), static_cast<float>(s[1]), static_cast<float>(s[2]), v[3]);
}

Components convert(const Components& v, ColorSpace from, ColorSpace to) {
  Vec3 r = convert(Vec3{v[0], v[1], v[2]}, fromGradientSpace(from), fromGradientSpace(to));
  return {static_cast<float>(r[0]), static_cast<float>(r[1]), static_cast<float>(r[2]), v[3]};
}

bool isHueComponent(ColorSpace space, int index) {
  return index >= 0 && hueComponentIndex(fromGradientSpace(space)) == index;
}

Color gamutMapToSrgb(const Components& v, ColorSpace space) {
  return gamutMapToSrgb(Vec3{v[0], v[1], v[2]}, v[3], fromGradientSpace(space));
}

float relativeLuminance(const Color& c) {
  return static_cast<float>(0.2126 * srgbDecode(c.r) + 0.7152 * srgbDecode(c.g) + 0.0722 * srgbDecode(c.b));
}

float contrastRatio(const Color& a, const Color& b) {
  float la = relativeLuminance(a), lb = relativeLuminance(b);
  return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

Color contrastColor(const Color& base) {
  Color opaque(base.r, base.g, base.b, 1);
  return contrastRatio(opaque, Color::white()) > contrastRatio(opaque, Color::black()) ? Color::white()
                                                                                       : Color::black();
}

}  // namespace web::gfx
