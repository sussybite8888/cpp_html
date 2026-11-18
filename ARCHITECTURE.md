# cpp_html architecture

cpp_html is a from-scratch HTML5 rendering engine in C++20. It parses and runs modern web pages (HTML, CSS, DOM and
web-platform APIs, JavaScript through vendored QuickJS-ng) and paints through the read-only Canvas-2D-style library
`../cpp_canvas`. The fidelity target is headless Chrome on macOS: the same page rendered by `html_render` and by
`tools/chrome/chrome_ref.mjs` must produce matching layout geometry (within 1 CSS px) and visually close pixels. The
whole repository, vendored code and data included, stays under 1,000,000 lines.

Document map:

| Document | Contents |
|---|---|
| `ARCHITECTURE.md` (this file) | Goals, build and module rules, contracts of every module, cross-cutting design |
| `docs/design/css.md` | css module full specification (tokenizer, parser, selectors, values, properties, CSSOM, conditionals) |
| `docs/design/style.md` | style module (ComputedStyle and its generator, StyleEngine, cascade, selector matching, invalidation, fonts, animations) |
| `docs/design/layout.md` | layout module (box tree, constraint spaces, fragments, every formatting context, CSSOM View, layout JSON writer) |
| `docs/design/paint.md` | paint module (stacking, display list, raster, hit testing) and the `gfx::ExtCanvas` backend plan |
| `docs/design/js.md` | js and bindings modules (QuickJS runtime, wrappers, GC, binding support, manifests, generator output) |
| `docs/design/webapi.md` | webapi module (fetch, XHR, streams, files, URL, encoding, storage, observers, messaging, workers, ...) |
| `docs/design/browser.md` | browser module (Page, Frame, Window, navigation, event loop driver, input, focus, editing, scrolling, headless, interactive, emscripten) |
| `docs/design/svg.md` | svg module (SVG DOM, layout, paint, filters, SMIL, SVG-as-image) |
| `docs/design/canvas2d.md` | canvas2d module (CanvasRenderingContext2D, Path2D, ImageData, OffscreenCanvas, ImageBitmap) |
| `docs/STATUS.md` | What exists on disk today, what is stubbed, what blocks a green build |
| `WORKPLAN.md` | Work packages, waves, ownership, acceptance criteria |
| `docs/cpp_canvas_capabilities.md` | Verified behaviour of cpp_canvas (authoritative for anything about painting primitives) |
| `docs/fable_architect_notes.md` | Recovered reasoning of the first architect (background; this file wins where they differ) |
| `docs/review-responses.md` | Decisions on the independent review of the handoff (what changed and why) |

Headers on disk are authoritative for modules that already have them; this file states intent and invariants and
points at them. For modules without headers yet, this file plus the linked design doc is the specification that the
wave-0 packages turn into headers.

---

## 1. Goals, reference and scope

- **Inputs**: HTML5 documents (any WHATWG encoding), XML/XHTML/SVG documents, CSS (all CSS WG specs that Chrome ships),
  JavaScript (ES2024+ as provided by QuickJS-ng v0.17.0, which has no ECMA-402; an in-tree en-US `Intl` subset is
  added by the js-intl package, section 19), images (PNG, APNG, JPEG, GIF, WebP, BMP, ICO, SVG), fonts
  (TrueType, OpenType CFF/CFF2, TTC, variable, COLR/CPAL, sbix, CBDT, WOFF, WOFF2).
- **Outputs**: a PNG of the viewport (or full page), a layout JSON (section 14), and an interactive SDL2 window; the
  same engine compiled to WebAssembly paints into an HTML `<canvas>` through cpp_canvas's browser backend.
- **Reference**: Google Chrome (155 at the time of writing) headless on macOS arm64 with `--hide-scrollbars`,
  device scale factor 1, window 1280x720 unless a test says otherwise, light color scheme.
- **Fidelity metrics** (section 14.4): layout geometry within 1 px of Chrome on `tests/pages/**`, conformance suites
  (html5lib, css-parsing-tests, WHATWG URL, UCD tests) at >= 99%, image difference thresholds per page.
- **What "all" means within the line budget** (section 19): every HTML element and its DOM interface, every CSS
  property Chrome ships is parsed, cascaded, inherited and serialized (layout and paint for every property that affects
  them), and the DOM / CSSOM / HTML / Fetch / Streams / File / URL / Encoding / Storage / Observers / Web Animations /
  Canvas 2D / SVG APIs. Media playback, WebGL/WebGPU, WebAudio, WebRTC, service workers and device APIs are
  out of scope; interfaces that are not implemented are not exposed (so feature detection fails cleanly) except a
  small set of deterministic denial stubs (Permissions, Geolocation, Notifications) listed in `docs/design/webapi.md`.

## 2. Build, repository and module rules

### 2.1 Repository layout

```
CMakeLists.txt             top level: options, module list, generated dir, loc target
cmake/                     CppHtmlModule.cmake (module helper), Generators.cmake (build-time generators)
third_party/               vendored, never modified: quickjs (v0.17.0), brotli (decoder), webref (curated IDL + CSS JSON),
                           unicode (UCD 18), whatwg (entities, encodings, URL tests), chromium-ua (Blink UA sheets),
                           cmake/ (glue that compiles vendored code and ../cpp_canvas into this build tree)
src/<module>/              one static library web_<module> per module; headers next to sources
src/<module>/test/         unit tests -> test_<module>, registered with CTest as <module>_unit
src/<module>/manifests/    bindings manifests (JSON) consumed by tools/gen/gen_bindings.py
src/<module>/ua/           UA stylesheet fragments embedded by tools/gen/gen_ua_stylesheets.py
src/style/fields/          ComputedStyle field definitions consumed by tools/gen/gen_style_fields.py
src/bindings/              generated + hand-written QuickJS bindings (only when CPP_HTML_ENABLE_JS)
apps/                      html_render (CLI), html_compare (CLI), html_view (interactive), html_web (emscripten)
tools/gen/                 Python generators (stdlib only)
tools/chrome/              Chrome reference tool (Node, CDP) and the shared layout dump script
tools/*.py                 loc.py (line budget), run_pages.py (page corpus runner), fetch_test_data.py, http_test_server.py
tests/framework/           unit test framework (TEST, EXPECT_*, ASSERT_*)
tests/conformance/<suite>/ conformance runners; each suite directory has its own CMakeLists.txt and threshold.txt
tests/data/                vendored corpora: html5lib-tests, css-parsing-tests
tests/pages/<area>/        reference pages with Chrome references (<name>.ref.json, <name>.ref.png) and threshold.txt
tests/bindings/            JS-level binding tests (run through html_render --script-test)
tests/probes/<package>/    Chrome probe scripts and their captured *.chrome.json results (section 14.3)
tests/http_routes/         per-package route modules loaded by tools/http_test_server.py
docs/                      design docs, status, capability audit
```

### 2.2 Modules and dependencies

Each module is `cpp_html_add_module(<name> DEPENDS ... LINK ...)` in `src/<name>/CMakeLists.txt`; sources are globbed
with `CONFIGURE_DEPENDS`, so a package adds `.cpp` files inside directories it owns without touching CMake. The module
order and the dependency DAG (wave 0 applies the changes marked "new"):

| Module | Depends on | Purpose |
|---|---|---|
| base | - | strings, ref counting, JSON, bytes, event loop, exceptions, ScriptWrappable, Promise |
| unicode | base | UCD properties, bidi, line breaking, segmentation, normalization, IDNA |
| encoding | base unicode | WHATWG Encoding |
| url | base unicode encoding | WHATWG URL, origins, data: URLs, form-urlencoded |
| gfx | base, cpp_canvas | geometry, LayoutUnit, color, path, transform, bitmap, image, gradient, ExtCanvas |
| codec | base gfx, brotlidec | inflate/deflate, brotli, PNG/APNG, JPEG, GIF, WebP, BMP/ICO |
| fonts | base unicode gfx codec | font parsing, database, matching, fallback, shaping |
| loader | base url encoding codec (+libcurl) | fetching, MIME sniffing, cookies, cache, ImageResource |
| dom | base unicode url loader gfx | DOM Standard, events, ranges, observers, geometry interfaces, XPath, ExecutionContext, DOM timers |
| css | base unicode url gfx **dom (new)** | CSS syntax, selectors, values, property registry, CSSOM, conditional rules (dom only for CSSOM owner nodes) |
| html | base unicode encoding url dom **css (new)** | HTML parser, XML parser, serializer, every HTML element, MathML DOM |
| style | base css dom html fonts gfx | ComputedStyle, cascade, matching, invalidation, fonts faces, animations |
| layout | base style fonts gfx dom html | box tree, formatting contexts, fragments, CSSOM View, layout JSON |
| paint | base layout gfx fonts codec | stacking, display lists, raster, hit testing |
| svg | base dom html css style layout paint gfx fonts | SVG DOM, layout, paint, filters, SMIL, SVG images |
| canvas2d | base dom html **css style (new; js removed)** gfx fonts | Canvas 2D contexts, OffscreenCanvas, ImageBitmap |
| js | base dom html loader url encoding, quickjs **(css style layout paint removed)** | QuickJS runtime, realms, wrappers, GC, binding support, script execution |
| webapi | base dom html css style layout loader js encoding url | fetch, XHR, streams, files, URL objects, storage, observers, messaging, workers |
| browser | everything above | Page, Frame, Window, navigation, rendering driver, input, editing, scrolling, headless, interactive |
| bindings (new, JS only) | every module, quickjs | generated WebIDL bindings + hand-written custom bindings; linked only by executables/tests |

Rules:
- No upward dependencies. A lower module that needs a service from a higher one defines an abstract interface or a
  registration function and the higher module installs the implementation at startup (section 2.5).
- `bindings` is the only target that sees every module; nothing depends on it except executables and JS tests, which
  call `web::bindings::initialize()` once (it installs the interface installer into js). With
  `CPP_HTML_ENABLE_JS=OFF` the target does not exist and `js` builds its no-JS variant (section 6.7).

### 2.3 Namespaces, includes, naming

- Namespace `web::<module>` (`web::dom::Node`, `web::css::CSSValue`, `web::layout::LayoutBox`); base types are in
  `web` directly (`web::String`, `web::RefPtr`). Never `using namespace` in headers.
- Includes are rooted at `src/`: `#include "dom/node.h"`. Generated headers: `#include "generated/css/property_ids.h"`
  (generated root is `${build}/generated`, files live in `${build}/generated/generated/<module>/`).
- Classes `PascalCase`, methods `camelCase`, members `trailing_` underscore, constants `kName`, enums `enum class`.
  DOM/CSSOM-facing C++ methods use the IDL member name (`appendChild`, `getPropertyValue`) so manifests need no mapping.

### 2.4 Coding rules

- C++20, clang, `-Wall -Wextra`, Release builds with `-g0`; builds use `ninja -j2` (8 GB RAM machine shared by up to
  four concurrent agent builds; measured peak RSS is 170-300 MB per translation unit, more for generated bindings);
  executables link with `-Wl,-dead_strip`.
- Exceptions are not used for control flow. Web-exposed failures go through `web::ExceptionState&` (last parameter
  of every throwing operation, see `src/base/exception_state.h`); parsers return `std::optional`/null and record errors.
- RTTI is enabled but `dynamic_cast` is not used on hot paths; type checks use virtual predicates
  (`Node::isElementNode()`, `HTMLElement::isFormControlElement()`, `LayoutObject::kind()`).
- All parsing of untrusted input (HTML, CSS, fonts, images, URLs) is bounds-checked and must not crash, assert or
  recurse without limit. The HTML parser applies Blink's open-element depth limit (512: deeper elements are inserted
  as siblings, `kMaximumHTMLParserDOMTreeDepth`), but script can build deeper trees, so DOM utilities iterate;
  recursive descent parsers are capped (CSS block nesting 256, calc() 64, selector arguments 64); layout, style and
  paint may recurse per box, and the apps run the engine on a thread with a 64 MB stack.
- Main thread owns DOM, style, layout, paint, JS and every cpp_canvas path call (cpp_canvas uses static scratch
  buffers, see capabilities §8.3). Worker threads may run pure kernels (decode, blur, resample) on plain buffers.
- Ownership vocabulary: `RefPtr<T>` for shared ref-counted objects (DOM, CSSOM, resources, fragments),
  `std::unique_ptr` for strictly owned trees (layout objects, display lists), raw pointers only for non-owning back
  edges whose lifetime is guaranteed by an owner (parent pointers, `Node::document()`), `std::shared_ptr<const
  style::ComputedStyle>` for computed styles (shared, immutable, forward-declarable across modules).
- Every algorithm cites its spec section in a comment at the function (`// CSS Flexbox 1 §9.7 step 4`).

### 2.5 Extending without editing shared files

Parallel packages must never edit the same file. The tree provides four mechanisms:

1. **Globbed sources**: any `.cpp` under `src/<module>/` (outside `test/`) is compiled; any `src/<module>/test/*.cpp`
   joins the module's test binary; any `tests/conformance/<suite>/CMakeLists.txt` is picked up by
   `tests/CMakeLists.txt`.
2. **Globbed generator inputs**: `src/*/manifests/*.json` (bindings), `src/style/fields/*.json` (ComputedStyle fields),
   `src/*/ua/*.css` (UA stylesheet fragments), `third_party/chromium-ua/*.css`.
3. **Registration functions with stub files**: when a lower or central module calls into code owned by a later
   package, wave 0 declares the function in a shared header and puts a stub definition in a file that the later
   package owns (for example `src/css/properties/box_parsers.cpp` defines `registerBoxParsers()`; the stub body is
   empty). The later package replaces the stub body. Examples: HTML element registration hooks
   (`src/html/elements/html_element.h`, `HTML_ELEMENT_PACKAGE_HOOKS`), CSS property parser groups, style builder groups,
   layout algorithm entry points (`layout/layout_algorithm.h`), canvas context factories, foreign (SVG/MathML) layout
   and paint factories.
4. **Host interfaces**: abstract classes installed at runtime (`dom::DocumentHost`, `dom::ScriptHost`,
   `dom::SelectorEngine`, `dom::RenderingHost`, `dom::ExecutionContext`, `fonts::WebFontProvider`,
   `html::FrameOwnerHost`, `html::CanvasContextFactory`, `style::ScrollTimelineSource` and
   `style::ResolvedValueProvider` (installed by layout), `layout::ContainerLayoutHook`,
   `layout::ForeignGeometryProvider` and `paint::ForeignPainter` (installed by svg), `gfx::BitmapFilter` (svg
   filters), `browser::ViewTransitionHooks`).

A package that needs a change to a file it does not own records the request in its final report; it does not edit.

### 2.6 Build options and targets

| Option | Default | Effect |
|---|---|---|
| `CPP_HTML_ENABLE_JS` | ON | builds quickjs, js (full), bindings; OFF builds js no-JS variant, no bindings |
| `CPP_HTML_ENABLE_CURL` | ON when libcurl is found; ON on emscripten (curl and mbedTLS fetched and built for wasm, `cmake/WebDependencies.cmake`) | http(s) through libcurl |
| `CPP_HTML_BUILD_TESTS` | ON | unit tests, conformance runners, page corpus test |
| `CPP_HTML_BUILD_APPS` | ON | html_render, html_compare, html_view (native) or html_web (emscripten) |
| `CPP_HTML_DEBUG_INFO` | OFF | `-g` (off by default for disk and RAM) |
| `CPP_CANVAS_DIR` | `third_party/cpp_canvas` | read-only source of cpp_canvas, a git submodule tracking upstream main; configure runs `git submodule update --init` when it is missing, and the library target comes from its own CMakeLists.txt. `python3 tools/update_canvas.py --check --commit` moves it to the newest upstream commit after the full checks pass |

