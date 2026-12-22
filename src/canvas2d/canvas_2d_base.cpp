// BaseRenderingContext2D (HTML §4.12.5.1).
#include "canvas2d/canvas_2d_base.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "canvas.h"
#include "canvas2d/canvas_filter.h"
#include "canvas2d/canvas_image_placement.h"
#include "canvas2d/canvas_image_source.h"
#include "dom/document.h"

namespace web::canvas2d {
namespace {

constexpr int64_t kMaxBackingPixels = int64_t{1} << 26;   // 256 MiB of RGBA8; larger canvases have no backing store
constexpr int64_t kMaxEffectPixels = int64_t{1} << 24;    // the offscreen bitmaps of shadows, filters and composite operators
constexpr size_t kMaxSaveDepth = size_t{1} << 17;         // save() beyond this is remembered but not stored
constexpr size_t kMaxLineDashSegments = size_t{1} << 15;  // a longer dash array is ignored (no real page needs one)
constexpr float kMaxEffectReach = 1 << 14;                // blur radii and offsets of shadows and filters are bounded
constexpr size_t kMaxSavedBytes = size_t{256} << 20;       // saved states and their clip masks; save() beyond it is not stored

template <typename... Ds>
bool allFinite(Ds... values) {
  return (std::isfinite(values) && ...);
}

gfx::FillRule ruleOf(CanvasFillRule rule) { return rule == CanvasFillRule::Evenodd ? gfx::FillRule::EvenOdd : gfx::FillRule::NonZero; }

gfx::ImageSampling samplingOf(const CanvasState::Entry& s) {
  if (!s.imageSmoothingEnabled) return gfx::ImageSampling::Nearest;
  return s.imageSmoothingQuality == ImageSmoothingQuality::Low ? gfx::ImageSampling::Bilinear : gfx::ImageSampling::HighQuality;
}

struct CompositeName {
  const char* name;
  gfx::BlendMode mode;
};
// HTML §4.12.5.1.5 globalCompositeOperation values (CSS Compositing 1 §9 and §10 operators).
constexpr CompositeName kCompositeNames[] = {
    {"source-over", gfx::BlendMode::SourceOver},       {"source-in", gfx::BlendMode::SourceIn},
    {"source-out", gfx::BlendMode::SourceOut},         {"source-atop", gfx::BlendMode::SourceAtop},
    {"destination-over", gfx::BlendMode::DestinationOver}, {"destination-in", gfx::BlendMode::DestinationIn},
    {"destination-out", gfx::BlendMode::DestinationOut},   {"destination-atop", gfx::BlendMode::DestinationAtop},
    {"lighter", gfx::BlendMode::Lighter},              {"copy", gfx::BlendMode::Copy},
    {"xor", gfx::BlendMode::Xor},                      {"multiply", gfx::BlendMode::Multiply},
    {"screen", gfx::BlendMode::Screen},                {"overlay", gfx::BlendMode::Overlay},
    {"darken", gfx::BlendMode::Darken},                {"lighten", gfx::BlendMode::Lighten},
    {"color-dodge", gfx::BlendMode::ColorDodge},       {"color-burn", gfx::BlendMode::ColorBurn},
    {"hard-light", gfx::BlendMode::HardLight},         {"soft-light", gfx::BlendMode::SoftLight},
    {"difference", gfx::BlendMode::Difference},        {"exclusion", gfx::BlendMode::Exclusion},
    {"hue", gfx::BlendMode::Hue},                      {"saturation", gfx::BlendMode::Saturation},
    {"color", gfx::BlendMode::Color},                  {"luminosity", gfx::BlendMode::Luminosity},
    {"clear", gfx::BlendMode::DestinationOut},  // Chrome only (CanvasState::Entry::clear)
};

// Operators whose result depends on the destination where the source is transparent: applied to the whole clip region
// instead of the bounds of the shape (HTML §4.12.5.1.6: "the compositing operation affects the entire canvas").
bool affectsWholeCanvas(gfx::BlendMode m) {
  return m == gfx::BlendMode::SourceIn || m == gfx::BlendMode::SourceOut || m == gfx::BlendMode::DestinationIn ||
         m == gfx::BlendMode::DestinationAtop || m == gfx::BlendMode::Copy;
}

// How far a filter chain spreads pixels beyond their source (blur 3 sigma, drop-shadow offset + 3 sigma).
float filterMargin(const gfx::FilterChain& chain) {
  float total = 0;
  for (const gfx::FilterOp& op : chain) {
    if (op.kind == gfx::FilterOp::Kind::Blur) total += 3 * std::max(0.0f, op.amount) + 2;
    else if (op.kind == gfx::FilterOp::Kind::DropShadow)
      total += std::max(std::fabs(op.offset.x), std::fabs(op.offset.y)) + 3 * std::max(0.0f, op.amount) + 2;
  }
  return std::min(total, kMaxEffectReach);
}

// `src` copied into a fresh transparent bitmap of the size of `frame`, placed so that src's (0,0) is at `at` in the
// coordinates `frame` is given in.
RefPtr<gfx::Bitmap> placedIn(const gfx::Bitmap& src, gfx::IntPoint at, const gfx::IntRect& frame) {
  RefPtr<gfx::Bitmap> out = makeRef<gfx::Bitmap>(frame.width, frame.height);
  const gfx::IntRect copy = gfx::IntRect(at.x, at.y, src.width(), src.height()).intersection(frame);
  for (int y = copy.y; y < copy.y + copy.height; ++y)
    std::memcpy(out->row(y - frame.y) + static_cast<size_t>(copy.x - frame.x) * 4, src.row(y - at.y) + static_cast<size_t>(copy.x - at.x) * 4,
                static_cast<size_t>(copy.width) * 4);
  return out;
}

// isPointInStroke with a dash pattern (HTML §4.12.5.1.2: the stroke is the dashes): gfx::Path::containsStroke ignores
// dashes, so the dashed stroke is tested here along the flattened path. The pattern restarts at every subpath; the caps of a
// dash extend it by half the width.
bool dashedStrokeContains(const gfx::Path& path, gfx::Point p, const gfx::StrokeStyle& style) {
  double period = 0;
  for (float d : style.dash) period += d;
  if (!(period > 0)) return path.containsStroke(p, style);
  const float hw = style.width / 2;
  const float reach = style.cap == gfx::LineCap::Butt ? 0.0f : hw;
  auto dashOn = [&](double s) {
    double phase = std::fmod(s + style.dashOffset, period);
    if (phase < 0) phase += period;
    for (double shift : {0.0, -period, period}) {  // a cap can reach across the period boundary
      const double q = phase + shift;
      double at = 0;
      for (size_t i = 0; i < style.dash.size(); ++i) {
        const double end = at + style.dash[i];
        if (i % 2 == 0 && q >= at - reach && q <= end + reach) return true;
        at = end;
      }
    }
    return false;
  };
  for (const std::vector<gfx::Point>& line : path.flatten(0.25f)) {
    double offset = 0;
    for (size_t i = 0; i + 1 < line.size(); ++i) {
      const gfx::Point a = line[i], b = line[i + 1];
      const double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
      if (!(len > 0)) continue;
      const double t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / (len * len), 0.0, 1.0);
      const double qx = a.x + t * dx, qy = a.y + t * dy;
      if (std::hypot(p.x - qx, p.y - qy) <= hw) {
        const double s = offset + t * len;
        if (dashOn(s)) return true;
      }
      offset += len;
    }
  }
  return false;
}

// Every point of the path is the same one: Chrome strokes nothing for such a path (a zero-length subpath beside other
// segments does get its round or square cap, so subpaths are not pruned one by one; behaviour.chrome.json "prune").
bool isSinglePoint(const gfx::Path& p) {
  std::optional<gfx::Point> first;
  for (const gfx::Path::Element& e : p.elements()) {
    const int n = e.verb == gfx::Path::Verb::Close ? 0 : e.verb == gfx::Path::Verb::Cubic ? 3 : e.verb == gfx::Path::Verb::Quad ? 2 : 1;
    for (int i = 0; i < n; ++i) {
      if (!first) first = e.points[i];
      else if (!(*first == e.points[i])) return false;
    }
  }
  return true;
}

// HTML §4.12.5.1.8 isPointInPath: points on the path count as inside. Chrome applies it to outlines that enclose an
// area (not to a lone line).
bool onAreaOutline(const gfx::Path& path, gfx::Point p) {
  constexpr double kEpsilon = 1e-3;
  for (const std::vector<gfx::Point>& line : path.flatten(0.1f)) {
    double ux = 0, uy = 0, length = 0;  // the first edge's direction, to see whether the subpath leaves its line
    bool area = false;
    for (const gfx::Point& q : line) {
      const double dx = q.x - line.front().x, dy = q.y - line.front().y;
      if (length == 0) {
        ux = dx;
        uy = dy;
        length = std::hypot(dx, dy);
      } else if (std::fabs(ux * dy - uy * dx) / length > kEpsilon) {
        area = true;
        break;
      }
    }
    if (!area) continue;
    for (size_t i = 0, n = line.size(); i < n; ++i) {  // the last step closes the subpath
      const gfx::Point a = line[i], b = line[(i + 1) % n];
      const double dx = b.x - a.x, dy = b.y - a.y, squared = dx * dx + dy * dy;
      const double t = squared > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / squared, 0.0, 1.0) : 0.0;
      if (std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy)) <= kEpsilon) return true;
    }
  }
  return false;
}

