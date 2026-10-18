// gfx-raster-core tests: pixel comparisons against Chrome references (tests/probes/gfx-raster-core), the exact-area
// rasteriser, paint sources, images, glyphs, paths, transforms and robustness sweeps.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>

#include "base/file.h"
#include "canvas.h"
#include "codec/png.h"
#include "framework/test.h"
#include "framework/threshold.h"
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
  double fraction() const { return total ? static_cast<double>(within) / total : 1.0; }
};

// Compares `rect` (reference coordinates) of the reference with `actual`, whose pixel (actualOrigin) corresponds to
// rect's origin (default: same coordinates), at channel tolerance `tol`.
Compare compare(const Bitmap& actual, const Bitmap& ref, IntRect rect, int tol, std::optional<IntPoint> actualOrigin = std::nullopt) {
  Compare c;
  double sum = 0;
  for (int y = rect.y; y < rect.bottom(); ++y)
    for (int x = rect.x; x < rect.right(); ++x) {
      int ax = actualOrigin ? x - rect.x + actualOrigin->x : x, ay = actualOrigin ? y - rect.y + actualOrigin->y : y;
      if (ax < 0 || ay < 0 || ax >= actual.width() || ay >= actual.height() || x >= ref.width() || y >= ref.height()) continue;
      const uint8_t* a = actual.row(ay) + ax * 4;
      const uint8_t* r = ref.row(y) + x * 4;
      int d = 0;
      for (int ch = 0; ch < 3; ++ch) d = std::max(d, std::abs(a[ch] - r[ch]));
      ++c.total;
      if (d <= tol) ++c.within;
      c.maxDiff = std::max(c.maxDiff, d);
      sum += d;
    }
  c.meanAbs = c.total ? sum / c.total : 0;
  return c;
}

// GFX_TEST_DUMP=<dir> writes every rendered image as <dir>/<name>.png for inspection.
void dump(const std::string& name, const Bitmap& bmp) {
  const char* dir = std::getenv("GFX_TEST_DUMP");
  if (!dir) return;
  web::writeFile(std::string(dir) + "/" + name + ".png", web::codec::encodePng(bmp));
}

RefPtr<Bitmap> render(int w, int h, const std::function<void(ExtCanvas&)>& draw) {
  ::Canvas canvas(w, h);
  ExtCanvas ext(canvas);
  ext.clear(GC::white());
  draw(ext);
  return ext.readPixels(IntRect(0, 0, w, h));
}

constexpr float kPi = 3.14159265358979f;
}  // namespace

// --- gradients vs Chrome ------------------------------------------------------------------------------------

namespace {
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
const GC kRed(1, 0, 0), kBlue(0, 0, 1), kLime(0, 1, 0), kYellow(1, 1, 0);
}  // namespace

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
  auto radial = [&](int i, Point c, Size r, std::vector<ColorStop> st) {
    Gradient g;
    g.kind = Gradient::Kind::Radial;
    g.start = c;
    g.radii = r;
    g.stops = std::move(st);
    (void)i;
    return g;
  };
  cells.push_back(radial(14, Point(box(14).x + 50, box(14).y + 20), Size(50, 50), {{0, kRed}, {1, kBlue}}));
  cells.push_back(radial(15, Point(box(15).x + 50, box(15).y + 20), Size(50, 20), {{0, kRed}, {1, kBlue}}));
  cells.push_back(radial(16, Point(box(16).x + 30, box(16).y + 16), Size(30, 30), {{0, kRed}, {1, kBlue}}));
  {
    float R = std::hypot(50.f, 20.f);
    Gradient g = radial(17, Point(box(17).x + 50, box(17).y + 20), Size(R, R),
                        {{0, kRed}, {8 / R, kRed}, {8 / R, kBlue}, {16 / R, kBlue}});
    g.repeating = true;
    cells.push_back(g);
  }
  auto conic = [&](int i, Point c, float from, std::vector<ColorStop> st) {
    Gradient g;
    g.kind = Gradient::Kind::Conic;
    g.start = c;
    g.startAngle = from;
    g.stops = std::move(st);
    (void)i;
    return g;
  };
  cells.push_back(conic(18, Point(box(18).x + 50, box(18).y + 20), 0, {{0, kRed}, {1 / 3.f, kYellow}, {2 / 3.f, kLime}, {1, kRed}}));
  cells.push_back(conic(19, Point(box(19).x + 40, box(19).y + 24), 30 * kPi / 180, {{0, kRed}, {1, kBlue}}));
  {
    Gradient g = conic(20, Point(box(20).x + 50, box(20).y + 20), 0,
                       {{0, kRed}, {20 / 360.f, kRed}, {20 / 360.f, kBlue}, {40 / 360.f, kBlue}});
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
      Paint p;
      p.kind = Paint::Kind::Gradient;
      p.gradient = std::make_shared<Gradient>(cells[i]);
      c.fillRect(Rect(b.x, b.y, W, H), p);
    }
  });
  dump("gradients", *actual);
  std::printf("ref %dx%d pixel(60,30) = %d,%d,%d,%d  actual = %d,%d,%d,%d\n", ref->width(), ref->height(), ref->pixel(60, 30).r8(), ref->pixel(60, 30).g8(),
              ref->pixel(60, 30).b8(), ref->pixel(60, 30).a8(), actual->pixel(60, 30).r8(), actual->pixel(60, 30).g8(), actual->pixel(60, 30).b8(), actual->pixel(60, 30).a8());
  for (size_t i = 0; i < cells.size(); ++i) {
    Point b = box(static_cast<int>(i));
    Compare cmp = compare(*actual, *ref, IntRect(static_cast<int>(b.x), static_cast<int>(b.y), 100, 40), 3);
    std::printf("gradient cell %2zu: within3 %.4f max %d mean %.3f\n", i, cmp.fraction(), cmp.maxDiff, cmp.meanAbs);
  }
}

// --- images vs Chrome ----------------------------------------------------------------------------------------

namespace {
// Mirrors makeSource() in tests/probes/gfx-raster-core/images.html.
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
};
const ImageCell kImageCells[] = {
    {0, 64, 10, 10, 20, 20, ""},
    {1, 64, 40, 10, 32, 32, ""},
    {2, 64, 80, 10, 48, 48, ""},
    {3, 64, 140, 10, 100, 100, ""},
    {4, 64, 250, 10, 130, 110, ""},
    {5, 64, 390, 10, 100, 100, "pixelated"},
    {6, 256, 500, 10, 40, 40, ""},
    {7, 256, 550, 10, 100, 100, ""},
    {8, 255, 660, 10, 100, 100, ""},
    {9, 64, 28, 168, 64, 64, "rotate"},
    {10, 64, 140, 130, 100, 100, "perspective"},
    {11, 64, 250, 130, 64, 64, ""},
    {12, 64, 330, 130, 21, 37, ""},
    {13, 16, 390, 130, 48, 48, "pixelated"},
    {14, 64, 460, 130, 100, 100, "crisp-edges"},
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
    Compare cmp = compare(*actual, *ref, IntRect(cell.x - 20, cell.y - 20, cell.w + 40, cell.h + 40).intersection(IntRect(0, 0, 780, 260)), 3);
    std::printf("image cell %2d (%s %dx%d -> %dx%d): within3 %.4f max %d mean %.3f\n", cell.id, cell.style, cell.n, cell.n, cell.w, cell.h,
                cmp.fraction(), cmp.maxDiff, cmp.meanAbs);
  }
}