Canonical commands: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
&& ninja -C build -j2 && ctest --test-dir build -j2 --no-tests=error --output-on-failure`. `ninja -C build loc` prints
the line budget. Emscripten: `emcmake cmake -S . -B build-web -G Ninja -DCPP_HTML_BUILD_TESTS=OFF && ninja -C build-web
html_web` (`ninja -C build-web` also builds `html_web_st`, the single-threaded build, in `build-web/st`), served by
`node tools/web/server.mjs build-web`; `ninja -C build-web html_web_dist` writes a dist folder with both builds to
run anywhere with `node server.mjs` (docs/design/browser.md §8.1; html_web options: `CPP_HTML_WEB_FONTS` (`system` or
`open`; dist needs `open`), `CPP_HTML_WEB_DEPS_CACHE`, `CPP_HTML_WEB_FONTS_CACHE`, `CPP_HTML_WEB_CA_BUNDLE`,
`CPP_HTML_WEB_FONTS_LIST`, `CPP_HTML_WEB_FONTS_DIR`, `CPP_HTML_WEB_BUILD_ST`, `CPP_HTML_WEB_ST_JOBS`). Every
`ctest -R` regex in the work plan is anchored (`-R '^dom_unit$'`) and always run with `--no-tests=error`, so a
missing test registration fails instead of passing vacuously.

Modules with no sources yet get a generated empty translation unit (wave-0 change to `cmake/CppHtmlModule.cmake`), so
the tree configures at every stage.

---

## 3. Existing modules: contracts and invariants

These modules have real headers. Each subsection gives the intent and the invariants a reader needs; the header is
the API reference.

### 3.1 base (`src/base/`)

Headers: `string.h` (String, StringImpl, StringBuilder, StringView = `std::u16string_view`), `atomic_string.h`,
`utf.h`, `string_utils.h` (HTML number parsing, ASCII case helpers, `ecmaScriptNumberToString`), `ref_counted.h`
(RefCounted, RefPtr, WeakPtr, ThreadSafeRefCounted), `bytes.h` (Bytes, ByteSpan, SharedBuffer, ByteReader/Writer,
crc32/adler32), `json.h` (JsonValue), `event_loop.h`, `exception_state.h`, `script_wrappable.h`, `file.h`, `time.h`,
`log.h`, `assert.h`, `numeric.h`, `base64.h`, `hash.h`, `base.h`.

Invariants:
- `String` is immutable UTF-16 with null distinct from empty (null maps to IDL `null` and to "attribute absent"). All
  lengths and offsets are UTF-16 code units. Lone surrogates are preserved; conversion to UTF-8 replaces them with
  U+FFFD (`utf16ToUtf8`). See section 5.
- `AtomicString` interning is process-global, main-thread only, and never frees (bounded name set).
- `RefCounted` is non-atomic; objects crossing to the network thread use `ThreadSafeRefCounted` (`SharedBuffer`).
  `RefCountedBase` has a virtual destructor so `RefPtr<RefCountedBase>` can carry type-erased data owned by a higher
  module (`Element::inlineStyleData()`, `Document::styleSheetListData()`).
- `EventLoop` is the HTML event loop's task queues, timers, virtual time and microtask hook; it never renders. Only
  `postCrossThread` is thread-safe. Section 8.
- `ExceptionState`: an operation that fails records the exception and returns a default value; callers check
  `hadException()`. Bindings convert it into a JS throw (DOMException objects for `throwDOMException`).
- `ScriptWrappable`: the C++ half of the JS wrapper contract (section 6). Lower layers never include QuickJS.
- `ecmaScriptNumberToString` (shortest round trip) is used only for JS Number values and layout-JSON geometry; CSS
  serialization uses `css::serializeNumber` (Chrome's 6-significant-digit form, docs/design/css.md §7).
- Wave 0 (package w0-existing) adds, and then freezes:
  - `promise.h`: JS-agnostic promise (section 6.6);
  - `script_wrappable.h`: `WrapperTypeKey` and the `DEFINE_WRAPPERTYPEINFO()` / `DEFINE_WRAPPERTYPEINFO_AS(Base)`
    macros behind a pure virtual `wrapperTypeKey()` (section 6.2); `JSValueSlot` (opaque counted JS value) and
    `WrapperRef<T>` (section 6.4); `mayHavePendingActivity()` (section 6.5); the js-installed hook table
    (`ScriptHooks`: owner changed, slot copy/free, wrapper-ref dup/free, pending-activity re-poll, `inGC`). `JSTracer`
    keeps only `trace(const JSValueSlot&)` and `trace(const WrapperRefBase&)`; `traceWrapper` is removed;
  - `event_loop.h`: `TaskGroup` (cancel, suspend, per-agent microtask runner), `postTask(source, task, TaskGroup*)`,
    task selection by global sequence number, `setMicrotaskEnqueuer`, `setVirtualTimePauser`, `clear()` (section 8.3);
  - `exception_state.h`: kinds `JSException` (pending exception stays in the QuickJS context), `SyntaxError`,
    `ReferenceError`, `EvalError`, `URIError`, plus `rethrowJSException()` / `isJSException()`;
  - `worker_pool.{h,cpp}`: stub `WorkerPool` (owned later by codec-jpeg, section 16).

### 3.2 unicode (`src/unicode/`)

Headers: `properties.h` (real: per-code-point lookups over the generated two-stage table `generated/unicode/
ucd_tables.h`; general category, bidi class, line break class, east asian width, script, grapheme/word/sentence break,
emoji and other binary properties, simple case mapping, mirroring, paired brackets, `isRtlScript`,
`isComplexScript`), `bidi.h` (UAX #9: `resolveLevels`, `detectBaseDirection`, `resetTrailingWhitespaceLevels`,
`reorderLine`), `line_break.h` (UAX #14 + CSS Text tailoring: `LineBreaker`, `LineBreakOptions`, `hyphenationPoints`),
`segmentation.h` (UAX #29 grapheme/word/sentence), `normalize.h` (NFC/NFD/NFKC/NFKD), `idna.h` (UTS #46,
punycode). Everything except `properties.h` is stubbed in `unicode_stubs.cpp`.

Invariants: every API takes `StringView` and returns UTF-16 offsets; bidi levels are per code unit (a trail surrogate
copies its lead's level); `LineBreaker` exposes break opportunities, the policy (CSS `line-break`, `word-break`,
`overflow-wrap`, hyphens) is applied by layout; `installCaseMappers()` installs full case mapping into `String`.

### 3.3 encoding (`src/encoding/encoding.h`)

WHATWG Encoding: `EncodingId`, `encodingForLabel`, `sniffBOM`, streaming `TextDecoder(EncodingId, ErrorMode,
ignoreBOM)` writing UTF-16 into a `StringBuilder`, `decode()`, `utf8Decode`, `utf8Encode`, `encodeLegacy` (HTML form
submission and URL query encoding). Real for UTF-8 and single-byte encodings; the legacy multi-byte decoders fall back
to windows-1252 until the encoding package lands. Tables come from `generated/encoding/*.inc`.

### 3.4 url (`src/url/url.h`)

WHATWG URL: `URL::parse(StringView|std::string_view, const URL* base)`, setters with the spec's state overrides,
`origin()` (ASCII serialization, "null" for opaque), `isSameOrigin`, `serialize(excludeFragment)`, `toString()`,
`fromFilePath`/`toFilePath`, `Host`/`parseHost`, percent-encoding sets, `parseFormUrlEncoded`/
`serializeFormUrlEncoded`, `processDataURL` (Fetch §4.5). URL strings are ASCII `std::string` internally (a parsed URL
is always ASCII); parse input is UTF-16. IDNA goes through `unicode/idna.h`.

### 3.5 gfx (`src/gfx/`)

Headers: `geometry.h` (PointT/SizeT/RectT for float, int and LayoutUnit; BoxEdgesT; RoundedRect with
`constrainRadii`), `layout_unit.h` (1/64 px fixed point, saturating, Blink's truncation rules), `color.h` (float sRGB
straight-alpha `Color`, named and system colors), `color_space.h` (CSS Color 4 spaces, conversion, gamut mapping),
`matrix.h` (`AffineTransform`, 4x4 `Transform` with decompose/interpolate), `path.h` (`Path`, `StrokeStyle`,
`FillRule`, SVG path-data parse/serialize, conversion to cpp_canvas `Path2D`), `gradient.h`, `bitmap.h` (RGBA8
straight alpha, premultiply helpers), `image.h` (`Image`, `BitmapImage` with animation frames, CSS Images 3 intrinsic
size), `canvas_ext.h` (`ExtCanvas`, `Paint`, `Shadow`, `BlendMode`, `FilterOp`, `LayerOptions`).

Invariants: paint geometry is float device pixels; layout geometry is LayoutUnit; colors and bitmaps are straight
alpha sRGB (cpp_canvas native format); `ExtCanvas` coordinates are device pixels after the painter applies the device
scale factor and scroll; `ExtCanvas` is main-thread only. `ExtCanvas` is the only code that talks to cpp_canvas;
section 10, "Raster backend" table, lists how each missing cpp_canvas feature is built.

Wave 0 (package w0-lower-modules) adds, before freezing gfx: `writing_mode.h` (the single `WritingMode`,
`TextDirection` and `TextOrientation` (CSS `text-orientation`: Mixed, Upright, Sideways) enums used by fonts, dom,
style and layout; the style generator's `enums`
entries reference them with `"externalType"`); `RoundedRect::cornerShape` (`std::array<float, 4>` superellipse
exponents, 1 = round, as CSS Borders 4 `corner-shape`) and `Path RoundedRect::toPath() const` honouring it with the
spec's radius adjustment; `FilterOp::Kind::Reference` carrying `std::shared_ptr<const BitmapFilter>` (an interface
`RefPtr<Bitmap> apply(const Bitmap& source, const Rect& referenceBoxDevice, float dsf) const` implemented by svg, so
CSS `filter: blur(2px) url(#f) sepia(1)` is one chain and gfx never depends on svg); `EdgeMode edge` on blur ops
(backdrop-filter blur uses mirror edges as Chrome); `ImageSampling { Nearest, Bilinear, HighQuality }` replacing the
`bool smooth` of `drawBitmap`; `DoubleQuad` (four `DoublePoint`s with `boundingBox()`) for the geometry mapper.
Backdrop write-back is replace = `clearRect` (no clip active) + `putImageData`
(capabilities §4.10); the `canvas_ext.h` comment is corrected to say so.

### 3.6 codec (`src/codec/`)

`image_decoder.h` (`sniffImageFormat`, `readImageHeader`, `decodeImage(ByteSpan, densityHint) ->
RefPtr<gfx::BitmapImage>`), `inflate.h` (raw/zlib/gzip inflate and deflate, streaming `Inflater`), `png.h` (decode
and encode; real), `brotli.h` (wrapper over vendored decoder; real), `jpeg.h`, `gif.h`, `webp.h`, `bmp.h` (real decoders since wave 2:
codec-jpeg, codec-webp, codec-gif-bmp-png). Decoders output straight-alpha RGBA8 in sRGB. Embedded color information is converted to sRGB at decode time the way
Chrome/skcms does with `--force-color-profile=srgb` (package `image-color`, `src/codec/color/`): PNG cICP, sRGB, iCCP, gAMA(+cHRM), JPEG
APP2 ICC (RGB, Gray, CMYK/YCCK through the A2B lookup), WebP ICCP; alpha is never transformed, untagged and sRGB-equivalent images are untouched,
and malformed profiles are ignored. EXIF orientation is applied (CSS `image-orientation: from-image` default).

### 3.7 fonts (`src/fonts/`)

`font_data.h` (`FontData`: one immutable face; table access; glyph lookup incl. variation selectors; advances,
outlines in font units y-up; color glyphs; `instance()` for variation coordinates), `font_database.h`
(`FontDatabase` singleton: macOS directories, `FaceRecord`, family lookup, CSS Fonts 4 §5 matching, generic family
mapping, per-script fallback), `font.h` (`Font` = data + size + synthesis, `ScaledMetrics` rounded like Chrome on macOS,
cached `glyphPath` in px y-down; `FontList` = CSS fallback list with per-code-point font selection; `FontCache`;
`WebFontProvider`), `shaper.h` (`shape()` -> `ShapeResult` with UTF-16 clusters and safe-to-break flags, `itemize()`).
Stub implementation in `fonts_stub.cpp` handles TrueType glyf, cmap 4/12 and hmtx only. Section 11 is the full text
design.

Wave 0 (package w0-lower-modules) extends these frozen contracts before any later package uses them:
- `FontDescription` gains `featureSettings` (`std::vector<Feature>`), `FontVariantLigatures`, `FontVariantCaps`,
  `FontVariantNumeric`, `FontVariantEastAsian`, `FontVariantAlternates`, `FontVariantPosition`, `FontVariantEmoji`,
  `kerning` (auto/normal/none), `opticalSizing`, `paletteName`, `sizeAdjust` (descriptor), `fontSizeAdjust`
  (property), `synthesisSmallCaps`, `synthesisPosition`, `textRendering`, `orientation` (horizontal, vertical-mixed,
  upright, sideways), `locale`, and `computedSize` versus `specifiedSize`. It is the FontCache key and the only input
  to shaping: `ShapeOptions shapeOptionsFor(const FontDescription&, unicode::Script, gfx::TextDirection,
  fonts::GlyphOrientation)` (fonts/shaper.h) is the one mapping from it to shaping features, used by layout and
  canvas2d (`GlyphOrientation { Horizontal, VerticalUpright, VerticalRotated }` replaces the old
  `fonts::TextOrientation`).
- `Font(RefPtr<FontData>, float size, FontSynthesis, std::optional<MetricsOverride>)` where `MetricsOverride =
  {ascent, descent, lineGap, sizeAdjust}` from `@font-face` descriptors (FontData stays shared and immutable;
  FontCache keys include the override). `ScaledMetrics` gains `avgCharWidth` (OS/2 xAvgCharWidth), `maxCharWidth`,
  `hasValidAvgCharWidth` (Blink's family exclusion list), `ideographicBaseline`, `hangingBaseline`.
- `FontList::fontForCluster(StringView cluster, unicode::Script, EmojiPresentation, const String& locale)` replaces
  `fontForCodePoint` (ZWJ sequences, VS15/VS16, keycaps, base + combining marks, locale-sensitive CJK fallback);
  `bool FontList::isLoadingFallback(const Font&)` marks fallback used during a web font's block period (paint draws
  it transparent; layout uses its metrics).
- `itemize(StringView, const std::vector<uint8_t>& levels, FontList&, const ItemizeOptions&)` with `ItemizeOptions
  {bool vertical; gfx::TextOrientation textOrientation /* CSS mixed|upright|sideways */; bool smallCaps;
  FontVariantEmoji emoji; String locale}`; `Run` gains `GlyphOrientation orientation`. `ShapedGlyph`
  gains `verticalAdvance`, `verticalOrigin` (vmtx/VORG) and `unsafeToConcat`; `cluster` is an absolute UTF-16 index
  into the `text` argument; glyphs are in visual order with clusters monotonic per direction; `ShapeResult::usedFonts()`
  lists every font of the result (fallback fonts contribute to `line-height: normal`, section 11);
  `positionForOffset`/`offsetForPosition` split ligature advances evenly over the grapheme clusters they cover
  (Blink).

### 3.8 loader (`src/loader/`)

`resource_loader.h` (`ResourceRequest`/`Response`, `Resource` shared per URL, `ResourceClient` callbacks,
`ResourceFetcher` per Page, `FetchPolicy`, `sniffMimeType`, `parseContentType`), `cookie_jar.h`, `memory_cache.h`,
`blob_registry.h`. file/data/about/blob work today; http(s) returns NetworkError until the http package lands. Wave 0
adds `image_resource.h` (`loader::ImageResource`: a Resource plus decoded `gfx::Image`, observer list, SVG image hook)
used by `<img>`, CSS images, `<video poster>` and canvas sources. Section 12.

### 3.9 dom (`src/dom/`)

Headers: `node.h` (Node, ContainerNode, NodeType, StyleChangeType), `element.h` (Element, Attribute,
ShadowRootInit, AttributeModification, PseudoId, PresentationalHintCollector), `document.h` (Document and the host
interfaces `DocumentHost`, `ScriptHost`, `SelectorEngine`, `RenderingHost`, `registerElementFactory`),
`character_data.h`, `attr.h`, `document_type.h`, `shadow_root.h` (DocumentFragment, ShadowRoot), `tree_scope.h`,
`collections.h`, `node_traversal.h` (DOM tree, element and flat-tree traversal), `event_target.h`, `event.h`,
`events/ui_events.h`, `mutation_observer.h`, `range.h` (AbstractRange, StaticRange, Range, Selection),
`traversal_api.h`, `custom_elements.h`, `abort_controller.h`, `qualified_name.h`.

Invariants:
- Tree ownership: parent owns first child, each child owns its next sibling (RefPtr); parent/previous pointers are
  raw. Removing a node releases the tree's reference; external RefPtrs (wrappers, ranges, C++) keep it alive.
- The mutation algorithms in node.cpp are the only way to change the tree; they run, in spec order, insertion/
  removal steps, live range updates, collection invalidation (document tree version), mutation records, custom element
  reactions, slot assignment and rendering invalidation through `Document::renderingHost()`.
- Rendering state lives on nodes without dom depending on style/layout: `Node::computedStyle()` is a
  `shared_ptr<const style::ComputedStyle>`, `Node::layoutObject()` a raw `layout::LayoutObject*` set and cleared by the
  layout tree builder, `Element::pseudoElementStyle/LayoutObject`, `animationData`, `inlineStyleData` are opaque slots.
- Selector matching (`matches`, `closest`, `querySelector*`) goes through `Document::selectorEngine()` (installed by
  style). Geometry (`getBoundingClientRect` and friends) is not declared on Element at all: bindings manifests map those
  IDL members to free functions in `layout/cssom_view.h` and `paint/hit_test/hit_test.h`.
- Element classes for other namespaces are created through `registerElementFactory(namespaceURI, fn)`; html, svg and
  the MathML part of html register at `browser::initializeEngine()`.
- Wave 0 adds `dom/geometry/` (DOMPoint, DOMRect, DOMRectList, DOMQuad, DOMMatrix and their read-only bases; CSS
  transform-list parsing for `DOMMatrix(string)` through an installable parse hook) and `dom/xpath/` headers
  (XPathEvaluator, XPathExpression, XPathResult, XPathNSResolver as a callback class).
- `src/dom/element.h` was the last file the previous session edited (mtime after every other dom file); wave 0
  verifies it compiles against element.cpp, document.cpp and html_element.h before anything else.
- Wave 0 (package w0-existing) also changes these dom contracts before freezing them:
  - `RenderingHost` gains `nodeWillBeRemoved(Node& child)` (called before detach, parent still set),
    `childrenChanged(ContainerNode& parent, const ChildChange&)` with `ChildChange {type: Inserted|Removed|
    TextChanged, Node* previousSibling, Node* nextSibling, Node* changed}`, and `idChanged(Element&, const
    AtomicString& oldId, const AtomicString& newId)`; `pseudoStateChanged` takes `dom::PseudoState` (a dom-level
    `enum class PseudoState : uint16_t`) instead of `const char*`.
  - `Element::PseudoId` becomes the id half of `struct PseudoKey { PseudoId id; AtomicString argument;
    const PseudoKey* parent; }` (argument for `::highlight(name)`, `::view-transition-*(name)`, `::part(name)`,
    `::scroll-button(dir)`; parent for nested pseudos such as `::column::scroll-marker` and `::after::marker`). Pseudo
    styles and layout objects live in a small map in `ElementRareData` keyed by PseudoKey. Added ids: `Picker`,
    `PickerIcon`, `Checkmark`, `Column`, `ScrollMarkerGroup`, `ScrollButton`, `Cue`, `Part`,
    `ViewTransitionGroup`, `ViewTransitionImagePair`, `ViewTransitionOld`, `ViewTransitionNew`.
  - `dom/execution_context.h` (`ExecutionContext`, section 6.10; owned later by dom-core-shadow-custom) implemented
    by Document and by `webapi::WorkerGlobalScope`; `dom/timers.{h,cpp}` (`DOMTimerManager`, HTML §8.6 with Chrome's
    nesting clamp, moved here from browser so worker globals reuse it; owned later by dom-observers-traversal).
  - Every `void*` JS handle (`AbortSignal` reason, `CustomEvent` detail, `PopStateEvent` state, `ErrorEvent` error,
    `InputEvent` dataTransfer, `PromiseRejectionEvent` reason, `MessageEvent` data) becomes a `web::JSValueSlot`;
    `AbortSignal::create/abort/timeout/any` take `ExecutionContext&`.
  - `DEFINE_WRAPPERTYPEINFO()` in every concrete web-exposed dom/html class; `Element::customElementDefinition()`
    opaque slot (section 6.2).
  - `Element::TextDirection` is replaced by `gfx::TextDirection` (one enum across fonts, dom, style and layout).
  - `Element::styleAffectedFlags()` / `setStyleAffectedFlags(uint32_t)`: an opaque bit set that dom stores and style
    owns (`:has()` invalidation flags, docs/design/style.md §7.1), present for elements without a computed style.
  - `Document`: `currentScript()`/`setCurrentScript()`, `ignoreDestructiveWritesCounter`,
    `throwOnDynamicMarkupInsertionCounter`, and separate `scriptBlockingStyleSheetCount()` and
    `renderBlockingResourceCount()` (replacing `haveRenderBlockingResourcesLoaded()`, which conflated them).
  - `dom/events/create_event.cpp` stub `RefPtr<Event> createEventForInterface(StringView)` called by
    `Document::createEvent` (owned later by dom-event-interfaces).
  - `ScriptHost`: the module methods become `fetchModuleGraph(Document&, ModuleSource, ModuleFetchOptions,
    ready)`, `evaluateModuleScript(Document&, ModuleScript&)` and `registerImportMap(Document&, json, baseURL)`;
    `runClassicScript` gains `int startLine` (docs/design/js.md §7).

### 3.10 html (`src/html/`)

Headers: `parser/tokenizer.h` (InputStream, Token, Tokenizer with all spec states, named reference matching),
`parser/tree_builder.h` (InsertionMode, TreeBuilder, `dumpTreeForTests`), `parser/html_parser.h`
(`HTMLDocumentParser` streaming driver with encoding sniffing, script pausing and document.write; `parseFragment`,
`parseDocument`, `parseHTMLString`, `prescanForEncoding`, `sniffEncoding`), `serializer.h` (HTML and XML
serialization, innerHTML/outerHTML/insertAdjacentHTML/setHTMLUnsafe/getHTML/createContextualFragment),
`elements/html_element.h` (HTMLElement with reflected global attributes, event handler map, popover, focus;
HTMLUnknownElement; `ElementClassRegistry`; `registerHTMLElements()`; the nine per-package registration hooks).

Invariants: the tree builder creates elements through `Document::createElement(QualifiedName, createdByParser, is)`
so custom element definitions and the element factory registry apply; script execution is the driver's job (the
builder returns `PausedForScript`); fragment parsing never runs scripts. Each element area lives in
`src/html/elements/<area>/` with its own `registration.cpp` defining the matching hook. Wave 0 adds
`html/canvas/canvas_context.h` (`CanvasRenderingContext` base + `registerCanvasContextFactory`),
`html/frame_owner.h` (`HTMLFrameOwnerElement`, `FrameOwnerHost` installed by browser),
`html/forms/entry_list.h` (`constructEntryList` used by FormData), `html/xml/xml_parser.h` (`XMLDocumentParser`,
`parseXMLDocument`, `parseXMLFragment` for XML/XHTML/SVG documents and DOMParser), `html/mathml/` (MathMLElement
registration), and `html/elements/scripting/script_runner.{h,cpp}`, the meeting point of the parser driver and the
script element (owned later by html-interactive-scripting; html-parser calls it):

```cpp
namespace web::html {
struct TextPosition { uint32_t line = 1, column = 1; };              // 1-based, of the script's first character
class PendingScript : public RefCounted<PendingScript> {
 public:
  dom::Element& element() const; bool isReady() const;               // fetched (or inline) and ready to execute
  void setReadyCallback(std::function<void()>);                      // fires once, as a task
};
class ScriptRunner {   // HTML §4.12.1.1 lists, one per Document
 public:
  static ScriptRunner& of(dom::Document&);
  enum class PrepareResult : uint8_t { None, ParsingBlocking, Deferred, Async, InOrderAsap, ExecutedImmediately };
  PrepareResult prepareScriptElement(dom::Element& script, bool parserInserted, TextPosition);  // "prepare the script element"
  PendingScript* pendingParsingBlockingScript() const;               // the parser waits on this
  void executePendingParsingBlockingScript();                        // after it is ready and no script-blocking sheet is pending
  void executeScriptsWaitingForParsing(std::function<void()> done);  // the defer list, at "the end" (stop parsing)
  bool hasPendingAsapScripts() const;                                // async + in-order-asap sets (delay the load event)
};
}
```

---

## 4. New modules (specified in docs/design)

| Module | Key types | Spec doc |
|---|---|---|
| css | `css::Token`, `CSSTokenizer`, `TokenRange`, `parseStylesheet`/`ParserHandler`, `SelectorList`, `CSSValue` family, `CalcNode`, `ValueGrammar`, `PropertyId`/`propertyMeta`, `parseLonghandValue`, `CSSPropertyValueSet`, `CSSStyleSheet`, `CSSRule` family, `CSSStyleDeclaration`, `MediaQuerySet`, `MediaEnvironment`, `ContainerQuery` | `docs/design/css.md` |
| style | `ComputedStyle`/`ComputedStyleBuilder` (generated base), `Length`, `StyleColor`, `StyleImage`, `StyleDifference`, `StyleEngine`, `RuleSet`, `StyleCascade`, `StyleResolver`/`StyleResolverState`, `StyleBuilder`, `CSSToLengthConversionData`, `FontBuilder`, `SelectorChecker`, `RuleFeatureSet`/`InvalidationSet`, `FontFaceSet`/`FontFace`, `AnimationEngine`, `Animation`, `KeyframeEffect`, `DocumentTimeline` | `docs/design/style.md` |
| layout | `LayoutObject`/`LayoutBox`/`LayoutInline`/`LayoutText`/`LayoutReplaced`/`LayoutView`, `LayoutTreeBuilder`, `ConstraintSpace`, `LayoutResult`, `PhysicalBoxFragment`/`PhysicalLineBoxFragment`/`PhysicalTextFragment`, `BlockNode`/`InlineNode`, `ExclusionSpace`, `InlineItemsData`, `OffsetMapping`, `LineBreaker`, algorithms per formatting context, `OutOfFlowLayoutPart`, `AnchorQuery`, the geometry mapper (`mapLocalQuadsToViewport`, `transformForBox`), `ContainerLayoutHook`, `ForeignGeometryProvider`, CSSOM View functions, `dumpLayoutJson` | `docs/design/layout.md` |
| paint | `PaintLayer` tree, property trees (`TransformNode`/`ClipNode`/`EffectNode`/`ScrollNode`) and `PaintPropertyTreeBuilder`, `DisplayList`/`DisplayListBuilder`, `paintDocument`, feature painters with `PaintPhase`/`PaintContext`, `ForeignPainter`, `rasterize`, `HitTestRequest`/`HitTestResult`, `hitTest` | `docs/design/paint.md` |
| js | `js::Runtime`, `js::Realm`, `ScriptValue`, `ValueHandle`, `WrapperTypeInfo`, `toJS`/`fromJS`, `JSTracerImpl`, binding support conversions, `ScriptHostImpl`, `JSEventListener`, `StructuredSerializer` | `docs/design/js.md` |
| bindings | generated per-interface files, `web::bindings::initialize()`, manifests | `docs/design/js.md` |
| webapi | `Headers`/`Request`/`Response`/`fetch`, `XMLHttpRequest`, `ReadableStream`..., `Blob`/`File`/`FileReader`, `FormData`, `URL`/`URLSearchParams`, `TextEncoder`/`TextDecoder`, `Storage`, `IntersectionObserver`, `ResizeObserver`, `Performance`, `Console`, `Crypto`, `MessageChannel`, `Worker`, `WebSocket`, `EventSource`, `IDBFactory` | `docs/design/webapi.md` |
| browser | `Page`, `PageSettings`, `Frame` (DocumentHost), `Window`, `Location`, `History`, `Navigator`, `FrameLoader`, `RenderingScheduler`/lifecycle, `EventHandler`, `FocusController`, `Editor`, `ScrollManager`, `HeadlessRenderer`, `InteractiveWindow`, `initializeEngine()` | `docs/design/browser.md` |
| svg | `SVGElement` family, SVG DOM types, `LayoutSVGRoot` and SVG layout objects, SVG painters, filter engine, SMIL, `SVGImage` | `docs/design/svg.md` |
| canvas2d | `CanvasRenderingContext2D`, `CanvasState`, `Path2D`, `CanvasGradient`, `CanvasPattern`, `ImageData`, `TextMetrics`, `OffscreenCanvas`, `ImageBitmap` | `docs/design/canvas2d.md` |

---

## 5. String model

**Representation.** `web::String` (`src/base/string.h`) is an immutable, reference-counted buffer of UTF-16 code units
with a cached hash. There is no 8-bit/Latin-1 dual storage: memory is not a constraint at single-page scale, one
representation keeps every algorithm simple, and QuickJS-ng exposes `JS_NewStringUTF16` / `JS_ToCStringLenUTF16`, so
the JS boundary is a copy rather than a transcoding. `StringView` is `std::u16string_view`; read-only parameters take
`StringView`. `StringBuilder` builds strings; `operator+` in loops is forbidden. `AtomicString` interns names: tag and
attribute local names, namespace URIs, ids, class names, event types, CSS identifiers and custom property names, font
family names. Well-known atoms are generated (`generated/dom/element_names.h`, `attribute_names.h`) and initialised by
`initWellKnownNames()`.

**DOM semantics at API boundaries.** Every length, index and offset that crosses a web-exposed API is in UTF-16 code
units: `CharacterData.length/substringData`, `Text.splitText`, `Range`/`Selection`/`StaticRange` offsets,
`HTMLInputElement.selectionStart`, `TextMetrics`, string IDL attributes. Internally the same unit is used everywhere
text is indexed: `InlineItemsData::textContent` offsets, `OffsetMapping`, `fonts::ShapeResult` clusters, bidi level
arrays (one per code unit), `unicode::LineBreaker` opportunities, the layout JSON `start`/`end` text offsets. Code
points are iterated with the helpers in `src/base/utf.h`; grapheme-aware editing uses `unicode/segmentation.h`. Lone
surrogates are preserved in DOM strings and passed through to JS unchanged.

**IDL string types.** `DOMString` <-> `String` (null String for `DOMString?` null; `[LegacyNullToEmptyString]` maps
null to empty). `USVString`: the binding converts with `String::toWellFormed()` (lone surrogates -> U+FFFD) before the
C++ call. `ByteString`: `std::string` after the binding checks every code unit <= 0xFF (TypeError otherwise).
`CSSOMString` = DOMString. Enumerations compare exact code units.

**Byte-oriented data stays bytes.** URLs (always ASCII once parsed), HTTP header names and values, MIME types,
cookies, file paths, JSON text, font tables, image data and generated tables use `std::string`, `Bytes` or `ByteSpan`.

**Where conversions happen** (and nowhere else):
1. Decoding network or file bytes: `encoding::TextDecoder` produces UTF-16 once (HTML parser input, CSS sheets,
   scripts, `Resource::decodedText`, `TextDecoder` API, XHR/fetch text).
2. URL parsing/serialization: `url::URL::parse(StringView)`, `URL::toString()` (Latin-1 widening of ASCII).
3. Encoding for submission: `encoding::encodeLegacy` (forms, URL queries in legacy encodings), `utf8Encode`
   (TextEncoder, Blob parts, fetch bodies).
4. JS boundary: `JS_ToCStringLenUTF16` (JS -> String, copy) and `JS_NewStringUTF16` (String -> JS). Property names
   (all IDL names are ASCII) are atoms created once per realm. DOM text never round-trips through UTF-8.
5. Diagnostics and JSON output: `toUtf8()` (layout JSON, logs, console output).
6. Fonts: cmap lookups take code points decoded from UTF-16; cpp_canvas never receives strings (text is drawn as glyph
   outlines, section 11.7).

Case handling: HTML and CSS keyword comparisons are ASCII case-insensitive (`equalsIgnoringASCIICase`,
`toLowerASCII`); `text-transform` and `String::toLowerUnicode/toUpperUnicode` use full Unicode mapping installed by
`unicode::installCaseMappers()` (SpecialCasing included, language-sensitive for tr/az/lt). JS `toLowerCase` is
QuickJS's own.

---

## 6. Object model, memory management and GC with QuickJS

### 6.1 Ownership without JavaScript

C++ objects are reference counted. The DOM tree is acyclic in refcount terms (parent -> first child -> next sibling
strong, upward and backward edges raw), CSSOM rule trees likewise (sheet -> rules strong, parent pointers raw), layout
objects are uniquely owned by their parent layout object, fragments and layout results are shared immutable RefPtrs,
computed styles are shared immutable `shared_ptr`s. Cross-references that would form cycles in C++ are raw and
cleared by explicit lifecycle hooks (`nodeWillBeDestroyed`, `documentDetached`, `Frame::detach`). A `Document` is kept
alive by its Frame and by any node or wrapper referencing it (nodes keep their document alive through
`Document::nodeCount_` bookkeeping, see `src/dom/document.h`).

### 6.2 Wrappers and identity

- Every web-exposed C++ class derives from `RefCounted<T>` (through `RefCountedBase`) and `ScriptWrappable`, and has
  `DEFINE_WRAPPERTYPEINFO();` in its class body (`base/script_wrappable.h`). `ScriptWrappable::wrapperTypeKey()` is
  pure virtual, so a concrete web-exposed class without the macro does not compile. The macro defines a per-class
  `static inline const web::WrapperTypeKey kWrapperTypeKey{"<C++ class name>"}` and the override returning its
  address; `struct WrapperTypeKey { const char* cppName; mutable const void* info = nullptr; const WrapperTypeKey*
  fallback = nullptr; }`. The generated registry fills `info` with the class's `js::WrapperTypeInfo` in
  `bindings::initialize()`. A C++ class that implements no IDL interface of its own uses
  `DEFINE_WRAPPERTYPEINFO_AS(Base)`, which sets `fallback` to the base's key. With JS compiled out the keys exist,
  `info` stays null and nothing reads it.
- `js::toJS(realm, obj)` always dispatches on the dynamic type through `obj->wrapperTypeKey()` (the static-type
  overload does not exist), so `div.parentNode`, `event.target` and `children[0]` all create an
  `HTMLDivElement`-prototyped wrapper, whichever path reaches the object first. Before using the interface prototype,
  toJS asks `dom::Element::customElementDefinition()` (an opaque slot in dom) for the definition's prototype;
  upgrading an element that already has a wrapper calls `JS_SetPrototype` (js-runtime-gc, docs/design/js.md §5
  `[HTMLConstructor]`).
- A wrapper is a QuickJS object of the interface's class (`JSClassID` per interface, registered once per runtime).
  Its opaque pointer is a `js::WrapperData` (docs/design/js.md §4: object, ref, type, ownerWrapper, owned wrappers,
  `[SameObject]` slots, relevant realm) holding **one strong reference** on the C++ object; the class finalizer
  releases it.
- The C++ object holds a **weak** pointer to its wrapper: `ScriptWrappable::wrapperObject()` is the raw `JSObject*`,
  cleared by the finalizer. `js::toJS(realm, obj)` returns the existing wrapper (dup) or creates one, so `===`
  identity holds as long as the wrapper is alive. One wrapper per object: every object belongs to exactly one realm.
- **Which realm** (WebIDL / HTML "relevant realm"): wrappers for nodes are created in
  `Realm::forDocument(node.document())`; objects returned by operations and attributes are created in the relevant
  realm of the `this` wrapper (recorded in its WrapperData), so `child.getBoundingClientRect()` called from the parent
  frame's script returns a child-realm DOMRect as in Chrome; constructors and static operations use the current realm
  (the C function's `ctx`). `Realm::relevantFor(JSValueConst)` exposes the rule.
- `js::fromJS<T>(value)` checks the class chain (WrapperTypeInfo parents) and converts with a generated per-class
  `static_cast` from `ScriptWrappable*`, or throws TypeError.

### 6.3 Wrapper rooting by owner (cycle collection)

Problem: if JS drops every reference to a node's wrapper while the node is still in a document, a naive scheme
finalizes the wrapper, and the next access creates a new one, losing identity and expando properties. Conversely,
DOM <-> closure cycles (`el.onclick = () => el.remove()`) must be collectable.

Design (from the first architect's notes, revised after review):
- Every `ScriptWrappable` names a **wrapper owner** through `wrapperOwner()`. The chain rule, which the code
  follows: a Node's owner is `getRootNode()` (its shadow root inside a shadow tree, the top node of a detached
  subtree; a Document owns its tree); a ShadowRoot's owner is its host element; live collections, DOMTokenList,
  DOMStringMap, NamedNodeMap and Attr are owned by their node or element; a CSSRule by its parent style sheet; a
  CSSStyleSheet by its owner node, or by nobody (self-owned) when constructed or adopted; a MediaList by its sheet or
  rule; an inline-style CSSStyleDeclaration by its element; `nullptr` = self-owned (events, ranges, URL objects, ...).
  Chains are followed transitively (node -> shadow root -> host -> document).
- **Owned sets live in the owner's WrapperData** (`std::vector<JSValue> ownedWrappers`, each a counted reference),
  never in a table keyed by C++ pointers. When a wrapper is created for an owned object, js ensures the owner has a
  wrapper, appends a counted reference to the new wrapper to the owner's WrapperData, and stores a counted reference
  to the owner's wrapper in the new `WrapperData::ownerWrapper`.
- **gc_mark rule (exact).** A wrapper's `gc_mark` marks: (1) `ownerWrapper`; (2) every `ownedWrappers` entry; (3)
  every `[SameObject]` slot; (4) every `JSValueSlot` and `WrapperRef` reported by `object->traceJS(tracer)`. Every one
  of these is a reference held with a count; nothing else is ever marked (QuickJS's trial-deletion collector
  decrements one count per marked child, `gc_decref_child`, so an unowned mark corrupts it). Result: any reachable
  wrapper keeps every wrapper of its tree alive (identity and expandos preserved), and a tree plus closures that is
  unreachable from outside forms an internal cycle that `JS_RunGC` frees; the finalizers then drop the C++
  references and the C++ tree is freed by ordinary refcounting.
- **Finalizer order.** Inside a collected cycle finalizers run in arbitrary order. An owned wrapper's finalizer reaches
  its owner only through its own `ownerWrapper` and treats a null opaque (QuickJS resets class id and opaque after a
  finalizer runs) as "owner already finalized". The owner's finalizer frees its `ownedWrappers` list.
- **Re-homing is deferred.** When a node subtree moves between roots (insert, remove, adopt, `attachShadow`, a host's
  root change), dom calls `web::notifyWrapperOwnerChanged(ScriptWrappable& subtreeRoot)` (a ScriptHooks entry
  installed by js; a global "any wrapper exists" flag makes it free when JS never touched the DOM). js only records
  the subtree in a pending list. The move is applied at the next safe point: when the binding call returns, before
  any callback invocation, or at the microtask checkpoint. Only then are old edges released, the new root's wrapper
  created and wrappers appended. A mutation algorithm therefore never finalizes a wrapper, derefs a node or
  allocates a JS object (which could trigger `JS_RunGC`) in the middle of its steps. dom-core-shadow-custom calls the
  hook when `attachShadow` runs and when a host's root changes.
- **Global roots.** The realm's global object is QuickJS's plain context global (`JS_CLASS_OBJECT`; `JS_SetOpaque`
  refuses built-in class ids, quickjs.c:12094), so it carries no WrapperData, gc_mark or exotic methods. Realm
  creation (docs/design/js.md §2): (a) sets the prototype chain with `JS_SetPrototype`: global -> WindowProperties
  (an exotic-class object for named properties) -> `Window.prototype` -> `EventTarget.prototype`; (b) defines the
  `[Global]` members and the `[LegacyUnforgeable]` `window`, `document`, `location`, `top` as own properties; (c)
  installs every interface object eagerly (function lists are already materialised lazily by `JS_AUTOINIT`,
  quickjs.c:40754; the measured cost per realm is recorded in docs/STATUS.md). Realm roots (the document wrapper,
  location, history, navigator, screen, performance, customElements, document.fonts, localStorage, visualViewport,
  active-object holds (section 6.5), timer/rAF/rIC/idle callbacks) are counted `JSValue`s held by `js::Realm` in C++
  and deliberately **unreported**: they act as true roots, are never marked from any gc_mark, and are released in
  `ScriptHost::documentDetached`. `js::Runtime` keeps a map from global `JSObject*` to `Realm*`; the generated `this`
  conversion for Window and every interface in its inheritance chain (EventTarget) consults it first and treats an
  undefined `this` as the current realm's global (WebIDL `[Global]`). A Realm holds `JS_DupContext` and a counted
  global reference for its whole lifetime and is destroyed only with its Window; afterwards the map entry is gone and
  calls on the stale global throw TypeError. `Window::wrapperObject()` is never set to the global.

### 6.4 JS values held by C++ objects

- C++ objects store JS values only as `web::JSValueSlot` (base: 16 bytes of opaque storage for a counted `JSValue`
  plus its runtime; copy, move, destroy and `trace(JSTracer&)` go through hooks installed by js; empty and no-op
  without JS). `js::ValueHandle` is the js-side view of a JSValueSlot. Examples: `JSEventListener` (function or
  callback object), callback functions (rAF, timers, observers, `NodeFilter`, `MutationCallback`, custom element
  constructors and lifecycle callbacks), promise resolvers, AbortSignal reasons, `MessageEvent.data`, stream chunks.
  `history.state` is serialized, not held.
- One wrappable keeps another's **wrapper** alive only through `web::WrapperRef<T>` (base): a `RefPtr<T>` plus an
  opaque counted wrapper slot set through a js hook (dup when the target has or gets a wrapper, free on reset; plain
  RefPtr without JS). Examples: Range boundary containers, `Event.target`/`currentTarget`/`relatedTarget`,
  MutationRecord nodes, `Animation.effect`, IntersectionObserverEntry/ResizeObserverEntry targets.
- `ScriptWrappable::traceJS(JSTracer&)` reports every JSValueSlot and WrapperRef the object holds
  (`tracer.trace(slot)`, `tracer.trace(ref)`), then calls the base implementation. `JSTracer` has no
  `traceWrapper`: reporting a wrapper the object does not hold a count on would decrement a live wrapper to zero (a
  use-after-free in NDEBUG builds; the Range/Event.target case). `EventTarget::traceJS` traces its listeners;
  `Element::traceJS` adds attribute event handlers and custom element state; `Document::traceJS` adds its
  CustomElementRegistry and pending callbacks.
- **Invariant: any C++ object that stores a JSValueSlot or WrapperRef has a wrapper** (`ValueHandle::set(ScriptWrappable&
  owner, JSContext*, JSValueConst)` calls `ensureWrapper(owner)`), so the edge is reported from that wrapper's gc_mark.
  Values owned by non-wrappable C++ structures (Window's timer map) are realm roots (section 6.3), never reported.
- **Releasing finalizer.** A wrapper's finalizer first runs `object->traceJS(ReleasingTracer)`, which
  `JS_FreeValueRT`s every JSValueSlot and WrapperRef slot and leaves them empty (freeing values is legal during
  `JS_GC_PHASE_REMOVE_CYCLES`), then drops the owner edge, clears `wrapperObject` and derefs. A C++ object that
  outlives its wrapper (still a loader client, a queued task, an observer registration, a pending Promise) is left
  with empty callbacks, never dangling ones.
- **Destructor rule.** No destructor or finalizer path may call toJS, ensureWrapper, dispatch events or run
  microtasks; every js hook is a no-op while `Runtime::inGC()` is true.

### 6.5 Pending activity (ActiveScriptWrappable model)

Objects that must stay observable while unreachable from JS (an XHR in flight with listeners, a loading `Image()` with
`onload`, a `FontFace` loading, a running `Animation` with finish listeners, an open `WebSocket`/`EventSource`/
`MessagePort` with handlers, a `MutationObserver` with queued records, observers observing targets) belong to classes
that override `bool mayHavePendingActivity() const` to return true (a class-level flag) and implement
`hasPendingActivity()`. js registers every wrapper of such a class in a per-realm **active list** when the wrapper is
created; after every task and before every GC it polls `hasPendingActivity()` and holds (a counted, unreported realm
root) or releases each wrapper. Activity that becomes observable later (a listener added after `send()`) or that
started before the wrapper existed (a FontFace from `@font-face`, a CSS Animation later reached through
`getAnimations()`) is therefore covered. `web::notifyPendingActivity(obj)` (base hook) is only a "re-poll now" hint.
The classes that set the flag are listed in docs/design/webapi.md §2 and docs/design/js.md §4.

### 6.6 Promises and callbacks without depending on js

`base/promise.h` (wave 0) defines a JS-agnostic `web::Promise` so dom/css/style/html/canvas2d can expose promise-
returning APIs without linking QuickJS:

```cpp
namespace web {
struct WrappableRef { RefPtr<RefCountedBase> keepAlive; ScriptWrappable* object = nullptr;
                      template <class T> static WrappableRef of(T* o) { return {RefPtr<RefCountedBase>(o), o}; } };
struct PromiseNull {};
using PromiseValue = std::variant<std::monostate /* undefined */, PromiseNull, bool, double, String, WrappableRef,
                                  std::vector<WrappableRef>, Bytes, JsonValue, JSValueSlot /* any JS value */>;
struct PromiseRejection { ExceptionState::Kind kind; DOMExceptionCode code; String message;
                          JSValueSlot reason; };            // arbitrary JS reason when kind == JSException
class Promise final : public RefCounted<Promise>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();                                 // the wrapper IS the bridged JS promise
 public:
  enum class State : uint8_t { Pending, Fulfilled, Rejected };
  static RefPtr<Promise> create();
  static RefPtr<Promise> resolved(PromiseValue v);
  static RefPtr<Promise> rejected(PromiseRejection r);
  State state() const;  const PromiseValue& value() const;  const PromiseRejection& rejection() const;
  void resolve(PromiseValue v);                       // no-op unless Pending
  void reject(PromiseRejection r);
  void rejectWithDOMException(DOMExceptionCode code, String message = String());
  class Observer { public: virtual ~Observer() = default; virtual void promiseSettled(Promise&) = 0; };
  void setObserver(Observer* o);                      // the binding layer's JS promise bridge
  void then(std::function<void(Promise&)> continuation);  // C++ continuation, runs as a microtask
  void traceJS(JSTracer&) const override;             // value/reason slots
};
}
```

Because `Promise` is a ScriptWrappable, `toJS` of the same `web::Promise` returns the same JS promise object, so
`[SameObject]` promises keep identity (`document.fonts.ready === document.fonts.ready`, `animation.finished`,
`reader.closed`). Generated bindings turn a returned `RefPtr<Promise>` into its JS promise (`JS_NewPromiseCapability`
on first conversion) and convert the settled value according to the IDL `Promise<T>`. Code in webapi and browser that
must resolve with an arbitrary JS value (stream reads, IDB results, `Response.json()` through `JS_ParseJSON`, which
keeps JSON.parse's duplicate-key and `__proto__` semantics) uses `js::ScriptPromiseResolver` (js/promise_bridge.h).
**A promise-returning operation whose ExceptionState is set returns a rejected promise and does not throw** (WebIDL
§3.6.9). IDL callback functions and callback interfaces are abstract C++ classes declared by the module that consumes
them (`dom::EventListener`, `dom::MutationCallback`, `dom::NodeFilter`, `browser::FrameRequestCallback`,
`webapi::IntersectionObserverCallback`, ...); the manifest names the class and the method (`call`, `handleEvent`,
`acceptNode`), and the generator emits a JS-backed subclass that converts arguments, performs "prepare to run script /
clean up after running script" (section 8.3 execution-context stack), and reports exceptions to the global's `error`
event. A callback that throws sets `ExceptionState::Kind::JSException`; C++ callers (TreeWalker, custom element
reactions, iterable conversions) stop and propagate it.

### 6.7 JavaScript compiled out

With `CPP_HTML_ENABLE_JS=OFF`: quickjs and `web_bindings` are not built; `src/js/no_js.cpp` provides a `ScriptHost`
whose `scriptingEnabled()` is false (so the HTML parser treats scripting as disabled: `<noscript>` content is parsed as
markup and rendered, matching Chrome with JavaScript disabled); `ScriptWrappable::wrapperObject()` stays null, no
`traceJS` is ever called, the ScriptHooks are no-ops, JSValueSlots stay empty, `Promise` observers are C++ only, and
RefPtr ownership alone governs lifetimes (no cycles exist without JS). Every module except js and bindings compiles
identically in both modes; `#if CPP_HTML_ENABLE_JS` appears only inside src/js, src/bindings and apps.