int64_t areaOf(const gfx::IntRect& r) { return r.isEmpty() ? 0 : static_cast<int64_t>(r.width) * r.height; }

}  // namespace

BaseRenderingContext2D::BaseRenderingContext2D(int width, int height, const CanvasRenderingContext2DSettings& settings) : settings_(settings) {
  resizeBacking(width, height);
}

BaseRenderingContext2D::~BaseRenderingContext2D() = default;

void BaseRenderingContext2D::resizeBacking(int width, int height) {
  width_ = std::max(width, 0);
  height_ = std::max(height, 0);
  state_.reset();
  path_ = gfx::Path();
  frozen_ = false;
  layerDepth_ = 0;
  droppedSaves_ = 0;
  levels_.assign(1, LevelBytes{});
  savedBytes_ = 0;
  originClean_ = true;
  cache_ = nullptr;
  cacheValid_ = false;
  ext_.reset();
  backing_.reset();
  if (width_ == 0 || height_ == 0 || int64_t{width_} * height_ > kMaxBackingPixels) return;
  backing_ = std::make_unique<::Canvas>(::Canvas::createVirtual(width_, height_));
  ext_ = std::make_unique<gfx::ExtCanvas>(*backing_);
  backing_->clear(::Color{0, 0, 0, static_cast<uint8_t>(hasAlpha() ? 0 : 255)});
}

void BaseRenderingContext2D::clearPixels() {
  if (!ready()) return;
  backing_->clear(::Color{0, 0, 0, static_cast<uint8_t>(hasAlpha() ? 0 : 255)});
  markDirty();
}

void BaseRenderingContext2D::markDirty() {
  cacheValid_ = false;
  contentDidChange();
}

RefPtr<const gfx::Bitmap> BaseRenderingContext2D::currentBitmap() const {
  if (!ready()) return nullptr;
  if (!cacheValid_) {
    cache_ = ext_->readPixels(gfx::IntRect(0, 0, width_, height_));
    cacheValid_ = true;
  }
  return cache_;
}

// The canvas element's colour is only looked up when the text can refer to it. A plain `currentcolor` keeps the
// declared colour's own serialization (oklch() stays oklch(), as in Chrome).
std::optional<ParsedCanvasColor> BaseRenderingContext2D::parseColor(const String& text) const {
  const String lower = text.toLowerASCII();
  if (!lower.contains(u"current")) return parseCanvasColor(text, gfx::Color::black());
  std::optional<ParsedCanvasColor> own = currentColor();
  if (own && lower.stripWhitespace() == "currentcolor") return own;
  return parseCanvasColor(text, own ? own->color : gfx::Color::black());
}

// --- state ---------------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::save() {
  // A runaway loop of save() calls (with clip(), or a long dash list) must not exhaust memory.
  if (droppedSaves_ > 0 || state_.depth() >= kMaxSaveDepth || savedBytes_ >= kMaxSavedBytes) {
    ++droppedSaves_;
    return;
  }
  const size_t bytes = sizeof(CanvasState::Entry) + state_.current().lineDash.size() * sizeof(double);
  levels_.push_back({bytes, 0});
  savedBytes_ += bytes;
  state_.save();
  if (ready()) ext_->save();
}

void BaseRenderingContext2D::restore() {
  if (droppedSaves_ > 0) {
    --droppedSaves_;
    return;
  }
  if (!state_.restore()) return;
  savedBytes_ -= levels_.back().state + levels_.back().mask;
  levels_.pop_back();
  if (!ready()) return;
  const gfx::AffineTransform before = ext_->transform();
  ext_->restore();
  ctmChanged(before, true);
}

void BaseRenderingContext2D::reset() {
  resizeBacking(width_, height_);
  markDirty();
}

void BaseRenderingContext2D::beginLayer(const CanvasLayerOptions& options) {
  if (!ready()) return;
  save();
  ++layerDepth_;
  gfx::LayerOptions layer;
  layer.bounds = gfx::IntRect(0, 0, width_, height_);
  layer.isolate = true;
  if (std::optional<ParsedCanvasFilter> f = parseFilter(options.filter)) layer.filters = f->chain;
  ext_->beginLayer(layer);
}

void BaseRenderingContext2D::endLayer(ExceptionState& es) {
  if (layerDepth_ == 0) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "endLayer() called without a matching beginLayer().");
  --layerDepth_;
  if (ready()) ext_->endLayer();
  restore();
  markDirty();
}

