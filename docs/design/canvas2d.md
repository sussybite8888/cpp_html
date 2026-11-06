# canvas2d module design

Namespace `web::canvas2d`, library `web_canvas2d`, depends on base, dom, html, css, style, gfx, fonts. Implements the
HTML Canvas 2D API (HTML §4.12.5): `CanvasRenderingContext2D`, `OffscreenCanvas` and
`OffscreenCanvasRenderingContext2D`, `Path2D`, `CanvasGradient`, `CanvasPattern`, `ImageData`, `TextMetrics`,
`ImageBitmap` + `createImageBitmap`, and `ImageBitmapRenderingContext`. All drawing goes through `gfx::ExtCanvas` onto
a cpp_canvas virtual canvas owned by the context, so semantics match the spec on both backends (capabilities §11.10:
the native cpp_canvas API lacks gradients, patterns, shadows, compositing, filters, `getTransform`, proper `arcTo`,
`strokeText`, `isPointInStroke`, per-corner `roundRect`; all are implemented here or in ExtCanvas). Main thread only.

## 1. Files and types

```
src/canvas2d/
  registration.cpp                 registerCanvasContexts(): html::registerCanvasContextFactory("2d", ...),
                                   ("bitmaprenderer", ...); "webgl"/"webgl2"/"webgpu" return null
  canvas_rendering_context_2d.h/.cpp  CanvasRenderingContext2D (html::CanvasRenderingContext subclass)
  canvas_2d_base.h/.cpp            BaseRenderingContext2D shared with OffscreenCanvasRenderingContext2D
  canvas_state.h/.cpp              CanvasState (the drawing state stack)
  canvas_path.h/.cpp               CanvasPath mixin implementation on gfx::Path (spec-correct arcTo, ellipse, roundRect radii)
  path2d.h/.cpp                    Path2D (constructor from Path2D or SVG path string, addPath with DOMMatrix2DInit)
  canvas_gradient.h/.cpp, canvas_pattern.h/.cpp, image_data.h/.cpp, text_metrics.h/.cpp
  canvas_text.h/.cpp               font parsing (CSS font shorthand), text layout via fonts::shape, drawing as glyphs
  canvas_image_source.h/.cpp       resolution of CanvasImageSource (img, svg image, canvas, ImageBitmap, OffscreenCanvas, video poster)
  offscreen_canvas.h/.cpp          OffscreenCanvas, OffscreenCanvasRenderingContext2D, transferToImageBitmap, convertToBlob
  image_bitmap.h/.cpp              ImageBitmap, createImageBitmap options (crop, resize, flip, premultiply, colorSpaceConversion)
  bitmap_renderer.h/.cpp           ImageBitmapRenderingContext
  manifests/*.json
```

```cpp
class CanvasRenderingContext2D final : public html::CanvasRenderingContext, public BaseRenderingContext2D {
 public:
  static RefPtr<CanvasRenderingContext2D> create(html::HTMLCanvasElement&, const CanvasRenderingContext2DSettings&);
  html::HTMLCanvasElement& canvas() const;
  // html::CanvasRenderingContext
  RefPtr<const gfx::Bitmap> bitmap() const override;       // current pixels (straight alpha), cached until dirty
  void resize(int width, int height) override;             // canvas width/height change: reset state and pixels
  bool isOpaque() const override;                          // alpha: false
  String contextType() const override;                     // "2d"
};
class BaseRenderingContext2D {      // everything in the IDL mixins
 public:
  // state
  void save(); void restore(); void reset(); bool isContextLost() const;
  // transforms
  void scale(double, double); void rotate(double); void translate(double, double);
  void transform(double a, double b, double c, double d, double e, double f);
  void setTransform(double, double, double, double, double, double); void setTransform(const DOMMatrix2DInit&, ExceptionState&);
  RefPtr<dom::DOMMatrix> getTransform() const; void resetTransform();
  // compositing, smoothing, styles, shadows, filters
  double globalAlpha() const; void setGlobalAlpha(double);
  String globalCompositeOperation() const; void setGlobalCompositeOperation(const String&);   // all 26 modes via ExtCanvas
  bool imageSmoothingEnabled() const; void setImageSmoothingEnabled(bool); String imageSmoothingQuality() const; ...
  FillStrokeStyle fillStyle() const; void setFillStyle(FillStrokeStyle);   // String | CanvasGradient | CanvasPattern
  FillStrokeStyle strokeStyle() const; void setStrokeStyle(FillStrokeStyle);
  RefPtr<CanvasGradient> createLinearGradient(double, double, double, double);
  RefPtr<CanvasGradient> createRadialGradient(double, double, double, double, double, double, ExceptionState&);
  RefPtr<CanvasGradient> createConicGradient(double startAngle, double x, double y);
  RefPtr<CanvasPattern> createPattern(CanvasImageSource, const String& repetition, ExceptionState&);
  double shadowOffsetX() const; ... String shadowColor() const; void setShadowColor(const String&);
  String filter() const; void setFilter(const String&);    // CSS filter functions (url() -> none)
  // rects, paths, drawing
  void clearRect(double, double, double, double); void fillRect(...); void strokeRect(...);
  void beginPath(); void fill(const String& rule); void fill(Path2D&, const String& rule); void stroke(); void stroke(Path2D&);
  void clip(const String& rule); void clip(Path2D&, const String& rule);
  bool isPointInPath(double x, double y, const String& rule); bool isPointInPath(Path2D&, double, double, const String&);
  bool isPointInStroke(double, double); bool isPointInStroke(Path2D&, double, double);
  void drawFocusIfNeeded(dom::Element&); void drawFocusIfNeeded(Path2D&, dom::Element&);
  // text
  void fillText(const String&, double x, double y, std::optional<double> maxWidth);
  void strokeText(const String&, double x, double y, std::optional<double> maxWidth);
  RefPtr<TextMetrics> measureText(const String&);
  String font() const; void setFont(const String&);   // CSS font shorthand; resolves relative to the canvas element style
  String textAlign() const; String textBaseline() const; String direction() const; String letterSpacing() const;
  String wordSpacing() const; String fontKerning() const; String fontStretch() const; String fontVariantCaps() const;
  String textRendering() const; /* setters likewise */
  // images and pixels
  void drawImage(CanvasImageSource, double dx, double dy, ExceptionState&);    // + 5- and 9-argument forms
  RefPtr<ImageData> createImageData(int sw, int sh, const ImageDataSettings&, ExceptionState&);
  RefPtr<ImageData> getImageData(int sx, int sy, int sw, int sh, const ImageDataSettings&, ExceptionState&);
  void putImageData(ImageData&, int dx, int dy, ExceptionState&);   // + dirty-rect form; replaces pixels
  // line styles and CanvasPath mixin
  double lineWidth() const; String lineCap() const; String lineJoin() const; double miterLimit() const;
  void setLineDash(const std::vector<double>&); std::vector<double> getLineDash() const; double lineDashOffset() const;
  void closePath(); void moveTo(double, double); void lineTo(double, double); void quadraticCurveTo(...);
  void bezierCurveTo(...); void arcTo(double, double, double, double, double radius, ExceptionState&);
  void rect(...); void roundRect(double x, double y, double w, double h, RoundRectRadii, ExceptionState&);
  void arc(..., bool anticlockwise, ExceptionState&); void ellipse(..., ExceptionState&);
  // layers (Canvas 2D layers proposal, shipped in Chrome): beginLayer(options), endLayer()
};
```

