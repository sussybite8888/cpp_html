// ExtCanvas: everything the engine paints with, layered on cpp_canvas.
//
// cpp_canvas (read-only dependency at ../cpp_canvas) provides an affine 2D
// context with solid fills/strokes, coverage-mask clipping, virtual canvases,
// drawCanvas (source-over, honours globalAlpha and clip), getImageData and
// putImageData. Its native backend has NO gradients, patterns, shadows
// (setShadow is a no-op), blend modes, filters, image smoothing control,
// 3D transforms, or text shaping (fillText uses its own glyf-only loader).
// See docs/cpp_canvas_capabilities.md for the verified behaviour matrix.
//
// ExtCanvas supplies the missing pieces using only cpp_canvas's public API,
// so the same code runs natively and under emscripten:
//
//  * Paint sources: solid, gradient, image/pattern. For a non-solid paint the
//    shape's exact-area coverage mask is rasterised on the CPU (path.cpp; with
//    exact coverage off, a white fill in a scratch virtual canvas gives
//    cpp_canvas's five-sub-scanline mask), the paint is evaluated per pixel
//    into a Bitmap masked by that coverage, written into a virtual canvas with
//    putImageData, and composited with drawCanvas (which applies the current
//    clip and alpha). Opaque pixels at full alpha on an unclipped target are
//    written with putImageData directly (the same result without the extra
//    surface and blit).
//  * Images: drawBitmap resamples into a scratch bitmap in device space
//    (ImageSampling: nearest, bilinear or high quality per image-rendering)
//    and composites the same way.
//  * Blur/shadows: box-blur x3 (Gaussian approximation, radius from CSS
//    blur sigma) of the shape mask tinted with the shadow color.
//  * Blend modes and backdrop access: destination pixels read with
//    getImageData, blended in software, written back as a replace: clearRect
//    with no clip active (and an identity transform) followed by putImageData
//    into the cleared area (capabilities §4.10; putImageData on the native
//    backend source-over blends, so it only replaces over cleared pixels).
//  * Layers: beginLayer renders subsequent drawing into a fresh virtual canvas
//    of the layer's device bounds; endLayer composites it with opacity, blend
//    mode, filter chain, clip path/mask, and either an affine transform
//    (drawCanvas) or a projective warp for 3D transforms with perspective.
//  * Glyphs: drawGlyphs rasterises each outline once per (font id, glyph, scale,
//    quarter-pixel x phase) with exact-area coverage into a cached 8-bit mask,
//    accumulates the masks of a run, tints them and composites at an integer
//    position; the batched Path2D fill is the fallback (rotation, huge glyphs,
//    exact coverage off).
//
// Coordinates are device pixels; the painter applies the device scale factor
// and scroll offsets before calling. State is a stack like Canvas 2D.
//
// Threading: main thread only. ExtCanvas owns scratch surfaces and reuses
// them; one ExtCanvas per output surface.
#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gfx/bitmap.h"
#include "gfx/color.h"
#include "gfx/geometry.h"
#include "gfx/gradient.h"
#include "gfx/matrix.h"
#include "gfx/path.h"

class Canvas;  // cpp_canvas

