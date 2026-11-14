// SVG paint servers (svg_paint_server.h). Spec references are to SVG 2 §14 "Paint Servers".
#include "svg/paint/svg_paint_server.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <unordered_set>

#include "canvas.h"
#include "dom/node_traversal.h"
#include "paint/raster.h"
#include "svg/dom_types/svg_length_context.h"
#include "svg/elements/svg_elements.h"
#include "svg/layout/svg_geometry.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {
namespace {

constexpr int kMaxHrefChain = 32;
// A tile larger than this many device pixels is rendered at a lower resolution (memory bound on hostile patterns).
constexpr double kMaxTilePixels = 2048.0 * 2048.0;

// The element and those it inherits from through href (§14.2.4 / §14.3.4), same-kind or any gradient/pattern, without
// cycles.
std::vector<const SVGElement*> hrefChain(const SVGElement& start, bool gradients) {
  std::vector<const SVGElement*> chain;
  std::unordered_set<const dom::Element*> seen;
  for (const dom::Element* cur = &start; cur && chain.size() < kMaxHrefChain && seen.insert(cur).second; cur = hrefTarget(*cur)) {
    const bool ok = gradients ? (isSVGElementNamed(*cur, "linearGradient") || isSVGElementNamed(*cur, "radialGradient"))
                              : isSVGElementNamed(*cur, "pattern");
    if (!ok) break;
    ensureResourceStyles(*const_cast<dom::Element*>(cur));
    chain.push_back(static_cast<const SVGElement*>(cur));
  }
  return chain;
}

// The first element of the chain that specifies `attribute` (only elements named `kind`, when given).
const SVGElement* specifying(const std::vector<const SVGElement*>& chain, const char* attribute, const char* kind = nullptr) {
  for (const SVGElement* e : chain) {
    if (kind && !isSVGElementNamed(*e, kind)) continue;
    if (e->hasAttribute(dom::QualifiedName::attribute(AtomicString(attribute)))) return e;
  }
  return nullptr;
}

bool objectBoundingBoxUnits(const std::vector<const SVGElement*>& chain, const char* attribute, bool dflt) {
  const SVGElement* e = specifying(chain, attribute);
  if (!e) return dflt;
  String v = e->getAttribute(AtomicString(attribute)).string().stripWhitespace();
  if (v == "userSpaceOnUse") return false;
  if (v == "objectBoundingBox") return true;
  return dflt;
}

// A coordinate attribute of a paint server (§14.2.2 x1 ...): in objectBoundingBox units a number or a fraction given
// as a percentage; in user space a length, percentages of the referencing element's viewport.
double serverLength(const SVGElement* e, const char* attribute, const char* dflt, SVGLengthMode mode, bool bboxUnits,
                    const gfx::DoubleSize& viewport) {
  SVGLengthValue v;
  bool parsed = e && parseLength(e->getAttribute(AtomicString(attribute)).view(), v);
  if (!parsed) parseLength(String(dflt).view(), v);
  if (v.unit == SVGLengthType::Percentage) {
    const double f = v.number / 100;
    if (bboxUnits) return f;
    switch (mode) {
      case SVGLengthMode::Width: return f * viewport.width;
      case SVGLengthMode::Height: return f * viewport.height;
      case SVGLengthMode::Other: return f * std::sqrt((viewport.width * viewport.width + viewport.height * viewport.height) / 2);
    }
  }
  if (bboxUnits) {
    // Blink resolves absolute units in bounding-box units as user units (10px is 10 bounding boxes).
    double out = v.number;
    if (e) SVGLengthContext(e).resolve(v, mode, out);
    return out;
  }
  double out = v.number;
  if (e && !SVGLengthContext(e).resolve(v, mode, out)) out = v.number;
  return std::isfinite(out) ? out : 0;
}

gfx::AffineTransform transformAttribute(const SVGElement* e, const char* attribute) {
  gfx::AffineTransform m;
  if (!e) return m;
  std::vector<ParsedTransform> list;
  if (!parseTransformList(e->getAttribute(AtomicString(attribute)).view(), list)) return m;
  for (const ParsedTransform& t : list) m = m * t.matrix;
  return m;
}

// §14.2.4 stops: the stop children of the first element in the chain that has any, offsets clamped to [0, 1] and made
// non-decreasing; stop-color with stop-opacity from each stop's computed style.
std::vector<gfx::ColorStop> collectStops(const std::vector<const SVGElement*>& chain) {
  std::vector<gfx::ColorStop> stops;
  for (const SVGElement* g : chain) {
    for (dom::Element* c = dom::ElementTraversal::firstChild(*g); c; c = dom::ElementTraversal::nextSibling(*c)) {
      if (!isSVGElementNamed(*c, "stop")) continue;
      double offset = 0;
      if (!parseNumberOrPercentage(c->getAttribute(AtomicString("offset")).view(), offset) || !std::isfinite(offset)) offset = 0;
      offset = std::clamp(offset, 0.0, 1.0);
      if (!stops.empty()) offset = std::max<double>(offset, stops.back().offset);
      // A stop without a computed style (its gradient was never styled) contributes nothing; black is never invented.
      const style::ComputedStyle* s = c->computedStyle().get();
      if (!s) continue;
      gfx::Color color = s->stopColor().resolve(currentColorOf(*s));
      color = color.multipliedAlpha(std::clamp(s->stopOpacity(), 0.0f, 1.0f));
      stops.push_back({static_cast<float>(offset), color});
      if (stops.size() >= gfx::GradientShader::kMaxStops) break;
    }
    if (!stops.empty()) break;
  }
  return stops;
}

enum class Spread : uint8_t { Pad, Reflect, Repeat };

Spread spreadOf(const std::vector<const SVGElement*>& chain) {
  const SVGElement* e = specifying(chain, "spreadMethod");
  if (!e) return Spread::Pad;
  String v = e->getAttribute(AtomicString("spreadMethod")).string().stripWhitespace();
  if (v == "reflect") return Spread::Reflect;
  if (v == "repeat") return Spread::Repeat;
  return Spread::Pad;
}

// §14.2.2 spreadMethod as a repeating gfx gradient: repeat tiles the [0, 1] stop range, reflect tiles [0, 2] with the
// second half mirrored.
void applySpread(gfx::Gradient& g, Spread spread) {
  if (spread == Spread::Pad) return;
  std::vector<gfx::ColorStop>& s = g.stops;
  if (s.front().offset > 0) s.insert(s.begin(), {0, s.front().color});
  if (s.back().offset < 1) s.push_back({1, s.back().color});
  if (spread == Spread::Reflect) {
    const size_t n = s.size();
    for (size_t i = n; i-- > 0;) s.push_back({2 - s[i].offset, s[i].color});
  }
  g.repeating = true;
}

}  // namespace

