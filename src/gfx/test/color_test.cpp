// gfx color tests: CSS Color 4 conversions (reference values from the specification's sample code and Chrome 155's
// computed colors in tests/probes/css-color/serialize.chrome.json), interpolation, gamut mapping, named and system colors.
#include <cmath>
#include <set>

#include "framework/test.h"
#include "gfx/color.h"
#include "gfx/color_space.h"

using namespace web::gfx;
using S = CssColorSpace;

namespace {

constexpr S kAll[] = {S::Srgb, S::SrgbLinear, S::DisplayP3, S::A98Rgb, S::ProphotoRgb, S::Rec2020, S::XyzD50,
                      S::XyzD65, S::Lab, S::Lch, S::Oklab, S::Oklch, S::Hsl, S::Hwb};

void expectNear(const Vec3& got, const Vec3& want, double eps, const char* what) {
  for (int i = 0; i < 3; ++i) EXPECT_NEAR(got[i], want[i], eps) << what << " component " << i;
}

}  // namespace

TEST(ColorSpace, RedInEverySpace) {
  Vec3 red{1, 0, 0};
  // Reference values computed independently from the CSS Color 4 §10 matrices and constants (Python float64). They agree
  // with Chrome 155's computed colors (tests/probes/css-color/serialize.chrome.json) to ~2e-4: Chrome goes through
  // Skia's D50 sRGB matrix, e.g. lab(54.29 80.8198 69.8997) against the exact lab(54.2905 80.8049 69.8910).
  expectNear(convert(red, S::Srgb, S::XyzD65), {0.4123908, 0.21263901, 0.01933082}, 2e-8, "xyz-d65");
  expectNear(convert(red, S::Srgb, S::XyzD50), {0.43606575, 0.22249318, 0.01392392}, 2e-8, "xyz-d50");
  expectNear(convert(red, S::Srgb, S::Lab), {54.290541, 80.804928, 69.890965}, 1e-5, "lab");
  expectNear(convert(red, S::Srgb, S::Lch), {54.290541, 106.837182, 40.857657}, 1e-5, "lch");
  expectNear(convert(red, S::Srgb, S::Oklab), {0.62795536, 0.22486307, 0.12584628}, 1e-7, "oklab");
  expectNear(convert(red, S::Srgb, S::Oklch), {0.62795536, 0.2576833, 29.23388}, 1e-5, "oklch");
  expectNear(convert(red, S::Srgb, S::DisplayP3), {0.91748756, 0.20028681, 0.13856059}, 1e-7, "display-p3");
  expectNear(convert(red, S::Srgb, S::A98Rgb), {0.8585916, 0, 0}, 1e-6, "a98-rgb");
  expectNear(convert(red, S::Srgb, S::Rec2020), {0.7919771, 0.23097568, 0.07376147}, 1e-7, "rec2020");
  expectNear(convert(red, S::Srgb, S::ProphotoRgb), {0.70224808, 0.27572053, 0.10354766}, 1e-7, "prophoto-rgb");
  expectNear(convert(red, S::Srgb, S::Hsl), {0, 1, 0.5}, 1e-12, "hsl");
  expectNear(convert(red, S::Srgb, S::Hwb), {0, 0, 0}, 1e-12, "hwb");
  // Chrome agrees closely enough for the wide-gamut spaces.
  expectNear(convert(red, S::Srgb, S::DisplayP3), {0.91753, 0.200241, 0.138502}, 1e-4, "display-p3 vs chrome");
  expectNear(convert(red, S::Srgb, S::Oklab), {0.627966, 0.22488, 0.125859}, 2e-5, "oklab vs chrome");
}

