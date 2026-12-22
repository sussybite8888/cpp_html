// BaseRenderingContext2D: every operation of the CanvasState / CanvasTransform / CanvasCompositing / CanvasFillStrokeStyles /
// CanvasShadowStyles / CanvasFilters / CanvasRect / CanvasDrawPath / CanvasUserInterface / CanvasText / CanvasDrawImage /
// CanvasImageData / CanvasPathDrawingStyles / CanvasTextDrawingStyles / CanvasPath IDL mixins (HTML §4.12.5.1), shared by
// CanvasRenderingContext2D and OffscreenCanvasRenderingContext2D.
//
// The backing store is a cpp_canvas virtual Canvas wrapped in a gfx::ExtCanvas (docs/design/canvas2d.md §2). A drawing
// operation builds its shape, then `paintShape` applies the rest of the HTML §4.12.5.1.6 pipeline: the shape is rendered to
// a transparent bitmap, filtered by `filter`, its shadow (shadowColor/Offset/Blur, sigma = blur / 2) composited, and the
// shape composited with globalCompositeOperation and globalAlpha through the clip. Plain source-over drawing without
// shadow or filter goes straight to the ExtCanvas.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "base/exception_state.h"
#include "canvas2d/canvas_gradient.h"
#include "canvas2d/canvas_image_source.h"
#include "canvas2d/canvas_path.h"
#include "canvas2d/canvas_pattern.h"
#include "canvas2d/canvas_filter.h"
#include "canvas2d/canvas_state.h"
#include "canvas2d/canvas_text.h"
#include "canvas2d/canvas_types.h"
#include "canvas2d/image_data.h"
#include "canvas2d/path2d.h"
#include "canvas2d/text_metrics.h"
#include "dom/element.h"
#include "gfx/canvas_ext.h"

class Canvas;  // cpp_canvas

namespace web::canvas2d {

class BaseRenderingContext2D : public CanvasPath, public CanvasTextHost {
 public:
  virtual ~BaseRenderingContext2D();

  // --- state (§4.12.5.1.1) ---
  void save();
  void restore();
  void reset();
  bool isContextLost() const { return false; }
  const CanvasRenderingContext2DSettings& getContextAttributes() const { return settings_; }
  // beginLayer/endLayer (Canvas 2D layers proposal; not in webref's IDL, so not exposed to script): a layer saves the
  // state, draws into an offscreen surface and composites it with `filter` at endLayer. endLayer without beginLayer
  // throws InvalidStateError.
  void beginLayer(const CanvasLayerOptions& options = {});
  void endLayer(ExceptionState&);

  // --- transforms (§4.12.5.1.3) ---
  void scale(double x, double y);
  void rotate(double angle);
  void translate(double x, double y);
  void transform(double a, double b, double c, double d, double e, double f);
  void setTransform(double a, double b, double c, double d, double e, double f);
  void setTransform(const dom::DOMMatrix2DInit&, ExceptionState&);
  RefPtr<dom::DOMMatrix> getTransform() const;
  void resetTransform();

  // --- compositing, smoothing, styles, shadows, filters ---
  double globalAlpha() const { return state_.current().globalAlpha; }
  void setGlobalAlpha(double alpha);
  String globalCompositeOperation() const { return state_.current().compositeOperation; }
  void setGlobalCompositeOperation(const String& operation);  // the 26 modes and Chrome's "clear"; others are ignored
  bool imageSmoothingEnabled() const { return state_.current().imageSmoothingEnabled; }
  void setImageSmoothingEnabled(bool enabled) { state_.current().imageSmoothingEnabled = enabled; }
  ImageSmoothingQuality imageSmoothingQuality() const { return state_.current().imageSmoothingQuality; }
  void setImageSmoothingQuality(ImageSmoothingQuality q) { state_.current().imageSmoothingQuality = q; }
  FillStrokeStyle fillStyle() const { return state_.current().fillStyle; }
  void setFillStyle(FillStrokeStyle style);
  FillStrokeStyle strokeStyle() const { return state_.current().strokeStyle; }
  void setStrokeStyle(FillStrokeStyle style);
  RefPtr<CanvasGradient> createLinearGradient(double x0, double y0, double x1, double y1);
  RefPtr<CanvasGradient> createRadialGradient(double x0, double y0, double r0, double x1, double y1, double r1, ExceptionState&);
  RefPtr<CanvasGradient> createConicGradient(double startAngle, double x, double y);
  RefPtr<CanvasPattern> createPattern(const ResolvedImageSource&, const String& repetition, ExceptionState&);
  template <class... Ts>
  RefPtr<CanvasPattern> createPattern(const std::variant<Ts...>& image, const String& repetition, ExceptionState& es) {
    return createPattern(resolveCanvasImageSource(image), repetition, es);
  }
  double shadowOffsetX() const { return state_.current().shadowOffsetX; }
  void setShadowOffsetX(double v);
  double shadowOffsetY() const { return state_.current().shadowOffsetY; }
  void setShadowOffsetY(double v);
  double shadowBlur() const { return state_.current().shadowBlur; }
  void setShadowBlur(double v);
  String shadowColor() const { return state_.current().shadowColorText; }
  void setShadowColor(const String& color);
  String filter() const { return state_.current().filter; }
  void setFilter(const String& filter);  // "none" or a CSS filter function list; url() references are kept but do nothing