SVGGradientResult buildGradient(const SVGElement& element, const gfx::DoubleRect& bbox, const gfx::DoubleSize& viewport) {
  SVGGradientResult out;
  std::vector<const SVGElement*> chain = hrefChain(element, true);
  if (chain.empty()) return out;
  std::vector<gfx::ColorStop> stops = collectStops(chain);
  // §14.2.4: no stops paint nothing (as if `none`); one stop paints its color.
  if (stops.empty()) return out;
  if (stops.size() == 1) {
    out.solid = stops[0].color;
    return out;
  }
  const bool linear = isSVGElementNamed(element, "linearGradient");
  const bool bboxUnits = objectBoundingBoxUnits(chain, "gradientUnits", true);
  // §14.2.2: objectBoundingBox units on an element whose box has no width or height render nothing.
  if (bboxUnits && (bbox.width <= 0 || bbox.height <= 0)) return out;
  gfx::AffineTransform units;
  if (bboxUnits) units = gfx::AffineTransform::translation(bbox.x, bbox.y) * gfx::AffineTransform::scaling(bbox.width, bbox.height);
  SVGGradientServer server;
  server.gradientToUser = units * transformAttribute(specifying(chain, "gradientTransform"), "gradientTransform");
  if (!server.gradientToUser.isInvertible()) return out;
  gfx::Gradient& g = server.gradient;
  g.stops = std::move(stops);
  g.space = gfx::ColorSpace::Srgb;
  g.premultiplied = false;   // Blink paints SVG gradients with unpremultiplied interpolation
  auto len = [&](const char* attribute, const char* dflt, SVGLengthMode mode, const char* kind) {
    return serverLength(specifying(chain, attribute, kind), attribute, dflt, mode, bboxUnits, viewport);
  };
  if (linear) {
    const double x1 = len("x1", "0%", SVGLengthMode::Width, "linearGradient"), y1 = len("y1", "0%", SVGLengthMode::Height, "linearGradient");
    const double x2 = len("x2", "100%", SVGLengthMode::Width, "linearGradient"), y2 = len("y2", "0%", SVGLengthMode::Height, "linearGradient");
    // §14.2.2: a zero-length vector paints the last stop's color.
    if (x1 == x2 && y1 == y2) {
      out.solid = g.stops.back().color;
      return out;
    }
    g.kind = gfx::Gradient::Kind::Linear;
    g.start = gfx::Point(static_cast<float>(x1), static_cast<float>(y1));
    g.end = gfx::Point(static_cast<float>(x2), static_cast<float>(y2));
  } else {
    // §14.2.3: cx cy r default 50%, fx fy default to cx cy, fr to 0%.
    const double cx = len("cx", "50%", SVGLengthMode::Width, "radialGradient"), cy = len("cy", "50%", SVGLengthMode::Height, "radialGradient");
    const double r = len("r", "50%", SVGLengthMode::Other, "radialGradient");
    const double fx = specifying(chain, "fx", "radialGradient") ? len("fx", "50%", SVGLengthMode::Width, "radialGradient") : cx;
    const double fy = specifying(chain, "fy", "radialGradient") ? len("fy", "50%", SVGLengthMode::Height, "radialGradient") : cy;
    const double fr = len("fr", "0%", SVGLengthMode::Other, "radialGradient");
    if (!(r > 0)) {   // a zero radius paints the last stop's color; a negative one is an error (not rendered)
      if (r == 0) out.solid = g.stops.back().color;
      return out;
    }
    g.kind = gfx::Gradient::Kind::Radial;
    g.twoCircle = true;   // Skia's two-point conical gradient, which Blink uses for SVG radial gradients
    g.start = gfx::Point(static_cast<float>(cx), static_cast<float>(cy));
    g.radii = gfx::Size(static_cast<float>(r), static_cast<float>(r));
    g.focal = gfx::Point(static_cast<float>(fx), static_cast<float>(fy));
    g.focalRadius = static_cast<float>(std::max(0.0, fr));
  }
  applySpread(g, spreadOf(chain));
  out.server = std::move(server);
  return out;
}

