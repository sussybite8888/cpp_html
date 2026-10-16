// BaseRenderingContext2D (HTML §4.12.5.1): see the header for what is real in wave 0.
#include "canvas2d/canvas_2d_base.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <string>

#include "canvas.h"
#include "canvas2d/canvas_image_source.h"
#include "canvas2d/canvas_text.h"

namespace web::canvas2d {
namespace {

constexpr int64_t kMaxBackingPixels = int64_t{1} << 27;  // 512 MiB of RGBA8; larger canvases have no backing store

template <typename... Ds>
bool allFinite(Ds... values) {
  return (std::isfinite(values) && ...);
}

bool oneOf(const String& value, std::initializer_list<const char*> allowed) {
  for (const char* a : allowed)
    if (value == a) return true;
  return false;
}

// Assigns `value` to `field` when it is one of `allowed`; invalid values are ignored (the IDL enums of §4.12.5.1).
void setEnum(String& field, const String& value, std::initializer_list<const char*> allowed) {
  if (oneOf(value, allowed)) field = value;
}

// <length> for letterSpacing/wordSpacing: number plus unit (a bare 0 is allowed).
bool isCSSLength(const String& v) {
  std::string s = v.stripWhitespace().toUtf8();
  size_t i = (!s.empty() && (s[0] == '-' || s[0] == '+')) ? 1 : 0, digits = i;
  while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.')) ++i;
  if (i == digits) return false;
  bool unitless = i == s.size();
  for (size_t k = i; k < s.size(); ++k)
    if (!std::isalpha(static_cast<unsigned char>(s[k])) && s[k] != '%') return false;
  return !unitless || std::strtod(s.c_str(), nullptr) == 0;
}

gfx::FillRule ruleOf(const String& rule) { return rule == "evenodd" ? gfx::FillRule::EvenOdd : gfx::FillRule::NonZero; }

gfx::ImageSampling samplingOf(const CanvasState::Entry& s) {
  if (!s.imageSmoothingEnabled) return gfx::ImageSampling::Nearest;
  return s.imageSmoothingQuality == "low" ? gfx::ImageSampling::Bilinear : gfx::ImageSampling::HighQuality;
}

}  // namespace

BaseRenderingContext2D::BaseRenderingContext2D(int width, int height, bool alpha) : hasAlpha_(alpha) { resizeBacking(width, height); }

BaseRenderingContext2D::~BaseRenderingContext2D() = default;

void BaseRenderingContext2D::resizeBacking(int width, int height) {
  width_ = std::max(width, 0);
  height_ = std::max(height, 0);
  state_.reset();
  path_.clear();
  layerDepth_ = 0;
  originClean_ = true;
  cache_ = nullptr;
  cacheValid_ = false;
  ext_.reset();
  backing_.reset();
  if (width_ == 0 || height_ == 0 || int64_t{width_} * height_ > kMaxBackingPixels) return;
  backing_ = std::make_unique<::Canvas>(::Canvas::createVirtual(width_, height_));
  ext_ = std::make_unique<gfx::ExtCanvas>(*backing_);
  backing_->clear(::Color{0, 0, 0, static_cast<uint8_t>(hasAlpha_ ? 0 : 255)});
}

void BaseRenderingContext2D::clearPixels() {
  if (!ready()) return;
  backing_->clear(::Color{0, 0, 0, static_cast<uint8_t>(hasAlpha_ ? 0 : 255)});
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

// --- state ---------------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::save() {
  state_.save();
  if (ready()) ext_->save();
}

void BaseRenderingContext2D::restore() {
  if (!state_.restore()) return;
  if (ready()) ext_->restore();
}

void BaseRenderingContext2D::reset() {
  resizeBacking(width_, height_);
  markDirty();
}

void BaseRenderingContext2D::beginLayer(const CanvasLayerOptions&) { ++layerDepth_; }

void BaseRenderingContext2D::endLayer(ExceptionState& es) {
  if (layerDepth_ == 0) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "endLayer() called without a matching beginLayer().");
  --layerDepth_;
}