The js headers are split so that this holds: the **public** js headers used outside js and bindings (`runtime.h`,
`realm.h`, `value.h`, `structured_clone.h`, `promise_bridge.h`, the script host) contain no QuickJS types, only the
forward declarations `struct JSContext; struct JSRuntime;`, and `ScriptValue`/`ValueHandle` are JSValueSlot-backed
opaque types. Accessors that take or return `JSValue` live in `js/quickjs_interop.h`, included only by src/js and
src/bindings (the quickjs include directory exists only when JS is on). `no_js.cpp` implements the public headers.
`html_render --no-js` gives the same behaviour at runtime with JS compiled in. When `Document::scriptingEnabled()` is
false the `scripting` media feature evaluates to `none` (and `<noscript>` renders). Chrome references are always
produced with JavaScript on (the reference tool has no no-JS mode), so the JS-off CI job checks only that the tree
builds and unit tests pass; JS-off page fidelity is not measured.

### 6.8 GC scheduling and safety

- QuickJS frees acyclic garbage immediately; cycles are collected by `JS_RunGC`, which QuickJS triggers from its
  allocation threshold and which the browser also runs after the load event and when idle (interactive mode).
- GC never runs while C++ holds a raw pointer to a node kept alive only by a wrapper: C++ code that may run script
  (dispatching events, invoking callbacks, running the parser, unloading an iframe during a mutation) holds a `RefPtr`
  to every object it continues to use after the call. Style, layout and paint never run script and only touch nodes
  owned by connected trees. Re-homing is deferred to safe points (section 6.3) so mutation algorithms never trigger GC.
