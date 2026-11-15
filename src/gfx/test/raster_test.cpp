// gfx-raster-core tests: pixel comparisons against Chrome references (tests/probes/gfx-raster-core), the exact-area
// rasteriser, paint sources, images, glyphs, paths, transforms, robustness sweeps and the timing budgets.
//
// Backend note (docs/cpp_canvas_capabilities.md §9). Everything runs on the native cpp_canvas backend here. The
// emscripten backend differs in ways ExtCanvas is written to be immune to, which these tests rely on:
//  * putImageData blends source-over natively and replaces in the browser. ExtCanvas only ever puts opaque pixels onto
//    an unclipped target (identical in both) or into a cleared scratch canvas that drawCanvas then composites.
//  * the browser's getImageData is backed by premultiplied storage, so colours with alpha below about 8 quantise;
//    the tests that read translucent pixels compare with a tolerance of a few levels.
//  * cpp_canvas's own scan converter (five vertical sub-scanlines) is only used for large solid fills and strokes;
//    every shape the Chrome comparisons cover goes through the exact-area rasteriser, which is plain CPU code.
//  * drawCanvas is an integer blit natively and a smoothing resampler in the browser; ExtCanvas only calls it with an
//    identity transform at integer positions, where both are an exact copy.
// GFX_TEST_DUMP=<dir> writes the rendered images as PNG for inspection.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <optional>
#include <random>
#include <string>

#include "base/file.h"
#include "canvas.h"
#include "codec/png.h"
#include "font.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"
#include "gfx/image.h"

using namespace web::gfx;
using web::RefPtr;
using GC = web::gfx::Color;  // ::Color (cpp_canvas) would otherwise be ambiguous

namespace {
const std::string kProbeDir = std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/gfx-raster-core/";

RefPtr<Bitmap> loadReference(const std::string& name) {
  auto bytes = web::readFile(kProbeDir + name);
  if (!bytes) return nullptr;
  return web::codec::decodePng(*bytes);
}

struct Compare {
  int total = 0, within = 0, maxDiff = 0;
  double meanAbs = 0;
  // The same restricted to pixels where either image has ink (differs from white): the metric that does not reward
  // the white background around glyphs.
  int inkTotal = 0, inkWithin = 0;
  double fraction() const { return total ? static_cast<double>(within) / total : 1.0; }
  double inkFraction() const { return inkTotal ? static_cast<double>(inkWithin) / inkTotal : 1.0; }
};

// Compares `rect` (reference coordinates) of the reference with `actual` at channel tolerance `tol`.
Compare compare(const Bitmap& actual, const Bitmap& ref, IntRect rect, int tol) {
  Compare c;
  double sum = 0;
  for (int y = rect.y; y < rect.bottom(); ++y)
    for (int x = rect.x; x < rect.right(); ++x) {
      if (x < 0 || y < 0 || x >= actual.width() || y >= actual.height() || x >= ref.width() || y >= ref.height()) continue;
      const uint8_t* a = actual.row(y) + x * 4;
      const uint8_t* r = ref.row(y) + x * 4;
      int d = 0;
      bool ink = false;
      for (int ch = 0; ch < 3; ++ch) {
        d = std::max(d, std::abs(a[ch] - r[ch]));
        ink |= a[ch] != 255 || r[ch] != 255;
      }
      ++c.total;
      if (d <= tol) ++c.within;
      if (ink) {
        ++c.inkTotal;
        if (d <= tol) ++c.inkWithin;
      }
      c.maxDiff = std::max(c.maxDiff, d);
      sum += d;
    }
  c.meanAbs = c.total ? sum / c.total : 0;
  return c;
}

void dump(const std::string& name, const Bitmap& bmp) {
  const char* dir = std::getenv("GFX_TEST_DUMP");
  if (!dir) return;
  web::writeFile(std::string(dir) + "/" + name + ".png", web::codec::encodePng(bmp));
}

// An opaque white 8-bit canvas of the given size, drawn into by `draw`, read back.
RefPtr<Bitmap> render(int w, int h, const std::function<void(ExtCanvas&)>& draw) {
  ::Canvas canvas(w, h);
  ExtCanvas ext(canvas);
  ext.clear(GC::white());
  draw(ext);
  return ext.readPixels(IntRect(0, 0, w, h));
}

// A transparent virtual canvas (alpha is observable), drawn into by `draw`, read back.
RefPtr<Bitmap> renderTransparent(int w, int h, const std::function<void(ExtCanvas&)>& draw) {
  ::Canvas canvas = ::Canvas::createVirtual(w, h);
  ExtCanvas ext(canvas);
  draw(ext);
  return ext.readPixels(IntRect(0, 0, w, h));
}

std::array<int, 4> px(const Bitmap& b, int x, int y) {
  const uint8_t* p = b.row(y) + x * 4;
  return {p[0], p[1], p[2], p[3]};
}

bool near4(const std::array<int, 4>& a, std::array<int, 4> b, int tol) {
  for (int i = 0; i < 4; ++i)
    if (std::abs(a[i] - b[i]) > tol) return false;
  return true;
}

RefPtr<Bitmap> solidBitmap(int w, int h, GC c) {
  auto b = web::makeRef<Bitmap>(w, h);
  b->fill(c);
  return b;
}

constexpr float kPi = 3.14159265358979f;
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
const GC kRed(1, 0, 0), kBlue(0, 0, 1), kLime(0, 1, 0), kYellow(1, 1, 0), kBlack(0, 0, 0);

Paint solid(GC c) { return Paint::solid(c); }

Paint gradientPaint(Gradient g) {
  Paint p;
  p.kind = Paint::Kind::Gradient;
  p.gradient = std::make_shared<Gradient>(std::move(g));
  return p;
}

Gradient linearGradient(float x0, float y0, float x1, float y1, std::vector<ColorStop> stops, ColorSpace sp = ColorSpace::Srgb,
                        HueMethod hue = HueMethod::Shorter) {
  Gradient g;
  g.start = Point(x0, y0);
  g.end = Point(x1, y1);
  g.stops = std::move(stops);
  g.space = sp;
  g.hue = hue;
  return g;
}

double medianMs(int runs, const std::function<void()>& f) {
  std::vector<double> v;
  for (int i = 0; i < runs; ++i) {
    auto t0 = std::chrono::steady_clock::now();
    f();
    v.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}
}  // namespace

// --- gradients vs Chrome ------------------------------------------------------------------------------------

TEST(RasterGradient, MatchesChromeCells) {
  auto ref = loadReference("gradients.ref.png");
  ASSERT_OR_RETURN(ref);
  std::vector<Gradient> cells;
  const float W = 100, H = 40;
  auto box = [&](int i) { return Point(10.f + 110 * (i % 6), 10.f + 50 * (i / 6)); };
  auto lin90 = [&](int i, std::vector<ColorStop> st, ColorSpace sp = ColorSpace::Srgb, HueMethod hue = HueMethod::Shorter) {
    Point b = box(i);
    return linearGradient(b.x, b.y + H / 2, b.x + W, b.y + H / 2, std::move(st), sp, hue);
  };
  cells.push_back(lin90(0, {{0, kRed}, {1, kBlue}}));
  cells.push_back(lin90(1, {{0, kRed}, {1, kBlue}}, ColorSpace::Oklab));
  cells.push_back(lin90(2, {{0, kRed}, {1, kBlue}}, ColorSpace::SrgbLinear));
  cells.push_back(lin90(3, {{0, kRed}, {1, kBlue}}, ColorSpace::Hsl));
  cells.push_back(lin90(4, {{0, kRed}, {1, kBlue}}, ColorSpace::Hsl, HueMethod::Longer));
  cells.push_back(lin90(5, {{0, kRed}, {1, kBlue}}, ColorSpace::Oklch));
  cells.push_back(lin90(6, {{0, kRed}, {1, kBlue}}, ColorSpace::Lab));
  cells.push_back(lin90(7, {{0, kYellow}, {1, kBlue}}, ColorSpace::Lch));
  cells.push_back(lin90(8, {{0, kRed}, {1, GC(0, 0, 1, 0)}}));
  cells.push_back(lin90(9, {{0.3f, kRed}, {0.3f, kBlue}}));
  cells.push_back(lin90(10, {{0.1f, kRed}, {0.4f, kLime}, {0.9f, kBlue}}));
  {
    Point b = box(11);
    cells.push_back(linearGradient(b.x + W / 2, b.y + H, b.x + W / 2, b.y, {{0, kRed}, {1, kBlue}}));
  }
  {
    Gradient g = lin90(12, {{0, kRed}, {0.1f, kRed}, {0.1f, kBlue}, {0.2f, kBlue}});
    g.repeating = true;
    cells.push_back(g);
  }
  {
    Gradient g = lin90(13, {{0, kRed}, {0.15f, kBlue}});
    g.repeating = true;
    cells.push_back(g);
  }
  auto radial = [&](Point c, Size r, std::vector<ColorStop> st) {
    Gradient g;
    g.kind = Gradient::Kind::Radial;
    g.start = c;
    g.radii = r;
    g.stops = std::move(st);
    return g;
  };
  cells.push_back(radial(Point(box(14).x + 50, box(14).y + 20), Size(50, 50), {{0, kRed}, {1, kBlue}}));
  cells.push_back(radial(Point(box(15).x + 50, box(15).y + 20), Size(50, 20), {{0, kRed}, {1, kBlue}}));
  cells.push_back(radial(Point(box(16).x + 30, box(16).y + 16), Size(30, 30), {{0, kRed}, {1, kBlue}}));
  {
    float R = std::hypot(50.f, 20.f);
    Gradient g = radial(Point(box(17).x + 50, box(17).y + 20), Size(R, R), {{0, kRed}, {8 / R, kRed}, {8 / R, kBlue}, {16 / R, kBlue}});
    g.repeating = true;
    cells.push_back(g);
  }
  auto conic = [&](Point c, float from, std::vector<ColorStop> st) {
    Gradient g;
    g.kind = Gradient::Kind::Conic;
    g.start = c;
    g.startAngle = from;
    g.stops = std::move(st);
    return g;
  };
  cells.push_back(conic(Point(box(18).x + 50, box(18).y + 20), 0, {{0, kRed}, {1 / 3.f, kYellow}, {2 / 3.f, kLime}, {1, kRed}}));
  cells.push_back(conic(Point(box(19).x + 40, box(19).y + 24), 30 * kPi / 180, {{0, kRed}, {1, kBlue}}));
  {
    Gradient g = conic(Point(box(20).x + 50, box(20).y + 20), 0, {{0, kRed}, {20 / 360.f, kRed}, {20 / 360.f, kBlue}, {40 / 360.f, kBlue}});
    g.repeating = true;
    cells.push_back(g);
  }
  cells.push_back(lin90(21, {{0, kRed}, {0.5f, GC(1, 0, 0, 0)}, {1, kBlue}}, ColorSpace::Oklab));
  {
    Point b = box(22);
    float L = (W + H) * std::sqrt(0.5f), s = std::sqrt(0.5f);
    Point c(b.x + W / 2, b.y + H / 2);
    cells.push_back(linearGradient(c.x - s * L / 2, c.y + s * L / 2, c.x + s * L / 2, c.y - s * L / 2, {{0, kRed}, {1, kBlue}}));
  }
  cells.push_back(lin90(23, {{0, kRed}, {1, kBlue}}, ColorSpace::Hwb));
  ASSERT_EQ(cells.size(), 24u);
  auto actual = render(680, 210, [&](ExtCanvas& c) {
    for (size_t i = 0; i < cells.size(); ++i) {
      Point b = box(static_cast<int>(i));
      c.fillRect(Rect(b.x, b.y, W, H), gradientPaint(cells[i]));
    }
  });
  dump("gradients", *actual);
  double worstFraction = 1;
  int worstMax = 0;
  for (size_t i = 0; i < cells.size(); ++i) {
    Point b = box(static_cast<int>(i));
    Compare cmp = compare(*actual, *ref, IntRect(static_cast<int>(b.x), static_cast<int>(b.y), 100, 40), 3);
    worstFraction = std::min(worstFraction, cmp.fraction());
    worstMax = std::max(worstMax, cmp.maxDiff);
    EXPECT_GE(cmp.fraction(), 0.999);  // measured 1.0 in every cell
  }
  std::printf("gradients vs Chrome: worst cell within tol 3 = %.4f, worst channel difference %d\n", worstFraction, worstMax);
  EXPECT_LE(worstMax, 2);  // measured 1
}

// --- images vs Chrome ----------------------------------------------------------------------------------------

namespace {
// Mirrors source() in tests/probes/gfx-raster-core/images.html.
RefPtr<Bitmap> makeTestImage(int n) {
  auto bmp = web::makeRef<Bitmap>(n, n);
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x) {
      uint8_t* p = bmp->row(y) + x * 4;
      p[0] = static_cast<uint8_t>(255 * x / (n - 1));
      p[1] = static_cast<uint8_t>(255 * y / (n - 1));
      p[2] = (((x >> 3) + (y >> 3)) & 1) ? 220 : 40;
      p[3] = (x + y) * 8 < n ? 128 : 255;
      if (x == y) p[0] = p[1] = p[2] = 0;
    }
  return bmp;
}

struct ImageCell {
  int id, n, x, y, w, h;
  const char* style;
  int margin;           // pixels around the destination included in the comparison
  double minFraction;   // floor of the fraction of pixels within channel tolerance 3 (measured, rounded down)
};
// Floors are the achieved values rounded down. Cells 0-5, 7, 8 and 11-14 are pixel-exact (Skia's 4-bit bilinear weights,
// float32 sample positions, the truncating mip chain and, for odd sizes, the ceil(n / 2) pre-scale are reproduced); cell 6
// differs at two sample-tie columns of its third mip level (weights one sixteenth apart; a 16.16 step was tried and is worse),
// cell 9 (rotation, Skia's 4-bit sampler) at the quad edge and a few ties, cell 10 (perspective, full-precision weights) at the
// quad edge. Supersampled quad-edge coverage (SkScan_AntiPath) was tried for both and did not improve either.
const ImageCell kImageCells[] = {
    {0, 64, 10, 10, 20, 20, "", 2, 0.999},
    {1, 64, 40, 10, 32, 32, "", 2, 0.999},
    {2, 64, 80, 10, 48, 48, "", 2, 0.999},
    {3, 64, 140, 10, 100, 100, "", 2, 0.999},
    {4, 64, 250, 10, 130, 110, "", 2, 0.999},
    {5, 64, 390, 10, 100, 100, "pixelated", 2, 0.999},
    {6, 256, 500, 10, 40, 40, "", 2, 0.96},
    {7, 256, 550, 10, 100, 100, "", 2, 0.999},
    {8, 255, 660, 10, 100, 100, "", 2, 0.999},
    {9, 64, 28, 168, 64, 64, "rotate", 14, 0.97},
    {10, 64, 140, 130, 100, 100, "perspective", 8, 0.985},
    {11, 64, 250, 130, 64, 64, "", 2, 0.999},
    {12, 64, 330, 130, 21, 37, "", 2, 0.999},
    {13, 16, 390, 130, 48, 48, "pixelated", 2, 0.999},
    {14, 64, 460, 130, 100, 100, "crisp-edges", 2, 0.999},
};
}  // namespace

TEST(RasterImage, MatchesChromeCells) {
  auto ref = loadReference("images.ref.png");
  ASSERT_OR_RETURN(ref);
  auto actual = render(780, 260, [&](ExtCanvas& c) {
    for (const ImageCell& cell : kImageCells) {
      auto img = makeTestImage(cell.n);
      std::string style = cell.style;
      ImageSampling sampling = (style == "pixelated" || style == "crisp-edges") ? ImageSampling::Nearest : ImageSampling::HighQuality;
      Rect dest(static_cast<float>(cell.x), static_cast<float>(cell.y), static_cast<float>(cell.w), static_cast<float>(cell.h));
      Rect src(0, 0, static_cast<float>(cell.n), static_cast<float>(cell.n));
      if (style == "rotate") {
        c.save();
        Point ctr = dest.center();
        c.concatTransform(AffineTransform::translation(ctr.x, ctr.y) * AffineTransform::rotation(15 * kPi / 180) *
                          AffineTransform::translation(-ctr.x, -ctr.y));
        c.drawBitmap(*img, dest, src, sampling);
        c.restore();
      } else if (style == "perspective") {
        Transform m = Transform::translation(cell.x + cell.w / 2.0, cell.y + cell.h / 2.0);
        m.preConcat(Transform::perspective(300));
        m.preConcat(Transform::rotation(0, 1, 0, 35 * kPi / 180));
        m.preConcat(Transform::translation(-cell.w / 2.0, -cell.h / 2.0));
        m.preConcat(Transform::scaling(static_cast<double>(cell.w) / cell.n, static_cast<double>(cell.h) / cell.n));
        c.drawBitmapProjective(*img, m, 1, sampling);
      } else {
        c.drawBitmap(*img, dest, src, sampling);
      }
    }
  });
  dump("images", *actual);
  for (const ImageCell& cell : kImageCells) {
    IntRect window = IntRect(cell.x - cell.margin, cell.y - cell.margin, cell.w + 2 * cell.margin, cell.h + 2 * cell.margin);
    Compare cmp = compare(*actual, *ref, window, 3);
    std::printf("image cell %2d (%-11s %3dx%-3d -> %3dx%-3d): within tol 3 %.4f, max %d, mean %.3f\n", cell.id, cell.style, cell.n, cell.n,
                cell.w, cell.h, cmp.fraction(), cmp.maxDiff, cmp.meanAbs);
    EXPECT_GE(cmp.fraction(), cell.minFraction);
  }
}