std::optional<SVGPatternGeometry> resolvePattern(const SVGElement& pattern, const gfx::DoubleRect& bbox, const gfx::DoubleSize& viewport) {
  std::vector<const SVGElement*> chain = hrefChain(pattern, false);
  if (chain.empty()) return std::nullopt;
  const bool bboxUnits = objectBoundingBoxUnits(chain, "patternUnits", true);
  const bool contentBBox = objectBoundingBoxUnits(chain, "patternContentUnits", false);
  if ((bboxUnits || contentBBox) && (bbox.width <= 0 || bbox.height <= 0)) return std::nullopt;
  auto len = [&](const char* attribute, SVGLengthMode mode) {
    return serverLength(specifying(chain, attribute), attribute, "0", mode, bboxUnits, viewport);
  };
  double x = len("x", SVGLengthMode::Width), y = len("y", SVGLengthMode::Height);
  double w = len("width", SVGLengthMode::Width), h = len("height", SVGLengthMode::Height);
  if (bboxUnits) {
    x = bbox.x + x * bbox.width;
    y = bbox.y + y * bbox.height;
    w *= bbox.width;
    h *= bbox.height;
  }
  // §14.3.3: a zero width or height disables the pattern (and a negative one is an error).
  if (!(w > 0) || !(h > 0) || !std::isfinite(w) || !std::isfinite(h)) return std::nullopt;
  SVGPatternGeometry out;
  out.tileRect = gfx::Rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h));
  // §14.3.x: the content's user space is the tile's (origin at its top left): viewBox fits it to the tile, otherwise
  // objectBoundingBox content units scale it by the box.
  const SVGElement* boxElement = specifying(chain, "viewBox");
  std::optional<gfx::DoubleRect> viewBox = boxElement ? viewBoxOf(*boxElement) : std::nullopt;
  if (viewBox) {
    if (!(viewBox->width > 0) || !(viewBox->height > 0)) return std::nullopt;
    const SVGElement* parElement = specifying(chain, "preserveAspectRatio");
    out.contentTransform = fitTransform(*viewBox, parElement ? preserveAspectRatioOf(*parElement) : SVGPreserveAspectRatioValue{}, {0, 0, w, h});
  } else if (contentBBox) {
    out.contentTransform = gfx::AffineTransform::scaling(bbox.width, bbox.height);
  }
  out.patternToUser = transformAttribute(specifying(chain, "patternTransform"), "patternTransform");
  if (!out.patternToUser.isInvertible()) return std::nullopt;
  for (const SVGElement* e : chain) {
    if (dom::ElementTraversal::firstChild(*e)) {
      out.contentElement = e;
      break;
    }
  }
  if (!out.contentElement) out.contentElement = chain.front();   // an empty pattern paints transparent tiles
  return out;
}