// --- transforms (§4.12.5.1.3): a non-finite argument makes the call a no-op ------------------------------------------

void BaseRenderingContext2D::scale(double x, double y) {
  if (ready() && allFinite(x, y)) ext_->concatTransform(gfx::AffineTransform::scaling(x, y));
}

void BaseRenderingContext2D::rotate(double angle) {
  if (ready() && allFinite(angle)) ext_->concatTransform(gfx::AffineTransform::rotation(angle));
}

void BaseRenderingContext2D::translate(double x, double y) {
  if (ready() && allFinite(x, y)) ext_->concatTransform(gfx::AffineTransform::translation(x, y));
}

void BaseRenderingContext2D::transform(double a, double b, double c, double d, double e, double f) {
  if (ready() && allFinite(a, b, c, d, e, f)) ext_->concatTransform(gfx::AffineTransform(a, b, c, d, e, f));
}

void BaseRenderingContext2D::setTransform(double a, double b, double c, double d, double e, double f) {
  if (ready() && allFinite(a, b, c, d, e, f)) ext_->setTransform(gfx::AffineTransform(a, b, c, d, e, f));
}

void BaseRenderingContext2D::setTransform(const dom::DOMMatrix2DInit& init, ExceptionState& es) {
  std::optional<gfx::AffineTransform> t = toAffineTransform(init);
  if (!t) return es.throwTypeError("The provided matrix has a non-finite member.");
  if (ready()) ext_->setTransform(*t);
}

void BaseRenderingContext2D::resetTransform() {
  if (ready()) ext_->setTransform(gfx::AffineTransform());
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
  setEnum(state_.current().compositeOperation, op,
          {"source-over", "source-in", "source-out", "source-atop", "destination-over", "destination-in", "destination-out",
           "destination-atop", "lighter", "copy", "xor", "multiply", "screen", "overlay", "darken", "lighten", "color-dodge",
           "color-burn", "hard-light", "soft-light", "difference", "exclusion", "hue", "saturation", "color", "luminosity"});
}

void BaseRenderingContext2D::setImageSmoothingQuality(const String& q) { setEnum(state_.current().imageSmoothingQuality, q, {"low", "medium", "high"}); }

void BaseRenderingContext2D::setStyle(FillStrokeStyle& style, gfx::Color& color, FillStrokeStyle value) {
  if (const String* text = std::get_if<String>(&value)) {
    std::optional<gfx::Color> parsed = parseCanvasColor(*text, currentColor());
    if (!parsed) return;  // an unparsable colour leaves the style unchanged (§4.12.5.1.5)
    color = *parsed;
    style = serializeCanvasColor(*parsed);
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
  if (!allFinite(x0, y0, r0, x1, y1, r1)) {
    es.throwTypeError("The provided value is not finite.");
    return nullptr;
  }
  if (r0 < 0 || r1 < 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The radius provided is negative.");
    return nullptr;
  }
  return CanvasGradient::createRadial(x0, y0, r0, x1, y1, r1);
}

RefPtr<CanvasGradient> BaseRenderingContext2D::createConicGradient(double startAngle, double x, double y) {
  return CanvasGradient::createConic(startAngle, x, y);
}

RefPtr<CanvasPattern> BaseRenderingContext2D::createPattern(const CanvasImageSource& source, const String& repetition, ExceptionState& es) {
  ResolvedImageSource resolved = resolveCanvasImageSource(source);
  if (resolved.broken) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The image argument is a closed or broken image.");
    return nullptr;
  }
  return CanvasPattern::create(resolved.bitmap.get(), repetition, resolved.originClean, es);
}

void BaseRenderingContext2D::setShadowOffsetX(double v) { if (allFinite(v)) state_.current().shadowOffsetX = v; }
void BaseRenderingContext2D::setShadowOffsetY(double v) { if (allFinite(v)) state_.current().shadowOffsetY = v; }
void BaseRenderingContext2D::setShadowBlur(double v) { if (allFinite(v) && v >= 0) state_.current().shadowBlur = v; }