## 2. Rendering model

- Backing store: a cpp_canvas virtual `Canvas` of the canvas's width x height (default 300x150) wrapped in a
  `gfx::ExtCanvas`; initial pixels transparent black.
- Every drawing operation: build the shape as `gfx::Path` in user space (the current transform is applied by
  ExtCanvas), compute the paint (`gfx::Paint` from fillStyle: solid color parsed with `css::parseColor` against the
  canvas element's `color` for `currentcolor`; `CanvasGradient` -> `gfx::Gradient` in user space; `CanvasPattern` ->
  image paint with repetition and pattern transform), then: if shadows are visible (non-transparent color and non-zero
  blur/offset) draw the shadow via `drawPathShadow`; if `globalCompositeOperation` is not `source-over` or `filter` is
  not `none`, draw into an ExtCanvas layer and composite with `LayerOptions{blend, filters}` (spec: the shape is
  rendered to a transparent bitmap, then composited); otherwise draw directly.
- `clip()` intersects the current clip with the path (AA); `save/restore` restore it.
- `arcTo` and `roundRect` are computed in `canvas_path.cpp` (never cpp_canvas's broken `arcTo`, capabilities §9);
  `strokeText` strokes real glyph outlines; `isPointInStroke` uses `gfx::Path` stroke outline hit testing.
- `getImageData` reads through `ExtCanvas::readPixels` (straight alpha, converted to the ImageData's
  premultiplication-free RGBA), `putImageData` replaces pixels with `writePixels` (ignores transform, clip, alpha and
  composite as specified).
- Text: `font` parsed with the css module's font shorthand parser, resolved with `style::FontBuilder` relative to the
  canvas element's computed style (or 10px sans-serif default; OffscreenCanvas without an element uses the default
  font context) into a `fonts::FontDescription`, on which `fontKerning` (-> `kerning`), `fontVariantCaps` (->
  `FontVariantCaps`), `fontStretch` (-> `width`) and `textRendering` are set; `letterSpacing`/`wordSpacing` are
  applied after shaping. Shaping options come only from `fonts::shapeOptionsFor(description, script, direction,
  GlyphOrientation::Horizontal)` (the same mapping layout uses), shaped with `fonts::shape` (bidi via `direction`),
  positioned per `textAlign`/`textBaseline` using
  font metrics (`fontBoundingBox*`, `actualBoundingBox*`, `emHeight*`, `hangingBaseline`, `alphabeticBaseline`,
  `ideographicBaseline` in TextMetrics), `maxWidth` scaling horizontally, `letterSpacing`/`wordSpacing` applied after
  shaping, drawn as glyph paths through `ExtCanvas::drawGlyphs`.
- The page painter draws the canvas element by asking the context for `bitmap()` (cached `gfx::Bitmap`, refreshed
  only when the canvas is dirty) and emitting `DrawCanvasBitmap` with `image-rendering`/`object-fit` handling.
- `toDataURL`/`toBlob` (in html's HTMLCanvasElement) encode `bitmap()` with codec PNG (JPEG via codec-jpeg encoder when
  requested and available, else PNG), origin-clean tracking (tainted by cross-origin images -> SecurityError).

## As built (w3-followups)

`canvas2d::registerCanvasContexts()` (`canvas2d/registration.h`) is the entry point, called by `browser::initializeEngine`.
`CanvasRenderingContext2D::create` takes an optional `gfx::IntSize` (default 300x150).
