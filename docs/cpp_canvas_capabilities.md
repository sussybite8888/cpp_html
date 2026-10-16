# cpp_canvas capability reference

Empirically verified audit of `/Users/darren/cpp_canvas`, the painting dependency of cpp_html.
Everything below was checked either by a test program that rendered pixels and read them back,
by comparison with headless Chrome, or (where marked) by reading the source.

- Audited revision: `d7c75eb` plus the user's uncommitted edits to `canvas.cpp` (static stroking scratch,
  `setFillStyle(Color)` no longer builds a CSS string natively, `setShadow` native no-op) and `svg.h`
  (`renderFitted` overload default removed). Sizes: canvas.cpp 924 lines, font.cpp 470, svg.cpp 1194, window.cpp 358.
- Machine: macOS 15.6 arm64, Apple clang 17, `-std=c++17 -O2 -g0`, SDL 2.32. Browser reference: Google Chrome 155
  headless (also the engine behind every "emscripten backend" measurement; the wasm was built with emcc 6.0.9 and run in
  Chrome, not in node).
- Nothing under `/Users/darren/cpp_canvas` was modified or built in place. The test programs live in the audit scratch
  directory (`.../scratchpad/canvas-audit/t*.cpp`, `em/t_em.cpp`) and are not part of the repo.

Evidence tags used in the tables: **[T]** measured by a native test program, **[B]** measured in headless Chrome
(emscripten backend), **[C]** read from source only (not exercised), **[Ch]** compared against Chrome's own rendering.

---

## 1. The 20 facts that matter most

1. The native backend is a ~900-line scanline software rasteriser over a straight-alpha RGBA8 pixel array
   (`std::vector<Color>`, 4 bytes per pixel, sRGB-space blending, no premultiplication, no gamma). The emscripten backend
   is a thin forwarder to the browser's `CanvasRenderingContext2D`; it keeps no pixels of its own.
2. The two backends are **not** pixel- or semantics-identical (section 9). Anything the painter needs beyond
   "source-over fills/strokes/clips of paths with solid colours" must be built on the public API and tested on both.
3. There are **no gradients, no patterns, no image objects, no `drawImage` source rectangle, no `ImageData` type, no
   `getTransform`, no `TextMetrics` beyond width** in the public API, on either backend. Pixels enter a canvas only through
   `putImageData`, and move between canvases only through `drawCanvas`.
4. Natively, these setters are accepted and **ignored**: `setFillStyle(string)`, `setStrokeStyle(string)`,
   `setGlobalCompositeOperation`, `setFilter`, `setShadow`, `setImageSmoothingEnabled/Quality`, `setDirection`. The browser
   backend honours all of them. CSS colour strings therefore only work in the browser; use `setFillStyle(Color)`.
5. Anti-aliasing is exact horizontally but uses only **5 vertical sub-scanlines**: coverage of near-horizontal edges is
   quantised to multiples of 0.2 (an edge at fractional offset 0.10 gives 100% coverage, 0.50 gives 60%, 0.90 gives 20%).
   Pixel-aligned geometry is exact. Two abutting AA edges leave a visible seam (conflation).
6. `drawCanvas` natively is an **axis-aligned nearest-neighbour blit** of the bounding box of two transformed corners.
   Rotation by 45 degrees draws nothing; other rotations, skews and mirrors draw an un-rotated, un-mirrored image into a wrong box.
   No filtering, no sub-pixel positioning, no source rectangle. It does honour `globalAlpha` and the (anti-aliased) clip.
7. `putImageData` natively **source-over blends** (the browser replaces) and ignores clip, transform and `globalAlpha` on both.
   `getImageData` ignores transform and clip, returns straight (un-premultiplied) alpha natively; the browser's version is
   backed by a premultiplied store, so low-alpha colours are quantised (alpha 1 reads back as RGB 0,0,0).
8. Clips are 8-bit anti-aliased coverage masks, nested clips multiply, `save`/`restore` of a clip is a pointer swap, but
   every `clip()` call allocates and scan-converts a mask the size of the path's bounding box (4.3 ms for a full 1080p
   rectangle; 28 us for a 100x100 one). There is no rectangle fast path.
9. `arcTo` is **wrong natively**: it emits the two tangent points joined by a straight chord (no arc). `roundRect` takes a single
   uniform radius. `strokeText` natively draws **filled** glyphs in the stroke colour. `isPointInStroke` natively always
   returns false. `closePath()` followed by `lineTo` without `moveTo` drops the line natively (the spec continues from the
   subpath start). `reset()` natively does not clear pixels.
10. Native text: first face of a TTF/TTC with `glyf` outlines, drawn as filled paths through the normal rasteriser. No
    CFF/OTF, no WOFF/WOFF2, no kerning/GPOS/GSUB, no shaping, no bidi, no fallback fonts, no hinting, no variable-font axes,
    no colour glyphs, no bold/italic. `Canvas::fillText` picks one of exactly three system faces by keyword
    (Helvetica / Georgia / Menlo on this Mac); `setFont("400 16px Arial")` is parsed as a **400px** font. Widths equal the sum of `hmtx` advances,
    which matches Chrome exactly for kerning-free strings and is 4-8% wide for kerned caps ("AVATAR").
11. Text ink is 10-14% lighter than Chrome's macOS text at the same size (ink sum ratio 0.86-0.90 [Ch]).
12. Everything painted through the path API (`fill`, `stroke`, `clip`, text, `fillRect`, `clearRect`, `strokeRect`, SVG
    rendering) shares file-scope **static scratch buffers**. Two threads painting two different canvases at once abort
    (`std::bad_alloc` / abort in 4 of 4 runs of the stress test [T]). `getImageData`, `putImageData`, `drawCanvas` and `clear` touch no
    statics and ran safely beside a painting thread [T].
13. Throughput on this machine (native, -O2): full-1080p opaque `fillRect` 10.9 ms (5 ns/px); 1080p `drawCanvas` 6.3 ms;
    `getImageData` 2.2 ms; `putImageData` 8.6 ms; 55-character 16px `fillText` 0.33 ms (6 us per glyph); `clip()` of a
    1080p rect 4.3 ms; a rect clip also makes every later paint about 50% slower per pixel (`clipAt` per pixel).
14. `Window` works (SDL2 window, poll-style input, whole-canvas upload per frame) but is **not HiDPI**: it does not request
    `SDL_WINDOW_ALLOW_HIGHDPI`, so on this Retina Mac a 240x120 window gives a 240x120 renderer output and macOS upsamples it [T].
    Resize recreates the canvas (contents lost). Only about 70 keys are mapped; no clipboard, IME composition, cursor shapes or
    focus events.
15. `Window` is unavailable in emscripten (`open()` returns false, `canvas()` would dereference null).
16. `Canvas(w,h,"literal")` does not compile (the string literal selects the private `bool` overload); pass `std::string`.
17. Initial pixels differ: native on-screen `Canvas(w,h)` is opaque white, native virtual is transparent; emscripten on-screen
    is transparent. `Canvas::clear(Color{0,0,0,0})` clears natively and is a no-op in the browser (it is a source-over `fillRect`).
18. `canvas.cpp` includes `<SDL.h>` unconditionally for `showWindow`, so any native target that compiles it needs SDL2 headers
    and `-lSDL2` even if it never opens a window.
19. `SvgDocument` is a competent subset (shapes, paths incl. arcs, transforms, clipPath, dashes, `<style>` simple selectors,
    SMIL) but has no gradients, patterns, masks, filters, text, markers, `<symbol>`, `<image>`, `<foreignObject>`, CSS combinators/
    variables, `currentColor`, HSL, percent units, or true group opacity.
20. Every missing capability can be rebuilt from `putImageData` + virtual canvases + `drawCanvas` + AA `clip` + `Path2D`
    (section 11). The expensive part is the 8.6 ms/1080p `putImageData` and 6.3 ms/1080p `drawCanvas`, so the painter must
    work on tight bounding boxes, not full-viewport layers.

---

## 2. Architecture and data model

### 2.1 Native software backend

- Pixel store: `std::vector<Color> pixels_`, `Color{r,g,b,a}` 8 bits each, **straight alpha**. `sizeof(Color)=4`,
  `sizeof(Canvas)=232`, `sizeof(Path2D::Segment)=40` (8 floats, command, ccw flag). [T]
- Blend (`paint`): float source-over with `lround` back to 8 bits per channel, un-premultiplying every write. A pixel whose
  resulting alpha is 0 is reset to (0,0,0,0). Contributions with effective alpha <= 0.0005 are skipped. Rounding drifts:
  100 layers of alpha 3 give alpha 172 (ideal 165); 100 layers of alpha-2 black over white give 123 (ideal 116). [T]
- Pipeline: `Path2D` -> `flatten` (to device space for fills; to local space for strokes) -> edge list -> `scanFill`
  (5 sub-scanlines per pixel row, exact horizontal span coverage accumulated per pixel, non-zero or even-odd by winding count
  per sub-scanline) -> `paint(x,y,color,coverage*globalAlpha*clipAt)` per pixel. Pixels whose accumulated coverage is
  <= 0.002 are not emitted. [C] and behaviour [T]
- State (`State`, copied by `save()`): matrix (6 floats), fill/stroke `Color`, line width, alpha, miter limit, dash vector,
  dash offset, font size, cap/join/align/baseline/family enums, `shared_ptr<const ClipMask>`. The current path is **not** part
  of the saved state (verified: path survives `save()/restore()` and is replaced by `beginPath()` inside). [T]
- Colour space: sRGB, no gamma-correct blending, no colour management, no wide gamut, no dithering.
- Canvas dimensions are fixed at construction (no resize); width/height < 1 become 1. [T]
- `Canvas` is move-only. A moved-from canvas keeps its `width()`/`height()` but has no pixels; painting on it is undefined behaviour. [T]/[C]

