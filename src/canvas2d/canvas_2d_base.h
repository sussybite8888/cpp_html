// BaseRenderingContext2D: every operation of the CanvasState / CanvasTransform / CanvasCompositing / CanvasFillStrokeStyles /
// CanvasShadowStyles / CanvasFilters / CanvasRect / CanvasDrawPath / CanvasUserInterface / CanvasText / CanvasDrawImage /
// CanvasImageData / CanvasPathDrawingStyles / CanvasTextDrawingStyles / CanvasPath IDL mixins (HTML §4.12.5.1), shared by
// CanvasRenderingContext2D and OffscreenCanvasRenderingContext2D.
//
// The backing store is a cpp_canvas virtual Canvas wrapped in a gfx::ExtCanvas (docs/design/canvas2d.md §2). Real in
// wave 0: the state stack, transforms, fill/stroke styles (named and hex colours, gradients, patterns), global alpha,
// line styles, fillRect/clearRect/strokeRect, path filling/stroking/clipping, drawImage, ImageData access and bitmap().
// Accepted and stored but not yet rendered: shadows, filter, compositing modes, smoothing quality, layers and text.
// Owner after wave 0: canvas2d.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "base/exception_state.h"
#include "canvas2d/canvas_gradient.h"
#include "canvas2d/canvas_path.h"
#include "canvas2d/canvas_pattern.h"
#include "canvas2d/canvas_state.h"
#include "canvas2d/canvas_types.h"
#include "canvas2d/image_data.h"
#include "canvas2d/path2d.h"
#include "canvas2d/text_metrics.h"
#include "dom/element.h"
#include "gfx/canvas_ext.h"

class Canvas;  // cpp_canvas

namespace web::canvas2d {

class BaseRenderingContext2D : public CanvasPath {
 public:
  virtual ~BaseRenderingContext2D();

  // --- state (§4.12.5.1.1) ---
  void save();
  void restore();
  void reset();
  bool isContextLost() const { return false; }
  // beginLayer/endLayer (Canvas 2D layers proposal): wave 0 tracks nesting only; endLayer without beginLayer throws
  // InvalidStateError.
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
  void setGlobalCompositeOperation(const String& operation);  // the 26 modes; others are ignored
  bool imageSmoothingEnabled() const { return state_.current().imageSmoothingEnabled; }
  void setImageSmoothingEnabled(bool enabled) { state_.current().imageSmoothingEnabled = enabled; }
  String imageSmoothingQuality() const { return state_.current().imageSmoothingQuality; }
  void setImageSmoothingQuality(const String& quality);
  FillStrokeStyle fillStyle() const { return state_.current().fillStyle; }
  void setFillStyle(FillStrokeStyle style);
  FillStrokeStyle strokeStyle() const { return state_.current().strokeStyle; }
  void setStrokeStyle(FillStrokeStyle style);
  RefPtr<CanvasGradient> createLinearGradient(double x0, double y0, double x1, double y1);
  RefPtr<CanvasGradient> createRadialGradient(double x0, double y0, double r0, double x1, double y1, double r1, ExceptionState&);
  RefPtr<CanvasGradient> createConicGradient(double startAngle, double x, double y);
  RefPtr<CanvasPattern> createPattern(const CanvasImageSource&, const String& repetition, ExceptionState&);
  double shadowOffsetX() const { return state_.current().shadowOffsetX; }
  void setShadowOffsetX(double v);
  double shadowOffsetY() const { return state_.current().shadowOffsetY; }
  void setShadowOffsetY(double v);
  double shadowBlur() const { return state_.current().shadowBlur; }
  void setShadowBlur(double v);
  String shadowColor() const { return serializeCanvasColor(state_.current().shadowColor); }
  void setShadowColor(const String& color);
  String filter() const { return state_.current().filter; }
  void setFilter(const String& filter);  // "none" or a CSS filter function list; url() references resolve to none

  // --- rects, paths, drawing (§4.12.5.1.4, §4.12.5.1.5, §4.12.5.1.6) ---
  void clearRect(double x, double y, double w, double h);
  void fillRect(double x, double y, double w, double h);
  void strokeRect(double x, double y, double w, double h);
  void fill(const String& fillRule = "nonzero");
  void fill(const Path2D&, const String& fillRule = "nonzero");
  void stroke();
  void stroke(const Path2D&);
  void clip(const String& fillRule = "nonzero");
  void clip(const Path2D&, const String& fillRule = "nonzero");
  bool isPointInPath(double x, double y, const String& fillRule = "nonzero");
  bool isPointInPath(const Path2D&, double x, double y, const String& fillRule = "nonzero");
  bool isPointInStroke(double x, double y);  // needs a stroke outline hit test in gfx::Path: false until then
  bool isPointInStroke(const Path2D&, double x, double y);
  void drawFocusIfNeeded(dom::Element&) {}
  void drawFocusIfNeeded(const Path2D&, dom::Element&) {}