- One `JSRuntime` per Page (all realms of a page share it; iframes are realms in the same runtime; dedicated
  workers get their own runtime on the same thread), one `JSContext` per realm (Window or worker global). The
  Runtime is constructed on the engine thread (64 MB stack) and sets `JS_SetMaxStackSize(rt, 32 MB)` so recursion
  depth matches Chrome's order of magnitude (a recursion depth of 8000 must succeed). Interrupt handler enforces a
  per-task time limit in headless mode (default 10 s, then the script is terminated with an uncatchable error,
  matching "page unresponsive" without hanging the tool).

### 6.9 Lifetimes of Window, Document and realms

A navigation creates a new Document, a new Window and a new realm (except the HTML special case of replacing the
initial about:blank document, which reuses the Window). The old realm's global stays alive only while JS references
from other realms reach it; `ScriptHost::documentDetached` clears its timers, rAF callbacks and active list and
drops the realm's roots, so the old tree becomes collectable. Because each navigation creates a new global,
`iframe.contentWindow` returns a different object after the child navigates (QuickJS has no WindowProxy); a stale
reference behaves as a detached window (property reads return undefined, calls throw TypeError). This is a
documented deviation (section 13).

Page teardown (docs/design/browser.md §2) runs in this order, and works in Release builds: (1)
`ResourceFetcher::cancelAll()`; (2) bottom-up for every Frame: `ScriptHost::documentDetached`, then `Frame::detach`
clears `Document::host_` and every raw back-pointer; (3) `EventLoop::clear()` drops queued tasks (which may capture
ScriptValues); (4) `Runtime::shutdown()`: release realm roots, active lists and owned sets; walk the intrusive list
of every live JSValueSlot/ScriptValue kept by the Runtime, free and empty each, and mark the runtime dead so later
destructors are no-ops (generation check); `JS_FreeContext` every realm; `JS_RunGC`; then check that the live
WrapperData counter is 0 and `JS_ComputeMemoryUsage().obj_count == 0`; `JS_FreeRuntime`.

### 6.10 Execution contexts (Window and worker globals)

APIs exposed to both Window and workers (URL, TextEncoder/Decoder, Blob, FileReader, fetch, Headers, Request,
Response, streams, AbortController and `AbortSignal.timeout`, MessageChannel, performance, crypto, timers,
EventSource, WebSocket, IndexedDB, structuredClone) never take a `dom::Document`. They take `dom::ExecutionContext&`
(`src/dom/execution_context.h`, wave 0):

```cpp
namespace web::dom {
class ExecutionContext {
 public:
  virtual ~ExecutionContext() = default;
  virtual EventLoop& eventLoop() = 0;
  virtual TaskGroup& taskGroup() = 0;                 // cancelled/suspended with the context (section 8.3)
  virtual loader::ResourceFetcher& fetcher() = 0;
  virtual const url::URL& url() const = 0;
  virtual const url::URL& baseURL() const = 0;
  virtual const std::string& origin() const = 0;      // serialized; "null" for opaque
  virtual const std::string& storageKey() const = 0;  // "file://" for every file: document (section 12)
  virtual bool isSecureContext() const = 0;
  virtual bool isWindowContext() const = 0;
  virtual DOMTimerManager& timers() = 0;              // dom/timers.h
  virtual void reportException(const String& message, const url::URL&, int line, int column) = 0;
  virtual Document* responsibleDocument() = 0;        // null in workers
  void addContextDestroyedObserver(ContextDestroyedObserver*); void removeContextDestroyedObserver(...);
  bool isContextDestroyed() const;
};
}
```

`dom::Document` implements it for Window realms (browser installs the Window-specific parts through DocumentHost) and
`webapi::WorkerGlobalScope` implements it for dedicated workers. Constructors and `WindowOrWorkerGlobalScope`
partial free functions receive `dom::ExecutionContext&` (docs/design/js.md §6).

---

## 7. Build-time code generators

All generators are Python 3 standard library scripts in `tools/gen/` sharing `genlib.py`, run with `python3 -I`
through `cpp_html_add_generator` (`cmake/Generators.cmake`). **Output goes to `${build}/generated/generated/<module>/`
and is never checked in**: generated bindings and style accessors would cost well over 100k lines of the budget, would
cause merge conflicts between parallel packages, and are fully determined by vendored inputs. `write_if_changed`
avoids rebuild storms. Inputs that packages contribute are globbed fragments, one file per package.

| Generator | Inputs | Outputs | Consumers | State |
|---|---|---|---|---|
| `gen_css_properties.py` | `third_party/webref/css/*.json`, `tools/gen/css_property_overrides.json`, optional `src/css/properties/chrome_properties.json` (Chrome probe, see below) | `css/property_ids.h` (PropertyId enum, PropertyMeta with `enabled`), `css/property_table.inc`, `css/keyword_ids.h` (Keyword enum), `css/keyword_table.inc`; wave 0 adds `css/value_productions.inc` (named productions from the webref `values` arrays, e.g. `<line-style>`, `<box>`, with their syntax strings) | `css/properties/property_registry.cpp`, `css/values/value_grammar.cpp` | real: 837 webref names (64 of them `legacyAliasOf` aliases, fixed in wave 0), 769 keywords |
| `gen_style_fields.py` (new, wave 0) | `src/style/fields/*.json`, generated `css/property_ids.h` names | `style/computed_style_base.h` (field groups, enums for keyword fields, accessors, initial values, inheritance, diff), `style/computed_style_base.cpp`, `style/style_builder_generated.inc` (applyInitial/applyInherit/applyValue dispatch), `style/computed_value_generated.inc` (default computed-value serializers); fails when an enabled non-alias PropertyId is defined in more than one field file | style module (registered from `src/style/CMakeLists.txt`) | new |
| `gen_element_tables.py` | webref `elements/html.json`, `SVG2.json`, `mathml-core.json`, `tools/gen/attribute_names.txt`, every `src/*/*/attribute_names_*.txt` (one per package, globbed) | `dom/element_names.{h,inc}`, `dom/attribute_names.{h,inc}` (X-macro lists with the IDL interface per tag) | `dom/names.cpp`, html/svg/mathml registration | real: 146 HTML tags (+legacy), 458 attributes |
| `gen_entities.py` | `third_party/whatwg/entities.json` | `html/entity_table.inc` | HTML tokenizer | real: 2231 entities |
| `gen_encodings.py` | `whatwg/encodings.json`, `indexes.json` | `encoding/encoding_labels.inc`, `single_byte_indexes.inc`, `multi_byte_indexes.inc` | encoding | real |
| `gen_unicode.py` | `third_party/unicode/**/*.txt` | `unicode/ucd_tables.{h,inc}` (two-stage trie of packed records), `unicode/idna_table.inc` | unicode | real: 1366 unique records |
| `gen_ua_stylesheets.py` | `third_party/chromium-ua/*.css`, `third_party/chromium-ua/blink_features.json`; wave 0 adds `src/*/ua/*.css` | `style/ua_stylesheets.inc` (raw string literals + table), `css/blink_features.inc` (`blink-feature()` names with their status at the Chrome 155 branch) | `style/ua_stylesheets.cpp`, `css/conditional/supports.cpp` | real (glob and feature table in wave 0) |
| `gen_bindings.py` | `third_party/webref/idl/*.idl`, `src/*/manifests/*.json` | `bindings/registry.{h,cpp}`, `bindings/<module>/<Interface>.cpp`, `bindings/<module>/conversions.{h,cpp}` (dictionary/enum/callback/union conversions), `bindings/unclaimed.txt` (members of exposed interfaces that no manifest claims); at **configure** time (`execute_process(... --emit-source-list)`) `bindings/sources.cmake` | `src/bindings` (registered from `src/bindings/CMakeLists.txt`) | skeleton (registry only); full generator is a wave-2 package |

The CSS registry is the canonical property list: one `PropertyId` per longhand/shorthand (alphabetical, ids not
stable across webref updates, never persisted), metadata (inherited, shorthand longhands, logical group, animation
type, initial text, grammar text, spec, `enabled`). Names with webref `legacyAliasOf` (and the overrides' `aliases`)
produce only alias-table entries, never their own PropertyId (`-webkit-flex-basis` resolves to `FlexBasis`);
shorthand longhand lists come only from webref `longhands` or the overrides file, never from `<'x'>` references in a
grammar. `enabled` is the Chrome-shipped set: when `src/css/properties/chrome_properties.json` exists (written by
`tools/chrome/probe_properties.mjs`: every `getComputedStyle(document.body)` name in Chrome 155, `CSS.supports` for
every webref name, shorthand expansions read back through `el.style`, initial computed values), a property is
enabled iff Chrome supports it; Blink-only properties listed there (for example `-webkit-box-reflect`,
`-webkit-box-align/pack/flex/ordinal-group/direction/lines`, `-webkit-mask-box-image*`,
`-webkit-text-decorations-in-effect`) must have an `add` entry in the overrides file (the generator's `--check`
lists missing ones); without the file the overrides' `disabled` list decides. The style field generator and the
bindings generator (for `CSSStyleProperties` attributes) both consume the registry, so adding a property to the
overrides makes it parse (generic grammar), cascade, inherit, serialize and appear on `element.style` with no other
edit. Generators whose inputs are created by a later wave-0 package are registered by that package from its own
module's `CMakeLists.txt` (`gen_style_fields` by w0-style, `gen_bindings` outputs by w0-js-bindings), so main builds
after every merge.

The bindings generator contract (manifest format, naming conventions, partial interfaces, exposure) is specified in
`docs/design/js.md` §6. The style field schema is in `docs/design/style.md` §2.

---

## 8. Rendering pipeline, invalidation and the event loop

### 8.1 Pipeline

```
DOM mutation / attribute / state change / sheet change / media change / font or image load / animation tick
   |  dom::RenderingHost hooks (implemented by style::StyleEngine), Node::setNeedsStyleRecalc
   v
STYLE      StyleEngine::updateActiveStyleSheets(); StyleEngine::recalcStyle()
           -> new shared_ptr<const ComputedStyle> per element in the flat tree, StyleDifference per change
   v
LAYOUT TREE layout::LayoutTreeBuilder::update(Document&, LayoutView&): attach/detach/reattach, anonymous boxes,
           pseudo-elements, counters; LayoutObject::setStyle(style, diff) -> setNeedsLayout / setNeedsPaint
   v
LAYOUT     LayoutView::layout(): BlockNode::layout(space) recursively with LayoutResult caching
           -> immutable PhysicalBoxFragment tree rooted at the LayoutView fragment (ICB)
           (size containers call layout::ContainerLayoutHook, which re-enters style for their subtree:
            docs/design/style.md §9, docs/design/layout.md §11)
   v
PRE-PAINT  paint::PaintLayerTree::update(LayoutView&) and paint::PaintPropertyTreeBuilder::update(LayoutView&)
           -> PaintLayer tree (stacking order) + transform/clip/effect/scroll property trees (docs/design/paint.md §3)
   v
PAINT      paint::paintDocument(const LayoutView&, const PaintOptions&) -> RefPtr<const DisplayList> (CSS px,
           items reference property-tree state)
   v
RASTER     paint::rasterize(const DisplayList&, gfx::ExtCanvas&, RasterOptions{deviceScaleFactor, damage})
           -> cpp_canvas Canvas (headless: virtual canvas -> PNG; interactive: window surface)
```

Lifecycle states per Frame (`browser::DocumentLifecycle`): `VisualUpdatePending -> InStyleRecalc -> StyleClean ->
InLayoutTree -> LayoutTreeClean -> InLayout -> LayoutClean -> InPrePaint -> PrePaintClean -> InPaint -> PaintClean`.
`Frame::updateLifecycle(target)` with target `Style`, `Layout`, `PrePaint` or `Paint` advances only as far as needed.
Script-forced updates: `getComputedStyle()` value reads -> Style (Layout for resolved values such as `width`);
`offset*`, `client*`, `scroll*`, `getBoundingClientRect`, `getClientRects`, `Range.getClientRects` -> Layout (geometry
comes from the layout geometry mapper, docs/design/layout.md §16); `elementFromPoint` -> PrePaint + hit test (no
paint); `canvas.toDataURL` -> the canvas's own bitmap only. Style, layout and paint never run script (resize/scroll/
observer callbacks are deferred to the event loop steps below). Nested frames update before their parent paints.

### 8.2 Invalidation rules

| Source | Mechanism | Effect |
|---|---|---|
| Node insert/remove | node.cpp mutation algorithms -> `RenderingHost::nodeWillBeRemoved(child)` (before detach, parent still set), `childrenChanged(parent, ChildChange{type, previousSibling, nextSibling, changed})`, `subtreeRemoved(root)`; structural selector flags (`:nth-*`, `:empty`, `:has`, `+`, `~`) and `:has` ancestor/sibling marking via `style::StyleInvalidator` (docs/design/style.md §7.1) | recalc of affected elements; layout tree rebuild for the subtree; removed layout objects are detached synchronously (`style::LayoutDetachClient`, implemented by layout) |
| Attribute, id, class | `Element::didModifyAttribute` -> `RenderingHost::attributeChanged` / `classAttributeChanged` / `idChanged(element, oldId, newId)` -> `RuleFeatureSet` invalidation sets (self, descendants, siblings, `:has` ancestors) | targeted `setNeedsStyleRecalc(Local|Subtree)`; presentational hints and `style=""` mark Local |
| Pseudo-class state (hover, active, focus, focus-visible, focus-within, checked, disabled, valid, open, popover-open, target, defined, autofill, playing...) | `RenderingHost::pseudoStateChanged(element, dom::PseudoState)` | invalidation sets for that pseudo-class |
| Style sheet add/remove/mutate, `adoptedStyleSheets`, `media` change | `Document::setStyleSheetsDirty`, `RenderingHost::styleSheetsChanged` | rebuild RuleSets for the tree scope; full recalc of the scope (Blink-level granularity is a later optimisation) |
| Viewport size / DSF / color scheme / reduced motion | `StyleEngine::setMediaEnvironment` | re-evaluate media queries; recalc if any changed result or if viewport units are used (`ComputedStyle::hasViewportUnits` flags per element); relayout |
| Web font loaded | `FontFaceSet` bumps the font generation (`FontCache::setWebFontGeneration`) | elements whose FontList uses the family: style recalc (font) -> relayout of their text |
| Image loaded / size known | `loader::ImageResource` observers (HTMLImageElement, StyleImage clients) | intrinsic size change -> `setNeedsLayout`; otherwise `setNeedsPaint` |
| Animation tick | `style::AnimationEngine::updateAnimations(time)` marks animated elements | Local recalc with the Animation/Transition cascade origins; composite-only properties still go through recalc in v1 |
| Scroll | `ScrollableArea::setScrollOffset` | pre-paint and paint only (scroll property node offset, sticky offsets, anchor scroll adjustments), plus scroll-driven animations, IntersectionObserver, `scroll` event |
| Text data change | `RenderingHost::textChanged` and `childrenChanged(TextChanged)` | LayoutText text update -> inline items invalidated -> relayout of the containing block |

`StyleDifference` (computed by the generated `ComputedStyle::diff`) classifies each field change as `reattach`
(display, content, ...), `layout`, `positionedMovementOnly`, `paint`, `composite` (opacity, transform, filter when only
those changed) or none; layout objects map it onto dirty bits. Dirty bits: `needsLayout` (self), `childNeedsLayout`
(propagated to containing blocks), `needsPaint`, `needsPaintPropertyUpdate`, `intrinsicSizesDirty` (propagated to
ancestors whose intrinsic sizes depend on the child). A paint-only change reuses the cached LayoutResult; paint reads
the new style because `PhysicalFragment::style()` returns the layout object's current style (docs/design/layout.md §6).

### 8.3 The event loop