// --- transforms (§4.12.5.1.3): a non-finite argument makes the call a no-op ------------------------------------------

// Blink keeps the path in the user space of the last invertible matrix: while the matrix is singular the path is left
// alone, and coming back through setTransform, resetTransform or restore reads it as canvas coordinates.
void BaseRenderingContext2D::ctmChanged(const gfx::AffineTransform& old, bool absolute) {
  const gfx::AffineTransform now = ext_->transform();
  const bool wasInvertible = old.isInvertible();
  frozen_ = !now.isInvertible();
  if (path_.isEmpty() || now == old) return;
  if (std::optional<gfx::AffineTransform> inverse = now.inverse()) path_ = path_.transformed(wasInvertible ? *inverse * old : *inverse);
  else if (absolute && wasInvertible) path_ = path_.transformed(old);
}

// The relative transforms do nothing while the matrix is singular (Chrome): only replacing it can recover.
void BaseRenderingContext2D::scale(double x, double y) {
  if (!ready() || frozen_ || !allFinite(x, y)) return;
  const gfx::AffineTransform old = ext_->transform();
  ext_->concatTransform(gfx::AffineTransform::scaling(x, y));
  state_.current().raster.concat(x, 0, 0, y);
  ctmChanged(old, false);
}

void BaseRenderingContext2D::rotate(double angle) {
  if (!ready() || frozen_ || !allFinite(angle)) return;
  const gfx::AffineTransform old = ext_->transform();
  ext_->concatTransform(gfx::AffineTransform::rotation(angle));
  state_.current().raster.rotate(angle);
  ctmChanged(old, false);
}

void BaseRenderingContext2D::translate(double x, double y) {
  if (!ready() || frozen_ || !allFinite(x, y)) return;
  const gfx::AffineTransform old = ext_->transform();
  ext_->concatTransform(gfx::AffineTransform::translation(x, y));
  ctmChanged(old, false);
}

void BaseRenderingContext2D::transform(double a, double b, double c, double d, double e, double f) {
  if (!ready() || frozen_ || !allFinite(a, b, c, d, e, f)) return;
  const gfx::AffineTransform old = ext_->transform();
  ext_->concatTransform(gfx::AffineTransform(a, b, c, d, e, f));
  state_.current().raster.concat(a, b, c, d);
  ctmChanged(old, false);
}

void BaseRenderingContext2D::setTransform(double a, double b, double c, double d, double e, double f) {
  if (!ready() || !allFinite(a, b, c, d, e, f)) return;
  const gfx::AffineTransform old = ext_->transform();
  ext_->setTransform(gfx::AffineTransform(a, b, c, d, e, f));
  state_.current().raster = {static_cast<float>(a), static_cast<float>(b), static_cast<float>(c), static_cast<float>(d)};
  ctmChanged(old, true);
}

void BaseRenderingContext2D::setTransform(const dom::DOMMatrix2DInit& init, ExceptionState& es) {
  if (matrix2DInitConflicts(init)) return es.throwTypeError("The 2D matrix members and their aliases disagree.");
  std::optional<gfx::AffineTransform> t = toAffineTransform(init);
  if (!t || !ready()) return;  // a non-finite member: the call does nothing (§4.12.5.1.3)
  const gfx::AffineTransform old = ext_->transform();
  ext_->setTransform(*t);
  // Chrome's DOMMatrix has exact zeros at quarter turns; ours keeps cos(pi/2) = 6e-17 (new DOMMatrix().rotate(90)).
  // One difference follows: setTransform(getTransform()) after rotate(Math.PI / 2) stays unantialiased here.
  auto exactZero = [](double v) { return std::fabs(v) <= 1e-15 ? 0.0f : static_cast<float>(v); };
  state_.current().raster = {exactZero(t->a), exactZero(t->b), exactZero(t->c), exactZero(t->d)};
  ctmChanged(old, true);
}

void BaseRenderingContext2D::resetTransform() {
  if (!ready()) return;
  const gfx::AffineTransform old = ext_->transform();
  ext_->setTransform(gfx::AffineTransform());
  state_.current().raster = {};
  ctmChanged(old, true);
}

RefPtr<dom::DOMMatrix> BaseRenderingContext2D::getTransform() const {
  gfx::AffineTransform t = ready() ? ext_->transform() : gfx::AffineTransform();
  dom::MatrixData data;
  data.m[0] = t.a;
  data.m[1] = t.b;
  data.m[4] = t.c;
  data.m[5] = t.d;
  data.m[12] = t.e;
  data.m[13] = t.f;
  return dom::DOMMatrix::fromData(data);
}

// --- compositing, styles, shadows, filter ---------------------------------------------------------------------------

void BaseRenderingContext2D::setGlobalAlpha(double alpha) {
  if (!allFinite(alpha) || alpha < 0 || alpha > 1) return;
  state_.current().globalAlpha = alpha;
  if (ready()) ext_->setGlobalAlpha(static_cast<float>(alpha));
}

void BaseRenderingContext2D::setGlobalCompositeOperation(const String& op) {
  for (const CompositeName& n : kCompositeNames) {
    if (op == n.name) {
      state_.current().compositeOperation = op;
      state_.current().blend = n.mode;
      state_.current().clear = op == "clear";
      return;
    }
  }
}

void BaseRenderingContext2D::setStyle(FillStrokeStyle& style, gfx::Color& color, FillStrokeStyle value) {
  if (const String* text = std::get_if<String>(&value)) {
    std::optional<ParsedCanvasColor> parsed = parseColor(*text);
    if (!parsed) return;  // an unparsable colour leaves the style unchanged (§4.12.5.1.5)
    color = parsed->color;
    style = parsed->serialized;
  } else if (const auto* g = std::get_if<RefPtr<CanvasGradient>>(&value)) {
    if (*g) style = value;
  } else if (const auto* p = std::get_if<RefPtr<CanvasPattern>>(&value)) {
    if (*p) style = value;
  }
}

void BaseRenderingContext2D::setFillStyle(FillStrokeStyle style) {
  setStyle(state_.current().fillStyle, state_.current().fillColor, std::move(style));
}

void BaseRenderingContext2D::setStrokeStyle(FillStrokeStyle style) {
  setStyle(state_.current().strokeStyle, state_.current().strokeColor, std::move(style));
}

RefPtr<CanvasGradient> BaseRenderingContext2D::createLinearGradient(double x0, double y0, double x1, double y1) {
  return CanvasGradient::createLinear(x0, y0, x1, y1);
}

RefPtr<CanvasGradient> BaseRenderingContext2D::createRadialGradient(double x0, double y0, double r0, double x1, double y1, double r1,
                                                                    ExceptionState& es) {
  if (r0 < 0 || r1 < 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The radius provided is negative.");
    return nullptr;
  }
  return CanvasGradient::createRadial(x0, y0, r0, x1, y1, r1);
}