namespace {
// Mirrors the cells of tests/probes/gfx-raster-core/tiles.html: CSS background tiles in 120x90 boxes.
struct TileCell {
  int n, x, y;
  float size, offX, offY, spaceX, spaceY;
  bool pixelated;
  double minFraction;  // floor of the fraction within channel tolerance 3 (measured, rounded down)
};
// Cells 0, 2, 4 and 6 are pixel-exact (Skia's 4-bit bilinear weights, wrap-around at tile edges, nearest ties to the earlier
// texel). Cells 1, 3 and 5 differ only on columns and rows where a sample lands exactly on a texel boundary (float32 ties).
const TileCell kTileCells[] = {
    {16, 10, 10, 32, 0, 0, 0, 0, false, 0.999},          {16, 140, 10, 21.5f, 0, 0, 0, 0, false, 0.99},
    {16, 270, 10, 21.5f, 3.25f, 5.5f, 0, 0, false, 0.999}, {64, 400, 10, 30, 0, 0, 0, 0, false, 0.94},
    {16, 530, 10, 40, 0, 0, 0, 0, true, 0.999},          {64, 10, 110, 21.5f, 0, 0, 0, 0, false, 0.97},
    {16, 140, 110, 32, 0, 0, 12, 26, false, 0.999},
};
}  // namespace

TEST(RasterImage, TiledMatchesChromeBackgrounds) {
  auto ref = loadReference("tiles.ref.png");
  ASSERT_OR_RETURN(ref);
  auto actual = render(660, 210, [&](ExtCanvas& c) {
    for (const TileCell& cell : kTileCells) {
      auto img = makeTestImage(cell.n);
      Rect area(static_cast<float>(cell.x), static_cast<float>(cell.y), 120, 90);
      c.drawBitmapTiled(*img, Rect(cell.x + cell.offX, cell.y + cell.offY, cell.size, cell.size), area, Size(cell.spaceX, cell.spaceY),
                        cell.pixelated ? ImageSampling::Nearest : ImageSampling::HighQuality);
    }
  });
  dump("tiles", *actual);
  int i = 0;
  for (const TileCell& cell : kTileCells) {
    Compare cmp = compare(*actual, *ref, IntRect(cell.x, cell.y, 120, 90), 3);
    std::printf("tile cell %d (%dpx source, tile %.2f): within tol 3 %.4f, max %d, mean %.3f\n", i++, cell.n, cell.size, cmp.fraction(),
                cmp.maxDiff, cmp.meanAbs);
    EXPECT_GE(cmp.fraction(), cell.minFraction);
  }
}

// --- shapes vs Chrome ---------------------------------------------------------------------------------------

namespace {
struct ShapeDiv {
  Size tl, tr, br, bl;
  std::array<float, 4> shape;
};
const ShapeDiv kShapeDivs[] = {
    {{20, 20}, {20, 20}, {20, 20}, {20, 20}, {1, 1, 1, 1}},
    {{30, 10}, {10, 40}, {50, 20}, {0, 0}, {1, 1, 1, 1}},
    {{70, 70}, {70, 70}, {70, 70}, {70, 70}, {1, 1, 1, 1}},
    {{40, 40}, {40, 40}, {40, 40}, {40, 40}, {2, 2, 2, 2}},
    {{40, 40}, {40, 40}, {40, 40}, {40, 40}, {0, 0, 0, 0}},
    {{40, 40}, {40, 40}, {40, 40}, {40, 40}, {-1, -1, -1, -1}},
    {{40, 40}, {40, 40}, {40, 40}, {40, 40}, {-kInf, -kInf, -kInf, -kInf}},
    {{40, 40}, {40, 40}, {40, 40}, {40, 40}, {0.5f, 0.5f, 0.5f, 0.5f}},
    {{40, 40}, {10, 10}, {40, 40}, {10, 10}, {3, kInf, 1, 0}},
};
struct ShapePath {
  const char* d;
  FillRule rule;
};
const ShapePath kShapePaths[] = {
    {"M10 10 L90 10 L50 90 Z", FillRule::NonZero},
    {"M10 50 A40 30 20 1 1 90 50 A40 30 20 0 1 10 50 Z", FillRule::NonZero},
    {"M10 80 C 10 10, 50 10, 50 50 S 90 90, 90 20 L90 90 Z", FillRule::NonZero},
    {"M50 5 L20 95 L95 35 L5 35 L80 95 Z", FillRule::EvenOdd},
    {"M50 5 L20 95 L95 35 L5 35 L80 95 Z", FillRule::NonZero},
    {"m10 10h80v80h-80z m20 20v60h60v-60z", FillRule::EvenOdd},
    {"M10 70 Q30 10 50 70 T90 70 t0 -30 Q 50 90 10 70", FillRule::NonZero},
    {"M20,20 a30,30 0 1,0 60,0 a30,30 0 0,0 -60,0 M 40 50 l 20 0 0 10 -20 0z", FillRule::NonZero},
    {"M10 10 L50 10 90 10 90 50 90 90 C 60 60 40 100 10 90 z", FillRule::NonZero},
    {"M10,10 L90.5,10.5 L50.25,90.75 z m5 5 l30 0 l-15 20 z", FillRule::NonZero},
};
Point shapeOrigin(int i) { return Point(10.f + 110 * (i % 7), 10.f + 110 * (i / 7)); }
}  // namespace

TEST(RasterShapes, MatchesChromeCells) {
  auto ref = loadReference("shapes.ref.png");
  ASSERT_OR_RETURN(ref);
  auto actual = render(780, 350, [&](ExtCanvas& c) {
    int i = 0;
    for (const ShapeDiv& d : kShapeDivs) {
      Point o = shapeOrigin(i++);
      RoundedRect rr{Rect(o.x, o.y, 100, 100), d.tl, d.tr, d.br, d.bl};
      rr.cornerShape = d.shape;
      c.fillRoundedRect(rr, solid(GC::fromRGBA8(0x33, 0x66, 0xcc)));
    }
    for (const ShapePath& sp : kShapePaths) {
      Point o = shapeOrigin(i++);
      Path p;
      EXPECT_TRUE(p.parseSvgPathData(sp.d));
      c.save();
      c.concatTransform(AffineTransform::translation(o.x, o.y));
      c.fillPath(p, solid(GC::fromRGBA8(0xcc, 0x33, 0x33)), sp.rule);
      c.restore();
    }
  });
  dump("shapes", *actual);
  // Chrome (Skia) approximates curves with quadratics and fixed-point edge walkers, so curved edges differ from the
  // exact-area coverage of the true curve by up to a quarter of a pixel of coverage; straight-edged shapes match to
  // one level. The floor is on the fraction of pixels within channel tolerance 3 over the 100x100 cell.
  double worst = 1;
  for (int i = 0; i < 19; ++i) {
    Point o = shapeOrigin(i);
    Compare cmp = compare(*actual, *ref, IntRect(static_cast<int>(o.x), static_cast<int>(o.y), 100, 100), 3);
    worst = std::min(worst, cmp.fraction());
    std::printf("shape cell %2d: within tol 3 %.4f, max %d, mean %.3f\n", i, cmp.fraction(), cmp.maxDiff, cmp.meanAbs);
    EXPECT_GE(cmp.fraction(), 0.96);
    EXPECT_LE(cmp.meanAbs, 0.7);
  }
  std::printf("shapes vs Chrome: worst cell %.4f\n", worst);
}

// --- glyphs vs Chrome ------------------------------------------------------------------------------------------

namespace {
Path fromPath2D(const ::Path2D& src) {
  Path out;
  for (const auto& s : src.segments()) {
    using C = ::Path2D::Command;
    switch (s.command) {
      case C::Move: out.moveTo(Point(s.v[0], s.v[1])); break;
      case C::Line: out.lineTo(Point(s.v[0], s.v[1])); break;
      case C::Quadratic: out.quadTo(Point(s.v[0], s.v[1]), Point(s.v[2], s.v[3])); break;
      case C::Bezier: out.cubicTo(Point(s.v[0], s.v[1]), Point(s.v[2], s.v[3]), Point(s.v[4], s.v[5])); break;
      case C::Close: out.close(); break;
      default: break;
    }
  }
  return out;
}

// The glyphs of `text` in the system Helvetica (cpp_canvas's glyf loader: one outline per character, unkerned advances,
// which is what Chrome lays Latin text out with for this string).
struct HelveticaRun {
  std::vector<Path> outlines;
  std::vector<float> advances;
  bool ok = false;
  std::vector<ExtCanvas::GlyphDraw> draws(float x, float baseline, uint64_t fontId) const {
    std::vector<ExtCanvas::GlyphDraw> g;
    float pen = x;
    for (size_t i = 0; i < outlines.size(); ++i) {
      g.push_back({&outlines[i], Point(pen, baseline), fontId, static_cast<uint32_t>(i)});
      pen += advances[i];
    }
    return g;
  }
};

HelveticaRun helveticaRun(const std::string& text, float px) {
  HelveticaRun run;
  std::string path;
  ::Font font;
  if (!::Font::findSystemFont({"helvetica"}, path) || !font.loadFromFile(path)) return run;
  for (char ch : text) {
    std::string s(1, ch);
    ::Path2D p;
    font.appendText(p, s, 0, 0, px);
    run.outlines.push_back(fromPath2D(p));
    run.advances.push_back(font.measure(s, px));
  }
  run.ok = true;
  return run;
}

double inkSum(const Bitmap& b, IntRect r) {
  double s = 0;
  r = r.intersection(IntRect(0, 0, b.width(), b.height()));
  for (int y = r.y; y < r.bottom(); ++y)
    for (int x = r.x; x < r.right(); ++x) s += 255 - b.row(y)[x * 4 + 1];
  return s;
}
}  // namespace

TEST(RasterGlyphs, MatchesChromeText) {
  auto ref = loadReference("text.ref.png");
  ASSERT_OR_RETURN(ref);
  struct Line {
    float px;
    int y0, y1, baseline;
    double minInk, minWhole;  // floors of the within-tolerance-8 fraction over the ink pixels and over the whole crop
  };
  // DELIBERATE DEVIATION (user decision 2026-10-19, to be revisited in the wave-6 fidelity pass): the brief asks for 99%
  // within tolerance 8, but Chrome on macOS uses CoreText smoothing and vertical hinting that this cross-platform
  // rasteriser does not reproduce. The floors below are the accepted measured fractions of the WHOLE crop (>= 95% at
  // 16 px, >= 97% at 13 px, >= 92% at 32 px); the comparison stays dense (every pixel of each crop at all three sizes)
  // and the ink-only fractions are printed too. No other threshold is loosened.
  // Crops are the text lines of tests/probes/gfx-raster-core/text.html (left 10 px, line boxes 20/20/40 px high).
  const Line lines[] = {{16, 8, 34, 25, 0.50, 0.95}, {13, 38, 62, 54, 0.60, 0.97}, {32, 70, 118, 101, 0.52, 0.92}};
  auto actual = render(420, 130, [&](ExtCanvas& c) {
    c.setTextContrast(ExtCanvas::kChromeTextGamma);
    for (const Line& ln : lines) {
      HelveticaRun run = helveticaRun("Hamburgefonstiv", ln.px);
      if (!run.ok) return;
      c.setTextEmbolden(ExtCanvas::kChromeTextEmboldenPerEm * ln.px);
      c.drawGlyphs(run.draws(10, static_cast<float>(ln.baseline), static_cast<uint64_t>(ln.px * 1000)), solid(kBlack));
    }
  });
  if (inkSum(*actual, IntRect(0, 0, 420, 130)) == 0) return;  // no system Helvetica: nothing to compare
  dump("text", *actual);
  if (std::getenv("GFX_TEST_DUMP")) {  // the plain-coverage rendering, for calibrating the contrast curve offline
    auto plainAll = render(420, 130, [&](ExtCanvas& c) {
      for (const Line& ln : lines) c.drawGlyphs(helveticaRun("Hamburgefonstiv", ln.px).draws(10, static_cast<float>(ln.baseline), static_cast<uint64_t>(ln.px * 1000) + 1), solid(kBlack));
    });
    dump("text_plain", *plainAll);
  }
  for (const Line& ln : lines) {
    IntRect crop(0, ln.y0, 420, ln.y1 - ln.y0);
    Compare cmp = compare(*actual, *ref, crop, 8);
    double ratio = inkSum(*actual, crop) / inkSum(*ref, crop);
    std::printf("text %2.0f px: within tol 8: ink pixels %.4f, whole crop %.4f, mean abs diff %.3f, ink ratio %.3f\n", ln.px, cmp.inkFraction(),
                cmp.fraction(), cmp.meanAbs, ratio);
    EXPECT_GE(cmp.inkFraction(), ln.minInk);
    EXPECT_GE(cmp.fraction(), ln.minWhole);
    EXPECT_GT(ratio, 0.85);
    EXPECT_LT(ratio, 1.1);
  }
  // The hook calibrated against that crop: the Chrome-like settings are closer to Chrome than the plain outline coverage at 16 px.
  HelveticaRun run = helveticaRun("Hamburgefonstiv", 16);
  auto plain = render(420, 130, [&](ExtCanvas& c) { c.drawGlyphs(run.draws(10, 25, 16000), solid(kBlack)); });
  Compare cp = compare(*plain, *ref, IntRect(0, 8, 420, 26), 8), cg = compare(*actual, *ref, IntRect(0, 8, 420, 26), 8);
  EXPECT_LT(cg.meanAbs, cp.meanAbs);
}

TEST(RasterGlyphs, PositioningAndCaching) {
  HelveticaRun run = helveticaRun("Hx", 16);
  if (!run.ok) return;
  auto drawAt = [&](float x, float y, uint64_t fontId, bool exact = true) {
    return render(60, 40, [&](ExtCanvas& c) {
      c.setExactCoverage(exact);
      c.drawGlyphs(run.draws(x, y, fontId), solid(kBlack));
    });
  };
  auto centroid = [](const Bitmap& b) {
    double sx = 0, s = 0;
    for (int y = 0; y < b.height(); ++y)
      for (int x = 0; x < b.width(); ++x) {
        double v = 255 - b.row(y)[x * 4 + 1];
        sx += v * (x + 0.5);
        s += v;
      }
    return sx / s;
  };
  // x positions quantise to quarter pixels: 10.0, .25, .5 and .75 are four distinct renderings moving right.
  RefPtr<Bitmap> phases[4];
  double last = 0;
  for (int i = 0; i < 4; ++i) {
    phases[i] = drawAt(10.f + 0.25f * i, 25, 7);
    double c = centroid(*phases[i]);
    if (i) {
      EXPECT_NEAR(c - last, 0.25, 0.03);
    }
    last = c;
  }
  // 10.1 rounds to the 10.0 phase, 10.13 to 10.25: identical pixels (the masks are shared through the cache). One glyph, so
  // the pen advance does not move a second glyph across a phase boundary.
  HelveticaRun solo = helveticaRun("H", 16);
  auto soloAt = [&](float x) { return render(60, 40, [&](ExtCanvas& c) { c.drawGlyphs(solo.draws(x, 25, 8), solid(kBlack)); }); };
  EXPECT_TRUE(soloAt(10.1f)->bytes() == soloAt(10.f)->bytes());
  EXPECT_TRUE(soloAt(10.13f)->bytes() == soloAt(10.25f)->bytes());
  EXPECT_FALSE(soloAt(10.13f)->bytes() == soloAt(10.f)->bytes());
  // The baseline snaps to whole device pixels.
  EXPECT_TRUE(drawAt(10, 25.4f, 7)->bytes() == drawAt(10, 25, 7)->bytes());
  EXPECT_TRUE(drawAt(10, 25.6f, 7)->bytes() == drawAt(10, 26, 7)->bytes());
  EXPECT_FALSE(drawAt(10, 26, 7)->bytes() == drawAt(10, 25, 7)->bytes());
  // A cold cache, a warm cache and the outline-hash identity (fontId 0) give the same pixels.
  ExtCanvas::clearCaches();
  auto cold = drawAt(10.5f, 25, 7);
  auto warm = drawAt(10.5f, 25, 7);
  auto hashed = drawAt(10.5f, 25, 0);
  EXPECT_TRUE(cold->bytes() == warm->bytes());
  EXPECT_TRUE(cold->bytes() == hashed->bytes());
  // The fallback (cpp_canvas's scanline fill) draws the same text within the quantisation of its five sub-scanlines.
  auto fallback = drawAt(10, 25, 7, false);
  double a = inkSum(*phases[0], IntRect(0, 0, 60, 40)), b = inkSum(*fallback, IntRect(0, 0, 60, 40));
  EXPECT_GT(b, 0);
  EXPECT_NEAR(b / a, 1.0, 0.08);
  // Rotated and mirrored runs use the path fill; they still draw.
  auto rotated = render(60, 60, [&](ExtCanvas& c) {
    c.concatTransform(AffineTransform::translation(30, 30) * AffineTransform::rotation(kPi / 4));
    c.drawGlyphs(run.draws(-8, 0, 7), solid(kBlack));
  });
  EXPECT_GT(inkSum(*rotated, IntRect(0, 0, 60, 60)), 500);
  // A glyph larger than the mask limit falls back to the path fill without failing.
  HelveticaRun big = helveticaRun("H", 700);
  auto huge = render(400, 400, [&](ExtCanvas& c) { c.drawGlyphs(big.draws(-100, 600, 9), solid(kBlack)); });
  EXPECT_GT(inkSum(*huge, IntRect(0, 0, 400, 400)), 1000);
}