TEST(ColorSpace, KnownPoints) {
  expectNear(convert({1, 1, 1}, S::Srgb, S::Lab), {100, 0, 0}, 2e-3, "white lab");
  expectNear(convert({1, 1, 1}, S::Srgb, S::Oklab), {1, 0, 0}, 1e-4, "white oklab");
  expectNear(convert({0, 0, 0}, S::Srgb, S::Oklab), {0, 0, 0}, 1e-12, "black oklab");
  expectNear(convert({120, 1, 0.5}, S::Hsl, S::Srgb), {0, 1, 0}, 1e-12, "hsl green");
  expectNear(convert({240, 1, 0.5}, S::Hsl, S::Srgb), {0, 0, 1}, 1e-12, "hsl blue");
  expectNear(convert({120, 0, 0}, S::Hwb, S::Srgb), {0, 1, 0}, 1e-12, "hwb green");
  expectNear(convert({0, 0.6, 0.6}, S::Hwb, S::Srgb), {0.5, 0.5, 0.5}, 1e-12, "hwb gray");
  // Display P3 white is sRGB white; transfer functions are shared.
  expectNear(convert({1, 1, 1}, S::DisplayP3, S::Srgb), {1, 1, 1}, 1e-6, "p3 white");
  // sRGB mid-gray linearizes to 0.2140.
  expectNear(convert({0.5, 0.5, 0.5}, S::Srgb, S::SrgbLinear), {0.21404114, 0.21404114, 0.21404114}, 1e-7, "linear");
  // Lab from the spec's example: lab(29.2345 39.3825 20.0664) is the same color as lch(29.2345 44.2 27).
  Vec3 lch = convert({29.2345, 39.3825, 20.0664}, S::Lab, S::Lch);
  EXPECT_NEAR(lch[1], 44.2, 0.05);
  EXPECT_NEAR(lch[2], 27.0, 0.1);
}

TEST(ColorSpace, RoundTripsEveryPair) {
  const Vec3 samples[] = {{0.2, 0.6, 0.4}, {0.9, 0.1, 0.3}, {0.05, 0.05, 0.9}, {0.5, 0.5, 0.5}, {1, 1, 1}, {0.7, 0.7, 0.1}};
  for (S from : kAll) {
    for (S to : kAll) {
      for (const Vec3& s : samples) {
        Vec3 inFrom = convert(s, S::Srgb, from);
        Vec3 there = convert(inFrom, from, to);
        Vec3 back = convert(there, to, S::Srgb);
        expectNear(back, s, 1e-9, "round trip");
      }
    }
  }
}

TEST(ColorSpace, OutOfGamutValuesSurviveRoundTrips) {
  // Wide-gamut and negative components must not be clipped by the transfer functions.
  Vec3 p3{1.2, -0.1, 0.5};
  Vec3 srgb = convert(p3, S::DisplayP3, S::Srgb);
  expectNear(convert(srgb, S::Srgb, S::DisplayP3), p3, 1e-9, "p3");
  Vec3 lab{50, 150, -120};
  expectNear(convert(convert(lab, S::Lab, S::Srgb), S::Srgb, S::Lab), lab, 1e-6, "lab");
  Vec3 huge{1e30, -1e30, 0};   // finite but absurd: stays finite, no NaN
  Vec3 out = convert(huge, S::Srgb, S::Oklch);
  for (double c : out) EXPECT_TRUE(std::isfinite(c));
  Vec3 nan{NAN, INFINITY, 0};
  for (S to : kAll)
    for (double c : convert(nan, S::Srgb, to)) EXPECT_TRUE(std::isfinite(c));
}

TEST(ColorSpace, SpaceNames) {
  for (S s : kAll) {
    auto round = interpolationSpaceFromName(colorSpaceName(s));
    ASSERT_TRUE(round.has_value());
    EXPECT_EQ(*round, s);
  }
  EXPECT_EQ(*predefinedColorSpaceFromName("XYZ"), S::XyzD65);
  EXPECT_EQ(*predefinedColorSpaceFromName("Display-P3"), S::DisplayP3);
  EXPECT_FALSE(predefinedColorSpaceFromName("lab").has_value());
  EXPECT_FALSE(predefinedColorSpaceFromName("rgb").has_value());
  EXPECT_FALSE(interpolationSpaceFromName("").has_value());
  EXPECT_EQ(hueComponentIndex(S::Hsl), 0);
  EXPECT_EQ(hueComponentIndex(S::Oklch), 2);
  EXPECT_EQ(hueComponentIndex(S::Lab), -1);
  EXPECT_TRUE(toGradientSpace(S::Oklab).has_value());
  EXPECT_FALSE(toGradientSpace(S::A98Rgb).has_value());
  EXPECT_EQ(fromGradientSpace(ColorSpace::DisplayP3), S::DisplayP3);
}