RefPtr<CanvasGradient> BaseRenderingContext2D::createConicGradient(double startAngle, double x, double y) {
  return CanvasGradient::createConic(startAngle, x, y);
}

RefPtr<CanvasPattern> BaseRenderingContext2D::createPattern(const ResolvedImageSource& source, const String& repetition, ExceptionState& es) {
  if (source.broken) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The image argument is a closed or broken image.");
    return nullptr;
  }
  RefPtr<const gfx::Bitmap> pixels = sizedSource(source).rasterize();
  return CanvasPattern::create(pixels.get(), repetition, source.originClean, es);
}

void BaseRenderingContext2D::setShadowOffsetX(double v) { if (allFinite(v)) state_.current().shadowOffsetX = v; }
void BaseRenderingContext2D::setShadowOffsetY(double v) { if (allFinite(v)) state_.current().shadowOffsetY = v; }
void BaseRenderingContext2D::setShadowBlur(double v) { if (allFinite(v) && v >= 0) state_.current().shadowBlur = v; }

void BaseRenderingContext2D::setShadowColor(const String& color) {
  if (std::optional<ParsedCanvasColor> c = parseColor(color)) {
    state_.current().shadowColor = c->color;
    state_.current().shadowColorText = c->serialized;
  }
}

std::optional<ParsedCanvasFilter> BaseRenderingContext2D::parseFilter(const String& text) const {
  const std::unique_ptr<css::CalcResolver> lengths = canvasLengthResolver(*this, effectiveCanvasFont(state_.current()), 1);
  return parseCanvasFilter(text, *lengths, gfx::Color::black());  // Chrome: currentcolor in a canvas filter is black
}

void BaseRenderingContext2D::setFilter(const String& text) {
  std::optional<ParsedCanvasFilter> parsed = parseFilter(text);
  if (!parsed) return;
  state_.current().filter = parsed->serialized;
  state_.current().filterChain = std::move(parsed->chain);
}

gfx::Paint BaseRenderingContext2D::paintFor(gfx::ExtCanvas& canvas, const FillStrokeStyle& style, gfx::Color color) {
  gfx::Paint paint;
  if (clearing_) return gfx::Paint::solid(gfx::Color::black());
  if (const auto* g = std::get_if<RefPtr<CanvasGradient>>(&style)) {
    gfx::Gradient gradient = (*g)->toGradient();
    gradient.transform = canvas.transform();  // gradient coordinates are in the user space at paint time
    paint.kind = gfx::Paint::Kind::Gradient;
    paint.gradient = std::make_shared<const gfx::Gradient>(std::move(gradient));
  } else if (const auto* p = std::get_if<RefPtr<CanvasPattern>>(&style)) {
    paint.kind = gfx::Paint::Kind::Image;
    paint.image = (*p)->image();
    paint.imageTransform = canvas.transform() * (*p)->transform();
    paint.repeatX = (*p)->repeatX();
    paint.repeatY = (*p)->repeatY();
    paint.smooth = state_.current().imageSmoothingEnabled;
    if (!(*p)->originClean() && originClean_) {  // §4.12.5.1.11: painting with a cross-origin pattern taints the canvas
      originClean_ = false;
      originTainted();
    }
  } else {
    paint = gfx::Paint::solid(color);
  }
  return paint;
}

gfx::StrokeStyle BaseRenderingContext2D::strokeStyleFromState() const {
  const CanvasState::Entry& s = state_.current();
  gfx::StrokeStyle out;
  out.width = static_cast<float>(s.lineWidth);
  out.cap = s.lineCap == CanvasLineCap::Round ? gfx::LineCap::Round : s.lineCap == CanvasLineCap::Square ? gfx::LineCap::Square : gfx::LineCap::Butt;
  out.join = s.lineJoin == CanvasLineJoin::Round ? gfx::LineJoin::Round : s.lineJoin == CanvasLineJoin::Bevel ? gfx::LineJoin::Bevel : gfx::LineJoin::Miter;
  out.miterLimit = static_cast<float>(s.miterLimit);
  double sum = 0;
  for (double d : s.lineDash) sum += d;
  if (sum > 0)  // an all-zero dash list draws solid (§4.12.5.1.2)
    for (double d : s.lineDash) out.dash.push_back(static_cast<float>(d));
  out.dashOffset = static_cast<float>(s.lineDashOffset);
  return out;
}

// --- the drawing pipeline (§4.12.5.1.6 "shadows and filters") ------------------------------------------------------------

void BaseRenderingContext2D::compositeBitmap(const gfx::Bitmap& bitmap, gfx::IntPoint at) {
  ext_->save();
  ext_->setTransform(gfx::AffineTransform());
  if (clearing_) ext_->setGlobalAlpha(1);
  ext_->drawBitmap(bitmap, gfx::Rect(static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height())),
                   gfx::Rect(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height())), gfx::ImageSampling::Nearest, 1,
                   state_.current().blend);
  ext_->restore();
  if (!hasAlpha() && state_.current().blend != gfx::BlendMode::SourceOver) keepOpaque(gfx::IntRect(at.x, at.y, bitmap.width(), bitmap.height()));
}

void BaseRenderingContext2D::keepOpaque(const gfx::IntRect& rect) {
  const gfx::IntRect r = rect.intersection(gfx::IntRect(0, 0, width_, height_));
  if (r.isEmpty()) return;
  RefPtr<gfx::Bitmap> pixels = ext_->readPixels(r);
  bool changed = false;
  uint8_t* p = pixels->data();
  for (size_t i = 0, n = static_cast<size_t>(pixels->width()) * pixels->height(); i < n; ++i, p += 4) {
    if (p[3] == 255) continue;
    for (int k = 0; k < 3; ++k) p[k] = static_cast<uint8_t>((p[k] * p[3] + 127) / 255);
    p[3] = 255;
    changed = true;
  }
  // cpp_canvas's putImageData replaces pixels whatever the clip and transform are.
  if (changed) backing_->putImageData(pixels->bytes(), r.width, r.height, r.x, r.y);
}

// Porter-Duff operators that also change the destination where the source is transparent (source-in, copy, ...): every
// pixel of `src` is composited, because ExtCanvas::drawBitmap skips transparent source pixels.
void BaseRenderingContext2D::compositeWhole(const gfx::Bitmap& src, gfx::IntPoint at) {
  const gfx::IntRect r = gfx::IntRect(at.x, at.y, src.width(), src.height()).intersection(ext_->clipBounds()).intersection(gfx::IntRect(0, 0, width_, height_));
  if (r.isEmpty()) return;
  RefPtr<gfx::Bitmap> dst = ext_->readPixels(r);
  if (!dst || dst->isEmpty()) return;
  const float alpha = static_cast<float>(state_.current().globalAlpha);
  const gfx::BlendMode mode = state_.current().blend;
  for (int y = 0; y < r.height; ++y)
    for (int x = 0; x < r.width; ++x) {
      gfx::Color s = src.pixel(r.x - at.x + x, r.y - at.y + y);
      s.a *= alpha;
      dst->setPixel(x, y, gfx::ExtCanvas::blendPixel(s, dst->pixel(x, y), mode));
    }
  ext_->save();
  ext_->setTransform(gfx::AffineTransform());
  ext_->setGlobalAlpha(1);
  ext_->writePixels(*dst, gfx::IntPoint(r.x, r.y));  // honours the clip coverage
  ext_->restore();
  if (!hasAlpha()) keepOpaque(r);
}