One `web::EventLoop` per Page. Dedicated workers run on the same thread in their own `js::Runtime`, posting their
tasks to the page loop in their own `TaskGroup`. Model (HTML §8.1.7):

1. Pick the runnable task with the lowest global sequence number among all non-suspended queues (UserInteraction
   and Rendering tasks are promoted ahead of others; due timers are promoted into the `Timer` queue with the
   sequence number of their deadline order). This interleaves sources as Chrome does, so a self-reposting parser or
   postMessage loop cannot starve timers. Run it.
2. Microtask checkpoint. There is **one FIFO microtask queue**. With JS on, js installs
   `EventLoop::setMicrotaskEnqueuer`: every C++ microtask (`queueMicrotask(Task)`: MutationObserver delivery, `Promise`
   continuations, custom element backup queue) is enqueued as a QuickJS job (`JS_EnqueueJob` with a trampoline whose
   argument indexes a side table of Tasks), and JS `queueMicrotask` calls `JS_EnqueueJob` directly, so
   `queueMicrotask(b); Promise.resolve().then(a)` runs b then a as the spec requires. The checkpoint loops
   `JS_ExecutePendingJob` until empty, then reports rejected promises. With no enqueuer (JS off) the C++ queue alone
   is drained. The checkpoint after a task uses the microtask runner of that task's `TaskGroup` (a worker task drains
   the worker's runtime). Checkpoints also run when the host execution-context stack (docs/design/js.md §7) returns
   to depth 0 after a callback, and after parser-executed scripts.
3. After-task hook (`setAfterTaskHook`, installed by `browser::Page`): if a rendering opportunity is due, run
   **update the rendering** (8.4).
4. If no task is runnable: run idle callbacks (`requestIdleCallback`) while there is time before the next deadline,
   else wait (`waitForWork`) until the next timer, cross-thread completion or input event.

`TaskGroup` (base/event_loop.h): every Document and every WorkerGlobalScope owns one (`ExecutionContext::taskGroup()`);
`postTask(source, task, group)` and `postDelayedTask(..., group)` tag tasks with it; `cancelAll()` drops a navigated-
away or detached document's tasks (whose lambdas capture raw pointers), `setSuspended(true)` parks them, and
`setMicrotaskRunner` selects the agent's runtime. `EventLoop::clear()` drops everything at Page teardown.

Rendering opportunities: interactive mode at display refresh (SDL vsync, 60 Hz assumed); headless at a fixed virtual
cadence of 16.667 ms whenever rendering is needed (pending rAF callbacks, dirty lifecycle, running animations).
`EventLoop::setVirtualTime(true)` in headless makes time advance only by running timers and frames, so results are
deterministic and long timers do not slow the tool. **Virtual time pauses while work is in flight**:
`browser::Page` installs `EventLoop::setVirtualTimePauser([&]{ return fetcher.inFlightCount() > 0 ||
pendingDecodes > 0; })`; while it returns true, `waitForWork` blocks in real time on the cross-thread condition
variable and does not advance virtual time (Chrome's `pauseIfNetworkFetchesPending` virtual-time policy). So
`setTimeout(check, 3000)` plus a 50 ms XHR completes the XHR first, as in Chrome.

### 8.4 Update the rendering (HTML §8.1.7.3), per fully active document in tree order

| Step | Owner |
|---|---|
| 1. Unblock rendering if render-blocking resources finished; skip documents still render-blocked | browser (Page) |
| 2. Reveal the document (fires `pagereveal` once, before the first rAF) | browser (Page) |
| 3. Flush autofocus candidates | browser focus |
| 4. Run the resize steps (`resize` event when the viewport changed) | browser |
| 5. Run the scroll steps (`scroll`, `scrollend`, pending scroll snapping) | browser scroll |
| 6. Evaluate media queries and report changes (`MediaQueryList` `change` events) | browser + style |
| 7. Update animations and send events (`AnimationEngine::updateAnimations(now)`, animation/transition events, Web Animations `finish` promises); scroll-driven timelines use the scroll snapshot taken at the start of this frame | style animation |
| 8. Run the fullscreen steps | browser |
| 9. Run the animation frame callbacks (rAF list snapshot, timestamp = frame time) | browser Window |
| 10. Update style and layout (`Frame::updateLifecycle(Layout)`) | browser -> style, layout |
| 11. Snapshot scroll timelines (`ScrollTimelineSource`, docs/design/style.md §10); if any snapshot differs from the one step 7 used, update animations again and re-run `updateLifecycle(Layout)` once | style animation + browser |
| 12. Perform pending view transition operations (`browser::ViewTransitionHooks::performPendingOperations`, stub until view-transitions) | browser -> view transitions |
| 13. ResizeObserver loop: `gatherActiveObservationsAtDepth`, `broadcastActiveObservations` (returns the shallowest depth), recalc layout, repeat deeper; `deliverLoopLimitError` when observations were skipped | webapi observers |
| 14. Content-visibility: auto relevance updates | layout |
| 15. Run the update intersection observations steps (`IntersectionObserverController::updateObservations(doc, now)`) | webapi observers |
| 16. Capture view transition old/new state (`ViewTransitionHooks::captureState`, before paint) | browser -> view transitions |
| 17. Pre-paint, paint and raster (`Frame::updateLifecycle(Paint)`, raster, present) | browser -> paint |

### 8.5 Headless settle rule (shared with the Chrome reference tool)

A page is "settled" when: the `load` event has fired on the top document; the fetcher has been idle (no in-flight
requests, no pending web font or image decode) for 500 ms of loop time; then two more rendering opportunities have run.
Timers due within that 500 ms window fire (virtual time advances to them; virtual time does not advance while
fetches or decodes are in flight, section 8.3). A global timeout (default 10 s) forces the dump.
`tools/chrome/chrome_ref.mjs` applies the same rule with CDP (`Page.loadEventFired`, network idle tracked from
`Network.*` events for 500 ms, two `requestAnimationFrame` round-trips, and
`Emulation.setVirtualTimePolicy({policy: "pauseIfNetworkFetchesPending"})` so timers and animated-image frames advance
deterministically as ours do), so both engines dump comparable states.

`--freeze-animations` freezes time-based presentation identically in both tools: ours sets a time scale of 0 on the
DocumentTimeline at document creation (`AnimationEngine::setTimelineTimeScale(0)`; not visible as any
`animation.playbackRate`), pauses SMIL with `pauseAnimations()` + `setCurrentTime(0)` on every SVG root and shows
frame 0 of animated images; Chrome's tool calls CDP `Animation.setPlaybackRate(0)`, then, before the dump,
`pauseAnimations()` and `setCurrentTime(0)` on every `SVGSVGElement`. The caret is never painted in headless dumps on
either side: ours hides it in headless mode, and Chrome's tool adopts a constructed sheet with
`* { caret-color: transparent !important }` (no DOM node is added).

---

## 9. Layout architecture (full spec: docs/design/layout.md)

**Two trees.** A mutable **box tree** of `layout::LayoutObject`s mirrors the flat tree (DOM + shadow trees + slots +
pseudo-elements) after style, with anonymous boxes added where CSS requires them. Layout produces an immutable,
ref-counted **physical fragment tree** (`PhysicalBoxFragment`, `PhysicalLineBoxFragment`, `PhysicalTextFragment`)
rooted at the LayoutView's fragment (the initial containing block). Paint, hit testing, CSSOM View geometry and the
layout JSON read geometry from fragments only, never from the box tree; stacking order and effects come from paint's
PaintLayer tree and property trees, which are built from the box tree (section 10). This is the LayoutNG model, chosen
because fragmentation, caching and writing modes all fall out of it and because it is the model whose rounding Chrome
uses.

**Locating fragments and mapping geometry.** Fragments are immutable, shared, positioned relative to their parent
fragment and have no parent pointer, so every consumer locates them through the box tree: the parent algorithm
records `LayoutBox::offsetInContainerFragment(fragmentIndex)` when it adds a child, and `InlineLayoutAlgorithm`
records `LayoutInline::fragmentRefs()` / `LayoutText::fragmentRefs()` (`InlineFragmentRef {containing box, fragment
index, line index, child index}`). One shared API, `layout/geometry/geometry_mapper.h` (docs/design/layout.md §16),
maps local rects and quads to the viewport: `transformForBox` (transform, translate, rotate, scale, offset-path,
transform-box, transform-origin, the containing block's perspective, zoom) and `mapLocalQuadsToViewport` (ancestor
transforms, scroll offsets, sticky offsets from the positioned package's `StickyConstraints`, anchor scroll
adjustments, fixed positioning, child-frame offsets, optional clipping through the containing-block chain). CSSOM View,
the layout JSON writer, IntersectionObserver, `scrollIntoView`, paint's property-tree builder and hit testing use only
this API, so they agree and run in O(depth) per query instead of re-walking from the root.

**Fragment invariants.** `PhysicalFragment::style()` returns `layoutObject()->style()` (the first-line style for
first-line fragments); builders never capture a style, so a paint-only change that reuses a cached LayoutResult paints
the new style. `InlineItemsData` is held as `RefPtr<const InlineItemsData>`; text fragments keep it alive, so
`PhysicalTextFragment::text()` is valid for the fragment's lifetime. Destroying or detaching a LayoutObject calls
`setNeedsLayout` on its container chain and clears their LayoutResult caches: no fragment reachable from
`LayoutView::rootFragment()` ever points to a destroyed object.

**Box tree rules** (layout-tree package): one `LayoutObject` per element whose computed `display` is not `none` or
`contents` (children of `contents` attach to the nearest ancestor box); `LayoutText` per rendered text node
(whitespace-only text between blocks is dropped per CSS Text white-space processing rules); `::before`, `::after`,
`::marker`, `::first-letter`, `::backdrop`, `::placeholder`, `::file-selector-button` boxes; anonymous block wrappers
for inline content mixed with blocks (CSS 2.1 §9.2.1.1; LayoutNG's block-in-inline: a block inside an inline is laid
out as a block-level item of the inline formatting context); anonymous table boxes (CSS Tables 3 §3.1 fixup, owned
by the table package through `layout/table/table_fixup.h`); ruby fixup; list markers and counters
(`layout/counters/`); top-layer elements re-parented to the LayoutView; form controls lay out their UA shadow trees.
Foreign-namespace boxes (SVG root and children, MathML) are created by factories registered with
`layout::registerLayoutObjectFactory(namespaceURI, fn)` (svg and MathML packages).

**Algorithm interface.** Every formatting context implements
`RefPtr<const LayoutResult> layoutX(const BlockNode&, const ConstraintSpace&, const BlockBreakToken*)` and
`MinMaxSizesResult computeMinMaxSizesX(const BlockNode&, const ConstraintSpace&, MinMaxSizesType)`, declared in
`layout/layout_algorithm.h` and dispatched by `BlockNode::layout()` from `LayoutBox::formattingContextKind()`:
`Block` (block flow including inline formatting contexts, multicol and `display: flow-root`), `Flex` (including
`-webkit-box`), `Grid`, `Table`, `TableRowGroup`, `TableRow`, `TableCell`, `Replaced`, `Fieldset`, `Frameset`,
`MathML`, `Ruby`, `Foreign` (SVG root). `ConstraintSpace` is the immutable input (available and percentage-resolution
sizes in the parent's writing mode, fixed-size flags from flex/grid stretching, BFC offset and exclusion space,
margin strut, clearance, fragmentation state, cache slot). `LayoutResult` is the immutable output (fragment, exclusion
space, BFC offsets, end margin strut, intrinsic block size, status for fragmentation and float re-layout, out-of-flow
descendants). `BlockNode::layout` caches results per (box, cache slot) and reuses them when the space is equal and the
box is clean; `LayoutResult` reuse after a BFC offset change only is allowed when the result has no float or
clearance dependency.

**Intrinsic sizes protocol.** `MinMaxSizes { LayoutUnit min, max }` in the box's own inline axis, cached on the
LayoutBox with a `dependsOnBlockConstraints` flag (true for orthogonal flows, aspect-ratio items with definite block
sizes, flex column / grid items measured with block constraints); the cache is cleared by `intrinsicSizesDirty`.
`min-content`, `max-content`, `fit-content`, `stretch` and `calc-size()` sizing keywords resolve through
`layout/length_utils.h` helpers (`resolveInlineLength`, `computeInlineSizeForFragment`, `computeBlockSizeForFragment`,
`computeReplacedSize`, `computeMinMaxInlineSizes`), which every algorithm uses so sizing is uniform.

**Logical versus physical geometry.** Algorithms compute in logical coordinates of the box's own writing mode
(`LogicalSize`, `LogicalOffset`, `BoxStrut` with inline-start/end, block-start/end; `WritingDirectionMode` = writing
mode + direction). `BoxFragmentBuilder` collects logical child offsets and converts to physical when the fragment is
created (`WritingModeConverter`), so fragments are always physical: offsets relative to the parent fragment's
border-box top-left, sizes as width/height. Orthogonal children (vertical inside horizontal or the reverse) establish
an independent formatting context with available inline size per CSS Writing Modes 4 §7.3. `writing-mode`,
`direction`, `text-orientation`, `text-combine-upright` are supported in every algorithm; `sideways-*` modes too.

**Fragmentation.** Break tokens (`BlockBreakToken` with consumed block size, child tokens and sequence number;
`InlineBreakToken` with item index and text offset) let a box produce one fragment per fragmentainer. Multicol
(`column-count/width`, balancing by iterative layout, `column-span: all` spanners, `column-fill`), `break-before/
after/inside` with break appeal and avoidance, orphans/widows, monolithic content, and out-of-flow descendants in
fragmentation contexts are supported. Paged media (printing) is not a target; `@page` is parsed only.

**Out-of-flow and floats.** Absolutely positioned boxes are propagated up the builder chain as candidates with their
static position and laid out at their containing block by `OutOfFlowLayoutPart` (CSS Position 3 §4 including inline
containing blocks, alignment in abspos boxes, anchor positioning: `anchor()`, `anchor-size()`, `position-area`,
`position-try-fallbacks`, `position-visibility`); fixed boxes use the LayoutView unless an ancestor has a transform,
filter, `contain: layout|paint` or similar. Anchor positioning resolves `anchor()` against the `AnchorQuery` that every
algorithm propagates on its fragments (`PhysicalBoxFragment::anchorQuery()`, Blink's PhysicalAnchorQuery, honouring
`anchor-scope` and tree order); `@position-try` fallbacks are re-cascaded per attempt by
`StyleEngine::styleForPositionTry`, and `AnchorEvaluator` (constructed by `OutOfFlowLayoutPart`) implements
`css::CalcResolver::anchor`. An anchored box whose anchor sits in a scroller records `AnchorScrollData`, which the
geometry mapper and paint apply (Chrome translates the box by the snapshotted scroll offset). Floats are placed in an
`ExclusionSpace` carried through constraint spaces
and results; `shape-outside` shapes the exclusions; BFC block offset resolution, margin collapsing (`MarginStrut`)
and clearance follow LayoutNG's approach (optimistic offset + relayout when floats are encountered).

**Inline layout.** `InlineNode` builds `InlineItemsData` once per block (text content after white-space collapsing
and text-transform, items for text/open/close tags/atomic inlines/floats/out-of-flow/control characters/bidi controls,
an `OffsetMapping` from DOM (Text node, offset) to text-content offsets, bidi levels, script/font runs and shape
results); `LineBreaker` produces `LineInfo` per line (CSS Text 3/4 break opportunities, `white-space-collapse`,
`text-wrap`, `word-break`, `overflow-wrap`, `line-break`, hyphenation, trailing space hanging, letter/word spacing,
reshaping at line edges, `text-wrap: balance|pretty`); `InlineLayoutAlgorithm` builds line boxes (CSS Inline 3 /
CSS 2.1 §10.8 vertical-align and line-height with the strut and quirks-mode rules, `text-align`, `text-align-last`,
`text-justify`, `text-indent`, bidi reordering per UAX #9 L2, `text-overflow`, `line-clamp`, `initial-letter`,
`text-box-trim`). Text fragments reference a `ShapeResultView` (glyph sub-range of a shared shape result) plus their
text-content offsets. Inline items split exactly where Blink's InlineItemsBuilder and RunSegmenter split (bidi level,
script, font orientation, emoji presentation; not font fallback), so our `PhysicalTextFragment`s correspond one to one
to Chrome's LayoutNG text fragment items (the layout JSON depends on this, section 14.2). With `line-height: normal`
every text item contributes the ascent and descent of every font its shape result used (`ShapeResult::usedFonts()`,
rounded the same way), as LayoutNG's `InlineBoxState::ComputeTextMetrics` does: lines with emoji or CJK fallback in a
Latin primary font are taller.

**Container queries.** A size container (`style.isSizeContainer()`) is laid out through `layout::ContainerLayoutHook`
(`layout/container/container_hook.h`), which `BlockNode::layout` calls before child layout: the hook calls
`style::StyleEngine::recalcStyleForContainer(container, ContainerSize)`, runs `LayoutTreeBuilder::update` on the
returned changes and clears the subtree's layout caches; the algorithm then re-enumerates its children (handles
fetched before the hook are invalid). Style never calls layout.

**Scroll containers.** A `LayoutBox` with `overflow` other than `visible`/`clip` owns a `layout::ScrollableArea`
(scroll offset, scroll origin for RTL/bottom-up flows, scrollable overflow rect, snap containers). Headless scrollbars
have zero thickness (section 15). Scroll offsets are applied by paint and by geometry queries, never by layout.

**Units and rounding.** All layout math is `gfx::LayoutUnit` (1/64 px, saturating, Blink truncation rules); text
advances come in as float and are converted with Blink's rules (`LayoutUnit::fromFloatRound` for inline sizes of text,
`fromFloatCeil` where Blink uses ceil, e.g. intrinsic text widths); pixel snapping happens only in paint
(`gfx::pixelSnappedIntRect`) and in `getBoundingClientRect` never (it returns unsnapped LayoutUnit values as floats,
like Chrome).

---

## 10. Paint architecture (full spec: docs/design/paint.md)

**Layers, property trees and traversal.** Painting the fragment tree directly is wrong in the LayoutNG model: an
absolutely or fixed positioned box's fragment is a child of its containing block's fragment, not of its DOM ancestor's,
so `<div style="opacity:.5"><div style="position:absolute">` (containing block further up) would paint the abspos
box at full opacity, and clips would follow fragment nesting instead of the containing-block chain. Paint therefore
follows Blink:
- **PaintLayer tree** (`paint/paint_layer.h`), built from the box tree in pre-paint: a layer for every stacking
  context, positioned box, scroll container and effect box (opacity, filter, backdrop-filter, mix-blend-mode, mask,
  clip-path, `-webkit-box-reflect`, transforms). A layer's parent is the nearest ancestor layer in layout-tree (DOM /
  flat-tree) order. Negative and positive z-order lists are collected from this tree (stable by tree order).
- **Property trees** (`paint/property_trees.h`): `TransformNode`, `ClipNode`, `EffectNode` and `ScrollNode` trees
  built each frame by `PaintPropertyTreeBuilder`. Effects follow DOM/layer ancestry; clips and scroll follow the
  containing-block chain, as in Blink. Transforms, scroll offsets, sticky offsets and anchor scroll adjustments come
  from the layout geometry mapper's functions (`layout::transformForBox`, ScrollableArea offsets,
  `StickyConstraints`, `AnchorScrollData`), never recomputed by paint.
- **Rule** (docs/design/paint.md §3): stacking order and effects come from the PaintLayer tree and the effect tree;
  geometry comes from fragments through the geometry mapper. Each display item references its property-tree state
  (transform, clip, effect node ids); `rasterize` materializes the state changes.
- `paint::paintDocument(const layout::LayoutView&, const PaintOptions&) -> RefPtr<const DisplayList>` walks the
  layer tree in z-order; within a layer it paints fragments in CSS 2.1 Appendix E phases (`PaintPhase`: block
  backgrounds, floats, foreground (inline content, atomic inlines as pseudo-stacking contexts), outlines, mask,
  overlay). Feature painters receive `(const PhysicalBoxFragment&, PhysicalOffset paintOffset, PaintPhase,
  PaintContext&)`: box decorations (`paint/box/`), text (`paint/text/`), replaced content and form controls
  (`paint/replaced/`, `paint/forms/`), scroll containers (`paint/scroll/`), SVG and other foreign content through
  `ForeignPainter` (registered by svg).