### 2.2 Emscripten backend

- Each `Canvas` owns a slot in `Module.cppCanvasContexts[]` holding `{surface, ctx}`. `Canvas(w,h,id)` gets or creates a
  `<canvas id>` in the document and sets `width/height`; `createVirtual` creates an `OffscreenCanvas` (fallback: detached
  canvas). `getContext('2d')` is called with no options. Slots are never reused after destroy (registry grows monotonically). [C]
- Every public setter/drawing method is forwarded verbatim through an `EM_JS` dispatcher (`c2d_op`); `Path2D` objects are
  flattened to a float array and rebuilt as a JS `Path2D` per `fill/stroke/clip(Path2D)` call. [C]
- C++-side state kept for the browser build is only `fill_`, `stroke_`, `lineWidth_` and `currentPath_` (never read back).
- Not DPI-aware: canvas size is exactly w x h CSS-less pixels; `devicePixelRatio` is never consulted. [C]

---

## 3. Public API coverage

Legend: **OK** implemented as the browser would; **PARTIAL** implemented with the stated deviation; **NO-OP** accepted and ignored;
**N/A** not available.

### 3.1 `Canvas`

| Member | Native software | Emscripten (browser) |
|---|---|---|
| `Canvas(w,h,std::string id)` | OK. `id` unused. Initial pixels **opaque white** [T]. Pitfall: `Canvas(w,h,"x")` selects the private `bool` ctor and fails to compile. | OK. Gets/creates `<canvas id>`; initial pixels **transparent** [B]. |
| `createVirtual(w,h)` | OK. Transparent. 1920x1080 = 0.58 ms; 8000x8000 (256 MB) = 56 ms. [T] | OK. `OffscreenCanvas`. 5 us. [B] |
| move ctor/assign, `~Canvas` | OK. Copy deleted. | OK; destroy nulls the registry slot. |
| `width/height/isVirtual` | OK. | OK. Note `isVirtual()` is false for `Canvas(w,h,id)` on both. [B] |
| `present(id)` | NO-OP | Copies the surface into `<canvas id>` (resizing it, which clears it first). Do not present into the same element the canvas draws to. [C] |
| `save/restore` | OK, unbalanced `restore` ignored, 8 ns per pair. [T] | OK |
| `reset()` | PARTIAL: resets matrix/styles/clip/stack but **does not clear pixels or the current path**. [T] | OK (clears). [B] |
| `scale/rotate/translate/transform/setTransform/resetTransform` | OK (float32 matrix). No `getTransform`. | OK |
| `setFillStyle(Color)`, `setStrokeStyle(Color)` | OK | OK (formatted as `rgba(r,g,b,a/255)`) |
| `setFillStyle(string)`, `setStrokeStyle(string)` | **NO-OP**: the colour stays what it was. [T] | OK: full CSS Color 4 parsing by the browser (named, `#rgba`, `rgb()` space syntax, `hsl`, `hwb`, `lab`, `oklch`, `color()`, `color-mix`, `transparent`; invalid strings keep the previous value). Gradients/patterns are unreachable (no API). [B] |
| `setGlobalAlpha` | OK: applies to fill, stroke, text, `drawCanvas`. Not to `clearRect`, `putImageData`. Clamped; NaN paints nothing. [T] | OK |
| `setGlobalCompositeOperation` | **NO-OP**: always source-over. All 11 operators tried gave identical output. [T] | OK, all operators including blend modes. [B] |
| `setFilter` | **NO-OP** [T] | OK (`blur`, `grayscale`, ...) [B] |
| `setShadow(color,blur,dx,dy)` | **NO-OP** [T] | OK. Disable with `setShadow(Color{0,0,0,0},0,0,0)`. [B] |
| `setLineWidth` | OK, 0 draws nothing | OK |
| `setLineCap` butt/round/square, `setLineJoin` miter/round/bevel, `setMiterLimit` | OK. Miter limit < 1 clamped to 1 (the spec ignores invalid values). [T] | OK |
| `setLineDash`, `setLineDashOffset` | OK incl. odd-length arrays, negative offset, per-subpath restart. Negative dash entries are clamped to 0 instead of rejecting the array. [T] | OK |
| `setFont` | PARTIAL: size = first run of digits found anywhere in the string; family chosen by keyword; weight, style, variant, stretch, line-height ignored (details in section 5.3). [T] | OK (CSS font shorthand, web fonts, fallback) |
| `setTextAlign` | PARTIAL: left/start, center, right/end; start/end never flip for RTL. [T] | OK |
| `setTextBaseline` | PARTIAL: alphabetic (default), top/hanging (=hhea ascent), middle, bottom/ideographic (=hhea descent). [T] | OK |
| `setDirection` | **NO-OP** [T] | OK |
| `setImageSmoothingEnabled/Quality` | **NO-OP**: `drawCanvas` is always nearest. [T] | OK; default is smoothing on (bilinear). [B] |
| `clear(Color)` | `std::fill` of every pixel with the colour: **replaces** incl. alpha, ignores clip/transform/alpha/ops. 0.115 ms at 1080p. `clear(Color{1,2,3,4})` yields exactly that. [T] | `save(); resetTransform(); fillRect(); restore()`: **source-over**, still affected by clip, alpha, composite op, filter, shadow. `clear(Color{0,0,0,0})` does nothing. [B] |
| `clearRect` | OK: AA, honours transform and clip, scales alpha by `(1 - coverage)`. [T] | OK |
| `fillRect`, `strokeRect` | OK (one `Path2D` heap allocation per call) | OK |
| `beginPath/closePath/moveTo/lineTo/quadraticCurveTo/bezierCurveTo/ellipse/rect` | OK. Quirks: after `closePath()` a following `lineTo` with no `moveTo` is lost (should start at the subpath start) [T]; a curve with no current point starts at (0,0)/last point rather than at the first control point [C]; negative radius uses `abs` (browser throws) [T]. | OK |
| `arc` | OK. Sweeps > 2pi clamp to a full circle; anticlockwise handled; a line from the current point to the arc start is added. [T]/[C] | OK |
| `arcTo` | **BROKEN**: draws current point -> first tangent point -> second tangent point with straight segments (pixel on the true arc missing, chord present). [T] | OK [B] |
| `roundRect(x,y,w,h,radius)` | PARTIAL: one uniform radius; clamped to half the shorter side; negative width/height normalised; no per-corner or elliptical radii (API has no such overload). [T] | Same single-radius API (browser would accept more but the wrapper does not expose it). |
| `fill/stroke/clip(rule)` and `(Path2D, rule)` | OK. Rule strings other than `"evenodd"` mean non-zero. | OK |
| `isPointInPath(x,y,rule)` | OK for the **current path only** (no `Path2D` overload), flattened under the current matrix; even-odd and non-zero. [T] | OK |
| `isPointInStroke(x,y)` | **NO-OP**: always `false`. [T] | OK [B] |
| `fillText` | PARTIAL: see section 5. `maxWidth` squeezes horizontally; `maxWidth <= 0` is ignored (Chrome draws nothing for 0 or negative values [B]). [T] | OK |
| `strokeText` | **WRONG**: fills the glyphs with the stroke colour (no outline, line width ignored). [T] | OK |
| `measureText(text)` | PARTIAL: width only, sum of `hmtx` advances, no kerning. [T][Ch] | OK (width only is exposed). [B] |
| `drawCanvas(src,dx,dy[,dw,dh])` | PARTIAL: see 4.9. | OK: full affine transform, smoothing, sub-pixel positions. [B] |
| `getImageData(x,y,w,h)` | OK: straight alpha; ignores transform/clip; out-of-bounds pixels are (0,0,0,0); negative sizes give an empty vector. 1x1 = 24 ns, 1080p = 2.2 ms. [T] | OK; premultiplied backing so precision loss at low alpha; 1x1 = 80 us, 1080p = 3.8 ms (GPU readback). [B] |
| `putImageData(rgba,sw,sh,dx,dy)` | PARTIAL: **source-over blend** instead of replace; ignores clip/transform/alpha; buffer shorter than `sw*sh*4` is silently ignored. 1080p = 8.6 ms. [T] | OK: replaces; ignores clip/transform/alpha. 1080p = 5.7 ms. [B] |
| `fillCircle/strokeCircle` | OK, but both call `beginPath()` (discard the current path). | same |
| `savePPM(path)` | OK: P6, alpha composited over white. | NO-OP returning `true` |
| `showWindow(title, drawFrame)` | OK but takes over the thread, its own SDL init/quit, composites over white, no input, 16 ms delay pacing. | NO-OP returning `true` |

### 3.2 `Path2D`

Pure data container compiled identically on both backends. All members OK: `moveTo, lineTo, closePath, quadraticCurveTo,
bezierCurveTo, arc, arcTo, ellipse, rect, roundRect, addPath, clear, empty, segments()`. `segments()` is public and mutable,
which the painter can use to transform or translate geometry itself. Missing relative to the web `Path2D`: construction from an SVG
path string, `addPath` with a transform, bounds, point-in-path. (`arcTo`/`roundRect` inherit the Canvas deviations above.)

### 3.3 `Font` (font.h) - compiled on both backends, no browser involvement

