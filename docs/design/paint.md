# paint module design (and the gfx::ExtCanvas backend)

Namespace `web::paint`, library `web_paint`, depends on base, layout, gfx, fonts, codec (style, dom through layout).
Implements CSS 2.1 Appendix E painting order, stacking contexts, Backgrounds and Borders 3/4, Images 3/4 painting,
Text Decoration 3/4 painting, Masking 1, Compositing and Blending 1, Filter Effects 1/2, Transforms 1/2 rendering,
Overflow clipping and scroll offsets, `::selection`/highlight painting, form control appearance (macOS), iframe
embedding, and hit testing (CSSOM View `elementFromPoint` family). Main thread only.

The model is Blink's: a **PaintLayer tree** decides stacking order, **property trees** (transform, clip, effect,
scroll) decide effects and clips, and **fragments** supply geometry through the layout geometry mapper. Painting the
fragment tree directly would be wrong: an absolutely or fixed positioned box's fragment is a child of its containing
block's fragment, not of its DOM ancestor's, so an ancestor's opacity/filter/blend/mask/clip-path that is not its
containing block would not apply to it, and overflow clips would follow fragment nesting instead of the
containing-block chain.

## 1. Files

```
src/paint/
  display_list.h/.cpp        DisplayItem variants, DisplayList, DisplayListBuilder, LayerParams
  raster.h/.cpp              rasterize(DisplayList, ExtCanvas, RasterOptions)
  paint_context.h            PaintContext, PaintPhase, PropertyTreeState
  paint_layer.h/.cpp         PaintLayer, PaintLayerTree (built in pre-paint from the box tree)
  property_trees.h/.cpp      TransformNode, ClipNode, EffectNode, ScrollNode, PropertyTrees, PaintPropertyTreeBuilder
  painter.h/.cpp             paintDocument entry, layer-tree traversal, phases
  painters.h                 BoxPainter, TextPainter, ReplacedPainter, FormControlPainter, ScrollPainter declarations
  stacking/*.h/.cpp          z-order lists, Appendix E phase driver
  effects/*.h/.cpp           opacity, filter, backdrop-filter, blend, isolation, mask, mask-border, clip-path,
                             -webkit-box-reflect -> EffectNode -> LayerParams
  scroll/*.h/.cpp            scroll container clips and offsets, sticky offsets, fixed positioning (ScrollNode)
  box/*.h/.cpp               backgrounds (all layers), borders (all styles, radii, corner-shape, border-image),
                             box-shadow, outline, column rules, collapsed table borders
  text/*.h/.cpp              text fragments: glyph runs, decorations, emphasis, shadows, selection, caret, stroke
  replaced/*.h/.cpp          images (object-fit/position, image-rendering), canvas, video poster, iframe, embed
  forms/*.h/.cpp             native-appearance form controls (macOS)
  hit_test/*.h/.cpp          hitTest, elementFromPoint, elementsFromPoint, caretPositionFromPoint
  foreign_paint.h            ForeignPainter interface + registration (SVG painting and hit testing)
  manifests/*.json           bindings for Document/ShadowRoot elementFromPoint family
```

`paint_layer.h`, `property_trees.h`, `painter.h`, `paint_context.h`, `display_list.h`, `raster.h`, `stacking/`,
`effects/`, `scroll/` are paint-core's; `painters.h` is declared in wave 0 and each painter's body belongs to the
package owning its directory.

## 2. Display list