void BaseRenderingContext2D::setShadowColor(const String& color) {
  if (std::optional<gfx::Color> c = parseCanvasColor(color, currentColor())) state_.current().shadowColor = *c;
}

void BaseRenderingContext2D::setFilter(const String& filter) {
  String f = filter.stripWhitespace();
  if (f == "none" || (f.contains(u'(') && f.endsWith(u")"))) state_.current().filter = f;
}

gfx::Paint BaseRenderingContext2D::paintFor(const FillStrokeStyle& style, gfx::Color color) const {
  gfx::Paint paint;
  if (const auto* g = std::get_if<RefPtr<CanvasGradient>>(&style)) {
    gfx::Gradient gradient = (*g)->toGradient();
    gradient.transform = ext_->transform();  // gradient coordinates are in the user space at paint time
    paint.kind = gfx::Paint::Kind::Gradient;
    paint.gradient = std::make_shared<const gfx::Gradient>(std::move(gradient));
  } else if (const auto* p = std::get_if<RefPtr<CanvasPattern>>(&style)) {
    paint.kind = gfx::Paint::Kind::Image;
    paint.image = (*p)->image();
    paint.imageTransform = ext_->transform() * (*p)->transform();
    paint.repeatX = (*p)->repeatX();
    paint.repeatY = (*p)->repeatY();
    paint.smooth = state_.current().imageSmoothingEnabled;
  } else {
    paint = gfx::Paint::solid(color);
  }
  return paint;
}

gfx::StrokeStyle BaseRenderingContext2D::strokeStyleFromState() const {
  const CanvasState::Entry& s = state_.current();
  gfx::StrokeStyle out;
  out.width = static_cast<float>(s.lineWidth);
  out.cap = s.lineCap == "round" ? gfx::LineCap::Round : s.lineCap == "square" ? gfx::LineCap::Square : gfx::LineCap::Butt;
  out.join = s.lineJoin == "round" ? gfx::LineJoin::Round : s.lineJoin == "bevel" ? gfx::LineJoin::Bevel : gfx::LineJoin::Miter;
  out.miterLimit = static_cast<float>(s.miterLimit);
  for (double d : s.lineDash) out.dash.push_back(static_cast<float>(d));
  out.dashOffset = static_cast<float>(s.lineDashOffset);
  return out;
}

// --- rects and paths -------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::clearRect(double x, double y, double w, double h) {
  if (!ready() || !allFinite(x, y, w, h) || w == 0 || h == 0) return;
  if (hasAlpha_) {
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
  gfx::Rect r(static_cast<float>(std::min(x, x + w)), static_cast<float>(std::min(y, y + h)), static_cast<float>(std::abs(w)), static_cast<float>(std::abs(h)));
  ext_->fillRect(r, paintFor(state_.current().fillStyle, state_.current().fillColor));
  markDirty();
}

void BaseRenderingContext2D::strokeRect(double x, double y, double w, double h) {
  if (!ready() || !allFinite(x, y, w, h) || (w == 0 && h == 0)) return;
  gfx::Path p;
  p.moveTo(gfx::Point(static_cast<float>(x), static_cast<float>(y)));
  p.lineTo(gfx::Point(static_cast<float>(x + w), static_cast<float>(y)));
  if (w != 0 && h != 0) {  // a zero-sized side strokes as a line (§4.12.5.1.4)
    p.lineTo(gfx::Point(static_cast<float>(x + w), static_cast<float>(y + h)));
    p.lineTo(gfx::Point(static_cast<float>(x), static_cast<float>(y + h)));
    p.close();
  } else {
    p.lineTo(gfx::Point(static_cast<float>(x + w), static_cast<float>(y + h)));
  }
  strokeGfxPath(p);
}