TEST(ColorSpace, MissingComponentsCarryForward) {
  SpaceColor lch;
  lch.space = S::Lch;
  lch.c = {50, 40, 100};
  lch.noneMask = 1 << 2;   // hue is none
  SpaceColor oklch = convertSpace(lch, S::Oklch);
  EXPECT_TRUE(oklch.noneMask & (1 << 2));   // hue stays missing across polar spaces
  EXPECT_FALSE(oklch.noneMask & 3);
  SpaceColor lab = convertSpace(lch, S::Lab);
  EXPECT_EQ(lab.noneMask & 7, 0);           // no analogous component
  SpaceColor rgb;
  rgb.space = S::Srgb;
  rgb.c = {0.5, 0.5, 0.5};
  SpaceColor gray = convertSpace(rgb, S::Oklch);
  EXPECT_TRUE(gray.noneMask & (1 << 2));    // an achromatic color's hue is powerless (missing)
  SpaceColor hsl = convertSpace(rgb, S::Hsl);
  EXPECT_TRUE(hsl.noneMask & 1);
  rgb.c = {1, 0, 0};
  EXPECT_FALSE(convertSpace(rgb, S::Hsl).noneMask & 1);
  rgb.noneMask = 1;   // missing red carries to x of xyz
  EXPECT_TRUE(convertSpace(rgb, S::XyzD65).noneMask & 1);
}

TEST(ColorMix, Interpolation) {
  SpaceColor red{S::Srgb, {1, 0, 0}, 1, 0}, blue{S::Srgb, {0, 0, 1}, 1, 0};
  SpaceColor mid = mixColors(red, blue, 0.5, S::Srgb, HueMethod::Shorter);
  expectNear(mid.c, {0.5, 0, 0.5}, 1e-12, "srgb mix");
  EXPECT_EQ(mid.alpha, 1);
  // Premultiplied: transparent contributes alpha only.
  SpaceColor clear{S::Srgb, {0, 0, 0}, 0, 0};
  SpaceColor half = mixColors(clear, red, 0.5, S::Srgb, HueMethod::Shorter);
  expectNear(half.c, {1, 0, 0}, 1e-12, "premultiplied");
  EXPECT_NEAR(half.alpha, 0.5, 1e-12);
  // Missing components take the other color's value.
  SpaceColor noRed{S::Srgb, {0, 0.2, 0}, 1, 1};
  SpaceColor g = mixColors(noRed, SpaceColor{S::Srgb, {0.8, 0.4, 0}, 1, 0}, 0.5, S::Srgb, HueMethod::Shorter);
  EXPECT_NEAR(g.c[0], 0.8, 1e-12);
  EXPECT_NEAR(g.c[1], 0.3, 1e-12);
  // Both missing: stays missing.
  SpaceColor both = mixColors(noRed, noRed, 0.5, S::Srgb, HueMethod::Shorter);
  EXPECT_TRUE(both.noneMask & 1);
}

TEST(ColorMix, HueMethods) {
  auto mix = [](double h1, double h2, HueMethod m) {
    SpaceColor a{S::Oklch, {0.5, 0.2, h1}, 1, 0}, b{S::Oklch, {0.5, 0.2, h2}, 1, 0};
    return mixColors(a, b, 0.5, S::Oklch, m).c[2];
  };
  EXPECT_NEAR(mix(350, 10, HueMethod::Shorter), 0, 1e-9);
  EXPECT_NEAR(mix(350, 10, HueMethod::Longer), 180, 1e-9);
  EXPECT_NEAR(mix(350, 10, HueMethod::Increasing), 0, 1e-9);
  EXPECT_NEAR(mix(350, 10, HueMethod::Decreasing), 180, 1e-9);
  EXPECT_NEAR(mix(10, 100, HueMethod::Shorter), 55, 1e-9);
  EXPECT_NEAR(mix(10, 100, HueMethod::Longer), 235, 1e-9);
  EXPECT_NEAR(mix(100, 10, HueMethod::Increasing), 235, 1e-9);
  EXPECT_NEAR(mix(100, 10, HueMethod::Decreasing), 55, 1e-9);
  EXPECT_NEAR(mix(0, 180, HueMethod::Shorter), 90, 1e-9);   // exactly opposite: the first arc
  // Hue is not premultiplied; a transparent end keeps the other color's lightness and chroma.
  SpaceColor a{S::Oklch, {0.5, 0.2, 60}, 0, 0}, b{S::Oklch, {0.9, 0.1, 120}, 1, 0};
  SpaceColor r = mixColors(a, b, 0.5, S::Oklch, HueMethod::Shorter);
  EXPECT_NEAR(r.c[0], 0.9, 1e-12);
  EXPECT_NEAR(r.c[2], 90, 1e-9);
  EXPECT_NEAR(r.alpha, 0.5, 1e-12);
}