  // --- text (§4.12.5.1.12) ---
  void fillText(const String& text, double x, double y, std::optional<double> maxWidth = std::nullopt);
  void strokeText(const String& text, double x, double y, std::optional<double> maxWidth = std::nullopt);
  RefPtr<TextMetrics> measureText(const String& text);
  String font() const { return state_.current().font; }
  void setFont(const String& font);  // ignored when it does not parse as a CSS font shorthand
  String textAlign() const { return state_.current().textAlign; }
  void setTextAlign(const String& v);
  String textBaseline() const { return state_.current().textBaseline; }
  void setTextBaseline(const String& v);
  String direction() const { return state_.current().direction; }
  void setDirection(const String& v);
  String letterSpacing() const { return state_.current().letterSpacing; }
  void setLetterSpacing(const String& v);
  String wordSpacing() const { return state_.current().wordSpacing; }
  void setWordSpacing(const String& v);
  String fontKerning() const { return state_.current().fontKerning; }
  void setFontKerning(const String& v);
  String fontStretch() const { return state_.current().fontStretch; }
  void setFontStretch(const String& v);
  String fontVariantCaps() const { return state_.current().fontVariantCaps; }
  void setFontVariantCaps(const String& v);
  String textRendering() const { return state_.current().textRendering; }
  void setTextRendering(const String& v);

  // --- images and pixels (§4.12.5.1.7, §4.12.5.1.14) ---
  void drawImage(const CanvasImageSource&, double dx, double dy, ExceptionState&);
  void drawImage(const CanvasImageSource&, double dx, double dy, double dw, double dh, ExceptionState&);
  void drawImage(const CanvasImageSource&, double sx, double sy, double sw, double sh, double dx, double dy, double dw, double dh,
                 ExceptionState&);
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
  String lineCap() const { return state_.current().lineCap; }
  void setLineCap(const String& v);
  String lineJoin() const { return state_.current().lineJoin; }
  void setLineJoin(const String& v);
  double miterLimit() const { return state_.current().miterLimit; }
  void setMiterLimit(double v);
  void setLineDash(const std::vector<double>& segments);
  std::vector<double> getLineDash() const { return state_.current().lineDash; }
  double lineDashOffset() const { return state_.current().lineDashOffset; }
  void setLineDashOffset(double v);

  int backingWidth() const { return width_; }
  int backingHeight() const { return height_; }

 protected:
  BaseRenderingContext2D(int width, int height, bool alpha);
  // The pixels changed (the context bumps its content version).
  virtual void contentDidChange() = 0;
  // The canvas element's computed `color`, for `currentcolor`.
  virtual gfx::Color currentColor() const { return gfx::Color::black(); }
  // New transparent pixels (opaque black when alpha is false) and the initial drawing state; also used by resize().
  void resizeBacking(int width, int height);
  // Transparent black again with the drawing state kept (OffscreenCanvas.transferToImageBitmap).
  void clearPixels();
  RefPtr<const gfx::Bitmap> currentBitmap() const;
  bool hasAlpha() const { return hasAlpha_; }

 private:
  bool ready() const { return ext_ != nullptr; }
  gfx::Paint paintFor(const FillStrokeStyle& style, gfx::Color color) const;
  gfx::StrokeStyle strokeStyleFromState() const;
  void fillPath(const gfx::Path&, const String& fillRule);
  void strokeGfxPath(const gfx::Path&);
  void clipPath(const gfx::Path&, const String& fillRule);
  bool pointInPath(const gfx::Path&, double x, double y, const String& fillRule);
  void setStyle(FillStrokeStyle& style, gfx::Color& color, FillStrokeStyle value);
  void drawImageImpl(const CanvasImageSource&, std::optional<gfx::Rect> source, gfx::Point destOrigin, std::optional<gfx::Size> destSize,
                     ExceptionState&);
  void markDirty();

  int width_ = 0, height_ = 0;
  bool hasAlpha_ = true;
  bool originClean_ = true;
  unsigned layerDepth_ = 0;
  CanvasState state_;
  std::unique_ptr<::Canvas> backing_;
  std::unique_ptr<gfx::ExtCanvas> ext_;
  mutable RefPtr<gfx::Bitmap> cache_;
  mutable bool cacheValid_ = false;
};

}  // namespace web::canvas2d