void BaseRenderingContext2D::fillPath(const gfx::Path& p, const String& rule) {
  if (!ready() || p.isEmpty()) return;
  ext_->fillPath(p, paintFor(state_.current().fillStyle, state_.current().fillColor), ruleOf(rule));
  markDirty();
}

void BaseRenderingContext2D::strokeGfxPath(const gfx::Path& p) {
  if (!ready() || p.isEmpty()) return;
  ext_->strokePath(p, paintFor(state_.current().strokeStyle, state_.current().strokeColor), strokeStyleFromState());
  markDirty();
}

void BaseRenderingContext2D::clipPath(const gfx::Path& p, const String& rule) {
  if (ready()) ext_->clipPath(p, ruleOf(rule));
}

bool BaseRenderingContext2D::pointInPath(const gfx::Path& p, double x, double y, const String& rule) {
  if (!ready() || !allFinite(x, y)) return false;
  std::optional<gfx::AffineTransform> inverse = ext_->transform().inverse();  // device point -> user space
  if (!inverse) return false;
  return p.contains(inverse->map(gfx::Point(static_cast<float>(x), static_cast<float>(y))), ruleOf(rule));
}

void BaseRenderingContext2D::fill(const String& rule) { fillPath(path_, rule); }
void BaseRenderingContext2D::fill(const Path2D& p, const String& rule) { fillPath(p.path(), rule); }
void BaseRenderingContext2D::stroke() { strokeGfxPath(path_); }
void BaseRenderingContext2D::stroke(const Path2D& p) { strokeGfxPath(p.path()); }
void BaseRenderingContext2D::clip(const String& rule) { clipPath(path_, rule); }
void BaseRenderingContext2D::clip(const Path2D& p, const String& rule) { clipPath(p.path(), rule); }
bool BaseRenderingContext2D::isPointInPath(double x, double y, const String& rule) { return pointInPath(path_, x, y, rule); }
bool BaseRenderingContext2D::isPointInPath(const Path2D& p, double x, double y, const String& rule) { return pointInPath(p.path(), x, y, rule); }
bool BaseRenderingContext2D::isPointInStroke(double, double) { return false; }
bool BaseRenderingContext2D::isPointInStroke(const Path2D&, double, double) { return false; }

// --- text -------------------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::fillText(const String& text, double x, double y, std::optional<double> maxWidth) {
  if (!ready() || !allFinite(x, y)) return;
  drawCanvasText(*ext_, state_.current(), text, x, y, maxWidth, false, paintFor(state_.current().fillStyle, state_.current().fillColor));
  markDirty();
}

void BaseRenderingContext2D::strokeText(const String& text, double x, double y, std::optional<double> maxWidth) {
  if (!ready() || !allFinite(x, y)) return;
  drawCanvasText(*ext_, state_.current(), text, x, y, maxWidth, true, paintFor(state_.current().strokeStyle, state_.current().strokeColor));
  markDirty();
}

RefPtr<TextMetrics> BaseRenderingContext2D::measureText(const String& text) { return measureCanvasText(state_.current(), text); }

void BaseRenderingContext2D::setFont(const String& font) { if (isValidCanvasFont(font)) state_.current().font = font.stripWhitespace(); }
void BaseRenderingContext2D::setTextAlign(const String& v) { setEnum(state_.current().textAlign, v, {"start", "end", "left", "right", "center"}); }
void BaseRenderingContext2D::setTextBaseline(const String& v) { setEnum(state_.current().textBaseline, v, {"top", "hanging", "middle", "alphabetic", "ideographic", "bottom"}); }
void BaseRenderingContext2D::setDirection(const String& v) { setEnum(state_.current().direction, v, {"ltr", "rtl", "inherit"}); }
void BaseRenderingContext2D::setLetterSpacing(const String& v) { if (isCSSLength(v)) state_.current().letterSpacing = v.stripWhitespace(); }
void BaseRenderingContext2D::setWordSpacing(const String& v) { if (isCSSLength(v)) state_.current().wordSpacing = v.stripWhitespace(); }
void BaseRenderingContext2D::setFontKerning(const String& v) { setEnum(state_.current().fontKerning, v, {"auto", "normal", "none"}); }
void BaseRenderingContext2D::setFontStretch(const String& v) {
  setEnum(state_.current().fontStretch, v, {"ultra-condensed", "extra-condensed", "condensed", "semi-condensed", "normal", "semi-expanded", "expanded", "extra-expanded", "ultra-expanded"});
}
void BaseRenderingContext2D::setFontVariantCaps(const String& v) {
  setEnum(state_.current().fontVariantCaps, v, {"normal", "small-caps", "all-small-caps", "petite-caps", "all-petite-caps", "unicase", "titling-caps"});
}
void BaseRenderingContext2D::setTextRendering(const String& v) {
  setEnum(state_.current().textRendering, v, {"auto", "optimizeSpeed", "optimizeLegibility", "geometricPrecision"});
}