// --- SVGServerTileCache ----------------------------------------------------------------------------------------------

namespace {
std::atomic<int64_t> gCachedTilePixels{0};
// Tile renders in progress on this thread (a nested pattern renders inside its parent's tile) and the pixels they used.
thread_local int tTileDepth = 0;
thread_local double tTilePixels = 0;
}  // namespace

SVGServerTileCache::~SVGServerTileCache() {
  if (bitmap_) gCachedTilePixels -= static_cast<int64_t>(width_) * height_;
}

int64_t SVGServerTileCache::cachedPixels() { return gCachedTilePixels.load(); }

RefPtr<gfx::Bitmap> SVGServerTileCache::lookup(int width, int height) {
  std::lock_guard<std::mutex> lock(mutex_);
  return bitmap_ && width_ == width && height_ == height ? bitmap_ : nullptr;
}

void SVGServerTileCache::store(int width, int height, RefPtr<gfx::Bitmap> bitmap) {
  std::lock_guard<std::mutex> lock(mutex_);
  const int64_t old = bitmap_ ? static_cast<int64_t>(width_) * height_ : 0, pixels = static_cast<int64_t>(width) * height;
  if (gCachedTilePixels.load() - old + pixels > kMaxCachedPixels) return;
  gCachedTilePixels += pixels - old;
  width_ = width;
  height_ = height;
  bitmap_ = std::move(bitmap);
}

// --- SVGPaintServerImage ---------------------------------------------------------------------------------------------

RefPtr<SVGPaintServerImage> SVGPaintServerImage::create(SVGServer server, gfx::Path path, gfx::FillRule rule,
                                                        std::optional<gfx::StrokeStyle> stroke, gfx::AffineTransform serverToCurrent) {
  return adoptRef(new SVGPaintServerImage(std::move(server), std::move(path), rule, std::move(stroke), serverToCurrent));
}

gfx::Rect SVGPaintServerImage::bounds() const {
  gfx::Rect r = stroke_ ? path_.strokeBounds(*stroke_) : path_.bounds();
  return r.inflated(1, 1);
}