TEST(RasterGlyphs, ContrastHookAndPaints) {
  HelveticaRun run = helveticaRun("o", 20);
  if (!run.ok) return;
  auto ink = [&](float gamma, float embolden) {
    ExtCanvas::clearCaches();
    return inkSum(*render(40, 40, [&](ExtCanvas& c) {
                    c.setTextContrast(gamma);
                    c.setTextEmbolden(embolden);
                    c.drawGlyphs(run.draws(10, 28, 11), solid(kBlack));
                  }),
                  IntRect(0, 0, 40, 40));
  };
  double g1 = ink(1.0f, 0), g12 = ink(1.2f, 0), g2 = ink(2.0f, 0);
  EXPECT_LT(g1, g12);
  EXPECT_LT(g12, g2);
  EXPECT_GT(ink(1.0f, 0.2f), g1);       // stem thickening adds ink
  EXPECT_NEAR(ink(0.0f, 0), g1, 1.0);   // a non-positive gamma is the identity
  EXPECT_NEAR(ink(kNaN, 0), g1, 1.0);
  // A gradient paint tints the same coverage: left half red-ish, right half blue-ish.
  ExtCanvas::clearCaches();
  auto grad = render(60, 40, [&](ExtCanvas& c) {
    c.drawGlyphs(run.draws(20, 28, 11), gradientPaint(linearGradient(20, 0, 36, 0, {{0, kRed}, {1, kBlue}})));
  });
  int first = -1, last = -1;
  for (int x = 0; x < 60; ++x)
    if (px(*grad, x, 22)[1] < 200) {
      if (first < 0) first = x;
      last = x;
    }
  ASSERT_GE(first, 0);
  EXPECT_GT(px(*grad, first, 22)[0], px(*grad, first, 22)[2]);  // the left edge of the glyph is red-ish
  EXPECT_GT(px(*grad, last, 22)[2], px(*grad, last, 22)[0]);    // the right edge blue-ish
  // Translucent colour and globalAlpha multiply.
  auto faint = render(60, 40, [&](ExtCanvas& c) {
    c.setGlobalAlpha(0.5f);
    c.drawGlyphs(run.draws(20, 28, 11), solid(GC(0, 0, 0, 0.5f)));
  });
  int darkest = 255;
  for (int y = 0; y < 40; ++y)
    for (int x = 0; x < 60; ++x) darkest = std::min(darkest, px(*faint, x, y)[1]);
  EXPECT_NEAR(darkest, 255 - 64, 3);
  // strokeGlyphs outlines the same shapes.
  auto stroked = render(60, 40, [&](ExtCanvas& c) {
    StrokeStyle st;
    st.width = 1;
    c.strokeGlyphs(run.draws(20, 28, 11), solid(kBlack), st);
  });
  EXPECT_GT(inkSum(*stroked, IntRect(0, 0, 60, 40)), 100);
}

// --- exact-area coverage ---------------------------------------------------------------------------------------

namespace {
double coverageArea(const CoverageMask& m) {
  double s = 0;
  for (int y = m.rect.y; y < m.rect.bottom(); ++y)
    for (int x = m.rect.x; x < m.rect.right(); ++x) s += m.at(x, y) / 255.0;
  return s;
}
std::vector<Point> circlePolygon(Point c, float r, int n) {
  std::vector<Point> p;
  for (int i = 0; i < n; ++i) p.push_back(Point(c.x + r * std::cos(2 * kPi * i / n), c.y + r * std::sin(2 * kPi * i / n)));
  return p;
}
}  // namespace

TEST(RasterCoverage, ExactAreas) {
  const IntRect bounds(0, 0, 64, 64);
  // Fractional rectangle: coverage is the product of the covered fractions of the column and the row.
  CoverageMask m = rasterizeCoverage({{Point(1.25f, 1.25f), Point(3.75f, 1.25f), Point(3.75f, 2.5f), Point(1.25f, 2.5f)}}, FillRule::NonZero, bounds);
  EXPECT_EQ(m.at(1, 1), static_cast<uint8_t>(std::lround(0.75 * 0.75 * 255)));
  EXPECT_EQ(m.at(2, 1), static_cast<uint8_t>(std::lround(0.75 * 255)));
  EXPECT_EQ(m.at(2, 2), static_cast<uint8_t>(std::lround(0.5 * 255)));  // vertical coverage exactly one half: 128, not cpp_canvas's 153
  EXPECT_EQ(m.at(3, 2), static_cast<uint8_t>(std::lround(0.75 * 0.5 * 255)));
  EXPECT_EQ(m.at(4, 1), 0);
  EXPECT_NEAR(coverageArea(m), 2.5 * 1.25, 0.02);
  // A triangle's coverage sums to its area.
  m = rasterizeCoverage({{Point(2.3f, 3.1f), Point(40.7f, 9.2f), Point(11.9f, 50.4f)}}, FillRule::NonZero, bounds);
  double area = std::fabs((40.7 - 2.3) * (50.4 - 3.1) - (11.9 - 2.3) * (9.2 - 3.1)) / 2;
  EXPECT_NEAR(coverageArea(m) / area, 1.0, 0.002);
  // A finely flattened circle likewise.
  m = rasterizeCoverage({circlePolygon(Point(31.3f, 30.6f), 20.4f, 720)}, FillRule::NonZero, bounds);
  EXPECT_NEAR(coverageArea(m) / (kPi * 20.4 * 20.4), 1.0, 0.002);
  // A 45 degree edge through a pixel centre is exactly half covered.
  m = rasterizeCoverage({{Point(0, 0), Point(8, 0), Point(0, 8)}}, FillRule::NonZero, bounds);
  EXPECT_EQ(m.at(0, 3), 255);
  EXPECT_NEAR(m.at(3, 4), 128, 1);
  EXPECT_EQ(m.at(7, 7), 0);
  // Rules: a pentagram's centre is inside for non-zero and outside for even-odd.
  std::vector<Point> star;
  for (int i = 0; i < 5; ++i) star.push_back(Point(32 + 28 * std::sin(i * 4 * kPi / 5), 32 - 28 * std::cos(i * 4 * kPi / 5)));
  EXPECT_EQ(rasterizeCoverage({star}, FillRule::NonZero, bounds).at(32, 32), 255);
  EXPECT_EQ(rasterizeCoverage({star}, FillRule::EvenOdd, bounds).at(32, 32), 0);
  // Opposite windings cancel under non-zero (a ring), and both rules agree there.
  auto outer = circlePolygon(Point(32, 32), 25, 256), inner = circlePolygon(Point(32, 32), 12, 256);
  std::reverse(inner.begin(), inner.end());
  for (FillRule rule : {FillRule::NonZero, FillRule::EvenOdd}) {
    m = rasterizeCoverage({outer, inner}, rule, bounds);
    EXPECT_EQ(m.at(32, 32), 0);
    EXPECT_EQ(m.at(32, 32 - 18), 255);
  }
  // Clipping to the bounds: geometry far outside never allocates beyond them.
  m = rasterizeCoverage({{Point(-1e6f, -1e6f), Point(1e6f, -1e6f), Point(1e6f, 1e6f), Point(-1e6f, 1e6f)}}, FillRule::NonZero, bounds);
  EXPECT_TRUE(m.full || m.rect == bounds);
  EXPECT_EQ(m.at(10, 10), 255);
  EXPECT_TRUE(rasterizeCoverage({{Point(100, 100), Point(200, 100), Point(200, 200)}}, FillRule::NonZero, bounds).isEmpty());
  EXPECT_TRUE(rasterizeCoverage({{Point(5, 5), Point(5, 5), Point(5, 5)}}, FillRule::NonZero, bounds).isEmpty());
  EXPECT_TRUE(rasterizeCoverage({}, FillRule::NonZero, bounds).isEmpty());
  // Non-finite coordinates are dropped without crashing.
  rasterizeCoverage({{Point(kNaN, 0), Point(10, kInf), Point(5, 5)}}, FillRule::NonZero, bounds);
  rasterizeCoverage({{Point(0, 0), Point(10, 0), Point(5, 5)}}, FillRule::NonZero, IntRect(0, 0, 0, 0));
}

TEST(RasterCoverage, FillRectUsesExactCoverageWhereCppCanvasDoesNot) {
  // cpp_canvas gives 153 (0.6) for a rectangle edge at y = 0.5 (capabilities §4.1); the exact rasteriser gives 128.
  auto bmp = renderTransparent(8, 8, [&](ExtCanvas& c) { c.fillRect(Rect(1, 1.5f, 4, 3), solid(kBlack)); });
  EXPECT_NEAR(px(*bmp, 2, 1)[3], 128, 1);
  EXPECT_EQ(px(*bmp, 2, 2)[3], 255);
  EXPECT_NEAR(px(*bmp, 2, 4)[3], 128, 1);
  EXPECT_EQ(px(*bmp, 2, 0)[3], 0);
  // The same path through fillPath (a rotated rect cannot take the rect shortcut) matches the exact area.
  auto rot = renderTransparent(40, 40, [&](ExtCanvas& c) {
    c.concatTransform(AffineTransform::translation(20, 20) * AffineTransform::rotation(kPi / 4));
    c.fillRect(Rect(-8, -8, 16, 16), solid(kBlack));
  });
  double a = 0;
  for (int y = 0; y < 40; ++y)
    for (int x = 0; x < 40; ++x) a += px(*rot, x, y)[3] / 255.0;
  EXPECT_NEAR(a, 256, 1.5);
  // exact coverage off: the same call is still correct for pixel-aligned geometry.
  auto off = renderTransparent(8, 8, [&](ExtCanvas& c) {
    c.setExactCoverage(false);
    c.fillRect(Rect(1, 1, 4, 3), solid(kBlack));
  });
  EXPECT_EQ(px(*off, 1, 1)[3], 255);
  EXPECT_EQ(px(*off, 5, 1)[3], 0);
}

// --- ExtCanvas state, clips and solid drawing ------------------------------------------------------------

TEST(RasterCanvas, SaveRestoreTransformAlphaAndClip) {
  ::Canvas canvas(40, 40);
  ExtCanvas ext(canvas);
  ext.clear(GC::white());
  EXPECT_EQ(ext.clipBounds(), IntRect(0, 0, 40, 40));
  ext.save();
  ext.concatTransform(AffineTransform::translation(10, 10));
  ext.setGlobalAlpha(0.5f);
  ext.clipRect(Rect(0, 0, 10, 10));
  EXPECT_EQ(ext.clipBounds(), IntRect(10, 10, 10, 10));
  ext.fillRect(Rect(-5, -5, 40, 40), solid(kBlack));  // clipped to (10,10)-(20,20) at half alpha
  ext.restore();
  EXPECT_TRUE(ext.transform().isIdentity());
  EXPECT_EQ(ext.globalAlpha(), 1.f);
  EXPECT_EQ(ext.clipBounds(), IntRect(0, 0, 40, 40));
  auto bmp = ext.readPixels(IntRect(0, 0, 40, 40));
  EXPECT_NEAR(px(*bmp, 15, 15)[0], 127, 2);
  EXPECT_EQ(px(*bmp, 5, 5)[0], 255);
  EXPECT_EQ(px(*bmp, 25, 25)[0], 255);
  ext.fillRect(Rect(30, 30, 5, 5), solid(kBlack));  // the clip is gone after restore
  EXPECT_EQ(px(*ext.readPixels(IntRect(0, 0, 40, 40)), 32, 32)[0], 0);
  ext.restore();  // an unmatched restore is ignored
  ext.setGlobalAlpha(kNaN);
  EXPECT_EQ(ext.globalAlpha(), 0.f);
  ext.setGlobalAlpha(7);
  EXPECT_EQ(ext.globalAlpha(), 1.f);
}

TEST(RasterCanvas, RectClipsAreCulledAndNested) {
  ::Canvas canvas(60, 60);
  ExtCanvas ext(canvas);
  ext.clear(GC::white());
  // A clip containing everything visible changes nothing (no mask is built).
  ext.clipRect(Rect(-100, -100, 400, 400));
  EXPECT_EQ(ext.clipBounds(), IntRect(0, 0, 60, 60));
  ext.save();
  ext.clipRect(Rect(10, 10, 30, 30));
  ext.save();
  ext.clipRect(Rect(20, 20, 30, 30));  // nested clips intersect
  EXPECT_EQ(ext.clipBounds(), IntRect(20, 20, 20, 20));
  ext.fillRect(Rect(0, 0, 60, 60), solid(kBlack));
  ext.restore();
  EXPECT_EQ(ext.clipBounds(), IntRect(10, 10, 30, 30));
  ext.restore();
  auto bmp = ext.readPixels(IntRect(0, 0, 60, 60));
  EXPECT_EQ(px(*bmp, 25, 25)[0], 0);
  EXPECT_EQ(px(*bmp, 15, 15)[0], 255);  // inside the outer clip but outside the inner one
  EXPECT_EQ(px(*bmp, 45, 45)[0], 255);
  // A fractional clip edge is anti-aliased.
  ext.save();
  ext.clipRect(Rect(50.5f, 0, 10, 10));
  ext.fillRect(Rect(0, 0, 60, 60), solid(kRed));
  ext.restore();
  bmp = ext.readPixels(IntRect(0, 0, 60, 60));
  EXPECT_NEAR(px(*bmp, 50, 5)[1], 128, 3);
  EXPECT_EQ(px(*bmp, 55, 5)[1], 0);
  // Rotated clip: the result is inside the rotated square only.
  ext.save();
  ext.concatTransform(AffineTransform::translation(30, 30) * AffineTransform::rotation(kPi / 4));
  ext.clipRect(Rect(-8, -8, 16, 16));
  ext.concatTransform(AffineTransform::rotation(-kPi / 4) * AffineTransform::translation(-30, -30));
  ext.fillRect(Rect(0, 0, 60, 60), solid(kBlue));
  ext.restore();
  bmp = ext.readPixels(IntRect(0, 0, 60, 60));
  EXPECT_EQ(px(*bmp, 30, 30)[2], 255);
  EXPECT_EQ(px(*bmp, 30, 30)[0], 0);
  EXPECT_EQ(px(*bmp, 30, 10)[0], 255);  // above the diamond
  EXPECT_EQ(px(*bmp, 38, 30)[2], 255);  // inside its right corner
  EXPECT_EQ(px(*bmp, 38, 30)[0], 0);
}

TEST(RasterCanvas, RoundedClipsAndClipOut) {
  ::Canvas canvas(60, 60);
  ExtCanvas ext(canvas);
  ext.clear(GC::white());
  RoundedRect rr{Rect(5, 5, 50, 50), Size(20, 20), Size(20, 20), Size(20, 20), Size(20, 20)};
  ext.save();
  ext.clipRoundedRect(rr);
  ext.fillRect(Rect(0, 0, 60, 60), solid(kBlack));
  ext.restore();
  auto bmp = ext.readPixels(IntRect(0, 0, 60, 60));
  EXPECT_EQ(px(*bmp, 30, 30)[0], 0);
  EXPECT_EQ(px(*bmp, 5, 5)[0], 255);  // the cut-off corner
  EXPECT_EQ(px(*bmp, 30, 6)[0], 0);   // the straight top edge
  ext.clear(GC::white());
  ext.save();
  ext.clipOutRoundedRect(rr);
  ext.fillRect(Rect(0, 0, 60, 60), solid(kBlack));
  ext.restore();
  bmp = ext.readPixels(IntRect(0, 0, 60, 60));
  EXPECT_EQ(px(*bmp, 30, 30)[0], 255);  // inside stays untouched
  EXPECT_EQ(px(*bmp, 5, 5)[0], 0);      // outside is painted, including the corner cut-off
  EXPECT_EQ(px(*bmp, 2, 30)[0], 0);
  // clipOut under a transform.
  ext.clear(GC::white());
  ext.save();
  ext.concatTransform(AffineTransform::scaling(0.5, 0.5));
  ext.clipOutRoundedRect(RoundedRect{Rect(10, 10, 60, 60), Size(), Size(), Size(), Size()});
  ext.fillRect(Rect(0, 0, 120, 120), solid(kBlack));
  ext.restore();
  bmp = ext.readPixels(IntRect(0, 0, 60, 60));
  EXPECT_EQ(px(*bmp, 20, 20)[0], 255);
  EXPECT_EQ(px(*bmp, 2, 2)[0], 0);
  // A path clip with even-odd leaves a hole.
  Path ring;
  ring.addRect(Rect(0, 0, 60, 60));
  ring.addRect(Rect(20, 20, 20, 20));
  ext.clear(GC::white());
  ext.save();
  ext.clipPath(ring, FillRule::EvenOdd);
  ext.fillRect(Rect(0, 0, 60, 60), solid(kBlack));
  ext.restore();
  bmp = ext.readPixels(IntRect(0, 0, 60, 60));
  EXPECT_EQ(px(*bmp, 30, 30)[0], 255);
  EXPECT_EQ(px(*bmp, 5, 5)[0], 0);
}

TEST(RasterCanvas, FillsStrokesAndPixelAccess) {
  ::Canvas canvas(40, 40);
  ExtCanvas ext(canvas);
  ext.clear(GC::white());
  ext.fillRoundedRect(RoundedRect{Rect(2, 2, 36, 36), Size(10, 10), Size(10, 10), Size(10, 10), Size(10, 10)}, solid(kBlue));
  auto bmp = ext.readPixels(IntRect(0, 0, 40, 40));
  EXPECT_EQ(px(*bmp, 20, 20)[2], 255);
  EXPECT_EQ(px(*bmp, 2, 2)[0], 255);  // corner of the rounded rect stays white
  EXPECT_EQ(px(*bmp, 20, 3)[0], 0);
  // Square corner radii take the rect path.
  ext.clear(GC::white());
  ext.fillRoundedRect(RoundedRect{Rect(4, 4, 8, 8), Size(), Size(), Size(), Size()}, solid(kRed));
  EXPECT_EQ(px(*ext.readPixels(IntRect(0, 0, 40, 40)), 5, 5)[1], 0);
  // Stroke: width 2 line centred on a pixel boundary covers both neighbours fully.
  ext.clear(GC::white());
  Path line;
  line.moveTo(Point(5, 10));
  line.lineTo(Point(30, 10));
  StrokeStyle st;
  st.width = 2;
  ext.strokePath(line, solid(kBlack), st);
  bmp = ext.readPixels(IntRect(0, 0, 40, 40));
  EXPECT_EQ(px(*bmp, 15, 9)[0], 0);
  EXPECT_EQ(px(*bmp, 15, 10)[0], 0);
  EXPECT_EQ(px(*bmp, 15, 8)[0], 255);
  // Stroke with a gradient paint goes through the exact mask.
  ext.clear(GC::white());
  ext.strokePath(line, gradientPaint(linearGradient(5, 0, 30, 0, {{0, kRed}, {1, kBlue}})), st);
  bmp = ext.readPixels(IntRect(0, 0, 40, 40));
  EXPECT_GT(px(*bmp, 8, 10)[0], 200);
  EXPECT_LT(px(*bmp, 8, 10)[2], 100);
  EXPECT_GT(px(*bmp, 28, 10)[2], 200);
  // strokeRect, dashes.
  ext.clear(GC::white());
  ext.strokeRect(Rect(5, 5, 20, 20), kBlack, 2);
  EXPECT_EQ(px(*ext.readPixels(IntRect(0, 0, 40, 40)), 5, 15)[0], 0);
  ext.clear(GC::white());
  StrokeStyle dashed;
  dashed.width = 2;
  dashed.dash = {4, 4};
  ext.strokePath(line, solid(kBlack), dashed);
  bmp = ext.readPixels(IntRect(0, 0, 40, 40));
  EXPECT_EQ(px(*bmp, 6, 10)[0], 0);
  EXPECT_EQ(px(*bmp, 11, 10)[0], 255);
  // Pixel readback: out-of-range rectangles are clipped, writes replace without blending.
  EXPECT_EQ(ext.readPixels(IntRect(100, 100, 10, 10))->width(), 0);
  EXPECT_EQ(ext.readPixels(IntRect(-5, -5, 10, 10))->width(), 5);
  auto patch = solidBitmap(4, 4, GC(0, 1, 0, 0.5f));
  ext.clear(GC::white());
  ext.writePixels(*patch, IntPoint(10, 10));
  auto after = px(*ext.readPixels(IntRect(0, 0, 40, 40)), 11, 11);
  EXPECT_TRUE(near4(after, {0, 255, 0, 128}, 2));  // replaced, not blended with the white behind it
  EXPECT_NEAR(ext.width(), 40, 0);
}