void BaseRenderingContext2D::paintShape(const gfx::Rect& userBounds, const DrawFn& draw) {
  const CanvasState::Entry& s = state_.current();
  // Chrome's "clear" removes the destination where the shape covers it: no paint alpha, global alpha, shadow or filter.
  const bool shadow = !s.clear && s.shadowColor.a > 0 && (s.shadowBlur != 0 || s.shadowOffsetX != 0 || s.shadowOffsetY != 0);
  const bool compositing = s.blend != gfx::BlendMode::SourceOver;
  const bool filtered = !s.clear && !s.filterChain.empty();
  struct Clearing {
    bool& flag;
    Clearing(bool& f, bool on) : flag(f) { flag = on; }
    ~Clearing() { flag = false; }
  } clearing(clearing_, s.clear);
  markDirty();
  if (!shadow && !compositing && !filtered) {
    draw(*ext_);
    return;
  }

  const gfx::IntRect canvasRect(0, 0, width_, height_);
  const gfx::IntRect clipRect = ext_->clipBounds().intersection(canvasRect);
  if (clipRect.isEmpty()) return;
  const bool whole = affectsWholeCanvas(s.blend);
  const gfx::AffineTransform T = ext_->transform();
  const float sigma = shadow ? static_cast<float>(std::min(s.shadowBlur / 2, static_cast<double>(kMaxEffectReach / 4))) : 0.0f;
  const int pad = shadow ? static_cast<int>(std::ceil(3 * sigma)) + 2 : 0;
  const float offsetX = shadow ? static_cast<float>(std::clamp(s.shadowOffsetX, -static_cast<double>(kMaxEffectReach), static_cast<double>(kMaxEffectReach))) : 0.0f;
  const float offsetY = shadow ? static_cast<float>(std::clamp(s.shadowOffsetY, -static_cast<double>(kMaxEffectReach), static_cast<double>(kMaxEffectReach))) : 0.0f;
  const int margin = static_cast<int>(std::ceil(filterMargin(s.filterChain))) + 2;
  if (!T.isInvertible() || !allFinite(userBounds.x, userBounds.y, userBounds.width, userBounds.height)) return;
  const gfx::Rect deviceBounds = T.mapRect(userBounds);
  if (!allFinite(deviceBounds.x, deviceBounds.y, deviceBounds.width, deviceBounds.height)) return;
  // Bitmaps never reach farther than the clip can show, plus what filters and the shadow move into it.
  const int reach = margin + pad + static_cast<int>(std::ceil(std::max(std::fabs(offsetX), std::fabs(offsetY)))) + 2;
  const gfx::IntRect limit = canvasRect.inflated(reach, reach);
  const gfx::Rect clamped = deviceBounds.intersection(gfx::Rect(static_cast<float>(limit.x), static_cast<float>(limit.y), static_cast<float>(limit.width), static_cast<float>(limit.height)));
  if (clamped.isEmpty() && !whole) return;
  gfx::IntRect region = gfx::enclosingIntRect(clamped).inflated(margin, margin).intersection(limit);
  if (whole && region.isEmpty()) region = clipRect;  // the operator still acts on the whole clip region
  if (region.isEmpty() || areaOf(region) > kMaxEffectPixels) {
    if (!clearing_) draw(*ext_);  // too large for the offscreen steps: drawn plainly
    return;
  }

  // Renders `draw` into a transparent bitmap of `frame` (device coordinates), the shape shifted by (shiftX, shiftY).
  auto render = [&](const gfx::IntRect& frame, float shiftX, float shiftY) -> RefPtr<gfx::Bitmap> {
    ::Canvas surface = ::Canvas::createVirtual(frame.width, frame.height);
    surface.clear(::Color{0, 0, 0, 0});
    gfx::ExtCanvas target(surface);
    target.setTransform(gfx::AffineTransform::translation(shiftX - frame.x, shiftY - frame.y) * T);
    draw(target);
    return target.readPixels(gfx::IntRect(0, 0, frame.width, frame.height));
  };

  // Steps: A = the shape, filtered; B = its shadow; B and then A are composited with the operator.
  std::vector<std::pair<RefPtr<gfx::Bitmap>, gfx::IntPoint>> layers;  // (bitmap, device position), in compositing order
  if (shadow) {
    const gfx::IntRect shadowRegion = gfx::IntRect(region.x + static_cast<int>(std::floor(offsetX)), region.y + static_cast<int>(std::floor(offsetY)),
                                                   region.width + 1, region.height + 1).inflated(pad, pad);
    if (areaOf(shadowRegion) <= kMaxEffectPixels) {
      RefPtr<gfx::Bitmap> silhouette = render(shadowRegion, offsetX, offsetY);
      if (filtered) gfx::ExtCanvas::applyFilters(*silhouette, s.filterChain);
      // The shadow is the silhouette's alpha in the shadow colour (the colour's own alpha multiplies it).
      uint8_t* p = silhouette->data();
      const uint8_t r = s.shadowColor.r8(), g = s.shadowColor.g8(), b = s.shadowColor.b8();
      const float a = s.shadowColor.a;
      for (size_t i = 0, n = static_cast<size_t>(silhouette->width()) * silhouette->height(); i < n; ++i, p += 4) {
        p[0] = r;
        p[1] = g;
        p[2] = b;
        p[3] = static_cast<uint8_t>(std::lround(p[3] * a));
      }
      if (sigma > 0) gfx::ExtCanvas::blur(*silhouette, sigma);
      layers.push_back({silhouette, gfx::IntPoint(shadowRegion.x, shadowRegion.y)});
    }
  }
  const bool shapeThroughBitmap = compositing || filtered;
  if (shapeThroughBitmap) {
    RefPtr<gfx::Bitmap> image = render(region, 0, 0);
    if (filtered) gfx::ExtCanvas::applyFilters(*image, s.filterChain);
    layers.push_back({image, gfx::IntPoint(region.x, region.y)});
  }
  for (auto& [bitmap, at] : layers) {
    if (whole) {  // the operator also acts where the shape is transparent: across the whole clip region
      RefPtr<gfx::Bitmap> full = placedIn(*bitmap, at, clipRect);
      compositeWhole(*full, gfx::IntPoint(clipRect.x, clipRect.y));
    } else {
      compositeBitmap(*bitmap, at);
    }
  }
  if (!shapeThroughBitmap) draw(*ext_);  // source-over with only a shadow: the shape itself is drawn directly
}

