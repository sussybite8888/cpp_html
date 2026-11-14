# cpp_html status

Snapshot: 2026-10-28, **status-w3** (wave 3, part 3s), after waves 0 to 2 (46 packages) merged.
Measured tree: `main` at **`a3e434d2361989515d85d5404ebdb6884dce5cf4`** (`docs: wave 3 split into parts`), the commit
wave 3 started from. Everything below was measured on a build of that tree in a clean worktree (Release, `-j2`,
`CPP_HTML_ENABLE_JS=ON`). The packages status-w3 runs beside (3a, 3b) were not merged when it measured.
Reproduce: check out the hash, configure with
`cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release` (it checks out the cpp_canvas submodule), then
`ninja -j2 -k 0`, `ctest --no-tests=error --output-on-failure`, `python3 tools/loc.py [--projection --merged ...]`.
Update this file at the end of every wave (the gate and status packages own it); every update records the commit hash
it measured, the cpp_canvas HEAD and diff hash, and the installed Chrome version.

## Environment (status-w3, 2026-10-28)

- cpp_canvas: HEAD `d7c75eb83e50e8ace29f600d5963a8b797ba894f`, `git diff | shasum` =
  `177855ac447514a99b7a2c8a436c2f2608028028`. Both are unchanged since step 0.
- Chrome: installed `Google Chrome 156.0.8078.48`. The references were captured with `chrome 155.0.8059.80`, so
  Chrome auto-updated one major version since w1-gate (R12: auto-update is still enabled; disabling it needs the
  user's consent). status-w3 regenerated **only `tests/pages/basic`** with 156 (`node tools/chrome/chrome_ref.mjs
  --batch tests/pages/basic`): only the `generator` field changed, the PNGs are byte-identical, and the area scores
  are unchanged. The other 13 areas (683 pages) still carry 155 references, so `tools/run_pages.py` warns about the
  mismatch; their scores below were measured against 155. Regenerating them is a corpus-wide job for one package, done
  all at once so the corpus never mixes versions.
- Toolchain (unchanged from w1-gate): CMake 3.31.1, Ninja 1.12.1, Apple clang 17.0.0, Python 3.11.9, Node 26.8.1,
  SDL2 2.32.4, libcurl found (`CPP_HTML_ENABLE_CURL=ON`).

## Build state (status-w3)

| Check | Result |
|---|---|
| Configure + `ninja -j2 -k 0` (JS on, Release) | Clean: 591 steps, 0 failures, 0 compiler warnings in the log tail (only the linker's duplicate-library notice). |
| `ctest -j2 --no-tests=error --output-on-failure` | **32/32 pass** in 157 s wall: 19 `*_unit`, `gen_css_properties_selftest`, `html_compare_selftest`, 8 conformance runners, `reference_pages` (122 s, 687 pages), `bindings_generator` (21 s), `bindings_smoke`. |
| `*_unit` tests | 19, one per module: base, unicode, encoding, url, gfx, codec, fonts, loader, dom, css, html, style, layout, paint, js, webapi, canvas2d, svg, browser. |
| `TEST_SKIP_UNTIL` still in source | 10: `svg_contracts_test` and `canvas2d_contracts_test` ("gfx-raster-core", `Path::parseSvgPathData`), `paint_core_test` ("fonts-database", only when no glyph run resolves), `callback_test` ("js-script-execution"), `parser_test` ("html-forms-dom"), `style_engine_test` ("css-values"), `range_test` x2 ("dom-core-shadow-custom"), `shaping_aat_test` ("shaping-ot"), `effects_test` ("gfx-raster-core"). Their owners have merged, so most are out of date; w2-followups checks each against `main`. |
| Code that still says stub or wave-0 | See "What is stubbed" below. |

The build state from w1-gate (JS off, emscripten, per-fix history) is below under "History: w1-gate".

## Open requests and issues (queued)

Every `contract_change_request` and open issue from the wave-0 record that w1-gate did not apply, plus the 62
requests of the wave-2 reports (`_tools/wave2_all_ccrs.json`). Status as measured by status-w3 on `a3e434d`.

**Applied by status-w3 (infrastructure and docs only; no engine changes):**

1. ARCHITECTURE.md section 11 "Shaping": the `morx` / `trak` / `kern` plan-selection rules now match HarfBuzz and
   Chrome (shaping-aat and shaping-ot requests): `morx` whenever the font has it in horizontal text (vertical: only
   without GSUB); `trak` for track 0 at the CSS-px size when the font has `trak` and `STAT`; legacy `kern` only for
   shapers with fallback positioning; `vert` only, not `vrt2`.
2. `tests/pages/basic/threshold.txt` and `image_threshold.txt` raised from 0 to the achieved floors (below).
3. The WORKPLAN note for w0-css "60% overall" is obsolete: the css-parsing syntax aggregate is 305/305 and the overall
   score is 99.80%.
4. ARCHITECTURE.md section 3.6: `jpeg.h`, `gif.h`, `webp.h` and `bmp.h` are no longer described as stubs (codec-webp
   correction).
5. All queued wave-0 rows that the conformance runs prove done are marked **done** below.

**Resolved on `main` (verified by the numbers in "Conformance and fidelity"):**

| Was queued for | Item | Now |
|---|---|---|
| css-color | color_* suites; `color_hexadecimal_4` alpha serialization | 8044/8061 colour cases (99.79%); only `color_functions_5` fails, 3/20 (css-color relative-colour follow-up) |
| encoding-legacy | UTF-16LE/BE TextDecoder, `stylesheet_bytes` | 28/28 |
| html-parser | html5lib tree floor 34.78 to 35.78; templates, adoption agency, foster parenting | tree 3208/3208 (100%, 60 runs compared with Chrome captures), floor is 100 |
| url-idna | toascii/idna runner capped near 96.5% | toascii 87/87, IdnaTestV2 2676/2676 |
| css-values | `stubValue` and colours | `StyleEngine.OpacityAndColorFunctions` skip still in source; verify and drop (w2-followups) |

**Still open, with owner:**

| Owner | Item |
|---|---|
| orchestrator / user | Chrome auto-update is enabled and has already moved 155 to 156 (see Environment). |
| orchestrator | `_tools/buildslot.sh`: the watchdog's `sleep` survives `kill $watchdog` (line 52) and can hold the caller's stdout open for up to the cap. |
| status-w3 (infra), **not applied** | `cmake/RunScriptTests.cmake` line 19 still matches `"^${TEST_DIR}/"` as a regex (breaks for a checkout path containing `+()[]`; use `string(FIND)`), and `tools/fetch_test_data.py` fetches UCD `latest`. Both files are outside status-w3's owned paths. `JsonValue::asInt` (frozen base) has no range check; an engine change. Request for the next gate that owns `cmake/` and `src/base/`. |
| status-w3 (docs), **not applied** | The wave-0 design-doc alignments listed under "Contract changes" (dom.md, js.md section 7, browser.md section 2, ...) edit files that status-w3 does not own (docs/design/**); each doc's owner or the next docs pass applies them. |
| tools/loc.py | `--projection` without `--merged` counts merged packages twice; `--diff` cannot tell moved code from new code. Use `--merged` (see "Line counts"). |
| w2-followups | The 62 wave-2 requests: colour emoji glyphs, the Apple-format positioning step, small DOM bugs (`createEvent` table, inert-document event loop, `AnchorQuery`-style comments), the stale skips above, `Range` skips, `HtmlContracts.XMLParserStubReportsAnError` renamed by xml-parser (the wave-0 `contracts_test.cpp` has no listed owner), and the flex/grid/table `reference_pages` floors. Those were re-baselined by the orchestrator (`c01ff4e`): the floors set
at corpus merge relied on wave-0 stub font metrics that happened to give Chrome's 16 px line box for 14 px Arial;
with fonts-database's real metrics, the CSS `font` shorthand turned out not to be parsed yet, so those pages render in
Times 16 px (longhand font-size/font-family already match Chrome exactly). props-fonts-text (3a) lands the `font`
shorthand and must raise those floors again. Re-measured here: every threshold is met. |
| gfx-raster-core / canvas2d / svg-dom / paint | `Path::parseSvgPathData` skips, `ExtCanvas::writePixels` clip, `createImageBitmap` size cap, svg `rotate()` invalidation, top-layer double paint, hit-test top layer first. |
| layout-* (wave 4) | Ceil for line widths, calc() in transform arguments, deep-tree recursion, `AnchorQuery::merge` comment. |
| style-cascade / style-selectors-invalidation | `getComputedStyle(el, ':garbage')` returns an empty declaration; `establishesStackingContext()` triggers from ARCHITECTURE.md section 10. |
| browser-core / browser-navigation | Reuse the initial about:blank Window; html_render should canonicalise worktree `file:` URLs like `chrome_ref.mjs`; html_compare should ignore `url`. |
| tools/chrome owners | Out-of-process iframes and closed shadow roots are not dumped; `--fonts` covers only elements with their own text entries; a pending async probe is re-granted virtual time (w0-chrome-tools). |
| js-runtime-gc / js-script-execution | Class ids are process-wide; `JSValueSlot::clear()` during GC; `ClassicScriptResult::interrupted`. |
| dom-geometry / props-effects-animation | `dom::setTransformListParser` is installed by no one, so `DOMMatrix(string)` throws SyntaxError. |
| fonts-database | `FontList::primaryFont()` CHECK-fails on an empty list; `size-adjust` with ascent/descent overrides. |

## Conformance and fidelity (measured by status-w3)

| Suite | Current | Floor (threshold file) | Target |
|---|---|---|---|
| html5lib tokenizer | 7049/7049 = **100%** | 100 | done |
| html5lib tree construction | 3208/3208 = **100%** (3148/3208 = 98.13% against html5lib alone; 60 runs compared with Chrome captures); fuzz: 189,279 parses, 0 streaming mismatches, no crash | 100 | done |
| html5lib encoding | 82/82 = **100%** | 100 | done |
| html5lib serializer | 28/28 = **100%**; skipped: 3 doctype identifiers, 1 escape_rcdata, 9 inject_meta_charset, 181 omit_optional_tags, 8 strip_whitespace | 100 | html-serializer follow-up (the skipped options) |
| css-parsing-tests, syntax aggregate | 305/305 = **100%** | 100 | done |
| css-parsing-tests, color aggregate | 8044/8061 = **99.79%** (`color_functions_5` 3/20; the other 14 colour suites 100%) | per suite 100, `color_functions_5` 15 | css-color follow-up |
| css-parsing-tests, overall | 8349/8366 = **99.80%** | per suite | >= 99%: met |
| WHATWG URL urltestdata / setters | 896/896, 278/278 = **100%** | 100 | done |
| toascii / IdnaTestV2 | 87/87, 2676/2676 = **100%** | 100 | done |
| unicode bidi, normalization | 110/110 + 108/108 + 367/367 (samples) | 100 | full UCD files in CI |
| unicode break (line, grapheme, word, sentence) | 471/471, 214/214, 243/243, 171/171 (samples) | line 99.6, others 100 | full UCD files in CI |
| bindings_smoke | pass | - | - |

### Reference pages (`tools/run_pages.py`, all areas, 687 pages)

Threshold floors are in `tests/pages/<area>/threshold.txt`; all are met (`reference_pages` passes).  `layout_pages` = fraction of pages with every node and text entry passing.

| Area | Pages | layout_pages | node_rate | text_rate | style_rate | image_pages |
|---|---|---|---|---|---|---|
| basic | 4 | 0.500 | 0.782 | 0.750 | 0.908 | 0.750 |
| canvas | 12 | 0.000 | 0.597 | 1.000 | 0.890 | 0.417 |
| css | 106 | 0.547 | 0.858 | 0.689 | 0.901 | 0.943 |
| flex | 53 | 0.000 | 0.505 | 0.208 | 0.897 | 0.604 |
| forms | 29 | 0.034 | 0.555 | 0.448 | 0.856 | 0.966 |
| grid | 38 | 0.000 | 0.407 | 0.026 | 0.885 | 0.158 |
| images | 29 | 0.172 | 0.696 | 0.966 | 0.900 | 0.621 |
| js | 18 | 0.000 | 0.620 | 0.056 | 0.889 | 0.833 |
| layout | 110 | 0.364 | 0.785 | 0.606 | 0.921 | 0.909 |
| multicol | 14 | 0.000 | 0.478 | 0.000 | 0.894 | 0.643 |
| positioned | 68 | 0.647 | 0.939 | 0.777 | 0.926 | 0.912 |
| svg | 47 | 0.000 | 0.655 | 0.809 | 0.872 | 0.660 |
| table | 22 | 0.000 | 0.287 | 0.000 | 0.872 | 0.591 |
| text | 137 | 0.036 | 0.616 | 0.080 | 0.916 | 1.000 |
| **all** | 687 | 155 pages = 0.226 | | | | 559 pages = 0.814 |

Area `basic` (thresholds raised by status-w3 from 0 to 0.50 / 0.78 / 0.75 / 0.90 / image 0.75): blank and hello pass
layout; boxes (nodes 0.944) and inline (nodes 0.182, image fail) do not. This is the improvement since w1-gate:
hello now has real Times metrics (text 1.000).

### Bindings: unclaimed members (`generated/bindings/unclaimed.txt`, review required by rule 10)

1,383 lines: **1,247 interfaces** that no manifest claims (not exposed; mostly html.idl 173, SVG.idl 64, webgpu 48,
webaudio 39, dom.idl 37, css-typed-om 37, filter-effects 28), **107 members** of exposed interfaces, **23 blocked**
members. Every unclaimed member and every blocked entry belongs to `Window` (src/browser/manifests/window.json) or
`IdleRequestCallback`; no other exposed interface has a gap. Owners:

| Gap | Count | Owner |
|---|---|---|
| `Window` cssom-view members (`innerWidth`, `scrollX`, `matchMedia`, `screen*`, `visualViewport`, ...) | 26 | browser-core (window.json), browser-scrolling for scroll members |
| `Window` pointer-events (11) and touch-events (4) handlers, gamepad, orientation, window-management | 11+4+2+3+5 | browser-input-focus; device ones webapi-device-stubs |
| `Window` html.idl: `atob`, `btoa`, `createImageBitmap` (x2), `crossOriginIsolated`, `isSecureContext`, `origin` | 7 | browser-core (atob/btoa/origin/secure context), webapi-url-encoding-file (createImageBitmap) |
| `Window` css-animations / transitions handlers (8), scroll-snap-2 (2), css-viewport, css-sizing-4, css-nav | 13 | props-effects-animation (3a), browser-scrolling |
| `Window` selection-api (3) | 3 | browser-editing |
| `Window` storage, caches, cookieStore, IndexedDB, push, service-workers, file-system-access, local-font-access, speech, webcrypto, trusted-types, scheduling, fetch (2), requestidlecallback (2), hr-time, dom | ~20 | webapi-storage-idb, webapi-fetch-xhr (3c), webapi-observers-perf, webapi-device-stubs, browser-core |
| `Window` portals, fenced-frame, anonymous-iframe, install-element, digital-goods, crash-reporting, document-picture-in-picture, web-app-launch, manifest-incubations, webxr-dom-overlays, compat | ~12 | webapi-device-stubs (deterministic denial) or left unexposed on purpose (Chrome flags) |
| 23 blocked: `Window.document`, `location`, `history`, `navigator`, `customElements`, `frameElement`, `getComputedStyle`, `localStorage`, `sessionStorage`, `navigation`, `external`, `clientInformation`, five `BarProp` members, `IdleRequestCallback.callback`, `setTimeout`/`setInterval`/`queueMicrotask` (callback mapping), `postMessage` (dictionary) | 23 | bindings-dom (3b: Document, Element, CustomElementRegistry), bindings-cssom (3c), browser-navigation (Location, History, Navigation, Navigator, BarProp), webapi-storage-idb (Storage), bindings-generator callback mapping (the three timers) |

Before wave 3 the whole `document` / `window.document` path is blocked on bindings-dom: JS sees no `document`.

### JS

Per-realm creation cost was measured at w1-gate (0.087 to 0.226 ms, bare QuickJS context plus bootstrap); it must be
re-measured after bindings-dom installs the generated interfaces.

## Line counts (status-w3)

`python3 tools/loc.py` on `a3e434d`: engine **200,269** lines in 2,471 files, vendored code **98,024** in 50 files
(QuickJS, brotli), total **298,293** of the 1,000,000 budget; data 312,708 lines are not counted; generated code is
61,704 lines in 37 files (`--generated build/generated`, not counted). Engine by directory: tests 25,776, src/fonts
24,881, src/dom 23,151, src/css 20,009, src/html 13,761, src/gfx 12,644, src/js 12,267, tools 9,553, src/codec 8,151,
src/loader 6,565, src/layout 6,081, src/unicode 5,691, src/style 5,645, src/base 4,826, src/webapi 4,196,
src/browser 3,886, src/paint 2,811, src/canvas2d 2,178, src/svg 2,039, src/encoding 1,635, src/url 1,583, apps 1,340,
src/bindings 1,190, cmake 236, top level 174.

Wave 0 + w1-gate engine total was 77,982; wave 1 (w1-gate) and wave 2 added **122,287** engine lines (34 packages with est_loc
152,300 in the plan: about **80%** of the estimate). Wave 0 had run at 126%.

**Cumulative gate (rule 7)**:
`python3 tools/loc.py --projection --merged <the 46 merged ids>` (waves 0 and 2 and w1-gate, ids from
`_tools/wave2_packages.json` plus the wave-0 list) gives measured 298,293 + 340,600 est_loc of the 73 packages not
yet merged = **638,893 (UNDER the 980,000 gate by 341,107)**. Rule 7 does not trigger. If the remaining waves ran at
the wave-0 rate of 126% the projection would be 298,293 + 429,200 = 727,500, still under the gate.

## What is stubbed (after wave 2, measured by reading the source of `a3e434d`)

Real means: implemented against the spec and covered by tests that pass. "Stubbed" means the source still says so.

| Module | Real | Stubbed (owner) |
|---|---|---|
| base, unicode, encoding, url, codec | All of base; unicode properties, bidi, normalization, line/grapheme/word/sentence breaking; WHATWG URL with IDNA (100% of its suites); legacy and UTF-16 codecs; inflate/deflate/PNG/brotli, JPEG, WebP, GIF/BMP | `worker_pool` still runs work synchronously (browser-core / perf); only `JsonValue::asInt` range check (frozen base) |
| gfx | Geometry, paths, ExtCanvas raster core, effects and layers | `Path::parseSvgPathData` skips (follow-up), `writePixels` clip, `textContrastBoost` setter |
| fonts | TrueType/CFF/CFF2/variations, WOFF/WOFF2, colour fonts (outlines), Blink-mac matching and metrics, OpenType and Apple shaping (shaping-ot, shaping-aat) | Colour emoji glyphs are still placeholders; Apple-format fonts skip one positioning step (w2-followups); complex-script shaping beyond OT (`shaping-complex`, 3d); `primaryFont()` on an empty list |
| loader | file/data/about/blob, http(s) (loader-http), cache and sniffing (loader-core) | Cancelled loads stay in the list until their task runs |
| dom | Tree mutation, events, shadow and custom elements, ranges and selection, observers and traversal, geometry, XPath | `createEvent` table gaps; inert-document event loop fallback; transform-list parser for `DOMMatrix(string)` |
| html | HTMLElement base, tokenizer and tree builder at 100% of html5lib, serializer (options skipped), xml-parser | Most element subclasses: `sections/`, `text/`, `metadata/`, `tables/`, `obsolete/` (html-elements-core, 3b), `forms/` and `entry_list` (html-forms-dom, 3b), `scripting/`, `interactive/` (3b), `embedded/` (3b); MathML single class (layout-mathml); `ScriptRunner` is the wave-0 subset (js-script-execution, 3b) |
| css | Tokenizer, parser, CSSOM rule tree, selectors, media/supports/container conditions, values, colour (all but `color_functions_5`) | One `__qem` UA-unit deviation in `property_parser.cpp`; `CSSStyleSheet::createUserAgent` (bindings-cssom, 3c) |
| style | Cascade priority, generated ComputedStyle, selector checker, getComputedStyle | The cascade engine itself (style-cascade, 3a): `StyleEngine` is still the wave-0 stub with whole-subtree restyle; `svg_computed`, `backgrounds_computed`, `effects_computed` and their builders are seeds (props-svg, props-backgrounds-borders, props-effects-animation, 3a); animations (`animation_stubs`), container query evaluator, selector filter, `:has()` cache, invalidation sets (style-selectors-invalidation, 3d); `FontFaceSet` (style-fontfaceset, 3d); `StyleImage` fetching |
| layout | Block flow and inline items with white-space (wave 0), layout JSON, geometry mapper | Every formatting context except block: flex, grid, table, multicol, ruby, MathML, fieldset/frameset, forms, container hook, counters/markers, anonymous table fixup, sticky offsets, `cssom_view.cpp` rects and scroll-into-view; out-of-flow is CSS 2.1 horizontal-tb only; line boxes are the wave-0 strut-only version (layout-* packages, wave 4; layout-tree is 3d) |
| paint | PaintLayers, property trees, display list, raster, opacity, basic hit test | `FormControlPainter`, `ReplacedPainter`, wave-0 hit test (paint-* packages, wave 4+); borders, shadows, filters via props-* (3a) |
| js / bindings | QuickJS runtime and GC, realms, microtasks, timers, console, script tests, generator for WebIDL | Wave-0 bootstrap globals (`console`, timers) until bindings-dom/js-script-execution replace them; 1,247 unclaimed interfaces (see Bindings) |
| webapi | 19 area headers; webapi-url-encoding-file, streams and fetch are 3c | Everything behind the area headers except what wave 2 delivered; see "Bindings: unclaimed members" |
| canvas2d / svg | State, paths, ImageData, drawImage, SVG attribute parsers and DOM value types, outermost `<svg>` box | Canvas text/shadows/filters/compositing; `svg_foreign_painter` stub and SVG layout/paint (svg-layout-paint) |
| browser | Page, Frame, headless pipeline, html_render (all options except `--input`), html_web | Input dispatch and `--input` (browser-input-focus), scrolling (browser-scrolling), editing, interactive window, Location/History wave-0 subset (browser-navigation) |

## Contract changes (waves 0 and 1)

**Made by w1-gate:** none to any public header. Two behaviour fixes bring the code in line with existing contracts:
`ResourceFetcher::inFlightCount()` now matches its documented "cancelled loads excluded", and `deflateRaw/Zlib/Gzip`
now emit streams that zlib accepts.

**Made in wave 0** (as built; the tree compiles and passes against these). The design docs still describe the older
form. status-w3 aligns the docs; otherwise the named owner does it:

| Module | Contract as built | Doc to align |
|---|---|---|
| dom (w0-existing) | `Document::eventLoop()`/`fetcher()` return references. RenderingHost gains pure virtuals `nodeWillBeRemoved`, `childrenChanged`, `idChanged`; `pseudoStateChanged(Element&, PseudoState)`. Element pseudo accessors take `PseudoKey`. `Element::TextDirection` is `gfx::TextDirection`. ScriptHost gains `fetchModuleGraph`/`evaluateModuleScript`/`registerImportMap`; `runClassicScript` takes `startLine`. `scriptBlockingStyleSheetCount`/`renderBlockingResourceCount` replace `pendingStylesheetCount`/`haveRenderBlockingResourcesLoaded`. `AbortSignal`/`AbortController::create(ExecutionContext&)`. Event JS values are `JSValueSlot`. `JSTracer` has no `traceWrapper`. `wrapperTypeKey()` is pure virtual, so every concrete wrapper needs `DEFINE_WRAPPERTYPEINFO`. | ARCHITECTURE.md §3, dom contracts |
| dom / js | `dom::ModuleScript::errorValue()` returns `const JSValueSlot&`; `hasParseError()` is pure virtual. js.md §7 says `ScriptValue error()`. | js.md §7 |
| js (w0-js-bindings) | `js::setHandle(ValueHandle&, ScriptWrappable&, JSContext*, JSValueConst)` is a free function, not `ValueHandle::set`. `Realm::current()` returns the top of the host execution-context stack, not the realm of the running C function, so it is null inside microtasks. | js.md §2, §3 |
| css (w0-css) | `ColorResolveContext` gains a system-color lookup (`std::function`). Deliberate Chrome deviations: selector arguments nested deeper than 64 drop the rule, and media/supports/container conditions nested deeper than 256 are general-enclosed. Chrome 155 has no such limit (`tests/probes/w0-css/deep_nesting.chrome.json`). `css::TokenizedText` is the tokenizer type; no `CSSTokenizer` exists. The `src/css/manifests/*.json` files arrive with bindings-cssom. | ARCHITECTURE.md §2.4 and the module table (~line 459), css.md §1, §5.5 |
| style (w0-style) | `css::StyleSheetList` is built with `makeRef<StyleSheetList>()` + `setSheets(...)` (no `create()`). CalcNode factories `CalcNode::leaf(value, unit)` and `CalcNode::create(op, children, rounding, extra)`. `MatchedDeclarations::importantPriority`. `MatchResult::addMatched(set, origin, treeContextOrder, isInline, layerOrder, scopeDistance, linkMatchType, isTryStyle, isTryTacticsStyle)`. Field schema: converters `integerOrAuto`, `value`; keys `virtual`, `customInherit`, `equality:false`, `range`, `externalType`. | css.md §5.3, §7; style.md §13 |
| layout (w0-layout) | `BlockNode::layout/computeMinMaxSizes/simplifiedLayout` are `const`. Extra `LayoutView(dom::Document&)` constructor, `documentRectPhysical()`, `treeBuilder()`. `layout::WritingDirectionMode` (mode/direction) is separate from `style::WritingDirectionMode`, with an implicit bridge. `layout::ScrollSnapAlign/ScrollSnapType` are stand-ins until style declares them. | layout.md §4, §6.1, §7 |
| paint (w0-paint) | Default blend `gfx::BlendMode::Normal` (gfx has no `SrcOver`). `TransformNode::origin` is `gfx::Point`, plus `TransformNode::spaceOrigin`, `PropertyTrees::propertiesFor`, `BoxPaintProperties`. Display-list root space is viewport space, and `cullRect`/`LayerParams::bounds` are in that space. | paint.md §2, §3.2 |
| svg / canvas2d | Entry points `svg::registerSVGModule()` (`svg/registration.h`) and `canvas2d::registerCanvasContexts()` (`canvas2d/registration.h`), both called by `browser::initializeEngine`. `CanvasRenderingContext2D::create` takes an optional `gfx::IntSize` (default 300x150). `LayoutSVGRoot` stays `FormattingContextKind::Replaced`. The SVG layout factory returns null for every SVG element except an outermost `<svg>`. | svg.md, canvas2d.md |
| browser (w0-webapi-browser) | `PageSettings::deterministic`. A new Window and Realm for every document (HTML §7.4 reuses the initial about:blank Window). | browser.md §2 |
| layout JSON (w0-chrome-tools) | `--fonts` follows Chrome's `CSS.getPlatformFontsForNode`, which covers the element's whole flat subtree including pseudo text. `::first-letter` fragments sit under the Text node's entry, and the pseudo entry has `text: []`. Frame documents use top-document coordinates. `scroll` is emitted only for boxed elements that are not inline/contents/none or internal table boxes. Coordinates are rounded with `Math.round(v*64)/64`. Text directly inside a shadow root has no owner (warned and dropped). | ARCHITECTURE.md §14.1-§14.2 |

## History: w1-gate build state and fixes

| Check | Result |
|---|---|
| No shims | No `_w0_shim.cpp` and no placeholder `main.cpp` anywhere. Every module has real sources, so the empty-TU fallback in `cmake/CppHtmlModule.cmake` is unused (it stays as w0-build designed it). The `src/*/_w0_shim.cpp` ignore rule is removed from `.gitignore`, so a stray shim now shows up in `git status`. |
| JS on: configure + `ninja -j2 -k 0` | Clean in 448 steps, 0 failures. The only warnings: `-Wunused-private-field` on `framesetOk_`/`fosterParenting_` (`html/parser/tree_builder.h`, html-parser), `-Wunused-function` on `parseDatFile` (html5lib runner), and ld "ignoring duplicate libraries". |
| JS off (`-DCPP_HTML_ENABLE_JS=OFF`): configure + `ninja -j2 -k 0` | Clean in 439 steps, 0 failures, with the same warnings. |
| `ctest -j2 --no-tests=error` | JS on: **27/27 pass** (19 `*_unit`, gen selftest, css_parsing, 2 html5lib, url, bindings_smoke, reference_pages, html_compare_selftest). JS off: **26/26 pass** (no bindings_smoke). |
| `ctest -N \| grep -c '_unit$'` | **19**, one per module: base, unicode, encoding, url, gfx, codec, fonts, loader, dom, css, html, style, layout, paint, js, webapi, canvas2d, svg, browser. |
| Skips | 4 `TEST_SKIP_UNTIL`, all documented: `FontData.LoadsTimesAndMeasures` (fonts-database), `StyleEngine.OpacityAndColorFunctions` (css-values), `Canvas2D.Path2DFromSvgPathData` and `SvgParsing.PathData` (gfx-raster-core). A fifth, conditional skip, `PaintDocument.TextGlyphRuns` (fonts-database), applies only when no system font resolves; it did not trigger here. |
| html_render on `tests/pages/basic/*.html` | All 4 pages (blank, boxes, hello, inline) exit 0, JS on and JS off. Each writes a valid 1280x720 PNG, checked by an independent decoder (Python zlib plus chunk CRCs), and a layout JSON that validates against ARCHITECTURE.md §14.1: keys and types, 1/64 px quantisation, parent/index order, one node per line, and the same `styleProperties` as the Chrome reference. The JS-on and JS-off PNGs are byte-identical. |
| `tools/run_pages.py` (all thresholds 0) | Passes, exit 0, JS on and JS off; see "Reference pages" below. |
| Chrome tool + html_compare | `node tools/chrome/chrome_ref.mjs tests/pages/basic/hello.html` reproduces the committed reference exactly: layout PASS (7/7 nodes, 2/2 text, 100% style) and image 0 of 921,600 pixels different. `node tools/chrome/selfcheck.mjs`: 10/10 ok, covering the probe-overshoot and pre-load fixes in `6e358e7` that w0-chrome-tools' last re-verify asked for. |
| Emscripten (report only) | `emcmake cmake ... -DCPP_HTML_BUILD_TESTS=OFF` then `ninja html_web`: clean, 387 steps, 0 failures, 8 `-Wunused-private-field` warnings. Output: `html_web.wasm` 2.73 MB, `html_web.js` 75 KB. Smoke test in headless Chrome over a local HTTP server: after `cpp_html_load_html('<div style="margin:10px;width:100px;height:50px;background:#00f">')`, the canvas shows exactly 5,000 blue pixels at [10,10,110,60]. Text is not drawn, because no fonts are preloaded (`CPP_HTML_WEB_FONTS_DIR` is unset). |
| Cost | html_render on `inline.html` takes about 1.15 s wall time (0.92 s of it sys) and reaches **417 MB peak RSS**. That is high for a 22-element page and needs investigation (font database loading or bitmap allocation) by fonts-database, browser-core or paint-core. |

### Fixes applied by w1-gate

1. **Invalid PNGs from html_render** (`src/codec/inflate.cpp`, `buildLengths`). Every page with text produced an IDAT
   stream that zlib, and therefore Chrome, rejects: Python zlib reported "invalid code lengths set" on hello and
   inline. The length-limited Huffman fix-up could leave a code over-subscribed or incomplete, and a single used
   symbol got a lone 1-bit code. The in-tree inflater accepts incomplete codes, so every round-trip test passed. The
   encoder now produces complete codes: integer Kraft accounting, lengthen and then fill (RFC 1951 §3.2.2), and a
   second code for a single used symbol, as zlib's trees.c does. Regression test:
   `Inflate.DynamicBlocksUseCompletePrefixCodes` (src/codec/test/codec_test.cpp). It parses the dynamic block
   header and requires Kraft sum = 1 for all three codes. It fails on the old encoder.
2. **Cancelled loads held virtual time forever** (`src/loader/fetcher.cpp`). `ResourceFetcher::inFlightCount()`
   counted cancelled loads, which contradicts its header comment (w0-lower-modules verifier). Integration made this
   live: `browser::Page` now installs the virtual-time pauser `!isNetworkIdle()`, so one cancelled navigation
   (`FrameLoader::stopAllLoaders`) or image load would freeze virtual time, and with it the headless settle. The count
   now excludes cancelled entries. Their posted task still returns before touching the fetcher, which is why the
   verifier's "move the erase first" suggestion was not used: it would be a use-after-free once the fetcher is
   destroyed. Test: `ImageResource.CancelStopsDelivery` asserts `inFlightCount() == 0` after `cancel()`.
3. `html_compare selftest` is registered as CTest `html_compare_selftest`, as w0-chrome-tools asked w1-gate to do.
4. `tools/run_pages.py`: html_compare output that lacks `documentPass` no longer counts as a layout pass and is
   reported as an error (w0-build verifier).
5. `.gitignore`: the shim rule is removed (see above).

## Step 0 (orchestrator, 2026-10-15)

- Applied the four compile fixes from R3 (exact edits only) and the `.gitignore` additions; deleted `tools/gen/__pycache__/`.
- Baseline commit on `main` (`git init -b main`); no remote.
- cpp_canvas: HEAD `d7c75eb83e50e8ace29f600d5963a8b797ba894f`, `git diff | shasum` = `177855ac447514a99b7a2c8a436c2f2608028028` (uncommitted user edits to `canvas.cpp`, `svg.h`).
- Chrome: `Google Chrome 155.0.8059.80`. **Auto-update was NOT disabled**: that changes the user's system configuration and stops Chrome security updates, so it needs the user's explicit consent. Until then, record the version at every status update and regenerate references if it drifts (`run_pages` warns on drift).

## Found by the review before wave 0 (all resolved in wave 0 except R12)

| # | Finding | Handled by |
|---|---|---|
| R1 | `/Users/darren/cpp_html` is not a git repository; no `main`, no remote | WORKPLAN §2 step 0 (`git init -b main`, baseline commit) |
| R2 | Root `CMakeLists.txt` calls `enable_testing()` after the module loop, so no `<module>_unit` test is registered | w0-build (moved above the loop; every acceptance uses `--no-tests=error`) |
| R3 | Compile/link breaks in `html_element.cpp`, `ui_events.h`, `node_traversal.h` | WORKPLAN §2 step 0 applied the four fixes |
| R4 | `test_codec` crashes in `Png.DecodesChromeStylePng`; `test_fonts` fails `FontData.LoadsTimesAndMeasures` | w0-lower-modules (crash fix; `TEST_SKIP_UNTIL("fonts-database")`) |
| R5 | Merging w0-build first would break main (generators registered before their inputs exist) | w0-build guards; w0-style and w0-js-bindings register their generators |
| R6 | `tests/CMakeLists.txt` defined `css_parsing_runner` and `url_runner` directly | w0-build (each suite registers itself) |
| R7 | 64 webref `legacyAliasOf` names got their own PropertyId | w0-build (`gen_css_properties.py`) |
| R8 | No `"disabled"` key; webref lists properties Chrome does not ship | w0-build, w0-chrome-tools (`probe_properties.mjs`), css-values (`chrome_properties.json`) |
| R9 | `third_party/chromium-ua` fetched from chromium main | w0-css re-fetched at the Chrome 155 branch (`blink_features.json`) |
| R10 | The SDK libcurl (8.7.1) has no `ws`/`wss` | webapi-websocket-eventsource implements RFC 6455 in-tree |
| R11 | Peak RSS per compile 170-300 MB; late build dirs estimated at 0.8-1.3 GB | `-j2`, at most 4 concurrent builds, `df` check, dead-strip; measured at w1-gate: 53-60 MB per full build dir |
| R12 | Chrome auto-update enabled | **Open**: needs the user's consent; version recorded at every status (no drift so far) |
| R13 | `CPP_CANVAS_DIR` default only works for sibling checkouts | resolved 2026-11-14: cpp_canvas is the submodule third_party/cpp_canvas (tools/update_canvas.py keeps it current) |