// --- line styles --------------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::setLineWidth(double v) { if (allFinite(v) && v > 0) state_.current().lineWidth = v; }
void BaseRenderingContext2D::setLineCap(const String& v) { setEnum(state_.current().lineCap, v, {"butt", "round", "square"}); }
void BaseRenderingContext2D::setLineJoin(const String& v) { setEnum(state_.current().lineJoin, v, {"round", "bevel", "miter"}); }
void BaseRenderingContext2D::setMiterLimit(double v) { if (allFinite(v) && v > 0) state_.current().miterLimit = v; }
void BaseRenderingContext2D::setLineDashOffset(double v) { if (allFinite(v)) state_.current().lineDashOffset = v; }

void BaseRenderingContext2D::setLineDash(const std::vector<double>& segments) {
  for (double d : segments)
    if (!allFinite(d) || d < 0) return;
  std::vector<double> dash = segments;
  if (dash.size() % 2) dash.insert(dash.end(), segments.begin(), segments.end());  // odd lists repeat (§4.12.5.1.2)
  state_.current().lineDash = std::move(dash);
}

// --- images and pixels ----------------------------------------------------------------------------------------------------

void BaseRenderingContext2D::drawImage(const CanvasImageSource& s, double dx, double dy, ExceptionState& es) {
  if (allFinite(dx, dy)) drawImageImpl(s, std::nullopt, gfx::Point(static_cast<float>(dx), static_cast<float>(dy)), std::nullopt, es);
}

void BaseRenderingContext2D::drawImage(const CanvasImageSource& s, double dx, double dy, double dw, double dh, ExceptionState& es) {
  if (allFinite(dx, dy, dw, dh))
    drawImageImpl(s, std::nullopt, gfx::Point(static_cast<float>(dx), static_cast<float>(dy)), gfx::Size(static_cast<float>(dw), static_cast<float>(dh)), es);
}

void BaseRenderingContext2D::drawImage(const CanvasImageSource& s, double sx, double sy, double sw, double sh, double dx, double dy,
                                       double dw, double dh, ExceptionState& es) {
  if (!allFinite(sx, sy, sw, sh, dx, dy, dw, dh)) return;
  drawImageImpl(s, gfx::Rect(static_cast<float>(sx), static_cast<float>(sy), static_cast<float>(sw), static_cast<float>(sh)),
                gfx::Point(static_cast<float>(dx), static_cast<float>(dy)), gfx::Size(static_cast<float>(dw), static_cast<float>(dh)), es);
}