```cpp
enum class DisplayItemType : uint8_t { Save, Restore, Transform, ClipRect, ClipRoundedRect, ClipPath, ClipOutRoundedRect,
  BeginLayer, EndLayer, FillRect, FillRoundedRect, FillPath, StrokePath, DrawBorder, DrawImage, DrawImageTiled,
  DrawGlyphs, DrawBoxShadow, DrawPathShadow, DrawChildFrame, DrawCanvasBitmap, DrawCaret, DrawFocusRing };

using gfx::ImageSampling;   // { Nearest, Bilinear, HighQuality }: image-rendering pixelated/crisp-edges -> Nearest,
                            // auto/smooth -> HighQuality (Chrome's medium filter quality), canvas smoothing -> Bilinear
struct PropertyTreeState { uint32_t transform = 0, clip = 0, effect = 0; };   // node ids in PropertyTrees
struct BorderEdge { gfx::Color color; css::Keyword style; float width; bool isPresent() const; };
struct DrawGlyphsItem { std::vector<gfx::ExtCanvas::GlyphDraw> glyphs; RefPtr<const fonts::Font> font; gfx::Paint paint;
                        std::optional<gfx::StrokeStyle> stroke; bool colorGlyphs; bool invisible /* font block period */; };
struct DrawBorderItem { gfx::RoundedRect outer, inner; std::array<BorderEdge, 4> edges; };  // top, right, bottom, left
struct DrawImageItem { RefPtr<const gfx::Image> image; gfx::Rect dest, src; ImageSampling sampling; float opacity;
                       double animationTime; };
struct DrawImageTiledItem { RefPtr<const gfx::Image> image; gfx::Rect tile, area; gfx::Size spacing; ImageSampling sampling; };
struct DrawBoxShadowItem { gfx::RoundedRect box; gfx::Shadow shadow; bool inset; gfx::RoundedRect clipOut; };
struct DrawPathShadowItem { gfx::Path path; gfx::Shadow shadow; };
struct DrawCaretItem { gfx::Rect rect; gfx::Color color; };
struct DrawFocusRingItem { std::vector<gfx::RoundedRect> rings; gfx::Color color; float width; };
struct DrawCanvasBitmapItem { RefPtr<const gfx::Bitmap> bitmap; gfx::Rect dest; ImageSampling sampling; };
struct DrawChildFrameItem { RefPtr<const DisplayList> list; gfx::Rect clip; gfx::Point offset; };
// Effects as recorded in the display list: CSS px, converted to device-space gfx::LayerOptions by rasterize().
struct LayerParams { float opacity = 1; gfx::BlendMode blend = gfx::BlendMode::SrcOver; bool isolate = false;
  gfx::FilterChain filters;            // CSS px lengths; FilterOp::Reference for url(#f)
  gfx::FilterChain backdropFilters;    // mirror edge mode for blur
  std::optional<gfx::Path> clipPath;   // CSS px
  RefPtr<const gfx::Bitmap> mask; gfx::Rect maskRect; bool luminanceMask = false;
  std::optional<gfx::Transform> transform3d;   // non-affine transforms and preserve-3d planes
  gfx::Rect bounds;                    // ink overflow of the layer's subtree intersected with the cull rect, CSS px
  std::optional<Reflection> reflection;        // -webkit-box-reflect: direction, offset, mask
};
using DisplayItem = std::variant<SaveItem, RestoreItem, TransformItem /* gfx::AffineTransform, 2D only */, ClipRectItem,
  ClipRoundedRectItem, ClipPathItem, ClipOutRoundedRectItem, BeginLayerItem /* LayerParams */, EndLayerItem,
  FillRectItem, FillRoundedRectItem, FillPathItem, StrokePathItem, DrawBorderItem, DrawImageItem, DrawImageTiledItem,
  DrawGlyphsItem, DrawBoxShadowItem, DrawPathShadowItem, DrawChildFrameItem, DrawCanvasBitmapItem, DrawCaretItem,
  DrawFocusRingItem>;
class DisplayList final : public RefCounted<DisplayList> {
 public:
  const std::vector<DisplayItem>& items() const; const std::vector<PropertyTreeState>& states() const;  // per item
  gfx::Rect bounds() const; size_t byteSize() const;
};
class DisplayListBuilder {
 public:
  void setState(PropertyTreeState);    // the property-tree state for the items that follow
  void save(); void restore(); void transform(const gfx::AffineTransform&);
  void clipRect(const gfx::Rect&); void clipRoundedRect(const gfx::RoundedRect&); void clipPath(gfx::Path, gfx::FillRule);
  void clipOutRoundedRect(const gfx::RoundedRect&);
  void beginLayer(LayerParams); void endLayer();
  void fillRect(const gfx::Rect&, const gfx::Paint&); void fillRoundedRect(const gfx::RoundedRect&, const gfx::Paint&);
  void fillPath(gfx::Path, gfx::FillRule, const gfx::Paint&); void strokePath(gfx::Path, const gfx::StrokeStyle&, const gfx::Paint&);
  void drawBorder(DrawBorderItem); void drawImage(DrawImageItem); void drawImageTiled(DrawImageTiledItem);
  void drawGlyphs(DrawGlyphsItem); void drawBoxShadow(DrawBoxShadowItem); void drawPathShadow(DrawPathShadowItem);
  void drawChildFrame(DrawChildFrameItem); void drawCanvasBitmap(DrawCanvasBitmapItem);
  void drawCaret(DrawCaretItem); void drawFocusRing(DrawFocusRingItem);
  RefPtr<const DisplayList> finish();
};
```