namespace web::gfx {

enum class BlendMode : uint8_t {
  Normal, Multiply, Screen, Overlay, Darken, Lighten, ColorDodge, ColorBurn, HardLight, SoftLight,
  Difference, Exclusion, Hue, Saturation, Color, Luminosity, PlusLighter,
  // Porter-Duff operators used by canvas globalCompositeOperation and masks
  SourceOver, SourceIn, SourceOut, SourceAtop, DestinationOver, DestinationIn, DestinationOut,
  DestinationAtop, Lighter, Copy, Xor
};

// How a blur treats pixels beyond the bitmap edge. `filter: blur()` reads
// transparent black (None); `backdrop-filter: blur()` mirrors the edge pixels
// as Chrome does (Mirror); Duplicate and Wrap serve SVG feGaussianBlur.
enum class EdgeMode : uint8_t { None, Duplicate, Mirror, Wrap };

// A filter implemented outside gfx: svg implements it for a `<filter>`
// element so CSS `filter: blur(2px) url(#f) sepia(1)` is one chain and gfx
// never depends on svg.
class BitmapFilter {
 public:
  virtual ~BitmapFilter() = default;
  // `referenceBoxDevice` is the element's reference box in device pixels, `dsf`
  // the device scale factor. Returns the filtered bitmap (same size as `source`
  // unless the filter region says otherwise), or null to leave the source
  // unchanged.
  virtual RefPtr<Bitmap> apply(const Bitmap& source, const Rect& referenceBoxDevice, float dsf) const = 0;
};

// A filter function with resolved values (CSS Filter Effects §9 / canvas filter).
struct FilterOp {
  enum class Kind : uint8_t {
    Blur, Brightness, Contrast, DropShadow, Grayscale, HueRotate, Invert, Opacity, Saturate, Sepia,
    Reference  // `url(#id)`: calls `reference->apply`
  };
  Kind kind;
  float amount = 0;       // number or radians for hue-rotate, sigma px for blur
  Point offset;           // drop-shadow
  Color color;            // drop-shadow
  EdgeMode edge = EdgeMode::None;                     // blur
  std::shared_ptr<const BitmapFilter> reference;      // Kind::Reference
};
using FilterChain = std::vector<FilterOp>;

// A paint source for fills and strokes.
struct Paint {
  enum class Kind : uint8_t { Solid, Gradient, Image };
  Kind kind = Kind::Solid;
  Color color = Color::black();
  std::shared_ptr<const Gradient> gradient;
  RefPtr<Bitmap> image;            // pattern tile
  AffineTransform imageTransform;  // tile space -> device
  bool repeatX = true, repeatY = true;
  bool smooth = true;
  static Paint solid(Color c) {
    Paint p;
    p.color = c;
    return p;
  }
};

struct Shadow {
  Color color;
  Point offset;
  float blurSigma = 0;  // CSS blur radius / 2
  float spread = 0;
  bool inset = false;
};

struct LayerOptions {
  float opacity = 1;
  BlendMode blend = BlendMode::Normal;
  FilterChain filters;
  FilterChain backdropFilters;
  std::optional<Path> clipPath;      // device space
  FillRule clipRule = FillRule::NonZero;
  RefPtr<Bitmap> mask;               // luminance/alpha mask already rasterized to layer bounds
  bool maskIsLuminance = false;
  std::optional<Transform> transform;  // applied when compositing (3D allowed)
  IntRect bounds;                    // device bounds of the layer content
  bool isolate = false;
};

class ExtCanvas {
 public:
  // Wraps a cpp_canvas Canvas the caller owns (window surface or offscreen).
  explicit ExtCanvas(::Canvas& target);
  ~ExtCanvas();
  ExtCanvas(const ExtCanvas&) = delete;
  ExtCanvas& operator=(const ExtCanvas&) = delete;

  ::Canvas& target() { return *target_; }
  int width() const;
  int height() const;

  // --- state ---------------------------------------------------------------------
  void save();
  void restore();
  void setTransform(const AffineTransform& t);  // absolute, device space
  void concatTransform(const AffineTransform& t);
  const AffineTransform& transform() const;
  void clipRect(const Rect& r);                   // in current user space
  void clipPath(const Path& p, FillRule rule = FillRule::NonZero);
  void clipRoundedRect(const RoundedRect& r);
  void clipOutRoundedRect(const RoundedRect& r);  // inverse clip (for outlines/shadows)
  IntRect clipBounds() const;                     // device-space bounds of the current clip
  void setGlobalAlpha(float a);
  float globalAlpha() const;