- **Stacking-context triggers** (computed style): root; positioned with `z-index` != auto; flex/grid items with
  `z-index`; `opacity` < 1; `transform`/`translate`/`rotate`/`scale`/`perspective`/`offset-path`; `filter`;
  `backdrop-filter`; `mix-blend-mode`; `isolation: isolate`; `clip-path`; `mask`/`mask-border`;
  `-webkit-box-reflect`; `contain: paint|layout|strict|content`; `will-change` naming any of these;
  `container-type: size|inline-size` (it applies layout containment); top layer; `view-transition-name`;
  `position: fixed|sticky`.

**Display list.** A flat vector of `DisplayItem`s with explicit push/pop structure: `Save/Restore`, `Transform`
(affine 2D only; non-affine and 3D go through layers), `ClipRect`, `ClipRoundedRect`, `ClipPath`,
`BeginLayer(paint::LayerParams)/EndLayer`, and draw items (`FillRect`, `FillRoundedRect`, `FillPath`, `StrokePath`,
`DrawBorder` (pre-resolved ring geometry), `DrawImage`, `DrawImageTiled`, `DrawGlyphs`, `DrawBoxShadow`,
`DrawPathShadow`, `DrawChildFrame`, `DrawCanvasBitmap`, `DrawCaret`, `DrawFocusRing`). Display coordinates are CSS px
in the root's coordinate space; `paint::LayerParams` is in CSS px too and `rasterize` converts it to device-space
`gfx::LayerOptions`; the rasterizer applies the device scale factor. The display list is rebuilt each frame in v1;
raster damage is tracked separately (interactive mode).