// --- rects and paths -------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::clearRect(double x, double y, double w, double h) {
  if (!ready() || !allFinite(x, y, w, h) || w == 0 || h == 0) return;
  if (hasAlpha()) {
    backing_->clearRect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h));
  } else {  // alpha: false canvases clear to opaque black
    ext_->save();
    ext_->setGlobalAlpha(1);
    ext_->fillRect(gfx::Rect(static_cast<float>(std::min(x, x + w)), static_cast<float>(std::min(y, y + h)), static_cast<float>(std::abs(w)), static_cast<float>(std::abs(h))), gfx::Color::black());
    ext_->restore();
  }
  markDirty();
}

void BaseRenderingContext2D::fillRect(double x, double y, double w, double h) {
  if (!ready() || !allFinite(x, y, w, h) || w == 0 || h == 0) return;
  const gfx::Rect r(static_cast<float>(std::min(x, x + w)), static_cast<float>(std::min(y, y + h)), static_cast<float>(std::abs(w)), static_cast<float>(std::abs(h)));
  const FillStrokeStyle style = state_.current().fillStyle;
  const gfx::Color color = state_.current().fillColor;
  paintShape(r, [&](gfx::ExtCanvas& c) { c.fillRect(r, paintFor(c, style, color)); });
}

void BaseRenderingContext2D::strokeRect(double x, double y, double w, double h) {
  if (!ready() || !allFinite(x, y, w, h) || (w == 0 && h == 0)) return;
  gfx::Path p;
  if (w != 0 && h != 0) {
    p.moveTo(gfx::Point(static_cast<float>(x), static_cast<float>(y)));
    p.lineTo(gfx::Point(static_cast<float>(x + w), static_cast<float>(y)));
    p.lineTo(gfx::Point(static_cast<float>(x + w), static_cast<float>(y + h)));
    p.lineTo(gfx::Point(static_cast<float>(x), static_cast<float>(y + h)));
    p.close();
    return strokeGfxPath(p);
  }
  // A zero-sized side strokes as a line whose ends are the joins of the degenerate rectangle: round joins give round
  // ends, miter and bevel joins of a reversal add nothing (the line cap does not apply to a closed outline).
  p.moveTo(gfx::Point(static_cast<float>(x), static_cast<float>(y)));
  p.lineTo(gfx::Point(static_cast<float>(x + w), static_cast<float>(y + h)));
  const CanvasLineCap cap = state_.current().lineCap;
  state_.current().lineCap = state_.current().lineJoin == CanvasLineJoin::Round ? CanvasLineCap::Round : CanvasLineCap::Butt;
  strokeGfxPath(p);
  state_.current().lineCap = cap;
}

void BaseRenderingContext2D::fillGfxPath(const gfx::Path& p, CanvasFillRule rule) {
  if (!ready() || p.isEmpty()) return;
  const FillStrokeStyle style = state_.current().fillStyle;
  const gfx::Color color = state_.current().fillColor;
  paintShape(p.bounds(), [&](gfx::ExtCanvas& c) { c.fillPath(p, paintFor(c, style, color), ruleOf(rule)); });
}

void BaseRenderingContext2D::strokeGfxPath(const gfx::Path& p) {
  if (!ready() || p.isEmpty() || isSinglePoint(p)) return;
  const FillStrokeStyle style = state_.current().strokeStyle;
  const gfx::Color color = state_.current().strokeColor;
  const gfx::StrokeStyle line = strokeStyleFromState();
  paintShape(p.strokeBounds(line), [&](gfx::ExtCanvas& c) { c.strokePath(p, paintFor(c, style, color), line); });
}

void BaseRenderingContext2D::clipGfxPath(const gfx::Path& p, CanvasFillRule rule) {
  if (!ready()) return;
  ext_->clipPath(p, ruleOf(rule));
  // cpp_canvas holds a mask over the clip's bounds (one byte per pixel and two ints per row), replacing this level's.
  const gfx::IntRect bounds = ext_->clipBounds().intersection(gfx::IntRect(0, 0, width_, height_));
  const size_t bytes = static_cast<size_t>(areaOf(bounds)) + 8 * static_cast<size_t>(std::max(bounds.height, 0));
  savedBytes_ += bytes - levels_.back().mask;
  levels_.back().mask = bytes;
}

bool BaseRenderingContext2D::pointInPath(const gfx::Path& p, double x, double y, CanvasFillRule rule) {
  if (!ready() || !allFinite(x, y)) return false;
  std::optional<gfx::AffineTransform> inverse = ext_->transform().inverse();  // canvas point -> user space
  if (!inverse) return false;
  const gfx::Point point = inverse->map(gfx::Point(static_cast<float>(x), static_cast<float>(y)));
  return p.contains(point, ruleOf(rule)) || onAreaOutline(p, point);
}

bool BaseRenderingContext2D::pointInStroke(const gfx::Path& p, double x, double y) {
  if (!ready() || !allFinite(x, y)) return false;
  std::optional<gfx::AffineTransform> inverse = ext_->transform().inverse();
  if (!inverse) return false;
  return dashedStrokeContains(p, inverse->map(gfx::Point(static_cast<float>(x), static_cast<float>(y))), strokeStyleFromState());
}

void BaseRenderingContext2D::fill(CanvasFillRule rule) { fillGfxPath(path_, rule); }
void BaseRenderingContext2D::fill(const Path2D& p, CanvasFillRule rule) { fillGfxPath(p.path(), rule); }
void BaseRenderingContext2D::stroke() { strokeGfxPath(path_); }
void BaseRenderingContext2D::stroke(const Path2D& p) { strokeGfxPath(p.path()); }
void BaseRenderingContext2D::clip(CanvasFillRule rule) { clipGfxPath(path_, rule); }
void BaseRenderingContext2D::clip(const Path2D& p, CanvasFillRule rule) { clipGfxPath(p.path(), rule); }
bool BaseRenderingContext2D::isPointInPath(double x, double y, CanvasFillRule rule) { return pointInPath(path_, x, y, rule); }
bool BaseRenderingContext2D::isPointInPath(const Path2D& p, double x, double y, CanvasFillRule rule) { return pointInPath(p.path(), x, y, rule); }
bool BaseRenderingContext2D::isPointInStroke(double x, double y) { return pointInStroke(path_, x, y); }
bool BaseRenderingContext2D::isPointInStroke(const Path2D& p, double x, double y) { return pointInStroke(p.path(), x, y); }