std::optional<gfx::Paint> SVGPaintServerImage::devicePaint(const gfx::AffineTransform& currentToDevice) const {
  const gfx::AffineTransform userToDevice = currentToDevice * serverToCurrent_;
  if (const auto* g = std::get_if<SVGGradientServer>(&server_)) {
    auto gradient = std::make_shared<gfx::Gradient>(g->gradient);
    gradient->transform = userToDevice * g->gradientToUser;
    if (!gradient->transform.isInvertible()) return std::nullopt;
    gfx::Paint p;
    p.kind = gfx::Paint::Kind::Gradient;
    p.gradient = std::move(gradient);
    return p;
  }
  const auto& pattern = std::get<SVGPatternServer>(server_);
  if (!pattern.tile) return std::nullopt;
  // Tile space -> device: the tile is rendered at the device scale of that transform so it stays sharp at any DSF.
  const gfx::AffineTransform tileToDevice =
      userToDevice * pattern.patternToUser * gfx::AffineTransform::translation(pattern.tileRect.x, pattern.tileRect.y);
  double scale = std::max(tileToDevice.xScale(), tileToDevice.yScale());
  if (!std::isfinite(scale) || scale <= 0) return std::nullopt;
  double pw = pattern.tileRect.width * scale, ph = pattern.tileRect.height * scale;
  if (pw * ph > kMaxTilePixels) scale *= std::sqrt(kMaxTilePixels / (pw * ph));
  const int w = std::max(1, static_cast<int>(std::ceil(pattern.tileRect.width * scale)));
  const int h = std::max(1, static_cast<int>(std::ceil(pattern.tileRect.height * scale)));
  if (w > 8192 || h > 8192) return std::nullopt;
  RefPtr<gfx::Bitmap> pixels = pattern.cache ? pattern.cache->lookup(w, h) : nullptr;
  if (!pixels) {
    // A nested tile renders inside its parent's: all of them together stay within one budget.
    if (tTileDepth == 0) tTilePixels = 0;
    const double area = static_cast<double>(w) * h;
    if (tTileDepth > 0 && tTilePixels + area > kMaxNestedTilePixels) return std::nullopt;
    tTilePixels += area;
    ::Canvas surface = ::Canvas::createVirtual(w, h);
    gfx::ExtCanvas tileCanvas(surface);
    paint::RasterOptions options;
    options.deviceScaleFactor = 1;
    options.baseBackground = gfx::Color::transparent();
    // The tile's own pixel grid: tile units scaled to fill w x h exactly.
    paint::DisplayListBuilder scaled;
    scaled.save();
    scaled.transform(gfx::AffineTransform::scaling(w / pattern.tileRect.width, h / pattern.tileRect.height));
    scaled.drawChildFrame({pattern.tile, gfx::Rect(), gfx::Point()});
    scaled.restore();
    ++tTileDepth;
    paint::rasterize(*scaled.finish(), tileCanvas, options);
    --tTileDepth;
    pixels = tileCanvas.readPixels(gfx::IntRect(0, 0, w, h));
    if (!pixels) return std::nullopt;
    if (pattern.cache) pattern.cache->store(w, h, pixels);
  }
  gfx::Paint p;
  p.kind = gfx::Paint::Kind::Image;
  p.image = std::move(pixels);
  p.imageTransform = tileToDevice * gfx::AffineTransform::scaling(pattern.tileRect.width / w, pattern.tileRect.height / h);
  p.repeatX = p.repeatY = true;
  p.smooth = true;
  if (!p.imageTransform.isInvertible()) return std::nullopt;
  return p;
}

void SVGPaintServerImage::draw(gfx::ExtCanvas& canvas, const gfx::Rect&, const gfx::Rect&, bool, double) const {
  std::optional<gfx::Paint> paint = devicePaint(canvas.transform());
  if (!paint) return;
  if (stroke_) canvas.strokePath(path_, *paint, *stroke_);
  else canvas.fillPath(path_, *paint, rule_);
}

}  // namespace web::svg