| Member | Status |
|---|---|
| `loadFromFile`, `loadFromMemory` | PARTIAL: `glyf`-outline sfnt only (version 0x00010000 or `true`); TTC: **first face only** (but see 5.2 for a header-patch trick that selects another face [T]); rejects `OTTO` (CFF/CFF2), WOFF, WOFF2, DSIG-less bare CFF. Of the 372 `.ttf/.ttc/.otf` files in `/System/Library/Fonts`, `/Supplemental` and `/Library/Fonts`: 309 load, 62 are CFF/CFF2 (`OTTO`) and fail, 1 older `true`-tagged font (`NISC18030.ttf`) fails. [T] |
| `valid` | OK |
| `findSystemFont(preferred, out)` | PARTIAL: matches `<dir>/<name>[.ttf|.ttc|.otf]` in a fixed directory list (macOS, Linux, Windows); on emscripten it finds nothing (no filesystem); falls back to Arial/Helvetica/Geneva/DejaVu/Liberation. A miss returns Arial. [T] |
| `appendText(path, utf8, x, y, px)` | PARTIAL: cmap lookup per code point, `.notdef` for missing glyphs (tofu box), advance from `hmtx`, no kerning/shaping/fallback; control characters render as `.notdef`, not as spaces. [T] |
| `measure(utf8, px)` | PARTIAL: same; exact for unkerned text. |
| `ascent/descent/lineHeight(px)` | PARTIAL: `hhea` ascender/descender/lineGap only (no OS/2 typo or win metrics, no x-height, cap-height, underline position). Differs from Chrome by ~2 px (Helvetica 16px: ascent 12.3 vs Chrome's `fontBoundingBoxAscent` 14). [T][Ch] |

Caches: per-`Font` `std::map<glyph, Glyph>` filled lazily and mutated from `const` methods; unbounded (bounded by `numGlyphs`); not thread-safe. [C]

### 3.4 `SvgDocument` (svg.h) - both backends (renders through the `Canvas` API)

| Member | Status |
|---|---|
| `fromString/fromFile` | OK (tolerant XML: comments, CDATA, doctype, namespaces, entities, stray tags). Garbage/empty input -> `empty()` plus a warning. Parse ~3 us for a tiny document, 1.8 ms for a 20 000-segment path. [T] |
| `width/height/viewBox*/empty/warnings` | OK. Percent/absent sizes fall back to the viewBox or 100. |
| `render(canvas,t)` | OK: no viewBox -> document coordinates are canvas coordinates; with a viewBox -> fitted into `width x height`. |
| `renderFitted(canvas,x,y,size[,t])`, `renderFitted(canvas,x,y,w,h,t)` | OK, honours `preserveAspectRatio` (all 9 aligns, meet/slice, none). The 5-argument form is `(x,y,size,time)`; the box form needs an explicit time. |

Supported subset is in section 6.

### 3.5 `Window` (window.h)

| Member | Native | Emscripten |
|---|---|---|
| `open(w,h,title,err)` | OK: `SDL_CreateWindow(SHOWN|RESIZABLE)`, accelerated+vsync renderer (Metal here), software renderer fallback, streaming `ABGR8888` texture, `SDL_StartTextInput()`. | `false`, `err = "Window is a native-only facility"` [B] |
| `close/isOpen` | OK; `close()` calls `SDL_Quit()` when a window existed, so two live `Window`s (or `Window` + `showWindow`) cannot coexist | no-op |
| `pump()` | OK: drains events, clears per-frame edge state first, returns false after `SDL_QUIT` | returns false |
| `canvas()` | OK; reference invalid after a `pump()` that saw a resize | **null dereference** (never open succeeds) |
| `present()` | OK, see 7.2 | no-op |
| `width/height` | drawable size in canvas pixels | 0 |
| `frameDelay(fps)` | OK (sleep + 1 ms spin; returns real dt clamped to 0.25 s) | returns 1/60 immediately |
| `timeSeconds` | OK | 0 |
| `keyDown/Pressed/Released(Key)` | OK for the mapped keys | all false |
| `mouseDown/Pressed/Released`, `mouseX/Y`, `wheelDelta` | OK (L/M/R only; vertical wheel only) | all false/0 |
| `typedText`, `shiftHeld/ctrlHeld/altHeld` | OK (`ctrlHeld` is true for Cmd as well) | empty/false |
| `setCursorVisible` | OK (show/hide only) | no-op |

---

## 4. Rasterisation

### 4.1 Anti-aliasing [T]

- Horizontal: exact area coverage per pixel (vertical edges at fractional x reproduce 0.10/0.25/0.50/0.75/0.90 to within 1/255).
- Vertical: sub-scanline samples at y = 0.1, 0.3, 0.5, 0.7, 0.9 of each row, so coverage of an edge at fractional offset `f` is the number
  of samples at or below it, in steps of 0.2:

  | edge offset f (rect top at y = 10+f) | ideal alpha | native alpha |
  |---|---|---|
  | 0.00 | 1.00 | 1.00 |
  | 0.10 | 0.90 | **1.00** |
  | 0.25 | 0.75 | 0.80 |
  | 0.50 | 0.50 | **0.60** |
  | 0.75 | 0.25 | 0.20 |
  | 0.90 | 0.10 | 0.20 |

  Chrome gives 128/255 at f=0.5 [B]. Max per-pixel coverage error of a filled circle/ellipse versus exact area coverage is 0.05 (R=5), 0.08 (R=20), 0.17 (R=100/400) and 0.20-0.27 for scaled and
  strongly non-uniform cases (scale(100,1)), dominated by this quantisation, not by flattening. A 45 degree edge is exact (128).
- Hairlines: a 0.1px-wide line centred on a pixel gives alpha 51 (5 levels again); 0.25px gives 51, 0.5px gives 153, 1px gives 255.
  No minimum-width clamp.
- Seams: two rects meeting at x=10.5 leave a pixel of (64,64,64) over white instead of black; drawing both in one path (non-zero)
  gives exact black; drawing the same AA rect twice darkens the edge (0.5 -> 0.75). The painter must snap boxes to device pixels
  (as Chrome does) or union adjacent shapes into one path.
- Subpixel text positioning works horizontally; vertical position is quantised as above.

### 4.2 Fill rules [T]

Non-zero and even-odd both correct, including nested same-direction rects (non-zero fills the centre, even-odd leaves a hole),
opposite winding via `moveTo/lineTo`, and even-odd clips.

### 4.3 Curve flattening [T]/[C]

Flattening is uniform subdivision with a count derived from size and the matrix scale `s = sqrt(|det|)`:

- cubic/quadratic: `n = clamp(ceil(sqrt(controlPolygonLength * s) * 1.8), 2, 192)`
- arc/ellipse: `n = clamp(ceil(|sweep| * (1.5 + sqrt(max(rx,ry) * s))), 4, 512)`; computed sagitta 0.04 px (r=5), 0.07 (r=20), 0.09 (r=100),
  0.11 (r=400), 0.12 (r=2000), 0.19 (r=10000, capped at 512)
- roundRect corners: `n = clamp(ceil(sqrt(r * s) * 2.2), 2, 48)` per quarter, error < 0.07 px
- `s` uses the geometric mean of the axis scales, so extreme anisotropy is under-subdivided; measured worst case scale(100,1) on an r=10
  circle was still within the same 0.27 coverage error (no visible faceting). Stroke centre-lines are flattened in local space
  and expanded there, then transformed, so non-uniform scale strokes are correct (thick ends of a scale(4,1) circle). [T]

### 4.4 Strokes [T]

- Expansion: every segment becomes a quad, every vertex gets two join wedges (+ a miter quad or a full disc for round joins), caps
  are quads/discs; all pieces are wound consistently and filled non-zero, so overlap never double-blends (stroke self-overlap at alpha 128
  stays 128; crossing subpaths stay 128).
- Joins miter/round/bevel correct; miter limit follows the spec ratio (verified: limit 1.5 bevels a 71-degree corner whose ratio is 1.72, 4 and 10 keep the miter).
- Caps butt/round/square correct; zero-length subpaths get a dot with round/square caps.
- Dashes: pattern restarts at each subpath, odd arrays are doubled, positive and negative offsets correct, zero-length "on" entries with round caps
  give dots, works on rects/arcs; dashes do not join across the start/end of a closed path.
- Curves are flattened first; the join style is applied at flattened vertices (harmless for miter/bevel at tiny angles; round joins emit a disc per vertex).
- Cost is proportional to flattened segments: a 100 000-segment polyline stroke takes 829 ms; a r=300 circle stroke 0.42 ms regardless of join style.
- `lineWidth` 0 draws nothing.

### 4.5 Clip masks [T]

- Anti-aliased (8-bit coverage, 255 levels); `clip(circle r=30)` edge pixels come out as 246/12/etc.
- Nested clips multiply coverage and the mask is limited to the intersection of bounding boxes (two identical clips with a 0.5 edge give alpha 64, not 128).
- Transformed clips (rotated square) work; an empty-path clip clips everything; even-odd supported; `reset()` clears the clip; `restore()` is O(1).
- `clearRect`, fills, strokes, text and `drawCanvas` honour the clip; `clear(Color)`, `getImageData`, `putImageData` do not.
- Cost: one mask allocation of `bboxWidth*bboxHeight` bytes plus a full `scanFill` per `clip()`; 1080p rect 4.3 ms, 1080p roundRect 4.0 ms,
  3 nested 1080p clips 16.4 ms, 100x100 28 us, r=50 circle 27 us. Each painted pixel under a clip also pays `clipAt`: a fullscreen opaque fill goes from 10.9 ms to 16.6 ms.
- No rectangle fast path, no clip-rect stack, no way to read the current clip bounds.

### 4.5b Current-point and path-building quirks [T]/[C]

`closePath()` then `lineTo()` without `moveTo` loses the segment; `quadraticCurveTo`/`bezierCurveTo` with no current point start at the last/(0,0) point;
`arcTo` is a chamfer; `arc` with `moveTo` before it adds the connecting line (as specified). Negative arc radii are silently absolute.

### 4.6 `globalAlpha`

Multiplies the fill/stroke/text/`drawCanvas` alpha with the colour's own alpha (`globalAlpha .5` x colour alpha 128 = 64). Not applied to `clearRect` or `putImageData`.
`globalAlpha` on overlapping fills of the same colour composes as repeated source-over (two .5 layers -> alpha 192), so group opacity needs a layer (11.4).

### 4.7 Composite operations, filter, shadows, smoothing

Native: none are implemented (tested operators: source-over, copy, destination-out/in/over, lighter, multiply, xor, source-in, screen, source-atop - all produced plain
source-over; blur filter and a hard offset shadow produced no pixels outside the shape). Browser: all work (every operator above produced the correct Porter-Duff/blend result,
`blur(4px)` gives alpha 114 just outside a 20px square, `grayscale(1)` on red gives (54,54,54), a hard shadow offset 10 paints at (35,35)). [T][B]

### 4.8 Colour parsing of `setFillStyle(string)`

Native: none (no-op). Browser: complete CSS Color 4 (see 3.1). `svg.cpp` has its own private parser (`parsePaint`) not reachable from outside: `#rgb/#rgba/#rrggbb/#rrggbbaa`,
`rgb()/rgba()` (comma or space, percent), `none/transparent`, and only **29 named colours** (no `dodgerblue`, `rebeccapurple`, no `hsl()`, no `currentColor`). [T]

### 4.9 `drawCanvas` natively [T]

- Destination box = min/max of the two transformed corners `(dx,dy)` and `(dx+dw,dy+dh)`; pixels `floor(min)..ceil(max)`; source sample = nearest of the pixel centre mapped linearly.
  Consequences: no smoothing (4x upscale gives hard edges, 4x downscale of a 2px checker gives all black - pure point sampling); fractional destinations snap outwards with
  **no partial coverage** (dest 10.5 covers pixels 10..14 fully); `scale()` and translate work; `scale(-1,1)` does **not** mirror (rows come out R..R B..B instead of B..B R..R).
- Rotation: 45 degrees draws **nothing** (the two corners map to the same x), 90 and 180 degrees draw an un-rotated 16x16 block in the rotated box, 30 degrees draws a thin 6x22 sliver; skewX draws the 32x16 bounding box (512 px vs 256).
- Honoured: `globalAlpha` (source alpha x `globalAlpha`), AA clip (AA edge alpha 241 at a circular clip), translucent sources (over white: (255,127,127)).
- Not supported: source rectangle (`drawImage` 9-arg), negative sizes (ignored), `imageSmoothing*`.
- Self-draw (`c.drawCanvas(c,...)`) reads while writing and smears (verified); copy through a second canvas.
- Cost 5.6-6.3 ns per destination pixel, no early-out for transparent source pixels except the cheap alpha test: 1080p 6.3 ms, 100x100 56 us, 100x100 -> 400x400 1.0 ms.

Browser: ordinary `drawImage` (bilinear by default, `setImageSmoothingEnabled(false)` gives nearest, rotation works, fractional positions blend). [B]

### 4.10 `getImageData` / `putImageData` semantics

| Behaviour | Native | Browser |
|---|---|---|
| alpha model | straight; `fill (200,100,50,128)` reads (200,100,50,128); `(10,20,30,1)` reads back exactly | premultiplied store: reads (199,100,50,128); `(10,20,30,1)` -> (0,0,0,1); `(200,100,50,3)` -> (170,85,85,3); `put (200,100,50,2)` reads (255,128,0,2) |
| ignores transform | yes | yes |
| ignores clip | yes | yes |
| `putImageData` over existing pixels | **source-over** (blue a128 over opaque red -> (127,0,128,255)) | **replace** (-> (0,0,255,128)) |
| `putImageData` honours `globalAlpha`/transform/clip | no | no |
| out-of-bounds source/dest | read: zeros; write: clipped to the canvas | same |
| buffer shorter than `sw*sh*4` | silently ignored | silently ignored |

A native replace is `clear(Color{0,0,0,0})` (whole canvas) or, for a region, `save(); resetTransform(); clearRect(...); restore();` with **no clip active**, then `putImageData`.
In the browser `clearRect` + `putImageData` is already a replace, so the same sequence works on both backends.

### 4.11 Virtual canvases

Native: an ordinary `Canvas` that starts transparent, with its own independent state/clip/stack; limited only by memory (4 B/px). Browser: `OffscreenCanvas`. They are the only
layer mechanism. `drawCanvas(virtual)` composites them; `getImageData/putImageData` read and write them. [T][B]

### 4.12 Other [T]

- Non-finite coordinates (NaN/inf) are skipped without crashing; `fillRect(-1e30,...)` is cheap (0.03 ms); a 1e7-radius arc costs 2.7 ms; `lineWidth = 1e6` costs 2.6 ms;
  `scale(0,0)` paints nothing; dashes of 0.01 on an 800 px line cost 10 ms.
- `isPointInPath` uses the current matrix at query time.

---

## 5. Text and fonts

### 5.1 What `font.cpp` parses [C], confirmed on system fonts [T]

- Container: sfnt with `glyf`/`loca` (`0x00010000` or `true`). TTC: reads the offset at byte 12 (first face).
- Tables read: `head` (unitsPerEm, indexToLocFormat), `maxp` (numGlyphs), `hhea` (ascender, descender, lineGap, numberOfHMetrics), `hmtx` (advance widths), `cmap`, `loca`, `glyf`.
  **Not read:** `OS/2`, `kern`, `GPOS`, `GSUB`, `GDEF`, `post`, `name`, `fvar/gvar/avar/HVAR/MVAR`, `COLR/CPAL`, `sbix/CBDT/CBLC`, `SVG `, `cvt/fpgm/prep` (no hinting).
- Outlines: simple and composite glyphs; quadratic contours incl. implied on-curve midpoints and off-curve starts; composites up to depth 5 with scale/xy-scale/2x2 transforms; point-matching component
  placement is treated as zero offset. A suspected sign error in the b/c (shear) terms of rotated composite components is noted by reading (`b*x + d*y - dy` applied to already y-flipped data) and was not exercised. Glyphs with > 10 000 points are refused.
- cmap: picks (3,10) > (3,1) > any platform-0 subtable; formats **0, 4, 6, 12** supported; **2, 13, 14** unsupported (no variation selectors). Lookup is a linear scan (0.25 us per CJK character in Arial Unicode); fine.
- Not supported: **CFF / CFF2 (`OTTO`)**: all 62 CFF system fonts fail to load; **WOFF/WOFF2**; **variable fonts**: `glyf`-based variable fonts (26 on this Mac, e.g. `SFNSMono.ttf`) load and render the **default instance only**;
  colour/bitmap fonts (`Apple Color Emoji.ttc` loads, emoji map to real glyph ids with an advance of 1em, but the outlines are empty, so `appendText` yields 0 segments and nothing is drawn [T]); bitmap strikes; vertical metrics; hinting; kerning/ligatures/shaping/bidi/line breaking.
- Missing glyph: draws glyph 0 (`.notdef`, a box for Helvetica); emoji and CJK in Helvetica.ttc render tofu; `\n` and `\t` draw `.notdef` boxes (browser treats them as spaces).

### 5.2 TTC face selection trick [T]

`loadFromMemory` accepts the whole TTC but always uses the face whose table-directory offset is stored at byte 12. Overwriting that `uint32` with the offset of face N (read from `12 + 4*N`) loads face N:
Helvetica.ttc has 6 faces (widths of "Hamburgefonstiv" at 16px: 120.9 / 131.6 / 120.9 / 131.6 / 122.7 / 122.7, i.e. regular, bold, ...), Times.ttc 4, Menlo.ttc 4, HelveticaNeue.ttc 14. All loaded.

### 5.3 How `Canvas::fillText` picks a font (native) [T]

- `setFont(s)`: size = `strtof` at the **first digit in the string** (so `"400 16px Arial"` is 400 px, `"700 16px sans-serif"` is 700 px, `"1em ..."` is 1 px, `"12pt ..."` is 12 px, `"2rem"` is 2 px; `"bold sans-serif"` leaves the previous size); minimum 1.
- Family: lower-cased string searched for `mono`/`courier` -> mono; else `sans` -> sans; else `serif`/`times`/`georgia` -> serif; else sans. Hence `16px Menlo` and `16px Arial` and `16px Inter, sans-serif` are all Helvetica; `16px monospace` is Menlo; `'Times New Roman'` is Georgia.
- Faces (first match per family): sans `Helvetica.ttc` face 0 (Helvetica Regular), serif `/System/Library/Fonts/Supplemental/Georgia.ttf`, mono `Menlo.ttc` face 0; if none found, a built-in **5x7 bitmap font** (ASCII only, no descenders).
- No bold/italic/oblique, no font fallback, no custom `Font` can be attached to a `Canvas` (the `Font` class is only reachable by calling `appendText` yourself and `fill(Path2D)`).
- Rendering: `appendText` builds a `Path2D` (a copy of each glyph's segments, translated/scaled) and the path is filled non-zero with the stroke/fill colour; a transform, rotation, clip and alpha therefore all just work.
- Baseline offsets (`ascent`/`descent` from `hhea`): top/hanging = +ascent, middle = (ascent+descent)/2, bottom/ideographic = +descent (descent negative). Verified bounding boxes at 40 px Helvetica.

### 5.4 `measureText` accuracy vs Chrome [T][Ch][B]

| String (16px) | native | Chrome | difference |
|---|---|---|---|
| Helvetica "The quick brown fox..." | 316.602 | 316.602 | 0 |
| Helvetica "Hello, World!" | 91.578 | 91.297 | +0.3% (kerning) |
| Helvetica "AVATAR" | 64.016 | 59.297 | +8.0% (kerning) |
| Helvetica "To Wa" | 47.117 | 44.758 | +5.3% |
| Helvetica "WAVE" | 47.117 | 45.352 | +3.9% |
| Helvetica "fi fl ffi", "iiiiiiiiii", "mmmmmmmmmm", "Ünïcödé" | equal | equal | 0 |
| Helvetica CJK "日本語" | 30.4 | 49.0 | -38% (tofu advance vs fallback font) |
| Helvetica emoji | 10.1 | 20.0 | -49% |
| Helvetica Devanagari/Arabic | 30.4 / 50.7 | 12.0 / 31.3 | no shaping, no fallback |
| Georgia (all Latin tests) | equal | equal | 0 |
| `16px Menlo` | uses Helvetica (keyword mapping) | real Menlo | up to 63% |

The ascent/descent Chrome reports for 16px Helvetica is 14/4 versus `hhea` 12.3/3.7. Chrome also falls back per glyph; native does not.

### 5.5 Rendering quality vs Chrome macOS [T][Ch]

Total ink (sum of 255-gray over a pangram line on white): native/Chrome = 0.861 (16px Helvetica), 0.865 (16px Georgia), 0.899 (13px), 0.874 (32px). Bounding boxes match within 1 px;
mean abs pixel difference is 2-6 grey levels per pixel. Native glyphs are unhinted, grey-scale anti-aliased, horizontally exact and vertically 5-level; Chrome on macOS applies font smoothing/stem darkening.

### 5.6 Cost [T]

Cold first call (font open + glyph parse) 2 ms; warm 55 chars at 16px 0.33 ms (6.1 us/char); 15 chars at 48px 0.21 ms; 30 lines x 55 chars 9.6 ms; `measureText` 1 us per 55 chars; `Font::measure` 0.25 us/char.
Cost is dominated by re-flattening every glyph outline on every call (no raster cache).

---

## 6. SVG subset (svg.cpp) [T] unless tagged [C]

**Elements rendered:** `svg` (root, and nested `<svg>` treated as a plain `<g>`: its `x/y/width/height/viewBox` are ignored [T]), `g`, `a`, `switch` (treated as `g`), `rect` (rx/ry), `circle`, `ellipse`, `line`, `polyline`, `polygon`, `path`, `use` (`href`, `xlink:href`, x/y).
**Skipped silently:** `defs`, `title`, `desc`, `metadata`, `style`, `script`, `symbol` (so `<use href="#symbol">` draws nothing), `mask`, `marker`, `filter`, `pattern`, `clipPath` (as drawable).
**Rejected with a warning:** `linearGradient`, `radialGradient`, `image`, `text`, `foreignObject`, `animateMotion`, any other unknown element.

**Paint:** `fill`/`stroke` with colours only; `url(#...)` paint servers fall back to black (fill) with a warning; `currentColor`, `hsl()`, `var()` and unnamed colours fall back to the inherited/black value with a warning; 29 named colours;
`fill-opacity`, `stroke-opacity`, `opacity` (multiplied into each shape's alpha: **not** group-composited, overlapping children of an `opacity=0.5` group give alpha 192 not 128).
`fill-rule`, `clip-rule`, `stroke-width`, `stroke-linecap/linejoin/miterlimit`, `stroke-dasharray/dashoffset`, `display:none`, `visibility:hidden/collapse`. `paint-order`, `vector-effect`, `markers`, `mix-blend-mode`, `filter`, `mask` are ignored.
**Geometry:** path commands M L H V C S Q T A Z (relative forms, implicit repeats, compact number/flag syntax; arcs converted to real elliptical arcs). Units are not interpreted: `width="50%"` is read as 50, `"1em"` as 1, `"10px"` as 10.
**Transforms:** `transform` lists (translate/scale/rotate/skewX/skewY/matrix), `transform-origin` (numbers only).
**Clipping:** `clip-path:url(#id)` to a `clipPath` with shapes/`use`/`g` children (baked; `clip-rule` honoured; `clipPathUnits=objectBoundingBox` warned and unsupported); a viewport clip is added only when content spills.
**Styles:** presentation attributes, inline `style`, and `<style>` blocks with tag, `.class`, `#id` and `*` selectors; combinators and pseudo-classes are truncated at the first space/colon (so `g rect` matches `g`, `rect:first-child` matches every `rect`); no `@media`, no `var()`, no `!important`, specificity is by kind only.
**Animation (SMIL):** `animate`/`set` of opacity, fill-opacity, stroke-opacity, stroke-width, fill, stroke, shape geometry (x,y,width,height,rx,ry,cx,cy,r,...), `d` (same command count), `animateTransform` (translate/scale/rotate/skewX/skewY), values/from-to/by, keyTimes, discrete/spline, repeatCount/indefinite, `fill=freeze`, `additive=sum`; `begin` supports plain times only (no `id.end`, no events).
**Document:** viewBox, `preserveAspectRatio` incl. slice/none, XML tolerance as above.
Performance: simple 100-unit document renders in 0.16 ms; a 20 000-segment stroked path 68 ms.

---

## 7. Window

### 7.1 Events and input [C] with synthetic-event tests [T] (SDL dummy driver)

- Poll model: `pump()` -> state queries. Edge state (pressed/released/typed text/wheel) is cleared at the **start** of each pump and readable for the whole following frame (verified: pressed=1 after the event pump, 0 on the next).
- Keys: A-Z, 0-9, Space, Enter (+keypad enter), Escape, Backspace, Tab, arrows, L/R Shift/Ctrl/Alt, `- = , . / \ ; '`, F1-F12 (scancode-based). **Missing:** Delete, Home, End, PageUp/Down, Insert, `[ ] \``, CapsLock, Meta/GUI keys as keys, keypad digits, F13+, any key-code (layout) information. `keyPressed` ignores OS key repeat except Backspace (repeat sets `pressed`); `typedText()` (UTF-8 from `SDL_TEXTINPUT`) is the text path (verified: "é" arrives intact).
- Mouse: L/M/R buttons, position (last motion, scaled by drawable/window ratio), vertical wheel accumulated per frame (`preciseY`, verified 2.5); no horizontal wheel, no enter/leave, no capture, no double-click info, no touch/pen.
- Modifiers: `ctrlHeld()` is true for Ctrl **or Cmd**.
- Not available: window focus/blur, drag-and-drop, clipboard, IME composition (`SDL_TEXTEDITING` ignored), cursor shape, title change, fullscreen, minimum size, resize requests, window position, multiple windows, display scale queries, text-input rectangle.
- Resize: on `SIZE_CHANGED/RESIZED` the canvas, RGBA staging buffer and texture are recreated at the new renderer output size; **canvas contents are lost** and the old `canvas()` reference dangles (verified: 400x300 after `SDL_SetWindowSize`, pixel back to white).
- Close: `SDL_QUIT` -> `pump()` returns false.

### 7.2 HiDPI and present path

- **HiDPI is not actually handled.** The code reads `SDL_GetRendererOutputSize` and scales mouse coordinates, but the window is created without `SDL_WINDOW_ALLOW_HIGHDPI`. Verified on this machine (built-in Retina display, 2560x1664 native): a 240x120 window reports window size 240x120, renderer output 240x120, canvas 240x120 (Metal renderer, vsync) - the OS upsamples, so output is blurry and the painter sees a device pixel ratio of 1. The Window class has no way to change this. A painter that wants crisp output must create its own SDL window with the flag, read `SDL_GetRendererOutputSize`, create a `Canvas` at that size and scale its coordinates by the ratio.
- `present()`: `canvas->getImageData(0,0,w,h)` (allocates `w*h*4` each frame; 1.9 ms at 1080p) -> `memcpy` into a staging buffer -> `SDL_UpdateTexture` (ABGR8888, streaming) -> `RenderClear/Copy/Present`. Measured 4.9 ms per 1080p frame with SDL's dummy driver (upload cost under Metal not measured at that size), 0.2-0.5 ms for 240x120 on the real Metal window. The whole canvas is uploaded every frame; no dirty rectangles.
- Alpha is **not** composited onto white (the comment in the source claims it is): the texture is uploaded with its alpha channel ignored, so any pixel cleared with `clearRect` or `clear(Color{0,0,0,0})` shows its raw (0,0,0) colour, i.e. black. Keep the window canvas opaque. (`savePPM` and `showWindow` do composite over white.) [C]; the transparent-readback precondition [T].
- `Canvas::showWindow` is a separate presentation loop (`SDL_Init`/`SDL_Quit` inside, float composite over white every frame, no resize, no input, no HiDPI).
- Vsync: `PRESENTVSYNC` is requested; `frameDelay` additionally sleeps/spins to the requested fps (about 19 ms per frame at 60 fps in the dummy test, i.e. one frame of overhead beyond 16.7 ms).

---

## 8. Performance and concurrency

### 8.1 Native timings [T] (this machine, `-O2`, single thread)

| Operation | Time |
|---|---|
| `createVirtual(1920,1080)` | 0.58 ms (8 MB) |
| `createVirtual(8000,8000)` | 56 ms (256 MB) |
| `clear(Color)` 1080p | 0.115 ms |
| `fillRect` 1920x1080 opaque / alpha 128 | 10.9 / 10.6 ms (5.2 ns/px) |
| `fillRect` 100x100 / 10x10 / 1x1 | 60 us (6 ns/px) / 1.3 us / 141 ns per call |
| rotated fractional 100x100 `fillRect` | 67 us |
| `arc` fill r=50 / r=500 | 53 us / 4.2 ms |
| `roundRect` 300x100 r=20 fill | 158 us |
| `strokeRect` 300x100 | 34 us |
| circle stroke r=50 w=2 (miter / round join+cap) | 56 / 56 us |
| circle stroke r=300 w=2 miter / round / dashed | 0.42 / 0.42 / 0.42 ms |
| long cubic stroke | 0.34 ms |
| 1000 random rects as one path vs 1000 `fillRect` | 14.5 ms vs 17.5 ms |
| `save()+restore()` pair; `setFillStyle(Color)`+`setLineWidth` | 8 ns; 2 ns |
| `clip` 1080p rect / roundRect / 3 nested | 4.3 / 4.0 / 16.4 ms |
| `clip` 100x100 rect / r=50 circle | 28 / 27 us |
| fullscreen `fillRect` under a fullscreen clip | 16.6 ms (vs 10.9 unclipped) |
| 1080p `drawCanvas` under a roundRect clip | 18 ms (6.3 ms unclipped, plus 4 ms for the clip itself) |
| `drawCanvas` 1080p 1:1 / 100x100 / 100x100->400x400 | 6.3 ms / 56 us / 1.0 ms |
| `getImageData` 1080p / 100x100 region / 1x1 | 2.2 ms / - / 24 ns |
| `putImageData` 1080p / 100x100 | 8.6 ms / 40 us |
| `fillText` 55 chars 16px warm / cold first call | 0.33 ms / 2.0 ms |
| 30 lines x 55 chars | 9.6 ms |
| `measureText` 55 chars | 1 us |
| SVG: tiny render / parse | 0.16 ms / 3 us |
| 100 000-segment polyline: stroke / fill | 829 ms / 362 ms |
| `Window::present` 1080p (dummy driver) | 4.9 ms |

### 8.2 Allocations per call [C]/[T]

- `fillRect`, `strokeRect`, `clearRect`: one `Path2D` vector allocation each.
- `fill(rule)`: `std::string` default argument (SSO, no heap).
- `save()`: copies `State` (heap only if a dash array is set; clip is a `shared_ptr` refcount bump).
- `setLineDash`: vector copy. `clip()`: one mask allocation (bbox bytes) + one `make_shared`.
- `fillText`: one `Path2D` that grows to the text's segment count (40 B per segment).
- `getImageData`: returns a `std::vector<uint8_t>` of `w*h*4`; `Window::present` does this every frame.
- Steady-state painting is otherwise allocation-free: all scratch is static and keeps its high-water capacity for the life of the process (a single enormous path permanently grows the vectors).

### 8.3 Statics and re-entrancy [C], confirmed [T]

File-scope mutable globals in canvas.cpp: `gFlat`, `gDash`, `gOutline`, `gDevice` (the `Poly` buffers); function-local statics: `scanFill` (`edges, order, active, acc, xs`), `strokeOutline` (`pts, quad` - the user's new change), `pushDisc` (`pts`),
`uiFont` (lazy loaded faces); svg.cpp `gShape`; and every `Font` instance's glyph cache. Consequences:

- **Not thread-safe across canvases**: two threads each painting their own `Canvas` aborted with `bad_alloc`/heap corruption in 5/5 trials. Serialise all path-API painting (fill, stroke, clip, text, fillRect, clearRect, strokeRect, SVG render) on one thread.
- **Safe to run concurrently with a painting thread, on other canvases** (5/5 identical results over 20 000 iterations): `getImageData`, `putImageData`, `drawCanvas` (source must not be mutated meanwhile), `clear`. This permits CPU-side effects (gradients, blurs, resampling, image decoding) to be computed on worker threads into plain buffers and uploaded with `putImageData`.
- Not re-entrant in a way that matters: no callbacks run during rasterisation, so the only hazard is concurrency, not recursion.
- `Font` methods (`measure`, `appendText`, `glyph` cache) and `Canvas::measureText` (which lazily loads the shared faces) mutate shared state: single-thread them too.

### 8.4 Scaling behaviour

- Fill cost ~ (rows spanned) x (5 sub-scanlines x active edges, sorted each time) + bbox-width accumulation per row + one `paint()` per covered pixel (5-6 ns). Paths with many edges are cheap per edge but sorted per sub-scanline; combining many small shapes into one path was about 17% faster than separate calls.
- Large fills/clears: `clear` is a `memset`-speed `std::fill`; large `fillRect`s are not special-cased (no span/rect fast path, no SIMD, no early-out for opaque colour): budget ~5 ns per pixel plus 2.7 ns under a clip.
- `getImageData`/`putImageData`/`drawCanvas` are per-pixel loops with float blending (`putImageData` ~4 ns/px, `drawCanvas` ~5.6 ns/px, `getImageData` ~1 ns/px). Use small regions.
- Browser backend per-call overhead is 0.2-1.2 us (command recording; rasterisation is deferred to the GPU/compositor); `getImageData` forces a sync readback (80 us for 1x1, 3.8 ms for 1080p) and `putImageData` copies the buffer twice in JS (5.7 ms for 1080p) [B].

---

## 9. Backend divergences the painter must code around

| Area | Native | Browser |
|---|---|---|
| Initial pixels of `Canvas(w,h,id)` | opaque white | transparent |
| `clear(Color)` | exact replace of every pixel | `fillRect` source-over, obeys clip/alpha/op |
| `reset()` | state only | state and pixels |
| `putImageData` | source-over | replace |
| `getImageData` precision | exact straight alpha | premultiplied-quantised |
| `setFillStyle/StrokeStyle(string)` | ignored | full CSS parse |
| composite ops / filter / shadow / smoothing / direction | ignored | full |
| `drawCanvas` | AABB nearest blit, no rotate/mirror/subpixel | full `drawImage` |
| `arcTo` | straight chamfer | correct arc |
| `strokeText` | filled glyphs | outlined glyphs |
| `isPointInStroke` | always false | correct |
| AA quality | exact horizontal, 5-level vertical | Skia (edge at y=.5 -> 128 exactly) |
| Clip AA | 8-bit coverage mask | Skia clip AA |
| Text engine | own TTF outlines, 3 fixed faces, no kerning/shaping/fallback | browser shaping, web fonts, fallback, colour emoji |
| `measureText` | hmtx sum | shaped (kerned) width |
| `Font::findSystemFont` | works | finds nothing (no filesystem) |
| `Window` | works (not HiDPI) | unavailable (`canvas()` crashes) |
| `savePPM`, `showWindow`, `present` | work / no-op | no-op/true/copy |
| HiDPI | none | none (the painter sets canvas size and CSS size itself) |
| Threads | statics: one painter thread | JS main thread / worker + OffscreenCanvas |

Design implication: define a `CanvasCaps` struct in the painter (`hasBlendModes`, `hasShadows`, `hasFilters`, `hasSmoothing`, `drawCanvasAffine`, `putImageReplaces`, `cssColorStrings`, `shapedText`) filled per backend, and implement each gap in section 11 with the CPU technique on both backends unless the capability bit says the browser can do it - then decide deliberately whether parity (CPU everywhere) or speed (browser path) wins. Painting identically on both backends requires the CPU techniques on both.

---

## 10. Source-level bugs and sharp edges worth knowing [T]/[C]

1. `arcTo` chamfer (native). 2. `strokeText` fills (native). 3. `isPointInStroke` stub (native). 4. `setFont` digit parsing ("400 16px ..." -> 400 px) (native).
5. `closePath(); lineTo()` without `moveTo` is dropped (native). 6. `putImageData` blends (native). 7. `reset()` does not clear pixels or the path (native).
8. `drawCanvas` degenerate for rotation (45 degrees draws nothing), no mirror, outward snapping (native). 9. `Window::present` comment says alpha is composited; it is not. 10. `Window` claims HiDPI handling; the window flag is never set.
11. `Canvas(w,h,"literal")` picks the private bool overload. 12. `clear()` semantic split between backends. 13. `fillCircle/strokeCircle` clobber the current path.
14. `Window::canvas()` after resize invalidates references.
15. Composite glyph b/c shear signs likely wrong for rotated components (not exercised). 16. `canvas.cpp` needs SDL headers on native builds. 17. `Font::findSystemFont` returns Arial for an unknown name instead of failing.
18. Moved-from `Canvas` retains dimensions but no pixels. 19. Emscripten `Canvas::present` re-sizes the destination element every call (clears it). 20. Nested `<svg x= y=>` offsets are ignored by `SvgDocument`.

---

## 11. Gaps an HTML painter must fill on top of the public API

Cost figures are native, `-O2`, this machine; "box" always means the tight device-pixel bounding box of the thing being painted.
Verified techniques are marked [T]; designed-but-unproven ones are marked [D].

### 11.1 CSS colour parsing
- Gap: no string parsing natively; browser parsing is not available for the data the CSS engine needs anyway (computed values, `color-mix`, `currentcolor`, system colours, relative colour syntax).
- Technique: parse/compute colours in the CSS layer to linear or sRGB floats, convert to 8-bit `Color`, call `setFillStyle(Color)` only. Never use the string overloads (they are no-ops natively, and slower per call in the browser: 0.3-0.7 us).
  Wide-gamut (`display-p3`, `lab`, `oklch`) must be gamut-mapped to sRGB by the engine.

### 11.2 Gradients (linear, radial, conic, repeating, multi-stop, hard stops, interpolation spaces)
- Gap: none in the API.
- Technique [T]: generate the gradient on the CPU for the paint box into an RGBA buffer, `putImageData` it into a virtual canvas (tile-able), then `save(); beginPath(); <shape>; clip(); drawCanvas(grad, x, y); restore();`.
  Verified: gradient through a `roundRect` clip gave (126,0,128,255) at the centre and exact clipped corners (AA edge alpha 241 at the clip boundary).
  1-D gradients (linear) use a 256-1024 entry colour LUT; radial/conic computed per pixel; interpolate in premultiplied space per CSS. Cache by (gradient id, box size). Measured for a 1080p box: LUT linear gradient generation 1.5 ms, per-pixel radial 2.1 ms (generation can run on a worker; `putImageData` is the only call on the paint thread), `putImageData` 9.2 ms, then clip + `drawCanvas` 18 ms (4 ms clip mask + 14 ms blit under a per-pixel clip); for typical UI boxes (300x40 with a 16px rounded clip) 0.01 + 0.05 + 0.11 ms.
  For axis-aligned linear gradients with few stops, a cheaper path is a stack of 1-px-wide/high `fillRect`s, but each fractional edge then suffers the 5-level AA/seam problem (4.1); pixel-aligned strips are fine.
- Dithering: Chrome does not dither CSS gradients; none needed.

### 11.3 Images, `background-image`, `<img>`, `<canvas>` elements, `object-fit`, `image-rendering`
- Gap: no decoder, no image object, `drawCanvas` cannot rotate, mirror, smooth or sub-pixel position natively.
- Technique ([T] for the `putImageData` + 1:1 integer `drawCanvas` mechanism and for nearest integer scaling; the resamplers themselves are [D]): decode in-tree to RGBA8 (straight alpha), `putImageData` into a cached virtual canvas (`Canvas` per image, 4 B/px, LRU-evict). Resample **on the CPU to the exact destination size** (box filter/mip for downscale, bilinear/bicubic/Lanczos for upscale, nearest for `image-rendering: pixelated`) into a second buffer, `putImageData`, then `drawCanvas` at **integer** destination coordinates with no scaling (exact copy, 5.6 ns/px).
  For `drawCanvas` scaled by an integer factor with nearest sampling the native blit is already correct and is the fast path for pixelated images.
  Fractional positions: bake the fractional offset into the resample. Tiling (`background-repeat`): pre-tile into one virtual canvas covering the box or loop `drawCanvas`; `background-clip: padding-box|content-box|text` through `clip()`.
  On the browser backend the same CPU path works; optionally use `setImageSmoothingEnabled` + scaled `drawCanvas` as a fast path behind the caps flag.
- Transformed images (CSS `transform: rotate/skew`, 3D): inverse-map each destination pixel (CPU bilinear) into a transparent virtual canvas over the transformed bounding box, `putImageData`, `drawCanvas` 1:1; edge anti-aliasing by supersampling or by clipping with the transformed rect path (`clip(path)` is AA and works under any matrix).
  For vector content do **not** rasterise to a layer first: draw it under `transform(...)`, which is exact and is the preferred path.
- Premultiplied versus straight alpha: native stores straight; if the engine decodes into premultiplied form, un-premultiply before `putImageData`. Low-alpha content will quantise on the browser backend (4.10).

### 11.4 Compositing: opacity groups, `mix-blend-mode`, `background-blend-mode`, `isolation`, `mask`, `backdrop-filter`
- Group opacity [T]: paint the subtree into a transparent virtual canvas sized to the subtree box (translate so the box is at (0,0)), then `setGlobalAlpha(a); drawCanvas(layer, x, y)`. Verified: two overlapping black rects at group opacity .5 give alpha 128 in the overlap (per-shape alpha gives 192, as svg.cpp does).
  Cost = layer allocation + ~6 ns/px; keep layers tight and reuse them from a pool (zero-fill cost is the allocation).
- Blend modes (native has only source-over) [D]: read the backdrop region (`getImageData(box)`), read the layer, blend per pixel in the engine (all 16 CSS blend modes and the non-separable ones are simple loops; use the CSS compositing formula with straight alpha), write the result with a **replace**: `save(); resetTransform(); clearRect(box); restore();` (no clip active) then `putImageData(result, ..)` - or write into a fresh transparent canvas and `drawCanvas` it if the result is opaque (source-over of an opaque pixel is a replace).
  Cost: ~2.2 + 8.6 ms per 1080p full-box, linear in box area. Alternatively on the browser backend use `setGlobalCompositeOperation` (caps flag).
- `mask-image`/`mask-border`/`clip-path: <basic-shape>|path()|url()`: `clip-path` shapes go straight to `clip(Path2D)` (AA, nested). `mask` with an alpha/luminance image: paint the element into a layer, multiply layer alpha by the mask buffer on the CPU, draw the layer.
- `backdrop-filter`: `getImageData` of the region behind the element, run the filter on the CPU, `putImageData` into a layer, draw the layer clipped to the element's (rounded) shape.
- `destination-in/out`-style operations: CPU alpha multiply on a layer.
- Precision: 8-bit straight alpha accumulates error through many layers (4.1); for deep stacking, composite in the engine's own higher-precision buffers and upload the final pixels.

### 11.5 Shadows: `box-shadow` (outer, inset, spread, multiple), `text-shadow`, `filter: drop-shadow()`
- Gap: `setShadow` is a no-op natively.
- Technique [T]: build the shadow shape alpha mask (rounded-rect or glyph coverage) in a transparent virtual canvas padded by 3 sigma, `getImageData`, apply a separable Gaussian (or 3 box blurs - verified a 3x box blur of a 40x40 square gives a smooth ring) to the alpha channel, set RGB to the shadow colour, `putImageData`, then `drawCanvas` with the **box itself excluded**:
  `save(); beginPath(); rect(canvasBounds); <box path>; clip("evenodd"); drawCanvas(shadow, x, y); restore()` - verified: ring pixel outside the box = (192,192,192) over white, inside the box clipped to white.
  Inset shadows: `clip(<box path>)` and draw an inverted mask. Cache the blurred mask by (box size, radii, blur, spread) - UI shadows repeat a lot. Measured: getImageData + 3-pass sliding box blur (r=10) + putImageData of a 360x260 mask takes 1.5 ms uncached.
  On the browser backend `setShadow` (sigma = `shadowBlur`/2, the same relation as CSS blur radius) is a valid fast path for `text-shadow` and `drop-shadow()`, but `box-shadow` still needs the box excluded via the even-odd clip, and results will differ slightly from the CPU blur; choose parity or speed deliberately.

### 11.6 CSS filters: `blur`, `brightness`, `contrast`, `grayscale`, `hue-rotate`, `invert`, `opacity`, `saturate`, `sepia`, `drop-shadow`, `url(#svg filter)`
- Technique [D]: paint the element into a layer padded by the blur extent; `getImageData`; per-pixel colour matrices (premultiplication-aware) or Gaussian blur in the engine; `putImageData` into a fresh layer; `drawCanvas`. SVG filter primitives (`feGaussianBlur`, `feColorMatrix`, `feOffset`, `feBlend`, `feComposite`, `feMorphology`, `feTurbulence`, ...) are buffer-to-buffer functions on top of the same pipeline.
  Run effect kernels on worker threads (safe, 8.3); only `putImageData`/`drawCanvas` touch the canvas.

### 11.7 Text (the largest gap)
- `Canvas::fillText` cannot be used for web fidelity (3 fixed faces, parse bugs, no kerning/shaping/fallback/bold/italic, `strokeText` fills).
- Technique:
  1. Parse `@font-face` data in-tree: WOFF/WOFF2 decompression (brotli is vendored), CFF/CFF2 outlines (the engine must interpret Type 2 charstrings itself and emit `Path2D`; `Font` rejects `OTTO`), variable fonts (apply `fvar/gvar/avar/HVAR` deltas itself), colour glyphs (`COLR/CPAL`, `sbix`/`CBDT` PNG, SVG-in-OT), GPOS/GSUB/GDEF, `OS/2`, `post`, `name`.
     `font::Font` can still serve plain `glyf` fonts: select a TTC face by patching the uint32 at byte 12 (verified for all 14 HelveticaNeue faces); read the same bytes yourself for the tables `Font` ignores.
  2. Shape runs in the engine (HarfBuzz-equivalent logic written in-tree: Unicode itemisation, bidi, script shaping, cluster mapping, line breaking), producing glyph ids and positions. Use `Font::measure` only as a cross-check for unkerned Latin (exact match with Chrome there).
  3. Draw glyphs as outlines: for each glyph cache a `Path2D` at the run's pixel size keyed by (face, glyph, size) built with `appendText(path, utf8, 0, 0, px)` (or the engine's own outline parser), then place it by translating segment coordinates (the `segments()` vector is public and mutable) or via `translate(x,y); fill(path)`. Merge all glyphs of a line (or run) into **one** path and one `fill` (non-zero union, one rasteriser pass; measured analogue: 1000 random rects as one path 14.5 ms vs 1000 `fillRect` calls 17.5 ms).
  4. Faster repeated text [T]: cache a coverage bitmap per (face, glyph, size, colour) in a tight virtual canvas and `drawCanvas` them at integer x (measured 2.5x faster than `fillText` for a 30x59-char paragraph with 20x24 cells; tighter cells approach 4-5x); sub-pixel x requires 2-4 pre-rendered phases per glyph. Vertical position should be integer-snapped like Chrome's baseline snapping.
  5. Text decoration (underline/overline/line-through, thickness, skip-ink): positions from `post`/`OS/2` (read by the engine); draw as rects/paths.
  6. `letter-spacing`, `word-spacing`, `text-align: justify`, `font-kerning`, `font-variant-*`, `font-feature-settings`: shaper/layout concerns, then place glyphs explicitly.
  7. `-webkit-text-stroke`, `paint-order`: `stroke(Path2D)` of the glyph paths (real outlines, unlike `strokeText`).
  8. `text-shadow`: 11.5. `background-clip: text`/`mask`: `clip(glyph path)` then paint the background.
  9. Match browser weight: native grey-scale AA is 10-14% lighter than Chrome macOS; optionally apply a coverage LUT (contrast/gamma) when using bitmap glyph caches [D].
  10. Browser backend: either the same path-based engine for parity, or `fillText` with real CSS fonts/web fonts for speed and complete script support; do not mix measurement and drawing between the two.
- Metrics: take ascent/descent/line-gap/x-height/cap-height/underline from `OS/2`/`post`/`hhea` per CSS Inline Layout rules in the engine; `Font::ascent()` (hhea only) disagrees with Chrome by ~1.7 px for Helvetica at 16px (12.3 vs 14).
- Emoji/colour: native cannot draw them; implement colour glyph rendering and use virtual canvases for bitmap strikes (scaled by CPU resampling, 11.3).

### 11.8 Borders, backgrounds, box geometry, border-radius, outlines
- Snap box edges, border widths and baselines to device pixels like Chrome before painting (pixel-aligned rects are exact; AA seams otherwise, 4.1). Paint adjoining borders/backgrounds as pieces on integers or as a single path.
- Elliptical or per-corner `border-radius`: `Canvas::roundRect` takes one radius, so build a `Path2D` from `ellipse()` quarter arcs (or cubics) with the resolved radii, applying the CSS corner-scaling rule; use it for `fill`, `clip` (`overflow:hidden`) and as the "hole" in an even-odd path for borders (outer rrect + inner rrect, `fill("evenodd")` - exact and seamless).
- `border-style`: solid = fill; dashed/dotted = stroke with `setLineDash` (dotted = round caps and `[0, 2w]`-style) with the dash lengths Chrome uses; double/groove/ridge/inset/outset by two or more painted rings/colours; `border-image`: 9-slice via `drawCanvas` of resampled slices (11.3).
- `outline`, `box-decoration-break`, `background-attachment`, `background-origin/clip/position/size/repeat`, multiple backgrounds: pure painter logic on top of fills, clips and 11.2/11.3.

### 11.9 Overflow, scrolling, layers, damage tracking, 3D transforms
- Clipping [T]: `clip(Path2D)` (AA, nested multiply, transformed) is enough for `overflow`, `clip-path`, rounded clips, `background-clip`. It costs bbox-area bytes + a scan per call (4.3 ms for 1080p), so (a) prefer culling geometry to a pixel-aligned rect in the painter (do not call `clip` for rect clips where all content is rects/images the painter can intersect itself), (b) apply clips at scroller level, not per child, (c) cache a clipped layer for static scrollers.
- Scrolling/animation: keep layers as virtual canvases and blit with 1:1 integer `drawCanvas` (6.3 ms per 1080p; budget ~2.5 full-screen layers per 60 fps frame single-threaded). Scrolling by self-blit is unsafe (self-draw smears); use two canvases. There is no dirty-rect support: track damage in the painter and re-paint only damaged boxes, culling draws outside the damage (the rasteriser still iterates the whole path bounds, only the clip mask discards pixels).
- Present: `Window::present()` uploads the whole canvas every frame (4.9 ms at 1080p dummy); for partial updates use a custom presenter.
- 2D transforms of vector content: just use `transform`/`setTransform` (exact, including non-uniform and skew). 3D transforms/perspective: no support; rasterise the layer, then inverse-map per pixel on the CPU (11.3) or triangulate and fill textured quads yourself.
- Hit testing: `isPointInPath` only tests the current path; do hit testing in the layout/paint tree (`isPointInStroke` is unusable natively).

### 11.10 Canvas 2D API of the engine's own `<canvas>` element
- The web-exposed `CanvasRenderingContext2D` needs: gradients and patterns, `createImageData`/`ImageData`, `drawImage` with 9 args from images/video/canvas/ImageBitmap, `getTransform`, `getLineDash`, `fillStyle` getters, `measureText` metrics (`actualBoundingBox*`, `fontBoundingBox*`), `letterSpacing/wordSpacing/fontKerning/textRendering`, per-corner `roundRect`, `Path2D(svgString)` and `addPath(path, matrix)`, `isPointInPath(path,...)`, `isPointInStroke`, layers. Implement these in the engine (state machine + the techniques above); `cpp_canvas` supplies only a fast-ish software rasteriser for the primitive path fills. Consider rendering the page `<canvas>` bitmaps with the engine's own rasteriser so semantics match the spec on both backends.

### 11.11 SVG
- `svg.cpp` is suitable as a quick path for simple icons only. For the web platform's SVG (gradients, patterns, masks, filters, markers, symbols, text, `<image>`, `foreignObject`, `use` with viewports, CSS selectors/variables/`currentColor`, group opacity, percent/em units, `<switch>` conditions, `paint-order`) write an SVG layer on top of the engine's own painter using 11.2-11.7, with `Path2D` as the geometry type (svg.cpp's path-data/arc/transform parsing in `svgc::` is not exported).

### 11.12 Windowing, HiDPI and input
- Write a cpp_html presenter (SDL2, which is already a dependency): create the window with `SDL_WINDOW_ALLOW_HIGHDPI`, create the `Canvas` at `SDL_GetRendererOutputSize` and apply `devicePixelRatio = output/window` as the base transform and font scale; upload through `getImageData` (the only pixel accessor; 1.9 ms at 1080p) or only damaged sub-rectangles; handle resize without losing content by repainting.
- Add the missing platform events (focus, mouse leave/enter, horizontal wheel, key codes/layout, composition/IME, clipboard, cursor shapes, drag-and-drop, window title, file dialogs) in that presenter; `Window` is adequate only for a first prototype.
- Browser backend: DPR handling and CSS sizing of the canvas element must be done by the host page; `Canvas` never sets `style.width` or reads `devicePixelRatio`.

### 11.13 Threading and memory
- Single painter thread; offload decoding, shaping, gradient/blur/resample kernels to workers that produce RGBA buffers and hand them to the paint thread for `putImageData` (verified safe 8.3). Keep a pool of virtual canvases; 4 B/px; tile very large documents (e.g. 512x512 tiles) rather than allocating page-sized canvases (8000x8000 = 256 MB, 56 ms).
- Avoid the `Window::present` per-frame 8 MB allocation by presenting from a custom path.

### 11.14 Colour management and precision
- Native pipeline is 8-bit straight-alpha sRGB with per-write rounding; the browser's is premultiplied 8-bit. Do not rely on bit-exact equality across backends; for visual tests compare with a tolerance (rounding differences are +-1-3 levels per layer, edge AA differences up to 0.27 coverage).

### 11.15 Printing, PDF, accessibility tree, selection
- No API for any of these; selection highlight is painted rectangles from the layout tree; print/PDF would need a separate vector output backend.

---

## 12. Quick reference: the safe, portable subset

Use freely on both backends: `save/restore`, `translate/scale/rotate/transform/setTransform/resetTransform`, `setFillStyle(Color)/setStrokeStyle(Color)`, `setGlobalAlpha` (fills/strokes/`drawCanvas`), `setLineWidth/Cap/Join/MiterLimit/LineDash/LineDashOffset`, `beginPath/moveTo/lineTo/quadraticCurveTo/bezierCurveTo/arc/ellipse/rect/closePath` (always emit `moveTo` after `closePath`), `fill/stroke/clip` (+ `Path2D`, both rules), `fillRect/strokeRect/clearRect`, `createVirtual`, `drawCanvas` at 1:1 or integer-scaled **identity transform** only, `getImageData`, `putImageData` **after** a `clearRect` of the destination box, `Font::appendText` + `fill(Path2D)` for text.

Avoid, or gate behind capability flags: string colours, `setGlobalCompositeOperation`, `setFilter`, `setShadow`, smoothing flags, `drawCanvas` under rotation/mirror/skew or at fractional positions, `arcTo`, `roundRect` for non-uniform radii, `strokeText`, `isPointInStroke`, `clear(Color{..,a<255})`, `reset()` as "clear", `Canvas::fillText/measureText/setFont` for anything but debugging, `Window` (native only, not HiDPI), `Canvas(w,h,"literal")`.

---

## Appendix A: Test index

All programs in the audit scratch directory (`canvas-audit/`): `t1_raster.cpp` (AA, fill rules, flattening accuracy, hairlines), `t2_stroke.cpp` (joins, caps, miter limit, dashes, arcTo, closePath quirk, roundRect, non-uniform stroke; renders `out/t2.ppm`),
`t3_state.cpp` (string styles, composite ops, filter/shadow, globalAlpha, precision, clips, state, getImageData/putImageData, isPointIn*), `t4_draw.cpp` and `t21_rot.cpp` (drawCanvas), `t5_fontsurvey.cpp` (372 system fonts), `t6_text.cpp` + `chrome_measure.html` (measureText and setFont parsing vs Chrome),
`t7_ink.cpp` + `chrome_ink.html` (text darkness vs Chrome), `t8_text2.cpp` (alignment/baseline/maxWidth/strokeText/emoji), `t9_perf.cpp` (all timings), `t10_svg.cpp` (SVG subset probes), `t11_window.cpp`/`t12_realwin.cpp`/`t13_present.cpp` (Window, real Metal window, present cost),
`t14_edge.cpp` (pathological input), `t15_thread.cpp`/`t23_thread2.cpp` (concurrency), `t16_flat.cpp` (non-uniform scale flattening), `t17_tech.cpp` (verified gap techniques), `t18_ttc.cpp` (TTC face selection), `t19_vis.cpp` (visual text check), `t20_seam.cpp` (AA seams), `t22_arc.cpp` (arc/ellipse/roundRect),
`em/t_em.cpp` (the whole emscripten backend run in headless Chrome 155 over a local HTTP server; results POSTed back).
Build: `clang++ -std=c++17 -O2 -g0 -I/Users/darren/cpp_canvas $(pkg-config --cflags sdl2) test.cpp canvas.o font.o svg.o window.o $(pkg-config --libs sdl2)` with the four library sources compiled once into the scratch directory; wasm: `em++ -std=c++17 -O1 -g0 -I... t_em.cpp canvas.cpp svg.cpp font.cpp window.cpp -sALLOW_MEMORY_GROWTH=1`.