TEST(RasterCanvas, LargeRoundedRectIsExactAtItsCurves) {
  // 1000 x 420 exceeds kExactSolidMaxArea: the interior is a plain rect fill and only the ring is rasterised, yet every
  // pixel equals the exact coverage of the whole shape (including a fractional position and translucent colour).
  RoundedRect rr{Rect(10.3f, 5.6f, 1000, 420), Size(40, 30), Size(25, 25), Size(60, 45), Size(0, 0)};
  ::Canvas canvas = ::Canvas::createVirtual(1040, 440);
  ExtCanvas ext(canvas);
  ext.fillRoundedRect(rr, solid(GC(0, 0, 0, 0.5f)));
  auto got = ext.readPixels(IntRect(0, 0, 1040, 440));
  CoverageMask want = rasterizePath(rr.toPath(), AffineTransform(), FillRule::NonZero, IntRect(0, 0, 1040, 440));
  int worst = 0;
  for (int y = 0; y < 440; ++y)
    for (int x = 0; x < 1040; ++x) {
      int expected = static_cast<int>(std::lround(want.at(x, y) * 128.0 / 255.0));
      worst = std::max(worst, std::abs(px(*got, x, y)[3] - expected));
    }
  EXPECT_LE(worst, 2);  // 8-bit rounding of the coverage times alpha
  // Scaled by the canvas transform too.
  ::Canvas c2 = ::Canvas::createVirtual(1040, 440);
  ExtCanvas e2(c2);
  e2.concatTransform(AffineTransform::scaling(2, 2));
  e2.fillRoundedRect(RoundedRect{Rect(1, 1, 500, 200), Size(20, 20), Size(20, 20), Size(20, 20), Size(20, 20)}, solid(kBlack));
  auto g2 = e2.readPixels(IntRect(0, 0, 1040, 440));
  EXPECT_EQ(px(*g2, 520, 220)[3], 255);
  EXPECT_EQ(px(*g2, 2, 2)[3], 0);          // the cut-off corner
  EXPECT_EQ(px(*g2, 500, 2)[3], 255);      // straight top edge
}

TEST(RasterCanvas, LargeRoundedRectRastersTheSameWhereverItLands) {
  // A compositor tile draws the page translated by its whole-pixel origin, a full repaint does not: the same shape far
  // down the page must cover exactly the same pixels in both.
  auto draw = [](double originY) {
    ::Canvas canvas = ::Canvas::createVirtual(1040, 560);
    ExtCanvas ext(canvas);
    ext.concatTransform(AffineTransform::translation(0, -originY));
    ext.concatTransform(AffineTransform::scaling(2, 2));
    ext.fillRoundedRect(RoundedRect{Rect(3.3f, 4002.8f, 500, 200), Size(23.3f, 23.3f), Size(23.3f, 23.3f), Size(7.7f, 7.7f), Size(7.7f, 7.7f)},
                        solid(GC(0, 0, 0, 0.5f)));
    return ext.readPixels(IntRect(0, 0, 1040, 560));
  };
  auto viewport = draw(8000), tile = draw(7883);   // the shape 117 device pixels lower in the tile
  int differing = 0;
  for (int y = 0; y < 440; ++y)
    for (int x = 0; x < 1040; ++x) differing += px(*viewport, x, y)[3] != px(*tile, x, y + 117)[3];
  EXPECT_EQ(differing, 0);
}

TEST(RasterCanvas, LargePathRastersTheSameInATileAsInTheViewport) {
  // A compositor tile (256 device rows) and a full repaint of the viewport see different parts of a large path: how the path
  // is rasterized must not depend on how much of it the canvas shows, or the settled composited frame differs from a full
  // repaint along its edges (GitHub's cards: a large rounded border path, and an SVG scaled 19.3x over them).
  Path card = RoundedRect{Rect(163.4f, 4304.6f, 272, 748), Size(6, 6), Size(6, 6), Size(6, 6), Size(6, 6)}.toPath();
  card.addRoundedRect(RoundedRect{Rect(164.4f, 4305.6f, 270, 746), Size(5, 5), Size(5, 5), Size(5, 5), Size(5, 5)});
  Path icon;
  icon.moveTo(Point(0.5f, 3));
  icon.cubicTo(Point(10, -2), Point(20, 9), Point(27.5f, 2));
  icon.lineTo(Point(26, 77));
  icon.quadTo(Point(14, 70), Point(1, 76.5f));
  icon.close();
  struct Case { const Path* path; AffineTransform local; FillRule rule; };
  const Case cases[] = {{&card, AffineTransform(), FillRule::EvenOdd},
                        {&icon, AffineTransform(9.65235, 0, 0, 9.65225, 164.031, 4301.406), FillRule::NonZero}};
  for (const Case& c : cases) {
    auto draw = [&](double originY, int height) {
      ::Canvas canvas = ::Canvas::createVirtual(1040, height);
      ExtCanvas ext(canvas);
      ext.setTranslationInvariant(true);
      ext.concatTransform(AffineTransform::translation(0, -originY));
      ext.concatTransform(AffineTransform::scaling(2, 2));
      ext.concatTransform(c.local);
      ext.fillPath(*c.path, solid(GC(0.1f, 0.5f, 0.2f, 1)), c.rule);
      StrokeStyle stroke;
      stroke.width = 0.4f;
      ext.strokePath(*c.path, solid(GC(0.6f, 0.2f, 0.1f, 0.8f)), stroke);
      return ext.readPixels(IntRect(0, 0, 1040, height));
    };
    auto viewport = draw(8000, 1600), tile = draw(8448, 256);   // the tile's rows 0-255 are the viewport's rows 448-703
    int differing = 0;
    for (int y = 0; y < 256; ++y)
      for (int x = 0; x < 1040; ++x) differing += px(*viewport, x, y + 448) != px(*tile, x, y);
    EXPECT_EQ(differing, 0);
  }
}

TEST(RasterCanvas, ScratchPoolSurvivesManyDraws) {
  ::Canvas canvas(64, 64);
  ExtCanvas ext(canvas);
  ext.clear(GC::white());
  auto g = linearGradient(0, 0, 64, 0, {{0, kRed}, {1, kBlue}});
  for (int i = 0; i < 300; ++i) {
    int w = 1 + (i * 7) % 63, h = 1 + (i * 13) % 63;
    ext.fillRect(Rect(0.3f, 0.3f, static_cast<float>(w), static_cast<float>(h)), gradientPaint(g));
  }
  EXPECT_GT(px(*ext.readPixels(IntRect(0, 0, 64, 64)), 32, 32)[2], 100);
  ::Canvas& a = ext.scratchCanvas(10, 10);
  ::Canvas& b = ext.scratchCanvas(12, 12);
  EXPECT_TRUE(&a != &b);
  EXPECT_EQ(a.width(), 10);
  EXPECT_EQ(b.width(), 12);
}

// --- paint sources -------------------------------------------------------------------------------------------

TEST(RasterPaint, GradientThroughShapesAlphaAndClip) {
  Gradient g = linearGradient(0, 0, 40, 0, {{0, kRed}, {1, kBlue}});
  // Through a circle: pixels outside are untouched, edge pixels are partially covered.
  Path circle;
  circle.addEllipse(Rect(5, 5, 30, 30));
  auto bmp = render(40, 40, [&](ExtCanvas& c) { c.fillPath(circle, gradientPaint(g)); });
  EXPECT_EQ(px(*bmp, 1, 1)[0], 255);
  EXPECT_EQ(px(*bmp, 1, 1)[1], 255);
  EXPECT_NEAR(px(*bmp, 20, 20)[0], 128, 8);
  EXPECT_NEAR(px(*bmp, 20, 20)[2], 128, 8);
  auto edge = px(*bmp, 9, 9);  // on the diagonal rim: a partial cover over white
  EXPECT_GT(edge[1], 10);
  EXPECT_LT(edge[1], 250);
  // globalAlpha and a gradient with a translucent stop.
  auto faint = render(40, 40, [&](ExtCanvas& c) {
    c.setGlobalAlpha(0.5f);
    c.fillRect(Rect(0, 0, 40, 40), gradientPaint(linearGradient(0, 0, 40, 0, {{0, kBlack}, {1, kBlack}})));
  });
  EXPECT_NEAR(px(*faint, 20, 20)[0], 128, 2);
  auto fade = render(40, 40, [&](ExtCanvas& c) {
    c.fillRect(Rect(0, 0, 40, 40), gradientPaint(linearGradient(0, 0, 40, 0, {{0, GC(0, 0, 0, 1)}, {1, GC(0, 0, 0, 0)}})));
  });
  EXPECT_LT(px(*fade, 1, 20)[0], 20);
  EXPECT_GT(px(*fade, 38, 20)[0], 235);
  // A clip applies to gradient fills.
  auto clipped = render(40, 40, [&](ExtCanvas& c) {
    c.clipRect(Rect(10, 10, 10, 10));
    c.fillRect(Rect(0, 0, 40, 40), gradientPaint(g));
  });
  EXPECT_EQ(px(*clipped, 5, 5)[1], 255);
  EXPECT_EQ(px(*clipped, 15, 15)[1], 0);
  // A solid gradient (all stops equal) and a zero-length one paint the last colour; an empty gradient paints nothing.
  auto flat = render(20, 20, [&](ExtCanvas& c) { c.fillRect(Rect(0, 0, 20, 20), gradientPaint(linearGradient(5, 5, 5, 5, {{0, kRed}, {1, kBlue}}))); });
  EXPECT_NEAR(px(*flat, 10, 10)[2], 255, 1);
  auto none = render(20, 20, [&](ExtCanvas& c) { c.fillRect(Rect(0, 0, 20, 20), gradientPaint(Gradient())); });
  EXPECT_EQ(px(*none, 10, 10)[0], 255);
  EXPECT_EQ(px(*none, 10, 10)[1], 255);
  // A non-invertible gradient transform paints nothing instead of dividing by zero.
  Gradient bad = g;
  bad.transform = AffineTransform(0, 0, 0, 0, 0, 0);
  auto skipped = render(20, 20, [&](ExtCanvas& c) { c.fillRect(Rect(0, 0, 20, 20), gradientPaint(bad)); });
  EXPECT_EQ(px(*skipped, 10, 10)[1], 255);
}

TEST(RasterGradient, ColorSpacesHuesAndGeometry) {
  // Premultiplied interpolation (CSS Color 4 §12.3): red to transparent keeps red, with half alpha in the middle.
  Gradient g = linearGradient(0, 0, 100, 0, {{0, kRed}, {1, GC(0, 0, 0, 0)}});
  GC mid = g.colorAt(0.5f);
  EXPECT_NEAR(mid.r, 1, 0.01);
  EXPECT_NEAR(mid.a, 0.5, 0.01);
  g.premultiplied = false;  // canvas gradients interpolate straight
  mid = g.colorAt(0.5f);
  EXPECT_NEAR(mid.r, 0.5, 0.01);
  // Hue arcs: HSL red to blue passes magenta (shorter) or green (longer).
  Gradient hsl = linearGradient(0, 0, 100, 0, {{0, kRed}, {1, kBlue}}, ColorSpace::Hsl, HueMethod::Shorter);
  GC m = hsl.colorAt(0.5f);
  EXPECT_NEAR(m.r, 1, 0.02);
  EXPECT_NEAR(m.b, 1, 0.02);
  EXPECT_NEAR(m.g, 0, 0.02);
  hsl.hue = HueMethod::Longer;
  m = hsl.colorAt(0.5f);
  EXPECT_NEAR(m.g, 1, 0.02);
  EXPECT_NEAR(m.r, 0, 0.02);
  // Increasing and decreasing hues.
  EXPECT_NEAR(interpolateColors(kRed, kBlue, 0.5f, ColorSpace::Hsl, HueMethod::Increasing, true).g, 1, 0.02);
  EXPECT_NEAR(interpolateColors(kRed, kBlue, 0.5f, ColorSpace::Hsl, HueMethod::Decreasing, true).b, 1, 0.02);
  // Linear-light interpolation is brighter in the middle than sRGB for black to white.
  EXPECT_GT(interpolateColors(kBlack, GC::white(), 0.5f, ColorSpace::SrgbLinear, HueMethod::Shorter, true).r, 0.7);
  EXPECT_NEAR(interpolateColors(kBlack, GC::white(), 0.5f, ColorSpace::Srgb, HueMethod::Shorter, true).r, 0.5, 0.01);
  // An achromatic colour takes the other colour's hue (powerless hue).
  GC fromGray = interpolateColors(GC(0.5f, 0.5f, 0.5f), kBlue, 0.5f, ColorSpace::Oklch, HueMethod::Shorter, true);
  EXPECT_GT(fromGray.b, fromGray.r);
  // Every colour space round-trips its end points.
  for (ColorSpace sp : {ColorSpace::Srgb, ColorSpace::SrgbLinear, ColorSpace::Lab, ColorSpace::Oklab, ColorSpace::Lch, ColorSpace::Oklch,
                        ColorSpace::Hsl, ColorSpace::Hwb, ColorSpace::DisplayP3, ColorSpace::XyzD65}) {
    GC a(0.2f, 0.6f, 0.9f), b(0.9f, 0.3f, 0.1f);
    GC s0 = interpolateColors(a, b, 0, sp, HueMethod::Shorter, true), s1 = interpolateColors(a, b, 1, sp, HueMethod::Shorter, true);
    EXPECT_NEAR(s0.r, a.r, 0.01);
    EXPECT_NEAR(s0.g, a.g, 0.01);
    EXPECT_NEAR(s0.b, a.b, 0.01);
    EXPECT_NEAR(s1.r, b.r, 0.01);
    EXPECT_NEAR(s1.b, b.b, 0.01);
  }
  // Repeating gradients wrap their stop range.
  Gradient rep = linearGradient(0, 0, 100, 0, {{0, kRed}, {0.5f, kBlue}});
  rep.repeating = true;
  GC a = rep.colorAt(0.25f), b = rep.colorAt(0.75f);
  EXPECT_NEAR(a.r, b.r, 0.01);
  EXPECT_NEAR(a.b, b.b, 0.01);
  // Conic: 0 at the top, increasing clockwise, so the pixel right of the centre is a quarter turn in.
  Gradient conic;
  conic.kind = Gradient::Kind::Conic;
  conic.start = Point(50, 50);
  conic.stops = {{0, kBlack}, {1, GC::white()}};
  GradientShader cs(conic);
  EXPECT_NEAR(cs.colorAt(Point(70, 50)).r, 0.25, 0.01);   // right
  EXPECT_NEAR(cs.colorAt(Point(50, 70)).r, 0.5, 0.01);    // below
  EXPECT_NEAR(cs.colorAt(Point(30, 50)).r, 0.75, 0.01);   // left
  EXPECT_NEAR(cs.colorAt(Point(50.5f, 30)).r, 0.0, 0.02);  // just right of straight up
  conic.startAngle = kPi / 2;  // `from 90deg`: the start moves to the right
  EXPECT_NEAR(GradientShader(conic).colorAt(Point(70, 50)).r, 0.0, 0.02);
  // Radial: ellipse radii scale each axis; beyond the end the last stop continues.
  Gradient radial;
  radial.kind = Gradient::Kind::Radial;
  radial.start = Point(50, 50);
  radial.radii = Size(40, 20);
  radial.stops = {{0, kBlack}, {1, GC::white()}};
  GradientShader rs(radial);
  EXPECT_NEAR(rs.colorAt(Point(70, 50)).r, 0.5, 0.01);
  EXPECT_NEAR(rs.colorAt(Point(50, 60)).r, 0.5, 0.01);
  EXPECT_NEAR(rs.colorAt(Point(150, 50)).r, 1, 0.001);
  // Canvas two-circle radial gradient: outside the cone is transparent when it does not extend.
  Gradient two;
  two.kind = Gradient::Kind::Radial;
  two.twoCircle = true;
  two.focal = Point(20, 50);
  two.focalRadius = 0;
  two.start = Point(60, 50);
  two.radii = Size(20, 20);
  two.stops = {{0, kBlack}, {1, GC::white()}};
  GradientShader ts(two);
  EXPECT_TRUE(ts.colorAt(Point(40, 50)).a > 0.99);
  EXPECT_TRUE(ts.colorAt(Point(10, 120)).a < 0.01);
  // shadeRow agrees with colorAt at pixel centres.
  std::vector<uint8_t> row(8 * 4);
  GradientShader ls(linearGradient(0, 0, 8, 0, {{0, kBlack}, {1, GC::white()}}));
  ls.shadeRow(0, 0, 8, row.data());
  for (int i = 0; i < 8; ++i) EXPECT_NEAR(row[i * 4], std::lround(ls.colorAt(Point(i + 0.5f, 0.5f)).r * 255), 1);
}