Coordinates are CSS px in the frame's document space; scroll offsets and transforms come from the property-tree state
of each item (the builder emits `Transform`/`Clip*` items when the state changes, so the raster interpreter stays a
simple stack machine). The builder culls draw items entirely outside the current conservative clip (maintained as a
device rect) and folds a group opacity into a single child item's alpha when the group contains exactly one
non-overlapping item.

## 3. Pre-paint and painting traversal

### 3.1 PaintLayer tree (`paint_layer.h`)

```cpp
class PaintLayer {
 public:
  const layout::LayoutBoxModelObject& layoutObject() const;
  PaintLayer* parent() const; const std::vector<PaintLayer*>& children() const;   // layout-tree order
  bool isStackingContext() const; bool isStacked() const;   // positioned or stacking context (participates in z-order)
  int zIndex() const;
  const std::vector<PaintLayer*>& negativeZOrderList() const;   // only on stacking contexts, stable by tree order
  const std::vector<PaintLayer*>& positiveZOrderList() const;   // z >= 1, then z = 0 / auto stacked descendants are
  const std::vector<PaintLayer*>& normalFlowAndZeroList() const;//   painted in tree order in phase (f)
  bool isSelfPaintingLayer() const; bool hasEffects() const; bool isScrollContainer() const;
  PropertyTreeState localState() const;       // after this layer's own transform/effect
  PropertyTreeState contentsState() const;    // plus its overflow clip and scroll translation (for descendants)
};
class PaintLayerTree {
 public:
  void update(const layout::LayoutView&);    // pre-paint; incremental when only paint dirty bits are set
  const PaintLayer& root() const;
  const PaintLayer* layerFor(const layout::LayoutObject&) const;   // nearest enclosing layer
};
```

A layer exists for: the root; every box that establishes a stacking context (ARCHITECTURE.md §10 triggers);
positioned boxes (relative, absolute, fixed, sticky) even with `z-index: auto`; scroll containers and `overflow:
hidden|clip` boxes; boxes with effects (opacity, filter, backdrop-filter, mix-blend-mode, mask, mask-border,
clip-path, `-webkit-box-reflect`, transforms). A layer's parent is the nearest ancestor layer in **layout-tree order**
(the flat tree), not the containing block: this is what makes `<div style=opacity:.5><div style=position:absolute>`
paint the abspos box inside the half-transparent group.

### 3.2 Property trees (`property_trees.h`)

```cpp
struct TransformNode { uint32_t parent; gfx::Transform matrix; gfx::PointF origin; bool flattensInheritedTransform;
  uint32_t renderingContextId /* preserve-3d */; bool backfaceHidden; uint32_t scrollNode /* scroll translation */; };
struct ClipNode { uint32_t parent; uint32_t transform; gfx::RoundedRect clipRect; std::optional<gfx::Path> clipPath; };
struct EffectNode { uint32_t parent; uint32_t transform; uint32_t outputClip; float opacity; gfx::BlendMode blend;
  gfx::FilterChain filters, backdropFilters; RefPtr<const gfx::Bitmap> mask; bool isolates; };
struct ScrollNode { uint32_t parent; const layout::ScrollableArea* area; gfx::Point offset; gfx::Rect containerRect,
  contentsRect; };
class PropertyTrees {
 public:
  const TransformNode& transform(uint32_t) const; const ClipNode& clip(uint32_t) const;
  const EffectNode& effect(uint32_t) const; const ScrollNode& scroll(uint32_t) const;
  gfx::Transform transformToAncestor(uint32_t node, uint32_t ancestor) const;
  gfx::Rect clipRectInTransformSpace(uint32_t clip, uint32_t transform) const;   // for culling and hit testing
};
class PaintPropertyTreeBuilder {
 public:
  void update(const layout::LayoutView&, PaintLayerTree&, PropertyTrees&);   // every frame in v1
};
```