// §4.12.5.1.10 drawFocusIfNeeded: a focus ring around the path when `element` is the document's focused area and a
// descendant of the canvas (its fallback content). Chrome draws the platform focus ring (a 2 px dark ring here).
void BaseRenderingContext2D::focusRing(const gfx::Path& p, dom::Element& element) {
  if (!ready() || p.isEmpty()) return;
  const dom::Node* canvas = canvasNode();
  if (element.document().focusedElement() != &element || !canvas || &element == canvas || !element.isDescendantOf(canvas)) return;
  const gfx::Color ring = gfx::Color::fromRGBA8(16, 16, 16, 255);
  gfx::StrokeStyle line;
  line.width = 2;
  paintShape(p.strokeBounds(line), [&](gfx::ExtCanvas& c) {
    c.save();
    c.setGlobalAlpha(1);
    c.strokePath(p, gfx::Paint::solid(ring), line);
    c.restore();
  });
}

void BaseRenderingContext2D::drawFocusIfNeeded(dom::Element& element) { focusRing(path_, element); }
void BaseRenderingContext2D::drawFocusIfNeeded(const Path2D& p, dom::Element& element) { focusRing(p.path(), element); }

// --- text -------------------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::fillText(const String& text, double x, double y, std::optional<double> maxWidth) {
  if (!ready() || !allFinite(x, y)) return;
  const CanvasState::Entry s = state_.current();  // a copy: the draw callback runs on offscreen targets too
  CanvasTextLine line = layoutCanvasText(s, *this, text);
  const gfx::Rect ink = canvasTextInkBounds(line, s, x, y, maxWidth);
  if (ink.isEmpty()) return;
  paintShape(ink.inflated(2, 2), [&](gfx::ExtCanvas& c) { drawCanvasText(c, line, s, x, y, maxWidth, paintFor(c, s.fillStyle, s.fillColor), nullptr); });
}

void BaseRenderingContext2D::strokeText(const String& text, double x, double y, std::optional<double> maxWidth) {
  if (!ready() || !allFinite(x, y)) return;
  const CanvasState::Entry s = state_.current();
  CanvasTextLine line = layoutCanvasText(s, *this, text);
  const gfx::Rect ink = canvasTextInkBounds(line, s, x, y, maxWidth);
  if (ink.isEmpty()) return;
  const gfx::StrokeStyle style = strokeStyleFromState();
  const float spread = style.width * std::max(1.0f, style.join == gfx::LineJoin::Miter ? style.miterLimit : 1.0f);
  paintShape(ink.inflated(spread, spread), [&](gfx::ExtCanvas& c) { drawCanvasText(c, line, s, x, y, maxWidth, paintFor(c, s.strokeStyle, s.strokeColor), &style); });
}

RefPtr<TextMetrics> BaseRenderingContext2D::measureText(const String& text) { return measureCanvasText(state_.current(), *this, text); }

void BaseRenderingContext2D::setFont(const String& font) {
  std::optional<ParsedCanvasFont> parsed = parseCanvasFont(font, *this);
  if (!parsed) return;
  state_.current().font = parsed->serialized;
  state_.current().fontDescription = parsed->description;
}

void BaseRenderingContext2D::setLang(const String& v) { state_.current().lang = v; }

void BaseRenderingContext2D::setLetterSpacing(const String& v) {
  if (std::optional<CanvasSpacing> s = parseCanvasSpacing(v)) state_.current().letterSpacing = s->text;
}

void BaseRenderingContext2D::setWordSpacing(const String& v) {
  if (std::optional<CanvasSpacing> s = parseCanvasSpacing(v)) state_.current().wordSpacing = s->text;
}

// --- line styles --------------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::setLineWidth(double v) { if (allFinite(v) && v > 0) state_.current().lineWidth = v; }
void BaseRenderingContext2D::setMiterLimit(double v) { if (allFinite(v) && v > 0) state_.current().miterLimit = v; }
void BaseRenderingContext2D::setLineDashOffset(double v) { if (allFinite(v)) state_.current().lineDashOffset = v; }

void BaseRenderingContext2D::setLineDash(const std::vector<double>& segments) {
  if (segments.size() > kMaxLineDashSegments) return;
  for (double d : segments)
    if (!allFinite(d) || d < 0) return;
  std::vector<double> dash = segments;
  if (dash.size() % 2) dash.insert(dash.end(), segments.begin(), segments.end());  // odd lists repeat (§4.12.5.1.2)
  state_.current().lineDash = std::move(dash);
}

// --- images and pixels ----------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::drawImage(const ResolvedImageSource& s, double dx, double dy, ExceptionState& es) {
  if (allFinite(dx, dy)) drawImageResolved(s, std::nullopt, gfx::Point(static_cast<float>(dx), static_cast<float>(dy)), std::nullopt, es);
  else if (s.broken) drawImageResolved(s, std::nullopt, gfx::Point(), std::nullopt, es);
}

void BaseRenderingContext2D::drawImage(const ResolvedImageSource& s, double dx, double dy, double dw, double dh, ExceptionState& es) {
  if (allFinite(dx, dy, dw, dh))
    drawImageResolved(s, std::nullopt, gfx::Point(static_cast<float>(dx), static_cast<float>(dy)), gfx::Size(static_cast<float>(dw), static_cast<float>(dh)), es);
  else if (s.broken) drawImageResolved(s, std::nullopt, gfx::Point(), std::nullopt, es);
}

void BaseRenderingContext2D::drawImage(const ResolvedImageSource& s, double sx, double sy, double sw, double sh, double dx, double dy,
                                       double dw, double dh, ExceptionState& es) {
  if (!allFinite(sx, sy, sw, sh, dx, dy, dw, dh)) {
    if (s.broken) drawImageResolved(s, std::nullopt, gfx::Point(), std::nullopt, es);
    return;
  }
  drawImageResolved(s, gfx::Rect(static_cast<float>(sx), static_cast<float>(sy), static_cast<float>(sw), static_cast<float>(sh)),
                    gfx::Point(static_cast<float>(dx), static_cast<float>(dy)), gfx::Size(static_cast<float>(dw), static_cast<float>(dh)), es);
}

ResolvedImageSource BaseRenderingContext2D::sizedSource(const ResolvedImageSource& source) const {
  ResolvedImageSource out = source;
  if (!source.vector || !source.sizeless || width_ <= 0 || height_ <= 0) return out;
  // CSS Images 3 §5.3 with the canvas as the default object size (Chrome: review2.chrome.json "svgSizeless").
  const float w = static_cast<float>(width_), h = static_cast<float>(height_);
  out.width = w;
  out.height = h;
  if (source.aspectRatio > 0) {
    if (w / h > source.aspectRatio) out.width = h * source.aspectRatio;
    else out.height = w / source.aspectRatio;
  }
  return out;
}