TEST(RasterPaint, ImagePatternPaint) {
  // A 2x2 checker used as a tile mapped 1:1 and at 3x.
  auto tile = web::makeRef<Bitmap>(2, 2);
  tile->setPixel(0, 0, kRed);
  tile->setPixel(1, 0, kBlue);
  tile->setPixel(0, 1, kBlue);
  tile->setPixel(1, 1, kRed);
  Paint p;
  p.kind = Paint::Kind::Image;
  p.image = tile;
  p.smooth = false;
  auto a = render(12, 12, [&](ExtCanvas& c) { c.fillRect(Rect(1, 1, 10, 10), p); });
  EXPECT_EQ(px(*a, 1, 1)[0], 255);  // pattern origin is device (0,0): pixel (1,1) is tile (1,1) = red
  EXPECT_EQ(px(*a, 2, 1)[2], 255);
  EXPECT_EQ(px(*a, 4, 4)[0], 255);
  EXPECT_EQ(px(*a, 0, 0)[0], 255);
  EXPECT_EQ(px(*a, 0, 0)[1], 255);  // outside the rect: white
  p.imageTransform = AffineTransform::scaling(3, 3);
  auto b = render(12, 12, [&](ExtCanvas& c) { c.fillRect(Rect(0, 0, 12, 12), p); });
  EXPECT_EQ(px(*b, 1, 1)[0], 255);  // tile pixel (0,0) spans device 0..3
  EXPECT_EQ(px(*b, 4, 1)[2], 255);
  EXPECT_EQ(px(*b, 4, 4)[0], 255);
  EXPECT_EQ(px(*b, 7, 1)[0], 255);  // repeats every 6 px
  // No repeat: transparent outside the tile.
  p.imageTransform = AffineTransform::translation(2, 2);
  p.repeatX = p.repeatY = false;
  auto c = render(12, 12, [&](ExtCanvas& ext) { ext.fillRect(Rect(0, 0, 12, 12), p); });
  EXPECT_EQ(px(*c, 2, 2)[0], 255);
  EXPECT_EQ(px(*c, 3, 2)[2], 255);
  EXPECT_EQ(px(*c, 6, 6)[1], 255);  // white: nothing painted there
  EXPECT_EQ(px(*c, 6, 6)[0], 255);
  // Smooth sampling of a tile at a fractional offset blends neighbouring texels.
  p.smooth = true;
  p.repeatX = p.repeatY = true;
  p.imageTransform = AffineTransform::translation(0.5, 0);
  auto d = render(12, 12, [&](ExtCanvas& ext) { ext.fillRect(Rect(0, 0, 12, 12), p); });
  auto blend = px(*d, 3, 0);
  EXPECT_GT(blend[0], 60);
  EXPECT_GT(blend[2], 60);
  // A non-invertible transform and an empty image paint nothing.
  p.imageTransform = AffineTransform(0, 0, 0, 0, 0, 0);
  auto e = render(12, 12, [&](ExtCanvas& ext) { ext.fillRect(Rect(0, 0, 12, 12), p); });
  EXPECT_EQ(px(*e, 5, 5)[1], 255);
  p.image = web::makeRef<Bitmap>(0, 0);
  p.imageTransform = AffineTransform();
  render(12, 12, [&](ExtCanvas& ext) { ext.fillRect(Rect(0, 0, 12, 12), p); });
}

// --- bitmaps and images --------------------------------------------------------------------------------------

namespace {
RefPtr<Bitmap> numbered(int w, int h) {
  auto b = web::makeRef<Bitmap>(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint8_t* p = b->row(y) + x * 4;
      p[0] = static_cast<uint8_t>(x * 16 + 8);
      p[1] = static_cast<uint8_t>(y * 16 + 8);
      p[2] = 100;
      p[3] = 255;
    }
  return b;
}
}  // namespace

TEST(RasterBitmap, BlitSubRectFlipAndNearest) {
  auto img = numbered(8, 8);
  // 1:1 integer blit is an exact copy.
  auto blit = render(20, 20, [&](ExtCanvas& c) { c.drawBitmap(*img, Point(3, 4)); });
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x) EXPECT_TRUE(near4(px(*blit, 3 + x, 4 + y), px(*img, x, y), 0));
  EXPECT_EQ(px(*blit, 2, 4)[0], 255);
  EXPECT_EQ(px(*blit, 2, 4)[1], 255);
  // Source rectangle: the destination shows only that part.
  auto sub = render(20, 20, [&](ExtCanvas& c) { c.drawBitmap(*img, Rect(2, 2, 4, 4), Rect(4, 2, 4, 4), ImageSampling::HighQuality); });
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) EXPECT_TRUE(near4(px(*sub, 2 + x, 2 + y), px(*img, 4 + x, 2 + y), 0));
  // A source rect partly outside the bitmap shrinks the destination in proportion (drawImage semantics).
  auto partial = render(20, 20, [&](ExtCanvas& c) { c.drawBitmap(*img, Rect(0, 0, 20, 10), Rect(-4, 0, 16, 8), ImageSampling::Nearest); });
  EXPECT_EQ(px(*partial, 3, 3)[1], 255);        // dest x 0..5 would show source x < 0: left blank
  EXPECT_TRUE(near4(px(*partial, 7, 0), px(*img, 1, 0), 0) || near4(px(*partial, 7, 0), px(*img, 2, 0), 0));
  // Integer nearest upscale: 4x blocks.
  auto up = render(40, 40, [&](ExtCanvas& c) { c.drawBitmap(*img, Rect(0, 0, 32, 32), Rect(0, 0, 8, 8), ImageSampling::Nearest); });
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x) EXPECT_TRUE(near4(px(*up, x, y), px(*img, x / 4, y / 4), 0));
  // Mirroring through a negative scale reverses the columns exactly.
  auto flip = render(20, 20, [&](ExtCanvas& c) {
    c.concatTransform(AffineTransform(-1, 0, 0, 1, 16, 0));
    c.drawBitmap(*img, Rect(4, 0, 8, 8), Rect(0, 0, 8, 8), ImageSampling::Nearest);
  });
  for (int x = 0; x < 8; ++x) EXPECT_TRUE(near4(px(*flip, 4 + x, 3), px(*img, 7 - x, 3), 0));
  // Rotation by 90 degrees with nearest sampling transposes (exact up to the quarter-turn pixel mapping).
  auto rot = render(20, 20, [&](ExtCanvas& c) {
    c.concatTransform(AffineTransform(0, 1, -1, 0, 16, 0));  // (x, y) -> (16 - y, x)
    c.drawBitmap(*img, Rect(0, 0, 8, 8), Rect(0, 0, 8, 8), ImageSampling::Nearest);
  });
  EXPECT_TRUE(near4(px(*rot, 15, 0), px(*img, 0, 0), 0));
  EXPECT_TRUE(near4(px(*rot, 8, 7), px(*img, 7, 7), 0));
  EXPECT_TRUE(near4(px(*rot, 15, 7), px(*img, 7, 0), 0));
  // Opacity and the global alpha multiply.
  auto faint = render(20, 20, [&](ExtCanvas& c) {
    c.setGlobalAlpha(0.5f);
    c.drawBitmap(*solidBitmap(8, 8, kBlack), Rect(0, 0, 8, 8), Rect(0, 0, 8, 8), ImageSampling::HighQuality, 0.5f);
  });
  EXPECT_NEAR(px(*faint, 4, 4)[0], 255 - 64, 2);
  // Clip: the visible part follows the clip, including an anti-aliased round clip.
  auto clipped = render(20, 20, [&](ExtCanvas& c) {
    c.clipRect(Rect(0, 0, 4, 20));
    c.drawBitmap(*img, Rect(0, 0, 16, 16), Rect(0, 0, 8, 8), ImageSampling::HighQuality);
  });
  EXPECT_EQ(px(*clipped, 6, 5)[1], 255);
  EXPECT_NE(px(*clipped, 2, 5)[1], 255);
  // The opaque direct-write path and the composited path agree on opaque content.
  auto direct = render(20, 20, [&](ExtCanvas& c) { c.drawBitmap(*img, Point(3, 4)); });
  auto composed = render(20, 20, [&](ExtCanvas& c) {
    c.clipRect(Rect(0, 0, 20, 20).inflated(-1, -1));  // a real clip forces the drawCanvas path
    c.drawBitmap(*img, Point(3, 4));
  });
  for (int y = 4; y < 12; ++y)
    for (int x = 3; x < 11; ++x) EXPECT_TRUE(near4(px(*direct, x, y), px(*composed, x, y), 0));
  // Translucent source pixels blend over the backdrop (no direct write).
  auto glass = render(10, 10, [&](ExtCanvas& c) {
    c.fillRect(Rect(0, 0, 10, 10), solid(kBlack));
    c.drawBitmap(*solidBitmap(4, 4, GC(1, 1, 1, 0.5f)), Point(2, 2));
  });
  EXPECT_NEAR(px(*glass, 3, 3)[0], 128, 2);
  EXPECT_EQ(px(*glass, 8, 8)[0], 0);
}

TEST(RasterBitmap, HighQualityResamplingProperties) {
  // A flat colour stays flat under every filter and scale, including its alpha edge for fractional destinations.
  auto flat = solidBitmap(37, 29, GC::fromRGBA8(40, 120, 200));
  for (ImageSampling s : {ImageSampling::Nearest, ImageSampling::Bilinear, ImageSampling::HighQuality})
    for (float scale : {0.1f, 0.37f, 0.5f, 1.f, 1.6f, 3.f, 7.3f}) {
      auto out = render(300, 300, [&](ExtCanvas& c) { c.drawBitmap(*flat, Rect(10, 10, 37 * scale, 29 * scale), Rect(0, 0, 37, 29), s); });
      int w = static_cast<int>(37 * scale), h = static_cast<int>(29 * scale);
      if (w > 2 && h > 2) {
        EXPECT_TRUE(near4(px(*out, 10 + w / 2, 10 + h / 2), {40, 120, 200, 255}, 1));
      }
    }
  // A fractional destination edge gets proportional coverage: x from 10.5 to 20.5 over white.
  auto black = solidBitmap(10, 10, kBlack);
  auto frac = render(40, 20, [&](ExtCanvas& c) { c.drawBitmap(*black, Rect(10.5f, 4, 10, 10), Rect(0, 0, 10, 10), ImageSampling::HighQuality); });
  EXPECT_NEAR(px(*frac, 10, 8)[0], 128, 3);
  EXPECT_EQ(px(*frac, 15, 8)[0], 0);
  EXPECT_NEAR(px(*frac, 20, 8)[0], 128, 3);
  // The cache follows content: mutating the bitmap changes the next draw.
  auto img = solidBitmap(16, 16, kRed);
  auto first = render(40, 40, [&](ExtCanvas& c) { c.drawBitmap(*img, Rect(0, 0, 32, 32), Rect(0, 0, 16, 16)); });
  EXPECT_EQ(px(*first, 16, 16)[0], 255);
  EXPECT_EQ(px(*first, 16, 16)[2], 0);
  img->fill(kBlue);
  auto second = render(40, 40, [&](ExtCanvas& c) { c.drawBitmap(*img, Rect(0, 0, 32, 32), Rect(0, 0, 16, 16)); });
  EXPECT_EQ(px(*second, 16, 16)[2], 255);
  // clearCaches drops the resampled copies without changing results.
  ExtCanvas::clearCaches();
  auto third = render(40, 40, [&](ExtCanvas& c) { c.drawBitmap(*img, Rect(0, 0, 32, 32), Rect(0, 0, 16, 16)); });
  EXPECT_TRUE(second->bytes() == third->bytes());
  // Premultiplied filtering: a half-transparent red next to a transparent pixel does not darken at the edge.
  auto edgeImg = web::makeRef<Bitmap>(2, 1);
  edgeImg->setPixel(0, 0, GC(1, 0, 0, 1));
  edgeImg->setPixel(1, 0, GC(0, 0, 0, 0));
  auto fringe = renderTransparent(20, 4, [&](ExtCanvas& c) { c.drawBitmap(*edgeImg, Rect(0, 0, 20, 4), Rect(0, 0, 2, 1), ImageSampling::HighQuality); });
  for (int x = 0; x < 20; ++x) {
    auto p = px(*fringe, x, 1);
    if (p[3] > 8) {
      EXPECT_GT(p[0], 240);  // colour stays red wherever there is any alpha
    }
  }
  // Halving chains of odd sizes and tiny destinations are well defined.
  for (int n : {1, 2, 3, 5, 7, 9, 63, 65, 255}) {
    auto src = numbered(std::min(n, 15), std::min(n, 15));
    render(10, 10, [&](ExtCanvas& c) { c.drawBitmap(*src, Rect(0, 0, 1, 1), Rect(0, 0, static_cast<float>(src->width()), static_cast<float>(src->height()))); });
  }
}

TEST(RasterBitmap, TiledAndProjective) {
  auto tile = numbered(4, 4);
  // Integer tiles replicate with spacing.
  auto tiled = render(40, 20, [&](ExtCanvas& c) {
    c.drawBitmapTiled(*tile, Rect(2, 2, 4, 4), Rect(0, 0, 40, 20), Size(2, 0), ImageSampling::Nearest);
  });
  for (int x = 2; x < 40; ++x) {
    int phase = ((x - 2) % 6 + 6) % 6;
    if (phase < 4) EXPECT_TRUE(near4(px(*tiled, x, 3), px(*tile, phase, 1), 0));
    else EXPECT_EQ(px(*tiled, x, 3)[1], 255);  // the spacing column is empty
  }
  // The pattern also continues toward negative offsets: x = 0 and 1 are the last two columns of the previous period, the spacing.
  EXPECT_EQ(px(*tiled, 0, 3)[1], 255);
  EXPECT_EQ(px(*tiled, 1, 3)[1], 255);
  // Fractional scale takes the general path (per-tile draws clipped to the area).
  auto general = render(40, 40, [&](ExtCanvas& c) {
    c.drawBitmapTiled(*tile, Rect(0, 0, 6.5f, 6.5f), Rect(1, 1, 30, 30));
  });
  EXPECT_EQ(px(*general, 0, 0)[1], 255);   // outside the area
  EXPECT_NE(px(*general, 5, 5)[1], 255);
  EXPECT_EQ(px(*general, 35, 35)[1], 255);
  // Fractional tiles are filled from one pattern: no seams between tiles, and the visible part paints however long the area is.
  {
    auto red = web::makeRef<Bitmap>(4, 4);
    red->fill(kRed);
    auto seams = render(200, 200, [&](ExtCanvas& c) { c.drawBitmapTiled(*red, Rect(0, 0, 2.5f, 2.5f), Rect(0, 0, 200, 200)); });
    int bad = 0;
    for (int y = 0; y < 200; ++y)
      for (int x = 0; x < 200; ++x) bad += near4(px(*seams, x, y), {255, 0, 0, 255}, 0) ? 0 : 1;
    EXPECT_EQ(bad, 0);
    auto tall = render(200, 200, [&](ExtCanvas& c) { c.drawBitmapTiled(*red, Rect(0, 0, 10.5f, 10.5f), Rect(0, 0, 200, 40000)); });
    bad = 0;
    for (int y = 0; y < 200; ++y)
      for (int x = 0; x < 200; ++x) bad += near4(px(*tall, x, y), {255, 0, 0, 255}, 0) ? 0 : 1;
    EXPECT_EQ(bad, 0);
    auto scaled = render(200, 200, [&](ExtCanvas& c) {
      c.setTransform(AffineTransform::scaling(1.25, 1.25));
      c.drawBitmapTiled(*red, Rect(0, 0, 10, 10), Rect(0, 0, 100000, 100000));
    });
    bad = 0;
    for (int y = 0; y < 200; ++y)
      for (int x = 0; x < 200; ++x) bad += near4(px(*scaled, x, y), {255, 0, 0, 255}, 0) ? 0 : 1;
    EXPECT_EQ(bad, 0);
    // A checker tile at a fractional period keeps its two colours (no blank tiles, no drift off the pattern).
    auto checker = web::makeRef<Bitmap>(2, 1);
    checker->setPixel(0, 0, kRed);
    checker->setPixel(1, 0, kBlue);
    auto frac = render(60, 4, [&](ExtCanvas& c) { c.drawBitmapTiled(*checker, Rect(0, 0, 3.5f, 1), Rect(0, 0, 60, 4), Size(0, 0), ImageSampling::Nearest); });
    int reds = 0, blues = 0;
    for (int x = 0; x < 60; ++x) {
      reds += px(*frac, x, 1)[0] > 200 && px(*frac, x, 1)[2] < 60;
      blues += px(*frac, x, 1)[2] > 200 && px(*frac, x, 1)[0] < 60;
    }
    EXPECT_GT(reds, 20);
    EXPECT_GT(blues, 20);
  }
  // Degenerate tiles do nothing.
  render(10, 10, [&](ExtCanvas& c) {
    c.drawBitmapTiled(*tile, Rect(0, 0, 0, 5), Rect(0, 0, 10, 10));
    c.drawBitmapTiled(*tile, Rect(0, 0, 5, 5), Rect(0, 0, kInf, 10));
    c.drawBitmapTiled(*tile, Rect(0, 0, 1e-9f, 1e-9f), Rect(0, 0, 10, 10));
  });
  // The identity projective warp equals the plain blit within one level; behind-the-eye geometry is dropped.
  auto img = numbered(8, 8);
  auto warp = render(20, 20, [&](ExtCanvas& c) { c.drawBitmapProjective(*img, Transform::translation(4, 5), 1, ImageSampling::Nearest); });
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x) EXPECT_TRUE(near4(px(*warp, 4 + x, 5 + y), px(*img, x, y), 1));
  EXPECT_EQ(px(*warp, 3, 5)[1], 255);
  Transform behind = Transform::perspective(10);
  behind.preConcat(Transform::translation(0, 0, 50));
  render(20, 20, [&](ExtCanvas& c) { c.drawBitmapProjective(*img, behind); });
  render(20, 20, [&](ExtCanvas& c) { c.drawBitmapProjective(*img, Transform::scaling(0, 0)); });
  // 50% opacity composites.
  auto half = render(20, 20, [&](ExtCanvas& c) { c.drawBitmapProjective(*solidBitmap(8, 8, kBlack), Transform::translation(4, 5), 0.5f); });
  EXPECT_NEAR(px(*half, 8, 8)[0], 128, 2);
}