Construction rules (Blink's PaintPropertyTreeBuilder): **effects follow DOM and layer ancestry** (an effect node's
parent is the effect node of the nearest ancestor layer in layout-tree order); **clips and scroll translations follow
the containing-block chain** (an abspos box escapes the overflow clip of a non-containing-block ancestor; a fixed box
escapes every scroll translation up to its containing block, the viewport unless an ancestor has a transform,
filter, `contain: paint|layout`, `will-change: transform`...). Transforms come from `layout::transformForBox`
(transform, translate, rotate, scale, offset-path, transform-box, transform-origin, the containing block's perspective,
zoom); scroll offsets from `layout::ScrollableArea`; sticky offsets from the positioned package's `StickyConstraints`;
anchor scroll adjustments from `AnchorScrollData`. Paint never recomputes any of these (layout.md §16).

**Rule:** stacking order and effects come from the PaintLayer tree and the effect tree; geometry comes from fragments
through the geometry mapper. Hit testing uses the same two trees.

### 3.3 Painting

```cpp
enum class PaintPhase : uint8_t { BlockBackground, Float, Foreground, Outline, SelfOutline, Mask, Overlay };
struct PaintOptions { gfx::Rect cullRect; bool paintSelection = true; bool paintCaret = true; bool paintFocusRings = true;
                      const dom::Range* selection = nullptr; double animationTime = 0; bool headless = true; };
class PaintContext {
 public:
  DisplayListBuilder& builder(); const PaintOptions& options() const; const PropertyTrees& trees() const;
  PaintPhase phase() const; PropertyTreeState state() const; void setState(PropertyTreeState);
  const gfx::Rect& cullRectInLocalSpace() const;     // for culling fragments
  const layout::LayoutView& view() const;
};
RefPtr<const DisplayList> paintDocument(const layout::LayoutView&, const PaintOptions&);
```

1. Root: the canvas background (root element's background propagated per CSS Backgrounds 3 §2.11.2, `<body>`
   background propagated to the root in HTML), then the root layer.