  // --- rects, paths, drawing (§4.12.5.1.4, §4.12.5.1.5, §4.12.5.1.6) ---
  void clearRect(double x, double y, double w, double h);
  void fillRect(double x, double y, double w, double h);
  void strokeRect(double x, double y, double w, double h);
  void fill(CanvasFillRule fillRule = CanvasFillRule::Nonzero);
  void fill(const Path2D&, CanvasFillRule fillRule = CanvasFillRule::Nonzero);
  void stroke();
  void stroke(const Path2D&);
  void clip(CanvasFillRule fillRule = CanvasFillRule::Nonzero);
  void clip(const Path2D&, CanvasFillRule fillRule = CanvasFillRule::Nonzero);
  bool isPointInPath(double x, double y, CanvasFillRule fillRule = CanvasFillRule::Nonzero);
  bool isPointInPath(const Path2D&, double x, double y, CanvasFillRule fillRule = CanvasFillRule::Nonzero);
  bool isPointInStroke(double x, double y);
  bool isPointInStroke(const Path2D&, double x, double y);
  void drawFocusIfNeeded(dom::Element&);
  void drawFocusIfNeeded(const Path2D&, dom::Element&);

  // --- text (§4.12.5.1.12) ---
  void fillText(const String& text, double x, double y, std::optional<double> maxWidth = std::nullopt);
  void strokeText(const String& text, double x, double y, std::optional<double> maxWidth = std::nullopt);
  RefPtr<TextMetrics> measureText(const String& text);
  String font() const { return state_.current().font; }
  void setFont(const String& font);  // ignored when it does not parse as a CSS font shorthand
  String lang() const { return state_.current().lang; }
  void setLang(const String& v);
  CanvasTextAlign textAlign() const { return state_.current().textAlign; }
  void setTextAlign(CanvasTextAlign v) { state_.current().textAlign = v; }
  CanvasTextBaseline textBaseline() const { return state_.current().textBaseline; }
  void setTextBaseline(CanvasTextBaseline v) { state_.current().textBaseline = v; }
  CanvasDirection direction() const { return state_.current().direction; }
  void setDirection(CanvasDirection v) { state_.current().direction = v; }
  String letterSpacing() const { return state_.current().letterSpacing; }
  void setLetterSpacing(const String& v);
  String wordSpacing() const { return state_.current().wordSpacing; }
  void setWordSpacing(const String& v);
  CanvasFontKerning fontKerning() const { return state_.current().fontKerning; }
  void setFontKerning(CanvasFontKerning v) { state_.current().fontKerning = v; }
  CanvasFontStretch fontStretch() const { return state_.current().fontStretch; }
  void setFontStretch(CanvasFontStretch v) { state_.current().fontStretch = v; }
  CanvasFontVariantCaps fontVariantCaps() const { return state_.current().fontVariantCaps; }
  void setFontVariantCaps(CanvasFontVariantCaps v) { state_.current().fontVariantCaps = v; }
  CanvasTextRendering textRendering() const { return state_.current().textRendering; }
  void setTextRendering(CanvasTextRendering v) { state_.current().textRendering = v; }

  // --- images and pixels (§4.12.5.1.7, §4.12.5.1.14) ---
  void drawImage(const ResolvedImageSource&, double dx, double dy, ExceptionState&);
  void drawImage(const ResolvedImageSource&, double dx, double dy, double dw, double dh, ExceptionState&);
  void drawImage(const ResolvedImageSource&, double sx, double sy, double sw, double sh, double dx, double dy, double dw, double dh,
                 ExceptionState&);
  template <class... Ts>
  void drawImage(const std::variant<Ts...>& image, double dx, double dy, ExceptionState& es) {
    drawImage(resolveCanvasImageSource(image), dx, dy, es);
  }
  template <class... Ts>
  void drawImage(const std::variant<Ts...>& image, double dx, double dy, double dw, double dh, ExceptionState& es) {
    drawImage(resolveCanvasImageSource(image), dx, dy, dw, dh, es);
  }
  template <class... Ts>
  void drawImage(const std::variant<Ts...>& image, double sx, double sy, double sw, double sh, double dx, double dy, double dw,
                 double dh, ExceptionState& es) {
    drawImage(resolveCanvasImageSource(image), sx, sy, sw, sh, dx, dy, dw, dh, es);
  }
  RefPtr<ImageData> createImageData(int sw, int sh, const ImageDataSettings&, ExceptionState&);
  RefPtr<ImageData> createImageData(const ImageData&, ExceptionState&);
  RefPtr<ImageData> getImageData(int sx, int sy, int sw, int sh, const ImageDataSettings&, ExceptionState&);
  void putImageData(const ImageData&, int dx, int dy, ExceptionState&);
  void putImageData(const ImageData&, int dx, int dy, int dirtyX, int dirtyY, int dirtyWidth, int dirtyHeight, ExceptionState&);
  // False once a cross-origin source was drawn (toDataURL/toBlob/getImageData then throw SecurityError).
  bool originClean() const { return originClean_; }