// §4.12.5.1.7 drawImage: without a destination size the destination is the source size. Negative sizes mirror the
// rectangles; the source is clipped to the image and the destination shrinks proportionally.
void BaseRenderingContext2D::drawImageImpl(const CanvasImageSource& source, std::optional<gfx::Rect> sourceRect, gfx::Point destOrigin,
                                           std::optional<gfx::Size> destSize, ExceptionState& es) {
  ResolvedImageSource resolved = resolveCanvasImageSource(source);
  if (resolved.broken) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "The image argument is a closed or broken image.");
  if (!ready() || !resolved.bitmap || resolved.bitmap->isEmpty()) return;
  gfx::Rect image(0, 0, static_cast<float>(resolved.bitmap->width()), static_cast<float>(resolved.bitmap->height()));
  gfx::Rect s = sourceRect.value_or(image);
  gfx::Rect d(destOrigin, destSize.value_or(s.size()));
  if (s.width == 0 || s.height == 0 || d.width == 0 || d.height == 0) return;
  if (s.width < 0) { s.x += s.width; s.width = -s.width; }
  if (s.height < 0) { s.y += s.height; s.height = -s.height; }
  if (d.width < 0) { d.x += d.width; d.width = -d.width; }
  if (d.height < 0) { d.y += d.height; d.height = -d.height; }
  gfx::Rect clipped = s.intersection(image);
  if (clipped.isEmpty()) return;
  float kx = d.width / s.width, ky = d.height / s.height;
  d = gfx::Rect(d.x + (clipped.x - s.x) * kx, d.y + (clipped.y - s.y) * ky, clipped.width * kx, clipped.height * ky);
  originClean_ = originClean_ && resolved.originClean;
  ext_->drawBitmap(*resolved.bitmap, d, clipped, samplingOf(state_.current()));
  markDirty();
}

RefPtr<ImageData> BaseRenderingContext2D::createImageData(int sw, int sh, const ImageDataSettings& settings, ExceptionState& es) {
  return ImageData::create(sw, sh, settings, es);
}

RefPtr<ImageData> BaseRenderingContext2D::createImageData(const ImageData& other, ExceptionState& es) {
  ImageDataSettings settings;
  settings.colorSpace = other.colorSpace();
  settings.pixelFormat = other.pixelFormat();
  return ImageData::create(other.width(), other.height(), settings, es);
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
  RefPtr<ImageData> out = ImageData::create(static_cast<int>(w), static_cast<int>(h), settings, es);
  if (!out || !ready()) return out;
  // Pixels outside the canvas stay transparent black.
  int64_t x0 = std::max<int64_t>(x, 0), y0 = std::max<int64_t>(y, 0), x1 = std::min<int64_t>(x + w, width_), y1 = std::min<int64_t>(y + h, height_);
  if (x1 <= x0 || y1 <= y0) return out;
  RefPtr<gfx::Bitmap> pixels = ext_->readPixels(gfx::IntRect(static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)));
  for (int64_t row = 0; row < y1 - y0 && row < pixels->height(); ++row)
    std::memcpy(out->data().data() + (((y0 - y + row) * w) + (x0 - x)) * 4, pixels->row(static_cast<int>(row)), static_cast<size_t>(x1 - x0) * 4);
  return out;
}

void BaseRenderingContext2D::putImageData(const ImageData& data, int dx, int dy, ExceptionState& es) {
  putImageData(data, dx, dy, 0, 0, data.width(), data.height(), es);
}

// §4.12.5.1.14 putImageData: replaces pixels, ignoring the transform, clip, alpha and compositing.
void BaseRenderingContext2D::putImageData(const ImageData& data, int dx, int dy, int dirtyX, int dirtyY, int dirtyWidth, int dirtyHeight,
                                          ExceptionState&) {
  if (!ready()) return;
  int64_t x = dirtyX, y = dirtyY, w = dirtyWidth, h = dirtyHeight;
  if (w < 0) { x += w; w = -w; }
  if (h < 0) { y += h; h = -h; }
  int64_t x0 = std::max<int64_t>(x, 0), y0 = std::max<int64_t>(y, 0), x1 = std::min<int64_t>(x + w, data.width()), y1 = std::min<int64_t>(y + h, data.height());
  if (x1 <= x0 || y1 <= y0) return;
  RefPtr<gfx::Bitmap> region = data.toBitmap()->cropped(gfx::IntRect(static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)));
  ext_->writePixels(*region, gfx::IntPoint(static_cast<int>(dx + x0), static_cast<int>(dy + y0)));
  markDirty();
}

}  // namespace web::canvas2d