// §4.12.5.1.7 drawImage: without a destination size the destination is the source size. A negative size only names the
// rectangle from its other corner (the image keeps its direction); the source is clipped to the image and the
// destination shrinks proportionally.
void BaseRenderingContext2D::drawImageResolved(const ResolvedImageSource& input, std::optional<gfx::Rect> sourceRect, gfx::Point destOrigin,
                                               std::optional<gfx::Size> destSize, ExceptionState& es) {
  if (input.broken) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "The image argument is a closed or broken image.");
  if (!ready()) return;
  ResolvedImageSource source = sizedSource(input);
  if ((!source.bitmap && !source.vector) || source.width <= 0 || source.height <= 0) return;
  const gfx::Rect image(0, 0, source.width, source.height);
  gfx::Rect s = sourceRect.value_or(image);
  gfx::Rect d(destOrigin, destSize.value_or(s.size()));
  if (s.width == 0 || s.height == 0 || d.width == 0 || d.height == 0) return;
  if (s.width < 0) { s.x += s.width; s.width = -s.width; }
  if (s.height < 0) { s.y += s.height; s.height = -s.height; }
  if (d.width < 0) { d.x += d.width; d.width = -d.width; }
  if (d.height < 0) { d.y += d.height; d.height = -d.height; }
  const gfx::Rect clipped = s.intersection(image);
  if (clipped.isEmpty()) return;
  const float kx = d.width / s.width, ky = d.height / s.height;
  d = gfx::Rect(d.x + (clipped.x - s.x) * kx, d.y + (clipped.y - s.y) * ky, clipped.width * kx, clipped.height * ky);
  if (!source.originClean && originClean_) {
    originClean_ = false;
    originTainted();
  }
  const gfx::ImageSampling sampling = samplingOf(state_.current());
  // A vector image without both natural dimensions has no coordinate space of its own to cut a source rectangle from:
  // it is rasterized at its concrete size first.
  if (source.vector && source.naturalSizeMissing && !(clipped == image)) {
    source.bitmap = source.rasterize();
    source.vector = nullptr;
    if (!source.bitmap) return;
  }
  if (source.bitmap) {
    // Source rectangles are in CSS px of the image; the bitmap of a high-density <img> has more pixels.
    const float px = source.bitmap->width() / source.width, py = source.bitmap->height() / source.height;
    const gfx::Rect pixels(clipped.x * px, clipped.y * py, clipped.width * px, clipped.height * py);
    const gfx::AffineTransform transform = state_.current().raster.straighten(ext_->transform());
    const ImagePlacement placed = placeImage(transform, source.bitmap, d, pixels, sampling);
    paintShape(placed.cover, [&](gfx::ExtCanvas& c) {
      if (clearing_) return c.fillRect(placed.cover, gfx::Color::black());
      if (!placed.clip) return c.drawBitmap(*placed.bitmap, placed.dest, placed.source, sampling);
      c.save();
      c.clipRect(placed.cover);
      c.drawBitmap(*placed.bitmap, placed.dest, placed.source, sampling);
      c.restore();
    });
  } else {
    RefPtr<gfx::Image> vector = source.vector;
    paintShape(d, [&](gfx::ExtCanvas& c) {
      if (clearing_) return c.fillRect(d, gfx::Color::black());
      vector->drawSampled(c, d, clipped, sampling, 0);
    });
  }
}

RefPtr<ImageData> BaseRenderingContext2D::createImageData(int sw, int sh, const ImageDataSettings& settings, ExceptionState& es) {
  ImageDataSettings s = settings;
  if (!s.colorSpace) s.colorSpace = settings_.colorSpace;
  return ImageData::createForCanvas(sw, sh, s, es);
}

RefPtr<ImageData> BaseRenderingContext2D::createImageData(const ImageData& other, ExceptionState& es) {
  ImageDataSettings settings;
  settings.colorSpace = other.colorSpace();
  settings.pixelFormat = other.pixelFormat();
  return ImageData::create(static_cast<uint32_t>(other.width()), static_cast<uint32_t>(other.height()), settings, es);
}

RefPtr<ImageData> BaseRenderingContext2D::getImageData(int sx, int sy, int sw, int sh, const ImageDataSettings& settings, ExceptionState& es) {
  if (sw == 0 || sh == 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The source width or height is 0.");
    return nullptr;
  }
  if (!originClean_) {
    es.throwSecurityError("The canvas has been tainted by cross-origin data.");
    return nullptr;
  }
  int64_t x = sx, y = sy, w = sw, h = sh;
  if (w < 0) { x += w; w = -w; }
  if (h < 0) { y += h; h = -h; }
  ImageDataSettings s = settings;
  if (!s.colorSpace) s.colorSpace = settings_.colorSpace;
  RefPtr<ImageData> out = ImageData::create(static_cast<uint32_t>(w), static_cast<uint32_t>(h), s, es);
  if (!out || !ready()) return out;
  // Pixels outside the canvas stay transparent black.
  int64_t x0 = std::max<int64_t>(x, 0), y0 = std::max<int64_t>(y, 0), x1 = std::min<int64_t>(x + w, width_), y1 = std::min<int64_t>(y + h, height_);
  if (x1 <= x0 || y1 <= y0) return out;
  RefPtr<gfx::Bitmap> pixels = ext_->readPixels(gfx::IntRect(static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)));
  for (int64_t row = 0; row < y1 - y0 && row < pixels->height(); ++row)
    out->writeSrgb(static_cast<int>(x0 - x), static_cast<int>(y0 - y + row), pixels->row(static_cast<int>(row)), static_cast<int>(x1 - x0));
  return out;
}

void BaseRenderingContext2D::putImageData(const ImageData& data, int dx, int dy, ExceptionState& es) {
  putImageData(data, dx, dy, 0, 0, data.width(), data.height(), es);
}

// §4.12.5.1.14 putImageData: replaces pixels, ignoring the transform, clip, alpha and compositing.
void BaseRenderingContext2D::putImageData(const ImageData& data, int dx, int dy, int dirtyX, int dirtyY, int dirtyWidth, int dirtyHeight,
                                          ExceptionState& es) {
  if (data.isDetached()) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "The source data has been detached.");
  if (!ready()) return;
  int64_t x = dirtyX, y = dirtyY, w = dirtyWidth, h = dirtyHeight;
  if (w < 0) { x += w; w = -w; }
  if (h < 0) { y += h; h = -h; }
  // The dirty rectangle within the data and within the canvas (in the data's coordinates).
  const int64_t x0 = std::max<int64_t>({x, 0, -int64_t{dx}}), y0 = std::max<int64_t>({y, 0, -int64_t{dy}});
  const int64_t x1 = std::min<int64_t>({x + w, data.width(), int64_t{width_} - dx}), y1 = std::min<int64_t>({y + h, data.height(), int64_t{height_} - dy});
  if (x1 <= x0 || y1 <= y0) return;
  RefPtr<gfx::Bitmap> region = data.toBitmap(gfx::IntRect(static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)));
  // cpp_canvas's putImageData, like the web's, replaces pixels whatever the clip is (ExtCanvas::writePixels does not).
  backing_->putImageData(region->bytes(), region->width(), region->height(), static_cast<int>(dx + x0), static_cast<int>(dy + y0));
  markDirty();
}

}  // namespace web::canvas2d