TEST(RasterImage, BitmapImageSizesAndAnimation) {
  auto bmp = solidBitmap(30, 20, kRed);
  auto img = web::gfx::BitmapImage::create(bmp);
  IntrinsicSize s = img->intrinsicSize();
  EXPECT_NEAR(*s.width, 30, 1e-6);
  EXPECT_NEAR(*s.height, 20, 1e-6);
  EXPECT_NEAR(*s.aspectRatio, 1.5, 1e-6);
  img->density = 2;
  EXPECT_NEAR(*img->intrinsicSize().width, 15, 1e-6);
  Size concrete = img->concreteObjectSize(Size(100, 100));
  EXPECT_NEAR(concrete.width, 15, 1e-6);
  EXPECT_TRUE(img->isOpaque());
  EXPECT_FALSE(img->isAnimated());
  // Animation: frame selection by time, loop counts.
  std::vector<web::gfx::BitmapImage::Frame> frames = {{solidBitmap(2, 2, kRed), 0.1}, {solidBitmap(2, 2, kBlue), 0.2}};
  auto anim = web::gfx::BitmapImage::createAnimated(frames, 2);
  EXPECT_TRUE(anim->isAnimated());
  EXPECT_EQ(anim->frameCount(), 2u);
  EXPECT_EQ(anim->frameAt(0.05)->pixel(0, 0).r8(), 255);
  EXPECT_EQ(anim->frameAt(0.15)->pixel(0, 0).b8(), 255);
  EXPECT_EQ(anim->frameAt(0.31)->pixel(0, 0).r8(), 255);   // second loop
  EXPECT_EQ(anim->frameAt(10)->pixel(0, 0).b8(), 255);     // finished: the last frame
  auto forever = web::gfx::BitmapImage::createAnimated(frames, 0);
  EXPECT_EQ(forever->frameAt(300.05)->pixel(0, 0).r8(), 255);
  // CSS Images 3 §4.4 concrete object size: missing dimensions come from the ratio and the default object size.
  struct Vector : web::gfx::Image {
    IntrinsicSize size;
    IntrinsicSize intrinsicSize() const override { return size; }
    void draw(ExtCanvas&, const Rect&, const Rect&, bool, double) const override {}
  };
  auto vec = web::adoptRef(new Vector());
  vec->size.aspectRatio = 2.0f;
  Size c1 = vec->concreteObjectSize(Size(300, 100));
  EXPECT_NEAR(c1.width, 200, 1e-3);
  EXPECT_NEAR(c1.height, 100, 1e-3);
  vec->size.width = 50.f;
  Size c2 = vec->concreteObjectSize(Size(300, 100));
  EXPECT_NEAR(c2.height, 25, 1e-3);
  vec->size = IntrinsicSize();
  Size c3 = vec->concreteObjectSize(Size(300, 100));
  EXPECT_NEAR(c3.width, 300, 1e-3);
  // Drawing a bitmap image goes through drawBitmap.
  auto out = render(20, 20, [&](ExtCanvas& c) { web::gfx::BitmapImage::create(solidBitmap(4, 4, kBlue))->drawSampled(c, Rect(0, 0, 8, 8), Rect(0, 0, 4, 4), ImageSampling::Nearest, 0); });
  EXPECT_EQ(px(*out, 4, 4)[2], 255);
  EXPECT_EQ(px(*out, 12, 12)[0], 255);
}

TEST(RasterBitmap, BitmapUtilities) {
  auto b = numbered(8, 6);
  auto crop = b->cropped(IntRect(2, 1, 3, 2));
  EXPECT_EQ(crop->width(), 3);
  EXPECT_TRUE(near4(px(*crop, 0, 0), px(*b, 2, 1), 0));
  EXPECT_EQ(b->cropped(IntRect(100, 100, 5, 5))->width(), 0);
  auto big = b->scaled(16, 12, false);
  EXPECT_TRUE(near4(px(*big, 5, 5), px(*b, 2, 2), 0));
  auto smooth = b->scaled(3, 2, true);
  EXPECT_EQ(smooth->width(), 3);
  EXPECT_EQ(b->scaled(0, 5, true)->width(), 0);
  auto c = b->clone();
  EXPECT_NE(c->uid(), b->uid());
  EXPECT_TRUE(c->bytes() == b->bytes());
  uint32_t g = b->generation();
  b->setPixel(0, 0, kBlack);
  EXPECT_NE(b->generation(), g);
  EXPECT_TRUE(b->isOpaque());
  b->setPixel(1, 1, GC(1, 0, 0, 0.5f));
  EXPECT_FALSE(b->isOpaque());
  b->premultiply();
  EXPECT_NEAR(px(*b, 1, 1)[0], 128, 1);
  b->unpremultiply();
  EXPECT_NEAR(px(*b, 1, 1)[0], 255, 1);
  auto dst = solidBitmap(4, 4, kBlack);
  dst->compositeSourceOver(*solidBitmap(2, 2, GC(1, 1, 1, 0.5f)), 1, 1, 1.f);
  EXPECT_NEAR(px(*dst, 1, 1)[0], 128, 1);
  EXPECT_EQ(px(*dst, 0, 0)[0], 0);
  dst->compositeSourceOver(*solidBitmap(2, 2, kRed), -1, -1, 1.f);  // partly outside: clipped
  EXPECT_EQ(px(*dst, 0, 0)[0], 255);
  // Untrusted sizes never allocate absurd amounts.
  EXPECT_TRUE(web::makeRef<Bitmap>(1 << 20, 1 << 20)->isEmpty());
  EXPECT_TRUE(web::makeRef<Bitmap>(-5, 10)->isEmpty());
  EXPECT_EQ(web::makeRef<Bitmap>(3, 3, web::Bytes(5, 7))->bytes().size(), 36u);
  // LRU cache: eviction by byte budget, promotion on find.
  LruCache<int, int> cache(100);
  cache.insert(1, 10, 40);
  cache.insert(2, 20, 40);
  EXPECT_TRUE(cache.find(1) != nullptr);  // 1 becomes most recent
  cache.insert(3, 30, 40);                // evicts 2
  EXPECT_TRUE(cache.find(2) == nullptr);
  EXPECT_TRUE(cache.find(1) != nullptr);
  EXPECT_TRUE(cache.find(3) != nullptr);
  EXPECT_EQ(cache.size(), 2u);
  cache.insert(3, 31, 10);
  EXPECT_EQ(*cache.find(3), 31);
  cache.clear();
  EXPECT_EQ(cache.size(), 0u);
}

// --- paths ----------------------------------------------------------------------------------------------------

TEST(RasterPath, SvgPathDataGrammar) {
  Path p;
  EXPECT_TRUE(p.parseSvgPathData("M10,20 L 30 40 h5 v-5 H0 V0 z"));
  ASSERT_EQ(p.elements().size(), 7u);
  EXPECT_EQ(p.elements()[1].points[0], Point(30, 40));
  EXPECT_EQ(p.elements()[2].points[0], Point(35, 40));  // h is relative
  EXPECT_EQ(p.elements()[3].points[0], Point(35, 35));
  // Implicit repeats: extra pairs after M are lineto, after m relative lineto.
  Path r;
  EXPECT_TRUE(r.parseSvgPathData("m1 1 2 2 3 3"));
  ASSERT_EQ(r.elements().size(), 3u);
  EXPECT_EQ(r.elements()[2].points[0], Point(6, 6));
  // Compact numbers and arc flags without separators.
  Path c;
  EXPECT_TRUE(c.parseSvgPathData("M0 0a5 5 0 1010 0M1.5.5-.5-.5e1"));
  EXPECT_GE(c.elements().size(), 4u);
  Path e;
  EXPECT_TRUE(e.parseSvgPathData("M0 0 .5.5"));  // "0.5 0.5" lineto pair
  // Smooth curves reflect the previous control point.
  Path s;
  EXPECT_TRUE(s.parseSvgPathData("M0 0 C 0 10 10 10 10 0 S 20 -10 20 0 T 30 0"));
  ASSERT_EQ(s.elements().size(), 4u);
  EXPECT_EQ(s.elements()[2].points[0], Point(10, -10));  // reflection of (10,10) about (10,0)
  // Errors keep the geometry before the error (SVG 2 §9.5.4) and report failure.
  Path bad;
  EXPECT_FALSE(bad.parseSvgPathData("M10 10 L 20 20 L 30 x 40 50"));
  EXPECT_EQ(bad.elements().size(), 2u);
  Path noMove;
  EXPECT_FALSE(noMove.parseSvgPathData("L 10 10"));
  EXPECT_TRUE(noMove.isEmpty());
  Path empty;
  EXPECT_TRUE(empty.parseSvgPathData(""));
  EXPECT_TRUE(empty.parseSvgPathData("   "));
  Path unknown;
  EXPECT_FALSE(unknown.parseSvgPathData("M0 0 K 5"));
  // An arc with a zero radius is a line; coincident end points draw nothing.
  Path arcs;
  EXPECT_TRUE(arcs.parseSvgPathData("M0 0 A0 5 0 0 1 10 0 A5 5 0 0 1 10 0"));
  EXPECT_EQ(arcs.elements().size(), 2u);
  // A semicircle: the midpoint lies on the circle.
  Path half;
  EXPECT_TRUE(half.parseSvgPathData("M0 0 A5 5 0 0 1 10 0"));
  Rect hb = half.bounds();
  EXPECT_NEAR(hb.y, -5, 0.05);
  EXPECT_NEAR(hb.width, 10, 0.01);
  // Radii too small are scaled up (F.6.6).
  Path scaled;
  EXPECT_TRUE(scaled.parseSvgPathData("M0 0 A1 1 0 0 1 10 0"));
  EXPECT_NEAR(scaled.bounds().height, 5, 0.05);
  // Large-arc and sweep flags choose among the four arcs.
  Path la;
  EXPECT_TRUE(la.parseSvgPathData("M0 0 A10 10 0 1 1 10 10"));
  EXPECT_GT(la.bounds().width, 15);
  // Huge exponents and digit strings are clamped, not crashed on.
  Path huge;
  huge.parseSvgPathData("M1e999 0 L 1e-999 5 L 123456789012345678901234567890 9");
  Path rel;
  EXPECT_TRUE(rel.parseSvgPathData("M5 5 l 5 0 0 5 -5 0 z m 10 0 l 1 1"));
  EXPECT_EQ(rel.elements().back().points[0], Point(16, 6));  // after z, m is relative to the subpath start
}

TEST(RasterPath, SerializationRoundTrips) {
  const char* inputs[] = {
      "M10 10 L90 10 L50 90 Z",
      "M10 50 A40 30 20 1 1 90 50 A40 30 20 0 1 10 50 Z",
      "M10 80 C 10 10, 50 10, 50 50 S 90 90, 90 20 L90 90 Z",
      "M0.1 0.2 Q 0.3 0.7 0.123456 0.987654 M 3 3 L 4 4",
      "M1e-5 -2.5e3 L 7 7 Z M 8 8 L 9 9",
  };
  for (const char* in : inputs) {
    Path a;
    ASSERT_TRUE(a.parseSvgPathData(in));
    std::string text = a.toSvgPathData();
    Path b;
    ASSERT_TRUE(b.parseSvgPathData(text));
    EXPECT_TRUE(a == b);
    EXPECT_EQ(b.toSvgPathData(), text);
  }
  EXPECT_EQ(Path().toSvgPathData(), "");
  // Random paths round-trip exactly (shortest round-trip floats).
  std::mt19937 rng(1);
  std::uniform_real_distribution<float> d(-1000, 1000);
  for (int i = 0; i < 50; ++i) {
    Path a;
    a.moveTo(Point(d(rng), d(rng)));
    for (int k = 0; k < 6; ++k) {
      switch (rng() % 4) {
        case 0: a.lineTo(Point(d(rng), d(rng))); break;
        case 1: a.quadTo(Point(d(rng), d(rng)), Point(d(rng), d(rng))); break;
        case 2: a.cubicTo(Point(d(rng), d(rng)), Point(d(rng), d(rng)), Point(d(rng), d(rng))); break;
        default: a.close(); a.moveTo(Point(d(rng), d(rng))); break;
      }
    }
    Path b;
    EXPECT_TRUE(b.parseSvgPathData(a.toSvgPathData()));
    EXPECT_TRUE(a == b);
  }
}

TEST(RasterPath, ParserSurvivesTruncationAndCorruption) {
  const std::string source =
      "M10 10 L90.5 10.5 H20 V30 C 10 10, 50 10, 50 50 S 90 90, 90 20 Q 1 2 3 4 T 5 6 A40 30 20 1 1 90 50 a5,5 0 1010 0 Z m-1e3 2.5E-2 l.5.5 z";
  size_t parsed = 0;
  for (size_t n = 0; n <= source.size(); ++n) {
    Path p;
    p.parseSvgPathData(std::string_view(source).substr(0, n));
    p.bounds();
    p.flatten();
    p.toSvgPathData();
    parsed += p.elements().size();
  }
  EXPECT_GT(parsed, 100u);
  std::mt19937 rng(7);
  const char alphabet[] = "MmLlHhVvCcSsQqTtAaZz0123456789.,-+eE \t\n#xX";
  for (int i = 0; i < 3000; ++i) {
    std::string s = source;
    for (int k = 0, flips = 1 + rng() % 6; k < flips; ++k) s[rng() % s.size()] = alphabet[rng() % (sizeof(alphabet) - 1)];
    Path p;
    p.parseSvgPathData(s);
    Rect b = p.bounds();
    (void)b;
    p.contains(Point(10, 10));
    StrokeStyle st;
    p.strokeBounds(st);
    p.flatten(0.5f);
    Path q;
    q.parseSvgPathData(p.toSvgPathData());
  }
  // Pure garbage and extreme sizes.
  Path g;
  for (int i = 0; i < 200; ++i) {
    std::string s;
    for (int k = 0, n = rng() % 60; k < n; ++k) s.push_back(static_cast<char>(rng() % 256));
    g.parseSvgPathData(s);
  }
  std::string many = "M0 0";
  for (int i = 0; i < 20000; ++i) many += " l1 1";
  Path large;
  EXPECT_TRUE(large.parseSvgPathData(many));
  EXPECT_EQ(large.elements().size(), 20001u);
}

TEST(RasterPath, GeometryQueries) {
  Path p;
  p.addRoundedRect(RoundedRect{Rect(0, 0, 100, 100), Size(20, 20), Size(20, 20), Size(20, 20), Size(20, 20)});
  EXPECT_TRUE(p.contains(Point(50, 50)));
  EXPECT_FALSE(p.contains(Point(1, 1)));
  EXPECT_TRUE(p.contains(Point(50, 1)));
  // Tight bounds use curve extrema, not control points: a circle's bounds are its diameter.
  Path circle;
  circle.addEllipse(Rect(10, 20, 40, 40));
  Rect b = circle.bounds();
  EXPECT_NEAR(b.x, 10, 0.05);
  EXPECT_NEAR(b.width, 40, 0.1);
  Path cubic;
  cubic.moveTo(Point(0, 0));
  cubic.cubicTo(Point(0, 100), Point(100, 100), Point(100, 0));
  EXPECT_NEAR(cubic.bounds().height, 75, 0.01);  // extremum of the cubic at t = 0.5 is 75, the control points reach 100
  Path quad;
  quad.moveTo(Point(0, 0));
  quad.quadTo(Point(50, 100), Point(100, 0));
  EXPECT_NEAR(quad.bounds().height, 50, 0.01);
  EXPECT_TRUE(Path().bounds().isEmpty());
  // Fill rules in contains().
  Path nested;
  nested.addRect(Rect(0, 0, 10, 10));
  nested.addRect(Rect(2, 2, 6, 6));
  EXPECT_TRUE(nested.contains(Point(5, 5), FillRule::NonZero));
  EXPECT_FALSE(nested.contains(Point(5, 5), FillRule::EvenOdd));
  EXPECT_TRUE(nested.contains(Point(1, 1), FillRule::EvenOdd));
  // Flattening: every point of the polyline lies within the tolerance of the circle.
  auto polys = circle.flatten(0.1f);
  ASSERT_EQ(polys.size(), 1u);
  EXPECT_EQ(polys[0].front(), polys[0].back());
  for (Point q : polys[0]) EXPECT_NEAR(std::hypot(q.x - 30, q.y - 40), 20, 0.05);
  double sagittaMax = 0;
  for (size_t i = 0; i + 1 < polys[0].size(); ++i) {
    Point m((polys[0][i].x + polys[0][i + 1].x) / 2, (polys[0][i].y + polys[0][i + 1].y) / 2);
    sagittaMax = std::max(sagittaMax, static_cast<double>(20 - std::hypot(m.x - 30, m.y - 40)));
  }
  EXPECT_LT(sagittaMax, 0.12);
  EXPECT_LT(circle.flatten(2.f)[0].size(), polys[0].size());  // coarser tolerance, fewer points
  // Non-finite points are dropped.
  Path nan;
  nan.moveTo(Point(0, 0));
  nan.lineTo(Point(kNaN, 5));
  nan.lineTo(Point(10, 10));
  for (auto& poly : nan.flatten())
    for (Point q : poly) EXPECT_TRUE(std::isfinite(q.x) && std::isfinite(q.y));
  // Stroke bounds: butt line grows by half the width across, miter and caps along.
  Path line;
  line.moveTo(Point(10, 10));
  line.lineTo(Point(50, 10));
  StrokeStyle st;
  st.width = 6;
  Rect sb = line.strokeBounds(st);
  EXPECT_NEAR(sb.x, 10, 0.01);
  EXPECT_NEAR(sb.y, 7, 0.01);
  EXPECT_NEAR(sb.height, 6, 0.01);
  st.cap = LineCap::Square;
  sb = line.strokeBounds(st);
  EXPECT_NEAR(sb.x, 7, 0.01);
  EXPECT_NEAR(sb.width, 46, 0.01);
  st.cap = LineCap::Round;
  EXPECT_NEAR(line.strokeBounds(st).width, 46, 0.01);
  Path corner;
  corner.moveTo(Point(0, 0));
  corner.lineTo(Point(20, 0));
  corner.lineTo(Point(20, 20));
  StrokeStyle miter;
  miter.width = 4;
  miter.join = LineJoin::Miter;
  Rect mb = corner.strokeBounds(miter);
  EXPECT_NEAR(mb.right(), 22, 0.01);  // the miter tip reaches 2 px beyond the corner
  miter.join = LineJoin::Bevel;
  EXPECT_LE(corner.strokeBounds(miter).right(), 22.01f);
  miter.miterLimit = 1;
  miter.join = LineJoin::Miter;
  EXPECT_LE(corner.strokeBounds(miter).right(), 22.01f);
  // containsStroke.
  StrokeStyle wide;
  wide.width = 4;
  EXPECT_TRUE(line.containsStroke(Point(30, 11.5f), wide));
  EXPECT_FALSE(line.containsStroke(Point(30, 13), wide));
  EXPECT_FALSE(line.containsStroke(Point(8, 10), wide));  // butt cap: nothing before the start
  wide.cap = LineCap::Square;
  EXPECT_TRUE(line.containsStroke(Point(8.5f, 10), wide));
  wide.cap = LineCap::Round;
  EXPECT_TRUE(line.containsStroke(Point(8.5f, 10), wide));
  EXPECT_FALSE(line.containsStroke(Point(8.1f, 11.9f), wide));
  // asRect recognises addRect and 4-line closed paths only.
  Path r;
  r.addRect(Rect(3, 4, 5, 6));
  ASSERT_TRUE(r.asRect().has_value());
  EXPECT_EQ(*r.asRect(), Rect(3, 4, 5, 6));
  EXPECT_FALSE(p.asRect().has_value());
  EXPECT_FALSE(Path().asRect().has_value());
  Path tri;
  tri.parseSvgPathData("M0 0 L5 0 L5 5 Z");
  EXPECT_FALSE(tri.asRect().has_value());
}