**Raster layers** (ExtCanvas layers, distinct from PaintLayers). Only effects that cannot be drawn directly create `ExtCanvas` layers (virtual canvases): group `opacity`
(folded into the item's alpha when the group is a single non-overlapping item), `filter`, `backdrop-filter`,
`mix-blend-mode` (and the isolation group it blends within), `mask*`, `clip-path` from images or SVG `<mask>`,
3D transforms with perspective (projective warp), `preserve-3d` contexts (each plane rendered to a layer, sorted by
depth of its center, composited with `drawBitmapProjective`: an approximation of Chrome's BSP sorting), and
`backface-visibility: hidden` checks. 2D transforms never need layers: vector content is drawn under the transform
exactly; images are resampled through the transform (section 10.1 of the capabilities doc).

**Raster backend.** `paint::rasterize(const DisplayList&, gfx::ExtCanvas&, const RasterOptions&)` interprets items
onto an `ExtCanvas`, which is the only layer that touches cpp_canvas. `ExtCanvas` provides everything cpp_canvas lacks
using only its public API, per `docs/cpp_canvas_capabilities.md` section 11:

| Feature | Technique (capabilities §) |
|---|---|
| Solid fills/strokes/clips | native path API with `setFillStyle(Color)`; never string colors (§11.1); boxes pixel-snapped and adjacent edges unioned into one path to avoid AA seams (§4.1, §11.8) |
| Gradients (linear, radial, conic, repeating, color interpolation spaces) | CPU rasterization into a tight RGBA buffer (LUT for linear), `putImageData` into a transparent virtual canvas, then `clip(shape)` + `drawCanvas` at integer offset (§11.2) |
| Images, backgrounds, `object-fit`, `image-rendering` | CPU resample to the exact device size (box/mip down, bilinear/bicubic up, nearest for pixelated), cached; 1:1 integer `drawCanvas`; fractional offsets baked into the resample (§11.3) |
| Transformed images | inverse-map per pixel into a transparent layer over the transformed bounds, AA edges by clipping with the transformed rect path (§11.3) |
| Group opacity | layer + `setGlobalAlpha` + `drawCanvas` (§11.4) |
| Blend modes, `backdrop-filter` | `getImageData` of the backdrop box, CPU blend/filter, replace = `clearRect` (no clip active) + `putImageData`, or a fresh opaque layer (§11.4); backdrop blur uses mirror edges |
| Shadows (`box-shadow` outer/inset/spread, `text-shadow`, `drop-shadow()`) | shape mask in a padded layer, blurred, tinted, composited with the box excluded by an even-odd clip; cached by geometry (§11.5). Sigma per feature as Blink: `box-shadow` and `text-shadow` sigma = blur radius / 2 (`BlurRadiusToStdDev`), `drop-shadow()` likewise, `filter: blur(L)` sigma = L; 3-pass box blur for sigma >= 2, a true separable Gaussian below 2 where the box approximation drifts most (docs/design/paint.md §4) |
| CSS and SVG filters | CPU kernels on layer bitmaps (color matrices premultiplication-aware, Gaussian, morphology, convolution, turbulence, lighting) (§11.6) |
| Text | **default**: an in-tree exact-area-coverage CPU rasteriser (accumulation buffer, signed-area method, 256 coverage levels like Skia) produces per-(font id, glyph, size, x subpixel phase of 1/4 px) alpha masks, cached; a fragment's masks are tinted and composed into a pooled scratch bitmap, written with `putImageData` into a transparent virtual canvas and `drawCanvas`'d at an integer position. cpp_canvas's 5-sub-scanline fill (coverage steps of 0.2, §4.1) is only the fallback (`RasterOptions::exactCoverage = false`). Color glyphs as bitmaps or COLR layers (§11.7). The same rasteriser fills small paths (border rings, rounded rects) when `RasterOptions::exactCoverage` is set |
| Rounded and elliptical radii, border styles | `Path2D` from per-corner ellipse arcs with the CSS radius-scaling rule; borders as even-odd rings; dashed/dotted via line dash with Chrome's dash geometry (§11.8) |
| Overflow clips | geometric culling for rectangular clips of rect/image content; `clip(Path2D)` otherwise; clips applied at scroller level (§11.9) |
| 3D transforms | layer + CPU projective warp (`drawBitmapProjective`) (§11.9) |

`gfx::CanvasCaps` (filled per backend) records which native shortcuts the emscripten backend could take (blend modes,
filters, shadows, smoothing); the default policy is **parity**: the CPU technique on both backends, so native and web
output match. Cost rules from the capabilities doc are binding: work on tight device boxes, pool virtual canvases, cache
gradients, blurred masks and resampled images by parameters, and never call cpp_canvas string setters,
`setGlobalCompositeOperation`, `setFilter`, `setShadow`, `arcTo`, `strokeText`, `isPointInStroke`, `Canvas::fillText`,
or `drawCanvas` under rotation/mirroring/fractional positions.

**Hit testing.** `paint::hitTest(const layout::LayoutView&, gfx::LayoutPoint pointInViewport, const HitTestRequest&,
HitTestResult&)` walks the same PaintLayer tree in reverse paint order and uses the same property trees (inverse
transforms, clips along the containing-block chain), respects `pointer-events`, `visibility`, `inert`, border radii
and foreign geometry (svg's `ForeignPainter::hitTest`); results carry the inner node, the local point, the text
offset for `caretPositionFromPoint`, and the scrollbar/resizer part (none headless). `elementFromPoint`,
`elementsFromPoint` and `caretPositionFromPoint` live in `paint/hit_test/hit_test.h`.

---

## 11. Text

**Font discovery (macOS).** `FontDatabase::ensureScanned()` enumerates `/System/Library/Fonts`,
`/System/Library/Fonts/Supplemental`, `/Library/Fonts`, `~/Library/Fonts` (and `/System/Library/AssetsV2` font assets
are not scanned). TTC/OTC collections expand to one `FaceRecord` per face. Per face it reads only the table directory,
`name` (IDs 1/2/4/6/16/17, Windows-Unicode records preferred, Mac Roman fallback), `OS/2` (weight, width class,
fsSelection, typo metrics and `USE_TYPO_METRICS`), `post` (italic angle, fixed pitch), `fvar` (axes and named
instances), presence of `COLR/CPAL/sbix/CBDT/SVG `, and a coverage summary from `cmap`. Scanning the ~370 system font
files must stay under 150 ms. Formats loaded on demand by `FontData`: TrueType `glyf` (simple and composite, correct
2x2 component transforms), OpenType CFF (Type 2 charstrings, local/global subrs, seac accented characters; hints
ignored), CFF2 (blend operators), variable fonts (`fvar`, `avar`, `gvar` with IUP, `HVAR`/`VVAR`/`MVAR`, CFF2
`ItemVariationStore`) through `FontData::instance(coords)`, color fonts (COLRv0 layers, COLRv1 paint graph with
linear/radial/sweep gradients, transforms and composite modes, CPAL palettes; `sbix` PNG/JPEG strikes as used by Apple
Color Emoji; `CBDT/CBLC`; SVG-in-OpenType is drawn with the svg module when available, else falls back to outlines),
WOFF 1.0 (zlib per table) and WOFF 2.0 (brotli, transformed `glyf`/`loca`/`hmtx` reconstruction).

**Matching.** Web fonts (`@font-face`) use CSS Fonts 4 §5.2 (`font-width`, `font-style`, `font-weight` with the
400/500 rule). **Installed fonts follow Blink on macOS, not §5.2** (`font_matcher_mac.mm`): match the family name
(case-insensitive, typographic and legacy names), else the PostScript name, else the full name; then pick the face
by AppKit traits with AppKit's weight-distance mapping (so `font-weight: 500/600` on Helvetica Neue or Avenir picks
the face Chrome picks); `system-ui` is the font `CTFontCreateUIFontForLanguage` returns (SF Pro, `.AppleSystemUIFont`).
Generic families map to Chrome's macOS defaults (section 15 is the single source). The reference is not an assumed
table: `chrome_ref.mjs --fonts` records CDP `CSS.getPlatformFontsForNode` (familyName, postScriptName, glyphCount)
for every text-bearing element, and fonts-database's acceptance compares our choice with that dump. Variable faces
match by axis ranges and get `wght`/`wdth`/`slnt`/`ital`/`opsz` coordinates (auto `opsz` = used font size,
`font-optical-sizing: auto`). Synthesis per `font-synthesis`: bold by
outline emboldening with Skia's fake-bold factor (outset interpolated from size/24 at 9 px to size/32 at 36 px) and
italic by a -0.25 x-skew (14 degrees), matching Chrome.

**@font-face.** `style::FontFaceSet` (per document, implements `fonts::WebFontProvider`) builds `FontFace`s from
`@font-face` rules and the FontFace API: `src` alternatives in order (`local()` by full or PostScript name through
FontDatabase; `url()` filtered by `format()`/`tech()`), fetched through the loader in CORS mode for cross-origin URLs,
decoded by `FontData::loadFromMemory` (sniffs sfnt/ttcf/WOFF/WOFF2); `unicode-range` splits a family into faces chosen
per character; `font-display` periods (block 3 s, swap, fallback 100 ms + 3 s, optional) with invisible text during the
block period (`FontList::isLoadingFallback`: layout uses the fallback's metrics, paint draws it transparent);
descriptor overrides (`size-adjust`, `ascent-override`, `descent-override`, `line-gap-override`) reach the `Font` as
`MetricsOverride` (FontData stays shared; the FontCache key includes the override). Font
loads started before the load event delay it (Chrome behaviour), so headless dumps see loaded fonts. A completed load
bumps the font generation and invalidates affected FontLists.

**Shaping.** The reference is **HarfBuzz** at the version vendored in Chrome 155: Chrome shapes with HarfBuzz on
macOS, not CoreText, so CoreText glyph dumps are never an oracle (CoreText applies `trak`, its own morx/GSUB
preference and different defaults). Oracles are Chrome `measureText` widths and, when `hb-shape` exists on the
machine, its output. Itemization (`fonts::itemize` with `ItemizeOptions`): bidi levels from `unicode::resolveLevels`,
script runs (UAX #24 with Common/Inherited resolved to the surrounding script and paired-bracket handling), text
orientation (vertical-mixed text split into upright and sideways runs), small-caps segmentation, emoji presentation
(VS15/VS16, emoji sequences, `font-variant-emoji`), font runs from `FontList::fontForCluster` with grapheme clusters
kept in one font and locale-sensitive CJK fallback. Each run is shaped by `fonts::shape()` with the options from
`fonts::shapeOptionsFor(FontDescription, ...)`: OpenType layout (GSUB lookup types 1-8, GPOS 1-9, GDEF classes and
mark filtering, feature selection by script/language, CSS `font-feature-settings`, `font-variant-*` mapped to feature
tags, `font-kerning`, `letter-spacing` disabling optional ligatures) with script shapers (Arabic joining, Hebrew, Indic
syllables per the OpenType Indic and Universal Shaping Engine models, Khmer, Myanmar, Thai/Lao, Hangul jamo), or Apple
Advanced Typography (`morx` rearrangement/contextual/ligature/noncontextual/insertion, `kerx`/`kern`, `trak` tracking)
selected by HarfBuzz's planner rules (`hb-ot-shape` plan selection, copied into the `shaper.h` comment): `morx` is
applied whenever the font has it in horizontal text, and in vertical text only when the font has no GSUB (HarfBuzz
`_hb_apply_morx`; Chrome measures Arial Hebrew, Apple SD Gothic Neo and Lucida Grande UI as with morx); `kerx` only when
GPOS is not applied; `trak` is applied for track 0 at the font size in CSS px when the font has both `trak` and `STAT`
(HarfBuzz 11+; Chrome tracks SF, see `tests/probes/shaping-aat/widths.chrome.json`); the legacy `kern` table is applied
only for shapers with fallback positioning (HarfBuzz 12+); otherwise a default path (cmap + hmtx). Vertical text enables
only `vert`, not `vrt2`. Kerning is on by default
(`font-kerning: auto` kerns on macOS). Output advances are unrounded floats (Chrome on
macOS uses subpixel positioning); clusters are UTF-16 offsets; `safeToBreakBefore` flags let line breaking split
without reshaping.

**Fallback.** Per cluster: the CSS family list in order, then system fallback. Chrome on macOS takes system
fallback from the CoreText cascade list (`CTFontCreateForString`), not a per-script preference table, so ours is
data measured from Chrome: fonts-database runs probe pages for every Unicode block, script and weight through
`chrome_ref.mjs --fonts` (CDP `CSS.getPlatformFontsForNode`) and stores the result in
`src/fonts/mac/chrome_fallback.json` (block/script x weight x style x locale -> PostScript name). Then a coverage scan
of all faces, then `.notdef` from the primary font (Chrome shows a LastResort box; we draw the primary font's
`.notdef`). Results are cached per (FontDescription, script, code point block).

**Metrics.** `fonts::ScaledMetrics` follows Chrome on macOS (`SimpleFontData::PlatformInit` over Skia's CoreText
scaler, i.e. `CTFontGetAscent/Descent/Leading`): ascent/descent/lineGap always from `hhea` on macOS (OS/2
`USE_TYPO_METRICS` is ignored; verified by a probe web font whose typo and hhea metrics differ), each rounded to
integer px, except that ascent and descent stay unrounded when `-ascent < 3` or `ascent + descent < 2` (Blink's
subpixel_ascent_descent path for tiny fonts); for the families Times, Helvetica
and Courier the ascent is increased by `round(0.15 * (ascent + descent))` (the long-standing WebKit/Blink adjustment;
it is why 16 px Helvetica reports ascent 14 / descent 4 in Chrome versus `hhea` 12.3/3.7, capabilities §5.4); line
gap rounded; `line-height: normal` = ascent + descent + lineGap of the primary font, enlarged per text item by the
metrics of every fallback font its shape result used (section 9); x-height from OS/2 `sxHeight` or the `x` glyph
bounds; cap height likewise; underline position/thickness from `post`; `ch` from the `0` advance, `ic` from U+6C34;
`avgCharWidth`/`maxCharWidth` from OS/2 for text-field sizing (Blink's `PreferredContentLogicalWidth` adds
`maxCharWidth - avgCharWidth` unless the family is on its `HasValidAvgCharWidth` exclusion list); ideographic and
hanging baselines scaled for canvas `TextMetrics`.
These rules are verified against Chrome measurements on the text corpus by the fonts-database package.

**Painting text.** Glyph paths come from `Font::glyphPath` (px, y down, cached per font); `paint/text` batches every
glyph of a text fragment into one `ExtCanvas::drawGlyphs` call (one fill per fragment and color); the baseline is
snapped to the device pixel grid and x keeps subpixel positions (Chrome macOS). Decorations (underline, overline,
line-through, thickness/offset/position, `text-decoration-skip-ink: auto` via glyph intersection), emphasis marks,
`text-shadow`, `-webkit-text-stroke` (real outline strokes), `::selection` and `::highlight()` painting, caret, color
glyphs (bitmaps via `drawBitmap`, COLR via `FontData::paintColorGlyph`). Glyph coverage comes from the exact-area
rasteriser (section 10 table), so edges match Chrome's 256-level coverage; a coverage gamma LUT, calibrated on the
corpus, applies on top behind `RasterOptions::textContrastBoost` (default on for parity, off for unit tests), because
native grayscale AA is 10-14% lighter than Chrome's macOS text (capabilities §5.5).

**Line breaking and hyphenation.** UAX #14 with CSS Text 3/4 tailorings (`line-break` strictness tables, CJK rules,
`word-break: break-all|keep-all|break-word|auto-phrase`, `overflow-wrap`), soft hyphens and `hyphens: manual`;
`hyphens: auto` needs dictionaries that are not vendored and behaves as `manual` (documented deviation).

---

## 12. Loading

- **Schemes**: `file:` (local files; directory listings not supported), `data:` (`url::processDataURL`), `blob:`
  (`loader::BlobRegistry`, origin-scoped), `about:blank` / `about:srcdoc`, `http:`/`https:` through libcurl when
  `CPP_HTML_ENABLE_CURL` (otherwise network error), `javascript:` (navigation only, handled by browser).
- **HTTP**: a dedicated network thread runs `curl_multi` (HTTP/1.1 and HTTP/2, TLS via the system's libcurl). Redirects
  are handled by our code (`CURLOPT_FOLLOWLOCATION` off) so Fetch rules apply (method rewriting, CORS on each hop,
  20-hop limit, `Referer` per referrer policy). Content decoding (`gzip`, `deflate`, `br`) is ours (`codec`), raw
  bytes from curl. 6 connections per host, priority by resource type. Completions go back through
  `EventLoop::postCrossThread`; clients always run on the main thread and receive response, then streamed chunks,
  then finish/fail.
- **Cache**: `loader::MemoryCache` per fetcher with Cache-Control/Expires/ETag/Last-Modified revalidation; no disk
  cache. Same-URL requests within a document share a Resource.
- **Cookies**: `loader::CookieJar` (RFC 6265bis: Domain/Path/Secure/HttpOnly/Max-Age/Expires/SameSite, cookie
  prefixes), in-memory per Page; `document.cookie` goes through `documentCookie`/`setDocumentCookie`. No public suffix
  list is vendored: domain cookies for single-label hosts and IP addresses are rejected, everything else is accepted
  (documented deviation).
- **MIME sniffing**: WHATWG MIME Sniffing (`sniffMimeType`) for navigations (HTML/XML/text/image/PDF detection) and
  images; `X-Content-Type-Options: nosniff` honoured; scripts and stylesheets require correct types for http(s)
  (strict MIME checks as Chrome), lenient for `file:`.
- **Encodings** for HTML: BOM, then transport `charset`, then `<meta>` prescan of the first 1024 bytes, then the
  parent frame's encoding for same-origin iframes, then Chrome's detector approximation: if the first 4 KB are valid
  UTF-8 and contain non-ASCII use UTF-8, otherwise windows-1252 (Chrome runs a full statistical detector; this
  approximation matches it on UTF-8 and Latin-1 content). Late `<meta charset>` triggers the reparse restart in
  `HTMLDocumentParser`. CSS: BOM, `@charset`, `charset` attribute on `<link>`, referring document encoding.
- **Security model for files**: as Chrome's defaults: `file:` documents have opaque origins; `fetch`/XHR of `file:`
  URLs from `file:` pages fail with a network error; subresources (`<img>`, `<script src>`, `<link>`, `<iframe>`,
  CSS `url()`, `@font-face` same-directory loads) of `file:` URLs load. Tests needing fetch/XHR use
  `tools/http_test_server.py` (routes are contributed per package as `tests/http_routes/<package>.py`).
- **Chrome parity for `file:` storage**: Web Storage, IndexedDB and BroadcastChannel key every `file:` document by the
  shared storage key `"file://"` (`ExecutionContext::storageKey()`), so `localStorage` works on file pages as in
  Chrome (theme toggles in head scripts must not throw). `location.origin` and `URL.origin` serialize `file:` URLs as
  `"file://"` (Chrome), while `self.origin` stays `"null"`; fetch/XHR restrictions stay as above.
- **Render blocking**: stylesheets in `<head>` (and `blocking=render`) block rendering
  (`Document::renderBlockingResourceCount()`); script-blocking style sheets (HTML "has a style sheet that is blocking
  scripts", `Document::scriptBlockingStyleSheetCount()`) delay parser-blocking script execution; parser-blocking,
  `async`, `defer` and module scripts are ordered by `html::ScriptRunner` (section 3.10); images and fonts never block
  parsing (fonts block text paint only during the block period).
- **Images**: `loader::ImageResource` decodes on completion through `codec::decodeImage` (worker pool optional,
  main-thread default), exposes `gfx::Image` and intrinsic size, notifies observers (`ImageResourceObserver`), and
  delegates SVG to a factory installed by svg (`setSVGImageFactory`). Animated images advance by document timeline time.

---

## 13. Browser model (full spec: docs/design/browser.md)

- **Objects**: `browser::Page` owns the `EventLoop`, the `loader::ResourceFetcher`, the `js::Runtime`, the
  `FocusController`, `PageSettings` and the main `Frame`. A `Frame` (browsing context) implements
  `dom::DocumentHost`; it owns its current `Document` (RefPtr), `style::StyleEngine`, `layout::LayoutView`, `Window`
  (the global, an EventTarget) and the window's `js::Realm`, its `FrameLoader`, its viewport `ScrollableArea` and its
  child frames. One Window per Document, except the initial about:blank replacement (HTML §7.4).
- **Navigation**: `FrameLoader::navigate(NavigationRequest)` -> fetch (or srcdoc/about:blank/javascript:) -> response
  handling by MIME type (HTML, XML/XHTML, SVG, `text/plain`, images and media as synthesized documents, others
  ignored) -> new Document + Window + Realm -> stream bytes into `html::HTMLDocumentParser` (or the XML parser) ->
  session history entry -> `DOMContentLoaded`, `load`, `pageshow`. Fragment navigations scroll to the target and update
  `:target` and `hashchange`; `history.pushState/replaceState/back/forward/go`, `popstate`; `location` setters;
  `<meta http-equiv=refresh>` with delay 0 is followed (others are ignored in headless for determinism); form
  submission (GET/POST, `target`); `window.open` and `target=_blank` create no new top-level windows in headless (return
  null / ignored).
- **iframes**: `HTMLIFrameElement` asks the `html::FrameOwnerHost` (installed by browser) for a child Frame; the child
  has its own Document, Window and realm in the same runtime; same-origin access via `contentDocument`/`contentWindow`
  returns the target global directly. Cross-origin access returns `CrossOriginWindowProxy` / `CrossOriginLocation`
  objects (exotic classes, docs/design/js.md §4) created per (accessing realm, target Window) and cached on the target
  Frame; they allow only the HTML §7.2.3 cross-origin properties: `postMessage`, `location` (setter, `replace`),
  `closed`, `frames`, `length`, `parent`, `top`, `opener`, `window`, `self`, `close`, `focus`, `blur`, indexed child
  frames (browser-navigation owns them). `file:` pages have opaque origins, so every `file:` iframe is cross-origin
  and this path runs on the file corpus. **Deviation**: QuickJS has no WindowProxy, so `iframe.contentWindow` is a
  different object after the child navigates; stale references behave as detached windows (section 6.9). Sizing as a
  replaced element (300x150 default); painting nests the child's display list clipped to the content box; the child's
  load delays the parent's load event.
- **Viewport**: ICB = viewport size in CSS px; device scale factor from settings; `<meta name=viewport>` ignored
  (desktop); `visualViewport` equals the layout viewport; page zoom 1 (interactive mode may zoom).
- **Scrolling**: the viewport scroller (`document.scrollingElement`) and every scroll container share
  `browser::ScrollManager` logic: programmatic scroll APIs, `scroll-behavior: smooth` animations over frames,
  `scrollIntoView`, scroll snapping (CSS Scroll Snap 1), scroll anchoring (CSS Scroll Anchoring 1), `scroll`/
  `scrollend` events in the update-the-rendering steps, wheel and keyboard scrolling in interactive mode.
- **Input to DOM events**: `browser::EventHandler` converts platform input (SDL in html_view, emscripten in html_web,
  synthetic `browser::InputEvent` from tests) to Pointer Events and UI Events: hit test (`paint::hitTest`), hover/active
  chains (`Document::setHoverElement/setActiveHoverElement`, `:hover`/`:active` invalidation), `pointer*`/`mouse*`/
  `click`/`auxclick`/`dblclick`/`contextmenu` with click counts, `wheel`, `keydown`/`keypress`/`keyup` with key/code
  values, `beforeinput`/`input`, composition events, drag-to-select; default actions (link activation, form submission,
  checkbox/radio toggling, label activation, focus, text selection, caret movement, scrolling).
- **Focus**: `browser::FocusController`: sequential navigation (tabindex order, shadow scopes, `delegatesFocus`),
  `focus()`/`blur()`, focus fixup when the focused element is removed or becomes inert, `autofocus`, `:focus-visible`
  heuristics (keyboard-initiated or script focus after keyboard), `focus`/`blur`/`focusin`/`focusout`, window focus.
  The headless page has system focus (`document.hasFocus()` is true), like Chrome headless.
- **Selection and editing**: `dom::Selection` (Range-based) is the model; `browser::Editor` maps between DOM positions
  and layout (OffsetMapping, hit test text offsets), moves carets by grapheme/word/line, edits `<input>`/`<textarea>`
  inner editors and `contenteditable` hosts (insertText, delete, line breaks, paragraphs), fires `beforeinput`/`input`,
  implements an `execCommand` subset and an in-process clipboard; paint draws `::selection` highlight and the caret.
- **Headless CLI**: `apps/html_render` drives `browser::HeadlessRenderer` (load, settle per §8.5, write PNG and layout
  JSON). Section 14.3 lists its options.
- **Interactive window**: `apps/html_view` uses `browser::InteractiveWindow` on an engine thread and a compositor on the
  UI thread (docs/design/compositor.md), with its own SDL2 presenter (not cpp_canvas's `Window`, which is not HiDPI and
  lacks input, capabilities §7 and §11.12): `SDL_WINDOW_ALLOW_HIGHDPI`, DSF = output/window size, full
  key/IME/clipboard/cursor mapping, resize without content loss. The page is recorded for an interest rect around the
  viewport, split into composited layers (scrolling contents, fixed, sticky, the scrollbar), rasterized in kept tiles and
  composed with `SDL_RenderCopy`; the compositor scrolls the root itself unless a main-thread scrolling reason applies, and
  pages it cannot layer fall back to damage-rect repaint of one texture.
- **Emscripten**: `apps/html_web` runs the same engine, JavaScript included, in WebAssembly (docs/design/browser.md
  §8.1): `browser::WebHost` on the page's main thread, driven by `emscripten_set_main_loop` at the browser's rAF, paints
  html_view's damage path into the page's `<canvas>` through cpp_canvas's browser backend and takes the host page's DOM
  input through the EventHandler. http(s) goes through libcurl and mbedTLS built for wasm and Emscripten's
  WebSocket-to-POSIX socket proxy (`-sPROXY_POSIX_SOCKETS`), with transfer pthreads on blocking sockets
  (`loader/http/network_thread_web.cpp`); `tools/web/server.mjs` (Node, no dependencies) serves it cross-origin
  isolated and implements the proxy protocol on the same port: loopback by default (an access key or `--public`
  otherwise), token, Origin and Host checks, an egress filter on the connected address (ports 80/443 of public
  addresses), resource limits, HTTPS. Fonts: the build machine's own (`CPP_HTML_WEB_FONTS=system`, not redistributable)
  or fetched openly licensed ones (`open`, required by the `html_web_dist` dist folder). A page that is not
  cross-origin isolated (plain HTTP from another machine: no SharedArrayBuffer) gets `html_web_st`, the same sources
  built without `-pthread` (a second configuration in `<build>/st`): libcurl non-blocking on one curl_multi on the
  main thread, pumped between frames, its connections streams of the server's relay (`/relay`,
  `tools/web/relay.mjs`: one WebSocket per page, credit flow control, names resolved and egress-checked by the server)
  through `--wrap` shims of connect/send/recv/poll/getsockopt (`loader/http/network_thread_web_st.cpp`); the worker
  pool runs its items as tasks of the reply loop. shell.html picks the build by `crossOriginIsolated`; both load
  `html_web.data`.

---

## 14. Layout JSON: the shared fidelity format

`html_render --layout` (C++: `layout::dumpLayoutJson`) and `tools/chrome/chrome_ref.mjs --layout` (JS:
`tools/chrome/layout_dump.js` evaluated in the page through CDP, plus CDP `DOMSnapshot.captureSnapshot` for text
fragments, pseudo-elements and frames) emit the same structure. It is the primary fidelity metric, so both producers
follow this section exactly; `html_compare layout` consumes it. Schema version 1 below is final before any
reference is generated (wave 0); later changes bump `version`.

### 14.1 Schema (version 1)

```jsonc
{
  "format": "cpp_html-layout",           // constant
  "version": 1,                           // bump on any incompatible change (compare refuses mismatches)
  "generator": "html_render 0.1",         // or "chrome 155.0.8059.80" (run_pages warns when it differs from the installed Chrome)
  "url": "file:///Users/darren/cpp_html/tests/pages/basic/blank.html",
  "viewport": { "width": 1280, "height": 720, "deviceScaleFactor": 1 },
  "document": {
    "scrollWidth": 1280, "scrollHeight": 720,   // document.scrollingElement.scrollWidth/Height
    "scrollX": 0, "scrollY": 0,                 // window.scrollX/Y at dump time
    "compatMode": "CSS1Compat",                 // or "BackCompat"
    "title": "Blank page"
  },
  "styleProperties": ["display", "position", "..."],   // names, in the order used by every node's "style" array
  "nodes": [
    {
      "index": 0,                       // position in this array (document order, pre-order)
      "parent": -1,                     // index of the parent element's entry; -1 for the document element
      "path": "/html[1]/body[1]/div[2]",// see 14.2
      "tag": "div",                     // localName
      "ns": "svg",                      // only for non-HTML namespaces: "svg" | "math" | "other"
      "id": "main",                     // only when the id attribute is present
      "class": "card wide",             // only when the class attribute is present (attribute value, verbatim)
      "box": [8, 8, 1264, 18],          // [x, y, width, height]: getBoundingClientRect() + (scrollX, scrollY);
                                        // null when getClientRects() is empty (display:none, display:contents,
                                        // inside display:none, <head> content, not rendered)
      "rects": [[8, 8, 40, 18], [8, 26, 12, 18]], // getClientRects() + scroll; omitted when it is exactly [box]
      "scroll": [0, 0, 1264, 400, 1264, 200],     // scroll containers only (computed overflow-x or overflow-y is
                                        // auto|scroll|hidden): [scrollLeft, scrollTop, scrollWidth, scrollHeight,
                                        //  clientWidth, clientHeight]
      "style": ["block", "static", "..."],  // getComputedStyle(el).getPropertyValue(name) for styleProperties
      "text": [                          // one entry per child Text node that has rendered fragments
        { "child": 0,                    // index of the Text node in el.childNodes
          "length": 11,                  // text.data.length (UTF-16 code units)
          "fragments": [[8, 8, 85.3, 18, 0, 11]] } // [x, y, w, h, start, end], see 14.2
      ],
      "pseudo": [                        // generated boxes of this element that have a box (omitted when none)
        { "type": "::before",            // ::before | ::after | ::marker | ::first-letter | ::backdrop | ...
          "box": [8, 8, 12, 18],
          "text": [[8, 8, 12, 18]] }     // rects of generated text (content strings, counters, marker text)
      ],
      "fonts": [{ "family": "Helvetica", "postScriptName": "Helvetica", "glyphs": 11 }]  // only with --fonts
    }
  ],
  "frames": [                            // child frames (iframe/frame/object documents), omitted when none
    { "ownerIndex": 12,                  // index in "nodes" of the frame owner element
      "document": { "...": "..." }, "nodes": [ "..." ], "frames": [] }   // nested, coordinates in TOP-document space
  ]
}
```

### 14.2 Rules both producers follow

- **Nodes**: every Element in the document's node tree in document order, starting at `document.documentElement`.
  `<template>` contents are never included. `<head>` and its descendants are included (with `box: null`). With
  `--shadow` (both tools), the children of open shadow roots follow their host's light-tree children, with a path
  segment `#shadow-root` (`/html[1]/body[1]/my-card[1]/#shadow-root/div[1]`); closed roots are never included.
- **Pseudo-elements**: Chrome side from `DOMSnapshot` (`pseudoType` and the layout tree); ours from the PseudoKey
  layout objects. `html_compare` matches them by (path, pseudo type).
- **Frames**: every child frame's document (Chrome: DOMSnapshot `contentDocumentIndex`; ours: the child Frame's
  dump), with coordinates in top-document space; matched by owner path.
- **Path**: `/` + segments from the document element down; each segment is `name[k]` where name is the localName
  (prefixed `svg:` or `math:` for those namespaces) and k is the 1-based index among the parent's element children with
  the same namespace and localName. Always include `[k]`.
- **Numbers**: every geometric value is first rounded to the nearest 1/64 px, then printed as the shortest decimal
  that round-trips (JS `Number.prototype.toString`; C++ `ecmaScriptNumberToString`). Multiples of 1/64 are exact.
  (Style strings are not numbers: they are Chrome's CSS serializations, 6 significant digits, css.md §7.)
- **Document coordinates**: client rects plus `(scrollX, scrollY)`. Dumps are taken at scroll position (0, 0) unless
  the page scrolled itself (fragment URL, script), in which case the same offset applies to both producers.
- **Text fragments**: one entry per LayoutNG text fragment item. Chrome side: CDP
  `DOMSnapshot.captureSnapshot({computedStyles: [], includeDOMRects: true})`; its `layout.textBoxes` give
  `{layoutIndex, bounds, start, length}` per fragment item, which corresponds directly to our `PhysicalTextFragment`;
  `layoutIndex` maps to the Text node through `layout.nodeIndex`. w0-chrome-tools verifies once whether `start` is a
  DOM offset or a LayoutText (post-white-space-collapsing) offset and, if the latter, maps it to DOM offsets with a
  Range probe; the rule is recorded in `layout_dump.js`. `bounds` are converted to document coordinates with the same
  rule as boxes. Our side: one entry per `PhysicalTextFragment` of the node's LayoutText (no merging), rect = the
  fragment's border box mapped through the geometry mapper (bounding box of the transformed quad), `[start, end)` =
  the fragment's text-content range mapped to DOM offsets with `OffsetMapping`. Inline items split where Blink's do
  (section 9), so counts match. The per-grapheme `Range.getClientRects()` method is kept only as a fallback for pages
  where DOMSnapshot fails (recorded in the reference's `generator` field); there is no length limit.
- **Style properties**: default list (overridable with `--style-props`): `display, position, float, clear,
  box-sizing, width, height, margin-top, margin-right, margin-bottom, margin-left, padding-top, padding-right,
  padding-bottom, padding-left, border-top-width, border-right-width, border-bottom-width, border-left-width,
  writing-mode, direction, color, background-color, font-family, font-size, font-weight, font-style, line-height,
  text-align, white-space, visibility, opacity, z-index, overflow-x, overflow-y, transform`. Values are the
  getComputedStyle resolved-value strings.
- **Fonts** (`--fonts` only): Chrome side from CDP `CSS.getPlatformFontsForNode` for every text-bearing element; ours
  from the fonts actually used by the element's text fragments. Compared and reported separately (fonts-database
  acceptance), never part of the geometry pass.
- Output is compact JSON with one node per line (newline after each element of `nodes`), so reference files diff well
  and cost one line per element against the line budget.

### 14.3 Tools

```
html_render <url|path> [-o out.png] [--layout out.json] [--width 1280] [--height 720] [--dpr 1] [--full-page]
            [--no-js] [--timeout 10] [--settle-ms 500] [--freeze-animations] [--color-scheme light|dark]
            [--reduced-motion] [--style-props a,b,c] [--no-style] [--no-text] [--shadow] [--fonts] [--real-time]
            [--user-agent UA] [--script-test test.js] [--probe probe.js --out result.json] [--input events.json]
            [--deterministic] [--dump-dom] [--log-level error|warn|info]
   exit 0 ok, 1 load failure or failing script test, 2 usage (unknown or unimplemented option), 3 timeout
   (outputs still written)
   --script-test: loads the page (default about:blank), injects tests/bindings/harness.js, runs the file after the
     load event, drains microtasks and virtual timers, prints PASS/FAIL lines, exits 1 on any FAIL or when zero tests ran
   --probe: after settle, evaluates the script (a function body; may return a Promise) and writes its JSON result
   --input: dispatches the listed synthetic pointer/key events (same JSON as chrome_ref) before the probe or dump

node tools/chrome/chrome_ref.mjs <url|path> [-o ref.png] [--layout ref.json] [same sizing/settle/style flags]
            [--shadow] [--fonts] [--probe probe.js --out result.json] [--input events.json]
            [--batch <dir>]       # writes <name>.ref.png and <name>.ref.json next to every <name>.html under dir
   Chrome: $CHROME or "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome", launched with
   --headless=new --hide-scrollbars --force-device-scale-factor=<dpr> --window-size=<w>,<h> --disable-lcd-text
   --force-color-profile=srgb --font-render-hinting=none --disable-gpu --no-first-run --no-default-browser-check
   --disable-extensions --mute-audio --remote-debugging-port=0 --user-data-dir=<tmp>; CDP via Node's built-in
   WebSocket: Emulation.setDeviceMetricsOverride, Emulation.setVirtualTimePolicy, Page.navigate, settle rule (§8.5),
   Runtime.evaluate(layout_dump.js), DOMSnapshot.captureSnapshot, CSS.getPlatformFontsForNode (--fonts),
   Runtime.evaluate(probe, awaitPromise, returnByValue) (--probe), Input.dispatchMouseEvent/KeyEvent (--input),
   Page.captureScreenshot {format: "png", captureBeyondViewport: fullPage}.
node tools/chrome/probe_properties.mjs --out src/css/properties/chrome_properties.json
   # Chrome's property list: getComputedStyle(document.body) names, CSS.supports for every webref name, shorthand
   # expansions via el.style, initial computed values

html_compare layout <ours.json> <ref.json> [--tolerance 1] [--json] [--max-report 20]
html_compare image  <ours.png> <ref.png> [--channel-tolerance 24] [--threshold 0.02] [--diff diff.png] [--json]
html_compare page   <dir/name>            # both, using name.actual.* versus name.ref.*

python3 tools/run_pages.py --render <html_render> --compare <html_compare> --pages tests/pages [--area css]
            [--glob 'stack-*'] [--min-pass-file tests/pages/<area>/threshold.txt]   # used by the ctest "reference_pages"
```

Probe files are `tests/probes/<package>/*.js` (a function body returning JSON-serializable data) with an optional
`*.html` page; Chrome results are stored as `*.chrome.json` next to them and compared by the owning package's unit
test or by `html_render --probe` output. Corpus pages are named `<feature>-<nn>.html` (`block-margin-03.html`,
`stack-zindex-02.html`) so subsets can be selected with `--glob`.

### 14.4 Comparison semantics and metrics

- Nodes are matched by `path`; pseudo entries by (path, type); frames by owner path; unmatched nodes on either side
  count as failures.
- A node **passes geometry** when `box` is null on both sides or each of the four numbers differs by at most the
  tolerance (default 1.0 px); `rects` (defaulting to `[box]`) have equal counts and each passes; `scroll` (if present
  on either side) passes element-wise; every `text` entry (matched by `child`) has equal fragment counts, each
  fragment rect within tolerance and equal `[start, end]`; and every `pseudo` entry passes the same box/text rules.
- Style strings are compared exactly and reported separately (`styleMatch`), never part of the geometry pass.
- Per page: `nodePassRate` = passing nodes / compared nodes; `textPassRate`; `styleMatchRate`; `documentPass`
  (scroll size within tolerance). **Page passes layout = `nodePassRate == 1 && textPassRate == 1 && documentPass`**;
  `styleMatchRate` is reported and thresholded on its own (`style_rate`).
- Images: a pixel differs when any channel differs by more than `channel-tolerance`; the page passes image comparison
  when the differing fraction is at most `threshold`; also reported: mean absolute difference, max difference, and a
  diff PNG.
- Corpus metrics (run_pages): per area, the fraction of pages passing layout, the mean `nodePassRate`, the mean
  `textPassRate`, the mean `styleMatchRate`, the fraction passing image comparison. Thresholds live in one file per
  metric family so different packages can own them: `tests/pages/<area>/threshold.txt` holds the layout metrics
  (`layout_pages >= 0.80`, `node_rate >= 0.97`, `text_rate >= 0.95`, `style_rate >= 0.97`) and
  `tests/pages/<area>/image_threshold.txt` holds `image_pages >= 0.50`; either file may contain sections
  `[<glob>]` whose lines apply to the matching pages only (`[block-*] node_rate >= 0.95`). The owning packages raise
  them as fidelity improves.

---

## 15. Chrome-parity defaults

| Area | Default (Chrome 155 on macOS, headless) |
|---|---|
| UA stylesheets | `third_party/chromium-ua/html.css` always; `quirks.css` in quirks mode only; `input_multiple_fields.css` (date/time field UI) and `capability_element.css` always; `forced_colors.css` never (no forced colors); `linux.css` and `android.css` never (other platforms). In-tree additions embedded by the same generator: `src/style/ua/mac.css` (macOS theme defaults that Blink applies from LayoutThemeMac rather than from html.css), `src/style/ua/fullscreen.css`, `src/svg/ua/svg.css`, `src/html/mathml/ua/mathml.css`. `-internal-*` syntax is accepted only in UA sheets. The sheets are fetched from the **Chrome 155 release branch** (`branch-heads/<BUILD>`, BUILD = third component of the installed version, 155.0.8059.x -> 8059; recorded in `third_party/chromium-ua/VERSION`), not main. They contain `@supports blink-feature(X)` gates, evaluated only in UserAgent mode against `css::blinkFeatureEnabled(name)`, generated from `third_party/chromium-ua/blink_features.json` (the names referenced by the sheets with their `runtime_enabled_features.json5` status at the same branch; `stable` = enabled); the quirky-em unit `0__qem` (`css::Unit::QuirkyEm`, `Length::isQuirky()`, consumed by MarginStrut's quirky margins); `:-internal-is-html`; `-internal-center`; and `-internal-auto-base(a, b)`, a CSSValue resolved in StyleCascade after `appearance` (which is in the high-priority group): `a` when `appearance` computes to `auto` or `none`, `b` for `base`/`base-select`. |
| Generic families | **This row is the single source** (the `font_database.h` header comment is corrected to match): standard and serif: Times; sans-serif: Helvetica; monospace: Courier; cursive: Apple Chancery; fantasy: Papyrus; system-ui and ui-sans-serif: SF Pro (`.AppleSystemUIFont`, `SFNS.ttf`); ui-serif: New York; ui-monospace: SF Mono, then Menlo; ui-rounded: SF Pro Rounded; math: STIX Two Math; emoji: Apple Color Emoji; fangsong: STFangsong. Per-script defaults (Japanese, Chinese, Korean, Arabic, ...) follow Chrome's macOS font preference resources. fonts-database verifies every generic name against `CSS.getPlatformFontsForNode` output from Chrome rather than trusting this table, and corrects it here through a contract-change request if Chrome differs. |
| Font sizes | medium = 16 px; when the computed `font-family` is exactly the single generic `monospace`, the base becomes 13 px (so `font-family: monospace` gives 13 px, while `monospace, monospace` or `Courier` give 16 px); keyword sizes use Blink's FontSizeFunctions tables (strict and quirks variants) for bases 9-16 px; minimum font size 0; the minimum logical font size is not applied at zoom 1. |
| Font metrics | hhea ascent/descent/lineGap always (USE_TYPO_METRICS ignored on macOS), rounded individually, unrounded ascent/descent when `-ascent < 3` or `ascent + descent < 2`; +15% ascent adjustment for Times, Helvetica, Courier (16 px Helvetica: ascent 14, descent 4); `line-height: normal` = their sum, enlarged by fallback fonts used on the line (section 11). |
| Text rendering | subpixel glyph positioning, no hinting, grayscale AA (`--disable-lcd-text`), baseline snapped to device pixels, kerning and standard ligatures on, synthetic bold/italic with Skia's factors. |
| Form controls | macOS appearance (`appearance: auto`, Chrome's 2020 form-controls refresh). Control font from `font: -webkit-small-control` = 13.333 px system-ui. Checkbox/radio 13x13 with html.css margins; text fields size from Blink's text-control intrinsic-width rule (average char width x `size`, default 20); buttons/selects/range/progress/meter/color/date per NativeThemeMac geometry and colors. Exact numbers are measured from Chrome on `tests/pages/forms` and recorded in `src/style/ua/mac.css` and `src/layout/forms/metrics.h` with the Chrome version. |
| Scrollbars | headless with `--hide-scrollbars`: zero thickness, never painted, custom `::-webkit-scrollbar` styles parsed but not painted; `scrollbar-gutter: stable` reserves 0. Interactive mode: macOS overlay scrollbars (zero layout thickness, painted while scrolling). |
| Viewport and media | 1280x720 CSS px, DSF 1, light color scheme, `prefers-reduced-motion: no-preference`, `prefers-reduced-data: no-preference`, `hover: hover`, `pointer: fine` (and the `any-` variants), `scripting: enabled` (`none` when scripting is disabled, section 6.7), `update: fast`, `scan: progressive`, `color-gamut: srgb`, `dynamic-range: standard`, `forced-colors: none`, `prefers-contrast: no-preference`, `display-mode: browser`, `color: 8`, `monochrome: 0`; small, large and dynamic viewport units are equal (no browser UI). |
| Colors | canvas background white (root background propagates to the canvas); `CanvasText` black; links `#0000EE`; every link treated as unvisited (privacy and determinism); system colors per Chrome's light macOS palette (`gfx::systemColor`). |
| Page defaults | body margin 8 px (html.css); quirks-mode behaviours (body/html percentage height, line-height quirk, table quirks, unitless lengths, hashless colors) only in quirks mode. |
| Identity | `navigator.userAgent` = `Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/155.0.0.0 Safari/537.36`; `navigator.platform` = `MacIntel`; language `en-US`; `navigator.webdriver` false; `navigator.hardwareConcurrency` 8; time zone of the machine; `Intl` and `toLocale*` behave as Chrome en-US (js-intl). `SharedArrayBuffer` is not exposed (pages are not cross-origin isolated). `Date.now()`/`new Date()` follow the EventLoop's virtual wall clock in headless mode; `Math.random` is seeded deterministically with `--deterministic` (default in run_pages). |
| Timing | timers clamp to 4 ms after 5 nested levels (no 1 ms minimum); rAF at 60 Hz; GIF/animated frame delays of 10 ms or less become 100 ms. |
| Parser | open-element depth limit 512; encoding detection approximation (§12). |
| Images | EXIF orientation applied; embedded color profiles ignored (sRGB assumed; Chrome runs with `--force-color-profile=srgb` in the reference tool, which keeps the difference small for untagged content). |

---

## 16. Threading

- **Engine thread** (the main thread in headless `html_render`, a 64 MB-stack thread in `html_view`): DOM, CSS, style,
  layout, paint, layerization, raster, JS, event dispatch, and every cpp_canvas drawing call. cpp_canvas is drawn from
  exactly this one thread (single-threaded per process: its glyph cache and band pool are process-global, capabilities
  §8.3), since the engine itself draws with it outside raster (canvas 2D, `shape-outside` images, SVG images).
- **UI / compositor thread** (`html_view` only, the process main thread: SDL's window, event pump and renderer must stay
  there on macOS): SDL events, wheel scrolling of the root scroller without the engine (no main-thread scrolling reason),
  tile textures, sticky and scrollbar positions, drawing and presenting at vsync. It never calls cpp_canvas: tiles,
  patches and the address strip arrive rasterized in commits (plain data, pixels copied), and scroll offsets go back to the
  engine as deltas applied at its next rendering update (docs/design/compositor.md).
- **Network thread** (only with libcurl): `curl_multi` loop; posts completions with `EventLoop::postCrossThread`.
- **Optional worker pool** (`base/worker_pool.h`, a stub declared in wave 0 and implemented by codec-jpeg, the first
  package that needs it): pure kernels on plain buffers
  (image decode, blur, gradient generation, resampling); results return via `postCrossThread`; only
  `getImageData`/`putImageData`/`drawCanvas`/`clear` may run beside a painting thread, and the engine still issues
  them from the main thread.
- **Web workers** run in their own `js::Runtime` on the main thread; their tasks are posted to the page's `EventLoop`
  in the worker's own `TaskGroup` (section 8.3), whose microtask runner drains the worker runtime (no shared memory,
  so the observable semantics are those of the spec; true parallelism is not a goal).
- `RefCounted` is non-atomic; objects crossing threads use `ThreadSafeRefCounted` (`SharedBuffer`).

---

## 17. Testing

| Layer | Location | Runner | Gate |
|---|---|---|---|
| Unit tests | `src/<module>/test/*.cpp` (one file per package area) | `test_<module>` via CTest `<module>_unit` | must pass (expected failures only via `TEST_SKIP_UNTIL`) |
| Chrome probes | `tests/probes/<package>/*.js` (+ `*.chrome.json` captured with `chrome_ref.mjs --probe`) | the owning package's unit test or `html_render --probe` | per-package thresholds in the brief |
| html5lib tokenizer + tree construction | `tests/data/html5lib-tests` | `tests/conformance/html5lib` | `threshold.txt` (target >= 99%) |
| html5lib serializer | `tests/data/html5lib-tests/serializer` | `tests/conformance/html5lib_serializer` | >= 99% |
| html5lib encoding sniffing | `tests/data/html5lib-tests/encoding` | `tests/conformance/html5lib_encoding` | >= 95% |
| css-parsing-tests | `tests/data/css-parsing-tests` | `tests/conformance/css_parsing` | >= 99% |
| WHATWG URL (urltestdata, setters, toascii) and IDNA (IdnaTestV2) | `third_party/whatwg` | `tests/conformance/url` | >= 99% |
| UCD algorithm tests (LineBreakTest, GraphemeBreakTest, WordBreakTest, SentenceBreakTest, BidiTest, BidiCharacterTest, NormalizationTest) | downloaded into `${build}/testdata/unicode` by `tools/fetch_test_data.py` (not vendored, budget); a curated sample is checked in under `src/unicode/test/data/` | `tests/conformance/unicode_break` (line/grapheme/word/sentence) and `tests/conformance/unicode_bidi_norm` (bidi, normalization) | >= 99% when present, sample always |
| JS binding tests | `tests/bindings/<area>/*.js` | `html_render --script-test` via `tests/bindings/CMakeLists.txt` | all pass |
| Reference pages | `tests/pages/<area>/*.html` + `*.ref.json` / `*.ref.png` from Chrome | `tools/run_pages.py` (CTest `reference_pages`) | per-area `threshold.txt` |

Conformance runners print `<suite>: <pass>/<total> (<pct>%)` and exit non-zero when below the threshold read from
their `threshold.txt`. Robustness: every decoder and parser package includes a truncation/corruption sweep over its
test inputs (no crash, no hang, no sanitizer finding when built with `-fsanitize=address,undefined` locally).
Every test registration must be visible to CTest: `enable_testing()` runs before the module loop, so each module's
`<module>_unit` test exists, and every acceptance runs `ctest --no-tests=error` with an anchored regex. A test whose
fix belongs to a later package is marked expected-failure with `TEST_SKIP_UNTIL("<package id>")` (tests/framework),
never deleted. Packages build and test only their own targets during development (`ninja -C build-<pkg> -j2
test_<module>` + their conformance or page area) to save time, RAM and disk, and run the full build once at the end;
the gate packages run everything.

---

## 18. Line budget

`tools/loc.py` (wave 0) counts physical lines of every checked-in text file and reports three groups:

1. **engine**: `src/`, `apps/`, `tools/`, `cmake/`, `tests/` excluding `tests/data/`, top-level files;
2. **vendored**: `third_party/` and `tests/data/` (code and data alike);
3. **generated** (informational, not checked in, not counted): `${build}/generated`.

The hard budget is engine + vendored < 1,000,000. Measured at the start of wave 0: engine 23,337 lines (12.2k .cpp,
7.1k .h, 1k tests, generators and CMake), vendored 410,201 (QuickJS 82,900; brotli 15,800; unicode data 103,700;
webref 81,500; whatwg 29,600; chromium-ua 3,500; html5lib-tests and css-parsing-tests 93,200), 433,538 in total.
`WORKPLAN.md` plans 537,400 lines over 119 packages including tests, probes and reference data, for a projected
970,938: 29,062 under the hard budget and 9,062 under the 980,000 cumulative gate (stub code replaced by
implementations is counted in both the wave-0 estimate and the replacing package's, so the real figure is lower).

Rules: no new vendored code without an architect decision (the chromium-ua re-fetch at the Chrome 155 branch replaces
the main-branch copy, about the same size); reference JSON one node per line; generated code never checked in;
packages report their line delta (`python3 tools/loc.py --diff`, against `$(git merge-base HEAD main)`) and must stay
within **110%** of their estimate or explain why. **Cumulative gate**: w1-gate and every status-wN package run
`python3 tools/loc.py --projection` (measured engine + vendored + the `est_loc` of every package not yet merged); if it
exceeds 980,000 the orchestrator cuts scope before the next wave starts.

---

## 19. Scope and explicit non-goals

In scope (within the budget): everything in sections 1-18; all HTML elements and their DOM interfaces (media
elements as DOM + poster frame rendering only); CSS Syntax, Cascade 5/6 (layers, scope), Selectors 4/5 (incl. `:has`),
Values 4/5 (incl. `if()` and `@function` custom functions as Chrome ships them), Color 4/5, Fonts 4/5, Text 3/4, Text
Decoration 4, Box/Sizing 3/4, Display, Flexbox, Grid 2 (subgrid), Tables 3, Multicol, Fragmentation (except paged
media), Position 3, Anchor Positioning, Logical, Writing Modes 4, Transforms 2, Backgrounds 3/4, Borders 4 (including
`corner-shape` with `superellipse()`, `bevel`, `scoop`, `notch`, `squircle`, `round`, shipped by Chrome; confirmed
with the property probe), Images 3/4, Masking (incl. `mask-border`, `-webkit-box-reflect`, legacy `clip`),
Compositing, Filter Effects 1/2, Shapes (incl. `shape()`), Overflow 3/4, Scroll Snap, Scroll Anchoring, Containment
2/3 (container queries incl. scroll-state, content-visibility), Lists 3, Counter Styles 3, Generated Content, Ruby,
Inline 3, Animations 1/2, Transitions 1/2, Web Animations 1/2, Scroll-driven Animations, Easing 2, View Transitions 1
(same-document), Nesting, Typed OM, Highlight API, Properties and Values API, Media Queries 5, Conditional 5, Motion
Path, Will Change, UI 4 (incl. customizable `<select>` with `appearance: base-select` UA styles), MathML Core,
`dynamic-range-limit` (parsed, cascaded; SDR-only painting).

Web-platform API decisions (each either has an owner or is excluded):

| API | Decision |
|---|---|
| ECMA-402 `Intl` (NumberFormat, DateTimeFormat, PluralRules, Collator, Segmenter, ListFormat, RelativeTimeFormat, Locale, DisplayNames, `toLocale*`, `localeCompare`) | in scope, en-US/root data only (js-intl); other locales behave as en-US (documented deviation) |
| `navigator.sendBeacon` | webapi-fetch-xhr (fetch with keepalive) |
| `navigator.storage` (estimate, persisted) | webapi-storage-idb |
| Web Locks (`navigator.locks`) | webapi-messaging-workers |
| `scheduler.postTask` / `scheduler.yield`, `window.event`, Page Visibility (`visibilityState`, `visibilitychange`; always visible headless) | browser-core |
| ARIAMixin reflection (`element.role`, `ariaLabel`, ...) | html-elements-core |
| CloseWatcher | html-interactive-scripting |
| Fullscreen API, Pointer Lock, Screen Orientation lock | deterministic rejections (webapi-device-stubs); `fullscreen.css` still loaded |
| `performance.memory` | browser-core (Chrome's non-standard object with fixed values) |
| Navigation API (`window.navigation`), cookieStore, Trusted Types, Sanitizer `setHTML`, EditContext, DataTransfer contents (drag-and-drop data, clipboard items) | **not exposed** (feature detection fails cleanly; budget) |
| WebAssembly | **not exposed** (QuickJS has no Wasm) |
| SharedArrayBuffer | not exposed (not cross-origin isolated, as Chrome) |

Out of scope (not exposed to pages unless listed as a denial stub): audio/video decoding and playback, Media Source,
WebCodecs, WebAudio, WebRTC, MediaStreams/capture, WebGL/WebGPU (`getContext('webgl')` returns null), service workers,
shared workers, push/notifications/payment/credentials/WebAuthn, Bluetooth/USB/HID/Serial/NFC, WebXR, speech,
printing/PDF output, accessibility tree, spellcheck, `hyphens: auto` dictionaries, ICC color management beyond decoded
images (CSS colors, canvas, video and SVG stay sRGB; images are covered by package `image-color`, section 3.6), CSS Paint/
Layout/Animation worklets, Houdini custom layout, paged media layout, extensions, DevTools protocol. Denial stubs
(deterministic, `webapi-device-stubs`): Permissions (`query` -> denied), Geolocation (error PERMISSION_DENIED),
Notifications (`permission` "denied"), Clipboard read (rejects; write works in-process), `navigator.vibrate` (false),
`requestFullscreen` / `requestPointerLock` / `screen.orientation.lock` (reject).

## Appendix: contracts as built (waves 0-3, aligned by w3-followups)

The wave-0 headers differ from the text above in these places; the code is authoritative and `docs/STATUS.md`
("Contract changes") has the history.

- **dom (§3).** `Document::eventLoop()` and `fetcher()` return references. `RenderingHost` has the pure virtuals
  `nodeWillBeRemoved`, `childrenChanged`, `idChanged`, and `pseudoStateChanged(Element&, PseudoState)`; Element pseudo
  accessors take a `PseudoKey`. `ScriptHost` gained `fetchModuleGraph`, `evaluateModuleScript`, `registerImportMap`;
  `runClassicScript` takes `startLine`, and `dom::ModuleSource` carries an inline module's `startLine`.
  `scriptBlockingStyleSheetCount()` and `renderBlockingResourceCount()` replace `pendingStylesheetCount()` and
  `haveRenderBlockingResourcesLoaded()`. `AbortSignal::create(ExecutionContext&)`. Event JS values are `JSValueSlot`;
  `JSTracer` has no `traceWrapper`; `wrapperTypeKey()` is pure virtual (every concrete wrapper uses
  `DEFINE_WRAPPERTYPEINFO`). `Element::ensureUserAgentShadowRoot(SlotAssignmentMode)` and `Element::setInertHook` are
  how html's `<details>` and modal dialogs plug in. `HTMLCollection::setReorder` orders `table.rows`.
  `dom::PseudoId` lists the `::-webkit-scrollbar*`, `::-webkit-resizer` and `::search-text` pseudo-elements.
- **css (§2.4).** `css::TokenizedText` is the tokenizer type (no `CSSTokenizer`). `ColorResolveContext` has a
  system-colour lookup. Deliberate deviations from Chrome 155: selector arguments nested deeper than 64 drop the rule,
  and media, supports and container conditions nested deeper than 256 are general-enclosed.
  `CSSNumericValue::cssText()` prints an `<integer>` in full; `aspect-ratio` keeps math functions as `calc(<n>)`.
- **generator (§19).** `(TrustedHTML or DOMString)` and the other Trusted Types unions are plain strings (Trusted Types are
  not exposed), and a union alternative whose interface no manifest implements drops out
  (`HTMLOrSVGScriptElement` is `HTMLScriptElement`). `[Reflect]` supports numeric `[ReflectDefault]`, `[ReflectRange]`,
  `[ReflectPositive*]`, `Element?` (explicit element references) and plain accessors for interface types
  (`DOMTokenList`); a manifest `get`/`set`/`impl` overrides it; `"hidden": true` removes a member Chrome lacks. A mixin
  `partials` entry takes `"interface"` to apply to one includer (Document's GlobalEventHandlers) and `"overrides"` for
  per-member overrides that do not narrow the claim.
- **browser (§8).** `PageSettings::deterministic`. A new Window and Realm is made for every document (HTML §7.4 reuses the
  initial `about:blank` Window; this engine does not).
- **layout JSON (§14.1-§14.2).** `--fonts` follows `CSS.getPlatformFontsForNode`: it covers the element's whole flat subtree
  including pseudo text. `::first-letter` fragments sit under the Text node's entry. Frame documents use top-document
  coordinates. `scroll` is emitted only for boxed elements that are not inline, contents, none or internal table boxes.
  Coordinates are rounded with `Math.round(v*64)/64`. Text directly inside a shadow root has no owner (warned, dropped).