TEST(GamutMap, InGamutIsExactAndOutIsMapped) {
  Color c = gamutMapToSrgb(Vec3{0.2, 0.4, 0.6}, 0.5, S::Srgb);
  EXPECT_NEAR(c.r, 0.2, 1e-6);
  EXPECT_NEAR(c.a, 0.5, 1e-6);
  // sRGB itself clips.
  Color clip = gamutMapToSrgb(Vec3{1.5, -0.5, 0.5}, 1, S::Srgb);
  EXPECT_EQ(clip.r, 1);
  EXPECT_EQ(clip.g, 0);
  // Every sample of a coarse wide-gamut grid lands inside the sRGB gamut, keeping alpha.
  for (S space : {S::DisplayP3, S::Rec2020, S::ProphotoRgb, S::Lab, S::Oklch, S::XyzD50}) {
    for (double a = 0; a <= 1.0; a += 0.25) {
      for (double b = 0; b <= 1.0; b += 0.25) {
        Vec3 v = space == S::Lab ? Vec3{60, a * 160 - 80, b * 160 - 80}
                 : space == S::Oklch ? Vec3{0.3 + 0.5 * a, 0.45 * b, 360 * a}
                                     : Vec3{a, b, 1 - a};
        Color m = gamutMapToSrgb(v, 0.75, space);
        EXPECT_TRUE(m.r >= 0 && m.r <= 1 && m.g >= 0 && m.g <= 1 && m.b >= 0 && m.b <= 1);
        EXPECT_NEAR(m.a, 0.75, 1e-6);
      }
    }
  }
  // CSS Color 4 §13.2.1: lightness at or beyond the extremes maps to white/black.
  EXPECT_EQ(gamutMapToSrgb(Vec3{1.2, 0.3, 40}, 1, S::Oklch), Color::white());
  EXPECT_EQ(gamutMapToSrgb(Vec3{-0.1, 0.3, 40}, 1, S::Oklch), Color::black());
  // Chroma reduction keeps lightness and hue: the mapped Display P3 red is still red-hued and as light as the original.
  Color p3 = gamutMapToSrgb(Vec3{1, 0, 0}, 1, S::DisplayP3);
  Vec3 mappedOk = convert(Vec3{p3.r, p3.g, p3.b}, S::Srgb, S::Oklch);
  Vec3 origOk = convert(Vec3{1, 0, 0}, S::DisplayP3, S::Oklch);
  EXPECT_NEAR(mappedOk[0], origOk[0], 0.05);
  EXPECT_NEAR(mappedOk[2], origOk[2], 6);
  EXPECT_LT(deltaEOK(convert(Vec3{p3.r, p3.g, p3.b}, S::Srgb, S::Oklab), convert(Vec3{1, 0, 0}, S::DisplayP3, S::Oklab)), 0.1);
  // Non-finite and out-of-range alpha are tamed.
  Color bad = gamutMapToSrgb(Vec3{NAN, INFINITY, 0}, NAN, S::DisplayP3);
  EXPECT_TRUE(std::isfinite(bad.r) && std::isfinite(bad.g) && std::isfinite(bad.a));
  EXPECT_EQ(gamutMapToSrgb(Vec3{0, 0, 0}, 7, S::Srgb).a, 1);
}

TEST(GamutMap, ContractWrappers) {
  Components in = fromSrgb(Color(1, 0, 0, 0.5f), ColorSpace::Oklab);
  EXPECT_NEAR(in[0], 0.627966, 1e-4);
  EXPECT_EQ(in[3], 0.5f);
  Color back = toSrgb(in, ColorSpace::Oklab);
  EXPECT_NEAR(back.r, 1, 1e-4);
  EXPECT_NEAR(back.g, 0, 1e-4);
  for (ColorSpace sp : {ColorSpace::Srgb, ColorSpace::SrgbLinear, ColorSpace::Lab, ColorSpace::Oklab, ColorSpace::Lch,
                        ColorSpace::Oklch, ColorSpace::Hsl, ColorSpace::Hwb, ColorSpace::DisplayP3, ColorSpace::XyzD65}) {
    Color rt = toSrgb(fromSrgb(Color(0.3f, 0.5f, 0.7f, 1), sp), sp);
    EXPECT_NEAR(rt.r, 0.3, 2e-4);
    EXPECT_NEAR(rt.g, 0.5, 2e-4);
    EXPECT_NEAR(rt.b, 0.7, 2e-4);
  }
  Components viaCss = convert(Components{1, 0, 0, 1}, ColorSpace::Srgb, ColorSpace::DisplayP3);
  EXPECT_NEAR(viaCss[0], 0.91753, 1e-4);
  EXPECT_TRUE(isHueComponent(ColorSpace::Hsl, 0));
  EXPECT_FALSE(isHueComponent(ColorSpace::Hsl, 2));
  EXPECT_TRUE(isHueComponent(ColorSpace::Oklch, 2));
  EXPECT_FALSE(isHueComponent(ColorSpace::Srgb, 0));
  Color mapped = gamutMapToSrgb(Components{1.2f, 0.1f, 0.1f, 1}, ColorSpace::DisplayP3);
  EXPECT_TRUE(mapped.r <= 1 && mapped.r >= 0);
}