  // --- drawing -------------------------------------------------------------------
  void clear(Color c);
  void fillRect(const Rect& r, const Paint& paint);
  void fillRect(const Rect& r, Color c) { fillRect(r, Paint::solid(c)); }
  void fillRoundedRect(const RoundedRect& r, const Paint& paint);
  void fillPath(const Path& p, const Paint& paint, FillRule rule = FillRule::NonZero);
  void strokePath(const Path& p, const Paint& paint, const StrokeStyle& style);
  void strokeRect(const Rect& r, Color c, float width);
  // Draws `src` sub-rectangle of the bitmap into `dest` (user space).
  void drawBitmap(const Bitmap& bitmap, const Rect& dest, const Rect& src,
                  ImageSampling sampling = ImageSampling::HighQuality, float opacity = 1,
                  BlendMode blend = BlendMode::Normal);
  void drawBitmap(const Bitmap& bitmap, Point at) {
    drawBitmap(bitmap, Rect(at, Size(static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height()))),
               Rect(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height())));
  }
  // Projective warp of a bitmap by a 4x4 transform (3D transforms with
  // perspective); `transform` maps bitmap pixel space to device space.
  void drawBitmapProjective(const Bitmap& bitmap, const Transform& transform, float opacity = 1,
                            ImageSampling sampling = ImageSampling::HighQuality);
  // Glyph outlines already positioned in user space (fonts module supplies
  // paths per glyph; positions are pen positions). Batched into one fill.
  struct GlyphDraw {
    const Path* outline;  // in font units scaled to px, origin at baseline
    Point position;
    // Optional cache identity: fonts::Font::uniqueId() (a font object is one face at one size and synthesis) and the
    // glyph id. When fontId is 0 the mask cache keys on a hash of the outline instead (slower, same result).
    uint64_t fontId = 0;
    uint32_t glyphId = 0;
  };
  void drawGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint);
  void strokeGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint, const StrokeStyle& style);
  // Color glyphs (sbix/COLR bitmaps) are drawn with drawBitmap.

  // --- raster options (RasterOptions in paint/raster.h forwards these) --------------------------------------------
  // Exact-area coverage for glyphs and for paths of up to kExactSolidMaxArea device pixels (every non-solid paint
  // always uses it). Off falls back to cpp_canvas's scan converter (five vertical sub-scanlines); default on.
  void setExactCoverage(bool on);
  bool exactCoverage() const;
  // Translation invariance (the interactive window's compositor tiles): a shape moved by whole device pixels, or shown in
  // part by a smaller canvas, rasterizes to exactly the same pixels moved. Large solid paths and strokes then go through
  // cpp_canvas in cells anchored at the shape's own whole device pixel instead of straight to the target (float device
  // coordinates of different magnitudes round differently). Off by default: headless output stays as it was.
  void setTranslationInvariant(bool on);
  // The text contrast hook: glyph coverage c (0..1) becomes c^(1/gamma) before tinting. 1 is the identity (plain outline
  // coverage). Chrome's macOS text (CoreText smoothing) is heavier than the exact outline coverage: its stems are
  // thicker by about 0.004 em per side, and midtone edge coverage is lifted. kChromeTextGamma and
  // kChromeTextEmboldenPerEm, used together, minimise the difference to Chrome for Helvetica at 13, 16 and 32 px
  // (tests/probes/gfx-raster-core/text.ref.png); Chrome additionally hints glyph heights vertically on that platform,
  // which neither reproduces (see the package report). The ink sum is 0.86-0.9 of Chrome's with the plain outline, 0.94-0.98
  // with both.
  void setTextContrast(float gamma);
  static constexpr float kChromeTextGamma = 1.1f;
  // Stem thickening of glyph masks in device pixels (0 = the plain outline coverage): the coverage gradient scaled by
  // this many pixels is added, which moves every edge outward by that distance. Callers use
  // kChromeTextEmboldenPerEm * the font size in device pixels.
  void setTextEmbolden(float devicePx);
  static constexpr float kChromeTextEmboldenPerEm = 0.004f;
  // Draws `bitmap` repeated over `area`: tile `tile` (user space, its origin is the pattern origin) repeats with `spacing`
  // between tiles, clipped to `area`.
  void drawBitmapTiled(const Bitmap& bitmap, const Rect& tile, const Rect& area, Size spacing = Size(),
                       ImageSampling sampling = ImageSampling::HighQuality);
  // Drops the process-wide caches (resampled images, glyph masks). Tests and memory-pressure handling call it.
  static void clearCaches();
  static constexpr int kExactSolidMaxArea = 1 << 18;

  // --- effects -------------------------------------------------------------------
  // Box shadow for a rounded rect (CSS Backgrounds §7). Handles inset.
  void drawBoxShadow(const RoundedRect& box, const Shadow& shadow);
  // Shadow of an arbitrary path (text-shadow, drop-shadow()).
  void drawPathShadow(const Path& p, const Shadow& shadow, FillRule rule = FillRule::NonZero);
  // Blurs a bitmap in place (Gaussian approximation; sigma in px).
  static void blur(Bitmap& bitmap, float sigma, EdgeMode edge = EdgeMode::None);
  static void applyFilters(Bitmap& bitmap, const FilterChain& filters);
  // Software blend of src onto dst (both straight alpha); used by layers and tests.
  static Color blendPixel(Color src, Color dst, BlendMode mode);

  // --- layers --------------------------------------------------------------------
  // Begins an offscreen layer covering `options.bounds` (device px). Drawing
  // until the matching endLayer goes to the layer; endLayer composites it.
  void beginLayer(const LayerOptions& options);
  void endLayer();
  int layerDepth() const;

  // --- pixels --------------------------------------------------------------------
  RefPtr<Bitmap> readPixels(const IntRect& r) const;
  // Replaces pixels (no blending), respecting nothing but bounds: clearRect
  // with no clip active + putImageData (capabilities §4.10).
  void writePixels(const Bitmap& bitmap, IntPoint at);
  // Scratch surfaces, reused across calls.
  ::Canvas& scratchCanvas(int width, int height);

 private:
  struct Impl;
  struct Extra;
  std::unique_ptr<Impl> impl_;
  std::unique_ptr<Extra> extra_;
  ::Canvas* target_;

  // Internals shared by canvas_ext.cpp and ext/*.cpp.
  // Composites straight-alpha RGBA at an integer device position through the clip and globalAlpha (putImageData into
  // a pooled virtual canvas, then drawCanvas, which cpp_canvas does exactly for identity transforms at integer offsets).
  void compositeDevice(const Bitmap& rgba, IntPoint at, float opacity = 1);
  // Fills `mask` with `paint` (solid, gradient, image pattern), then compositeDevice.
  void fillCoverage(const CoverageMask& mask, const Paint& paint);
  // Source-over of `rgba` with a blend mode: reads the backdrop, blends in software (blendPixel), writes it back.
  void blendDevice(const Bitmap& rgba, IntPoint at, BlendMode mode, float opacity);
  void fillDeviceRect(const Rect& deviceRect, const Paint& paint);
  void clipNothing();
  int acquireScratch(int width, int height);
  ::Canvas& scratchAt(int slot);
  void releaseScratch(int slot);
  // Coverage of `draw` (a cpp_canvas fill or stroke in the shape's device space, `t`), made by drawing it white into scratch
  // canvases, over the visible part `vis` of the shape's device bounds `local` (user space), then filled with `paint`.
  void fillScratchCoverage(const Rect& local, const AffineTransform& t, const IntRect& vis, const std::function<void(::Canvas&)>& draw,
                           const Paint& paint);
  bool glyphsAsMasks(const std::vector<GlyphDraw>& glyphs, const Paint& paint);
};

// Shared per-canvas state beyond Impl (which also serves the layer code): options and the scratch canvas pool.
struct ExtCanvas::Extra {
  bool exact = true;
  bool invariant = false;
  float textGamma = 1;
  float embolden = 0;
  std::array<uint8_t, 256> contrast;
  struct Slot {
    std::shared_ptr<::Canvas> canvas;  // shared_ptr: ::Canvas is incomplete in this header
    bool busy = false;
    uint64_t lastUse = 0;
  };
  std::vector<Slot> pool;
  uint64_t tick = 0;
  Bytes pixelPool;  // reusable pixel buffer for fillCoverage
  // Number of clip() calls applied to the current target since the last save() level, for the direct-write fast path
  // of compositeDevice (an unclipped target accepts putImageData as an exact source-over of opaque pixels).
  int clipCount = 0;
  std::vector<int> clipStack;
  int publicHold[2] = {-1, -1};
  int publicNext = 0;
  Extra() {
    for (int i = 0; i < 256; ++i) contrast[i] = static_cast<uint8_t>(i);
  }
};

}  // namespace web::gfx