  // --- line styles (§4.12.5.1.2) ---
  double lineWidth() const { return state_.current().lineWidth; }
  void setLineWidth(double v);
  CanvasLineCap lineCap() const { return state_.current().lineCap; }
  void setLineCap(CanvasLineCap v) { state_.current().lineCap = v; }
  CanvasLineJoin lineJoin() const { return state_.current().lineJoin; }
  void setLineJoin(CanvasLineJoin v) { state_.current().lineJoin = v; }
  double miterLimit() const { return state_.current().miterLimit; }
  void setMiterLimit(double v);
  void setLineDash(const std::vector<double>& segments);
  std::vector<double> getLineDash() const { return state_.current().lineDash; }
  double lineDashOffset() const { return state_.current().lineDashOffset; }
  void setLineDashOffset(double v);

  int backingWidth() const { return width_; }
  int backingHeight() const { return height_; }

  // The canvas element's computed `color` for currentcolor, and its style for relative font units (CanvasTextHost).
  virtual gfx::Color currentColor() const { return gfx::Color::black(); }

 protected:
  BaseRenderingContext2D(int width, int height, const CanvasRenderingContext2DSettings& settings);
  // The <canvas> element of the context (null for an OffscreenCanvas).
  virtual const dom::Node* canvasNode() const { return nullptr; }
  // The pixels changed (the context bumps its content version).
  virtual void contentDidChange() = 0;
  // A cross-origin source was drawn: the canvas element is no longer origin-clean.
  virtual void originTainted() {}
  // New transparent pixels (opaque black when alpha is false) and the initial drawing state; also used by resize().
  void resizeBacking(int width, int height);
  // Transparent black again with the drawing state kept (OffscreenCanvas.transferToImageBitmap).
  void clearPixels();
  RefPtr<const gfx::Bitmap> currentBitmap() const;
  bool hasAlpha() const { return settings_.alpha; }

 private:
  using DrawFn = std::function<void(gfx::ExtCanvas&)>;
  bool ready() const { return ext_ != nullptr; }
  gfx::Color currentColorFor(const String& text) const;
  gfx::Paint paintFor(gfx::ExtCanvas& canvas, const FillStrokeStyle& style, gfx::Color color);
  gfx::StrokeStyle strokeStyleFromState() const;
  void fillGfxPath(const gfx::Path&, CanvasFillRule);
  void strokeGfxPath(const gfx::Path&);
  void clipGfxPath(const gfx::Path&, CanvasFillRule);
  bool pointInPath(const gfx::Path&, double x, double y, CanvasFillRule);
  bool pointInStroke(const gfx::Path&, double x, double y);
  void focusRing(const gfx::Path&, dom::Element&);
  void setStyle(FillStrokeStyle& style, gfx::Color& color, FillStrokeStyle value);
  void drawImageResolved(const ResolvedImageSource&, std::optional<gfx::Rect> source, gfx::Point destOrigin,
                         std::optional<gfx::Size> destSize, ExceptionState&);
  void markDirty();
  // Applies the CTM change old -> current to the current path, which stays fixed in canvas space (Blink). `absolute`:
  // the matrix was replaced (setTransform, restore), not multiplied.
  void ctmChanged(const gfx::AffineTransform& old, bool absolute);
  // Flattens the pixels of `r` onto black: an alpha: false canvas stays opaque under every compositing operator.
  void keepOpaque(const gfx::IntRect& r);
  void applyFontState();
  // §4.12.5.1.6 steps: render, filter, shadow, composite. `userBounds` bounds what `draw` paints, in user space.
  void paintShape(const gfx::Rect& userBounds, const DrawFn& draw);
  void compositeBitmap(const gfx::Bitmap&, gfx::IntPoint at);
  void compositeWhole(const gfx::Bitmap&, gfx::IntPoint at);

  // The source with a concrete object size: an image without a natural size takes the canvas's (contain fit).
  ResolvedImageSource sizedSource(const ResolvedImageSource&) const;
  std::optional<ParsedCanvasFilter> parseFilter(const String& text) const;

  int width_ = 0, height_ = 0;
  CanvasRenderingContext2DSettings settings_;
  bool clearing_ = false;  // inside a "clear" operation: every paint is opaque
  bool originClean_ = true;
  unsigned layerDepth_ = 0;
  size_t droppedSaves_ = 0;
  // What each level of the state stack holds (the base level first): its saved state and the clip mask it made. Levels
  // share the masks they did not replace, so the sum bounds the memory of save() + clip() loops.
  struct LevelBytes {
    size_t state = 0, mask = 0;
  };
  std::vector<LevelBytes> levels_{LevelBytes{}};
  size_t savedBytes_ = 0;
  CanvasState state_;
  std::unique_ptr<::Canvas> backing_;
  std::unique_ptr<gfx::ExtCanvas> ext_;
  mutable RefPtr<gfx::Bitmap> cache_;
  mutable bool cacheValid_ = false;
};

}  // namespace web::canvas2d