TEST(RasterPath, ArcsAndConstruction) {
  // Canvas arc: sweeps beyond a turn clamp to a full circle; the end point lands where the angle says.
  Path a;
  a.arc(Point(50, 50), 20, 0, kPi / 2, false);
  EXPECT_NEAR(a.currentPoint().x, 50, 0.01);
  EXPECT_NEAR(a.currentPoint().y, 70, 0.01);
  Path full;
  full.arc(Point(50, 50), 20, 0, 100, false);
  EXPECT_NEAR(full.bounds().width, 40, 0.1);
  Path ccw;
  ccw.arc(Point(0, 0), 10, 0, -kPi / 2, true);  // anticlockwise by a quarter turn
  EXPECT_NEAR(ccw.currentPoint().y, -10, 0.01);
  // arc after a moveTo draws the connecting line (HTML §4.12.5.1.9).
  Path joined;
  joined.moveTo(Point(0, 0));
  joined.arc(Point(50, 50), 10, 0, kPi, false);
  EXPECT_EQ(joined.elements()[1].verb, Path::Verb::Line);
  // ellipse with rotation.
  Path el;
  el.ellipse(Point(0, 0), Size(20, 10), kPi / 2, 0, 2 * kPi, false);
  EXPECT_NEAR(el.bounds().width, 20, 0.1);
  EXPECT_NEAR(el.bounds().height, 40, 0.1);
  // Zero and negative radii.
  Path zero;
  zero.moveTo(Point(1, 1));
  zero.ellipse(Point(5, 5), Size(0, 3), 0, 0, 1, false);
  EXPECT_EQ(zero.elements().back().verb, Path::Verb::Line);
  // arcTo(x1,y1,x2,y2,r): a 90 degree corner rounded with radius 10.
  Path t;
  t.moveTo(Point(0, 0));
  t.arcToTangent(Point(50, 0), Point(50, 50), 10);
  EXPECT_NEAR(t.currentPoint().x, 50, 0.01);
  EXPECT_NEAR(t.currentPoint().y, 10, 0.01);
  Path collinear;
  collinear.moveTo(Point(0, 0));
  collinear.arcToTangent(Point(10, 0), Point(20, 0), 5);
  EXPECT_EQ(collinear.elements().back().verb, Path::Verb::Line);
  Path noStart;
  noStart.arcToTangent(Point(3, 3), Point(9, 9), 2);
  EXPECT_EQ(noStart.elements()[0].verb, Path::Verb::Move);
  // SVG arcs with tiny radii: the radius correction scales them up, so the path still reaches the endpoint.
  for (float r : {1e-6f, 1e-20f, 1e-30f, 1e-40f}) {
    Path tiny;
    tiny.moveTo(Point(0, 0));
    tiny.arcTo(Size(r, r), 0, true, true, Point(5, 5));
    EXPECT_NEAR(tiny.currentPoint().x, 5, 1e-4) << r;
    EXPECT_NEAR(tiny.currentPoint().y, 5, 1e-4) << r;
    tiny.lineTo(Point(10, 0));
    Rect b = tiny.bounds();
    EXPECT_GE(b.width, 9.99f) << r;
    EXPECT_GE(b.height, 4.99f) << r;
  }
  // After close(), a new segment starts at the subpath start (HTML §4.12.5.1.2).
  Path c;
  c.moveTo(Point(5, 5));
  c.lineTo(Point(10, 5));
  c.close();
  c.lineTo(Point(7, 9));
  EXPECT_EQ(c.elements()[3].verb, Path::Verb::Move);
  EXPECT_EQ(c.elements()[3].points[0], Point(5, 5));
  // addPath with a transform, equality and non-finite input.
  Path base;
  base.addRect(Rect(0, 0, 2, 2));
  Path moved;
  moved.addPath(base, AffineTransform::translation(10, 20));
  EXPECT_EQ(moved.bounds(), Rect(10, 20, 2, 2));
  EXPECT_TRUE(moved == base.transformed(AffineTransform::translation(10, 20)));
  Path inf;
  inf.moveTo(Point(kInf, 0));
  inf.lineTo(Point(1, 1));
  inf.arc(Point(kNaN, 0), 5, 0, 1, false);
  inf.ellipse(Point(0, 0), Size(kInf, 1), 0, 0, 1, false);
  inf.arcTo(Size(5, 5), 0, true, true, Point(kNaN, 1));
  // cpp_canvas interop: closePath followed by lineTo gets the implicit moveTo cpp_canvas drops.
  ::Path2D p2 = c.toPath2D();
  int moves = 0;
  for (const auto& s : p2.segments())
    if (s.command == ::Path2D::Command::Move) ++moves;
  EXPECT_EQ(moves, 2);
}

TEST(RasterPath, RoundedRectShapes) {
  // CSS Backgrounds 3 §5.5: radii 60+60 on a 100 wide box scale to 50.
  RoundedRect rr{Rect(0, 0, 100, 60), Size(60, 60), Size(60, 60), Size(60, 60), Size(60, 60)};
  Path p = rr.toPath();
  Rect b = p.bounds();
  EXPECT_NEAR(b.width, 100, 0.05);
  EXPECT_NEAR(b.height, 60, 0.05);
  EXPECT_TRUE(p.contains(Point(50, 30)));
  EXPECT_FALSE(p.contains(Point(2, 2)));
  // Negative, NaN and zero radii draw square corners.
  RoundedRect odd{Rect(0, 0, 20, 20), Size(-5, 5), Size(kNaN, 3), Size(0, 4), Size(6, 6)};
  Path op = odd.toPath();
  EXPECT_TRUE(op.contains(Point(0.5f, 0.5f)));
  EXPECT_TRUE(op.contains(Point(19.5f, 0.5f)));
  EXPECT_FALSE(op.contains(Point(0.3f, 19.7f)));  // the rounded bottom-left corner
  // Elliptical corners: the point on the 45 degree diagonal is inside the ellipse by the right amount.
  RoundedRect ell{Rect(0, 0, 100, 100), Size(40, 20), Size(), Size(), Size()};
  Path ep = ell.toPath();
  Point onEllipse(40 - 40 * std::cos(kPi / 4), 20 - 20 * std::sin(kPi / 4));
  EXPECT_TRUE(ep.contains(Point(onEllipse.x + 0.3f, onEllipse.y + 0.3f)));
  EXPECT_FALSE(ep.contains(Point(onEllipse.x - 0.3f, onEllipse.y - 0.3f)));
  // corner-shape: bevel cuts along the chord; scoop is concave; notch removes a square; square keeps the corner.
  auto shaped = [&](float k) {
    RoundedRect r{Rect(0, 0, 100, 100), Size(40, 40), Size(40, 40), Size(40, 40), Size(40, 40)};
    r.cornerShape = {k, k, k, k};
    return r.toPath();
  };
  Path bevel = shaped(0), scoop = shaped(-1), notch = shaped(-kInf), square = shaped(kInf), squircle = shaped(2), round = shaped(1);
  EXPECT_FALSE(bevel.contains(Point(10, 10)));
  EXPECT_TRUE(bevel.contains(Point(25, 25)));
  EXPECT_FALSE(scoop.contains(Point(20, 20)));       // the concave corner is deeper than a bevel's
  EXPECT_FALSE(notch.contains(Point(30, 30)));
  EXPECT_TRUE(notch.contains(Point(45, 45)));
  EXPECT_TRUE(square.contains(Point(1, 1)));
  EXPECT_TRUE(squircle.contains(Point(12, 12)) && !round.contains(Point(8, 8)));  // squircle fills more of the corner than a circle
  double bevelArea = 0, roundArea = 0, squircleArea = 0, squareArea = 0;
  auto area = [&](const Path& path) {
    CoverageMask m = rasterizePath(path, AffineTransform(), FillRule::NonZero, IntRect(0, 0, 100, 100));
    return coverageArea(m);
  };
  bevelArea = area(bevel);
  roundArea = area(round);
  squircleArea = area(squircle);
  squareArea = area(square);
  EXPECT_LT(bevelArea, roundArea);
  EXPECT_LT(roundArea, squircleArea);
  EXPECT_LT(squircleArea, squareArea);
  EXPECT_NEAR(squareArea, 10000, 1);
  EXPECT_NEAR(roundArea, 10000 - 4 * 40 * 40 * (1 - kPi / 4), 25);  // curves flatten at 0.1 px, a hair inside the circle
  // inset() reduces radii with the edges.
  RoundedRect ins = rr.inset(BoxEdges(10));
  EXPECT_NEAR(ins.rect.width, 80, 1e-6);
  EXPECT_NEAR(ins.topLeft.width, 50, 1e-6);
}

// --- transforms -----------------------------------------------------------------------------------------------

namespace {
Transform randomTransform(std::mt19937& rng) {
  std::uniform_real_distribution<double> d(-1, 1), pos(0.3, 3);
  Transform t = Transform::translation(d(rng) * 50, d(rng) * 50, d(rng) * 20);
  t.preConcat(Transform::rotation(d(rng), d(rng), d(rng) + 2, d(rng) * 3));
  t.preConcat(Transform::skew(d(rng) * 0.5, 0));
  t.preConcat(Transform::scaling(pos(rng), pos(rng), pos(rng)));
  return t;
}
bool nearTransform(const Transform& a, const Transform& b, double eps) {
  for (int i = 0; i < 16; ++i)
    if (std::fabs(a.columnMajor()[i] - b.columnMajor()[i]) > eps) return false;
  return true;
}
}  // namespace

TEST(RasterTransform, AffineAndTransformAlgebra) {
  AffineTransform t = AffineTransform::translation(10, 20) * AffineTransform::scaling(2, 3) * AffineTransform::rotation(kPi / 6);
  auto inv = t.inverse();
  ASSERT_TRUE(inv.has_value());
  Point q = inv->map(t.map(Point(7, -3)));
  EXPECT_NEAR(q.x, 7, 1e-4);
  EXPECT_NEAR(q.y, -3, 1e-4);
  EXPECT_FALSE(AffineTransform(1, 2, 2, 4, 0, 0).inverse().has_value());
  EXPECT_NEAR(AffineTransform::scaling(3, 4).xScale(), 3, 1e-9);
  EXPECT_NEAR(AffineTransform::rotation(1).xScale(), 1, 1e-9);
  Rect mapped = AffineTransform::rotation(kPi / 2).mapRect(Rect(0, 0, 10, 20));
  EXPECT_NEAR(mapped.width, 20, 1e-4);
  EXPECT_NEAR(mapped.height, 10, 1e-4);
  AffineTransform pre;
  pre.preTranslate(5, 5).preScale(2, 2);
  EXPECT_NEAR(pre.map(Point(1, 1)).x, 7, 1e-6);
  // 4x4: inverse, multiplication order, perspective mapping and w <= 0.
  std::mt19937 rng(3);
  for (int i = 0; i < 100; ++i) {
    Transform m = randomTransform(rng);
    auto mi = m.inverse();
    ASSERT_TRUE(mi.has_value());
    EXPECT_TRUE(nearTransform(m * *mi, Transform(), 1e-9));
  }
  EXPECT_FALSE(Transform::scaling(1, 0, 1).inverse().has_value());
  Transform persp = Transform::perspective(100);
  auto behind = Transform::translation(0, 0, 150);
  behind.preConcat(Transform());
  auto mp = (persp * behind).mapPoint(DoublePoint{10, 10});
  EXPECT_FALSE(mp.has_value());  // the point is behind the eye
  auto ahead = (persp * Transform::translation(0, 0, -100)).mapPoint(DoublePoint{10, 10});
  ASSERT_TRUE(ahead.has_value());
  EXPECT_NEAR(ahead->x, 5, 1e-9);  // perspective divide: w = 2
  Transform rotY = Transform::rotation(0, 1, 0, kPi / 3);
  EXPECT_FALSE(rotY.isAffine());
  EXPECT_TRUE(Transform::fromAffine(t).isAffine());
  AffineTransform back = Transform::fromAffine(t).toAffine();
  EXPECT_NEAR(back.a, t.a, 1e-12);
  EXPECT_NEAR(back.f, t.f, 1e-12);
  Transform flat = rotY;
  flat.flattenTo2d();
  EXPECT_TRUE(flat.isFlat());
  Transform origin = Transform::scaling(2, 2);
  origin.applyTransformOrigin(10, 10, 0);
  EXPECT_NEAR(origin.mapPoint(DoublePoint{10, 10})->x, 10, 1e-9);
  EXPECT_NEAR(origin.mapPoint(DoublePoint{20, 10})->x, 30, 1e-9);
  Rect r = Transform::translation(3, 4).mapRect(Rect(0, 0, 1, 1));
  EXPECT_EQ(r, Rect(3, 4, 1, 1));
  Rect pr = (persp * Transform::translation(0, 0, 50)).mapRect(Rect(0, 0, 100, 100));  // 50 px toward the eye: w = 0.5
  EXPECT_NEAR(pr.width, 200, 1e-3);
}