2. For each stacking-context layer, in CSS 2.1 Appendix E order: (a) own background and borders (`BoxPainter`,
   `PaintPhase::BlockBackground` of the layer's own box), (b) negative z-order layers, (c) in-flow, non-positioned,
   block-level descendants' backgrounds (`BlockBackground`), (d) floats (`Float`, each as a pseudo-stacking context),
   (e) inline content (`Foreground`: line boxes in order, text fragments, then decorations per CSS Text Decoration 4
   order: underline/overline below text, line-through above; atomic inlines (inline-block, inline-flex, replaced) as
   pseudo-stacking contexts), (f) z-index auto/0 stacked layers in tree order (`normalFlowAndZeroList`), (g) positive
   z-order layers, (h) outlines (`Outline` for the layer's descendants in a final outline phase, as Chrome paints
   outlines per stacking context after content; `SelfOutline` for the box itself), (i) masks (`Mask`) and overlay
   (scrollbars in interactive mode, `Overlay`), (j) top layer layers last, each with its `::backdrop`.
3. Effects: every layer with an EffectNode emits `BeginLayer(LayerParams)` / `EndLayer` around its painted content;
   a 2D affine TransformNode emits a `Transform` item; non-affine or `preserve-3d` content goes to a layer with
   `transform3d`. Bounds = ink overflow of the layer's subtree intersected with the cull rect.
4. Scroll containers and `overflow: hidden|clip`: the ClipNode (padding box rounded by inner border radii, with
   `overflow-clip-margin`) and ScrollNode translation apply to descendants whose containing-block chain passes
   through the container; sticky and fixed boxes use their own transform and scroll nodes.
5. Child frames: `DrawChildFrame` with the child frame's own display list (painted by the child Frame).

Within a layer, fragments are visited with `PhysicalOffset paintOffset` accumulated from
`LayoutBox::offsetInContainerFragment` (layout.md §2), and passed to the feature painters below.

## 4. Feature painters (`painters.h`)

```cpp
struct BoxPainter        { static void paint(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&); };
struct TextPainter       { static void paint(const layout::PhysicalTextFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&); };
struct InlineBoxPainter  { static void paint(const layout::PhysicalBoxFragment& /* InlineBox */, layout::PhysicalOffset, PaintPhase, PaintContext&); };
struct ReplacedPainter   { static void paint(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&); };
struct FormControlPainter{ static bool paint(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&);
                           /* false: appearance none, CSS painting applies */ };
struct ScrollPainter     { static void paintOverlay(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintContext&); };
```

- **BoxPainter** (`box/`): background layers (color, images, gradients via `gfx::Paint`), `background-clip`
  (border/padding/content/text box: text via the glyph path clip), `background-origin`, `background-size`
  (cover/contain/auto/lengths), `background-position` (edge offsets), `background-repeat` (repeat/space/round/
  no-repeat per axis), `background-attachment` (scroll/fixed/local), `background-blend-mode`; borders (all styles:
  solid, dashed, dotted with Chrome's dash/dot geometry, double, groove, ridge, inset, outset; per-side colors with
  diagonal joins; elliptical radii with the CSS radius-scaling rule; `corner-shape` through
  `gfx::RoundedRect::toPath`; collapsed table borders from layout's `TableFragmentData`); `border-image` 9-slice with
  `stretch/repeat/round/space` and `fill`; `mask-border` (same 9-slice geometry, rendered into the layer's mask);
  `box-shadow` outer/inset/spread/multiple (painted under/over the background per spec); `outline` (all styles,
  `outline-offset`, `auto` focus ring); **column rules** of multicol containers from layout's `ColumnRuleData` (filled
  by layout-multicol-fragmentation); `box-decoration-break: clone` (each fragment of a split inline or block painted
  with its own complete background, border and shadow); snapping: border box edges and border widths snapped to
  device pixels like Chrome to avoid AA seams.
- **TextPainter** (`text/`): one `DrawGlyphs` per text fragment and paint (exact-coverage glyph masks, §6), baseline
  snapped to device pixels, subpixel x; `color`, `-webkit-text-fill-color`, `-webkit-text-stroke`, `paint-order`;
  decorations (`text-decoration-line/style/color/thickness`, `text-underline-offset/position`,
  wavy/dotted/dashed/double, `text-decoration-skip-ink: auto`), emphasis marks, `text-shadow` (multiple, behind text),
  `::selection` (background + color), `::highlight()` and `::target-text`, spelling/grammar markers (none headless),
  caret (never painted in headless dumps, ARCHITECTURE.md §8.5), ellipsis glyphs, list marker symbols
  (disc/circle/square drawn as shapes like Chrome), color glyphs, synthetic bold (stroke) and italic (skew), transparent
  text while `FontList::isLoadingFallback` (font-display block period), and the optional coverage-contrast LUT
  (`RasterOptions::textContrastBoost`).
- **ReplacedPainter** (`replaced/`): `<img>`/`<picture>`/`<input type=image>`/CSS `content: url()` images with
  `object-fit`/`object-position`, `image-rendering` -> `ImageSampling`, `image-orientation`, broken image icon + alt
  text; `<canvas>` bitmaps (canvas2d contexts expose a `gfx::Bitmap`); `<video>` poster or transparent;
  `<iframe>`/`<frame>` child frames; `<embed>`/`<object>` fallbacks.
- **FormControlPainter** (`forms/`): `appearance: auto` controls with Chrome macOS (2020 refresh) geometry and colors:
  push buttons, text field borders, checkboxes/radios (checked, indeterminate, disabled), select menulist arrows,
  `appearance: base-select` pickers, range track/thumb, progress/meter bars, color well, search cancel button, spin
  buttons, date picker indicator, file selector button; `accent-color`; `appearance: none` falls back to CSS painting.
- **Effects** (paint-core, `effects/`): opacity, filter (incl. `url()` references through `FilterOp::Reference`),
  backdrop-filter, blend, isolation, clip-path shapes (incl. `shape()`), masks, `mask-border`, legacy `clip: rect()`
  (a ClipNode on absolutely positioned boxes), `-webkit-box-reflect` (a stacking context whose layer is drawn twice:
  normally and reflected with offset and optional mask), 3D transforms, backface visibility.
- **Scrollbars**: never painted headless (`--hide-scrollbars`); interactive mode paints macOS overlay scrollbars
  honouring `scrollbar-color` and `scrollbar-width` in the `Overlay` phase (browser-interactive-web).

**Blur rules per feature** (match Blink; gfx-effects-layers' Chrome pixel tests cover each at blur 1, 4, 20 and
60 px):

| Feature | Sigma | Blink reference |
|---|---|---|
| `box-shadow` blur radius r | r / 2 | `BlurRadiusToStdDev` (analytic rounded-rect blur in Skia; ours: mask + blur) |
| `text-shadow` blur radius r | r / 2 | `BlurRadiusToStdDev` via `DrawLooperBuilder` |
| `filter: drop-shadow(... r)` | r / 2 | `FilterOperation` drop-shadow -> `BlurRadiusToStdDev` |
| `filter: blur(L)`, `backdrop-filter: blur(L)` | L | `BlurFilterOperation` std deviation = L (backdrop: mirror edges) |
| canvas `shadowBlur` b | b / 2 | `SkBlurMask::ConvertRadiusToSigma`-equivalent canvas rule |

3-pass box blur approximates the Gaussian for sigma >= 2; below 2 a true separable Gaussian kernel is used.

## 5. Raster

```cpp
struct RasterOptions { float deviceScaleFactor = 1; gfx::IntRect damage;  /* empty = everything */
                       gfx::Color baseBackground = gfx::Color::white(); bool textContrastBoost = true;
                       bool exactCoverage = true; /* exact-area rasteriser for glyphs and small paths */ };
void rasterize(const DisplayList&, gfx::ExtCanvas&, const RasterOptions&);
```

Interprets items in order onto `ExtCanvas` (`save/restore`, transforms, clips, layers, draws), applying the DSF as the
base transform and converting each `LayerParams` (CSS px) to device-space `gfx::LayerOptions`; skips items outside the
damage rect (interactive repaint). Headless: one virtual canvas of (viewport x DSF) pixels cleared to transparent,
base background white painted first, PNG via `codec::encodePng(*extCanvas.readPixels(...))`.

## 6. gfx::ExtCanvas implementation map (src/gfx, owned by the gfx packages)

Wave 0 splits `src/gfx/canvas_ext.cpp` so the two gfx packages own disjoint files:

| File | Contents | Package |
|---|---|---|
| `gfx/canvas_ext.cpp` | state stack, transforms, clips (rect fast path by geometric culling, rounded/path clips via `clip(Path2D)`), solid fills/strokes, rounded rects with per-corner elliptical radii and corner shapes, `clear`, pixel read/write (replace = `clearRect` with no clip active + `putImageData`), scratch canvas pool | gfx-raster-core |
| `gfx/ext/paint_sources.cpp` | gradient and pattern rasterization into tight bitmaps (LUT linear, per-pixel radial/conic, repeating, premultiplied interpolation in the requested color space), compositing through clip + `drawCanvas` | gfx-raster-core |
| `gfx/ext/image_draw.cpp` | `drawBitmap(..., ImageSampling)` (CPU resample to device size: box/mip down, bilinear or bicubic up, nearest for pixelated, fractional offsets baked in, cache by (bitmap id, size, sampling)), tiled draws, `drawBitmapProjective` (inverse-mapped warp with AA edges) | gfx-raster-core |
| `gfx/ext/glyphs.cpp` | `drawGlyphs` / `strokeGlyphs`: **default** exact-area-coverage CPU rasteriser (accumulation buffer, signed-area method, about 400 lines) producing per-(font id, glyph, size, x subpixel phase of 1/4 px) alpha masks, cached; masks tinted and composited into a pooled scratch bitmap, `putImageData` into a transparent virtual canvas, `drawCanvas` at an integer position; the batched `Path2D` fill (5 vertical sub-scanlines, coverage steps of 0.2, capabilities §4.1) is the fallback; the same rasteriser fills small paths (border rings, rounded rects) when `exactCoverage` is set | gfx-raster-core |
| `gfx/ext/effects.cpp` | `blur` (3-pass box blur for sigma >= 2, separable Gaussian below; edge modes), `applyFilters` (all CSS filter functions, premultiplication-aware; `FilterOp::Reference` calls `BitmapFilter::apply`), `drawBoxShadow` / `drawPathShadow` (padded mask, blur, tint, even-odd exclusion clip, inset variant), shadow mask cache | gfx-effects-layers |
| `gfx/ext/layers.cpp` | `beginLayer` / `endLayer` (virtual canvas per layer sized to device bounds, opacity via globalAlpha, blend modes and backdrop filters via backdrop readback and CPU blend, masks, clip paths, reflections, 3D projective composite, isolation) | gfx-effects-layers |
| `gfx/ext/blend.cpp` | `blendPixel` for all separable and non-separable modes and Porter-Duff operators | gfx-effects-layers |

`gfx::CanvasCaps capsFor(::Canvas&)` records backend differences (capabilities §9); parity mode (CPU paths
everywhere) is the default, and each shortcut is opt-in per capability bit.

## 7. Hit testing (`hit_test/`)

```cpp
struct HitTestRequest { enum Flags : uint32_t { ReadOnly = 1, Active = 2, Move = 4, Release = 8, ListBased = 16,
  IgnorePointerEventsNone = 32, AllowChildFrameContent = 64, TextOffsets = 128 }; uint32_t flags = ReadOnly; };
struct HitTestResult {
  dom::Node* innerNode = nullptr; dom::Element* innerElement = nullptr;   // retargeted by callers as needed
  gfx::LayoutPoint localPoint; const layout::LayoutObject* layoutObject = nullptr;
  std::optional<std::pair<dom::Node*, uint32_t>> textPosition;           // for caret positions
  std::vector<dom::Element*> listBased;                                  // elementsFromPoint
  bool isOverScrollbar = false;
};
bool hitTest(const layout::LayoutView&, gfx::LayoutPoint pointInViewport, const HitTestRequest&, HitTestResult&);
dom::Element* elementFromPoint(dom::Document&, double x, double y);
std::vector<dom::Element*> elementsFromPoint(dom::Document&, double x, double y);
RefPtr<dom::CaretPosition> caretPositionFromPoint(dom::Document&, double x, double y);
```

Traversal walks the PaintLayer tree in reverse paint order (top layer, positive z, z=0/positioned, inline content,
floats, blocks, negative z, own background), maps the point through the property trees (inverse transforms incl. 3D
via the full matrix, clips along the containing-block chain, scroll translations), applies `pointer-events` (`none`;
SVG values through `ForeignPainter::hitTest`), `visibility`, `inert`, border radii and corner shapes, clip-path, and
child frames (`AllowChildFrameContent`). Text offsets use the text fragment's ShapeResult (`offsetForPosition`, with
the even ligature split) and OffsetMapping. Callers update the lifecycle to PrePaint first; hit testing never needs
paint.

## 8. Foreign painting (`foreign_paint.h`)

```cpp
class ForeignPainter {   // implemented by svg (registered at initializeEngine)
 public:
  virtual ~ForeignPainter() = default;
  virtual void paint(const layout::LayoutObject& root, layout::PhysicalOffset, PaintPhase, PaintContext&) = 0;
  virtual bool hitTest(const layout::LayoutObject& root, gfx::LayoutPoint localPoint, const HitTestRequest&,
                       HitTestResult&) = 0;
  virtual gfx::Rect inkOverflow(const layout::LayoutObject& root) const = 0;
};
void registerForeignPainter(const AtomicString& namespaceURI, ForeignPainter*);
ForeignPainter* foreignPainterFor(const AtomicString& namespaceURI);
```

## As built (w3-followups)

The default blend is `gfx::BlendMode::Normal` (gfx has no `SrcOver`). `TransformNode::origin` is a `gfx::Point`, with
`TransformNode::spaceOrigin`, `PropertyTrees::propertiesFor` and `BoxPaintProperties`. The display-list root space is
viewport space, and `cullRect` and `LayerParams::bounds` are in that space.