TEST(Contrast, LuminanceRatioAndContrastColor) {
  EXPECT_NEAR(relativeLuminance(Color::white()), 1.0, 1e-6);
  EXPECT_NEAR(relativeLuminance(Color::black()), 0.0, 1e-6);
  EXPECT_NEAR(relativeLuminance(Color(1, 0, 0, 1)), 0.2126, 1e-5);
  EXPECT_NEAR(contrastRatio(Color::white(), Color::black()), 21.0, 1e-3);
  EXPECT_NEAR(contrastRatio(Color::white(), Color::white()), 1.0, 1e-6);
  EXPECT_EQ(contrastColor(Color::white()), Color::black());
  EXPECT_EQ(contrastColor(Color::black()), Color::white());
  EXPECT_EQ(contrastColor(Color::fromRGBA8(119, 119, 119)), Color::black());   // luminance 0.184 > 0.179
  EXPECT_EQ(contrastColor(Color::fromRGBA8(110, 110, 110)), Color::white());
  EXPECT_EQ(contrastColor(Color(0, 0, 1, 1)), Color::white());
  EXPECT_EQ(contrastColor(Color(1, 1, 0, 0.1f)), Color::black());   // alpha is ignored
}

TEST(NamedColors, TableAndLookup) {
  EXPECT_EQ(*namedColor("red"), Color::fromRGBA8(255, 0, 0));
  EXPECT_EQ(*namedColor("RebeccaPurple"), Color::fromRGBA8(102, 51, 153));
  EXPECT_EQ(*namedColor("lightgoldenrodyellow"), Color::fromRGBA8(250, 250, 210));
  EXPECT_FALSE(namedColor("transparent").has_value());
  EXPECT_FALSE(namedColor("currentcolor").has_value());
  EXPECT_FALSE(namedColor("").has_value());
  EXPECT_FALSE(namedColor("reddish").has_value());
  EXPECT_FALSE(namedColor(std::string(300, 'a')).has_value());
  std::set<std::string> names;
  for (size_t i = 0; namedColorName(i)[0]; ++i) {
    names.insert(namedColorName(i));
    auto idx = namedColorIndex(namedColorName(i));
    ASSERT_TRUE(idx.has_value());
    EXPECT_EQ(*idx, i);
  }
  EXPECT_EQ(names.size(), 148u);   // CSS Color 4 §6.1 has 148 named colors
  EXPECT_STREQ(namedColorName(100000), "");
  EXPECT_EQ(*namedColor("aqua"), *namedColor("cyan"));
  EXPECT_EQ(*namedColor("grey"), *namedColor("gray"));
}

TEST(SystemColors, LightAndDark) {
  EXPECT_EQ(*systemColor("Canvas"), Color::fromRGBA8(255, 255, 255));
  EXPECT_EQ(*systemColor("canvas", true), Color::fromRGBA8(18, 18, 18));
  EXPECT_EQ(*systemColor("LinkText"), Color::fromRGBA8(0, 0, 238));
  EXPECT_EQ(*systemColor("linktext", true), Color::fromRGBA8(158, 158, 255));
  EXPECT_EQ(systemColor("highlight")->a8(), 153);   // rgba(128, 188, 254, 0.6)
  EXPECT_EQ(*systemColor("-webkit-focus-ring-color"), Color::fromRGBA8(0, 95, 204));
  EXPECT_FALSE(systemColor("red").has_value());
  EXPECT_FALSE(systemColor("").has_value());
}

TEST(ColorSerialize, ChromeLegacyForm) {
  EXPECT_EQ(Color::fromRGBA8(255, 0, 0).serialize(), "rgb(255, 0, 0)");
  EXPECT_EQ(Color::fromRGBA8(255, 0, 0, 170).serialize(), "rgba(255, 0, 0, 0.667)");
  EXPECT_EQ(Color::fromRGBA8(1, 2, 3, 128).serialize(), "rgba(1, 2, 3, 0.5)");
  EXPECT_EQ(Color::transparent().serialize(), "rgba(0, 0, 0, 0)");
}