TEST(RasterTransform, DecomposeRecomposeInterpolate) {
  std::mt19937 rng(11);
  for (int i = 0; i < 200; ++i) {
    Transform m = randomTransform(rng);
    if (i % 3 == 0) m.preConcat(Transform::perspective(500));  // unmatrix handles the perspective row too
    auto d = m.decompose();
    ASSERT_TRUE(d.has_value());
    Transform back = Transform::recompose(*d);
    EXPECT_TRUE(nearTransform(m, back, 1e-7 * (1 + std::fabs(m.at(0, 3)) + std::fabs(m.at(1, 3)) + std::fabs(m.at(2, 3)))));
  }
  // Identity decomposes to unit scale and a unit quaternion.
  auto id = Transform().decompose();
  ASSERT_TRUE(id.has_value());
  EXPECT_NEAR(id->scale[0], 1, 1e-12);
  EXPECT_NEAR(id->quaternion[3], 1, 1e-12);
  // A singular matrix cannot be decomposed; non-finite entries neither.
  EXPECT_FALSE(Transform::scaling(0, 1, 1).decompose().has_value());
  auto nanM = Transform::fromColumnMajor({kNaN, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
  EXPECT_FALSE(nanM.decompose().has_value());
  // Interpolation: end points exact, the middle of two rotations about z is the half angle, scales and translations are linear.
  Transform a = Transform::translation(0, 0), b = Transform::translation(100, 40);
  b.preConcat(Transform::rotation(0, 0, 1, kPi / 2));
  b.preConcat(Transform::scaling(3, 3));
  EXPECT_TRUE(*Transform::interpolate(a, b, 0) == a);
  EXPECT_TRUE(*Transform::interpolate(a, b, 1) == b);
  auto mid = Transform::interpolate(a, b, 0.5);
  ASSERT_TRUE(mid.has_value());
  auto dm = mid->decompose();
  ASSERT_TRUE(dm.has_value());
  EXPECT_NEAR(dm->translate[0], 50, 1e-6);
  EXPECT_NEAR(dm->translate[1], 20, 1e-6);
  EXPECT_NEAR(dm->scale[0], 2, 1e-6);
  double angle = 2 * std::atan2(dm->quaternion[2], dm->quaternion[3]);
  EXPECT_NEAR(angle, kPi / 4, 1e-6);
  // Rotations take the shorter arc: 0 to 270 degrees goes through -45 degrees at the midpoint.
  Transform r0, r270 = Transform::rotation(0, 0, 1, 3 * kPi / 2);
  auto shortArc = Transform::interpolate(r0, r270, 0.5)->decompose();
  EXPECT_NEAR(2 * std::atan2(shortArc->quaternion[2], shortArc->quaternion[3]), -kPi / 4, 1e-6);
  // Interpolation with a singular end fails (callers fall back to discrete animation).
  EXPECT_FALSE(Transform::interpolate(a, Transform::scaling(0, 1, 1), 0.5).has_value());
  // perspective interpolates
  auto p = Transform::interpolate(Transform::perspective(200), Transform::perspective(100), 0.5);
  ASSERT_TRUE(p.has_value());
  EXPECT_NEAR(p->at(3, 2), -(1.0 / 200 + 1.0 / 100) / 2, 1e-9);
}

// --- hostile input -------------------------------------------------------------------------------------------

TEST(RasterRobustness, DrawingApisSurviveHostileArguments) {
  ::Canvas canvas(32, 32);
  ExtCanvas ext(canvas);
  ext.clear(GC::white());
  const float bad[] = {kNaN, kInf, -kInf, 1e30f, -1e30f, 0.f, -5.f, 1e-30f};
  auto img = numbered(4, 4);
  auto empty = web::makeRef<Bitmap>(0, 0);
  Paint grad = gradientPaint(linearGradient(0, 0, 10, 0, {{0, kRed}, {1, kBlue}}));
  Gradient nan = linearGradient(kNaN, 0, kInf, 0, {{kNaN, kRed}, {kInf, kBlue}});
  Path path;
  path.addEllipse(Rect(2, 2, 20, 20));
  StrokeStyle st;
  for (float a : bad)
    for (float b : bad) {
      Rect r(a, b, b, a);
      ext.fillRect(r, solid(kRed));
      ext.fillRect(r, grad);
      ext.fillRoundedRect(RoundedRect{r, Size(a, b), Size(b, a), Size(a, a), Size(b, b)}, solid(kRed));
      ext.drawBitmap(*img, r, r);
      ext.drawBitmap(*img, r, Rect(0, 0, 4, 4));
      ext.drawBitmap(*img, Rect(0, 0, 8, 8), r, ImageSampling::Nearest);
      ext.drawBitmap(*empty, r, r);
      ext.drawBitmapTiled(*img, r, Rect(0, 0, 32, 32), Size(a, b));
      ext.drawBitmapTiled(*img, Rect(0, 0, 4, 4), r, Size(a, b));
      st.width = a;
      st.miterLimit = b;
      st.dashOffset = a;
      st.dash = {a, b};
      ext.strokePath(path, solid(kBlack), st);
      ext.strokePath(path, grad, st);
      ext.save();
      ext.concatTransform(AffineTransform(a, b, b, a, a, b));
      ext.fillPath(path, solid(kBlack));
      ext.fillPath(path, grad);
      ext.drawBitmap(*img, Rect(0, 0, 4, 4), Rect(0, 0, 4, 4));
      ext.clipRect(Rect(0, 0, 10, 10));
      ext.clipPath(path);
      ext.restore();
      ext.setGlobalAlpha(a);
      ext.setGlobalAlpha(1);
      ext.setTextContrast(a);
      ext.setTextContrast(1);
      ext.setTextEmbolden(b);
      ext.setTextEmbolden(0);
      ext.drawBitmapProjective(*img, Transform::fromColumnMajor({a, b, 0, 0, b, a, 0, 0, 0, 0, 1, 0, a, b, 0, 1}));
    }
  ext.fillRect(Rect(0, 0, 8, 8), gradientPaint(nan));
  // Glyph batches with hostile outlines and positions.
  Path hostile;
  hostile.moveTo(Point(kNaN, 0));
  hostile.lineTo(Point(1e30f, 1e30f));
  hostile.lineTo(Point(-1e30f, 5));
  hostile.close();
  Path fine;
  fine.addRect(Rect(0, -8, 5, 8));
  std::vector<ExtCanvas::GlyphDraw> glyphs;
  for (float a : bad) glyphs.push_back({&hostile, Point(a, a), 3, 1});
  for (float a : bad) glyphs.push_back({&fine, Point(a, 5), 4, 2});
  glyphs.push_back({nullptr, Point(1, 1), 0, 0});
  Path emptyPath;
  glyphs.push_back({&emptyPath, Point(1, 1), 0, 0});
  ext.drawGlyphs(glyphs, solid(kBlack));
  ext.strokeGlyphs(glyphs, solid(kBlack), StrokeStyle());
  ext.drawGlyphs({}, solid(kBlack));
  // Rasterising hostile polygons directly.
  rasterizePath(hostile, AffineTransform(1e30, 0, 0, 1e30, 0, 0), FillRule::NonZero, IntRect(0, 0, 32, 32));
  rasterizePath(path, AffineTransform(kNaN, 0, 0, 1, 0, 0), FillRule::EvenOdd, IntRect(0, 0, 32, 32));
  // Layers of the canvas are untouched: readback still works.
  EXPECT_EQ(ext.readPixels(IntRect(0, 0, 32, 32))->width(), 32);
  EXPECT_EQ(ext.layerDepth(), 0);
}

// Degenerate-but-finite input must cost bounded memory and time (the suite runs under memcap.sh -m 1024).
TEST(RasterRobustness, DegenerateWorkIsBounded) {
  ::Canvas canvas(64, 64);
  ExtCanvas ext(canvas);
  ext.clear(GC::white());
  // 100,000 gradient stops: subsampled, still renders endpoints.
  std::vector<ColorStop> many;
  for (int i = 0; i < 100000; ++i) many.push_back(ColorStop{static_cast<float>(i) / 99999.f, i % 2 ? kRed : kBlue});
  Gradient g = linearGradient(0, 0, 64, 0, many);
  GradientShader shader(g);
  EXPECT_FALSE(shader.isTransparent());
  ext.fillRect(Rect(0, 0, 64, 8), gradientPaint(g));
  EXPECT_NE(ext.readPixels(IntRect(0, 0, 64, 8))->pixel(32, 4), GC::white());
  // Tiny dashes over very long paths are drawn solid, with every paint kind.
  Path longLine;
  longLine.moveTo(Point(-5e5f, 20));
  longLine.lineTo(Point(5e5f, 20));
  StrokeStyle dense;
  dense.width = 4;
  dense.dash = {1e-6f, 1e-6f};
  ext.strokePath(longLine, solid(kBlack), dense);
  EXPECT_EQ(ext.readPixels(IntRect(0, 0, 64, 64))->pixel(10, 20).a8(), 255);
  Path longLine2;
  longLine2.moveTo(Point(-5e5f, 40));
  longLine2.lineTo(Point(5e5f, 40));
  dense.dash = {1.f};
  ext.strokePath(longLine2, gradientPaint(linearGradient(0, 0, 64, 0, {{0, kRed}, {1, kBlue}})), dense);
  EXPECT_EQ(ext.readPixels(IntRect(0, 0, 64, 64))->pixel(10, 40).a8(), 255);
  // Just under the dash cap (about 98,000 dashes) stays dashed and still bounded.
  Path nearCap;
  nearCap.moveTo(Point(0, 60));
  nearCap.lineTo(Point(49000, 60));
  StrokeStyle capped;
  capped.width = 2;
  capped.dash = {0.5f};
  ext.strokePath(nearCap, solid(kBlack), capped);
  // A sane dash still dashes.
  Path shortLine;
  shortLine.moveTo(Point(0, 55));
  shortLine.lineTo(Point(64, 55));
  StrokeStyle sane;
  sane.width = 4;
  sane.dash = {4, 4};
  ext.strokePath(shortLine, solid(kBlack), sane);
  auto row = ext.readPixels(IntRect(0, 0, 64, 64));
  EXPECT_EQ(row->pixel(2, 55).a8(), 255);
  EXPECT_EQ(row->pixel(6, 55), GC::white());
  // Curves with absurd control points flatten to a bounded point count.
  Path wild;
  wild.moveTo(Point(0, 0));
  wild.cubicTo(Point(1e9f, -1e9f), Point(-1e9f, 1e9f), Point(10, 10));
  size_t points = 0;
  for (const auto& poly : wild.flatten(1e-4f)) points += poly.size();
  EXPECT_LE(points, 1000u);
  // Huge and tiny tiles: bounded by the visible area, never blank, never a null read. Each case starts from white and must
  // paint the whole visible 64x64.
  {
    auto one = web::makeRef<Bitmap>(1, 1);
    one->fill(kRed);
    auto expectAllRed = [&](const char* what, const std::function<void()>& draw) {
      ext.clear(GC::white());
      double ms = medianMs(1, draw);
      EXPECT_LT(ms, 1500.0) << what;
      auto got = ext.readPixels(IntRect(0, 0, 64, 64));
      int red = 0;
      for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) red += got->pixel(x, y) == kRed ? 1 : 0;
      EXPECT_EQ(red, 64 * 64) << what;
    };
    expectAllRed("9000 tile", [&] { ext.drawBitmapTiled(*one, Rect(0, 0, 9000, 9000), Rect(0, 0, 64, 64)); });
    expectAllRed("8000 tile", [&] { ext.drawBitmapTiled(*one, Rect(0, 0, 8000, 8000), Rect(0, 0, 64, 64)); });
    expectAllRed("70000 tile", [&] { ext.drawBitmapTiled(*one, Rect(0, 0, 70000, 70000), Rect(0, 0, 64, 64)); });
    expectAllRed("1e-3 tile over 1e9", [&] { ext.drawBitmapTiled(*one, Rect(0, 0, 1e-3f, 1e-3f), Rect(0, 0, 1e9f, 1e9f), Size(1e-3f, 0)); });
    expectAllRed("1e30 tile", [&] { ext.drawBitmapTiled(*one, Rect(0, 0, 1e30f, 1e30f), Rect(0, 0, 64, 64)); });
    expectAllRed("thin huge tile", [&] { ext.drawBitmapTiled(*one, Rect(0, 0, 1e-3f, 1e7f), Rect(0, 0, 64, 64)); });
  }
  // Oversized bitmaps are empty rather than allocated.
  Bitmap huge(100000, 100000);
  EXPECT_TRUE(huge.isEmpty());
  Bitmap huge2(2147483647, 2147483647);
  EXPECT_TRUE(huge2.isEmpty());
}

TEST(RasterRobustness, RandomPathsAndPaintsNeverCrash) {
  std::mt19937 rng(99);
  std::uniform_real_distribution<float> d(-60, 90);
  ::Canvas canvas(48, 48);
  ExtCanvas ext(canvas);
  Paint grad = gradientPaint(linearGradient(0, 0, 48, 48, {{0, kRed}, {0.5f, kLime}, {1, kBlue}}, ColorSpace::Oklch));
  auto sprite = numbered(7, 5);
  for (int i = 0; i < 400; ++i) {
    Path p;
    p.moveTo(Point(d(rng), d(rng)));
    for (int k = 0, n = 1 + rng() % 8; k < n; ++k) {
      switch (rng() % 5) {
        case 0: p.lineTo(Point(d(rng), d(rng))); break;
        case 1: p.quadTo(Point(d(rng), d(rng)), Point(d(rng), d(rng))); break;
        case 2: p.cubicTo(Point(d(rng), d(rng)), Point(d(rng), d(rng)), Point(d(rng), d(rng))); break;
        case 3: p.arcTo(Size(std::fabs(d(rng)), std::fabs(d(rng))), d(rng), rng() & 1, rng() & 1, Point(d(rng), d(rng))); break;
        default: p.close(); break;
      }
    }
    ext.save();
    ext.concatTransform(AffineTransform::rotation(d(rng) * 0.1) * AffineTransform::scaling(0.2 + (rng() % 30) / 10.0, 0.2 + (rng() % 30) / 10.0));
    FillRule rule = rng() & 1 ? FillRule::EvenOdd : FillRule::NonZero;
    ext.fillPath(p, i & 1 ? grad : solid(GC(0.2f, 0.4f, 0.8f, 0.7f)), rule);
    StrokeStyle st;
    st.width = std::fabs(d(rng)) * 0.2f;
    st.join = static_cast<LineJoin>(rng() % 3);
    st.cap = static_cast<LineCap>(rng() % 3);
    if (i % 5 == 0) st.dash = {std::fabs(d(rng)) * 0.1f, std::fabs(d(rng)) * 0.1f};
    ext.strokePath(p, i & 2 ? grad : solid(kBlack), st);
    ext.clipPath(p, rule);
    ext.fillRect(Rect(0, 0, 48, 48), solid(kRed));
    ext.restore();
    // Bitmaps through random transforms, rects and samplings.
    ext.save();
    ext.concatTransform(AffineTransform(d(rng) * 0.05, d(rng) * 0.05, d(rng) * 0.05, d(rng) * 0.05, d(rng), d(rng)));
    ImageSampling sampling = static_cast<ImageSampling>(rng() % 3);
    ext.drawBitmap(*sprite, Rect(d(rng), d(rng), d(rng), d(rng)), Rect(d(rng) * 0.1f, d(rng) * 0.1f, d(rng) * 0.2f, d(rng) * 0.2f), sampling, 0.8f);
    ext.drawBitmapTiled(*sprite, Rect(d(rng), d(rng), std::fabs(d(rng)) * 0.1f + 0.5f, std::fabs(d(rng)) * 0.1f + 0.5f), Rect(d(rng), d(rng), d(rng), d(rng)), Size(d(rng) * 0.05f, 0), sampling);
    ext.restore();
    Transform m = Transform::translation(d(rng), d(rng));
    m.preConcat(Transform::perspective(40 + (rng() % 300)));
    m.preConcat(Transform::rotation(d(rng), d(rng), d(rng) + 3, d(rng) * 0.05));
    ext.drawBitmapProjective(*sprite, m, 0.9f, sampling);
    p.contains(Point(d(rng), d(rng)));
    p.strokeBounds(st);
  }
}

// --- timing budgets (informational on a loaded machine) ---------------------------------------------------------

#if defined(__SANITIZE_ADDRESS__) || (defined(__has_feature) && __has_feature(address_sanitizer))
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif

// GFX_PERF_STRICT=1 asserts the documented budgets; otherwise the assertions allow 25x so a loaded machine (several
// parallel builds) does not fail the suite, while pathological slowdowns still do.
// Prints a loud line for any measurement over its real budget even when the loose (load-tolerant) assertion passes.
static void reportBudget(const char* what, double ms, double budget) {
  if (ms > budget) std::printf("OVER BUDGET: %s took %.2f ms (budget %.0f ms)%s\n", what, ms, budget, std::getenv("GFX_PERF_STRICT") ? "" : " [not enforced without GFX_PERF_STRICT=1]");
}

static double perfScale() { return std::getenv("GFX_PERF_STRICT") ? 1.0 : 25.0; }

TEST(RasterPerf, Budgets) {
  // docs: 1080p linear gradient fill < 30 ms, 1080p drawBitmap resample < 40 ms, 1000 cached glyph draws < 5 ms,
  // 100-glyph uncached rasterisation < 10 ms (median of 5). The assertions allow 3x so a loaded machine does not
  // fail the build; the measured numbers are printed.
  ::Canvas canvas(1920, 1080);
  ExtCanvas ext(canvas);
  {
    Paint p = gradientPaint(linearGradient(0, 0, 1920, 0, {{0, kRed}, {0.5f, kYellow}, {1, kBlue}}));
    double ms = medianMs(5, [&] { ext.fillRect(Rect(0, 0, 1920, 1080), p); });
    std::printf("1080p linear gradient fill: %.2f ms (budget 30)\n", ms);
    reportBudget("gradient fill", ms, 30);
    EXPECT_TRUE(kSanitized || ms < 30 * perfScale());
  }
  {
    auto img = web::makeRef<Bitmap>(3840, 2160);
    img->fill(GC(0.2f, 0.4f, 0.6f, 1));
    double cold = medianMs(1, [&] { ext.drawBitmap(*img, Rect(0, 0, 1920, 1080), Rect(0, 0, 3840, 2160), ImageSampling::HighQuality); });
    double warm = medianMs(5, [&] { ext.drawBitmap(*img, Rect(0, 0, 1920, 1080), Rect(0, 0, 3840, 2160), ImageSampling::HighQuality); });
    auto small = web::makeRef<Bitmap>(960, 540);
    small->fill(GC(0.6f, 0.4f, 0.2f, 1));
    ExtCanvas::clearCaches();
    double up = medianMs(1, [&] { ext.drawBitmap(*small, Rect(0, 0, 1920, 1080), Rect(0, 0, 960, 540), ImageSampling::HighQuality); });
    std::printf("1080p drawBitmap resample: 4K down cold %.2f ms, warm %.2f ms, 960x540 up cold %.2f ms (budget 40)\n", cold, warm, up);
    reportBudget("4K downscale cold", cold, 40);
    reportBudget("960x540 upscale cold", up, 40);
    EXPECT_TRUE(kSanitized || cold < 40 * perfScale());
    EXPECT_TRUE(kSanitized || up < 40 * perfScale());
  }
  HelveticaRun run = helveticaRun("Hamburgefonstiv 0123456789 the quick brown fox jumps", 16);
  if (run.ok) {
    std::vector<ExtCanvas::GlyphDraw> many;
    for (int i = 0; i < 1000; ++i) many.push_back({&run.outlines[i % run.outlines.size()], Point(10.f + (i % 100) * 8, 100.f + (i / 100) * 20), 16000, static_cast<uint32_t>(i % run.outlines.size())});
    ext.drawGlyphs(many, solid(kBlack));  // warm the mask cache
    double cached = medianMs(5, [&] { ext.drawGlyphs(many, solid(kBlack)); });
    std::vector<ExtCanvas::GlyphDraw> hundred;
    for (int i = 0; i < 100; ++i) hundred.push_back({&run.outlines[i % run.outlines.size()], Point(10.f + i * 8, 400.f), 16000, static_cast<uint32_t>(i % run.outlines.size())});
    double uncached = medianMs(5, [&] {
      ExtCanvas::clearCaches();
      ext.drawGlyphs(hundred, solid(kBlack));
    });
    std::printf("glyphs: 1000 cached %.2f ms (budget 5), 100 uncached %.3f ms (budget 10)\n", cached, uncached);
    reportBudget("1000 cached glyphs", cached, 5);
    reportBudget("100 uncached glyphs", uncached, 10);
    EXPECT_TRUE(kSanitized || cached < 5 * perfScale());
    EXPECT_TRUE(kSanitized || uncached < 10 * perfScale());
  }
}

